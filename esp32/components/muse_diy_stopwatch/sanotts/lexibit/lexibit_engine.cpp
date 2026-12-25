/* SPDX-License-Identifier: Apache-2.0
 *
 * Top-level LexiBit-Yomi inference engine & C API for museStopWatch.
 * Ported from sizumita/lexibit-yomi engine.rs.
 */
#include "lexibit_yomi.h"
#include "lexibit_internal.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#ifdef ESP_PLATFORM
#include "esp_timer.h"
#else
#include <chrono>
#endif

namespace lexibit {
namespace {

inline int64_t now_us()
{
#ifdef ESP_PLATFORM
    return esp_timer_get_time();
#else
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
#endif
}

struct EngineState {
    bool ready = false;
    LexiconView lexicon;
    VocabView vocab;
    NetworkView network;
    const uint64_t *slash_table = nullptr;
    size_t slash_len = 0;
    const uint8_t *reading_table = nullptr;
    size_t reading_len = 0;
    bool reading_prior = false;
};

EngineState g_eng;

inline float bflag(bool b) { return b ? 1.0f : 0.0f; }

uint8_t arc_context(const Arc &a)
{
    if (a.entry.context != 0) return a.entry.context;
    if (a.kind == ArcKind::Pause) return 3;
    if (a.kind == ArcKind::Number) return 2;
    return 1;
}

void fill_edge_features(const Arc &a, float out[8])
{
    const Entry &e = a.entry;
    size_t n = mora_count(e.reading);
    out[0] = float(std::min<size_t>(a.end - a.start, 16)) / 16.0f;
    out[1] = float(std::min<size_t>(n, 32)) / 32.0f;
    out[2] = float(e.accent) / float(n > 0 ? n : 1);
    out[3] = bflag(e.join == 1);
    out[4] = bflag(e.join == 2);
    out[5] = bflag(e.join == 3);
    out[6] = bflag(a.kind == ArcKind::Date);
    out[7] = (e.cost > 0) ? (float(e.cost) / 15.0f) : bflag(a.kind == ArcKind::Oov);
}

bool best_path(const std::vector<Arc> &arcs, const std::vector<double> &scores,
               size_t n, std::vector<size_t> &path)
{
    std::vector<double> best(n + 1, -1e300);
    std::vector<size_t> back(n + 1, 0);
    best[0] = 0.0;
    for (size_t i = 0; i < arcs.size(); i++) {
        double s = best[arcs[i].start] + scores[i];
        if (s > best[arcs[i].end]) {
            best[arcs[i].end] = s;
            back[arcs[i].end] = i;
        }
    }
    if (best[n] <= -1e299)
        return false;
    path.clear();
    size_t j = n;
    while (j != 0) {
        path.push_back(back[j]);
        j = arcs[back[j]].start;
    }
    std::reverse(path.begin(), path.end());
    return true;
}

bool decode_oov(const float logits[512], std::string &out)
{
    out.clear();
    for (int slot = 0; slot < 4; slot++) {
        const float *row = logits + slot * 128;
        int best = 0;
        for (int i = 1; i < 128; i++)
            if (row[i] > row[best]) best = i;
        float z = 0.0f;
        for (int i = 0; i < 128; i++) z += expf(row[i] - row[best]);
        if (!std::isfinite(z) || z > 2.0f)
            return false;
        if (best == 0)
            break;
        if (best > 90 && best != 92)
            return false;
        char32_t ch = 0x30A0u + char32_t(best);
        if (out.empty() && (is_small_kana(ch) || ch == U'ッ' || ch == U'ン' || ch == U'ー'))
            return false;
        append_u32_as_utf8(out, ch);
    }
    return !out.empty();
}

void sync_iteration_marks(const std::vector<char32_t> &t, std::vector<Arc> &selected)
{
    for (size_t idx = 1; idx < selected.size(); idx++) {
        Arc &a = selected[idx];
        if (a.end - a.start == 1 && t[a.start] == U'々' && a.kind == ArcKind::Kana) {
            const Arc &prev = selected[idx - 1];
            if (prev.end == a.start && prev.end - prev.start == 1 && !prev.entry.reading.empty())
                a.entry.reading = prev.entry.reading;
        }
    }
}

struct RunOutput {
    std::vector<char32_t> text;
    std::vector<Arc> tokens;
    std::vector<Phrase> phrases;
};

bool run_engine(const char *utf8_text, size_t utf8_len,
                void *scratch, size_t scratch_bytes,
                RunOutput &out, lexibit_stats_t *stats)
{
    if (!g_eng.ready || !scratch || scratch_bytes < 65536)
        return false;

    const int64_t t_all0 = now_us();
    utf8_to_u32_nfkc(utf8_text, utf8_len, out.text);
    const size_t T = out.text.size();
    if (T == 0)
        return true;

    std::vector<std::vector<Arc>> rows;
    build_lattice(out.text, g_eng.lexicon, g_eng.vocab, rows);

    // Build character inputs
    std::vector<uint16_t> chars(T, 0);
    std::vector<std::vector<uint16_t>> parts(T);
    std::vector<float> feats(T * 8, 0.0f);
    for (size_t i = 0; i < T; i++) {
        char32_t c = out.text[i];
        char32_t nc = normalize_variant(c);
        uint16_t cid = g_eng.vocab.char_id(c);
        if (cid == 0 && nc != c) cid = g_eng.vocab.char_id(nc);
        chars[i] = cid;
        if (g_eng.vocab.has_ids(c)) g_eng.vocab.part_ids(c, parts[i]);
        else g_eng.vocab.part_ids(nc, parts[i]);

        const auto &row = rows[i];
        size_t max_sz = 0;
        bool has_dict = false, has_oov = false, has_pause = false;
        for (const auto &a : row) {
            size_t sz = a.end - a.start;
            if (sz > max_sz) max_sz = sz;
            if (a.kind == ArcKind::Dict || a.kind == ArcKind::Patch) has_dict = true;
            if (a.kind == ArcKind::Oov) has_oov = true;
            if (a.kind == ArcKind::Pause) has_pause = true;
        }
        float *f = feats.data() + i * 8;
        f[0] = float(std::min<size_t>(row.size(), 8)) / 8.0f;
        f[1] = float(std::min<size_t>(max_sz, 16)) / 16.0f;
        f[2] = bflag(has_dict);
        f[3] = bflag(has_oov);
        f[4] = bflag(has_pause);
        f[5] = bflag(g_eng.vocab.is_decimal(c));
        f[6] = bflag((c >= 0x3400u && c <= 0x9FFFu) || (nc >= 0x3400u && nc <= 0x9FFFu));
        f[7] = bflag(c >= U'ぁ' && c <= U'ヺ');
    }

    // 1. Character encoder
    const int64_t t_enc0 = now_us();
    std::vector<float> x;
    if (!g_eng.network.encode(chars.data(), parts, feats.data(), T, scratch, scratch_bytes, x))
        return false;
    const int64_t t_enc1 = now_us();

    // 2. Edge scorer
    std::vector<Arc> arcs;
    for (auto &row : rows)
        for (auto &a : row)
            arcs.push_back(std::move(a));
    const size_t E = arcs.size();
    std::vector<float> efeats(E * 8);
    std::vector<uint8_t> ectx;
    if (g_eng.network.arch() == 2) ectx.resize(E);
    for (size_t i = 0; i < E; i++) {
        fill_edge_features(arcs[i], efeats.data() + i * 8);
        if (g_eng.network.arch() == 2) ectx[i] = arc_context(arcs[i]);
    }
    std::vector<float> escores;
    if (!g_eng.network.score_with_context(x.data(), T, arcs,
                                          ectx.empty() ? nullptr : ectx.data(),
                                          efeats.data(), scratch, scratch_bytes, escores))
        return false;
    const int64_t t_edge1 = now_us();

    std::vector<double> totals(E);
    for (size_t i = 0; i < E; i++)
        totals[i] = arcs[i].score + double(escores[i * 7]);

    bool has_slash = false;
    for (char32_t c : out.text) if (c == U'/') { has_slash = true; break; }
    if (has_slash)
        slash_adjust(out.text, arcs, totals, g_eng.slash_table, g_eng.slash_len);

    std::vector<size_t> path;
    if (!best_path(arcs, totals, T, path))
        return false;

    if (g_eng.reading_prior) {
        reading_prior_adjust(out.text, arcs, totals, path, g_eng.reading_table, g_eng.reading_len);
        reading_adjacent_adjust(out.text, arcs, totals, path);
    }

    out.tokens.clear();
    out.tokens.reserve(path.size());
    for (size_t idx : path) out.tokens.push_back(arcs[idx]);

    // OOV neural kanji reading head
    for (auto &a : out.tokens) {
        if (a.kind != ArcKind::Oov) continue;
        char32_t ch = out.text[a.start];
        if (g_eng.vocab.has_ids(ch) || g_eng.vocab.has_ids(normalize_variant(ch))) {
            float logits[512];
            std::string pred;
            if (g_eng.network.oov(x.data(), T, a.start, logits) && decode_oov(logits, pred))
                a.entry.reading = std::move(pred);
        }
        if (a.entry.reading.empty())
            a.kind = ArcKind::Pause;
    }
    sync_iteration_marks(out.text, out.tokens);

    // Mixed-spelling prosody hint on secondary noun readings (saved original accent)
    std::vector<uint16_t> orig_accents(out.tokens.size());
    for (size_t k = 0; k < out.tokens.size(); k++) orig_accents[k] = out.tokens[k].entry.accent;
    for (size_t k = 0; k < out.tokens.size(); k++) {
        Arc &a = out.tokens[k];
        size_t i = path[k];
        if (a.kind == ArcKind::Dict && a.entry.join == 2 && a.end - a.start == 2) {
            size_t rs = i;
            while (rs > 0 && arcs[rs - 1].start == a.start) rs--;
            bool has_primary = false;
            for (size_t j = rs; j < arcs.size() && arcs[j].start == a.start; j++) {
                const Arc &b = arcs[j];
                if (b.kind == ArcKind::Dict && b.end == a.end &&
                    b.entry.cost < a.entry.cost && b.entry.accent == a.entry.accent &&
                    b.entry.reading != a.entry.reading) {
                    has_primary = true;
                    break;
                }
            }
            if (has_primary)
                a.entry.accent = g_eng.lexicon.mixed_accent(out.text.data() + a.start, a.entry);
        }
    }

    // 3. Contextual prosody + CRF decode
    const int64_t t_pros0 = now_us();
    std::vector<uint8_t> ids3;
    std::vector<float> feats24;
    crf_inputs(out.text, out.tokens, ids3, feats24);
    const size_t M = ids3.size() / 3;
    const size_t d = g_eng.network.d();
    std::vector<float> word_x(out.tokens.size() * d, 0.0f);
    std::vector<uint16_t> mora_word;
    mora_word.reserve(M);
    for (size_t wi = 0; wi < out.tokens.size(); wi++) {
        const Arc &a = out.tokens[wi];
        float *dst = word_x.data() + wi * d;
        size_t len = a.end - a.start;
        for (size_t pos = a.start; pos < a.end; pos++)
            for (size_t c = 0; c < d; c++) dst[c] += x[pos * d + c];
        float inv = 1.0f / float(len);
        for (size_t c = 0; c < d; c++) dst[c] *= inv;
        size_t mc = mora_count(a.entry.reading);
        if (mc == 0) mc = 1;
        for (size_t m = 0; m < mc; m++) mora_word.push_back(uint16_t(wi));
    }
    std::vector<float> pscores;
    if (!g_eng.network.prosody_with_context(ids3.data(), feats24.data(), M,
                                            word_x.data(), out.tokens.size(), mora_word.data(),
                                            scratch, scratch_bytes, pscores))
        return false;
    if (!crf_decode(out.tokens, pscores.data(), M, out.phrases))
        return false;
    for (size_t k = 0; k < out.tokens.size(); k++)
        out.tokens[k].entry.accent = orig_accents[k];
    const int64_t t_end = now_us();

    if (stats) {
        stats->g2p_ms  = (t_end - t_all0) / 1000.0;
        stats->enc_ms  = (t_enc1 - t_enc0) / 1000.0;
        stats->edge_ms = (t_edge1 - t_enc1) / 1000.0;
        stats->pros_ms = (t_end - t_pros0) / 1000.0;
        stats->n_chars = int(T);
        stats->n_arcs  = int(E);
        stats->n_moras = int(M);
    }
    return true;
}

} // namespace
} // namespace lexibit

