/* SPDX-License-Identifier: Apache-2.0
 *
 * Semi-Markov CRF + MBR-Viterbi decoder, slash/reading/adjacent priors,
 * bridge.mjs long-vowel inference, and chibi-tts Layer-1 phoneme/pitch emitter.
 * Ported from sizumita/lexibit-yomi (Apache-2.0).
 */
#include "lexibit_internal.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace lexibit {

namespace {

constexpr size_t MAX_WORDS = 8;
constexpr double MERGE_BIAS[4] = {-2.0, 2.0, 2.0, 2.0};
constexpr double NUMERIC_NUCLEUS_BONUS = 5.5;

inline float bflag(bool b) { return b ? 1.0f : 0.0f; }

uint8_t arc_context(const Arc &a)
{
    if (a.entry.context != 0) return a.entry.context;
    if (a.kind == ArcKind::Pause) return 3;
    if (a.kind == ArcKind::Number) return 2;
    return 1;
}

inline double log_add(double a, double b)
{
    double hi = a >= b ? a : b;
    double lo = a >= b ? b : a;
    if (lo <= -1e299)
        return hi;
    return hi + log1p(exp(lo - hi));
}

struct MoraEdge {
    size_t end;
    uint16_t k;
    size_t lo;
    size_t hi;
    double score;
};

struct Cell {
    double score = -1e300;
    size_t start = 0;
    uint16_t nucleus = 0;
};

void mbr_viterbi(const std::vector<std::vector<MoraEdge>> &edges, size_t size, std::vector<Cell> &best)
{
    const size_t n = edges.size();
    std::vector<double> alpha(n + 1, -1e300);
    alpha[0] = 0.0;
    for (size_t i = 0; i < n; i++) {
        for (const auto &e : edges[i])
            alpha[e.end] = log_add(alpha[e.end], alpha[i] + e.score);
    }
    std::vector<double> beta(n + 1, -1e300);
    beta[n] = 0.0;
    std::vector<double> diff(size + 1, 0.0);
    for (size_t i = n; i-- > 0;) {
        for (const auto &e : edges[i]) {
            double suffix = e.score + beta[e.end];
            beta[i] = log_add(beta[i], suffix);
            if (e.lo < e.hi) {
                double ex = alpha[i] + suffix - alpha[n];
                if (ex > 0.0) ex = 0.0;
                double mass = exp(ex);
                diff[e.lo] += mass;
                diff[e.hi] -= mass;
            }
        }
    }
    std::vector<double> prefix(size + 1, 0.0);
    double high = 0.0, utility = 0.0;
    for (size_t i = 0; i < size; i++) {
        high += diff[i];
        double clamped = high < 0.0 ? 0.0 : (high > 1.0 ? 1.0 : high);
        prefix[i] = utility;
        utility += 2.0 * clamped - 1.0;
    }
    prefix[size] = utility;

    std::vector<double> raw(n + 1, -1e300);
    raw[0] = 0.0;
    for (size_t start = 0; start < n; start++) {
        for (const auto &e : edges[start]) {
            double val = best[start].score + (prefix[e.hi] - prefix[e.lo]) + 0.5 * e.score;
            double orig = raw[start] + e.score;
            double prev = best[e.end].score;
            if (val > prev + 1e-10 || (fabs(val - prev) <= 1e-10 && orig > raw[e.end])) {
                best[e.end] = {val, start, e.k};
                raw[e.end] = orig;
            }
        }
    }
}

bool is_special_mora(const std::string &m) { return m == "ン" || m == "ッ" || m == "ー"; }

// Decode a single UTF-8 katakana char starting at s[pos], advancing pos.
char32_t next_u32(const std::string &s, size_t &pos)
{
    const auto *u = reinterpret_cast<const uint8_t *>(s.data());
    if (pos >= s.size()) return 0;
    uint8_t b0 = u[pos];
    if (b0 < 0x80u) { pos += 1; return b0; }
    if (b0 < 0xE0u && pos + 1 < s.size()) {
        char32_t c = ((char32_t)(b0 & 0x1Fu) << 6) | (u[pos + 1] & 0x3Fu);
        pos += 2; return c;
    }
    if (b0 < 0xF0u && pos + 2 < s.size()) {
        char32_t c = ((char32_t)(b0 & 0x0Fu) << 12) | ((char32_t)(u[pos + 1] & 0x3Fu) << 6) | (u[pos + 2] & 0x3Fu);
        pos += 3; return c;
    }
    pos += 1;
    return 0;
}

// --- reading_adjacent helpers ---
bool is_han_or_iter(char32_t c) { return (c >= 0x3400u && c <= 0x9FFFu) || c == U'々'; }

double adj_sound(const Arc &arc, const std::vector<char32_t> &text)
{
    size_t wlen = arc.end - arc.start;
    const std::string &r = arc.entry.reading;
    if (wlen == 1) {
        if (r.find("ャ") != std::string::npos || r.find("ュ") != std::string::npos || r.find("ョ") != std::string::npos)
            return 1.0;
        size_t pos = 0;
        char32_t a = next_u32(r, pos);
        char32_t b = next_u32(r, pos);
        if (a == 0 || b == 0) return 0.0;
        if (pos < r.size()) return -1.0;
        if (b == U'ウ' || b == U'ン') return 1.0;
        if (b == U'イ') {
            static constexpr char32_t kAI[] = {
                U'ア',U'イ',U'エ',U'カ',U'ガ',U'ケ',U'ゲ',U'サ',U'ザ',U'セ',U'ゼ',U'タ',U'ダ',
                U'テ',U'デ',U'ナ',U'ネ',U'ハ',U'バ',U'ヘ',U'ベ',U'マ',U'メ',U'ヤ',U'ラ',U'レ',U'ワ'
            };
            for (char32_t ch : kAI) if (a == ch) return 1.0;
        }
        if (b == U'キ' || b == U'ク' || b == U'チ' || b == U'ツ') return 0.45;
        return -0.85;
    }
    bool all_han = true;
    for (size_t k = arc.start; k < arc.end; k++)
        if (!is_han_or_iter(text[k])) { all_han = false; break; }
    if (!all_han) {
        if (is_han_or_iter(text[arc.start])) {
            for (size_t k = arc.start; k < arc.end; k++)
                if (text[k] >= U'ぁ' && text[k] <= U'ゖ') return -1.0;
        }
        return 0.0;
    }
    size_t n = mora_count(r);
    if (n > wlen * 2) return -1.0;
    if (r.find("ャ") != std::string::npos || r.find("ュ") != std::string::npos || r.find("ョ") != std::string::npos ||
        r.find("ン") != std::string::npos || r.find("ッ") != std::string::npos)
        return 1.0;
    static constexpr char32_t kOU[] = {
        U'オ',U'コ',U'ゴ',U'ソ',U'ゾ',U'ト',U'ド',U'ノ',U'ホ',U'ボ',U'ポ',U'モ',U'ヨ',U'ロ',
        U'ウ',U'ク',U'グ',U'ス',U'ズ',U'ツ',U'ヌ',U'フ',U'ブ',U'プ',U'ム',U'ユ',U'ル',U'ョ',U'ュ'
    };
    size_t pos = 0;
    char32_t prev = next_u32(r, pos);
    while (pos < r.size()) {
        char32_t cur = next_u32(r, pos);
        if (cur == U'ウ') {
            for (char32_t ch : kOU) if (prev == ch) return 1.0;
        }
        prev = cur;
    }
    return (n >= wlen && n <= wlen + 1) ? 0.2 : 0.0;
}

bool adj_eligible(const Arc &a)
{
    return a.kind == ArcKind::Dict && (a.end == a.start + 1) && a.entry.cost <= 11 &&
           (a.entry.context == 1 || a.entry.context == 92 || a.entry.context == 160);
}

// --- bridge.mjs long-vowel & chibi-tts Layer-1 helpers ---

bool in_str_list(const std::string &s, const char *const *list, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (s == list[i]) return true;
    return false;
}

bool ends_with_any(const std::string &s, const char *const *list, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        size_t l = strlen(list[i]);
        if (s.size() >= l && memcmp(s.data() + s.size() - l, list[i], l) == 0)
            return true;
    }
    return false;
}

