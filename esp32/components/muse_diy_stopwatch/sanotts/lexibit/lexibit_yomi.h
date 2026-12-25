/* SPDX-License-Identifier: Apache-2.0
 *
 * museStopWatch: native C++ flash-mmap LexiBit-Yomi frontend for chibi-tts.
 * Ported from sizumita/lexibit-yomi (Apache-2.0).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    double g2p_ms;
    double enc_ms;
    double edge_ms;
    double pros_ms;
    int n_chars;
    int n_arcs;
    int n_moras;
    int n_tokens;
} lexibit_stats_t;

/* Initialize LexiBit-Yomi against a flash-mmap'd LXB1 partition.
 * Does not copy weights or dictionary into RAM. */
bool lexibit_yomi_init(const void *lxb1_map, size_t lxb1_bytes);

/* Returns true if lexibit_yomi_init() has succeeded. */
bool lexibit_yomi_ready(void);

/* Enable or disable dynamic int8 activation quantization / ESP32-S3 PIE SIMD.
 * Enabled by default on ESP32-S3; can be toggled in host parity tests. */
void lexibit_yomi_set_int8_gemm(bool enable);

/* Convert UTF-8 Japanese/English text directly into chibi-tts packed tokens
 * (`(phone_id << 2) | (pitch & 3)`), including bridge.mjs long-vowel rules.
 * `scratch` / `scratch_bytes`: temporary work buffer (e.g. chibi ws->u, >= 256 KiB).
 * Returns token count (>0), 0 if nothing speakable, or -1 on overflow/error. */
int lexibit_yomi_to_chibi(const char *utf8_text, size_t utf8_len,
                          void *scratch, size_t scratch_bytes,
                          uint8_t *out_tokens, int out_cap,
                          lexibit_stats_t *stats);

/* Debug helper: run full G2P and write spoken reading (UTF-8) + raw reading +
 * phrase accents/pitch into caller buffers (for host parity tests & console). */
int lexibit_yomi_debug(const char *utf8_text, size_t utf8_len,
                       void *scratch, size_t scratch_bytes,
                       char *out_reading, size_t reading_cap,
                       char *out_spoken, size_t spoken_cap,
                       uint8_t *out_pitch, int pitch_cap, int *out_pitch_len,
                       uint8_t *out_accents, int acc_cap, int *out_acc_len,
                       lexibit_stats_t *stats);

#ifdef __cplusplus
}
#endif
