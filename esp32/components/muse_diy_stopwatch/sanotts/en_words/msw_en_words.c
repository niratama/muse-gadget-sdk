/* SPDX-License-Identifier: Apache-2.0
 *
 * museStopWatch: front-coded English-word to katakana preprocessor.
 * Runs ahead of text2mecab() / OpenJTalk so common English words and phrases
 * are spoken naturally instead of spelled out letter-by-letter.
 */
#include "msw_en_words.h"
#include "msw_en_words_data.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define MAX_KEY_LEN 63
#define MAX_PHRASE_WORDS 4
#define MAX_SEGMENTS 12

static inline bool is_upper(char c) { return c >= 'A' && c <= 'Z'; }
static inline bool is_lower(char c) { return c >= 'a' && c <= 'z'; }
static inline bool is_alpha(char c) { return is_upper(c) || is_lower(c); }
static inline bool is_digit(char c) { return c >= '0' && c <= '9'; }
static inline bool is_alnum(char c) { return is_alpha(c) || is_digit(c); }
static inline char to_lower(char c) { return is_upper(c) ? (char)(c + ('a' - 'A')) : c; }

static int cmp_key(const char *a, size_t alen, const char *b, size_t blen)
{
    size_t n = alen < blen ? alen : blen;
    int r = n ? memcmp(a, b, n) : 0;
    if (r != 0) {
        return r;
    }
    return alen < blen ? -1 : (alen > blen ? 1 : 0);
}

/* Compare key against the first (unshared) key stored at blob offset off. */
static int cmp_block_head(uint32_t off, const char *key, size_t key_len)
{
    const uint8_t *p = kEnWordBlob + off;
    size_t i = 0;
    for (;;) {
        uint8_t raw = *p++;
        uint8_t ch = raw & 0x7Fu;
        if (i < key_len) {
            uint8_t kc = (uint8_t)key[i];
            if (ch != kc) {
                return ch < kc ? -1 : 1;
            }
        } else {
            return 1; /* block head is longer than key */
        }
        i++;
        if (raw & 0x80u) {
            return i < key_len ? -1 : 0;
        }
    }
}

