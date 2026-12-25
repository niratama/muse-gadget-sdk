/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <type_traits>
#include <vector>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

namespace lexibit {

// Route all transient LexiBit containers (including <=512 B blocks that would
// otherwise hit CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL) to PSRAM on ESP32-S3,
// eliminating internal SRAM spikes and fragmentation during G2P inference.
template <class T>
struct PsramAlloc {
    using value_type = T;
    using is_always_equal = std::true_type;
    PsramAlloc() noexcept = default;
    template <class U> PsramAlloc(const PsramAlloc<U> &) noexcept {}
    T *allocate(std::size_t n)
    {
        if (n == 0) return nullptr;
        void *p = nullptr;
#ifdef ESP_PLATFORM
        p = heap_caps_malloc(n * sizeof(T), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!p) p = heap_caps_malloc(n * sizeof(T), MALLOC_CAP_8BIT);
#else
        p = std::malloc(n * sizeof(T));
#endif
        return static_cast<T *>(p);
    }
    void deallocate(T *p, std::size_t) noexcept { std::free(p); }
    template <class U> bool operator==(const PsramAlloc<U> &) const noexcept { return true; }
    template <class U> bool operator!=(const PsramAlloc<U> &) const noexcept { return false; }
};

template <class T>
using Vec = std::vector<T, PsramAlloc<T>>;
using Str = std::basic_string<char, std::char_traits<char>, PsramAlloc<char>>;

enum class ArcKind : uint8_t {
    Dict = 0,
    Patch,
    Kana,
    Number,
    Unit,
    Counter,
    Date,
    Time,
    Fraction,
    Symbol,
    Oov,
    Pause,
};

struct Entry {
    uint32_t start = 0; // char offset in normalized text
    uint32_t end = 0;
    Str reading; // UTF-8 katakana (or empty for pause/oov)
    uint16_t accent = 0;
    uint8_t join = 0;
    uint8_t cost = 0;
    uint8_t context = 0;
};

struct Arc {
    uint32_t start = 0;
    uint32_t end = 0;
    Entry entry;
    ArcKind kind = ArcKind::Dict;
    double score = 0.0;
};

struct Reading {
    ArcKind kind = ArcKind::Number;
    Str kana;
    double weight = -1.0;
    uint16_t accent = 0;
};

struct Phrase {
    uint32_t start = 0;
    uint32_t end = 0;
    Str reading;
    Vec<Str> moras;
    uint16_t accent = 0;
    Vec<uint8_t> pitch;
};

// --- LXB1 binary container headers (match pack_lexibit_msw.py) ---

struct Lxb1Header {
    char magic[4];
    uint32_t version;
    uint32_t total_bytes;
    uint32_t crc32;
    uint32_t lbq_off, lbq_len;
    uint32_t vocab_off, vocab_len;
    uint32_t slash_off, slash_len;
    uint32_t reading_off, reading_len;
    uint32_t lexicon_off, lexicon_len;
    uint16_t d, layers, rank, arch, pitch0, pitch1;
    uint32_t n_tensors;
    uint32_t reserved;
};
static_assert(sizeof(Lxb1Header) <= 128);

// --- Flash-mmap Vocab view ---

class VocabView {
public:
    bool init(const uint8_t *base, size_t len);

    uint16_t char_id(char32_t c) const;
    uint16_t part_id(char32_t c) const;
    bool has_ids(char32_t c) const;
    // Appends part IDs for `c` into `out` (falls back to [part_id(c)]).
    void part_ids(char32_t c, Vec<uint16_t> &out) const;
    char32_t phonetic(char32_t c) const; // 0 if none
    bool is_decimal(char32_t c) const;
    bool is_pause(char32_t c) const;

private:
    uint32_t n_chars_ = 0, n_parts_ = 0, n_ids_ = 0, n_ph_ = 0, n_dec_ = 0, n_pau_ = 0;
    const uint32_t *chars_cp_ = nullptr;
    const uint16_t *chars_id_ = nullptr;
    const uint32_t *parts_cp_ = nullptr;
    const uint16_t *parts_id_ = nullptr;
    const uint32_t *ids_cp_ = nullptr;
    const uint32_t *ids_meta_ = nullptr;
    const uint16_t *ids_pool_ = nullptr;
    const uint32_t *ph_from_ = nullptr;
    const uint32_t *ph_to_ = nullptr;
    const uint32_t *dec_ranges_ = nullptr;
    const uint32_t *pau_ranges_ = nullptr;
};

// --- Flash-mmap LOUDS Lexicon view ---

class LexiconView {
public:
    bool init(const uint8_t *base, size_t len);

    // Append all prefix matches starting at text[start..].
    void matches(const char32_t *text, size_t n, size_t start, Vec<Entry> &out) const;
    // Single-character base reading (UTF-8 katakana), or empty if absent.
    Str base_reading(char32_t c) const;
    // 256x256 connection cost matrix.
    const int8_t *connections() const { return conn_; }
    const uint8_t *orig_hdr16() const { return orig_hdr_; }
    uint16_t mixed_accent(const char32_t *word2, const Entry &e) const;

private:
    int find_sym(char32_t c) const;
    uint32_t select0(uint32_t z) const;
    int child(uint32_t node, char32_t c) const;
    bool is_terminal(uint32_t node) const;
    uint32_t term_rank(uint32_t node) const;
    const uint8_t *term_payload_ptr(uint32_t ridx) const;
    void decode_record_reading(const char32_t *surf, size_t slen, uint8_t b1,
                               const uint8_t *&p, const Str &prev_rd, Str &out) const;
    void append_node_records(uint32_t node, const char32_t *text, uint32_t start, uint32_t end,
                             Vec<Entry> &out) const;