bool contains_any(const std::string &s, const char *const *list, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (s.find(list[i]) != std::string::npos) return true;
    return false;
}

const char *const kORow[] = {
    "オ","コ","ゴ","ソ","ゾ","ト","ド","ノ","ホ","ボ","ポ","モ","ヨ","ロ","ヲ",
    "キョ","ギョ","ショ","ジョ","チョ","ニョ","ヒョ","ビョ","ピョ","ミョ","リョ",
    "フォ","ウォ","ヴォ","ツォ","クォ","グォ","テョ","デョ","フョ"
};
const char *const kERow[] = {
    "エ","ケ","ゲ","セ","ゼ","テ","デ","ネ","ヘ","ベ","ペ","メ","レ","ヱ",
    "シェ","ジェ","チェ","フェ","ウェ","ヴェ","ツェ","イェ","クェ","グェ",
    "キェ","ギェ","ニェ","ヒェ","ビェ","ピェ","ミェ","リェ"
};
const char *const kWaGodanOu[] = {
    "思う","問う","追う","沿う","襲う","覆う","装う","纏う","呪う","揃う","潤う","誘う",
    "迷う","通う","漂う","憩う","集う","繕う","負う","請う","乞う","添う","酔う","雇う","背負う",
    "おもう","まよう","かよう","さそう","そろう","のろう","おそう","よそう","まとう","うるおう",
    "ただよう","つどう","つくろう","やとう","せおう"
};
const char *const kWaGodanStemEnd[] = {
    "思","問","追","沿","襲","覆","装","纏","呪","揃","潤","誘","迷","通","漂","憩","集","繕","負","請","乞","添","酔","雇"
};
const char *const kNonLongOu[] = {
    "子牛","小牛","子馬","小馬","小売り","小売","小唄","小歌","小宇宙","小腕"
};
const char *const kNonLongEi[] = {
    "毛糸","手入れ","手痛い","手一杯","出入り口","出入口","寝息","寝入り","目一杯","絵入り","根入れ",
    "けいと","ていれ","ていたい","ていっぱい","でいりぐち","でいり","ねいき","ねいり","めいっぱい"
};

