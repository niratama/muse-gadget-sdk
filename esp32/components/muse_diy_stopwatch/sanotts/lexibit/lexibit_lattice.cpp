/* SPDX-License-Identifier: Apache-2.0
 *
 * Character-indexed DAG lattice builder, variant normalization, romaji &
 * rule-based English G2P fallback, and connection-matrix Viterbi scoring.
 * Ported from sizumita/lexibit-yomi lattice.rs.
 */
#include "lexibit_internal.h"
#include "msw_en_words.h"

#include <algorithm>
#include <climits>
#include <cstring>

namespace lexibit {

namespace {

const char *const kLetters[26] = {
    "エー", "ビー", "シー", "ディー", "イー", "エフ", "ジー", "エイチ", "アイ", "ジェー",
    "ケー", "エル", "エム", "エヌ", "オー", "ピー", "キュー", "アール", "エス", "ティー",
    "ユー", "ブイ", "ダブリュー", "エックス", "ワイ", "ゼット"
};

struct RomajiPair { const char *k; const char *v; };
constexpr RomajiPair kRomaji[] = {
    {"a","ア"},{"i","イ"},{"u","ウ"},{"e","エ"},{"o","オ"},
    {"ka","カ"},{"ki","キ"},{"ku","ク"},{"ke","ケ"},{"ko","コ"},
    {"sa","サ"},{"shi","シ"},{"si","シ"},{"su","ス"},{"se","セ"},{"so","ソ"},
    {"ta","タ"},{"chi","チ"},{"ti","チ"},{"tsu","ツ"},{"tu","ツ"},{"te","テ"},{"to","ト"},
    {"na","ナ"},{"ni","ニ"},{"nu","ヌ"},{"ne","ネ"},{"no","ノ"},
    {"ha","ハ"},{"hi","ヒ"},{"fu","フ"},{"hu","フ"},{"he","ヘ"},{"ho","ホ"},
    {"ma","マ"},{"mi","ミ"},{"mu","ム"},{"me","メ"},{"mo","モ"},
    {"ya","ヤ"},{"yu","ユ"},{"yo","ヨ"},
    {"ra","ラ"},{"ri","リ"},{"ru","ル"},{"re","レ"},{"ro","ロ"},
    {"wa","ワ"},{"wo","ヲ"},
    {"ga","ガ"},{"gi","ギ"},{"gu","グ"},{"ge","ゲ"},{"go","ゴ"},
    {"za","ザ"},{"ji","ジ"},{"zi","ジ"},{"zu","ズ"},{"ze","ゼ"},{"zo","ゾ"},
    {"da","ダ"},{"di","ヂ"},{"du","ヅ"},{"de","デ"},{"do","ド"},
    {"ba","バ"},{"bi","ビ"},{"bu","ブ"},{"be","ベ"},{"bo","ボ"},
    {"pa","パ"},{"pi","ピ"},{"pu","プ"},{"pe","ペ"},{"po","ポ"},
    {"kya","キャ"},{"kyu","キュ"},{"kyo","キョ"},
    {"sha","シャ"},{"shu","シュ"},{"sho","ショ"},
    {"sya","シャ"},{"syu","シュ"},{"syo","ショ"},
    {"cha","チャ"},{"chu","チュ"},{"cho","チョ"},
    {"tya","チャ"},{"tyu","チュ"},{"tyo","チョ"},
    {"nya","ニャ"},{"nyu","ニュ"},{"nyo","ニョ"},
    {"hya","ヒャ"},{"hyu","ヒュ"},{"hyo","ヒョ"},
    {"mya","ミャ"},{"myu","ミュ"},{"myo","ミョ"},
    {"rya","リャ"},{"ryu","リュ"},{"ryo","リョ"},
    {"gya","ギャ"},{"gyu","ギュ"},{"gyo","ギョ"},
    {"ja","ジャ"},{"ju","ジュ"},{"jo","ジョ"},
    {"zya","ジャ"},{"zyu","ジュ"},{"zyo","ジョ"},
    {"bya","ビャ"},{"byu","ビュ"},{"byo","ビョ"},
    {"pya","ピャ"},{"pyu","ピュ"},{"pyo","ピョ"},
};

char32_t to_katakana(char32_t c)
{
    return (c >= U'ぁ' && c <= U'ゖ') ? (c + 96) : c;
}

char32_t voice_kana(char32_t c)
{
    switch (c) {
    case U'カ': case U'キ': case U'ク': case U'ケ': case U'コ':
    case U'サ': case U'シ': case U'ス': case U'セ': case U'ソ':
    case U'タ': case U'チ': case U'ツ': case U'テ': case U'ト':
    case U'ハ': case U'ヒ': case U'フ': case U'ヘ': case U'ホ':
        return c + 1;
    case U'ウ': return U'ヴ';
    default: return c;
    }
}

char32_t unvoice_kana(char32_t c)
{
    switch (c) {
    case U'ガ': case U'ギ': case U'グ': case U'ゲ': case U'ゴ':
    case U'ザ': case U'ジ': case U'ズ': case U'ゼ': case U'ゾ':
    case U'ダ': case U'ヂ': case U'ヅ': case U'デ': case U'ド':
    case U'バ': case U'ビ': case U'ブ': case U'ベ': case U'ボ':
        return c - 1;
    case U'パ': case U'ピ': case U'プ': case U'ペ': case U'ポ':
        return c - 2;
    case U'ヴ': return U'ウ';
    default: return c;
    }
}

Entry make_entry(uint32_t start, uint32_t end, std::string reading, uint16_t accent = 0)
{
    Entry e;
    e.start = start;
    e.end = end;
    e.reading = std::move(reading);
    e.accent = accent;
    return e;
}

std::string fallback_reading(char32_t c, const LexiconView &lex, const VocabView &v)
{
    char32_t nc = normalize_variant(c);
    std::string k = lex.base_reading(c);
    if (!k.empty()) return k;
    if (nc != c) {
        k = lex.base_reading(nc);
        if (!k.empty()) return k;
    }
    if (char32_t ph = v.phonetic(c)) {
        k = lex.base_reading(ph);
        if (!k.empty()) return k;
    }
    if (nc != c) {
        if (char32_t ph = v.phonetic(nc)) {
            k = lex.base_reading(ph);
            if (!k.empty()) return k;
        }
    }
    if (is_ascii_alpha(nc))
        return kLetters[ascii_to_lower(nc) - 'a'];
    return {};
}

bool ends_with(const std::string &s, const char *suf)
{
    size_t n = strlen(suf);
    return s.size() >= n && memcmp(s.data() + s.size() - n, suf, n) == 0;
}

bool romaji_convert(const char32_t *word, size_t n, std::string &kana)
{
    if (n < 5 || n > 64)
        return false;
    bool tail_lower = true, all_upper = true;
    for (size_t i = 0; i < n; i++) {
        if (i >= 1 && !is_ascii_lower(word[i])) tail_lower = false;
        if (!is_ascii_upper(word[i])) all_upper = false;
    }
    if (!tail_lower && !all_upper)
        return false;
    std::string lower;
    lower.reserve(n);
    for (size_t i = 0; i < n; i++)
        lower.push_back(char(ascii_to_lower(word[i])));

    kana.clear();
    size_t pos = 0;
    int onsets = 0, vowels = 0;
    while (pos < lower.size()) {
        char c = lower[pos];
        char nxt = (pos + 1 < lower.size()) ? lower[pos + 1] : 0;
        const char *special = nullptr;
        if ((c == 'n' && nxt != 'a' && nxt != 'i' && nxt != 'u' && nxt != 'e' && nxt != 'o' && nxt != 'y') ||
            (c == 'm' && (nxt == 'b' || nxt == 'm' || nxt == 'p'))) {
            special = "ン";
        } else if ((c == nxt && (c == 'k' || c == 's' || c == 't' || c == 'p' || c == 'c' || c == 'h')) ||
                   (pos + 3 <= lower.size() && memcmp(lower.data() + pos, "tch", 3) == 0)) {
            special = "ッ";
        }
        if (special) {
            if (kana.empty() || ends_with(kana, "ン") || ends_with(kana, "ッ"))
                return false;
            kana += special;
            pos++;
            continue;
        }
        bool matched = false;
        for (const auto &rp : kRomaji) {
            size_t kl = strlen(rp.k);
            if (pos + kl <= lower.size() && memcmp(lower.data() + pos, rp.k, kl) == 0) {
                kana += rp.v;
                if (kl == 1) {
                    if (++vowels > 2) return false;
                } else {
                    vowels = 0;
                    onsets++;
                }
                pos += kl;
                matched = true;
                break;
            }
        }
        if (!matched)
            return false;
    }
    return onsets >= 2;
}

bool latin_parts(const char32_t *word, size_t n, uint32_t base_off,
                 std::vector<std::vector<Entry>> &hits, const LexiconView &lex)
{
    if (n < 5 || n > 256)
        return false;
    std::vector<char32_t> lower(n);
    bool fold = false, caps = true;
    for (size_t i = 0; i < n; i++) {
        lower[i] = ascii_to_lower(word[i]);
        if (lower[i] != word[i]) fold = true;
        if (!is_ascii_upper(word[i])) caps = false;
    }
    size_t limit = n;
    std::vector<size_t> lengths(n + 1, n + 1);
    lengths[n] = 0;
    std::vector<std::vector<Entry>> choices(n);

    for (size_t ii = n; ii-- > 0;) {
        bool boundary = (ii == 0) ||
                        (is_ascii_upper(word[ii]) &&
                         (is_ascii_lower(word[ii - 1]) || (ii + 1 < n && is_ascii_lower(word[ii + 1]))));
        std::vector<Entry> folded;
        if (fold)
            lex.matches(lower.data(), n, ii, folded);
        size_t best_len = n + 1, best_rem = 0;
        bool best_folded = false;
        auto consider = [&](bool is_folded, const std::vector<Entry> &group, uint32_t off_adjust) {
            for (const auto &e : group) {
                size_t sz = e.end - e.start;
                size_t j = ii + sz;
                if (j > limit || sz < 2 || lengths[j] > n) continue;
                if (sz == 2 && !((boundary && j == limit) ||
                                 (caps && n >= 6 && (j == n || (ii == 0 && lengths[j] == 1)))))
                    continue;
                size_t r0 = lengths[j] + 1, r1 = n - sz;
                bool better = (r0 < best_len) ||
                              (r0 == best_len && r1 < best_rem) ||
                              (r0 == best_len && r1 == best_rem && !is_folded && best_folded);
                bool equal = (r0 == best_len && r1 == best_rem && is_folded == best_folded);
                if (better) {
                    best_len = r0; best_rem = r1; best_folded = is_folded;
                    choices[ii].clear();
                }
                if (better || equal) {
                    Entry chosen = e;
                    chosen.start = base_off + uint32_t(ii);
                    chosen.end = base_off + uint32_t(j);
                    (void)off_adjust;
                    choices[ii].push_back(std::move(chosen));
                }
            }
        };
        consider(false, hits[base_off + ii], 0);
        consider(true, folded, base_off);
        lengths[ii] = best_len;
        if (boundary) limit = ii;
    }
    if (lengths[0] > n)
        return false;
    size_t i = 0;
    while (i < n) {
        hits[base_off + i] = std::move(choices[i]);
        i += hits[base_off + i][0].end - hits[base_off + i][0].start;
    }
    return true;
}

const char *const *en_cv(const char *onset)
{
    static const char *const tbl[][7] = {
        {"",   "ア", "イ", "ウ", "エ", "オ", ""},
        {"b",  "バ", "ビ", "ブ", "ベ", "ボ", "ブ"},
        {"c",  "カ", "シ", "ク", "セ", "コ", "ク"},
        {"ch", "チャ","チ", "チュ","チェ","チョ","チ"},
        {"d",  "ダ", "ディ","ドゥ","デ", "ド", "ド"},
        {"f",  "ファ","フィ","フ", "フェ","フォ","フ"},
        {"g",  "ガ", "ジ", "グ", "ゲ", "ゴ", "グ"},
        {"h",  "ハ", "ヒ", "フ", "ヘ", "ホ", ""},
        {"j",  "ジャ","ジ", "ジュ","ジェ","ジョ","ジ"},
        {"k",  "カ", "キ", "ク", "ケ", "コ", "ク"},
        {"l",  "ラ", "リ", "ル", "レ", "ロ", "ル"},
        {"m",  "マ", "ミ", "ム", "メ", "モ", "ム"},
        {"n",  "ナ", "ニ", "ヌ", "ネ", "ノ", "ン"},
        {"p",  "パ", "ピ", "プ", "ペ", "ポ", "プ"},
        {"qu", "クァ","クィ","ク", "クェ","クォ","ク"},
        {"r",  "ラ", "リ", "ル", "レ", "ロ", "ル"},
        {"s",  "サ", "シ", "ス", "セ", "ソ", "ス"},
        {"sh", "シャ","シ", "シュ","シェ","ショ","シュ"},
        {"t",  "タ", "ティ","トゥ","テ", "ト", "ト"},
        {"th", "サ", "シ", "ス", "セ", "ソ", "ス"},
        {"v",  "バ", "ビ", "ブ", "ベ", "ボ", "ブ"},
        {"w",  "ワ", "ウィ","ウ", "ウェ","ウォ","ウ"},
        {"y",  "ヤ", "イ", "ユ", "イェ","ヨ", "イ"},
        {"z",  "ザ", "ジ", "ズ", "ゼ", "ゾ", "ズ"},
    };
    static const char *const empty[6] = {"", "", "", "", "", ""};
    for (const auto &row : tbl)
        if (strcmp(row[0], onset) == 0) return &row[1];
    return empty;
}

uint16_t loanword_accent(const std::string &reading)
{
    std::vector<std::string> units;
    split_moras(reading, units);
    size_t n = units.size();
    if (n < 2) return 0;
    auto is_sp = [](const std::string &u) { return u == "ン" || u == "ッ" || u == "ー"; };
    size_t k = (n == 2) ? 1 : (n - 2);
    while (k > 1 && (is_sp(units[k - 1]) || units[k - 1] == "イ" || units[k - 1] == "ウ"))
        k--;
    if (is_sp(units[k - 1]) || k > 6) return 0;
    return uint16_t(k);
}

bool english_g2p(const char32_t *word, size_t n, std::string &res)
{
    if (n < 4 || n > 40) return false;
    bool lower_ok = true, title_ok = is_ascii_upper(word[0]);
    for (size_t i = 0; i < n; i++) {
        if (!is_ascii_lower(word[i])) {
            lower_ok = false;
            if (i >= 1) title_ok = false;
        }
    }
    if (!lower_ok && !title_ok) return false;

    std::string s(n, '\0');
    auto is_v = [](char b) { return b=='a'||b=='e'||b=='i'||b=='o'||b=='u'||b=='y'; };
    bool has_v = false, has_c = false;
    for (size_t i = 0; i < n; i++) {
        s[i] = char(ascii_to_lower(word[i]));
        if (is_v(s[i])) has_v = true; else has_c = true;
    }
    if (!has_v || !has_c) return false;
    if (s[0] == s[1] && !is_v(s[0])) return false;
    size_t con = 0;
    for (size_t i = 0; i < n; i++) {
        if (i >= 2 && s[i] == s[i - 1] && s[i] == s[i - 2]) return false;
        if (s[i] == 'q' && (i + 1 >= n || s[i + 1] != 'u')) return false;
        if (is_v(s[i])) con = 0;
        else if (++con >= 5) return false;
    }

    struct Suf { const char *s; const char *k; };
    static constexpr Suf kSufs[] = {
        {"ization","アイゼーション"},{"ation","エイション"},{"ition","イション"},
        {"otion","ーション"},{"ution","ューション"},{"tion","ション"},{"sion","ジョン"},
        {"ture","チャー"},{"cious","シャス"},{"tious","シャス"},{"ment","メント"},
        {"ness","ネス"},{"less","レス"},{"able","アブル"},{"ible","イブル"},
        {"ology","オロジー"},{"graphy","グラフィー"},{"phone","フォン"},
        {"scope","スコープ"},{"ware","ウェア"},{"ize","アイズ"},{"ise","アイズ"},
        {"ism","イズム"},{"ist","イスト"},{"ity","イティ"},{"ive","イブ"},
        {"ous","アス"},{"ful","フル"},{"ing","イング"},{"ght","イト"},
    };
    auto ends_sp = [](const std::string &b) {
        return ends_with(b, "ー") || ends_with(b, "ン") || ends_with(b, "ッ");
    };
    auto rem_starts = [&](size_t i, const char *p) {
        size_t l = strlen(p);
        return i + l <= n && memcmp(s.data() + i, p, l) == 0;
    };

    std::string out;
    size_t i = 0;
    while (i < n) {
        if (i >= 2) {
            bool matched = false;
            size_t rlen = n - i;
            for (const auto &sf : kSufs) {
                size_t sl = strlen(sf.s);
                if (rlen == sl && memcmp(s.data() + i, sf.s, sl) == 0) {
                    out += sf.k; i += sl; matched = true; break;
                }
                if (rlen == sl + 1 && memcmp(s.data() + i, sf.s, sl) == 0 && s[i + sl] == 's' && sf.s[sl - 1] != 's') {
                    out += sf.k; out += "ズ"; i += sl + 1; matched = true; break;
                }
                if (rlen == sl + 1 && memcmp(s.data() + i, sf.s, sl) == 0 && s[i + sl] == 'd' && sf.s[sl - 1] == 'e') {
                    out += sf.k; out += "ド"; i += sl + 1; matched = true; break;
                }
            }
            if (matched) continue;
        }

        const char *onset = "";
        if (!is_v(s[i]) || (s[i] == 'y' && i + 1 < n && (s[i+1]=='a'||s[i+1]=='e'||s[i+1]=='i'||s[i+1]=='o'||s[i+1]=='u'))) {
            if (rem_starts(i, "tch")) { out += "ッチ"; i += 3; continue; }
            if (rem_starts(i, "ck")) {
                if (!out.empty() && !ends_sp(out)) out += "ッ";
                if (i + 2 < n && is_v(s[i + 2])) { onset = "k"; i += 2; }
                else { out += "ク"; i += 2; continue; }
            } else if (rem_starts(i, "ng")) {
                if (i + 2 < n && (s[i + 2] == 'k' || s[i + 2] == 'g')) { out += "ン"; i += 2; continue; }
                if (i + 2 < n && is_v(s[i + 2])) { out += "ン"; onset = "g"; i += 2; }
                else { out += "ング"; i += 2; continue; }
            } else if (rem_starts(i, "ts") && (i + 2 == n || !is_v(s[i + 2]))) {
                out += "ツ"; i += 2; continue;
            } else if (rem_starts(i, "gh")) {
                if (i == 0) { onset = "g"; i += 2; } else { i += 2; continue; }
            } else if (i == 0 && rem_starts(i, "kn")) { onset = "n"; i += 2; }
            else if (i == 0 && rem_starts(i, "wr"))   { onset = "r"; i += 2; }
            else if (rem_starts(i, "ph"))             { onset = "f"; i += 2; }
            else if (rem_starts(i, "wh"))             { onset = "w"; i += 2; }
            else if (rem_starts(i, "qu"))             { onset = "qu"; i += 2; }
            else if (rem_starts(i, "ch"))             { onset = "ch"; i += 2; }
            else if (rem_starts(i, "sh"))             { onset = "sh"; i += 2; }
            else if (rem_starts(i, "th"))             { onset = "th"; i += 2; }
            else if (s[i] == 'x') { out += "クス"; i++; continue; }
            else {
                char ch = s[i];
                size_t step = 1;
                if (i + 1 < n && s[i + 1] == ch) {
                    if ((ch == 'p' || ch == 't' || ch == 'k') && !out.empty() && !ends_sp(out))
                        out += "ッ";
                    step = 2;
                }
                static const char kSingle[26][2] = {
                    "a","b","c","d","e","f","g","h","i","j","k","l","m",
                    "n","o","p","q","r","s","t","u","v","w","x","y","z"
                };
                onset = (ch >= 'a' && ch <= 'z') ? kSingle[ch - 'a'] : "";
                i += step;
            }

            if (i >= n || !is_v(s[i])) {
                if ((strcmp(onset, "n") == 0 && i < n && (s[i]=='b'||s[i]=='m'||s[i]=='p')) ||
                    (strcmp(onset, "m") == 0 && i < n && (s[i]=='b'||s[i]=='p'))) {
                    out += "ン";
                } else if (strcmp(onset, "r") == 0 && !out.empty() && !ends_sp(out)) {
                    out += "ー";
                } else if (strcmp(onset, "c") == 0) {
                    out += "ク";
                } else {
                    out += en_cv(onset)[5];
                }
                continue;
            }
            if (i == n - 1 && s[i] == 'e') {
                if (strcmp(onset, "c") == 0) out += "ス";
                else if (strcmp(onset, "g") == 0) out += "ジ";
                else if (strcmp(onset, "s") == 0) out += "ズ";
                else out += en_cv(onset)[5];
                i++;
                continue;
            }
        }

        int vi = 0; const char *tail = ""; size_t step = 1;
        if (rem_starts(i, "ee") || rem_starts(i, "ea")) { vi = 1; tail = "ー"; step = 2; }
        else if (rem_starts(i, "oo"))                   { vi = 2; tail = "ー"; step = 2; }
        else if (rem_starts(i, "ai") || rem_starts(i, "ay")) { vi = 3; tail = "イ"; step = 2; }
        else if (rem_starts(i, "au") || rem_starts(i, "aw")) { vi = 4; tail = "ー"; step = 2; }
        else if (rem_starts(i, "oi") || rem_starts(i, "oy")) { vi = 4; tail = "イ"; step = 2; }
        else if (rem_starts(i, "ou"))                   { vi = 0; tail = "ウ"; step = 2; }
        else if (rem_starts(i, "ow"))                   { vi = (i + 2 == n) ? 4 : 0; tail = (i + 2 == n) ? "ー" : "ウ"; step = 2; }
        else if ((rem_starts(i, "ey") && i + 2 == n) || rem_starts(i, "ie")) { vi = 1; tail = "ー"; step = 2; }
        else if ((rem_starts(i, "ar") || rem_starts(i, "er") || rem_starts(i, "ir") || rem_starts(i, "ur")) &&
                 (i + 2 == n || !is_v(s[i + 2])))       { vi = 0; tail = "ー"; step = 2; }
        else if (rem_starts(i, "or") && (i + 2 == n || !is_v(s[i + 2]))) { vi = 4; tail = "ー"; step = 2; }
        else if (rem_starts(i, "al") && (i + 2 == n || (!is_v(s[i + 2]) && !(s[i + 2] == 'l' && i + 3 < n && is_v(s[i + 3]))))) {
            vi = 4; tail = "ール"; step = 2;
        } else {
            bool magic_e = (i + 2 == n - 1) && !is_v(s[i + 1]) && s[i + 2] == 'e';
            switch (s[i]) {
            case 'a': if (magic_e) { vi = 3; tail = "イ"; } else { vi = 0; } break;
            case 'e': if (magic_e) { vi = 1; tail = "ー"; } else { vi = 3; } break;
            case 'i': if (magic_e) { vi = 0; tail = "イ"; } else { vi = 1; } break;
            case 'o': if (magic_e) { vi = 4; tail = "ー"; } else { vi = 4; } break;
            case 'u': {
                bool open_u = (i + 2 < n) && !is_v(s[i + 1]) && is_v(s[i + 2]);
                if (magic_e) { vi = 2; tail = "ー"; }
                else if (open_u) { vi = 2; }
                else { vi = 0; }
                break;
            }
            case 'y': vi = 1; tail = (i == n - 1) ? "ー" : ""; break;
            default: vi = 0; break;
            }
        }

        const char *const *row;
        if (strcmp(onset, "c") == 0 && (s[i] == 'e' || s[i] == 'i' || s[i] == 'y')) row = en_cv("s");
        else if (strcmp(onset, "c") == 0) row = en_cv("k");
        else if (strcmp(onset, "g") == 0 && (s[i] == 'e' || s[i] == 'i' || s[i] == 'y')) row = en_cv("j");
        else row = en_cv(onset);

        size_t before = out.size();
        out += row[vi];
        out += tail;
        std::string chunk = out.substr(before);
        bool chunk_sp = ends_sp(chunk);
        i += step;
        if (step == 1 && tail[0] == '\0' && i == n - 1 && (s[i]=='p'||s[i]=='t'||s[i]=='k') && !chunk_sp)
            out += "ッ";
    }

    // Deduplicate consecutive ー or ッ (each is 3 UTF-8 bytes)
    res.clear();
    const char *prev3 = nullptr;
    for (size_t k = 0; k + 3 <= out.size(); k += 3) {
        const char *cur3 = out.data() + k;
        bool sp = (memcmp(cur3, "ー", 3) == 0 || memcmp(cur3, "ッ", 3) == 0);
        if (sp && prev3 && memcmp(cur3, prev3, 3) == 0)
            continue;
        res.append(cur3, 3);
        prev3 = cur3;
    }
    return !res.empty();
}

bool lookup_en_words_u32(const char32_t *w, size_t n, std::string &out)
{
    if (n < 2 || n > 63) return false;
    char low[64];
    bool all_upper_alpha = true;
    for (size_t i = 0; i < n; i++) {
        char32_t c = w[i];
        if (c < 0x20u || c > 0x7Eu) return false;
        if (!is_ascii_upper(c)) all_upper_alpha = false;
        low[i] = char(ascii_to_lower(c));
    }
    // Keep 2-3 letter ALL-CAPS acronyms (AI, USB, OS, ID, IT, CPU...) on LexiBit's letter/lex path.
    if (n <= 3 && all_upper_alpha) return false;
    char buf[256];
    int r = msw_en_words_lookup(low, n, buf, sizeof(buf));
    if (r <= 0) return false;
    out.assign(buf, size_t(r));
    return true;
}

bool en_camelcase_parts(const char32_t *word, size_t n, uint32_t base_off,
                        std::vector<std::vector<Entry>> &hits, const LexiconView &lex)
{
    if (n < 5 || n > 63) return false;
    size_t cuts[13];
    int nseg = 0;
    cuts[nseg++] = 0;
    for (size_t i = 1; i < n && nseg < 12; i++) {
        if ((is_ascii_lower(word[i - 1]) && is_ascii_upper(word[i])) ||
            (is_ascii_upper(word[i - 1]) && is_ascii_upper(word[i]) && i + 1 < n && is_ascii_lower(word[i + 1]))) {
            cuts[nseg++] = i;
        }
    }
    if (nseg < 2) return false;
    cuts[nseg] = n;

    struct Part { size_t s, e; std::string kana; uint16_t acc; };
    std::vector<Part> parts;
    for (int a = 0; a < nseg;) {
        bool matched = false;
        for (int b = nseg; b > a; b--) {
            if (a == 0 && b == nseg) continue;
            size_t ps = cuts[a], pe = cuts[b], pl = pe - ps;
            std::string rd;
            if (lookup_en_words_u32(word + ps, pl, rd)) {
                parts.push_back({ps, pe, std::move(rd), loanword_accent(rd)});
                a = b;
                matched = true;
                break;
            }
            std::vector<char32_t> low(pl);
            for (size_t k = 0; k < pl; k++) low[k] = ascii_to_lower(word[ps + k]);
            std::vector<Entry> lm;
            lex.matches(low.data(), pl, 0, lm);
            for (const auto &e : lm) {
                if ((e.end - e.start) == pl) {
                    parts.push_back({ps, pe, e.reading, e.accent});
                    a = b;
                    matched = true;
                    break;
                }
            }
            if (matched) break;
        }
        if (!matched) return false;
    }

    for (size_t k = 0; k < n; k++) hits[base_off + k].clear();
    for (auto &p : parts) {
        hits[base_off + p.s] = {make_entry(base_off + uint32_t(p.s), base_off + uint32_t(p.e),
                                           std::move(p.kana), p.acc)};
    }
    return true;
}

void latin_words(const std::vector<char32_t> &text, std::vector<std::vector<Entry>> &hits, const LexiconView &lex)
{
    size_t start = 0;
    while (start < text.size()) {
        if (!is_ascii_alpha(text[start])) {
            start++;
            continue;
        }
        size_t end = start;
        while (end < text.size() && is_ascii_alpha(text[end]))
            end++;

        // Hyphenated English compounds (e.g. "Wi-Fi", "e-mail", "real-time", "open-source")
        if (end < text.size() && text[end] == U'-' && end + 1 < text.size() && is_ascii_alpha(text[end + 1])) {
            size_t hend = end;
            size_t seg_s[8], seg_e[8];
            int nseg = 0;
            seg_s[nseg] = start; seg_e[nseg] = end; nseg++;
            while (hend < text.size() && text[hend] == U'-' && hend + 1 < text.size() &&
                   is_ascii_alpha(text[hend + 1]) && nseg < 8) {
                size_t ss = hend + 1;
                size_t se = ss;
                while (se < text.size() && is_ascii_alpha(text[se])) se++;
                seg_s[nseg] = ss; seg_e[nseg] = se; nseg++;
                hend = se;
            }
            std::string hkana;
            if (lookup_en_words_u32(text.data() + start, hend - start, hkana)) {
                for (size_t k = start; k < hend; k++) hits[k].clear();
                hits[start] = {make_entry(uint32_t(start), uint32_t(hend), std::move(hkana), loanword_accent(hkana))};
                start = hend;
                continue;
            }
            std::string part_k[8];
            bool all_ok = (nseg >= 2);
            for (int si = 0; si < nseg && all_ok; si++) {
                if (!lookup_en_words_u32(text.data() + seg_s[si], seg_e[si] - seg_s[si], part_k[si]))
                    all_ok = false;
            }
            if (all_ok) {
                for (size_t k = start; k < hend; k++) hits[k].clear();
                for (int si = 0; si < nseg; si++) {
                    uint32_t span_end = uint32_t((si + 1 < nseg) ? (seg_e[si] + 1) : seg_e[si]);
                    uint16_t acc = loanword_accent(part_k[si]);
                    hits[seg_s[si]] = {make_entry(uint32_t(seg_s[si]), span_end, std::move(part_k[si]), acc)};
                }
                start = hend;
                continue;
            }
        }

        size_t wlen = end - start;
        const char32_t *word = text.data() + start;

        // Multi-word English phrases (e.g. "Thank you" -> "サンキュー", "Google Docs")
        if (end < text.size() && text[end] == U' ') {
            size_t mend = end;
            while (mend < text.size() && (is_ascii_alpha(text[mend]) || text[mend] == U' '))
                mend++;
            if (mend > end + 1) {
                std::vector<char32_t> span_low(mend - start);
                for (size_t k = 0; k < mend - start; k++)
                    span_low[k] = ascii_to_lower(text[start + k]);
                std::vector<Entry> mm;
                lex.matches(span_low.data(), span_low.size(), 0, mm);
                size_t best_len = 0;
                for (const auto &e : mm) {
                    size_t sz = e.end - e.start;
                    bool has_sp = false;
                    for (size_t k = 0; k < sz; k++)
                        if (span_low[k] == U' ') { has_sp = true; break; }
                    if (sz > wlen && has_sp &&
                        (start + sz == text.size() || !is_ascii_alpha(text[start + sz]))) {
                        best_len = std::max(best_len, sz);
                    }
                }
                if (best_len > 0) {
                    std::vector<Entry> chosen;
                    for (auto &e : mm) {
                        if ((e.end - e.start) == best_len) {
                            e.start = uint32_t(start);
                            e.end = uint32_t(start + best_len);
                            chosen.push_back(std::move(e));
                        }
                    }
                    hits[start] = std::move(chosen);
                    start += best_len;
                    continue;
                }
                // Fallback: longest multi-word phrase (up to 4 words) in msw_en_words
                size_t w_ends[4];
                int nw = 0;
                size_t cur = start;
                while (nw < 4 && cur < text.size() && is_ascii_alpha(text[cur])) {
                    while (cur < text.size() && is_ascii_alpha(text[cur])) cur++;
                    w_ends[nw++] = cur;
                    if (cur + 1 < text.size() && text[cur] == U' ' && is_ascii_alpha(text[cur + 1])) cur++;
                    else break;
                }
                bool ph_hit = false;
                for (int k = nw; k >= 2; k--) {
                    std::string pkana;
                    if (lookup_en_words_u32(text.data() + start, w_ends[k - 1] - start, pkana)) {
                        for (size_t j = start; j < w_ends[k - 1]; j++) hits[j].clear();
                        uint16_t acc = loanword_accent(pkana);
                        hits[start] = {make_entry(uint32_t(start), uint32_t(w_ends[k - 1]), std::move(pkana), acc)};
                        start = w_ends[k - 1];
                        ph_hit = true;
                        break;
                    }
                }
                if (ph_hit) continue;
            }
        }

        std::vector<Entry> group;
        for (const auto &e : hits[start]) {
            size_t sz = e.end - e.start;
            if (sz >= wlen) group.push_back(e);
        }
        if (group.empty() && start > 0 && text[start - 1] >= U'ァ' && text[start - 1] <= U'ー') {
            int roman = 0;
            if (wlen == 2 && word[0]==U'I' && word[1]==U'I') roman = 2;
            else if (wlen == 3 && word[0]==U'I' && word[1]==U'I' && word[2]==U'I') roman = 3;
            else if (wlen == 2 && word[0]==U'I' && word[1]==U'V') roman = 4;
            else if (wlen == 2 && word[0]==U'V' && word[1]==U'I') roman = 6;
            else if (wlen == 3 && word[0]==U'V' && word[1]==U'I' && word[2]==U'I') roman = 7;
            else if (wlen == 4 && word[0]==U'V' && word[1]==U'I' && word[2]==U'I' && word[3]==U'I') roman = 8;
            else if (wlen == 2 && word[0]==U'I' && word[1]==U'X') roman = 9;
            if (roman != 0)
                group.push_back(make_entry(uint32_t(start), uint32_t(end), kEnglishNumbers[roman]));
        }
        if (group.empty()) {
            bool has_up = false;
            for (size_t k = 0; k < wlen; k++) if (is_ascii_upper(word[k])) { has_up = true; break; }
            if (has_up) {
                std::vector<char32_t> low(wlen);
                for (size_t k = 0; k < wlen; k++) low[k] = ascii_to_lower(word[k]);
                std::vector<Entry> lm;
                lex.matches(low.data(), wlen, 0, lm);
                for (auto &e : lm) {
                    if ((e.end - e.start) == wlen) {
                        e.start = uint32_t(start);
                        e.end = uint32_t(end);
                        group.push_back(std::move(e));
                    }
                }
            }
        }
        if (group.empty()) {
            std::string ekana;
            if (lookup_en_words_u32(word, wlen, ekana)) {
                uint16_t acc = loanword_accent(ekana);
                group.push_back(make_entry(uint32_t(start), uint32_t(end), std::move(ekana), acc));
            }
        }
        if (!group.empty()) {
            hits[start] = std::move(group);
        } else if (!latin_parts(word, wlen, uint32_t(start), hits, lex) &&
                   !en_camelcase_parts(word, wlen, uint32_t(start), hits, lex)) {
            std::string rd;
            if (romaji_convert(word, wlen, rd)) {
                hits[start] = {make_entry(uint32_t(start), uint32_t(end), std::move(rd))};
            } else if (english_g2p(word, wlen, rd)) {
                uint16_t acc = loanword_accent(rd);
                hits[start] = {make_entry(uint32_t(start), uint32_t(end), std::move(rd), acc)};
            } else {
                for (size_t k = 0; k < wlen; k++) {
                    auto &row = hits[start + k];
                    row.erase(std::remove_if(row.begin(), row.end(), [&](const Entry &e) {
                        size_t sz = e.end - e.start;
                        return !(sz == 1 || k + sz > wlen);
                    }), row.end());
                }
            }
        }
        start = end;
    }
}

uint8_t arc_class(const Arc &a)
{
    if (a.entry.context != 0) return a.entry.context;
    if (a.kind == ArcKind::Pause) return 3;
    if (a.kind == ArcKind::Number) return 2;
    return 1;
}

void insert_state(std::vector<std::pair<uint8_t, int64_t>> &st, uint8_t key, int64_t val)
{
    for (auto &p : st) {
        if (p.first == key) {
            if (val < p.second) p.second = val;
            return;
        }
    }
    st.push_back({key, val});
}

void apply_connections(std::vector<std::vector<Arc>> &rows, const int8_t *matrix)
{
    size_t n = rows.size() - 1;
    auto mcost = [&](uint8_t i, uint8_t j) -> int64_t {
        return int64_t(matrix[size_t(i) * 256u + size_t(j)]) * 128LL;
    };
    std::vector<std::vector<std::pair<uint8_t, int64_t>>> states(n + 1);
    states[0].push_back({0, 0});
    std::vector<int64_t> prefix;
    for (size_t i = 0; i < rows.size(); i++) {
        for (const auto &a : rows[i]) {
            uint8_t c = arc_class(a);
            int64_t best = INT64_MAX / 4;
            for (const auto &[prev, v] : states[i]) {
                int64_t cand = v + mcost(prev, c);
                if (cand < best) best = cand;
            }
            best += 800LL * int64_t(a.entry.cost);
            prefix.push_back(best);
            insert_state(states[a.end], c, best);
        }
    }
    int64_t optimum = INT64_MAX / 4;
    for (const auto &[c, v] : states[n]) {
        int64_t cand = v + mcost(c, 0);
        if (cand < optimum) optimum = cand;
    }
    for (auto &r : states) r.clear();
    states[n].push_back({0, 0});
    for (size_t i = rows.size(); i-- > 0;) {
        for (size_t j = rows[i].size(); j-- > 0;) {
            Arc &a = rows[i][j];
            uint8_t c = arc_class(a);
            int64_t tail = INT64_MAX / 4;
            for (const auto &[nxt, v] : states[a.end]) {
                int64_t cand = v + mcost(c, nxt);
                if (cand < tail) tail = cand;
            }
            int64_t gap = prefix.back() + tail - optimum;
            prefix.pop_back();
            if (gap > 0 && a.kind == ArcKind::Dict) {
                double pen = double(gap) / 1000.0;
                if (pen > 8.0) pen = 8.0;
                a.score -= 0.25 * pen;
            }
            insert_state(states[i], c, 800LL * int64_t(a.entry.cost) + tail);
        }
    }
}

} // namespace

char32_t normalize_variant(char32_t c)
{
    switch (c) {
    case U'𠮷': return U'吉';
    case U'𠮟': return U'叱';
    case U'﨑': case U'﨓': return U'崎';
    case U'﨎': return U'精';
    case U'﨏': return U'宣';
    case U'﨔': return U'欅';
    case U'𠀋': return U'丈';
    case U'𡈽': return U'土';
    case U'𣘺': return U'橋';
    case U'凜': return U'凛';
    case U'堯': return U'尭';
    case U'槇': return U'槙';
    case U'遙': return U'遥';
    case U'瑤': return U'瑶';
    case U'剝': return U'剥';
    case U'塡': return U'填';
    case U'頰': return U'頬';
    case U'麵': return U'麺';
    case U'噓': return U'嘘';
    case U'俱': return U'倶';
    case U'吞': return U'呑';
    case U'繫': return U'繋';
    case U'嚙': return U'噛';
    case U'醬': return U'醤';
    case U'蠟': return U'蝋';
    case U'鷗': return U'鴎';
    case U'禱': return U'祷';
    case U'螢': return U'蛍';
    case U'髙': return U'高';
    case U'邊': case U'邉': return U'辺';
    case U'齋': return U'斎';
    case U'齊': return U'斉';
    case U'澤': return U'沢';
    case U'濱': return U'浜';
    case U'櫻': return U'桜';
    case U'廣': return U'広';
    case U'德': return U'徳';
    case U'惠': return U'恵';
    case U'榮': return U'栄';
    case U'眞': return U'真';
    case U'國': return U'国';
    case U'學': return U'学';
    case U'亞': return U'亜';
    case U'萬': return U'万';
    case U'圓': return U'円';
    case U'關': return U'関';
    case U'實': return U'実';
    case U'寫': return U'写';
    case U'寶': return U'宝';
    case U'舊': return U'旧';
    case U'條': return U'条';
    case U'來': return U'来';
    case U'會': return U'会';
    case U'體': return U'体';
    case U'黨': return U'党';
    case U'灣': return U'湾';
    case U'鐵': return U'鉄';
    case U'鑛': return U'鉱';
    case U'驛': return U'駅';
    case U'鹽': return U'塩';
    case U'麥': return U'麦';
    case U'黑': return U'黒';
    case U'齒': return U'歯';
    case U'龜': return U'亀';
    case U'À': case U'Á': case U'Â': case U'Ã': case U'Ä': case U'Å': case U'Ā': return U'A';
    case U'à': case U'á': case U'â': case U'ã': case U'ä': case U'å': case U'ā': return U'a';
    case U'Ç': return U'C'; case U'ç': return U'c';
    case U'È': case U'É': case U'Ê': case U'Ë': case U'Ē': return U'E';
    case U'è': case U'é': case U'ê': case U'ë': case U'ē': return U'e';
    case U'Ì': case U'Í': case U'Î': case U'Ï': case U'Ī': return U'I';
    case U'ì': case U'í': case U'î': case U'ï': case U'ī': return U'i';
    case U'Ñ': return U'N'; case U'ñ': return U'n';
    case U'Ò': case U'Ó': case U'Ô': case U'Õ': case U'Ö': case U'Ø': case U'Ō': return U'O';
    case U'ò': case U'ó': case U'ô': case U'õ': case U'ö': case U'ø': case U'ō': return U'o';
    case U'Ù': case U'Ú': case U'Û': case U'Ü': case U'Ū': return U'U';
    case U'ù': case U'ú': case U'û': case U'ü': case U'ū': return U'u';
    case U'Ý': case U'Ÿ': return U'Y'; case U'ý': case U'ÿ': return U'y';
    default: return c;
    }
}

bool is_ignorable_symbol(char32_t c)
{
    if (c < 0x20u || (c >= 0x7Fu && c <= 0x9Fu)) return true;
    return (c >= 0x200Bu && c <= 0x200Fu) || (c >= 0x202Au && c <= 0x202Eu) ||
           (c >= 0x2060u && c <= 0x206Fu) || c == 0x20E3u ||
           (c >= 0x2190u && c <= 0x21FFu) || (c >= 0x2300u && c <= 0x23FFu) ||
           (c >= 0x2460u && c <= 0x27BFu) || (c >= 0x2900u && c <= 0x2BFFu) ||
           (c >= 0xFE00u && c <= 0xFE0Fu) || c == 0xFEFFu ||
           (c >= 0x1F000u && c <= 0x1FFFFu) || (c >= 0xE0100u && c <= 0xE01EFu);
}

void build_lattice(const std::vector<char32_t> &text, const LexiconView &lex,
                   const VocabView &vocab, std::vector<std::vector<Arc>> &rows)
{
    size_t n = text.size();
    std::vector<char32_t> norm(n);
    bool has_variant = false;
    for (size_t i = 0; i < n; i++) {
        norm[i] = normalize_variant(text[i]);
        if (norm[i] != text[i]) has_variant = true;
    }
    std::vector<std::vector<Entry>> hits(n);
    for (size_t i = 0; i < n; i++)
        lex.matches(text.data(), n, i, hits[i]);
    latin_words(text, hits, lex);

    if (has_variant) {
        std::vector<std::vector<Entry>> nhits(n);
        for (size_t i = 0; i < n; i++)
            lex.matches(norm.data(), n, i, nhits[i]);
        latin_words(norm, nhits, lex);
        for (size_t i = 0; i < n; i++) {
            for (auto &e : nhits[i]) {
                size_t stop = e.end;
                if (stop > n) continue;
                bool same = true;
                for (size_t k = i; k < stop; k++) if (text[k] != norm[k]) { same = false; break; }
                if (same) continue;
                bool dup = false;
                for (const auto &h : hits[i])
                    if (h.end == stop && h.reading == e.reading) { dup = true; break; }
                if (!dup) hits[i].push_back(std::move(e));
            }
        }
    }

    size_t limit = n;
    for (size_t i = n; i-- > 0;) {
        if (is_ascii_digit(text[i])) {
            hits[i].clear();
            limit = i;
        } else {
            auto &row = hits[i];
            row.erase(std::remove_if(row.begin(), row.end(), [&](const Entry &e) {
                return e.end > limit || (e.end < n && is_small_kana(text[e.end]));
            }), row.end());
        }
    }
    std::vector<uint8_t> has_hit(n, 0);
    for (size_t i = 0; i < n; i++) has_hit[i] = !hits[i].empty();

    std::vector<size_t> costs(n + 1, n + 1);
    costs[0] = 0;
    rows.assign(n + 1, {});
    std::vector<size_t> missing;

    for (size_t i = 0; i < n; i++) {
        if (costs[i] > n) continue;
        char32_t c = text[i];
        std::vector<Reading> outputs;
        size_t end = wfst_transduce(text, i, outputs);
        auto &row = rows[i];
        for (auto &e : hits[i]) {
            size_t stop = e.end;
            if (is_kanji_number(c) && stop < end) continue;
            double sc = (e.cost == 0) ? -1.0 : (-0.25 * double(e.cost));
            row.push_back({uint32_t(i), uint32_t(stop), std::move(e), ArcKind::Dict, sc});
        }

        bool extra_wfst = false;
        if (!outputs.empty()) {
            bool has_same_end = false;
            uint8_t min_cost = 255;
            for (const auto &a : row) {
                if (a.end == end) {
                    has_same_end = true;
                    uint8_t mc = (a.entry.cost == 0) ? 4 : a.entry.cost;
                    if (mc < min_cost) min_cost = mc;
                }
            }
            if (has_same_end) {
                bool day_pair = (outputs.size() == 2 && outputs[0].kind == ArcKind::Date &&
                                 outputs[1].kind == ArcKind::Counter);
                bool counter_or_date = false, all_num = true;
                for (const auto &r : outputs) {
                    if (r.kind == ArcKind::Counter || r.kind == ArcKind::Date) counter_or_date = true;
                    if (r.kind != ArcKind::Number) all_num = false;
                }
                bool has_unit_kanji = false;
                for (size_t k = i; k < end; k++) {
                    char32_t ch = text[k];
                    if (ch==U'十'||ch==U'百'||ch==U'千'||ch==U'万'||ch==U'億'||ch==U'兆')
                        has_unit_kanji = true;
                }
                bool rare_unit_num = (min_cost >= 10) && has_unit_kanji && all_num;
                extra_wfst = day_pair || (counter_or_date && min_cost >= 5) || rare_unit_num;
            }
        }
        if (row.empty() || extra_wfst) {
            for (auto &r : outputs) {
                if (extra_wfst) {
                    bool dup = false;
                    for (const auto &a : row)
                        if (a.end == end && a.entry.reading == r.kana) { dup = true; break; }
                    if (dup) continue;
                }
                row.push_back({uint32_t(i), uint32_t(end),
                               make_entry(uint32_t(i), uint32_t(end), std::move(r.kana), r.accent),
                               r.kind, r.weight});
            }
        }
        if (row.empty()) {
            if (vocab.is_pause(c) || is_ignorable_symbol(c)) {
                row.push_back({uint32_t(i), uint32_t(i + 1), make_entry(uint32_t(i), uint32_t(i + 1), ""),
                               ArcKind::Pause, 0.0});
            } else if (c == U'々') {
                std::string rep;
                for (size_t j = i; j-- > 0;) {
                    if (text[j] != U'々') {
                        if (!vocab.is_pause(text[j]) && !is_ignorable_symbol(text[j]))
                            rep = fallback_reading(text[j], lex, vocab);
                        break;
                    }
                }
                if (!rep.empty()) {
                    row.push_back({uint32_t(i), uint32_t(i + 1),
                                   make_entry(uint32_t(i), uint32_t(i + 1), std::move(rep)),
                                   ArcKind::Kana, -1.5});
                } else {
                    row.push_back({uint32_t(i), uint32_t(i + 1), make_entry(uint32_t(i), uint32_t(i + 1), ""),
                                   ArcKind::Pause, 0.0});
                }
            } else if (c == U'ゝ' || c == U'ゞ' || c == U'ヽ' || c == U'ヾ') {
                char32_t prev = (i > 0) ? to_katakana(text[i - 1]) : 0;
                if (prev >= U'ァ' && prev <= U'ヺ') {
                    char32_t rep = (c == U'ゞ' || c == U'ヾ') ? voice_kana(prev) : unvoice_kana(prev);
                    std::string s;
                    append_u32_as_utf8(s, rep);
                    row.push_back({uint32_t(i), uint32_t(i + 1),
                                   make_entry(uint32_t(i), uint32_t(i + 1), std::move(s)),
                                   ArcKind::Kana, -1.25});
                } else {
                    row.push_back({uint32_t(i), uint32_t(i + 1), make_entry(uint32_t(i), uint32_t(i + 1), ""),
                                   ArcKind::Pause, 0.0});
                }
            } else if (is_kana(c)) {
                size_t stop = i + 1;
                while (stop < n && is_kana(text[stop])) {
                    if (!is_small_kana(text[stop]) && has_hit[stop]) break;
                    stop++;
                }
                std::string rd;
                for (size_t k = i; k < stop; k++)
                    append_u32_as_utf8(rd, to_katakana(text[k]));
                row.push_back({uint32_t(i), uint32_t(stop),
                               make_entry(uint32_t(i), uint32_t(stop), std::move(rd)),
                               ArcKind::Kana, -1.25});
            } else {
                missing.push_back(i);
                row.push_back({uint32_t(i), uint32_t(i + 1), make_entry(uint32_t(i), uint32_t(i + 1), ""),
                               ArcKind::Oov, -8.0});
            }
        }
        for (const auto &a : row) {
            size_t nc = costs[i] + (a.kind == ArcKind::Oov ? 1u : 0u);
            if (nc < costs[a.end]) costs[a.end] = nc;
        }
    }

    if (!missing.empty()) {
        std::vector<uint8_t> live(n + 1, 0);
        live[n] = 1;
        for (size_t i = n; i-- > 0;) {
            auto &r = rows[i];
            r.erase(std::remove_if(r.begin(), r.end(), [&](const Arc &a) {
                return !live[a.end] || costs[a.end] != costs[i] + (a.kind == ArcKind::Oov ? 1u : 0u);
            }), r.end());
            live[i] = !r.empty();
        }
        for (size_t i : missing) {
            if (!rows[i].empty())
                rows[i][0].entry.reading = fallback_reading(text[i], lex, vocab);
        }
    }

    if (lex.connections())
        apply_connections(rows, lex.connections());
}

} // namespace lexibit
