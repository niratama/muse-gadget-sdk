/* SPDX-License-Identifier: Apache-2.0
 *
 * Flash-mmap VocabView, LOUDS LexiconView, and UTF-8/UTF-32/NFKC utilities.
 */
#include "lexibit_internal.h"

#include <algorithm>
#include <cstring>

namespace lexibit {

namespace {

inline uint32_t rd_u32(const uint8_t *p)
{
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

inline uint32_t rd_u24(const uint8_t *p)
{
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16);
}

// Halfwidth katakana (U+FF61..U+FF9F) -> fullwidth katakana base table.
constexpr char32_t kHwKana[63] = {
    U'。', U'「', U'」', U'、', U'・', U'ヲ', U'ァ', U'ィ', U'ゥ', U'ェ', U'ォ', U'ャ', U'ュ', U'ョ', U'ッ',
    U'ー', U'ア', U'イ', U'ウ', U'エ', U'オ', U'カ', U'キ', U'ク', U'ケ', U'コ', U'サ', U'シ', U'ス', U'セ',
    U'ソ', U'タ', U'チ', U'ツ', U'テ', U'ト', U'ナ', U'ニ', U'ヌ', U'ネ', U'ノ', U'ハ', U'ヒ', U'フ', U'ヘ',
    U'ホ', U'マ', U'ミ', U'ム', U'メ', U'モ', U'ヤ', U'ユ', U'ヨ', U'ラ', U'リ', U'ル', U'レ', U'ロ', U'ワ',
    U'ン', U'゛', U'゜',
};

char32_t apply_dakuten(char32_t base, bool semi)
{
    if (!semi) {
        if (base == U'ウ') return U'ヴ';
        if ((base >= U'カ' && base <= U'ト' && ((base - U'カ') % 2 == 0) && base != U'ッ') ||
            (base >= U'ハ' && base <= U'ホ' && ((base - U'ハ') % 3 == 0))) {
            return base + 1;
        }
        // Specific kana where stride is 2: カキクケコ(A-E), サシスセソ, タチツテト
        switch (base) {
        case U'カ': case U'キ': case U'ク': case U'ケ': case U'コ':
        case U'サ': case U'シ': case U'ス': case U'セ': case U'ソ':
        case U'タ': case U'チ': case U'ツ': case U'テ': case U'ト':
        case U'ハ': case U'ヒ': case U'フ': case U'ヘ': case U'ホ':
            return base + 1;
        default: break;
        }
    } else {
        switch (base) {
        case U'ハ': case U'ヒ': case U'フ': case U'ヘ': case U'ホ':
            return base + 2;
        default: break;
        }
    }
    return 0;
}

bool decode_utf8_one(const uint8_t *s, size_t n, size_t &i, char32_t &cp)
{
    uint8_t b0 = s[i];
    if (b0 < 0x80u) {
        cp = b0;
        i += 1;
        return true;
    }
    if (b0 < 0xC2u) {
        i += 1;
        return false;
    }
    if (b0 < 0xE0u) {
        if (i + 1 >= n || (s[i + 1] & 0xC0u) != 0x80u) { i += 1; return false; }
        cp = ((char32_t)(b0 & 0x1Fu) << 6) | (s[i + 1] & 0x3Fu);
        i += 2;
        return true;
    }
    if (b0 < 0xF0u) {
        if (i + 2 >= n || (s[i + 1] & 0xC0u) != 0x80u || (s[i + 2] & 0xC0u) != 0x80u) { i += 1; return false; }
        cp = ((char32_t)(b0 & 0x0Fu) << 12) | ((char32_t)(s[i + 1] & 0x3Fu) << 6) | (s[i + 2] & 0x3Fu);
        i += 3;
        return true;
    }
    if (b0 < 0xF5u) {
        if (i + 3 >= n || (s[i + 1] & 0xC0u) != 0x80u || (s[i + 2] & 0xC0u) != 0x80u || (s[i + 3] & 0xC0u) != 0x80u) {
            i += 1;
            return false;
        }
        cp = ((char32_t)(b0 & 0x07u) << 18) | ((char32_t)(s[i + 1] & 0x3Fu) << 12) |
             ((char32_t)(s[i + 2] & 0x3Fu) << 6) | (s[i + 3] & 0x3Fu);
        i += 4;
        return true;
    }
    i += 1;
    return false;
}

void decode_kana_bytes(const uint8_t *p, Str &dst)
{
    for (;;) {
        uint8_t raw = *p++;
        uint32_t cp = 0x30A0u + uint32_t(raw & 0x7Fu);
        dst.push_back(char(0xE3));
        dst.push_back(char(0x80u | ((cp >> 6) & 0x3Fu)));
        dst.push_back(char(0x80u | (cp & 0x3Fu)));
        if (raw & 0x80u)
            break;
    }
}

} // namespace

void append_u32_as_utf8(Str &dst, char32_t cp)
{
    if (cp < 0x80u) {
        dst.push_back(char(cp));
    } else if (cp < 0x800u) {
        dst.push_back(char(0xC0u | (cp >> 6)));
        dst.push_back(char(0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x10000u) {
        dst.push_back(char(0xE0u | (cp >> 12)));
        dst.push_back(char(0x80u | ((cp >> 6) & 0x3Fu)));
        dst.push_back(char(0x80u | (cp & 0x3Fu)));
    } else {
        dst.push_back(char(0xF0u | (cp >> 18)));
        dst.push_back(char(0x80u | ((cp >> 12) & 0x3Fu)));
        dst.push_back(char(0x80u | ((cp >> 6) & 0x3Fu)));
        dst.push_back(char(0x80u | (cp & 0x3Fu)));
    }
}

void u32_slice_to_utf8(const char32_t *p, size_t len, Str &dst)
{
    for (size_t i = 0; i < len; i++)
        append_u32_as_utf8(dst, p[i]);
}

void utf8_to_u32_nfkc(const char *s, size_t len, Vec<char32_t> &out)
{
    out.clear();
    const auto *u = reinterpret_cast<const uint8_t *>(s);
    size_t i = 0;
    while (i < len) {
        char32_t cp = 0;
        if (!decode_utf8_one(u, len, i, cp))
            continue;
        // Lightweight NFKC for Japanese TTS input:
        // - Fullwidth ASCII U+FF01..U+FF5E -> U+0021..U+007E
        // - Fullwidth space U+3000 -> U+0020
        // - Halfwidth katakana U+FF61..U+FF9F (+ combining dakuten/handakuten)
        // - Combining U+3099/U+309A onto preceding kana
        if (cp >= 0xFF01u && cp <= 0xFF5Eu) {
            cp = cp - 0xFF01u + 0x21u;
        } else if (cp == 0x3000u) {
            cp = U' ';
        } else if (cp >= 0xFF61u && cp <= 0xFF9Fu) {
            char32_t mapped = kHwKana[cp - 0xFF61u];
            if ((mapped == U'゛' || mapped == U'゜') && !out.empty()) {
                char32_t comb = apply_dakuten(out.back(), mapped == U'゜');
                if (comb != 0) {
                    out.back() = comb;
                    continue;
                }
            }
            cp = mapped;
        } else if ((cp == 0x3099u || cp == 0x309Au) && !out.empty()) {
            char32_t prev = out.back();
            bool is_hira = (prev >= U'ぁ' && prev <= U'ゖ');
            char32_t base = is_hira ? (prev + 96) : prev;
            char32_t comb = apply_dakuten(base, cp == 0x309Au);
            if (comb != 0) {
                out.back() = is_hira ? (comb - 96) : comb;
                continue;
            }
        } else if (cp == U'℃') {
            out.push_back(U'°');
            out.push_back(U'C');
            continue;
        } else if (cp == U'㎞') {
            out.push_back(U'k'); out.push_back(U'm'); continue;
        } else if (cp == U'㎝') {
            out.push_back(U'c'); out.push_back(U'm'); continue;
        } else if (cp == U'㎜') {
            out.push_back(U'm'); out.push_back(U'm'); continue;
        } else if (cp == U'㎏') {
            out.push_back(U'k'); out.push_back(U'g'); continue;
        } else if (cp == U'㎡') {
            out.push_back(U'm'); out.push_back(U'2'); continue;
        }
        out.push_back(cp);
    }
}

bool is_han(char32_t c) { return (c >= 0x3400u && c <= 0x9FFFu) || c == U'々'; }
bool is_kana(char32_t c)
{
    return (c >= U'ぁ' && c <= U'ゖ') || (c >= U'ァ' && c <= U'ヺ') || c == U'ー';
}
bool is_small_kana(char32_t c)
{
    switch (c) {
    case U'ぁ': case U'ぃ': case U'ぅ': case U'ぇ': case U'ぉ':
    case U'ゃ': case U'ゅ': case U'ょ': case U'ゎ':
    case U'ァ': case U'ィ': case U'ゥ': case U'ェ': case U'ォ':
    case U'ャ': case U'ュ': case U'ョ': case U'ヮ':
        return true;
    default:
        return false;
    }
}
bool is_ascii_alpha(char32_t c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
bool is_ascii_digit(char32_t c) { return c >= '0' && c <= '9'; }
bool is_ascii_upper(char32_t c) { return c >= 'A' && c <= 'Z'; }
bool is_ascii_lower(char32_t c) { return c >= 'a' && c <= 'z'; }
char32_t ascii_to_lower(char32_t c) { return is_ascii_upper(c) ? (c + ('a' - 'A')) : c; }

size_t mora_count(const Str &reading)
{
    const auto *u = reinterpret_cast<const uint8_t *>(reading.data());
    size_t n = reading.size(), i = 0, count = 0;
    bool base = false;
    while (i < n) {
        char32_t c = 0;
        if (!decode_utf8_one(u, n, i, c))
            continue;
        bool small = (c == U'ァ' || c == U'ィ' || c == U'ゥ' || c == U'ェ' || c == U'ォ' ||
                      c == U'ャ' || c == U'ュ' || c == U'ョ' || c == U'ヮ');
        if (!(base && small))
            count++;
        base = !small && c != U'ン' && c != U'ッ' && c != U'ー';
    }
    return count;
}

void split_moras(const Str &reading, Vec<Str> &out)
{
    out.clear();
    const auto *u = reinterpret_cast<const uint8_t *>(reading.data());
    size_t n = reading.size(), i = 0;
    while (i < n) {
        size_t start = i;
        char32_t c = 0;
        if (!decode_utf8_one(u, n, i, c))
            continue;
        bool small = (c == U'ァ' || c == U'ィ' || c == U'ゥ' || c == U'ェ' || c == U'ォ' ||
                      c == U'ャ' || c == U'ュ' || c == U'ョ' || c == U'ヮ');
        if (c >= U'ァ' && c <= U'ヺ' && !small && c != U'ン' && c != U'ッ' && i < n) {
            size_t peek_i = i;
            char32_t nxt = 0;
            if (decode_utf8_one(u, n, peek_i, nxt)) {
                bool nxt_small = (nxt == U'ァ' || nxt == U'ィ' || nxt == U'ゥ' || nxt == U'ェ' || nxt == U'ォ' ||
                                  nxt == U'ャ' || nxt == U'ュ' || nxt == U'ョ' || nxt == U'ヮ');
                if (nxt_small)
                    i = peek_i;
            }
        }
        out.emplace_back(reading.data() + start, i - start);
    }
}

// --- VocabView ---

bool VocabView::init(const uint8_t *base, size_t len)
{
    if (!base || len < 80)
        return false;
    const uint32_t *h = reinterpret_cast<const uint32_t *>(base);
    n_chars_ = h[0];
    n_parts_ = h[1];
    n_ids_   = h[2];
    n_ph_    = h[3];
    n_dec_   = h[4];
    n_pau_   = h[5];
    chars_cp_   = reinterpret_cast<const uint32_t *>(base + h[6]);
    chars_id_   = reinterpret_cast<const uint16_t *>(base + h[7]);
    parts_cp_   = reinterpret_cast<const uint32_t *>(base + h[8]);
    parts_id_   = reinterpret_cast<const uint16_t *>(base + h[9]);
    ids_cp_     = reinterpret_cast<const uint32_t *>(base + h[10]);
    ids_meta_   = reinterpret_cast<const uint32_t *>(base + h[11]);
    ids_pool_   = reinterpret_cast<const uint16_t *>(base + h[12]);
    ph_from_    = reinterpret_cast<const uint32_t *>(base + h[13]);
    ph_to_      = reinterpret_cast<const uint32_t *>(base + h[14]);
    dec_ranges_ = reinterpret_cast<const uint32_t *>(base + h[15]);
    pau_ranges_ = reinterpret_cast<const uint32_t *>(base + h[16]);
    return true;
}

static int bsearch_u32(const uint32_t *arr, uint32_t n, uint32_t key)
{
    uint32_t lo = 0, hi = n;
    while (lo < hi) {
        uint32_t mid = lo + ((hi - lo) >> 1);
        if (arr[mid] < key) lo = mid + 1;
        else hi = mid;
    }
    return (lo < n && arr[lo] == key) ? int(lo) : -1;
}

uint16_t VocabView::char_id(char32_t c) const
{
    int idx = bsearch_u32(chars_cp_, n_chars_, uint32_t(c));
    return idx >= 0 ? chars_id_[idx] : 0;
}

uint16_t VocabView::part_id(char32_t c) const
{
    int idx = bsearch_u32(parts_cp_, n_parts_, uint32_t(c));
    return idx >= 0 ? parts_id_[idx] : 0;
}

bool VocabView::has_ids(char32_t c) const
{
    return bsearch_u32(ids_cp_, n_ids_, uint32_t(c)) >= 0;
}

void VocabView::part_ids(char32_t c, Vec<uint16_t> &out) const
{
    int idx = bsearch_u32(ids_cp_, n_ids_, uint32_t(c));
    if (idx >= 0) {
        uint32_t meta = ids_meta_[idx];
        uint32_t off = meta >> 8;
        uint32_t cnt = meta & 0xFFu;
        out.insert(out.end(), ids_pool_ + off, ids_pool_ + off + cnt);
    } else {
        out.push_back(part_id(c));
    }
}

char32_t VocabView::phonetic(char32_t c) const
{
    int idx = bsearch_u32(ph_from_, n_ph_, uint32_t(c));
    return idx >= 0 ? char32_t(ph_to_[idx]) : 0;
}

static bool in_ranges(const uint32_t *ranges, uint32_t n, uint32_t c)
{
    uint32_t lo = 0, hi = n;
    while (lo < hi) {
        uint32_t mid = lo + ((hi - lo) >> 1);
        if (ranges[2 * mid + 1] < c) lo = mid + 1;
        else hi = mid;
    }
    return lo < n && c >= ranges[2 * lo];
}

bool VocabView::is_decimal(char32_t c) const { return in_ranges(dec_ranges_, n_dec_, uint32_t(c)); }
bool VocabView::is_pause(char32_t c) const { return in_ranges(pau_ranges_, n_pau_, uint32_t(c)); }

// --- LexiconView (flash-mmap LOUDS trie) ---

bool LexiconView::init(const uint8_t *base, size_t len)
{
    if (!base || len < 112)
        return false;
    orig_hdr_ = base;
    const uint32_t *h = reinterpret_cast<const uint32_t *>(base + 16);
    n_nodes_       = h[0];
    n_terms_       = h[1];
    n_recs_        = h[2];
    n_syms_        = h[3];
    n_bases_       = h[4];
    n_louds_words_ = h[5];
    n_sel0_        = h[6];
    n_term_words_  = h[7];
    payload_len_   = h[8];
    alpha_         = reinterpret_cast<const uint32_t *>(base + h[9]);
    root_          = reinterpret_cast<const uint32_t *>(base + h[10]);
    louds_         = reinterpret_cast<const uint64_t *>(base + h[11]);
    sel0_          = reinterpret_cast<const uint32_t *>(base + h[12]);
    term_          = reinterpret_cast<const uint64_t *>(base + h[13]);
    term_rank_     = reinterpret_cast<const uint32_t *>(base + h[14]);
    sym_           = reinterpret_cast<const uint16_t *>(base + h[15]);
    poff3_         = base + h[16];
    poff32_        = reinterpret_cast<const uint32_t *>(base + h[16]);
    payload_       = base + h[17];
    conn_          = reinterpret_cast<const int8_t *>(base + h[18]);
    bases_cp_      = reinterpret_cast<const uint32_t *>(base + h[19]);
    bases_off_     = reinterpret_cast<const uint32_t *>(base + h[20]);
    bases_pool_    = base + h[21];
    lex_flags_     = h[22];
    return n_nodes_ > 0 && n_syms_ > 0;
}

int LexiconView::find_sym(char32_t c) const
{
    return bsearch_u32(alpha_, n_syms_, uint32_t(c));
}

uint32_t LexiconView::select0(uint32_t z) const
{
    uint32_t bit = sel0_[z >> 6];
    uint32_t rem = z & 63u;
    if (rem == 0)
        return bit;
    bit++;
    uint32_t w = bit >> 6;
    uint32_t off = bit & 63u;
    uint64_t inv = (~louds_[w]) & (~0ULL << off);
    for (;;) {
        uint32_t pop = uint32_t(__builtin_popcountll(inv));
        if (rem <= pop) {
            for (uint32_t r = 1; r < rem; r++)
                inv &= (inv - 1);
            return (w << 6) + uint32_t(__builtin_ctzll(inv));
        }
        rem -= pop;
        w++;
        inv = ~louds_[w];
    }
}

int LexiconView::child(uint32_t node, char32_t c) const
{
    int sid = find_sym(c);
    if (sid < 0)
        return -1;
    if (node == 0) {
        uint32_t id = root_[sid];
        return id > 0 ? int(id) : -1;
    }
    uint32_t b0 = select0(node - 1) + 1u;
    uint32_t b1 = select0(node);
    if (b0 == b1)
        return -1;
    uint32_t first = (b0 - node) + 1u;
    uint32_t end = first + (b1 - b0);
    uint16_t key = uint16_t(sid);
    uint32_t lo = first, hi = end;
    while (lo < hi) {
        uint32_t mid = lo + ((hi - lo) >> 1);
        if (sym_[mid] < key) lo = mid + 1;
        else hi = mid;
    }
    return (lo < end && sym_[lo] == key) ? int(lo) : -1;
}

bool LexiconView::is_terminal(uint32_t node) const
{
    return ((term_[node >> 6] >> (node & 63u)) & 1ULL) != 0;
}

uint32_t LexiconView::term_rank(uint32_t node) const
{
    uint32_t w = node >> 6;
    uint32_t b = node & 63u;
    uint64_t mask = (b == 0) ? 0ULL : ((1ULL << b) - 1ULL);
    return term_rank_[w] + uint32_t(__builtin_popcountll(term_[w] & mask));
}

const uint8_t *LexiconView::term_payload_ptr(uint32_t ridx) const
{
    if ((lex_flags_ & 1u) == 0) {
        return payload_ + rd_u24(poff3_ + ridx * 3u);
    }
    const uint8_t *p = payload_ + poff32_[ridx >> 3];
    uint32_t rem = ridx & 7u;
    for (uint32_t s = 0; s < rem; s++) {
        for (;;) {
            uint8_t b0 = *p++;
            uint8_t b1 = *p++;
            p++; // b2 (ctx)
            if (((b1 >> 4) & 3u) == 0u) {
                while (!(*p++ & 0x80u)) {}
            }
            if ((b0 & 0x80u) == 0)
                break;
        }
    }
    return p;
}

void LexiconView::decode_record_reading(const char32_t *surf, size_t slen, uint8_t b1,
                                        const uint8_t *&p, const Str &prev_rd, Str &out) const
{
    uint8_t mode = (lex_flags_ & 1u) ? ((b1 >> 4) & 3u) : 0u;
    if (mode == 1u) {
        // RESTORE_BASE: reconstruct reading from surface + kanji base_reading
        out.clear();
        char32_t prev_c = 0;
        for (size_t i = 0; i < slen; i++) {
            char32_t c = surf[i];
            if (c == U'々' && prev_c != 0) c = prev_c;
            prev_c = c;
            if (c >= U'ぁ' && c <= U'ゖ') {
                append_u32_as_utf8(out, c + 96u);
            } else if ((c >= U'ァ' && c <= U'ヺ') || c == U'ー') {
                append_u32_as_utf8(out, c);
            } else if (c == U'・') {
                // skipped
            } else {
                int idx = bsearch_u32(bases_cp_, n_bases_, uint32_t(c));
                if (idx >= 0) {
                    const uint8_t *bp = bases_pool_ + bases_off_[idx];
                    for (;;) {
                        uint8_t raw = *bp++;
                        append_u32_as_utf8(out, 0x30A0u + char32_t(raw & 0x7Fu));
                        if (raw & 0x80u) break;
                    }
                }
            }
        }
        return;
    }
    if (mode == 2u) {
        out = prev_rd;
        return;
    }
    decode_kana_bytes(p, out);
    while (!(*p++ & 0x80u)) {}
    uint8_t trim = (lex_flags_ & 1u) ? ((b1 >> 6) & 3u) : 0u;
    if (trim > 0 && trim <= slen) {
        for (size_t i = slen - trim; i < slen; i++) {
            char32_t c = surf[i];
            if (c >= U'ぁ' && c <= U'ゖ') c += 96u;
            append_u32_as_utf8(out, c);
        }
    }
}

void LexiconView::append_node_records(uint32_t node, const char32_t *text, uint32_t start, uint32_t end,
                                      Vec<Entry> &out) const
{
    uint32_t ridx = term_rank(node);
    const uint8_t *p = term_payload_ptr(ridx);
    Str prev_rd;
    for (;;) {
        uint8_t b0 = *p++;
        uint8_t b1 = *p++;
        uint8_t b2 = *p++;
        Entry e;
        e.start = start;
        e.end = end;
        e.accent = b0 & 31u;
        e.join = (b0 >> 5) & 3u;
        e.cost = b1 & 15u;
        e.context = b2;
        decode_record_reading(text + start, size_t(end - start), b1, p, prev_rd, e.reading);
        prev_rd = e.reading;
        out.push_back(std::move(e));
        if ((b0 & 0x80u) == 0)
            break;
    }
}

void LexiconView::matches(const char32_t *text, size_t n, size_t start,
                          Vec<Entry> &out) const
{
    uint32_t node = 0;
    for (size_t i = start; i < n; i++) {
        int nxt = child(node, text[i]);
        if (nxt < 0)
            break;
        node = uint32_t(nxt);
        if (is_terminal(node)) {
            append_node_records(node, text, uint32_t(start), uint32_t(i + 1), out);
        }
    }
}

Str LexiconView::base_reading(char32_t c) const
{
    int idx = bsearch_u32(bases_cp_, n_bases_, uint32_t(c));
    if (idx < 0)
        return {};
    Str out;
    decode_kana_bytes(bases_pool_ + bases_off_[idx], out);
    return out;
}

uint16_t LexiconView::mixed_accent(const char32_t *word2, const Entry &e) const
{
    if (!(word2[0] >= 0x3400u && word2[0] <= 0x9FFFu) ||
        !(word2[1] >= 0x3400u && word2[1] <= 0x9FFFu) ||
        e.reading.size() < 9 || e.reading.size() > 24 || (e.reading.size() % 3) != 0) {
        return e.accent;
    }
    char32_t kana[8];
    size_t n = e.reading.size() / 3;
    const auto *u = reinterpret_cast<const uint8_t *>(e.reading.data());
    size_t pos = 0;
    for (size_t i = 0; i < n; i++) {
        char32_t c = 0;
        if (!decode_utf8_one(u, e.reading.size(), pos, c) || c < U'ァ' || c > U'ヶ')
            return e.accent;
        kana[i] = c - 0x60u;
    }
    auto votes = [&](const char32_t *form, size_t flen) -> uint16_t {
        uint32_t node = 0;
        for (size_t k = 0; k < flen; k++) {
            int nxt = child(node, form[k]);
            if (nxt < 0)
                return 0;
            node = uint32_t(nxt);
        }
        if (!is_terminal(node))
            return 0;
        uint32_t ridx = term_rank(node);
        const uint8_t *p = term_payload_ptr(ridx);
        uint16_t mask = 0;
        Str prev_rd, cur_rd;
        for (;;) {
            uint8_t b0 = *p++;
            uint8_t b1 = *p++;
            uint8_t b2 = *p++;
            uint16_t acc = b0 & 31u;
            uint8_t join = (b0 >> 5) & 3u;
            decode_record_reading(form, flen, b1, p, prev_rd, cur_rd);
            prev_rd = cur_rd;
            if (join == e.join && b2 == e.context && cur_rd == e.reading && acc < 16)
                mask |= uint16_t(1u << acc);
            if ((b0 & 0x80u) == 0)
                break;
        }
        return mask;
    };

    uint16_t found = 0;
    for (size_t i = 1; i < n; i++) {
        char32_t form[8];
        memcpy(form, kana, n * sizeof(char32_t));
        form[i - 1] = word2[0];
        uint16_t left = votes(form + (i - 1), n - (i - 1));
        if (left != 0) {
            memcpy(form, kana, n * sizeof(char32_t));
            form[i] = word2[1];
            uint16_t right = votes(form, i + 1);
            if (right != 0)
                found |= (left | right);
        }
    }
    if (found != 0 && (found & (found - 1)) == 0)
        return uint16_t(__builtin_ctz(found));
    return e.accent;
}

} // namespace lexibit