bool is_pause_punct(char32_t c)
{
    switch (c) {
    case U'\r': case U'\n': case U'、': case U'。': case U'！': case U'？':
    case U'!': case U'?': case U',': case U';': case U':': case U'…':
    case U'—': case U'―': case U'「': case U'」': case U'『': case U'』':
    case U'（': case U'）': case U'(': case U')': case U'[': case U']':
    case U'【': case U'】': case U'・': case U'→': case U'←':
        return true;
    default:
        return false;
    }
}

// Katakana mora -> (onset_chibi_id, vowel_chibi_id). onset==0 means vowel-only.
// Matches chibi-tts ja-l1-1 token table in chibi_tts.cpp!
struct KanaPhone { const char *kana; uint8_t onset; uint8_t nuc; };
constexpr KanaPhone kKanaToChibi[] = {
    {"ア",0,8},{"イ",0,9},{"ウ",0,10},{"エ",0,11},{"オ",0,12},
    {"ァ",0,8},{"ィ",0,9},{"ゥ",0,10},{"ェ",0,11},{"ォ",0,12},
    {"カ",18,8},{"キ",18,9},{"ク",18,10},{"ケ",18,11},{"コ",18,12},
    {"ガ",19,8},{"ギ",19,9},{"グ",19,10},{"ゲ",19,11},{"ゴ",19,12},
    {"サ",20,8},{"シ",37,9},{"ス",20,10},{"セ",20,11},{"ソ",20,12},
    {"スィ",20,9},
    {"ザ",21,8},{"ジ",33,9},{"ズ",21,10},{"ゼ",21,11},{"ゾ",21,12},
    {"ズィ",21,9},
    {"タ",22,8},{"チ",38,9},{"ツ",39,10},{"テ",22,11},{"ト",22,12},
    {"ティ",22,9},{"トゥ",22,10},
    {"ダ",23,8},{"ヂ",33,9},{"ヅ",21,10},{"デ",23,11},{"ド",23,12},
    {"ディ",23,9},{"ドゥ",23,10},
    {"ナ",24,8},{"ニ",24,9},{"ヌ",24,10},{"ネ",24,11},{"ノ",24,12},
    {"ハ",25,8},{"ヒ",25,9},{"フ",32,10},{"ヘ",25,11},{"ホ",25,12},
    {"バ",26,8},{"ビ",26,9},{"ブ",26,10},{"ベ",26,11},{"ボ",26,12},
    {"パ",27,8},{"ピ",27,9},{"プ",27,10},{"ペ",27,11},{"ポ",27,12},
    {"マ",28,8},{"ミ",28,9},{"ム",28,10},{"メ",28,11},{"モ",28,12},
    {"ヤ",29,8},{"ユ",29,10},{"ヨ",29,12},{"イェ",29,11},
    {"ャ",29,8},{"ュ",29,10},{"ョ",29,12},
    {"ラ",30,8},{"リ",30,9},{"ル",30,10},{"レ",30,11},{"ロ",30,12},
    {"ワ",31,8},{"ウィ",31,9},{"ウェ",31,11},{"ウォ",31,12},{"ヲ",0,12},{"ヮ",31,8},
    {"ヰ",0,9},{"ヱ",0,11},
    {"ヴァ",34,8},{"ヴィ",34,9},{"ヴ",34,10},{"ヴェ",34,11},{"ヴォ",34,12},
    {"ファ",32,8},{"フィ",32,9},{"フェ",32,11},{"フォ",32,12},
    {"フャ",48,8},{"フュ",48,10},{"フョ",48,12},
    {"ツァ",39,8},{"ツィ",39,9},{"ツェ",39,11},{"ツォ",39,12},
    {"キャ",40,8},{"キュ",40,10},{"キョ",40,12},{"キェ",40,11},
    {"ギャ",41,8},{"ギュ",41,10},{"ギョ",41,12},{"ギェ",41,11},
    {"シャ",37,8},{"シュ",37,10},{"ショ",37,12},{"シェ",37,11},
    {"ジャ",33,8},{"ジュ",33,10},{"ジョ",33,12},{"ジェ",33,11},
    {"チャ",38,8},{"チュ",38,10},{"チョ",38,12},{"チェ",38,11},
    {"ニャ",46,8},{"ニュ",46,10},{"ニョ",46,12},{"ニェ",46,11},
    {"ヒャ",42,8},{"ヒュ",42,10},{"ヒョ",42,12},{"ヒェ",42,11},
    {"ビャ",43,8},{"ビュ",43,10},{"ビョ",43,12},{"ビェ",43,11},
    {"ピャ",44,8},{"ピュ",44,10},{"ピョ",44,12},{"ピェ",44,11},
    {"ミャ",45,8},{"ミュ",45,10},{"ミョ",45,12},{"ミェ",45,11},
    {"リャ",47,8},{"リュ",47,10},{"リョ",47,12},{"リェ",47,11},
    {"テャ",49,8},{"テュ",49,10},{"テョ",49,12},
    {"デャ",50,8},{"デュ",50,10},{"デョ",50,12},
    {"クァ",51,8},{"クィ",51,9},{"クェ",51,11},{"クォ",51,12},
    {"グァ",52,8},{"グィ",52,9},{"グェ",52,11},{"グォ",52,12},
    {"ン",0,35},{"ッ",0,36},
};

