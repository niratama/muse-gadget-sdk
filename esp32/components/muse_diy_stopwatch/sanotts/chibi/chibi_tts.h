/* SPDX-License-Identifier: Apache-2.0
 *
 * museStopWatch: chibi-tts distilled engine (ESP32-S3, flash-mapped weights,
 * batched MLP decoder, 20-frame streaming vocoder, OpenJTalk phoneme mapper).
 *
 * Adapted from Corvelis/chibi-tts-esp32 and simulacra-inc/chibi-runtime
 * (Copyright 2026 Sakasegawa / AILogDev).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CHIBI_SAMPLE_RATE 24000
#define CHIBI_HOP         256
#define CHIBI_MAX_TOKENS  96
#define CHIBI_MAX_FRAMES  320   /* 320 * 256 / 24000 = 3.413 s per sentence chunk */

typedef struct {
    double enc_ms;
    double dec_ms;
    double voc_ms;
    int n_tokens;
    int n_frames;
    int samples;
    char voice[32];
} chibi_stats_t;

/* Receives 24 kHz float PCM chunks (up to 20 * 256 = 5120 samples per call).
 * Return false to abort synthesis early. */
typedef bool (*chibi_pcm_sink_t)(const float *pcm, int n_samples, void *ctx);

/* Total PSRAM workspace bytes required by chibi_tts_init() (128-byte aligned). */
size_t chibi_tts_workspace_bytes(void);

/* Return pointer to transient scratch sub-region inside workspace (safe for
 * OpenJTalk / sanoTTS arena when chibi_tts_synth() is not running). */
void *chibi_tts_scratch_ptr(void *workspace, size_t *out_bytes);

/* Initialize distilled engine from a flash-mapped CHB1 partition and a
 * caller-supplied 128-byte-aligned PSRAM workspace (>= chibi_tts_workspace_bytes()). */
bool chibi_tts_init(const void *model_map, size_t model_bytes, void *workspace, size_t workspace_bytes);

/* Return the loaded voice name from the CHB1 header (or "" if not initialized). */
const char *chibi_tts_voice_name(void);

/* Enable or disable dual-core helper task on Core 1 (priority 4, PSRAM stack). */
void chibi_tts_set_dual_core(bool enable);

/* Map sanoTTS OpenJTalk token IDs (0..56) to packed chibi-tts tokens
 * (byte = (phone_id << 2) | pitch).
 * Returns token count (>0), 0 if no speakable phonemes, or -1 if > out_cap. */
int chibi_map_saan_ids(const int32_t *saan_ids, int n_saan_ids,
                       const char *utf8_text, size_t utf8_len,
                       uint8_t *out_tokens, int out_cap);

/* Synthesize packed chibi tokens and stream 24 kHz float PCM chunks to sink.
 * Returns: 0 = OK, 1 = stopped by sink, -1 = too long (>CHIBI_MAX_FRAMES), -2 = error. */
int chibi_tts_synth(const uint8_t *tokens, int n_tokens,
                    chibi_pcm_sink_t sink, void *sink_ctx,
                    chibi_stats_t *stats);

#ifdef __cplusplus
}
#endif
