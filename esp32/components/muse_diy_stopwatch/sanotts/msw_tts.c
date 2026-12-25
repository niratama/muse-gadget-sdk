/*
 * museStopWatch (exp/lexibit-yomi): LexiBit-Yomi Fast (flash-mmap + PIE SIMD)
 * frontend paired with distilled chibi-tts (24 kHz) -> 16 kHz speaker output.
 *
 *   >msw.say <text>              speak it (sentence by sentence, while it plays)
 *   >msw.say.stop                stop speaking
 *   >msw.tts <text>              synthesize without sound and report the timing
 *   >msw.yomi <text>             run LexiBit-Yomi G2P only and print reading/pitch
 *   >msw.tts.cfg key=value ...   int8=0|1  dual=0|1  prio=N  core=0|1|any  rep=N  quiet=0|1  gain=F
 *   >msw.tts.cfg                 print the settings
 */
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_memory_utils.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "chibi_tts.h"
#include "lexibit_yomi.h"
#include "msw_stack.h"
#include "nvs.h"
#include "muse_audio.h"
#include "muse_settings.h"
#include "muse_voice.h"
#include "saan_pcm.h"

#define CHIBI_CHUNK_SAMPLES (20 * CHIBI_HOP)
#define MAX_CHUNK_SAMPLES CHIBI_CHUNK_SAMPLES
#define TTS_GAIN 1.0f
#define TASK_STACK 24576 /* LexiBit-Yomi + chibi vocoder FFT, allocated in PSRAM */

static struct {
    int prio;
    int core;
    int rep;
    bool quiet;
    float gain;
    bool dual_core;
    bool int8_gemm;
} s_cfg = { 4, 0, 1, false, TTS_GAIN, false, true };

static const void *s_lexibit_map, *s_chibi_map;
static size_t s_lexibit_n, s_chibi_n;
static bool s_lexibit_ok;
static bool s_chibi_ok;
static atomic_bool s_busy;

static bool map_part(const char *label, const void **ptr, size_t *n)
{
    if (*ptr) {
        return true;
    }
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, label);
    if (!p) {
        printf("@msw.tts error no partition %s\n", label);
        return false;
    }
    esp_partition_mmap_handle_t h;
    esp_err_t e = esp_partition_mmap(p, 0, p->size, ESP_PARTITION_MMAP_DATA, ptr, &h);
    if (e != ESP_OK) {
        printf("@msw.tts error mmap %s: %s\n", label, esp_err_to_name(e));
        *ptr = NULL;
        return false;
    }
    *n = p->size;
    return true;
}

static void map_task(void *arg)
{
    map_part("lexibit_data", &s_lexibit_map, &s_lexibit_n);
    map_part("chibi_model", &s_chibi_map, &s_chibi_n);
    xTaskNotifyGive((TaskHandle_t)arg);
    vTaskDelete(NULL);
}

static bool open_all(void *chibi_ws, size_t chibi_ws_n)
{
    if (!s_lexibit_map || !s_chibi_map) {
        if (xTaskCreate(map_task, "msw_tts_map", 3072, xTaskGetCurrentTaskHandle(), 5, NULL) != pdPASS) {
            printf("@msw.tts error map task\n");
            return false;
        }
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (!s_lexibit_map || !s_chibi_map) {
            return false;
        }
    }
    if (!s_lexibit_ok) {
        s_lexibit_ok = lexibit_yomi_init(s_lexibit_map, s_lexibit_n);
        if (!s_lexibit_ok) {
            printf("@msw.tts error lexibit_yomi_init failed\n");
            return false;
        }
    }
    lexibit_yomi_set_int8_gemm(s_cfg.int8_gemm);
    if (s_chibi_map && chibi_ws) {
        chibi_tts_set_dual_core(s_cfg.dual_core);
        s_chibi_ok = chibi_tts_init(s_chibi_map, s_chibi_n, chibi_ws, chibi_ws_n);
    } else {
        s_chibi_ok = false;
    }
    return s_lexibit_ok && s_chibi_ok;
}

typedef struct {
    void *chibi_ws;
    size_t chibi_ws_n;
    uint8_t *arena;
    size_t arena_n;
} work_t;

static work_t s_keep;
static atomic_bool s_keep_busy;