bool lookup_kana_phone(const std::string &m, uint8_t &onset, uint8_t &nuc)
{
    for (const auto &kp : kKanaToChibi) {
        if (m == kp.kana) {
            onset = kp.onset;
            nuc = kp.nuc;
            return true;
        }
    }
    return false;
}

} // namespace

void crf_inputs(const std::vector<char32_t> &text, const std::vector<Arc> &arcs,
                std::vector<uint8_t> &ids3, std::vector<float> &feats24)
{
    ids3.clear();
    feats24.clear();
    std::vector<std::string> mlist;
    for (const auto &a : arcs) {
        const Entry &e = a.entry;
        split_moras(e.reading, mlist);
        size_t n = mlist.size();
        uint8_t ctx = arc_context(a);
        char32_t first = (a.start < text.size()) ? text[a.start] : 0;
        char32_t fn = normalize_variant(first);
        bool is_kanji = (first >= 0x3400u && first <= 0x9FFFu) || (first >= 0x20000u && first <= 0x2FA1Fu) ||
                        (fn >= 0x3400u && fn <= 0x9FFFu) || (fn >= 0x20000u && fn <= 0x2FA1Fu);
        float width = float(std::min<size_t>(a.end - a.start, 6)) / 6.0f;
        size_t k = e.accent;
        size_t count = (n == 0) ? 1 : n;
        for (size_t idx = 0; idx < count; idx++) {
            const std::string &m = (n == 0) ? std::string() : mlist[idx];
            size_t i = idx + 1;
            uint8_t r0 = ctx, r1 = 0, r2 = 0;
            if (!m.empty()) {
                size_t p = 0;
                char32_t c1 = next_u32(m, p);
                if (c1 >= 0x30A0u && c1 - 0x30A0u < 256u) r1 = uint8_t(c1 - 0x30A0u);
                if (p < m.size()) {
                    char32_t c2 = next_u32(m, p);
                    if (c2 >= 0x30A0u && c2 - 0x30A0u < 256u) r2 = uint8_t(c2 - 0x30A0u);
                }
            }
            ids3.push_back(r0); ids3.push_back(r1); ids3.push_back(r2);
            float rem = (n == 0) ? -1.0f : float(std::min<size_t>(n - i, 8));
            bool is_gen = !(a.kind == ArcKind::Dict || a.kind == ArcKind::Patch ||
                            a.kind == ArcKind::Kana || a.kind == ArcKind::Pause);
            float f[24] = {
                bflag(i == 1),
                bflag(i == n),
                bflag(i <= 2),
                bflag(i + 1 >= n),
                float(std::min<size_t>(i, 8)) / 8.0f,
                rem / 8.0f,
                float(std::min<size_t>(n, 10)) / 10.0f,
                width,
                bflag(k == 0),
                bflag(k == i),
                bflag(k == i - 1 && k > 0),
                bflag(k == i + 1),
                bflag(k != 0 && i > k),
                bflag(e.join == 1),
                bflag(e.join == 2),
                bflag(e.join == 3),
                float(e.cost) / 15.0f,
                bflag(is_kanji),
                bflag(first >= U'ァ' && first <= U'ヺ'),
                bflag(a.kind == ArcKind::Pause),
                bflag(is_gen),
                bflag(m == "ン"),
                bflag(m == "ッ"),
                bflag(m == "ー"),
            };
            feats24.insert(feats24.end(), f, f + 24);
        }
    }
}