/* Decode 1-byte katakana codes (0x01..0x5F, last byte | 0x80) to UTF-8. */
static int decode_kana(const uint8_t *p, char *out, size_t out_cap)
{
    size_t pos = 0;
    for (;;) {
        uint8_t raw = *p++;
        uint32_t cp = 0x30A0u + (uint32_t)(raw & 0x7Fu);
        if (pos + 3 > out_cap) {
            return -1;
        }
        out[pos++] = (char)0xE3;
        out[pos++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[pos++] = (char)(0x80u | (cp & 0x3Fu));
        if (raw & 0x80u) {
            return (int)pos;
        }
    }
}

int msw_en_words_lookup(const char *key, size_t key_len, char *out, size_t out_cap)
{
    if (!key || key_len == 0 || key_len > MAX_KEY_LEN || !out) {
        return 0;
    }

    /* Binary search for the last block whose first key <= key. */
    int lo = 0;
    int hi = (int)MSW_EN_WORDS_BLOCKS - 1;
    int blk = -1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        int c = cmp_block_head(kEnWordBlockOff[mid], key, key_len);
        if (c <= 0) {
            blk = mid;
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    if (blk < 0) {
        return 0;
    }

    const uint8_t *p = kEnWordBlob + kEnWordBlockOff[blk];
    const uint8_t *end = kEnWordBlob + kEnWordBlockOff[blk + 1];
    char cur[MAX_KEY_LEN + 1];
    size_t cur_len = 0;
    int idx = 0;

    while (p < end) {
        if (idx > 0) {
            uint8_t shared = *p++;
            cur_len = shared <= MAX_KEY_LEN ? shared : MAX_KEY_LEN;
        } else {
            cur_len = 0;
        }
        for (;;) {
            uint8_t raw = *p++;
            if (cur_len < MAX_KEY_LEN) {
                cur[cur_len++] = (char)(raw & 0x7Fu);
            }
            if (raw & 0x80u) {
                break;
            }
        }
        int c = cmp_key(cur, cur_len, key, key_len);
        if (c == 0) {
            return decode_kana(p, out, out_cap);
        }
        if (c > 0) {
            return 0;
        }
        while (p < end && !(*p++ & 0x80u)) {
        }
        idx++;
    }
    return 0;
}

static bool append_raw(char *dst, size_t *pos, size_t cap, const char *s, size_t n)
{
    if (*pos + n + 1 > cap) {
        return false;
    }
    if (n) {
        memcpy(dst + *pos, s, n);
        *pos += n;
    }
    return true;
}

/* Lowercase s[0..n) and look it up; if found, append katakana to dst.
 * Returns 1 if matched & appended, 0 if not found, -1 on output overflow. */
static int try_emit_lower(const char *s, size_t n, char *dst, size_t *pos, size_t cap)
{
    if (n == 0 || n > MAX_KEY_LEN) {
        return 0;
    }
    char low[MAX_KEY_LEN];
    for (size_t i = 0; i < n; i++) {
        low[i] = to_lower(s[i]);
    }
    if (*pos + 1 >= cap) {
        return -1;
    }
    int r = msw_en_words_lookup(low, n, dst + *pos, cap - *pos - 1);
    if (r < 0) {
        return -1;
    }
    if (r > 0) {
        *pos += (size_t)r;
        return 1;
    }
    return 0;
}

static int probe_lower(const char *s, size_t n)
{
    if (n == 0 || n > MAX_KEY_LEN) {
        return 0;
    }
    char low[MAX_KEY_LEN];
    char tmp[192];
    for (size_t i = 0; i < n; i++) {
        low[i] = to_lower(s[i]);
    }
    return msw_en_words_lookup(low, n, tmp, sizeof(tmp)) > 0 ? 1 : 0;
}

/* Scan a single token [A-Za-z0-9]+ with optional internal hyphens. */
static size_t scan_token_end(const char *src, size_t len, size_t start)
{
    size_t i = start;
    while (i < len) {
        if (is_alnum(src[i])) {
            i++;
        } else if (src[i] == '-' && i > start && i + 1 < len && is_alnum(src[i + 1])) {
            i++;
        } else {
            break;
        }
    }
    return i;
}

/* Try CamelCase splitting on pure-alpha token s[0..n).
 * Uses greedy longest-match across CamelCase boundaries (e.g. Muse|StopWatch).
 * Returns 1 if emitted, 0 if no CamelCase match, -1 on overflow. */
static int try_emit_camelcase(const char *s, size_t n, char *dst, size_t *pos, size_t cap)
{
    if (n < 5) {
        return 0;
    }
    for (size_t i = 0; i < n; i++) {
        if (!is_alpha(s[i])) {
            return 0;
        }
    }

    size_t cuts[MAX_SEGMENTS + 1];
    int nseg = 0;
    cuts[nseg++] = 0;
    for (size_t i = 1; i < n && nseg < MAX_SEGMENTS; i++) {
        bool boundary = false;
        if (is_lower(s[i - 1]) && is_upper(s[i])) {
            boundary = true;
        } else if (is_upper(s[i - 1]) && is_upper(s[i]) && i + 1 < n && is_lower(s[i + 1])) {
            boundary = true;
        }
        if (boundary) {
            cuts[nseg++] = i;
        }
    }
    if (nseg < 2) {
        return 0;
    }
    cuts[nseg] = n;

    /* Check whether at least one greedy group matches. */
    bool any_hit = false;
    for (int a = 0; a < nseg;) {
        int matched_b = -1;
        for (int b = nseg; b > a; b--) {
            if (a == 0 && b == nseg) {
                continue; /* whole word already tried */
            }
            if (probe_lower(s + cuts[a], cuts[b] - cuts[a])) {
                matched_b = b;
                break;
            }
        }
        if (matched_b > 0) {
            any_hit = true;
            a = matched_b;
        } else {
            a++;
        }
    }
    if (!any_hit) {
        return 0;
    }

    for (int a = 0; a < nseg;) {
        int matched_b = -1;
        for (int b = nseg; b > a; b--) {
            if (a == 0 && b == nseg) {
                continue;
            }
            int r = try_emit_lower(s + cuts[a], cuts[b] - cuts[a], dst, pos, cap);
            if (r < 0) {
                return -1;
            }
            if (r > 0) {
                matched_b = b;
                break;
            }
        }
        if (matched_b > 0) {
            a = matched_b;
        } else {
            if (!append_raw(dst, pos, cap, s + cuts[a], cuts[a + 1] - cuts[a])) {
                return -1;
            }
            a++;
        }
    }
    return 1;
}

/* Try expanding a single non-hyphenated token (whole -> alpha+digits -> CamelCase).
 * Returns 1 if expanded, 0 if unchanged, -1 on overflow. */
static int try_emit_simple(const char *s, size_t n, char *dst, size_t *pos, size_t cap)
{
    int r = try_emit_lower(s, n, dst, pos, cap);
    if (r != 0) {
        return r;
    }

    /* Leading alpha run followed by digits (e.g. iPhone15, Python3). */
    size_t alpha_n = 0;
    while (alpha_n < n && is_alpha(s[alpha_n])) {
        alpha_n++;
    }
    if (alpha_n >= 3 && alpha_n < n) {
        bool rest_digits = true;
        for (size_t k = alpha_n; k < n; k++) {
            if (!is_digit(s[k])) {
                rest_digits = false;
                break;
            }
        }
        if (rest_digits) {
            r = try_emit_lower(s, alpha_n, dst, pos, cap);
            if (r < 0) {
                return -1;
            }
            if (r > 0) {
                if (!append_raw(dst, pos, cap, s + alpha_n, n - alpha_n)) {
                    return -1;
                }
                return 1;
            }
        }
    }

    return try_emit_camelcase(s, n, dst, pos, cap);
}

int msw_en_words_expand(const char *src, size_t src_len, char *dst, size_t dst_cap)
{
    if (!dst || dst_cap == 0) {
        return -1;
    }
    if (!src || src_len == 0) {
        dst[0] = '\0';
        return 0;
    }

    /* Fast path: pure non-ASCII text needs no dictionary scan. */
    bool has_alpha = false;
    for (size_t i = 0; i < src_len; i++) {
        if (is_alpha(src[i])) {
            has_alpha = true;
            break;
        }
    }
    if (!has_alpha) {
        if (src_len + 1 > dst_cap) {
            return -1;
        }
        memcpy(dst, src, src_len);
        dst[src_len] = '\0';
        return (int)src_len;
    }

    size_t pos = 0;
    size_t i = 0;
    while (i < src_len) {
        if (!is_alpha(src[i]) || (i > 0 && is_alnum(src[i - 1]))) {
            if (!append_raw(dst, &pos, dst_cap, src + i, 1)) {
                return -1;
            }
            i++;
            continue;
        }

        /* Collect up to MAX_PHRASE_WORDS space-separated ASCII tokens. */
        size_t w_start[MAX_PHRASE_WORDS] = { 0 };
        size_t w_end[MAX_PHRASE_WORDS] = { 0 };
        int nw = 0;
        size_t cur = i;
        while (nw < MAX_PHRASE_WORDS && cur < src_len && is_alpha(src[cur])) {
            w_start[nw] = cur;
            w_end[nw] = scan_token_end(src, src_len, cur);
            cur = w_end[nw];
            nw++;
            if (cur + 1 < src_len && src[cur] == ' ' && is_alpha(src[cur + 1])) {
                cur++;
            } else {
                break;
            }
        }

        /* 1. Multi-word phrase longest match (e.g. "thank you", "google docs"). */
        bool done = false;
        for (int k = nw; k >= 2; k--) {
            size_t span = w_end[k - 1] - w_start[0];
            int r = try_emit_lower(src + w_start[0], span, dst, &pos, dst_cap);
            if (r < 0) {
                return -1;
            }
            if (r > 0) {
                i = w_end[k - 1];
                done = true;
                break;
            }
        }
        if (done) {
            continue;
        }

        /* 2. Single token (whole, alpha+digits, or CamelCase). */
        const char *tok = src + w_start[0];
        size_t tok_len = w_end[0] - w_start[0];
        int r = try_emit_simple(tok, tok_len, dst, &pos, dst_cap);
        if (r < 0) {
            return -1;
        }
        if (r > 0) {
            i = w_end[0];
            continue;
        }

        /* 3. Hyphen-separated compound fallback (e.g. "real-time", "open-source"). */
        if (memchr(tok, '-', tok_len) != NULL) {
            size_t seg_s[MAX_SEGMENTS];
            size_t seg_e[MAX_SEGMENTS];
            int nseg = 0;
            size_t p = 0;
            while (p < tok_len && nseg < MAX_SEGMENTS) {
                size_t s0 = p;
                while (p < tok_len && tok[p] != '-') {
                    p++;
                }
                seg_s[nseg] = s0;
                seg_e[nseg] = p;
                nseg++;
                if (p < tok_len && tok[p] == '-') {
                    p++;
                }
            }
            size_t saved_pos = pos;
            bool any_hit = false;
            bool prev_hit = false;
            for (int s = 0; s < nseg; s++) {
                size_t slen = seg_e[s] - seg_s[s];
                size_t before = pos;
                /* Emit hyphen tentatively if previous was raw; remove if both sides match. */
                if (s > 0 && !prev_hit) {
                    if (!append_raw(dst, &pos, dst_cap, "-", 1)) {
                        return -1;
                    }
                }
                size_t after_hyph = pos;
                int sr = try_emit_simple(tok + seg_s[s], slen, dst, &pos, dst_cap);
                if (sr < 0) {
                    return -1;
                }
                if (sr > 0) {
                    any_hit = true;
                    prev_hit = true;
                } else {
                    if (s > 0 && prev_hit) {
                        /* Previous matched katakana, current is raw: insert separator space. */
                        pos = before;
                        if (!append_raw(dst, &pos, dst_cap, " ", 1)) {
                            return -1;
                        }
                    } else {
                        pos = after_hyph;
                    }
                    if (!append_raw(dst, &pos, dst_cap, tok + seg_s[s], slen)) {
                        return -1;
                    }
                    prev_hit = false;
                }
            }
            if (any_hit) {
                i = w_end[0];
                continue;
            }
            pos = saved_pos;
        }

        /* 4. Unmatched token: pass through unchanged to OpenJTalk. */
        if (!append_raw(dst, &pos, dst_cap, tok, tok_len)) {
            return -1;
        }
        i = w_end[0];
    }

    dst[pos] = '\0';
    return (int)pos;
}