extern "C" {

bool lexibit_yomi_init(const void *lxb1_map, size_t lxb1_bytes)
{
    using namespace lexibit;
    if (!lxb1_map || lxb1_bytes < 128)
        return false;
    Lxb1Header hdr{};
    memcpy(&hdr, lxb1_map, sizeof(hdr));
    if (memcmp(hdr.magic, "LXB1", 4) != 0 || hdr.version != 1 || hdr.total_bytes > lxb1_bytes)
        return false;

    const auto *base = static_cast<const uint8_t *>(lxb1_map);
    NetConfig cfg{hdr.d, hdr.layers, hdr.rank, hdr.arch, hdr.pitch0, hdr.pitch1, hdr.n_tensors};
    if (!g_eng.network.init(base + hdr.lbq_off, hdr.lbq_len, cfg))
        return false;
    if (!g_eng.vocab.init(base + hdr.vocab_off, hdr.vocab_len))
        return false;
    if (!g_eng.lexicon.init(base + hdr.lexicon_off, hdr.lexicon_len))
        return false;

    g_eng.slash_table = reinterpret_cast<const uint64_t *>(base + hdr.slash_off);
    g_eng.slash_len = hdr.slash_len / 8u;
    g_eng.reading_table = base + hdr.reading_off;
    g_eng.reading_len = hdr.reading_len;
    g_eng.reading_prior = g_eng.network.paired() && hdr.reading_len >= 20 &&
                          memcmp(g_eng.lexicon.orig_hdr16(), g_eng.reading_table, 16) == 0;
    g_eng.ready = true;
    return true;
}

bool lexibit_yomi_ready(void) { return lexibit::g_eng.ready; }

void lexibit_yomi_set_int8_gemm(bool enable) { lexibit::g_eng.network.set_int8_gemm(enable); }

int lexibit_yomi_to_chibi(const char *utf8_text, size_t utf8_len,
                          void *scratch, size_t scratch_bytes,
                          uint8_t *out_tokens, int out_cap,
                          lexibit_stats_t *stats)
{
    using namespace lexibit;
    RunOutput out;
    if (!run_engine(utf8_text, utf8_len, scratch, scratch_bytes, out, stats))
        return -1;
    int nt = phrases_to_chibi_tokens(out.text, out.tokens, out.phrases, out_tokens, out_cap);
    if (stats && nt >= 0)
        stats->n_tokens = nt;
    return nt;
}

int lexibit_yomi_debug(const char *utf8_text, size_t utf8_len,
                       void *scratch, size_t scratch_bytes,
                       char *out_reading, size_t reading_cap,
                       char *out_spoken, size_t spoken_cap,
                       uint8_t *out_pitch, int pitch_cap, int *out_pitch_len,
                       uint8_t *out_accents, int acc_cap, int *out_acc_len,
                       lexibit_stats_t *stats)
{
    using namespace lexibit;
    RunOutput out;
    if (!run_engine(utf8_text, utf8_len, scratch, scratch_bytes, out, stats))
        return -1;

    std::string raw_read;
    for (const auto &p : out.phrases) raw_read += p.reading;
    if (out_reading && reading_cap > 0) {
        size_t n = std::min(raw_read.size(), reading_cap - 1);
        memcpy(out_reading, raw_read.data(), n);
        out_reading[n] = '\0';
    }

    std::vector<uint8_t> lf;
    infer_long_flags(out.text, out.tokens, out.phrases, lf);
    std::string spoken;
    size_t cur = 0;
    for (const auto &p : out.phrases) {
        for (const auto &m : p.moras) {
            bool is_l = (cur < lf.size() && lf[cur]);
            cur++;
            spoken += is_l ? "ー" : m;
        }
    }
    if (out_spoken && spoken_cap > 0) {
        size_t n = std::min(spoken.size(), spoken_cap - 1);
        memcpy(out_spoken, spoken.data(), n);
        out_spoken[n] = '\0';
    }

    int plen = 0;
    for (const auto &p : out.phrases)
        for (uint8_t v : p.pitch)
            if (out_pitch && plen < pitch_cap) out_pitch[plen++] = v;
    if (out_pitch_len) *out_pitch_len = plen;

    int alen = 0;
    for (const auto &p : out.phrases)
        if (out_accents && alen < acc_cap) out_accents[alen++] = uint8_t(p.accent);
    if (out_acc_len) *out_acc_len = alen;
    return 0;
}

} // extern "C"