bool crf_decode(const std::vector<Arc> &arcs, const float *mora_scores5, size_t M,
                std::vector<Phrase> &phrases)
{
    phrases.clear();
    if (arcs.empty()) return true;

    std::vector<size_t> offsets;
    offsets.reserve(arcs.size() + 1);
    std::vector<std::string> mora_units;
    std::vector<std::string> tmp;
    for (const auto &a : arcs) {
        size_t first = mora_units.size();
        offsets.push_back(first);
        split_moras(a.entry.reading, tmp);
        for (auto &m : tmp) mora_units.push_back(std::move(m));
        if (mora_units.size() == first)
            mora_units.emplace_back();
    }
    offsets.push_back(mora_units.size());
    if (mora_units.size() != M)
        return false;

    std::vector<double> prefix(M + 1, 0.0);
    for (size_t i = 0; i < M; i++)
        prefix[i + 1] = prefix[i] + double(mora_scores5[i * 5 + 1]);

    std::vector<std::vector<MoraEdge>> edges(arcs.size());
    std::vector<uint16_t> legal;

    for (size_t start = 0; start < arcs.size(); start++) {
        const Arc &a = arcs[start];
        if (a.kind == ArcKind::Pause) {
            edges[start].push_back({start + 1, 0, 0, 0, 0.0});
            continue;
        }
        legal.clear();
        size_t first = offsets[start];
        size_t stop = first;
        uint16_t prior = a.entry.accent;
        double bias = 0.0;
        bool num_prior = (a.kind == ArcKind::Date || a.kind == ArcKind::Fraction) && a.entry.accent > 0;

        size_t jlim = std::min(start + MAX_WORDS, arcs.size());
        for (size_t j = start; j < jlim; j++) {
            if (arcs[j].kind == ArcKind::Pause) break;
            if (j != start) {
                const Entry &e = arcs[j].entry;
                num_prior = num_prior && (e.join == 1);
                bias += MERGE_BIAS[e.join & 3u];
                if (e.join == 2) prior = uint16_t((stop - first) + (e.accent > 0 ? e.accent : 1));
                else if (e.join == 3) prior = 0;
            }
            stop = offsets[j + 1];
            for (size_t idx = offsets[j]; idx < stop; idx++) {
                if (!is_special_mora(mora_units[idx]))
                    legal.push_back(uint16_t(idx + 1 - first));
            }
            auto push_k = [&](uint16_t k) {
                size_t lo = (k == 1) ? first : (first + 1);
                size_t hi = (k == 0) ? stop : (first + k);
                size_t last_m = stop - 1;
                double val = bias + double(mora_scores5[first * 5 + 0]) + (prefix[hi] - prefix[lo]);
                if (k == prior) val += 1.5 + double(mora_scores5[last_m * 5 + 3]);
                val += double(k == 0 ? mora_scores5[last_m * 5 + 4] : mora_scores5[(first + k - 1) * 5 + 2]);
                if (num_prior && j > start && k == prior) val += NUMERIC_NUCLEUS_BONUS;
                edges[start].push_back({j + 1, k, lo, hi, val});
            };
            push_k(0);
            for (uint16_t k : legal) push_k(k);
        }
    }

    std::vector<Cell> best(arcs.size() + 1);
    best[0].score = 0.0;
    mbr_viterbi(edges, M, best);

    size_t end = arcs.size();
    while (end != 0) {
        const Cell &c = best[end];
        if (arcs[c.start].kind != ArcKind::Pause) {
            Phrase ph;
            ph.start = arcs[c.start].start;
            ph.end = arcs[end - 1].end;
            ph.accent = c.nucleus;
            size_t m0 = offsets[c.start], m1 = offsets[end];
            ph.moras.reserve(m1 - m0);
            for (size_t m = m0; m < m1; m++) {
                ph.reading += mora_units[m];
                ph.moras.push_back(mora_units[m]);
            }
            ph.pitch.assign(ph.moras.size(), 2);
            if (!ph.pitch.empty()) ph.pitch[0] = 1;
            if (c.nucleus != 0 && c.nucleus <= ph.pitch.size()) {
                ph.pitch[c.nucleus - 1] = 3;
                for (size_t k = c.nucleus; k < ph.pitch.size(); k++) ph.pitch[k] = 0;
            }
            phrases.push_back(std::move(ph));
        }
        end = c.start;
    }
    std::reverse(phrases.begin(), phrases.end());
    return true;
}

// --- slash prior (slash.rs) ---
void slash_adjust(const std::vector<char32_t> &text, const std::vector<Arc> &arcs,
                  std::vector<double> &totals, const uint64_t *table, size_t table_len)
{
    if (!table || table_len == 0 || arcs.size() < 2) return;
    std::vector<uint64_t> keys;
    for (size_t i = 0; i + 1 < arcs.size(); i++) {
        const Arc &a = arcs[i], &b = arcs[i + 1];
        if (a.kind != ArcKind::Fraction || b.kind != ArcKind::Date ||
            a.start != b.start || a.end != b.end)
            continue;
        keys.clear();
        for (int side = 0; side < 2; side++) {
            bool left = (side == 0);
            uint64_t prefix = uint64_t(left ? 'L' : 'R') << 48;
            uint64_t prev = 0;
            int n = 0;
            for (size_t j = 0; j < 12; j++) {
                size_t pos;
                if (left) {
                    if (a.start < 1 + j) break;
                    pos = a.start - 1 - j;
                } else {
                    pos = a.end + j;
                    if (pos >= text.size()) break;
                }
                char32_t ch = text[pos];
                if (ch == U' ') continue;
                bool kanji = (ch >= 0x3400u && ch <= 0x9FFFu);
                if (!kanji && !(ch >= U'ぁ' && ch <= U'ヺ') && ch != U'ー') break;
                uint64_t c = uint64_t(ch);
                if (n < 3) {
                    prefix |= c << (32 - 16 * n);
                    keys.push_back(prefix);
                }
                n++;
                if (kanji) keys.push_back((uint64_t('K') << 48) | (c << 32));
                if (prev != 0) {
                    uint64_t x = left ? c : prev, y = left ? prev : c;
                    keys.push_back((uint64_t('W') << 48) | (x << 32) | (y << 16));
                }
                prev = c;
            }
        }
        std::sort(keys.begin(), keys.end());
        keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
        int32_t local = 0;
        for (uint64_t key : keys) {
            size_t lo = 0, hi = table_len;
            while (lo < hi) {
                size_t mid = lo + ((hi - lo) >> 1);
                if ((table[mid] >> 8) < key) lo = mid + 1;
                else hi = mid;
            }
            if (lo < table_len && (table[lo] >> 8) == key)
                local += int32_t(int8_t(table[lo] & 0xFFu));
        }
        if (local != 0) {
            double diff = totals[i + 1] - totals[i];
            if (diff < -4.0) diff = -4.0;
            if (diff > 4.0) diff = 4.0;
            double margin = double(local) / 24.0 + 0.15 * diff;
            double peak = std::max(totals[i], totals[i + 1]);
            totals[i] = peak - std::max(margin, 0.0);
            totals[i + 1] = peak + std::min(margin, 0.0);
        }
    }
}

