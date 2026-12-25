/* SPDX-License-Identifier: Apache-2.0
 *
 * museStopWatch: compact English-word to katakana preprocessor for OpenJTalk.
 * Dictionary data derived from simulacra-inc/chibi-yomi words.tsv (Apache-2.0).
 */
#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Exact lookup of a lowercase ASCII key[0..key_len).
 * Writes UTF-8 katakana (NOT NUL-terminated) to out[0..out_cap).
 * Returns UTF-8 byte length (> 0) if found, 0 if not found, or -1 if out_cap is too small. */
int msw_en_words_lookup(const char *key, size_t key_len, char *out, size_t out_cap);

/* Expand English words and phrases inside UTF-8 src[0..src_len) into katakana.
 * Writes NUL-terminated UTF-8 to dst[0..dst_cap).
 * Short acronyms (e.g. AI, USB, CPU, ESP32) and unknown words pass through
 * unchanged so OpenJTalk reads them with its existing rules.
 * Returns output length in bytes (excluding NUL), or -1 if dst_cap is exceeded. */
int msw_en_words_expand(const char *src, size_t src_len, char *dst, size_t dst_cap);

#ifdef __cplusplus
}
#endif