static bool work_alloc(work_t *w)
{
    if (s_keep.arena && !atomic_exchange(&s_keep_busy, true)) {
        *w = s_keep;
        return true;
    }
    memset(w, 0, sizeof *w);
    w->chibi_ws_n = chibi_tts_workspace_bytes();
    w->chibi_ws = heap_caps_aligned_alloc(128, w->chibi_ws_n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!w->chibi_ws) {
        printf("@msw.tts error no psram for chibi ws %u B (largest %u)\n",
               (unsigned)w->chibi_ws_n, (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
        return false;
    }
    w->arena = (uint8_t *)chibi_tts_scratch_ptr(w->chibi_ws, &w->arena_n);
    if (!s_keep.arena) {
        s_keep = *w;
        atomic_store(&s_keep_busy, true);
    }
    return true;
}

static void work_free(work_t *w)
{
    if (w->arena && w->arena == s_keep.arena) {
        memset(w, 0, sizeof *w);
        atomic_store(&s_keep_busy, false);
        return;
    }
    free(w->chibi_ws);
    memset(w, 0, sizeof *w);
}

/* --- one sentence ---------------------------------------------------------- */

typedef bool (*sink_fn)(const float *pcm, int n);
typedef enum { SY_OK, SY_TOO_LONG, SY_FAIL, SY_STOPPED } sy_t;

typedef struct {
    int n_ids;
    double g2p_ms, g2p_enc_ms, g2p_edge_ms, g2p_pros_ms;
    double enc_ms, dec_ms, voc_ms, first_ms, audio_s, synth_s;
    float raw_peak;
} stats_t;

typedef struct {
    sink_fn sink;
    int64_t t_first;
    int64_t t0;
    float raw_peak;
} chibi_sink_ctx_t;

static bool chibi_sink_cb(const float *pcm, int n, void *arg)
{
    chibi_sink_ctx_t *c = (chibi_sink_ctx_t *)arg;
    if (c->t_first == 0) {
        c->t_first = esp_timer_get_time() - c->t0;
    }
    for (int i = 0; i < n; i++) {
        float a = pcm[i] < 0 ? -pcm[i] : pcm[i];
        if (a > c->raw_peak) {
            c->raw_peak = a;
        }
    }
    return c->sink(pcm, n);
}

static sy_t synth(const char *text, size_t nbytes, work_t *w, sink_fn sink, stats_t *st)
{
    memset(st, 0, sizeof *st);
    uint8_t chibi_tok[CHIBI_MAX_TOKENS];
    lexibit_stats_t lst = { 0 };
    int n_chibi = lexibit_yomi_to_chibi(text, nbytes, w->arena, w->arena_n, chibi_tok, CHIBI_MAX_TOKENS, &lst);
    if (n_chibi < 0) {
        return SY_TOO_LONG;
    }
    if (n_chibi == 0) {
        return SY_OK;
    }
    st->g2p_ms = lst.g2p_ms;
    st->g2p_enc_ms = lst.enc_ms;
    st->g2p_edge_ms = lst.edge_ms;
    st->g2p_pros_ms = lst.pros_ms;

    chibi_sink_ctx_t sctx = { sink, 0, esp_timer_get_time(), 0.0f };
    chibi_stats_t cst = { 0 };
    int cr = chibi_tts_synth(chibi_tok, n_chibi, chibi_sink_cb, &sctx, &cst);
    if (cr == -1) {
        return SY_TOO_LONG;
    }
    if (cr == 1) {
        return SY_STOPPED;
    }
    if (cr != 0) {
        printf("@msw.tts error chibi synth %d\n", cr);
        return SY_FAIL;
    }
    st->n_ids = n_chibi;
    st->enc_ms = cst.enc_ms;
    st->dec_ms = cst.dec_ms;
    st->voc_ms = cst.voc_ms;
    st->first_ms = sctx.t_first / 1000.0;
    st->audio_s = (double)cst.samples / CHIBI_SAMPLE_RATE;
    st->synth_s = (cst.enc_ms + cst.dec_ms + cst.voc_ms) / 1000.0;
    st->raw_peak = sctx.raw_peak;
    return SY_OK;
}

static void print_stats(const char *tag, int round, const stats_t *st)
{
    printf("@%s %d: chibi(%s)+lexibit(%s) tok %d | g2p %.1f ms (e %.1f g %.1f p %.1f) | enc %.1f ms dec %.1f ms voc %.1f ms first %.1f ms"
           " | audio %.3f s synth %.3f s | xRT %.3f | peak %.3f\n",
           tag, round, chibi_tts_voice_name(), s_cfg.int8_gemm ? "i8" : "f32", st->n_ids,
           st->g2p_ms, st->g2p_enc_ms, st->g2p_edge_ms, st->g2p_pros_ms,
           st->enc_ms, st->dec_ms, st->voc_ms, st->first_ms,
           st->audio_s, st->synth_s, st->audio_s > 0 ? st->synth_s / st->audio_s : 0, st->raw_peak);
}

/* --- bench & yomi debug ------------------------------------------------------ */

static int16_t *s_bench_pcm;

static bool bench_sink(const float *pcm, int n)
{
    for (int i = 0; i < n && i < MAX_CHUNK_SAMPLES; i++) {
        s_bench_pcm[i] = saan_f32_to_i16(pcm[i]);
    }
    return true;
}

static void bench_task(void *arg)
{
    char *text = arg;
    work_t w = { 0 };
    const size_t int_free0 = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    s_bench_pcm = heap_caps_malloc(MAX_CHUNK_SAMPLES * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    if (s_bench_pcm && work_alloc(&w) && open_all(w.chibi_ws, w.chibi_ws_n)) {
        printf("@msw.tts cfg engine chibi+lexibit int8 %d dual %d prio %d core %d | int free %u largest %u\n",
               s_cfg.int8_gemm ? 1 : 0, s_cfg.dual_core ? 1 : 0,
               (int)uxTaskPriorityGet(NULL), (int)xPortGetCoreID(),
               (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
               (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
        for (int r = 1; r <= s_cfg.rep; r++) {
            stats_t st;
            sy_t res = synth(text, strlen(text), &w, bench_sink, &st);
            if (res != SY_OK) {
                printf("@msw.tts error %s\n", res == SY_TOO_LONG ? "too long" : "failed");
                break;
            }
            print_stats("msw.tts run", r, &st);
            vTaskDelay(pdMS_TO_TICKS(50));
        }
        printf("@msw.tts mem: stack left %u B, int free %u (before %u) min %u, psram free %u\n",
               (unsigned)uxTaskGetStackHighWaterMark(NULL), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
               (unsigned)int_free0, (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
               (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    }
    work_free(&w);
    free(s_bench_pcm);
    s_bench_pcm = NULL;
    free(text);
    printf("@msw.tts done\n");
    fflush(stdout);
    atomic_store(&s_busy, false);
    msw_task_delete_self();
}

static void yomi_task(void *arg)
{
    char *text = arg;
    work_t w = { 0 };
    if (work_alloc(&w) && open_all(w.chibi_ws, w.chibi_ws_n)) {
        char read_buf[512], spoken_buf[512];
        uint8_t pitch[128], acc[32];
        int plen = 0, alen = 0;
        lexibit_stats_t st = { 0 };
        if (lexibit_yomi_debug(text, strlen(text), w.arena, w.arena_n,
                               read_buf, sizeof read_buf, spoken_buf, sizeof spoken_buf,
                               pitch, sizeof pitch, &plen, acc, sizeof acc, &alen, &st) == 0) {
            printf("@msw.yomi read: %s\n", read_buf);
            printf("@msw.yomi spoken: %s\n", spoken_buf);
            printf("@msw.yomi pitch: ");
            for (int i = 0; i < plen; i++) putchar('0' + pitch[i]);
            printf(" | g2p %.1f ms (enc %.1f edge %.1f pros %.1f) chars %d arcs %d moras %d\n",
                   st.g2p_ms, st.enc_ms, st.edge_ms, st.pros_ms, st.n_chars, st.n_arcs, st.n_moras);
        } else {
            printf("@msw.yomi error\n");
        }
    }
    work_free(&w);
    free(text);
    printf("@msw.yomi done\n");
    fflush(stdout);
    atomic_store(&s_busy, false);
    msw_task_delete_self();
}

/* --- speech: 24 kHz -> 16 kHz resampler and ring ---------------------------- */

#define RS_L_24K 2
#define RS_M_24K 3
#define RS_T 24
#define RING_N (MUSE_AUDIO_RATE * 6)
#define PREROLL (MUSE_AUDIO_RATE * 3 / 10)
#define IN_CAP (MAX_CHUNK_SAMPLES + RS_T)

static float *s_rs_h_24k;
static float *s_rs_in;
static int64_t s_rs_in0, s_rs_out;
static int s_rs_len;

static int16_t *s_ring;
static atomic_uint s_ring_w, s_ring_r;
static atomic_bool s_say_active;
static atomic_bool s_say_stop;
static atomic_bool s_playing;
static atomic_bool s_reply;
static atomic_uint s_says;

static void rs_build_table(float *tbl, int L, double sr)
{
    const double fc = 2.0 * 7200.0 / sr;
    for (int p = 0; p < L; p++) {
        double sum = 0;
        for (int j = 0; j < RS_T; j++) {
            double d = (double)p / L + (RS_T / 2 - 1) - j;
            double x = fc * d;
            double sinc = fabs(x) < 1e-9 ? 1.0 : sin(M_PI * x) / (M_PI * x);
            double win = 0.5 + 0.5 * cos(M_PI * d / (RS_T / 2));
            double h = fabs(d) >= RS_T / 2 ? 0 : fc * sinc * win;
            tbl[p * RS_T + j] = (float)h;
            sum += h;
        }
        for (int j = 0; j < RS_T; j++) {
            tbl[p * RS_T + j] /= (float)sum;
        }
    }
}

static bool rs_init(void)
{
    if (!s_rs_h_24k) {
        s_rs_h_24k = heap_caps_malloc(RS_L_24K * RS_T * sizeof(float), MALLOC_CAP_SPIRAM);
        if (!s_rs_h_24k) return false;
        rs_build_table(s_rs_h_24k, RS_L_24K, CHIBI_SAMPLE_RATE);
    }
    if (!s_rs_in) {
        s_rs_in = heap_caps_malloc((IN_CAP + RS_T) * sizeof(float), MALLOC_CAP_SPIRAM);
    }
    if (!s_ring) {
        s_ring = heap_caps_malloc(RING_N * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    }
    return s_rs_in && s_ring;
}

static float s_peak;
static int s_clipped;

#define LEVEL_MIN 50
#define LEVEL_MAX 300
#define LEVEL_DEFAULT 100
#define CODEC_DB_AT_100 9.6f

static int s_level = -1;
static float s_limit = 1;

int msw_tts_level(void)
{
    if (s_level < 0) {
        s_level = LEVEL_DEFAULT;
        nvs_handle_t h;
        if (nvs_open("msw", NVS_READONLY, &h) == ESP_OK) {
            int32_t v = 0;
            if (nvs_get_i32(h, "tts_level", &v) == ESP_OK && v >= LEVEL_MIN && v <= LEVEL_MAX) {
                s_level = (int)v;
            }
            nvs_close(h);
        }
    }
    return s_level;
}

void msw_tts_set_level(int pct)
{
    if (pct < LEVEL_MIN) pct = LEVEL_MIN;
    if (pct > LEVEL_MAX) pct = LEVEL_MAX;
    s_level = pct;
    nvs_handle_t h;
    if (nvs_open("msw", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "tts_level", pct);
        nvs_commit(h);
        nvs_close(h);
    }
}

static float limit(float y)
{
    const float a = fabsf(y);
    if (a <= s_limit) return y;
    s_clipped++;
    return copysignf(s_limit, y);
}

static void rs_reset(void)
{
    s_rs_in0 = -(RS_T / 2 - 1);
    s_rs_out = 0;
    s_rs_len = RS_T / 2 - 1;
    memset(s_rs_in, 0, s_rs_len * sizeof(float));
    s_peak = 0;
    s_clipped = 0;
    const float db = (float)muse_settings_volume() / 100.0f * CODEC_DB_AT_100;
    s_limit = db > 0 ? powf(10.0f, -db / 20.0f) : 1.0f;
}

static bool ring_put(int16_t sample)
{
    while (atomic_load(&s_ring_w) - atomic_load(&s_ring_r) >= RING_N) {
        if (atomic_load(&s_say_stop)) return false;
        if (!atomic_load(&s_playing)) {
            atomic_store(&s_playing, true);
            if (!atomic_load(&s_reply)) muse_voice_player_kick();
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    unsigned w = atomic_load(&s_ring_w);
    s_ring[w % RING_N] = sample;
    atomic_store(&s_ring_w, w + 1);
    if (!atomic_load(&s_playing) && (w + 1) - atomic_load(&s_ring_r) >= PREROLL) {
        atomic_store(&s_playing, true);
        if (!atomic_load(&s_reply)) muse_voice_player_kick();
    }
    return true;
}

static bool rs_run(bool flush)
{
    if (flush) {
        memset(s_rs_in + s_rs_len, 0, (RS_T / 2) * sizeof(float));
        s_rs_len += RS_T / 2;
    }
    for (;;) {
        const int64_t num = s_rs_out * RS_M_24K;
        const int64_t i0 = num / RS_L_24K - (RS_T / 2 - 1);
        const int p = (int)(num % RS_L_24K);
        if (i0 + RS_T > s_rs_in0 + s_rs_len) break;
        const float *x = s_rs_in + (i0 - s_rs_in0);
        const float *h = s_rs_h_24k + p * RS_T;
        float y = 0;
        for (int j = 0; j < RS_T; j++) y += h[j] * x[j];
        y *= s_cfg.gain * msw_tts_level() / 100.0f;
        float a = y < 0 ? -y : y;
        if (a > s_peak) s_peak = a;
        if (!ring_put(saan_f32_to_i16(limit(y)))) return false;
        s_rs_out++;
    }
    const int64_t next_i0 = (s_rs_out * RS_M_24K) / RS_L_24K - (RS_T / 2 - 1);
    int drop = (int)(next_i0 - s_rs_in0);
    if (drop > 0) {
        if (drop > s_rs_len) drop = s_rs_len;
        memmove(s_rs_in, s_rs_in + drop, (s_rs_len - drop) * sizeof(float));
        s_rs_len -= drop;
        s_rs_in0 += drop;
    }
    return true;
}

static bool say_sink(const float *pcm, int n)
{
    while (n > 0) {
        int take = IN_CAP - s_rs_len;
        if (take > n) take = n;
        memcpy(s_rs_in + s_rs_len, pcm, take * sizeof(float));
        s_rs_len += take;
        pcm += take;
        n -= take;
        if (!rs_run(false)) return false;
    }
    return !atomic_load(&s_say_stop);
}

static bool pl_ready(void)
{
    return !atomic_load(&s_reply) && atomic_load(&s_playing) && atomic_load(&s_ring_w) != atomic_load(&s_ring_r);
}

static size_t pl_read(int16_t *mono, size_t max)
{
    unsigned r = atomic_load(&s_ring_r), w = atomic_load(&s_ring_w);
    size_t n = w - r;
    if (n > max) n = max;
    for (size_t i = 0; i < n; i++) {
        mono[i] = s_cfg.quiet ? 0 : s_ring[(r + i) % RING_N];
    }
    atomic_store(&s_ring_r, r + (unsigned)n);
    return n;
}

static bool pl_done(void)
{
    return !atomic_load(&s_say_active) && atomic_load(&s_ring_w) == atomic_load(&s_ring_r);
}

static void pl_stop(void)
{
    atomic_store(&s_say_stop, true);
    atomic_store(&s_playing, false);
    atomic_store(&s_ring_r, atomic_load(&s_ring_w));
}

static const muse_voice_player_t s_player = { pl_ready, pl_read, pl_done, pl_stop };

static size_t utf8_len(unsigned char c)
{
    return c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
}

static bool is_end(const char *p)
{
    return !strncmp(p, "。", 3) || !strncmp(p, "！", 3) || !strncmp(p, "？", 3) || *p == '!' || *p == '?' ||
           *p == '\n';
}

static size_t utf8_chars(const char *s, size_t n)
{
    size_t c = 0;
    for (size_t i = 0; i < n; i += utf8_len((unsigned char)s[i])) c++;
    return c;
}

#define SAY_SOFT_SPLIT_CHARS 42
#define SAY_MIN_HALF_CHARS   10

static size_t find_comma_split(const char *text, size_t n)
{
    size_t best = 0;
    size_t target = (n * 45) / 100; /* slightly earlier first chunk lowers time-to-first-audio */
    for (size_t i = 0; i < n; ) {
        size_t adv = 0;
        if (i + 3 <= n && !strncmp(text + i, "、", 3)) {
            adv = 3;
        } else if (i + 2 <= n && text[i] == ',' && text[i + 1] == ' ') {
            adv = 2;
        }
        if (adv) {
            size_t cut = i + adv;
            if (utf8_chars(text, cut) >= SAY_MIN_HALF_CHARS &&
                utf8_chars(text + cut, n - cut) >= SAY_MIN_HALF_CHARS) {
                if (best == 0 || labs((long)cut - (long)target) < labs((long)best - (long)target)) {
                    best = cut;
                }
            }
            i = cut;
        } else {
            i += utf8_len((unsigned char)text[i]);
        }
    }
    return best;
}

static sy_t say_unit(char *text, size_t n, work_t *w, int depth, int *spoken)
{
    while (n && (text[n - 1] == ' ' || text[n - 1] == '\n' || text[n - 1] == '\r')) n--;
    while (n && (*text == ' ' || *text == '\n' || *text == '\r')) { text++; n--; }
    if (!n) return SY_OK;

    /* Proactively split long comma-bearing sentences so time-to-first-audio stays snappy. */
    if (depth < 4 && utf8_chars(text, n) > SAY_SOFT_SPLIT_CHARS) {
        size_t cut = find_comma_split(text, n);
        if (cut > 0) {
            sy_t a = say_unit(text, cut, w, depth + 1, spoken);
            if (a == SY_STOPPED) return a;
            return say_unit(text + cut, n - cut, w, depth + 1, spoken);
        }
    }

    stats_t st;
    sy_t r = synth(text, n, w, say_sink, &st);
    if (r == SY_OK) {
        print_stats("msw.say part", ++*spoken, &st);
        return SY_OK;
    }
    if (r == SY_TOO_LONG && depth < 6 && n > 6) {
        size_t best = 0, mid = n / 2;
        for (size_t i = 0; i + 3 < n; i += utf8_len((unsigned char)text[i])) {
            if (!strncmp(text + i, "、", 3) && (best == 0 || labs((long)i - (long)mid) < labs((long)best - (long)mid))) {
                best = i + 3;
            }
        }
        if (!best || best >= n) {
            for (best = mid; best < n && (text[best] & 0xC0) == 0x80; best++) {}
        }
        if (best == 0 || best >= n) {
            return r;
        }
        sy_t a = say_unit(text, best, w, depth + 1, spoken);
        if (a == SY_STOPPED) return a;
        return say_unit(text + best, n - best, w, depth + 1, spoken);
    }
    return r;
}

static void say_task(void *arg)
{
    char *text = arg;
    work_t w = { 0 };
    int spoken = 0;
    const int64_t t0 = esp_timer_get_time();
    if (work_alloc(&w) && open_all(w.chibi_ws, w.chibi_ws_n)) {
        rs_reset();
        size_t n = strlen(text);
        size_t start = 0;
        sy_t r = SY_OK;
        for (size_t i = 0; i <= n && r != SY_STOPPED; i += i < n ? utf8_len((unsigned char)text[i]) : 1) {
            if (i == n || is_end(text + i)) {
                size_t end = i < n ? i + utf8_len((unsigned char)text[i]) : n;
                r = say_unit(text + start, end - start, &w, 0, &spoken);
                if (r != SY_OK && r != SY_STOPPED) {
                    printf("@msw.say skipped a sentence (%s)\n", r == SY_TOO_LONG ? "too long" : "failed");
                }
                start = end;
            }
        }
        if (r != SY_STOPPED) rs_run(true);
        if (!atomic_load(&s_playing) && atomic_load(&s_ring_w) != atomic_load(&s_ring_r)) {
            atomic_store(&s_playing, true);
            if (!atomic_load(&s_reply)) muse_voice_player_kick();
        }
    }
    printf("@msw.say made %d parts in %.2f s: %lld samples in, %lld out at 16 kHz; %s; peak %.3f (limit %.3f), limited %d\n",
           spoken, (esp_timer_get_time() - t0) / 1e6, (long long)(s_rs_in0 + s_rs_len), (long long)s_rs_out,
           atomic_load(&s_say_stop) ? "stopped" : "ok", s_peak, s_limit, s_clipped);
    work_free(&w);
    free(text);
    atomic_store(&s_say_active, false);
    unsigned last_r = atomic_load(&s_ring_r);
    int64_t moved = esp_timer_get_time();
    while (!pl_done() && !atomic_load(&s_say_stop)) {
        vTaskDelay(pdMS_TO_TICKS(50));
        if (atomic_load(&s_ring_r) != last_r) {
            last_r = atomic_load(&s_ring_r);
            moved = esp_timer_get_time();
        } else if (esp_timer_get_time() - moved > 30 * 1000000LL) {
            printf("@msw.say the voice task did not play it for 30 s: dropped\n");
            pl_stop();
        }
    }
    atomic_store(&s_playing, false);
    printf("@msw.say done\n");
    fflush(stdout);
    atomic_store(&s_busy, false);
    msw_task_delete_self();
}

static bool start_task(TaskFunction_t fn, char *text)
{
    BaseType_t ok = s_cfg.core < 0
        ? msw_task_create(fn, "msw_tts", TASK_STACK, text, s_cfg.prio, NULL)
        : msw_task_create_pinned(fn, "msw_tts", TASK_STACK, text, s_cfg.prio, NULL, s_cfg.core);
    return ok == pdPASS;
}

static void clean_reply(char *s)
{
    char *o = s;
    bool line_start = true;
    for (const char *p = s; *p;) {
        /* Skip fenced code blocks ```...``` */
        if (!strncmp(p, "```", 3)) {
            const char *end = strstr(p + 3, "```");
            p = end ? (end + 3) : (p + strlen(p));
            if (o > s && o[-1] != ' ' && o[-1] != '\n') *o++ = ' ';
            continue;
        }
        /* Strip leading bullet markers (- , + , * ) and horizontal rules (---) at line start */
        if (line_start) {
            while (*p == ' ' || *p == '\t') p++;
            if ((p[0] == '-' || p[0] == '+' || p[0] == '*') && p[1] == ' ') {
                p += 2;
                line_start = false;
                continue;
            }
            if (!strncmp(p, "---", 3) || !strncmp(p, "===", 3)) {
                while (*p && *p != '\n') p++;
                continue;
            }
            line_start = false;
        }
        /* Markdown link [label](https://...) -> label */
        if (*p == '[') {
            const char *rb = strchr(p + 1, ']');
            if (rb && rb[1] == '(') {
                const char *rp = strchr(rb + 2, ')');
                if (rp && (!strncmp(rb + 2, "http://", 7) || !strncmp(rb + 2, "https://", 8) ||
                           !strncmp(rb + 2, "file://", 7) || rb[2] == '/' || rb[2] == '#')) {
                    for (const char *q = p + 1; q < rb;) {
                        size_t k = utf8_len((unsigned char)*q);
                        if (k == 4 || strchr("*#`|>_~", *q)) {
                            for (size_t j = 0; j < k && q < rb; j++) q++;
                        } else {
                            for (size_t j = 0; j < k && q < rb; j++) *o++ = *q++;
                        }
                    }
                    p = rp + 1;
                    continue;
                }
            }
        }
        if (!strncmp(p, "http://", 7) || !strncmp(p, "https://", 8)) {
            while (*p && *p != ' ' && *p != '\n' && *p != ')' && (unsigned char)*p < 0x80) p++;
            continue;
        }
        if (*p == '\n' || *p == '\r') {
            *o++ = *p++;
            line_start = true;
            continue;
        }
        size_t k = utf8_len((unsigned char)*p);
        if (k == 4 || strchr("*#`|>_~[]<", *p)) {
            for (size_t j = 0; j < k && *p; j++) p++;
            continue;
        }
        for (size_t j = 0; j < k && *p; j++) *o++ = *p++;
    }
    *o = 0;
}

static const char *begin(const char *text, bool reply)
{
    const char *tag = reply ? "@msw.reply" : "@msw.say";
    const char *why = NULL;
    if (!text || !text[0]) why = "empty";
    else if (!muse_settings_speaker_on()) why = "speaker_off";
    if (!why && !reply && atomic_load(&s_reply) && atomic_load(&s_busy)) {
        printf("%s: stopping the reply for it\n", tag);
        pl_stop();
        for (int i = 0; i < 300 && atomic_load(&s_busy); i++) vTaskDelay(pdMS_TO_TICKS(10));
    }
    bool idle = false;
    if (!why && !atomic_compare_exchange_strong(&s_busy, &idle, true)) why = "busy";
    if (why) {
        printf("%s not started: %s\n", tag, why);
        return why;
    }
    char *copy = heap_caps_malloc(strlen(text) + 1, MALLOC_CAP_SPIRAM);
    if (!copy || !rs_init()) {
        free(copy);
        atomic_store(&s_busy, false);
        printf("%s not started: out_of_memory\n", tag);
        return "out_of_memory";
    }
    strcpy(copy, text);
    if (reply) clean_reply(copy);
    atomic_store(&s_say_stop, false);
    atomic_store(&s_playing, false);
    atomic_store(&s_ring_r, atomic_load(&s_ring_w));
    atomic_store(&s_reply, reply);
    atomic_store(&s_say_active, true);
    if (!reply) atomic_fetch_add(&s_says, 1);
    if (!start_task(say_task, copy)) {
        free(copy);
        atomic_store(&s_say_active, false);
        atomic_store(&s_busy, false);
        printf("%s not started: out_of_memory (task)\n", tag);
        return "out_of_memory";
    }
    return NULL;
}

const char *msw_tts_say(const char *text) { return begin(text, false); }

void msw_tts_stop(void)
{
    if (atomic_load(&s_say_active) || atomic_load(&s_playing)) pl_stop();
}

static bool rv_start(const char *text) { return begin(text, true) == NULL; }

static int rv_read(int16_t *mono, size_t max)
{
    if (!atomic_load(&s_playing)) {
        return atomic_load(&s_say_active) || atomic_load(&s_ring_w) != atomic_load(&s_ring_r) ? 0 : -1;
    }
    size_t n = pl_read(mono, max);
    return n ? (int)n : pl_done() ? -1 : 0;
}

static uint32_t rv_says(void) { return atomic_load(&s_says); }

static bool rv_say_live(void)
{
    return !atomic_load(&s_reply) && (atomic_load(&s_say_active) || atomic_load(&s_ring_w) != atomic_load(&s_ring_r));
}

static void rv_cancel(void) { msw_tts_stop(); }

static const muse_reply_voice_t s_reply_voice = { rv_start, rv_read, rv_says, rv_say_live, rv_cancel };

static void print_cfg(void)
{
    printf("@msw.tts cfg engine=chibi(%s)+lexibit(int8=%d) dual=%d prio=%d core=%s%d rep=%d quiet=%d gain=%.2f (ws %u B)\n",
           s_chibi_ok ? chibi_tts_voice_name() : "unloaded", s_cfg.int8_gemm ? 1 : 0,
           s_cfg.dual_core ? 1 : 0, s_cfg.prio, s_cfg.core < 0 ? "any" : "", s_cfg.core < 0 ? 0 : s_cfg.core,
           s_cfg.rep, s_cfg.quiet, s_cfg.gain, (unsigned)chibi_tts_workspace_bytes());
}

static void set_cfg(char *args)
{
    for (char *tok = strtok(args, " "); tok; tok = strtok(NULL, " ")) {
        char *v = strchr(tok, '=');
        if (!v) continue;
        *v++ = 0;
        if (!strcmp(tok, "int8")) {
            s_cfg.int8_gemm = atoi(v) != 0;
            lexibit_yomi_set_int8_gemm(s_cfg.int8_gemm);
        } else if (!strcmp(tok, "dual")) {
            s_cfg.dual_core = atoi(v) != 0;
            chibi_tts_set_dual_core(s_cfg.dual_core);
        } else if (!strcmp(tok, "prio")) {
            s_cfg.prio = atoi(v);
        } else if (!strcmp(tok, "core")) {
            s_cfg.core = !strcmp(v, "any") ? -1 : atoi(v);
        } else if (!strcmp(tok, "quiet")) {
            s_cfg.quiet = atoi(v) != 0;
        } else if (!strcmp(tok, "gain")) {
            s_cfg.gain = strtof(v, NULL);
        } else if (!strcmp(tok, "rep")) {
            s_cfg.rep = atoi(v) < 1 ? 1 : atoi(v);
        }
    }
}

void msw_console_add(bool (*fn)(const char *line));
bool msw_tts_console(const char *line);

__attribute__((constructor)) static void msw_tts_register(void)
{
    msw_console_add(msw_tts_console);
    muse_reply_voice_set(&s_reply_voice);
    muse_voice_set_player(&s_player);
    work_t w = { 0 };
    work_alloc(&w);
    work_free(&w);
    rs_init();
}

static char *psram_strdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!p) p = malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

bool msw_tts_console(const char *line)
{
    if (!strncmp(line, "msw.tts.cfg", 11)) {
        char buf[128];
        snprintf(buf, sizeof buf, "%s", line + 11);
        set_cfg(buf);
        print_cfg();
        printf("@msw.tts done\n");
        fflush(stdout);
        return true;
    }
    if (!strcmp(line, "msw.say.stop")) {
        msw_tts_stop();
        printf("@msw.say stopping\n");
        return true;
    }
    if (!strncmp(line, "msw.say ", 8)) {
        if (msw_tts_say(line + 8)) printf("@msw.say done\n");
        fflush(stdout);
        return true;
    }
    if (!strncmp(line, "msw.yomi ", 9)) {
        bool idle = false;
        if (!atomic_compare_exchange_strong(&s_busy, &idle, true)) {
            printf("@msw.yomi error busy\n@msw.yomi done\n");
            return true;
        }
        char *text = psram_strdup(line + 9);
        if (!text || !start_task(yomi_task, text)) {
            free(text);
            atomic_store(&s_busy, false);
            printf("@msw.yomi error task\n@msw.yomi done\n");
        }
        return true;
    }
    if (strncmp(line, "msw.tts ", 8)) {
        return false;
    }
    bool idle = false;
    if (!atomic_compare_exchange_strong(&s_busy, &idle, true)) {
        printf("@msw.tts error busy\n@msw.tts done\n");
        return true;
    }
    char *text = psram_strdup(line + 8);
    if (!text || !start_task(bench_task, text)) {
        free(text);
        atomic_store(&s_busy, false);
        printf("@msw.tts error task\n@msw.tts done\n");
    }
    return true;
}