// --- reading_prior (reading_prior.rs) ---
void reading_prior_adjust(const std::vector<char32_t> &text, const std::vector<Arc> &arcs,
                          std::vector<double> &scores, std::vector<size_t> &path,
                          const uint8_t *data, size_t len)
{
    if (!data || len < 20) return;
    uint16_t compounds;
    memcpy(&compounds, data + 18, 2);
    size_t n_orig = data[16], n_riv = data[17];
    const uint8_t *origs = data + 20;
    const uint8_t *rivs = origs + 2 * n_orig;
    const uint8_t *words = rivs + 3 * n_riv;
    const uint8_t *rows = words + 6 * size_t(compounds);
    size_t n_rows = (data + len - rows) / 4;

    for (size_t &chosen : path) {
        size_t index = chosen;
        const Arc &a = arcs[index];
        if (a.kind != ArcKind::Dict || a.end > a.start + 2 || !is_han_or_iter(text[a.start]))
            continue;
        if (a.end == a.start + 1 && !(a.entry.context >= 151 && a.entry.context <= 158)) {
            bool left = a.start > 0 && is_han_or_iter(text[a.start - 1]);
            bool right = a.end < text.size() && is_han_or_iter(text[a.end]);
            if (left == right) continue;
        }
        uint16_t code = uint16_t(text[a.start]);
        uint8_t ri = 0, rj = 0;
        bool found = false;
        if (a.end == a.start + 1) {
            size_t lo = 0, hi = n_rows;
            while (lo < hi) {
                size_t mid = lo + ((hi - lo) >> 1);
                uint16_t k; memcpy(&k, rows + mid * 4, 2);
                if (k < code) lo = mid + 1; else hi = mid;
            }
            if (lo < n_rows) {
                uint16_t k; memcpy(&k, rows + lo * 4, 2);
                if (k == code) { ri = rows[lo * 4 + 2]; rj = rows[lo * 4 + 3]; found = true; }
            }
        } else {
            char32_t second = text[a.start + 1];
            if (!is_han_or_iter(second)) continue;
            uint32_t pair = (uint32_t(code) << 16) | uint32_t(second);
            size_t lo = 0, hi = compounds;
            while (lo < hi) {
                size_t mid = lo + ((hi - lo) >> 1);
                uint32_t k; memcpy(&k, words + mid * 6, 4);
                if (k < pair) lo = mid + 1; else hi = mid;
            }
            if (lo < compounds) {
                uint32_t k; memcpy(&k, words + lo * 6, 4);
                if (k == pair) { ri = words[lo * 6 + 4]; rj = words[lo * 6 + 5]; found = true; }
            }
        }
        if (!found) continue;
        uint16_t old_mask, tgt_mask;
        memcpy(&old_mask, origs + 2 * ri, 2);
        memcpy(&tgt_mask, rivs + 3 * rj, 2);
        uint8_t q = rivs[3 * rj + 2];

        size_t first = index;
        while (first > 0 && arcs[first - 1].start == a.start &&
               arcs[first - 1].end == a.end && arcs[first - 1].kind == ArcKind::Dict)
            first--;
        if (index - first >= 16 || (old_mask & (1u << (index - first))) == 0)
            continue;
        double bonus = double(q) / 64.0;
        double limit = scores[index];
        double peak = limit;
        size_t end = first;
        while (end < arcs.size() && end - first < 16) {
            const Arc &riv = arcs[end];
            if (riv.start != a.start || riv.end != a.end || riv.kind != ArcKind::Dict) break;
            if ((tgt_mask & (1u << (end - first))) != 0 && scores[end] + bonus > peak) {
                peak = scores[end] + bonus;
                chosen = end;
            }
            end++;
        }
        if (chosen != index) {
            for (size_t k = first; k < end; k++) {
                double val = scores[k] + (((tgt_mask & (1u << (k - first))) != 0) ? bonus : 0.0);
                scores[k] = limit + (val - peak);
            }
        }
    }
}

// --- reading_adjacent (reading_adjacent.rs) ---
void reading_adjacent_adjust(const std::vector<char32_t> &text, const std::vector<Arc> &arcs,
                             const std::vector<double> &scores, std::vector<size_t> &path)
{
    std::vector<std::pair<size_t, size_t>> changes;
    for (size_t pos = 0; pos < path.size(); pos++) {
        size_t i = path[pos];
        const Arc &a = arcs[i];
        if (!adj_eligible(a) || !is_han_or_iter(text[a.start])) continue;
        bool left = a.start > 0 && is_han_or_iter(text[a.start - 1]);
        bool right = a.end < text.size() && is_han_or_iter(text[a.end]);
        if (left == right) continue;
        const Arc &adj = arcs[path[left ? (pos - 1) : (pos + 1)]];
        if (adj.kind != ArcKind::Dict || adj.entry.context == 2 ||
            (adj.entry.context >= 151 && adj.entry.context <= 158))
            continue;
        double comp = adj_sound(adj, text);
        double old = adj_sound(a, text) * comp;
        if (old >= 0.0 || (comp > 0.0 && a.entry.context != 1)) continue;
        size_t j = i;
        while (j > 0 && arcs[j - 1].start == a.start) j--;
        double best = scores[i] + 1.25 * old;
        size_t winner = i;
        while (j < arcs.size() && arcs[j].start == a.start) {
            if (adj_eligible(arcs[j])) {
                double pref = comp * adj_sound(arcs[j], text);
                double val = scores[j] + 1.25 * pref;
                if (pref > 0.0 && val > best) { winner = j; best = val; }
            }
            j++;
        }
        if (winner != i) changes.push_back({pos, winner});
    }
    for (auto [pos, w] : changes) path[pos] = w;
}