    const uint8_t *orig_hdr_ = nullptr;
    uint32_t n_nodes_ = 0, n_terms_ = 0, n_recs_ = 0, n_syms_ = 0, n_bases_ = 0;
    uint32_t n_louds_words_ = 0, n_sel0_ = 0, n_term_words_ = 0, payload_len_ = 0;
    uint32_t lex_flags_ = 0;
    const uint32_t *alpha_ = nullptr;
    const uint32_t *root_ = nullptr;
    const uint64_t *louds_ = nullptr;
    const uint32_t *sel0_ = nullptr;
    const uint64_t *term_ = nullptr;
    const uint32_t *term_rank_ = nullptr;
    const uint16_t *sym_ = nullptr;
    const uint8_t *poff3_ = nullptr;
    const uint32_t *poff32_ = nullptr;
    const uint8_t *payload_ = nullptr;
    const int8_t *conn_ = nullptr;
    const uint32_t *bases_cp_ = nullptr;
    const uint32_t *bases_off_ = nullptr;
    const uint8_t *bases_pool_ = nullptr;
};

// --- UTF-8 / UTF-32 / Katakana utilities ---

void utf8_to_u32_nfkc(const char *s, size_t len, Vec<char32_t> &out);
void append_u32_as_utf8(Str &dst, char32_t cp);
void u32_slice_to_utf8(const char32_t *p, size_t len, Str &dst);
bool is_han(char32_t c);
bool is_kana(char32_t c);
bool is_small_kana(char32_t c);
bool is_ascii_alpha(char32_t c);
bool is_ascii_digit(char32_t c);
bool is_ascii_upper(char32_t c);
bool is_ascii_lower(char32_t c);
char32_t ascii_to_lower(char32_t c);
char32_t normalize_variant(char32_t c);
bool is_ignorable_symbol(char32_t c);

// Split UTF-8 katakana into moras (or count them).
size_t mora_count(const Str &reading);
void split_moras(const Str &reading, Vec<Str> &out);

// --- WFST ---
bool is_kanji_number(char32_t c);
size_t wfst_transduce(const Vec<char32_t> &text, size_t start, Vec<Reading> &out);
extern const char *const kEnglishNumbers[10];

// --- Lattice ---
void build_lattice(const Vec<char32_t> &text, const LexiconView &lex,
                   const VocabView &vocab, Vec<Vec<Arc>> &rows);

// --- Neural Network (flash-mmap LBQ9) ---
struct NetConfig {
    uint16_t d = 0, layers = 0, rank = 0, arch = 0, pitch0 = 0, pitch1 = 0;
    uint32_t n_tensors = 0;
};

class NetworkView {
public:
    bool init(const uint8_t *base, size_t len, const NetConfig &cfg);
    void set_int8_gemm(bool enable) { use_int8_ = enable; }
    bool int8_gemm() const { return use_int8_; }
    uint16_t d() const { return cfg_.d; }
    uint16_t arch() const { return cfg_.arch; }
    bool has_prosody() const { return cfg_.pitch0 > 0 || cfg_.pitch1 > 0; }
    bool paired() const { return cfg_.pitch0 > 0 && cfg_.pitch1 > 0; }
    bool needs_encoded_for_prosody() const { return cfg_.arch == 2 && has_prosody(); }

    // Scratch-backed forward passes (x has shape [T, d]).
    bool encode(const uint16_t *chars, const Vec<uint16_t> &parts_flat, const Vec<uint32_t> &parts_off,
                const float *feats8, size_t T, void *scratch, size_t scratch_bytes,
                Vec<float> &x_out) const;

    bool score_with_context(const float *x, size_t T,
                            const Vec<Arc> &arcs,
                            const uint8_t *contexts, // optional when arch==1
                            const float *edge_feats8,
                            void *scratch, size_t scratch_bytes,
                            Vec<float> &scores7_out) const;

    bool oov(const float *x, size_t T, size_t pos, float logits512[512]) const;

    bool prosody_with_context(const uint8_t *ids3, const float *feats24, size_t M,
                              const float *word_x, size_t n_words, const uint16_t *mora_word,
                              void *scratch, size_t scratch_bytes,
                              Vec<float> &scores5_out) const;

private:
    const uint8_t *tensor_ptr(uint32_t idx) const;
    const uint8_t *base_ = nullptr;
    size_t len_ = 0;
    const uint32_t *offs_ = nullptr;
    NetConfig cfg_{};
    bool use_int8_ = true;
};

// --- CRF, Priors, and Bridge to chibi-tts ---
void crf_inputs(const Vec<char32_t> &text, const Vec<Arc> &arcs,
                Vec<uint8_t> &ids3, Vec<float> &feats24);

bool crf_decode(const Vec<Arc> &arcs, const float *mora_scores5, size_t M,
                Vec<Phrase> &phrases);

void slash_adjust(const Vec<char32_t> &text, const Vec<Arc> &arcs,
                  Vec<double> &totals, const uint64_t *table, size_t table_len);

void reading_prior_adjust(const Vec<char32_t> &text, const Vec<Arc> &arcs,
                          Vec<double> &scores, Vec<size_t> &path,
                          const uint8_t *data, size_t len);

void reading_adjacent_adjust(const Vec<char32_t> &text, const Vec<Arc> &arcs,
                             const Vec<double> &scores, Vec<size_t> &path);

void infer_long_flags(const Vec<char32_t> &text, const Vec<Arc> &tokens,
                      const Vec<Phrase> &phrases, Vec<uint8_t> &flags);

int phrases_to_chibi_tokens(const Vec<char32_t> &text, const Vec<Arc> &tokens,
                            const Vec<Phrase> &phrases,
                            uint8_t *out_tokens, int out_cap);

} // namespace lexibit
