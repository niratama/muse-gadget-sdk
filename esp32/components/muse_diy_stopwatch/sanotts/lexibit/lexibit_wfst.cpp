/* SPDX-License-Identifier: Apache-2.0
 *
 * Deterministic WFST for numbers, dates, times, fractions, counters, units,
 * phone numbers, and symbols. Ported from sizumita/lexibit-yomi wfst.rs.
 */
#include "lexibit_internal.h"

#include <algorithm>
#include <cstring>

namespace lexibit {

const char *const kEnglishNumbers[10] = {
    "ゼロ", "ワン", "ツー", "スリー", "フォー", "ファイブ", "シックス", "セブン", "エイト", "ナイン"
};

namespace {

const char *const kDigits[10] = {
    "ゼロ", "イチ", "ニ", "サン", "ヨン", "ゴ", "ロク", "ナナ", "ハチ", "キュウ"
};
const char *const kObjects[10] = {
    "ヒトツ", "フタツ", "ミッツ", "ヨッツ", "イツツ", "ムッツ", "ナナツ", "ヤッツ", "ココノツ", "トオ"
};

struct Suffix {
    const char *surf;
    const char *kana;
};

constexpr Suffix kCounters[] = {
    {"本", "ホン"}, {"匹", "ヒキ"}, {"杯", "ハイ"}, {"分", "フン"}, {"泊", "ハク"},
    {"敗", "ハイ"}, {"発", "ハツ"}, {"冊", "サツ"}, {"歳", "サイ"}, {"個", "コ"},
    {"回", "カイ"}, {"階", "カイ"}, {"件", "ケン"},
    {"か月", "カゲツ"}, {"か所", "カショ"}, {"か国", "カコク"},
    {"カ月", "カゲツ"}, {"カ所", "カショ"}, {"カ国", "カコク"},
    {"ヶ月", "カゲツ"}, {"ヶ所", "カショ"}, {"ヶ国", "カコク"},
    {"ヵ月", "カゲツ"}, {"ヵ所", "カショ"}, {"ヵ国", "カコク"},
    {"ケ月", "カゲツ"}, {"ケ所", "カショ"}, {"ケ国", "カコク"},
    {"箇月", "カゲツ"}, {"箇所", "カショ"}, {"箇国", "カコク"},
    {"軒", "ケン"}, {"曲", "キョク"}, {"級", "キュウ"}, {"項", "コウ"}, {"校", "コウ"},
    {"脚", "キャク"}, {"気圧", "キアツ"}, {"人", "ニン"}, {"人前", "ニンマエ"},
    {"人組", "グミ"}, {"人掛け", "ガケ"}, {"本塁打", "ホンルイダ"}, {"組", "クミ"},
    {"口", "クチ"}, {"品", "シナ"}, {"塗り", "ヌリ"}, {"年", "ネン"}, {"時", "ジ"},
    {"時間", "ジカン"}, {"秒", "ビョウ"}, {"台", "ダイ"}, {"枚", "マイ"}, {"円", "エン"},
    {"番", "バン"}, {"倍", "バイ"}, {"度", "ド"}, {"名", "メイ"}, {"日", "ニチ"},
    {"日間", "カン"}, {"日目", "メ"}, {"日中", "ジュウ"}, {"月", "ガツ"}, {"つ", ""},
    {"丁目", "チョウメ"}, {"週間", "シュウカン"}, {"週", "シュウ"}, {"周年", "シュウネン"},
    {"年生", "ネンセイ"}, {"点", "テン"}, {"章", "ショウ"}, {"巻", "カン"}, {"号", "ゴウ"},
    {"次", "ジ"}, {"条", "ジョウ"}, {"位", "イ"}, {"才", "サイ"}, {"周", "シュウ"},
    {"種", "シュ"}, {"種類", "シュルイ"}, {"勝", "ショウ"}, {"戦", "セン"}, {"社", "シャ"},
    {"世", "セイ"}, {"世紀", "セイキ"}, {"席", "セキ"}, {"隻", "セキ"}, {"通", "ツウ"},
    {"通り", "トオリ"}, {"頭", "トウ"}, {"着", "チャク"}, {"食", "ショク"}, {"体", "タイ"},
    {"試合", "シアイ"}, {"話", "ワ"}, {"割", "ワリ"}, {"クラス", "クラス"}, {"キロ", "キロ"},
    {"センチ", "センチ"}, {"パーセント", "パーセント"}, {"ページ", "ページ"},
};

constexpr Suffix kUnits[] = {
    {"kg", "キログラム"}, {"g", "グラム"}, {"mg", "ミリグラム"},
    {"km", "キロメートル"}, {"km2", "ヘイホウキロメートル"}, {"km3", "リッポウキロメートル"},
    {"ha", "ヘクタール"}, {"nm", "ナノメートル"}, {"m", "メートル"},
    {"cm", "センチメートル"}, {"mm", "ミリメートル"},
    {"m2", "ヘイホウメートル"}, {"m3", "リッポウメートル"},
    {"L", "リットル"}, {"l", "リットル"}, {"mL", "ミリリットル"}, {"ml", "ミリリットル"},
    {"Hz", "ヘルツ"}, {"kHz", "キロヘルツ"}, {"MHz", "メガヘルツ"},
    {"W", "ワット"}, {"kW", "キロワット"}, {"V", "ボルト"},
    {"°C", "ド"}, {"°", "ド"}, {"%", "パーセント"},
    {"GB", "ギガバイト"}, {"MB", "メガバイト"}, {"KB", "キロバイト"},
    {"万円", "マンエン"}, {"億円", "オクエン"}, {"兆円", "チョウエン"},
    {"km/h", "キロメートル"}, {"m/s", "メートル"},
};

constexpr Suffix kCodes[] = {
    {"D", "ディー"}, {"DCG", "ディーシージー"}, {"WD", "ダブリューディー"}, {"WAY", "ウェイ"},
};

bool ends_with(const std::string &s, const char *suf)
{
    size_t n = strlen(suf);
    return s.size() >= n && memcmp(s.data() + s.size() - n, suf, n) == 0;
}

bool starts_with(const std::string &s, const char *pre)
{
    size_t n = strlen(pre);
    return s.size() >= n && memcmp(s.data(), pre, n) == 0;
}

bool ends_any(const std::string &w, std::initializer_list<const char *> opts)
{
    for (const char *s : opts)
        if (ends_with(w, s))
            return true;
    return false;
}

bool is_special_mora_str(const std::string &m)
{
    return m == "ン" || m == "ッ" || m == "ー";
}

uint16_t date_accent(const std::string &full, uint64_t day_num)
{
    std::vector<std::string> units;
    split_moras(full, units);
    size_t n = units.size();
    if (n == 0)
        return 0;
    if ((day_num >= 1 && day_num <= 10) || day_num == 14 || day_num == 20 || day_num == 24) {
        return !is_special_mora_str(units[n - 1]) ? uint16_t(n) : 0;
    }
    size_t k = n > 2 ? (n - 2) : 0;
    while (k > 1 && is_special_mora_str(units[k - 1]))
        k--;
    return (k >= 1 && k <= n && !is_special_mora_str(units[k - 1])) ? uint16_t(k) : 0;
}

uint16_t fraction_accent(const std::string &prefix, const std::string &full)
{
    std::vector<std::string> units;
    split_moras(full, units);
    size_t k = mora_count(prefix) + 1;
    return (k >= 1 && k <= units.size() && !is_special_mora_str(units[k - 1])) ? uint16_t(k) : 0;
}

void geminate(std::string &word)
{
    // All Japanese katakana chars are 3 UTF-8 bytes.
    if (word.size() >= 3)
        word.resize(word.size() - 3);
    word += "ッ";
}

bool ends_sokuon(const std::string &w) { return ends_any(w, {"イチ", "ハチ", "ジュウ"}); }
bool ends_geminate(const std::string &w)
{
    return ends_any(w, {"イチ", "ロク", "ハチ", "ジュウ", "ヒャク", "ビャク", "ピャク", "オク"});
}

const char *symbol_reading(char32_t c)
{
    switch (c) {
    case U'+': return "プラス";
    case U'-': case U'−': case U'▲': case U'△': return "マイナス";
    case U'±': return "プラスマイナス";
    case U'×': case U'*': return "カケル";
    case U'÷': return "ワル";
    case U'=': return "イコール";
    case U'/': case U'⁄': return "スラッシュ";
    case U'%': return "パーセント";
    case U'°': return "ド";
    case U'#': return "シャープ";
    case U'@': return "アットマーク";
    case U'&': return "アンド";
    case U'~': case U'〜': return "カラ";
    case U'¥': return "エン";
    case U'$': return "ドル";
    case U'〒': return "ユウビンバンゴウ";
    case U'○': return "マル";
    case U'<': return "ショウナリ";
    case U'>': return "ダイナリ";
    case U'α': return "アルファ";
    case U'β': return "ベータ";
    case U'γ': return "ガンマ";
    case U'Δ': case U'δ': return "デルタ";
    case U'λ': return "ラムダ";
    case U'μ': return "ミュー";
    case U'π': return "パイ";
    case U'Σ': case U'σ': return "シグマ";
    case U'Ω': case U'ω': return "オメガ";
    default: return nullptr;
    }
}

char kanji_digit(char32_t c)
{
    switch (c) {
    case U'零': case U'〇': return '0';
    case U'一': return '1';
    case U'二': return '2';
    case U'三': return '3';
    case U'四': return '4';
    case U'五': return '5';
    case U'六': return '6';
    case U'七': return '7';
    case U'八': return '8';
    case U'九': return '9';
    default: return 0;
    }
}

bool numeric(char32_t c) { return is_ascii_digit(c) || is_kanji_number(c); }

std::string read_number(uint64_t n)
{
    if (n == 0)
        return kDigits[0];
    std::string out;
    struct Scale { uint64_t s; const char *t; };
    constexpr Scale scales[4] = {
        {1000000000000ULL, "チョウ"}, {100000000ULL, "オク"}, {10000ULL, "マン"}, {1ULL, ""}
    };
    struct Place { uint64_t p; const char *s; };
    constexpr Place places[3] = {{1000, "セン"}, {100, "ヒャク"}, {10, "ジュウ"}};
    for (auto [scale, tail] : scales) {
        uint64_t group = (n / scale) % 10000ULL;
        if (group == 0)
            continue;
        for (auto [place, suf] : places) {
            uint64_t digit = group / place;
            group %= place;
            if (digit == 0) continue;
            if (place == 1000 && digit == 1 && (scale > 1 || !out.empty())) { out += "イッセン"; }
            else if (place == 1000 && digit == 3) { out += "サンゼン"; }
            else if (place == 1000 && digit == 8) { out += "ハッセン"; }
            else if (place == 100 && digit == 3)  { out += "サンビャク"; }
            else if (place == 100 && digit == 6)  { out += "ロッピャク"; }
            else if (place == 100 && digit == 8)  { out += "ハッピャク"; }
            else {
                if (digit > 1) out += kDigits[digit];
                out += suf;
            }
        }
        if (group > 0)
            out += kDigits[group];
        if (strcmp(tail, "チョウ") == 0 && ends_sokuon(out))
            geminate(out);
        out += tail;
    }
    return out;
}

std::string read_digits(const std::string &raw)
{
    std::string out;
    for (char c : raw)
        out += kDigits[uint8_t(c - '0')];
    return out;
}

std::string serial_digits(const char32_t *raw, size_t len, bool is_long)
{
    std::string out;
    for (size_t i = 0; i < len; i++) {
        out += kDigits[uint8_t(raw[i] - U'0')];
        if (is_long && (raw[i] == U'2' || raw[i] == U'5'))
            out += "ー";
    }
    return out;
}

bool is_dash(char32_t c)
{
    return c == U'-' || c == U'−' || c == U'ー' || c == U'‐' || c == U'―';
}

bool phone_part(const std::vector<char32_t> &text, size_t start, size_t &out_end, std::vector<Reading> &out)
{
    size_t first = start;
    while (first > 0 && (is_ascii_digit(text[first - 1]) ||
                         (first > 1 && is_dash(text[first - 1]) && is_ascii_digit(text[first - 2])))) {
        first--;
        if (start - first >= 13)
            return false;
    }
    size_t lengths[3] = {0, 0, 0};
    int group = 0;
    char32_t delim = 0;
    for (size_t i = first; i < text.size(); i++) {
        char32_t c = text[i];
        if (is_ascii_digit(c)) {
            lengths[group]++;
            if (lengths[group] > 5) return false;
        } else if (is_dash(c)) {
            if (group == 2 || (delim != 0 && delim != c)) return false;
            delim = c;
            group++;
        } else {
            break;
        }
    }
    if (delim == 0)
        return false;
    size_t cue_start = first >= 8 ? first - 8 : 0;
    bool valid = false;
    if (group == 1 && (lengths[0] == 3 || lengths[0] == 4) && lengths[1] == 4) {
        for (size_t i = cue_start; i < first; i++) {
            char32_t c0 = text[i];
            char32_t c1 = (i + 1 < first) ? text[i + 1] : 0;
            char32_t c2 = (i + 2 < first) ? text[i + 2] : 0;
            if (c0 == U'〒' ||
                (c0 == U'電' && c1 == U'話') ||
                (c0 == U'番' && c1 == U'号') ||
                (c0 == U'局' && c1 == U'番') ||
                (c0 == U'T' && c1 == U'E' && c2 == U'L') ||
                (c0 == U't' && c1 == U'e' && c2 == U'l')) {
                valid = true;
                break;
            }
        }
    } else if (group == 2 && lengths[0] >= 2 && lengths[0] <= 5 &&
               lengths[1] >= 1 && lengths[1] <= 4 &&
               lengths[2] >= 3 && lengths[2] <= 4) {
        size_t sum = lengths[0] + lengths[1] + lengths[2];
        valid = (text[first] == U'0' && (sum == 10 || sum == 11));
    }
    if (!valid)
        return false;
    if (text[start] == delim) {
        out_end = start + 1;
        out.push_back({ArcKind::Pause, "", 0.0, 0});
        return true;
    }
    size_t end = start;
    while (end < text.size() && is_ascii_digit(text[end]))
        end++;
    out_end = end;
    out.push_back({ArcKind::Number, serial_digits(text.data() + start, end - start, delim == U'ー'), -1.0, 0});
    return true;
}

std::string replace_last(uint64_t n, const char *four, bool short79)
{
    uint64_t last = n % 10;
    const char *suf = nullptr;
    if (last == 4) suf = four;
    else if (last == 7 && short79) suf = "シチ";
    else if (last == 9 && short79) suf = "ク";
    else return read_number(n);
    if (n == last) return suf;
    return read_number(n - last) + suf;
}

std::string read_day(uint64_t n)
{
    switch (n) {
    case 1:  return "ツイタチ";
    case 2:  return "フツカ";
    case 3:  return "ミッカ";
    case 4:  return "ヨッカ";
    case 5:  return "イツカ";
    case 6:  return "ムイカ";
    case 7:  return "ナノカ";
    case 8:  return "ヨウカ";
    case 9:  return "ココノカ";
    case 10: return "トオカ";
    case 14: return "ジュウヨッカ";
    case 20: return "ハツカ";
    case 24: return "ニジュウヨッカ";
    default: return replace_last(n, "ヨン", true) + "ニチ";
    }
}

std::string read_month(uint64_t n) { return replace_last(n, "シ", true) + "ガツ"; }

std::string read_count(uint64_t n, Suffix s)
{
    const char *suf = s.surf;
    const char *end = s.kana;
    if (strcmp(suf, "人") == 0) {
        if (n == 1) return "ヒトリ";
        if (n == 2) return "フタリ";
        return replace_last(n, "ヨ", false) + end;
    }
    if (strcmp(suf, "年") == 0 || strcmp(suf, "年生") == 0 || strcmp(suf, "人前") == 0)
        return replace_last(n, "ヨ", false) + end;
    if (strcmp(suf, "人組") == 0 || strcmp(suf, "人掛け") == 0)
        return read_count(n, {"人", "ニン"}) + end;
    if (strcmp(suf, "組") == 0 || strcmp(suf, "口") == 0 || strcmp(suf, "塗り") == 0 ||
        strcmp(suf, "品") == 0 || strcmp(suf, "通り") == 0) {
        if (n == 1) return std::string("ヒト") + end;
        if (n == 2) return std::string("フタ") + end;
        if (strcmp(suf, "塗り") == 0) return {};
        return read_number(n) + end;
    }
    if (strcmp(suf, "日間") == 0 || strcmp(suf, "日中") == 0 || strcmp(suf, "日目") == 0) {
        if (strcmp(suf, "日中") == 0 && n != 1) return {};
        std::string stem = (n >= 2 && n <= 31 && n != 20) ? read_day(n) : (read_number(n) + "ニチ");
        return stem + end;
    }
    if (strcmp(suf, "時") == 0 || strcmp(suf, "時間") == 0) {
        std::string hour = (n == 0) ? std::string("レイ") : replace_last(n, "ヨ", true);
        return hour + end;
    }
    if (strcmp(suf, "つ") == 0) {
        return (n >= 1 && n <= 10) ? std::string(kObjects[n - 1]) : std::string();
    }
    if ((strcmp(suf, "歳") == 0 || strcmp(suf, "才") == 0) && n == 20)
        return "ハタチ";

    std::string word = (n == 0 && (strcmp(suf, "分") == 0 || strcmp(suf, "秒") == 0))
                           ? std::string("レイ") : read_number(n);
    const char *semi = nullptr, *voiced = nullptr;
    if (strcmp(suf, "本") == 0)      { semi = "ポン"; voiced = "ボン"; }
    else if (strcmp(suf, "匹") == 0) { semi = "ピキ"; voiced = "ビキ"; }
    else if (strcmp(suf, "杯") == 0) { semi = "パイ"; voiced = "バイ"; }
    else if (strcmp(suf, "分") == 0) { semi = "プン"; voiced = "プン"; }
    else if (strcmp(suf, "泊") == 0) { semi = "パク"; voiced = "パク"; }
    else if (strcmp(suf, "敗") == 0) { semi = "パイ"; voiced = "パイ"; }
    else if (strcmp(suf, "発") == 0) { semi = "パツ"; voiced = "パツ"; }
    if (semi) {
        if (ends_geminate(word)) { geminate(word); return word + semi; }
        if (ends_any(word, {"サン", "セン", "ゼン", "マン"}) || (strcmp(suf, "分") == 0 && n % 10 == 4))
            return word + voiced;
        return word + end;
    }
    if (strcmp(suf, "階") == 0 && n % 10 == 3)
        end = "ガイ";
    bool contract = false;
    if (strcmp(suf, "キロ") == 0)
        contract = ends_any(word, {"ロク", "ジュウ", "ャク"});
    else if (strcmp(suf, "クラス") == 0 || strcmp(suf, "パーセント") == 0)
        contract = ends_with(word, "ジュウ");
    else if (strncmp(end, "カ", 3) == 0 || strncmp(end, "キ", 3) == 0 || strncmp(end, "ク", 3) == 0 ||
             strncmp(end, "ケ", 3) == 0 || strncmp(end, "コ", 3) == 0)
        contract = ends_geminate(word);
    else if (strncmp(end, "サ", 3) == 0 || strncmp(end, "シ", 3) == 0 || strncmp(end, "ス", 3) == 0 ||
             strncmp(end, "セ", 3) == 0 || strncmp(end, "ソ", 3) == 0 || strncmp(end, "タ", 3) == 0 ||
             strncmp(end, "チ", 3) == 0 || strncmp(end, "ツ", 3) == 0 || strncmp(end, "テ", 3) == 0 ||
             strncmp(end, "ト", 3) == 0)
        contract = ends_sokuon(word);
    if (contract)
        geminate(word);
    return word + end;
}

struct Field {
    std::string raw;
    uint64_t value = 0;
};

bool read_calendar(const std::vector<Field> &fields, std::string &out)
{
    bool has_y = false;
    uint64_t y_val = 2000;
    const Field *m = nullptr, *d = nullptr;
    if (fields.size() == 2) {
        m = &fields[0]; d = &fields[1];
    } else if (fields.size() == 3 && fields[0].raw.size() <= 4 && fields[0].value != 0) {
        has_y = true; y_val = fields[0].value; m = &fields[1]; d = &fields[2];
    } else {
        return false;
    }
    if (m->raw.size() > 2 || d->raw.size() > 2 || d->value == 0)
        return false;
    bool leap = (y_val % 4 == 0) && (y_val % 100 != 0 || y_val % 400 == 0);
    uint64_t days = 0;
    switch (m->value) {
    case 1: case 3: case 5: case 7: case 8: case 10: case 12: days = 31; break;
    case 4: case 6: case 9: case 11: days = 30; break;
    case 2: days = leap ? 29 : 28; break;
    default: return false;
    }
    if (d->value > days)
        return false;
    out = (has_y ? read_count(y_val, {"年", "ネン"}) : std::string()) + read_month(m->value) + read_day(d->value);
    return true;
}

bool read_clock(const std::vector<Field> &fields, bool colon, std::string &out)
{
    for (const auto &f : fields)
        if (f.raw.size() > 2) return false;
    if (colon) {
        for (size_t i = 1; i < fields.size(); i++)
            if (fields[i].raw.size() != 2) return false;
    }
    uint64_t h = fields[0].value, m = fields[1].value;
    bool has_s = fields.size() > 2;
    uint64_t s = has_s ? fields[2].value : 0;
    if (h > 24 || m > 59 || s > 59 || (h == 24 && (m != 0 || s != 0)))
        return false;
    out = read_count(h, {"時", "ジ"});
    if (m != 0 || has_s || !colon)
        out += read_count(m, {"分", "フン"});
    if (has_s)
        out += read_count(s, {"秒", "ビョウ"});
    return true;
}

std::string read_cardinal(const std::vector<Field> &fields, const Suffix *unit)
{
    const Field &first = fields[0];
    const char *suf = unit ? unit->surf : "";
    const char *tail = unit ? unit->kana : "";
    std::string word = read_number(first.value);
    if (fields.size() > 1) {
        if (first.value == 0) word = "レイ";
        else if (ends_sokuon(word)) geminate(word);
        word += "テン";
        word += read_digits(fields[1].raw);
    } else if (!unit && first.raw.size() > 1 && first.raw[0] == '0') {
        word = read_digits(first.raw);
    } else if (((strcmp(suf, "kg") == 0 || strcmp(suf, "km") == 0 || strcmp(suf, "km/h") == 0 ||
                 strcmp(suf, "kW") == 0 || strcmp(suf, "kHz") == 0) &&
                ends_any(word, {"ロク", "ジュウ", "ャク"})) ||
               (strcmp(suf, "cm") == 0 && ends_sokuon(word)) ||
               (strcmp(suf, "%") == 0 && ends_with(word, "ジュウ"))) {
        geminate(word);
    }
    if (strcmp(suf, "km/h") == 0) word = "ジソク" + word;
    else if (strcmp(suf, "m/s") == 0) word = "ビョウソク" + word;
    return word + tail;
}

enum class FinalTag : uint8_t {
    None = 0, Number, Unit, Code, Counter, Fraction, Measured, Date, YearMonth, Time, HalfHour
};

struct Final {
    FinalTag tag = FinalTag::None;
    Suffix suffix = {"", ""};
    const char *sep = "";
    bool flag = false;
};

void emit_final(const Final &fin, const std::vector<Field> &fields, std::vector<Reading> &out)
{
    out.clear();
    uint64_t n = fields[0].value;
    switch (fin.tag) {
    case FinalTag::Number:
        out.push_back({ArcKind::Number, read_cardinal(fields, nullptr), -1.0, 0});
        return;
    case FinalTag::Unit:
        out.push_back({ArcKind::Unit, read_cardinal(fields, &fin.suffix), -1.0, 0});
        return;
    case FinalTag::Code:
        if (fields[0].raw.size() == 1 && n != 0)
            out.push_back({ArcKind::Unit, std::string(kEnglishNumbers[n]) + fin.suffix.kana, -1.0, 0});
        return;
    case FinalTag::Fraction: {
        uint64_t m = fields[1].value;
        bool jp_frac = (strcmp(fin.sep, "分の") == 0);
        uint64_t top = jp_frac ? m : n;
        uint64_t bot = jp_frac ? n : m;
        if (bot == 0) return;
        std::string pre = read_number(bot) + "ブンノ";
        std::string full = pre + read_number(top);
        uint16_t acc = fraction_accent(pre, full);
        out.push_back({ArcKind::Fraction, full, -1.0, acc});
        if (strcmp(fin.sep, "/") == 0) {
            std::string dt;
            if (read_calendar(fields, dt)) {
                uint16_t dacc = date_accent(dt, fields.back().value);
                out.push_back({ArcKind::Date, dt, -1.0, dacc});
            }
        }
        return;
    }
    case FinalTag::Measured: {
        uint64_t denom = fields[1].value;
        if (denom == 0) return;
        std::vector<Field> f0 = {fields[0]};
        std::string val = fin.flag ? read_cardinal(f0, &fin.suffix) : read_count(n, fin.suffix);
        if (val.empty()) return;
        std::string pre = read_number(denom) + "ブンノ";
        std::string full = pre + val;
        out.push_back({ArcKind::Fraction, full, -1.0, fraction_accent(pre, full)});
        return;
    }
    case FinalTag::Date: {
        if (fin.flag && fields[0].raw.size() != 4) return;
        std::string dt;
        if (!read_calendar(fields, dt)) return;
        uint64_t d = fields.back().value;
        uint16_t dacc = date_accent(dt, d);
        if (d == 17 || d == 27) {
            std::string alt = dt.substr(0, dt.size() - strlen("シチニチ")) + "ナナニチ";
            uint16_t aacc = date_accent(alt, d);
            out.push_back({ArcKind::Date, dt, -1.0, dacc});
            out.push_back({ArcKind::Date, alt, -1.0, aacc});
            return;
        }
        out.push_back({ArcKind::Date, dt, -1.0, dacc});
        return;
    }
    case FinalTag::YearMonth: {
        uint64_t m = fields[1].value;
        if (n < 1 || n > 9999 || m < 1 || m > 12) return;
        out.push_back({ArcKind::Date, read_count(n, {"年", "ネン"}) + read_month(m), -1.0, 0});
        return;
    }
    case FinalTag::Time: {
        std::string tm;
        if (read_clock(fields, fin.flag, tm))
            out.push_back({ArcKind::Time, tm, -1.0, 0});
        return;
    }
    case FinalTag::HalfHour:
        if (n < 24)
            out.push_back({ArcKind::Time, read_count(n, {"時", "ジ"}) + "ハン", -1.0, 0});
        return;
    case FinalTag::Counter: {
        if (strcmp(fin.suffix.surf, "日") == 0 && n >= 1 && n <= 31) {
            std::string dk = read_day(n);
            out.push_back({ArcKind::Date, dk, -1.0, date_accent(dk, n)});
            if (n == 1 || n == 20)
                out.push_back({ArcKind::Counter, read_count(n, fin.suffix), -1.0, 0});
            return;
        }
        if (strcmp(fin.suffix.surf, "月") == 0) {
            if (n >= 1 && n <= 12) out.push_back({ArcKind::Date, read_month(n), -1.0, 0});
            return;
        }
        if (strcmp(fin.suffix.surf, "時") == 0 && n > 24) return;
        std::string k = read_count(n, fin.suffix);
        if (!k.empty())
            out.push_back({ArcKind::Counter, k, -1.0, 0});
        return;
    }
    case FinalTag::None:
        return;
    }
}

struct State {
    std::vector<std::pair<char32_t, int>> edges;
    Final output{};
    int next(char32_t c) const
    {
        for (const auto &e : edges)
            if (e.first == c) return e.second;
        return -1;
    }
};

constexpr char32_t kFieldCh = 0;

void utf8_raw_to_u32(const char *s, size_t len, std::vector<char32_t> &out)
{
    out.clear();
    const auto *u = reinterpret_cast<const uint8_t *>(s);
    size_t i = 0;
    while (i < len) {
        uint8_t b0 = u[i];
        if (b0 < 0x80u) { out.push_back(b0); i++; }
        else if (b0 < 0xE0u) {
            out.push_back(((char32_t)(b0 & 0x1Fu) << 6) | (u[i + 1] & 0x3Fu));
            i += 2;
        } else if (b0 < 0xF0u) {
            out.push_back(((char32_t)(b0 & 0x0Fu) << 12) | ((char32_t)(u[i + 1] & 0x3Fu) << 6) | (u[i + 2] & 0x3Fu));
            i += 3;
        } else {
            out.push_back(((char32_t)(b0 & 0x07u) << 18) | ((char32_t)(u[i + 1] & 0x3Fu) << 12) |
                          ((char32_t)(u[i + 2] & 0x3Fu) << 6) | (u[i + 3] & 0x3Fu));
            i += 4;
        }
    }
}

const std::vector<State> &machine()
{
    static const std::vector<State> kStates = []() {
        std::vector<State> states(1);
        auto add = [&](const char *pat, size_t pat_len, const char *suf, Final fin) {
            std::vector<char32_t> seq, s2;
            utf8_raw_to_u32(pat, pat_len, seq);
            utf8_raw_to_u32(suf, strlen(suf), s2);
            seq.insert(seq.end(), s2.begin(), s2.end());
            int st = 0;
            for (char32_t c : seq) {
                int nxt = states[st].next(c);
                if (nxt < 0) {
                    nxt = int(states.size());
                    states[st].edges.push_back({c, nxt});
                    states.emplace_back();
                }
                st = nxt;
            }
            states[st].output = fin;
        };
        #define ADD_LIT(lit, suf, fin) add(lit, sizeof(lit) - 1, suf, fin)
        ADD_LIT("\0", "", (Final{FinalTag::Number, {}, "", false}));
        ADD_LIT("\0.\0", "", (Final{FinalTag::Number, {}, "", false}));
        ADD_LIT("\0/\0", "", (Final{FinalTag::Fraction, {}, "/", false}));
        ADD_LIT("\0⁄\0", "", (Final{FinalTag::Fraction, {}, "⁄", false}));
        ADD_LIT("\0分の\0", "", (Final{FinalTag::Fraction, {}, "分の", false}));
        ADD_LIT("\0/\0/\0", "", (Final{FinalTag::Date, {}, "", true}));
        ADD_LIT("\0-\0-\0", "", (Final{FinalTag::Date, {}, "", true}));
        ADD_LIT("\0月\0日", "", (Final{FinalTag::Date, {}, "", false}));
        ADD_LIT("\0年\0月", "", (Final{FinalTag::YearMonth, {}, "", false}));
        ADD_LIT("\0年\0月\0日", "", (Final{FinalTag::Date, {}, "", false}));
        ADD_LIT("\0:\0", "", (Final{FinalTag::Time, {}, "", true}));
        ADD_LIT("\0:\0:\0", "", (Final{FinalTag::Time, {}, "", true}));
        ADD_LIT("\0時\0分", "", (Final{FinalTag::Time, {}, "", false}));
        ADD_LIT("\0時\0分\0秒", "", (Final{FinalTag::Time, {}, "", false}));
        ADD_LIT("\0時半", "", (Final{FinalTag::HalfHour, {}, "", false}));
        for (const auto &s : kCounters) {
            ADD_LIT("\0", s.surf, (Final{FinalTag::Counter, s, "", false}));
            if (strcmp(s.surf, "個") == 0 || strcmp(s.surf, "本") == 0 || strcmp(s.surf, "杯") == 0)
                ADD_LIT("\0/\0", s.surf, (Final{FinalTag::Measured, s, "", false}));
        }
        for (const auto &s : kCodes)
            ADD_LIT("\0", s.surf, (Final{FinalTag::Code, s, "", false}));
        for (const auto &s : kUnits) {
            ADD_LIT("\0", s.surf, (Final{FinalTag::Unit, s, "", false}));
            ADD_LIT("\0.\0", s.surf, (Final{FinalTag::Unit, s, "", false}));
            ADD_LIT("\0/\0", s.surf, (Final{FinalTag::Measured, s, "", true}));
        }
        #undef ADD_LIT
        return states;
    }();
    return kStates;
}

bool kanji_number(const char32_t *raw, size_t len, std::string &out)
{
    std::vector<char32_t> mapped;
    mapped.reserve(len);
    bool all_ascii = true;
    for (size_t i = 0; i < len; i++) {
        char d = kanji_digit(raw[i]);
        char32_t c = d ? char32_t(d) : raw[i];
        mapped.push_back(c);
        if (c >= 128) all_ascii = false;
    }
    if (all_ascii) {
        out.clear();
        for (char32_t c : mapped) out.push_back(char(c));
        return true;
    }
    uint64_t value = 0, group = 0;
    uint64_t place = 10000ULL, scale = 10000000000000000ULL;
    uint64_t pending = 0;
    size_t dlen = 0;
    for (char32_t c : mapped) {
        if (is_ascii_digit(c)) {
            uint64_t d = uint64_t(c - U'0');
            if (pending > (UINT64_MAX - d) / 10ULL) return false;
            pending = pending * 10ULL + d;
            dlen++;
            continue;
        }
        uint64_t unit = 0;
        switch (c) {
        case U'十': unit = 10ULL; break;
        case U'百': unit = 100ULL; break;
        case U'千': unit = 1000ULL; break;
        case U'万': unit = 10000ULL; break;
        case U'億': unit = 100000000ULL; break;
        case U'兆': unit = 1000000000000ULL; break;
        default: return false;
        }
        if (unit < 10000ULL) {
            if (unit >= place || dlen > 1 || (dlen == 1 && pending == 0)) return false;
            place = unit;
            group += (pending > 0 ? pending : 1ULL) * place;
        } else {
            if (unit >= scale || pending >= place || group + pending == 0) return false;
            scale = unit;
            value += (group + pending) * scale;
            group = 0;
            place = 10000ULL;
        }
        pending = 0;
        dlen = 0;
    }
    if (pending >= place) return false;
    out = std::to_string(value + group + pending);
    return true;
}

bool read_field(const std::vector<char32_t> &text, size_t start, bool grouped, size_t &out_end, std::string &out_raw)
{
    size_t end = start;
    while (end < text.size() && is_ascii_digit(text[end]))
        end++;
    if ((grouped || end == start) && end < text.size() && is_kanji_number(text[end])) {
        size_t stop = end;
        size_t limit = std::min(text.size(), start + 32);
        while (stop < limit && numeric(text[stop]))
            stop++;
        if (stop > end) {
            if (kanji_number(text.data() + start, stop - start, out_raw)) {
                out_end = stop;
                return true;
            }
            if (start == end)
                return false;
        }
    }
    if (grouped && end - start <= 3) {
        while (end < text.size() && text[end] == U',') {
            if (end + 4 > text.size()) break;
            if (!is_ascii_digit(text[end + 1]) || !is_ascii_digit(text[end + 2]) || !is_ascii_digit(text[end + 3]))
                break;
            if (end + 4 < text.size() && is_ascii_digit(text[end + 4]))
                break;
            end += 4;
        }
    }
    out_raw.clear();
    for (size_t i = start; i < end; i++)
        if (text[i] != U',') out_raw.push_back(char(text[i]));
    out_end = end;
    return true;
}

bool suffix_eq_u32(const std::vector<char32_t> &text, size_t end, std::initializer_list<char32_t> pat)
{
    if (end < pat.size()) return false;
    size_t i = end - pat.size();
    for (char32_t c : pat) {
        if (text[i++] != c) return false;
    }
    return true;
}

size_t scan_numeric(const std::vector<char32_t> &text, size_t start, std::vector<Reading> &best_out)
{
    const auto &states = machine();
    size_t cursor = start;
    int state = 0;
    std::vector<Field> fields;
    fields.reserve(3);
    size_t best_end = start;
    best_out.clear();

    while (cursor < text.size()) {
        char32_t c = text[cursor];
        if (c == kFieldCh) break;
        bool is_inp = numeric(c) && states[state].next(kFieldCh) >= 0;
        int nxt = states[state].next(is_inp ? kFieldCh : c);
        if (nxt < 0) break;
        state = nxt;
        if (is_inp) {
            size_t stop = 0;
            std::string raw;
            if (!read_field(text, cursor, fields.empty(), stop, raw)) break;
            cursor = stop;
            if (raw.size() > 16) {
                if (fields.empty()) {
                    best_out.clear();
                    best_out.push_back({ArcKind::Number, read_digits(raw), -1.0, 0});
                    return cursor;
                }
                return best_end;
            }
            uint64_t val = 0;
            for (char ch : raw) val = val * 10ULL + uint64_t(ch - '0');
            fields.push_back({std::move(raw), val});
        } else {
            cursor++;
        }
        const Final &output = states[state].output;
        if (output.tag != FinalTag::None) {
            if ((output.tag == FinalTag::Unit || output.tag == FinalTag::Measured || output.tag == FinalTag::Code) &&
                cursor < text.size() && is_ascii_alpha(text[cursor])) {
                continue;
            }
            char32_t prev = start > 0 ? text[start - 1] : 0;
            char32_t next = cursor < text.size() ? text[cursor] : 0;
            if (output.tag == FinalTag::Counter) {
                const char *sf = output.suffix.surf;
                if ((strcmp(sf, "年生") == 0 && (next == U'ま' || next == U'れ')) ||
                    (strcmp(sf, "世") == 0 && (next == U'代' || next == U'帯' || next == U'界')) ||
                    (strcmp(sf, "時") == 0 && next == U'代') ||
                    (strcmp(sf, "分") == 0 && (next == U'野' || next == U'類' || next == U'割')) ||
                    (strcmp(sf, "日") == 0 && next == U'曜') ||
                    (strcmp(sf, "発") == 0 && (next == U'表' || next == U'売'))) {
                    continue;
                }
            }
            std::vector<Reading> readings;
            if (output.tag == FinalTag::Counter && strcmp(output.suffix.surf, "分") == 0 &&
                (prev == U'勝' || prev == U'敗')) {
                readings.push_back({ArcKind::Counter, read_number(fields[0].value) + "ワケ", -1.0, 0});
            } else if (output.tag == FinalTag::Counter && strcmp(output.suffix.surf, "組") == 0 && prev == U'年') {
                readings.push_back({ArcKind::Counter, read_number(fields[0].value) + "クミ", -1.0, 0});
            } else if (output.tag == FinalTag::Counter && strcmp(output.suffix.surf, "番") == 0 &&
                       fields[0].raw == "110" && next != U'目') {
                readings.push_back({ArcKind::Counter, "ヒャクトオバン", -1.0, 0});
            } else if (output.tag == FinalTag::Number && (cursor - start) >= 3 && (cursor - start) <= 6 &&
                       std::all_of(text.begin() + start, text.begin() + cursor, is_ascii_digit) &&
                       (suffix_eq_u32(text, start, {U'局', U'番'}) || suffix_eq_u32(text, start, {U'内', U'線'}) ||
                        suffix_eq_u32(text, start, {U'番', U'号'}) || suffix_eq_u32(text, start, {U'請', U'求', U'書'}) ||
                        suffix_eq_u32(text, start, {U'図', U'録'}) || suffix_eq_u32(text, start, {U'コ', U'ー', U'ド'}) ||
                        suffix_eq_u32(text, start, {U'型', U'番'}) ||
                        (cursor + 2 <= text.size() && text[cursor] == U'編' && text[cursor + 1] == U'成'))) {
                bool is_long = suffix_eq_u32(text, start, {U'局', U'番'}) || suffix_eq_u32(text, start, {U'内', U'線'});
                readings.push_back({ArcKind::Number, serial_digits(text.data() + start, cursor - start, is_long), -1.0, 0});
            } else if (output.tag == FinalTag::Counter && strcmp(output.suffix.surf, "号") == 0 && next == U'室' &&
                       (cursor - start) >= 4 && (cursor - start) <= 5 &&
                       std::all_of(text.begin() + start, text.begin() + cursor - 1, is_ascii_digit)) {
                readings.push_back({ArcKind::Counter, serial_digits(text.data() + start, cursor - start - 1, false) + "ゴウ", -1.0, 0});
                if (text[start] != U'0') {
                    std::vector<Reading> extra;
                    emit_final(output, fields, extra);
                    readings.insert(readings.end(), extra.begin(), extra.end());
                }
            } else if (output.tag == FinalTag::Number && cursor == start + 1 &&
                       text[start] >= U'1' && text[start] <= U'9' &&
                       start >= 2 && is_ascii_alpha(text[start - 2]) && is_ascii_alpha(text[start - 1])) {
                readings.push_back({ArcKind::Number, kEnglishNumbers[fields[0].value], -1.0, 0});
            } else {
                emit_final(output, fields, readings);
            }
            if (!readings.empty()) {
                best_end = cursor;
                best_out = std::move(readings);
            }
        }
    }
    if (start > 0 && text[start - 1] == U'何' && (text[start] == U'百' || text[start] == U'千')) {
        const char *init = (text[start] == U'百') ? "ヒ" : "セ";
        const char *voic = (text[start] == U'百') ? "ビ" : "ゼ";
        for (auto &r : best_out) {
            if (starts_with(r.kana, init))
                r.kana.replace(0, 3, voic);
        }
    }
    return best_end;
}

bool is_jp(char32_t c) { return is_kana(c) || (c >= 0x3400u && c <= 0x9FFFu); }

bool is_separator(const std::vector<char32_t> &text, size_t start)
{
    char32_t c = text[start];
    char32_t left = start > 0 ? text[start - 1] : 0;
    char32_t right = (start + 1 < text.size()) ? text[start + 1] : 0;
    switch (c) {
    case U'●': case U'■': case U'□': case U'◆': case U'◇': case U'★': case U'☆':
    case U'◎': case U'▼': case U'▽': case U'▶': case U'▷': case U'•': case U'♪':
        return true;
    case U'▲': case U'△':
        return !is_ascii_digit(right);
    case U'<':
        return (is_jp(right) && !numeric(right)) || right == U'<';
    case U'>':
        return (is_jp(left) && !numeric(left)) || left == U'>' || right == U'>' ||
               (start == 0 && (right == U' ' || is_jp(right)));
    case U'~': case U'〜': {
        char32_t r2 = (start + 2 < text.size()) ? text[start + 2] : 0;
        bool unit_r2 = (r2 == U'c' || r2 == U'm' || r2 == U'k' || r2 == U'g' || r2 == U'人' || r2 == U'社' ||
                        r2 == U'店' || r2 == U'回' || r2 == U'箱' || r2 == U'個' || r2 == U'匹' || r2 == U'件' ||
                        r2 == U'冊' || r2 == U'台' || r2 == U'本' || r2 == U'枚' || r2 == U'種' || r2 == U'曲' ||
                        r2 == U'カ' || r2 == U'キ' || r2 == U'ク' || r2 == U'ヶ' || r2 == U'箇');
        bool range_pair = (left >= U'2' && left <= U'8') && (start < 2 || !is_ascii_digit(text[start - 2])) &&
                          (right == left + 1) && unit_r2;
        bool open_jp = is_jp(right) && (start == 0 || left == U'「' || left == U'『' || left == U'(');
        bool not_time = !(left == U'秒' || left == U'分' || left == U'時' || left == U'日' ||
                          left == U'月' || left == U'年' || left == U'円');
        bool end_right = (start + 1 == text.size()) || right == U'。' || right == U'!' || right == U'?' ||
                         right == U'、' || right == U',' || right == U'」' || right == U'』' ||
                         right == U')' || right == U'~' || right == U'〜';
        return range_pair || open_jp || (is_jp(left) && not_time && end_right);
    }
    case U'/':
        if (start >= 2 && is_ascii_alpha(text[start - 2]) && is_ascii_alpha(text[start - 1]) && is_ascii_alpha(right))
            return true;
        return is_jp(left) && is_jp(right);
    case U'&':
        return is_jp(left) && is_jp(right);
    case U'=': case U'-': case U'−': {
        if (c != U'=' && start > 0) {
            char32_t before = (left == U' ' && start >= 2) ? text[start - 2] : left;
            if (before == U'年' || before == U'日') {
                size_t p = start + 1 + (right == U' ' ? 1 : 0);
                if (p + 1 < text.size() && text[p] == U'現' && text[p + 1] == U'在')
                    return true;
                if (p < text.size() && text[p] == U'前') p++;
                size_t cnt = 0;
                while (cnt < 4 && p + cnt < text.size() && is_ascii_digit(text[p + cnt]))
                    cnt++;
                if (cnt > 0 && p + cnt < text.size() && text[p + cnt] == U'年') {
                    size_t after = p + cnt + 1;
                    bool is_eq = (after < text.size() && text[after] == U'=') ||
                                 (after + 1 < text.size() && text[after] == U' ' && text[after + 1] == U'=');
                    return !is_eq;
                }
            }
        }
        return (left >= U'ァ' && left <= U'ー' && right >= U'ァ' && right <= U'ー') ||
               (c != U'=' && left == U'日' && is_kana(right));
    }
    case U'→': case U'⇒': case U'↔':
        return start > 0 && start + 1 < text.size();
    default:
        return false;
    }
}

} // namespace

bool is_kanji_number(char32_t c)
{
    return c == U'十' || c == U'百' || c == U'千' || c == U'万' || c == U'億' || c == U'兆' || kanji_digit(c) != 0;
}

size_t wfst_transduce(const std::vector<char32_t> &text, size_t start, std::vector<Reading> &out)
{
    out.clear();
    if (start >= text.size())
        return start;
    char32_t c = text[start];
    if (is_ascii_digit(c) || (is_dash(c) && start > 0 && is_ascii_digit(text[start - 1]))) {
        size_t pend = start;
        if (phone_part(text, start, pend, out))
            return pend;
    }
    if (numeric(c))
        return scan_numeric(text, start, out);
    if (is_separator(text, start)) {
        out.push_back({ArcKind::Pause, "", 0.0, 0});
        return start + 1;
    }
    const char *pron = symbol_reading(c);
    if (!pron)
        return start;
    if ((c == U'+' || c == U'-' || c == U'−' || c == U'±' || c == U'¥' || c == U'$' || c == U'▲' || c == U'△') &&
        start + 1 < text.size() && is_ascii_digit(text[start + 1])) {
        std::vector<Reading> sub;
        size_t end = scan_numeric(text, start + 1, sub);
        if (c == U'¥' || c == U'$') {
            if (!sub.empty() && sub[0].kind == ArcKind::Number) {
                out.push_back({ArcKind::Unit, sub[0].kana + pron, -1.0, 0});
                return end;
            }
        } else {
            size_t shift = mora_count(pron);
            for (auto &r : sub) {
                if (r.kind == ArcKind::Number || r.kind == ArcKind::Unit || r.kind == ArcKind::Fraction) {
                    r.kana = std::string(pron) + r.kana;
                    if (r.accent > 0) r.accent = uint16_t(r.accent + shift);
                    out.push_back(std::move(r));
                }
            }
            if (!out.empty())
                return end;
        }
    }
    out.push_back({ArcKind::Symbol, pron, -1.0, 0});
    return start + 1;
}

} // namespace lexibit