// --- bridge.mjs inferLongFlags ---
void infer_long_flags(const std::vector<char32_t> &text, const std::vector<Arc> &tokens,
                      const std::vector<Phrase> &phrases, std::vector<uint8_t> &flags)
{
    flags.clear();
    auto is_phrase_end = [&](uint32_t pos) {
        for (const auto &p : phrases) if (p.end == pos) return true;
        return false;
    };
    const Arc *prev_tok = nullptr;
    std::string prev_surf;
    std::string prev_last_mora;
    bool prev_hira_only = false;
    std::vector<std::string> moras;

    for (const auto &tok : tokens) {
        if (tok.entry.reading.empty()) {
            prev_tok = nullptr;
            prev_surf.clear();
            prev_last_mora.clear();
            prev_hira_only = false;
            continue;
        }
        split_moras(tok.entry.reading, moras);
        std::string surf;
        u32_slice_to_utf8(text.data() + tok.start, tok.end - tok.start, surf);

        bool is_foreign = true;
        bool is_hira_only = (tok.end > tok.start);
        for (uint32_t p = tok.start; p < tok.end; p++) {
            char32_t c = text[p];
            if (!((c >= 0x30A0u && c <= 0x30FFu) || (c >= 0x20u && c <= 0x7Eu)))
                is_foreign = false;
            if (!(c >= 0x3041u && c <= 0x3096u))
                is_hira_only = false;
        }
        bool is_wa_godan = (tok.end > tok.start && text[tok.end - 1] == U'う') &&
                           ends_with_any(surf, kWaGodanOu, sizeof(kWaGodanOu) / sizeof(kWaGodanOu[0]));
        bool is_non_ou = contains_any(surf, kNonLongOu, sizeof(kNonLongOu) / sizeof(kNonLongOu[0]));
        bool is_non_ei = contains_any(surf, kNonLongEi, sizeof(kNonLongEi) / sizeof(kNonLongEi[0]));
        bool same_phrase = (prev_tok != nullptr && prev_tok->end == tok.start && !is_phrase_end(prev_tok->end));

        for (size_t i = 0; i < moras.size(); i++) {
            bool is_long = false;
            const std::string &cur = moras[i];
            if (i == 0) {
                bool cross_vol = (surf == "う");
                bool non_coal_prev = (prev_surf == "を" || prev_surf == "の" || prev_surf == "と" || prev_surf == "も");
                bool cross_hira_ou = (tok.start < text.size() && text[tok.start] == U'う') &&
                                     is_hira_only && prev_hira_only && !non_coal_prev;
                if (same_phrase && cur == "ウ" &&
                    in_str_list(prev_last_mora, kORow, sizeof(kORow) / sizeof(kORow[0])) &&
                    (cross_vol || cross_hira_ou) &&
                    !ends_with_any(prev_surf, kWaGodanStemEnd, sizeof(kWaGodanStemEnd) / sizeof(kWaGodanStemEnd[0]))) {
                    is_long = true;
                }
            } else if (!is_foreign) {
                const std::string &prev = moras[i - 1];
                bool is_last = (i + 1 == moras.size());
                if (cur == "ウ" && in_str_list(prev, kORow, sizeof(kORow) / sizeof(kORow[0]))) {
                    if (!(is_last && is_wa_godan) && !is_non_ou) is_long = true;
                } else if (cur == "イ" && in_str_list(prev, kERow, sizeof(kERow) / sizeof(kERow[0]))) {
                    if (!is_non_ei) is_long = true;
                }
            }
            flags.push_back(is_long ? 1u : 0u);
        }
        prev_tok = &tok;
        prev_surf = std::move(surf);
        prev_last_mora = moras.empty() ? std::string() : moras.back();
        prev_hira_only = is_hira_only;
    }
}

// --- Direct emission of chibi-tts packed tokens ((phone_id << 2) | pitch) ---
int phrases_to_chibi_tokens(const std::vector<char32_t> &text, const std::vector<Arc> &tokens,
                            const std::vector<Phrase> &phrases,
                            uint8_t *out_tokens, int out_cap)
{
    if (phrases.empty() || !out_tokens || out_cap < 4)
        return 0;

    std::vector<uint8_t> long_flags;
    infer_long_flags(text, tokens, phrases, long_flags);
    size_t total_moras = 0;
    for (const auto &p : phrases) total_moras += p.moras.size();
    bool use_long = (long_flags.size() == total_moras);

    // Check pause positions
    std::vector<uint8_t> is_pause_pos(text.size(), 0);
    for (const auto &tok : tokens) {
        if (tok.kind == ArcKind::Pause) {
            bool has_punct = false;
            for (uint32_t k = tok.start; k < tok.end && k < text.size(); k++)
                if (is_pause_punct(text[k])) has_punct = true;
            if (has_punct) {
                for (uint32_t k = tok.start; k < tok.end && k < text.size(); k++)
                    is_pause_pos[k] = 1;
            }
        }
    }

    struct CleanPhrase {
        size_t raw_idx;
        std::vector<std::string> moras;
        uint16_t accent;
        bool has_pause_before;
    };
    std::vector<CleanPhrase> clean;
    size_t cursor = 0;
    for (size_t idx = 0; idx < phrases.size(); idx++) {
        const Phrase &p = phrases[idx];
        std::vector<std::string> ms;
        std::vector<uint8_t> ls;
        for (size_t i = 0; i < p.moras.size(); i++) {
            std::string m = p.moras[i];
            if (m == "ヵ") m = "カ";
            else if (m == "ヶ") m = "ガ";
            uint8_t lf = use_long ? long_flags[cursor++] : 0;
            if (!m.empty()) {
                ms.push_back(std::move(m));
                ls.push_back(lf);
            }
        }
        if (ms.empty()) continue;

        bool pause_before = false;
        if (!clean.empty()) {
            const Phrase &prev = phrases[clean.back().raw_idx];
            for (uint32_t pos = prev.end; pos < p.start && pos < text.size(); pos++) {
                if (is_pause_pos[pos] || is_pause_punct(text[pos])) {
                    pause_before = true;
                    break;
                }
            }
        }
        uint16_t acc = std::min<uint16_t>(p.accent, uint16_t(ms.size()));
        // Handle leading ー across non-pause boundary
        while (!ms.empty() && ms[0] == "ー") {
            if (acc > 0) acc--;
            if (!clean.empty() && !pause_before) {
                auto &pm = clean.back().moras;
                bool has_anchor = false;
                for (const auto &x : pm) if (x != "ッ" && x != "ー") has_anchor = true;
                if (has_anchor) pm.push_back("ー");
            }
            ms.erase(ms.begin());
            ls.erase(ls.begin());
        }
        // Apply spoken long vowels + drop unanchored ー
        std::vector<std::string> fms;
        bool seen_anchor = false;
        for (size_t i = 0; i < ms.size(); i++) {
            std::string m = (i > 0 && ls[i] && ms[i - 1] != "ッ") ? std::string("ー") : ms[i];
            if (m == "ー" && !seen_anchor) {
                if (acc > fms.size()) acc--;
                continue;
            }
            if (m != "ッ" && m != "ー") seen_anchor = true;
            fms.push_back(std::move(m));
        }
        if (fms.empty()) continue;
        clean.push_back({idx, std::move(fms), std::min<uint16_t>(acc, uint16_t(fms.size())), pause_before});
    }
    if (clean.empty()) return 0;

    // Sentence ending token: '_' (5), '?' (6), '!' (7)
    int ending = 5;
    for (size_t i = text.size(); i-- > 0;) {
        char32_t c = text[i];
        if (c == U' ' || c == U'\t' || c == U'\r' || c == U'\n') continue;
        if (c == U'?' || c == U'？') ending = 6;
        else if (c == U'!' || c == U'！') ending = 7;
        break;
    }

    int outN = 0;
    auto emit = [&](int id, int p) -> bool {
        if (outN >= out_cap) return false;
        out_tokens[outN++] = uint8_t((id << 2) | (p & 3));
        return true;
    };
    if (!emit(1, 0)) return -1; // <bos>

    for (size_t pi = 0; pi < clean.size(); pi++) {
        const auto &cp = clean[pi];
        if (pi > 0) {
            if (!emit(cp.has_pause_before ? 5 : 3, 0)) return -1; // _ or <sp>
        }
        bool next_boundary = (pi + 1 == clean.size()) || clean[pi + 1].has_pause_before;
        uint16_t acc = cp.accent;
        if (acc == cp.moras.size() && cp.moras.size() > 1 && next_boundary)
            acc = 0;

        uint8_t prev_vowel = 0;
        for (size_t mi = 0; mi < cp.moras.size(); mi++) {
            // Compute chibi-tts pitch: 1 = low (both initial and post-drop), 2 = high, 3 = nucleus
            int pitch;
            if (acc == 0) {
                pitch = (mi == 0) ? 1 : 2;
            } else if (acc == 1) {
                pitch = (mi == 0) ? 3 : 1;
            } else {
                if (mi == 0) pitch = 1;
                else if (mi + 1 < acc) pitch = 2;
                else if (mi + 1 == acc) pitch = 3;
                else pitch = 1;
            }

            const std::string &m = cp.moras[mi];
            if (m == "ー") {
                if (prev_vowel != 0) {
                    if (!emit(prev_vowel, pitch)) return -1;
                }
                continue;
            }
            uint8_t onset = 0, nuc = 0;
            if (!lookup_kana_phone(m, onset, nuc))
                continue;
            if (onset != 0 && !emit(onset, pitch)) return -1;
            if (!emit(nuc, pitch)) return -1;
            if (nuc >= 8 && nuc <= 12) prev_vowel = nuc;
            else if (nuc == 35) prev_vowel = 35; // N
        }
    }
    if (!emit(ending, 0) || !emit(2, 0)) return -1; // ending + <eos>
    return outN;
}

} // namespace lexibit
