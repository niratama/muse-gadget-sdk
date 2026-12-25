// SPDX-License-Identifier: Apache-2.0
// museStopWatch distilled-only chibi-tts engine for ESP32-S3.
//
// Adapted from Corvelis/chibi-tts-esp32 (Apache-2.0) and
// simulacra-inc/chibi-runtime (Copyright 2026 Sakasegawa, Apache-2.0).
//
// StopWatch-specific memory & streaming optimizations:
//  1. Distilled-only flash layout (CHB1): 1.75 MiB encoder+duration + 366 KiB
//     distilled decoder+pitch head = 2.11 MiB flash-mapped (esp_partition_mmap).
//  2. Phase-shared PSRAM Workspace (~970 KiB total, 0 B internal SRAM tiles):
//     - Encoder runs on n <= MaxTokens (96), not MaxFrames (480).
//     - Distilled MLP decoder runs in 64-frame mini-batches (~147 KiB vs 1.23 MiB).
//     - Vocoder streams in 20-frame (213 ms) chunks with exact phase/PRNG
//       continuity (~85 KiB vs 2.7 MiB) straight into the 16 kHz resampler.
//  3. Dual-core worker pinned to Core 1 at priority 4 (below LVGL prio 5) with
//     PSRAM stack via msw_task_create_pinned().

#include "chibi_tts.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>

#ifdef ESP_PLATFORM
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "msw_stack.h"
#else
#include <chrono>
#endif

namespace chibi_msw {
namespace {

constexpr int C = 192;
constexpr int MaxTokens = CHIBI_MAX_TOKENS;   // 96
constexpr int MaxFrames = CHIBI_MAX_FRAMES;   // 320
constexpr int Rate = CHIBI_SAMPLE_RATE;       // 24000
constexpr int Hop = CHIBI_HOP;                // 256
constexpr int DecBatch = 64;                  // distilled MLP mini-batch frames
constexpr int VocChunk = 20;                  // 20 frames = 5120 samples = 213.3 ms
constexpr float Tau = 6.28318530718f;
constexpr int Slots = 2048;

struct Pair {
    int w, b;
};
struct Dense {
    int w, b, scale, in, out;
};
struct Block {
    Pair norm1;
    Dense qkv, att;
    Pair norm2, dw;
    Dense expand, project;
};

#include "chibi_layout.h"
#include "chibi_phase_noise.h"

// CHB1 partition header (128 bytes, matches pack_chibi_distill.py)
struct Chb1Header {
    char magic[4];
    uint32_t version;
    uint32_t total_bytes;
    uint32_t tts_offset;
    uint32_t decoder_offset;
    float phase_depth;
    uint32_t crc32;
    char voice[32];
};
static_assert(sizeof(Chb1Header) <= 128);

// Distilled decoder + pitch refinement layer offsets (identical to Corvelis/chibi-tts-esp32)
constexpr Dense decoderLayer(int start, int k, int width) {
    return {start, start + k * width, start + (k + 4) * width, k, width};
}
constexpr int after(Dense d) { return (d.scale + d.out * 4 + 15) & ~15; }
constexpr Dense hqProject = decoderLayer(0, C, 256);
constexpr Dense hqA = decoderLayer(after(hqProject), 272, 288);
constexpr Dense hqB = decoderLayer(after(hqA), 288, 288);
constexpr Dense hqC = decoderLayer(after(hqB), 288, 256);
constexpr Dense hqPredict = decoderLayer(after(hqC), 256, 135);
static_assert(after(hqPredict) == 328512);
constexpr Dense f0Project = decoderLayer(after(hqPredict), C, 48);
constexpr Dense f0A = decoderLayer(after(f0Project), 320, 64);
constexpr Dense f0B = decoderLayer(after(f0A), 192, 64);
constexpr Dense f0Out = decoderLayer(after(f0B), 192, 16);
static_assert(after(f0Out) == decoderBytes);

// --- Low-level SIMD / math primitives (from Corvelis/chibi-tts-esp32/core/compute.h) ---

inline void copyAligned(int8_t *dst, const int8_t *src, int bytes) {
#if defined(CONFIG_IDF_TARGET_ESP32S3)
    if (bytes > 0 && !(bytes % 64)) {
        const auto end = src + bytes;
        asm volatile("1: ee.vld.128.ip q0,%[src],16\n"
                     "ee.vld.128.ip q1,%[src],16\n"
                     "ee.vld.128.ip q2,%[src],16\n"
                     "ee.vld.128.ip q3,%[src],16\n"
                     "ee.vst.128.ip q0,%[dst],16\n"
                     "ee.vst.128.ip q1,%[dst],16\n"
                     "ee.vst.128.ip q2,%[dst],16\n"
                     "ee.vst.128.ip q3,%[dst],16\n"
                     "bne %[src],%[end],1b\n"
                     : [src] "+&a"(src), [dst] "+&a"(dst)
                     : [end] "a"(end)
                     : "memory");
        return;
    }
#endif
    memcpy(dst, src, bytes);
}

inline int nearest(float x) {
#if defined(CONFIG_IDF_TARGET_ESP32S3)
    int a;
    asm("round.s %0,%1,0" : "=a"(a) : "f"(x));
    return a;
#else
    return static_cast<int>(nearbyintf(x));
#endif
}

inline float fastExp(float x) {
    int n = nearest(x * 1.44269504f);
    float r = x - n * 0.69314718f;
    uint32_t u = uint32_t(n + 127) << 23;
    float scale;
    memcpy(&scale, &u, sizeof(u));
    return scale * (1 + r * (1 + r * (.5f + r * (.16666667f + r * (.04166667f + .00833333f * r)))));
}

template <int N> inline __attribute__((always_inline)) int dot(const int8_t *a, const int8_t *b) {
    static_assert(N % 16 == 0 && N >= 32);
    int sum = 0;
#if defined(CONFIG_IDF_TARGET_ESP32S3)
    asm volatile("ee.zero.accx\n"
                 "ee.vld.128.ip q0,%[a],16\n"
                 "ee.vld.128.ip q1,%[b],16\n"
                 "ee.vld.128.ip q2,%[a],16\n"
                 "ee.vld.128.ip q3,%[b],16\n"
                 ".rept %c[n]\n"
                 "ee.vmulas.s8.accx.ld.ip q0,%[a],16,q0,q1\n"
                 "ee.vld.128.ip q1,%[b],16\n"
                 "ee.vmulas.s8.accx.ld.ip q2,%[a],16,q2,q3\n"
                 "ee.vld.128.ip q3,%[b],16\n"
                 ".endr\n"
                 ".if %c[odd]\n"
                 "ee.vmulas.s8.accx.ld.ip q0,%[a],16,q0,q1\n"
                 "ee.vld.128.ip q1,%[b],16\n"
                 ".endif\n"
                 "ee.vmulas.s8.accx q2,q3\n"
                 "ee.vmulas.s8.accx q0,q1\n"
                 "nop\n nop\n rur.accx_0 %[sum]\n"
                 : [sum] "=a"(sum), [a] "+&a"(a), [b] "+&a"(b)
                 : [n] "i"(N / 32 - 1), [odd] "i"(N % 32)
                 : "memory");
#else
    for (int i = 0; i < N; ++i)
        sum += a[i] * b[i];
#endif
    return sum;
}

inline int64_t nowUs() {
#ifdef ESP_PLATFORM
    return esp_timer_get_time();
#else
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
#endif
}

// --- FFT Plan & Complex (vocoder) ---

struct Complex {
    float r, i;
};

inline Complex cmul(Complex a, Complex b) { return {a.r * b.r - a.i * b.i, a.r * b.i + a.i * b.r}; }

template <int N> struct Plan {
    Complex w[N / 2];
    float win[N], sineWin[N];
    int rev[N];
    void init() {
        for (int i = 0; i < N; i++) {
            int j = 0;
            for (int bit = 1; bit < N; bit *= 2)
                j = j * 2 + !!(i & bit);
            rev[i] = j;
            win[i] = .5f - .5f * cosf(Tau * i / N);
            sineWin[i] = sqrtf(std::max(0.f, win[i]));
            if (i < N / 2)
                w[i] = {cosf(Tau * i / N), -sinf(Tau * i / N)};
        }
    }
    void fftNoPermute(Complex *a) const {
        for (int i = 0; i < N; i += 4) {
            auto u = a[i], v = a[i + 1], x = a[i + 2], y = a[i + 3];
            Complex l{u.r + v.r, u.i + v.i}, r{u.r - v.r, u.i - v.i};
            Complex p{x.r + y.r, x.i + y.i}, q{x.i - y.i, y.r - x.r};
            a[i] = {l.r + p.r, l.i + p.i};
            a[i + 1] = {r.r + q.r, r.i + q.i};
            a[i + 2] = {l.r - p.r, l.i - p.i};
            a[i + 3] = {r.r - q.r, r.i - q.i};
        }
        for (int h = 4; 4 * h <= N; h *= 4) {
            const int step = N / (4 * h);
            for (int i = 0; i < N; i += 4 * h) {
#pragma GCC unroll 2
                for (int k = 0; k < h; k++) {
                    auto t = a + i + k;
                    auto w1 = w[k * step], w2 = w[2 * k * step];
                    auto u = t[0], v = cmul(t[h], w2), x = t[h * 2], y = cmul(t[h * 3], w2);
                    Complex l{u.r + v.r, u.i + v.i}, r{u.r - v.r, u.i - v.i};
                    auto p = cmul({x.r + y.r, x.i + y.i}, w1);
                    auto q = cmul({x.i - y.i, y.r - x.r}, w1);
                    t[0] = {l.r + p.r, l.i + p.i};
                    t[h] = {r.r + q.r, r.i + q.i};
                    t[h * 2] = {l.r - p.r, l.i - p.i};
                    t[h * 3] = {r.r - q.r, r.i - q.i};
                }
            }
        }
        if constexpr (N == 512 || N == 128) {
            for (int k = 0; k < N / 2; k++) {
                auto x = a[k], y = cmul(a[k + N / 2], w[k]);
                a[k] = {x.r + y.r, x.i + y.i};
                a[k + N / 2] = {x.r - y.r, x.i - y.i};
            }
        }
    }
};

// --- Per-core Tile (54,272 B, matches Corvelis/chibi-tts-esp32) ---

union alignas(128) Tile {
    struct {
        enum { capacity = 128 };
        int8_t x[capacity / 2][C], weights[48][C];
        union {
            float values[capacity][48];
            struct {
                int8_t q[capacity][48], k[capacity][48];
            } rotated;
        } stage;
        int8_t v[48][capacity];
        float scales[capacity], qs[capacity], ks[capacity], vs[48];
    } compact;
    struct {
        int8_t weights[10240], x[40960];
        float scales[64];
    } projection;
    struct {
        int8_t weights[20480];
        int8_t x[32 * 1024];
        float scales[256];
    } fc;
    float vocScratch[54272 / sizeof(float)];
};
static_assert(sizeof(Tile) == 54272);

// --- Unified PSRAM Workspace (~970 KiB total) ---

struct alignas(128) Workspace {
    // Persistent across phases of an utterance
    Tile local[2];                        // 108,544 B
    float h[MaxFrames * 98];              // 125,440 B
    float g[MaxFrames * 36];              //  46,080 B
    float pitch[MaxFrames];               //   1,280 B
    float enc[MaxTokens * C];             //  73,728 B
    float rot[MaxTokens][48];             //  18,432 B
    float gelus[1025];                    //   4,100 B
    float sine[Slots + 1];                //   8,196 B
    float undo[80];                       //     320 B
    float phaseScale[257];                //   1,028 B
    uint32_t expBits[256];                //   1,024 B
    Plan<512> voicedPlan;                 //  ~9,216 B
    Plan<256> unvoicedPlan;               //  ~4,608 B
    Plan<128> shortNoisePlan;             //  ~2,304 B

    // Shared scratch reused across Encoder -> Decoder -> Streaming Vocoder
    union alignas(128) {
        struct {
            float state[MaxTokens * C];           //  73,728 B
            float tmp[(MaxTokens + 6) * C];       //  78,336 B
            float y[MaxTokens * C];               //  73,728 B
            float wide[MaxTokens * 640];          // 245,760 B
            uint16_t indices[MaxTokens][640];     // 122,880 B
            float geluPeak[2][MaxTokens];         //     768 B
        } encPhase;                               // 595,200 B (peak)

        struct {
            float proj[MaxTokens * 256];          //  98,304 B
            float bufA[DecBatch * 288];           //  73,728 B
            float bufB[DecBatch * 288];           //  73,728 B
            float pseq[(MaxTokens + 4) * 64];     //  25,600 B
            float pwin[MaxTokens * 320];          // 122,880 B
            float ptmp[MaxTokens * 48];           //  18,432 B
        } decPhase;                               // 412,672 B

        struct {
            float vSrc[VocChunk * Hop + 512];     //  22,528 B
            float nSrc[VocChunk * Hop + 256];     //  21,504 B
            float vOut[VocChunk * Hop];           //  20,480 B
            float nOut[VocChunk * Hop];           //  20,480 B
            float vPrev[256];                     //   1,024 B
            float vCur[256];                      //   1,024 B
            float nPrev[128];                     //     512 B
            float nCur[128];                      //     512 B
        } vocPhase;                               //  88,064 B
    } u;
};

Workspace *ws = nullptr;
const int8_t *ttsBase = nullptr;
const int8_t *decBase = nullptr;
const int8_t *model = nullptr;
float phaseDepth = 0.0f;
char voiceName[32] = "";
// Default single-core: avoids ESP32-S3 dual-core PIE errata (ESP-IDF #19445),
// eliminates Core 1 LVGL contention, saves 16 KiB stack, and still achieves xRT ~0.33.
bool dualCoreEnabled = false;

inline const float *fp(int off) { return reinterpret_cast<const float *>(model + off); }

// --- Dual-core task dispatch (Core 1, prio 4, PSRAM stack) ---

#ifdef ESP_PLATFORM
TaskHandle_t workerTask = nullptr;
SemaphoreHandle_t workerDone = nullptr;
void (*workerExec)(void *) = nullptr;
void *workerJob = nullptr;
int64_t lastYieldUs = 0;

void workerLoop(void *) {
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        workerExec(workerJob);
        xSemaphoreGive(workerDone);
    }
}

bool ensureWorker() {
    if (!dualCoreEnabled)
        return true;
    if (workerTask)
        return true;
    if (!workerDone) {
        workerDone = xSemaphoreCreateBinary();
        if (!workerDone)
            return false;
    }
    // Pin to Core 1 at priority 4 (below LVGL's priority 5) with PSRAM stack.
    if (msw_task_create_pinned(workerLoop, "chibi_w", 16384, nullptr, 4, &workerTask, 1) != pdPASS) {
        workerTask = nullptr;
        return false;
    }
    return true;
}
#endif

template <class Fn> void both(Fn fn) {
#ifdef ESP_PLATFORM
    if (nowUs() - lastYieldUs >= 50000) {
        vTaskDelay(1);
        lastYieldUs = nowUs();
    }
    if (dualCoreEnabled && workerTask && xPortGetCoreID() != 1) {
        workerJob = &fn;
        workerExec = [](void *p) { (*static_cast<Fn *>(p))(1); };
        xTaskNotifyGive(workerTask);
        fn(0);
        xSemaphoreTake(workerDone, portMAX_DELAY);
        return;
    }
#endif
    fn(0);
    fn(1);
}

template <class Fn> void rows(int n, Fn fn) {
    both([&](int core) {
        for (int t = core * n / 2; t < (core + 1) * n / 2; ++t)
            fn(t);
    });
}

// --- Neural inference kernels ---

inline float gelu(float x) {
    if (x >= 5.f)
        return x;
    if (x <= -5.f)
        return 0.f;
    return ws->gelus[nearest(x * 100.f) + 512];
}

inline float quantize(const float *x, int8_t *q, int n) {
    float p0 = 1e-8f, p1 = p0, p2 = p0, p3 = p0;
    for (int i = 0; i < n; i += 4) {
        p0 = std::max(p0, fabsf(x[i]));
        p1 = std::max(p1, fabsf(x[i + 1]));
        p2 = std::max(p2, fabsf(x[i + 2]));
        p3 = std::max(p3, fabsf(x[i + 3]));
    }
    float peak = std::max(std::max(p0, p1), std::max(p2, p3));
    float mult = 127.f / peak;
#pragma GCC unroll 4
    for (int i = 0; i < n; i++)
        q[i] = static_cast<int8_t>(nearest(x[i] * mult));
    return peak * (1.0f / 127.f);
}

enum Mode { Set, Add, Gelu, PackedGelu };

template <int K> inline auto &matrixTile(int core) {
    if constexpr (K == 640)
        return ws->local[core].projection;
    else
        return ws->local[core].fc;
}

template <int K, Mode mode, class Source> void mappedDense(Source inputRow, float *y, int n, Dense d) {
    constexpr int rowsPerCore = std::min(256, int(sizeof(matrixTile<K>(0).x) / K));
    constexpr int cols = (sizeof(matrixTile<K>(0).weights) / K) & ~7;
    const float *b = fp(d.b), *scale = fp(d.scale);
    for (int base = 0; base < n; base += 2 * rowsPerCore) {
        const int count = std::min(2 * rowsPerCore, n - base);
        both([&](int core) {
            auto &tile = matrixTile<K>(core);
            const int first = count * core / 2, last = count * (core + 1) / 2;
            for (int t = first; t < last; t++)
                tile.scales[t - first] = inputRow(base + t, tile.x + (t - first) * K);
        });
        both([&](int core) {
            const int mid = (d.out / 2 + 3) & ~7;
            const int end = core ? d.out : mid;
            auto *weights = matrixTile<K>(core).weights;
            for (int j0 = core ? mid : 0; j0 < end; j0 += cols) {
                const int width = std::min(cols, end - j0);
                float bias[cols], gain[cols];
                memcpy(bias, b + j0, width * sizeof(float));
                memcpy(gain, scale + j0, width * sizeof(float));
                copyAligned(weights, model + d.w + j0 * K, width * K);
                for (int half = 0; half < 2; ++half) {
                    const auto &in = matrixTile<K>(half);
                    const int first = count * half / 2, last = count * (half + 1) / 2;
                    for (int t = first; t < last; t++) {
                        auto *dst = y + (base + t) * d.out + j0;
                        float peak = 1e-8f;
                        uint16_t *codes = nullptr;
                        if constexpr (mode == PackedGelu) {
                            codes = ws->u.encPhase.indices[base + t] + j0;
                            if (j0 != (core ? mid : 0))
                                peak = ws->u.encPhase.geluPeak[core][base + t];
                        }
                        const float a = in.scales[t - first];
                        const auto *input = in.x + (t - first) * K;
#pragma GCC unroll 2
                        for (int j = 0; j < width; ++j) {
                            const int v = dot<K>(input, weights + j * K);
                            float z = bias[j] + float(v) * (a * gain[j]);
                            if constexpr (mode == PackedGelu) {
                                if (z >= 5.f) {
                                    codes[j] = 1026;
                                    dst[j] = z;
                                } else if (z <= -5.f) {
                                    codes[j] = 1025;
                                    continue;
                                } else {
                                    int k = nearest(z * 100.f) + 512;
                                    codes[j] = static_cast<uint16_t>(k);
                                    z = ws->gelus[k];
                                }
                                peak = std::max(peak, fabsf(z));
                                continue;
                            } else if constexpr (mode == Gelu) {
                                z = gelu(z);
                            }
                            if constexpr (mode == Add)
                                z += dst[j];
                            dst[j] = z;
                        }
                        if constexpr (mode == PackedGelu)
                            ws->u.encPhase.geluPeak[core][base + t] = peak;
                    }
                }
            }
        });
    }
}

template <int K, Mode mode> void dense(const float *x, float *y, int n, Dense d) {
    mappedDense<K, mode>([&](int t, int8_t *row) { return quantize(x + t * K, row, K); }, y, n, d);
}

template <int N> void norm(const float *x, float *out, Pair p) {
    float sum = 0.f, square = 0.f;
#pragma GCC unroll 4
    for (int i = 0; i < N; i++) {
        sum += x[i];
        square += x[i] * x[i];
    }
    float m = sum / N;
    float k = 1.f / sqrtf(std::max(0.f, square / N - m * m) + 1e-5f);
    const float *w = fp(p.w), *b = fp(p.b);
#pragma GCC unroll 4
    for (int i = 0; i < N; i++)
        out[i] = (x[i] - m) * k * w[i] + b[i];
}

void small(const float *x, float *out, Pair p, int inputs, int outputs) {
    const float *w = fp(p.w), *b = fp(p.b);
    for (int i = 0; i < outputs; i++) {
        float sum = b[i];
        for (int j = 0; j < inputs; j++)
            sum += x[j] * w[i * inputs + j];
        out[i] = sum;
    }
}

template <class Data, class Rotated> void mixHead(int h, int n, Data &a, const Rotated &qk) {
    const int padded = (n + 31) & ~31;
    float scores[MaxTokens];
    alignas(16) int8_t probs[MaxTokens] = {};
    for (int t = 0; t < n; t++) {
        float peak = -1e30f;
#pragma GCC unroll 2
        for (int j = 0; j < n; j++) {
            float score = dot<48>(qk.q[t], qk.k[j]) * a.ks[j] * a.qs[t];
            scores[j] = score;
            peak = std::max(peak, score);
        }
        int sum = 0;
        for (int j = 0; j < n; j++) {
            float v = scores[j] - peak;
            probs[j] = v < -5.54f ? 0 : static_cast<int8_t>(nearest(127.f * fastExp(v)));
            sum += probs[j];
        }
        float inv = 1.f / std::max(1, sum);
        float *out = ws->u.encPhase.y + t * C + h * 48;
        for (int i = 0; i < 48; i++) {
            int acc = 0;
            for (int j = 0; j < padded; j += 32)
                acc += dot<32>(probs + j, a.v[i] + j);
            out[i] = acc * inv * a.vs[i];
        }
    }
}

void compactAttention(const float *input, int n, Pair normalization, Dense d) {
    both([&](int core) {
        auto &a = ws->local[core].compact;
        float row[C];
        for (int t = core; t < n; t += 2) {
            norm<C>(input + t * C, row, normalization);
            a.scales[t] = quantize(row, ws->local[t & 1].compact.x[t / 2], C);
        }
    });
    both([&](int core) {
        auto &a = ws->local[core].compact;
        const auto *bias = fp(d.b), *scales = fp(d.scale);
        for (int h = core; h < 4; h += 2) {
            for (int p = 2; p >= 0; --p) {
                const int column = p * C + h * 48;
                copyAligned(a.weights[0], model + d.w + column * C, sizeof(a.weights));
                float peak[48] = {};
                for (int t = 0; t < n; ++t) {
                    const auto &src = ws->local[t & 1].compact;
                    float v[48];
                    for (int j = 0; j < 48; ++j) {
                        const int sum = dot<C>(ws->local[t & 1].compact.x[t / 2], a.weights[j]);
                        v[j] = bias[column + j] + float(sum) * (src.scales[t] * scales[column + j]);
                    }
                    if (p == 2) {
                        for (int j = 0; j < 48; ++j) {
                            a.stage.values[t][j] = v[j];
                            peak[j] = std::max(peak[j], fabsf(v[j]));
                        }
                    } else {
                        for (int j = 0; j < 48; j += 2) {
                            float c = ws->rot[t][j], sn = ws->rot[t][j + 1];
                            float r = v[j] * c - v[j + 1] * sn;
                            v[j + 1] = v[j] * sn + v[j + 1] * c;
                            v[j] = r;
                        }
                        if (p)
                            a.ks[t] = quantize(v, a.stage.rotated.k[t], 48);
                        else
                            a.qs[t] = quantize(v, a.stage.rotated.q[t], 48) * (1.f / sqrtf(48.f));
                    }
                }
                if (p == 2) {
                    for (int j = 0; j < 48; ++j) {
                        float f = 127.f / std::max(peak[j], 1e-8f);
                        a.vs[j] = 1.f / f;
                        for (int t = 0; t < n; ++t)
                            a.v[j][t] = static_cast<int8_t>(nearest(a.stage.values[t][j] * f));
                        memset(a.v[j] + n, 0, ((n + 31) & ~31) - n);
                    }
                }
            }
            mixHead(h, n, a, a.stage.rotated);
        }
    });
}

void runEncoder(int n) {
    float *x = ws->u.encPhase.state;
    float *y = ws->u.encPhase.y;
    float *z = ws->u.encPhase.tmp + 3 * C;
    memset(ws->u.encPhase.tmp, 0, 3 * C * sizeof(float));
    memset(z + n * C, 0, 3 * C * sizeof(float));

    for (const auto &b : encoder) {
        compactAttention(x, n, b.norm1, b.qkv);
        dense<C, Add>(y, x, n, b.att);
        rows(n, [&](int t) { norm<C>(x + t * C, z + t * C, b.norm2); });

        auto convolve = [&](int t, float *out) {
            const float *w = fp(b.dw.w);
            const float *bias = fp(b.dw.b);
            for (int i = 0; i < C; i++) {
                float f = bias[i];
                for (int j = 0; j < 7; j++)
                    f += w[j * C + i] * ws->u.encPhase.tmp[(t + j) * C + i];
                out[i] = f;
            }
        };

        mappedDense<C, PackedGelu>(
            [&](int t, int8_t *q) {
                float row[C];
                convolve(t, row);
                return quantize(row, q, C);
            },
            ws->u.encPhase.wide, n, b.expand);

        mappedDense<640, Add>(
            [&](int t, int8_t *q) {
                const uint16_t *codes = ws->u.encPhase.indices[t];
                const float pk = std::max(ws->u.encPhase.geluPeak[0][t], ws->u.encPhase.geluPeak[1][t]);
                const float mult = 127.f / pk;
                for (int i = 0; i < 640; ++i) {
                    const unsigned k = codes[i];
                    const float val = k <= 1024 ? ws->gelus[k] : (k == 1025 ? 0.f : ws->u.encPhase.wide[t * 640 + i]);
                    q[i] = static_cast<int8_t>(nearest(val * mult));
                }
                return pk * (1.f / 127.f);
            },
            x, n, b.project);
    }
    rows(n, [&](int t) { norm<C>(x + t * C, ws->enc + t * C, encoder_norm); });
}

int runDurations(int n, const int *id, int *counts) {
    for (int layer = 0; layer < 2; layer++) {
        const int width = layer ? 128 : C;
        float *a = ws->u.encPhase.tmp;
        memset(a, 0, width * sizeof(float));
        memcpy(a + width, layer ? ws->u.encPhase.y : ws->enc, n * width * sizeof(float));
        memset(a + (n + 1) * width, 0, width * sizeof(float));
        auto window = [&](int t, int8_t *q) { return quantize(a + t * width, q, 3 * width); };
        if (!layer)
            mappedDense<576, Gelu>(window, ws->u.encPhase.y, n, conv1);
        else
            mappedDense<384, Gelu>(window, ws->u.encPhase.y, n, conv2);
        for (int i = 0; i < n; i++)
            norm<128>(ws->u.encPhase.y + i * 128, ws->u.encPhase.y + i * 128, layer ? duration_norm2 : duration_norm1);
    }
    int frames = 0;
    for (int i = 0; i < n; i++) {
        float d[2];
        small(ws->u.encPhase.y + i * 128, d, duration_out, 128, 2);
        bool keep = id[i] == 1 || id[i] == 2 || id[i] == 4 || id[i] >= 8 || d[1] > 0.f;
        counts[i] = keep ? std::max(1, nearest(expm1f(std::clamp(d[0], 0.f, 5.993961f)))) : 0;
        frames += counts[i];
    }
    return frames;
}

void runRefinePitch(int n, const int *id, const int *counts, const int *reduced) {
    float *seq = ws->u.decPhase.pseq + 128;
    float *window = ws->u.decPhase.pwin;
    float *tmp = ws->u.decPhase.ptmp;
    dense<C, Set>(ws->enc, tmp, n, f0Project);
    memset(seq - 128, 0, 128 * sizeof(float));
    memset(seq + n * 64, 0, 128 * sizeof(float));
    int at = 0;
    for (int i = 0; i < n; i++) {
        int m = reduced[i];
        float *x = seq + i * 64 + 48;
        memcpy(x - 48, tmp + i * 48, 48 * sizeof(float));
        for (int j = 0; j < 7; ++j)
            x[j] = m ? (ws->pitch[at + std::min(j, m - 1)] - 320.f) * .0125f : 0.f;
        x[7] = log1pf(float(counts[i])) - 2.f;
        x[8] = m * .25f;
        x[9] = float(id[i] < 8);
        x[10] = float(id[i] >= 8 && id[i] <= 12);
        x[11] = float(id[i] == 35);
        x[12] = float(id[i] == 1);
        x[13] = float(id[i] == 2);
        x[14] = std::min(i, 12) * .125f;
        x[15] = std::min(n - i - 1, 12) * .125f;
        at += m;
    }
    for (int i = 0; i < n; ++i)
        memcpy(window + 320 * i, seq + (i - 2) * 64, 320 * sizeof(float));
    dense<320, Gelu>(window, seq, n, f0A);
    for (int i = 0; i < n; ++i)
        memcpy(window + 192 * i, seq + (i - 1) * 64, 192 * sizeof(float));
    dense<192, Gelu>(window, seq, n, f0B);
    for (int i = 0; i < n; ++i)
        memcpy(window + 192 * i, seq + (i - 1) * 64, 192 * sizeof(float));
    dense<192, Set>(window, tmp, n, f0Out);
    at = 0;
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j < reduced[i]; ++j, ++at) {
            float corr = std::clamp(tmp[16 * i + j], -4.f, 4.f);
            ws->pitch[at] = std::clamp(ws->pitch[at] * exp2f(corr / 12.f), 50.f, 1100.f);
        }
    }
}

int runDistilledDecode(int n, const int *id, const int *counts, int *reduced) {
    model = decBase;
    constexpr int current = 128, side = 64, width = current + 2 * side;
    float *proj = ws->u.decPhase.proj;
    float *bufA = ws->u.decPhase.bufA;
    float *bufB = ws->u.decPhase.bufB;

    dense<C, Set>(ws->enc, proj, n, hqProject);

    int totalAt = 0;
    int batchAt = 0;
    int batchBase = 0;

    auto flushBatch = [&]() {
        if (batchAt == 0)
            return;
        dense<272, Gelu>(bufA, bufB, batchAt, hqA);
        dense<288, Gelu>(bufB, bufA, batchAt, hqB);
        dense<288, Gelu>(bufA, bufB, batchAt, hqC);
        dense<256, Set>(bufB, bufA, batchAt, hqPredict);
        for (int i = 0; i < batchAt; i++) {
            const float *v = bufA + i * 135;
            int outIdx = batchBase + i;
            ws->pitch[outIdx] = std::clamp(400.f * fastExp(v[0]), 50.f, 1100.f);
            memcpy(ws->h + outIdx * 98, v + 1, 98 * sizeof(float));
            memcpy(ws->g + outIdx * 36, v + 99, 36 * sizeof(float));
        }
        batchBase += batchAt;
        batchAt = 0;
    };

    int left = 0;
    for (int i = 0; i < n; i++) {
        int k = counts[i];
        int m = std::min(k, id[i] < 8 ? 4 : 7);
        reduced[i] = m;
        if (!k)
            continue;
        int right = i + 1;
        while (right < n && !counts[right])
            right++;
        right = std::min(right, n - 1);
        for (int j = 0; j < m; j++) {
            float *x = bufA + (width + 16) * batchAt;
            memcpy(x, proj + i * width, current * sizeof(float));
            memcpy(x + current, proj + left * width + current, side * sizeof(float));
            memcpy(x + current + side, proj + right * width + current + side, side * sizeof(float));
            int t = m == 1 ? 0 : (j * (k - 1) + (m - 1) / 2) / (m - 1);
            float r = (t + .5f) / k;
            float feat[] = {
                r * 2.f - 1.f,
                4.f * r * (1.f - r),
                log1pf(float(k)) - 2.f,
                1.f - std::min(t, 4) * .25f,
                1.f - std::min(k - 1 - t, 4) * .25f,
                float(t == 0),
                float(t == k - 1),
                float(id[i] < 8),
                float(id[i] >= 8 && id[i] <= 12),
                float(id[i] >= 18),
                float(id[i] == 1),
                float(id[i] == 2),
                float(id[i] == 35),
                cosf(3.14159265f * r),
                sinf(6.28318531f * r),
                cosf(6.28318531f * r),
            };
            for (int h = 0; h < 16; h++)
                x[width + h] = 2.f * feat[h];
            batchAt++;
            totalAt++;
            if (batchAt == DecBatch)
                flushBatch();
        }
        left = i;
    }
    flushBatch();

    runRefinePitch(n, id, counts, reduced);
    model = ttsBase;
    return totalAt;
}

void expandFeatures(int n, const int *counts, const int *reduced, int decFrames, int outputFrames) {
    int src = decFrames, dst = outputFrames;
    for (int t = n - 1; t >= 0; t--) {
        int k = counts[t], m = reduced[t];
        src -= m;
        dst -= k;
        for (int j = k - 1; j >= 0; j--) {
            float r = k < 2 ? 0.f : float(j * (m - 1)) / (k - 1);
            int lo = src + int(r);
            int hi = std::min(lo + 1, src + m - 1);
            float f = r - int(r);
            auto interp = [&](float *a, int width) {
                for (int i = 0; i < width; i++)
                    a[(dst + j) * width + i] = a[lo * width + i] * (1.f - f) + a[hi * width + i] * f;
            };
            interp(ws->h, 98);
            interp(ws->g, 36);
            interp(ws->pitch, 1);
        }
    }
}

// --- Streaming 20-frame vocoder (exact continuity across chunks) ---

inline float sinTable(float pos) {
    int i = int(pos);
    float f = pos - i;
    i &= Slots - 1;
    return ws->sine[i] + f * (ws->sine[i + 1] - ws->sine[i]);
}

inline float spectralExp(float logGain) {
    int k = nearest(logGain * (256.f / 0.69314718f));
    uint32_t bits = ws->expBits[k & 255] + (uint32_t(k >> 8) << 23);
    float scale;
    memcpy(&scale, &bits, sizeof(scale));
    return scale * (1.f + (logGain - k * (0.69314718f / 256.f)));
}

void pulseFrame(const float *f0, int t, int totalFrames, float &phaseStart, float *dst) {
    const float a = logf(f0[t]);
    const float d = (logf(f0[std::min(t + 1, totalFrames - 1)]) - a) / Hop;
    float sum = 0.f, carry = 0.f;
    float count = 11280.f / f0[t], gain = sqrtf(2.f / count);
    const float ratio = expf(d), fall = 1.f / ratio, rise = sqrtf(ratio);
    for (int j = 0; j < Hop; j += 8) {
        float f = fastExp(a + d * j);
        for (int k = 0; k < 8; k++) {
            float freq = f;
            f *= ratio;
            uint32_t inc = uint32_t(nearest(freq * (4294967296.f / Rate)));
            carry += float(inc & 65535);
            sum += float(inc >> 16);
            float phase = phaseStart + (sum + carry * (1.f / 65536.f)) * (1.f / 65536.f);
            float p = fabsf(phase - nearest(phase)) * Slots;
            int h = int(count);
            float z = p < .01f ? float(h) : sinTable((h + .5f) * p) / (2.f * sinTable(.5f * p)) - .5f;
            z += (count - h) * sinTable((h + 1) * p + Slots * .25f);
            *dst++ = z * gain;
            count *= fall;
            gain *= rise;
        }
    }
    phaseStart += (sum + carry * (1.f / 65536.f)) * (1.f / 65536.f);
    phaseStart -= int(phaseStart);
}

void whiteSamples(int samples, uint32_t &state, float *out) {
    auto uniform = [&]() {
        state += 0x6D2B79F5u;
        uint32_t z = (state ^ (state >> 15)) * (state | 1u);
        z ^= z + ((z ^ (z >> 7)) * (z | 61u));
        return float(z ^ (z >> 14)) * (1.f / 4294967296.f);
    };
    for (int j = 0; j < samples; j += 2) {
        float r = sqrtf(-2.f * logf(std::max(1e-9f, 1.f - uniform())));
        float p = uniform() * Slots;
        out[j] = r * sinTable(p + Slots * .25f);
        out[j + 1] = r * sinTable(p);
    }
}

template <int N>
void processDistilled(const Plan<N> &plan, int availFrames, const float *p, const float *source,
                      float *out, int outFrames, int origin) {
    constexpr int half = N / 2;
    constexpr int hop = N / 4;
    constexpr int steps = Hop / hop;
    memset(out, 0, outFrames * Hop * sizeof(float));
    Complex a[N];
    Complex temp[half];
    const float *window = plan.sineWin;
    const bool usePhase = (N == 512) && (phaseDepth > 0.f);

    for (int f = 0; f < outFrames * steps + 2; f += 2) {
        int first = f * hop - half;
        int sub = std::min(f, availFrames * steps - 1);
        int t = sub / steps;
        float logGain = (N == 512) ? (2.f * p[98 * t] + p[98 * t + 96 + sub % 2])
                                   : (2.f * p[36 * t] + p[36 * t + 32 + sub % 4]);
        if (logGain < -10.f)
            continue;
        auto bin = [&](int j) -> Complex & { return a[plan.rev[j]]; };
#pragma GCC unroll 4
        for (int j = 0; j < N; j++)
            bin(j) = {source[f * hop + j] * window[j], 0.f};

        if constexpr (N == 512) {
            auto h = p + 98 * t;
            auto next = p + 98 * std::min((sub + 1) / steps, availFrames - 1);
            bin(0).i = h[0] + next[0] + h[96 + sub % 2];
            if (f < availFrames * steps) {
                auto prev = (t || origin) ? h - 98 : h;
                float before = prev[0] + h[0] + prev[97];
                float afterV = h[0] + h[98 * int(t + 1 < availFrames)] + h[97];
                bin(0).i = .6f * bin(0).i + .2f * (before + afterV);
            }
            for (int j = 1; j < 80; j++)
                bin(j).i = (h[j] + next[j]) * ws->undo[j];
            for (int j = 0; j < 16; j++)
                bin(N - 1 - j).i = (h[80 + j] + next[80 + j]) * ws->undo[j + 1];
        } else {
            auto g = p + 36 * t;
            bin(0).i = 2.f * g[0] + g[32 + sub % 4];
            if (f < availFrames * steps) {
                int u = sub % 4;
                float before = u ? (2.f * g[0] + g[33])
                                 : ((t || origin) ? (2.f * g[-36] + g[-1]) : (2.f * g[0] + g[33]));
                float afterV = 2.f * g[0] + ((u < 3) ? g[33 + u] : g[36 * int(t + 1 < availFrames)]);
                bin(0).i = .6f * bin(0).i + .2f * (before + afterV);
            }
            for (int j = 1; j < 32; j++)
                bin(j).i = g[j] * (2.f * ws->undo[j]);
        }

        plan.fftNoPermute(a);
#pragma GCC unroll 2
        for (int j = 0; j <= half; j++) {
            Complex l = a[j], r = a[(N - j) & (N - 1)];
            Complex x = {(l.r + r.r) * .5f, (l.i - r.i) * .5f};
            float bounded = std::clamp((l.i + r.i) * .5f, -14.f, 6.f);
            float gain = spectralExp(bounded) / N;
            float phase = (r.r - l.r) * (.5f * Slots / Tau);
            if (usePhase)
                phase += kChibiSmoothNoise[(257 * (f + origin * steps) + j) & 16383] * ws->phaseScale[j];
            phase += Slots * 32;
            int ix = int(phase);
            float frac = phase - ix;
            auto wave = [&](int offset) {
                int i = (ix + offset) & (Slots - 1);
                return ws->sine[i] + frac * (ws->sine[i + 1] - ws->sine[i]);
            };
            Complex y = cmul(x, {gain * wave(Slots / 4), gain * wave(0)});
            a[j] = {y.r, -y.i};
            if (j > 0 && j < half)
                a[N - j] = y;
        }

        a[0].i = a[half].i = 0.f;
        const auto &inverse = []() -> const auto & {
            if constexpr (N == 512)
                return ws->unvoicedPlan;
            else
                return ws->shortNoisePlan;
        }();
#pragma GCC unroll 2
        for (int k = 0; k < half; k++) {
            Complex x = a[k], y = a[k + half];
            Complex odd = cmul({x.r - y.r, x.i - y.i}, plan.w[k]);
            temp[inverse.rev[k]] = {x.r + y.r - odd.i, x.i + y.i + odd.r};
        }
        inverse.fftNoPermute(temp);

        int start = std::max(0, -first);
        int end = std::min(N, outFrames * Hop - first);
        for (int j = start; j < end; j += 2) {
            out[first + j] += temp[j / 2].r * window[j];
            out[first + j + 1] += temp[j / 2].i * window[j + 1];
        }
    }
}

void initTables(float depth) {
    for (int i = 0; i < 1025; i++) {
        float x = (i - 512) * .01f;
        ws->gelus[i] = .5f * x * (1.f + erff(x * .70710678f));
    }
    for (int t = 0; t < MaxTokens; t++) {
        for (int i = 0; i < 48; i += 2) {
            float theta = t * powf(10000.f, -i / 48.f);
            ws->rot[t][i] = cosf(theta);
            ws->rot[t][i + 1] = sinf(theta);
        }
    }
    for (int i = 0; i <= Slots; i++)
        ws->sine[i] = sinf(Tau * i / Slots);
    for (int i = 0; i < 80; i++)
        ws->undo[i] = 2.f / (4 + i);
    for (int j = 0; j < 256; ++j) {
        float val = exp2f(j / 256.f);
        memcpy(&ws->expBits[j], &val, sizeof(val));
    }
    for (int j = 0; j < 257; j++) {
        float freq = j * (float(Rate) / 512.f);
        float ramp = std::clamp((freq - 500.f) / 1500.f, 0.f, 1.f);
        ws->phaseScale[j] = ramp * (Slots / Tau) * depth / 32.f;
    }
    ws->voicedPlan.init();
    ws->unvoicedPlan.init();
    ws->shortNoisePlan.init();
}

// --- OpenJTalk (saan_ids) -> chibi-tts (phone_id, pitch) mapper ---

// Maps sanoTTS token_table.h IDs (0..56) to chibi-tts phoneme IDs (0..52), -1 if non-phoneme/mark.
constexpr int8_t kSaanToChibiPhone[57] = {
    -1, //  0 _
    -1, //  1 ^
    -1, //  2 $
    -1, //  3 ?
    -1, //  4 ?!
    -1, //  5 ?.
    -1, //  6 ?~
    -1, //  7 #
    -1, //  8 [
    -1, //  9 ]
     8, // 10 a
     9, // 11 i
    10, // 12 u
    11, // 13 e
    12, // 14 o
    13, // 15 A
    14, // 16 I
    15, // 17 U
    16, // 18 E
    17, // 19 O
    35, // 20 N_m -> N
    35, // 21 N_n -> N
    35, // 22 N_ng -> N
    35, // 23 N_uvular -> N
    36, // 24 cl
    18, // 25 k
    40, // 26 ky
    51, // 27 kw
    19, // 28 g
    41, // 29 gy
    52, // 30 gw
    22, // 31 t
    49, // 32 ty
    23, // 33 d
    50, // 34 dy
    27, // 35 p
    44, // 36 py
    26, // 37 b
    43, // 38 by
    38, // 39 ch
    39, // 40 ts
    20, // 41 s
    37, // 42 sh
    21, // 43 z
    33, // 44 j
    32, // 45 f
    25, // 46 h
    42, // 47 hy
    34, // 48 v
    24, // 49 n
    46, // 50 ny
    28, // 51 m
    45, // 52 my
    30, // 53 r
    47, // 54 ry
    31, // 55 w
    29, // 56 y
};

inline bool isNucleus(int chibiId) {
    return (chibiId >= 8 && chibiId <= 17) || chibiId == 35 || chibiId == 36;
}

// Startup SIMD self-test (adapted from Corvelis/chibi-tts-esp32/boards/stopwatch/src/main.cpp).
bool checkSimd() {
    alignas(16) int8_t x[192], y[192], z[192];
    int ref192 = 0, ref48 = 0;
    for (int i = 0; i < 192; ++i) {
        x[i] = static_cast<int8_t>((71 * i % 253) - 126);
        y[i] = static_cast<int8_t>((17 * i % 251) - 125);
        ref192 += x[i] * y[i];
        if (i < 48)
            ref48 += x[i] * y[i];
    }
    copyAligned(z, x, sizeof(z));
    return memcmp(x, z, sizeof(z)) == 0 && dot<48>(z, y) == ref48 && dot<192>(x, y) == ref192 &&
           nearest(-1.75f) == -2;
}

bool simdVerified = false;

bool textEndsExclamation(const char *s, size_t n) {
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == '\t'))
        n--;
    if (n >= 1 && s[n - 1] == '!')
        return true;
    // Fullwidth '！' (EF BC 81)
    if (n >= 3 && uint8_t(s[n - 3]) == 0xEF && uint8_t(s[n - 2]) == 0xBC && uint8_t(s[n - 1]) == 0x81)
        return true;
    return false;
}

} // namespace
} // namespace chibi_msw

extern "C" {

size_t chibi_tts_workspace_bytes(void) {
    return (sizeof(chibi_msw::Workspace) + 127u) & ~size_t(127u);
}

void *chibi_tts_scratch_ptr(void *workspace, size_t *out_bytes) {
    if (!workspace) {
        if (out_bytes)
            *out_bytes = 0;
        return nullptr;
    }
    auto *w = static_cast<chibi_msw::Workspace *>(workspace);
    if (out_bytes)
        *out_bytes = sizeof(w->u);
    return &w->u;
}

bool chibi_tts_init(const void *model_map, size_t model_bytes, void *workspace, size_t workspace_bytes) {
    using namespace chibi_msw;
    if (!model_map || !workspace || model_bytes < sizeof(Chb1Header) || workspace_bytes < chibi_tts_workspace_bytes())
        return false;
    Chb1Header hdr;
    memcpy(&hdr, model_map, sizeof(hdr));
    if (memcmp(hdr.magic, "CHB1", 4) != 0 || hdr.version != 1)
        return false;
    if (hdr.total_bytes > model_bytes || hdr.tts_offset != 128 ||
        hdr.decoder_offset != 128u + uint32_t(ttsBytes) ||
        hdr.total_bytes != hdr.decoder_offset + uint32_t(decoderBytes)) {
        return false;
    }
    if (!simdVerified) {
        if (!checkSimd()) {
            printf("@msw.tts error chibi SIMD self-test failed\n");
            return false;
        }
        simdVerified = true;
    }
    const auto *base = static_cast<const int8_t *>(model_map);
    const bool needTables = (ws != workspace) || (phaseDepth != hdr.phase_depth);
    ws = static_cast<Workspace *>(workspace);
    ttsBase = base + hdr.tts_offset;
    decBase = base + hdr.decoder_offset;
    model = ttsBase;
    phaseDepth = hdr.phase_depth;
    memcpy(voiceName, hdr.voice, sizeof(voiceName));
    voiceName[sizeof(voiceName) - 1] = '\0';
    if (needTables)
        initTables(phaseDepth);
#ifdef ESP_PLATFORM
    ensureWorker();
#endif
    return true;
}

const char *chibi_tts_voice_name(void) { return chibi_msw::voiceName; }

void chibi_tts_set_dual_core(bool enable) {
    chibi_msw::dualCoreEnabled = enable;
#ifdef ESP_PLATFORM
    if (enable && chibi_msw::ws)
        chibi_msw::ensureWorker();
#endif
}

int chibi_map_saan_ids(const int32_t *saan_ids, int n_saan_ids,
                       const char *utf8_text, size_t utf8_len,
                       uint8_t *out_tokens, int out_cap) {
    using namespace chibi_msw;
    if (!saan_ids || n_saan_ids <= 0 || !out_tokens || out_cap < 4)
        return 0;

    struct Mora {
        uint8_t onset;   // 0 if none
        uint8_t nuc;     // vowel / N / cl
        uint8_t sep;     // 0=none, 3=<sp>, 5=_
        bool fall;       // ']' right after this mora
    };
    Mora morae[MaxTokens];
    int nMora = 0;
    int pendingOnset = 0;
    int ending = 5; // default '_'
    bool prevPad = false;

    for (int i = 0; i < n_saan_ids; i++) {
        int32_t sid = saan_ids[i];
        if (sid < 0 || sid >= 57)
            continue;
        if (sid == 1 || sid == 2) { // ^ or $
            prevPad = false;
            continue;
        }
        if (sid == 0) { // PAD or pau (consecutive 0, 0)
            if (prevPad && nMora > 0) {
                morae[nMora - 1].sep = 5; // '_' pause
                prevPad = false;
            } else {
                prevPad = true;
            }
            continue;
        }
        prevPad = false;

        if (sid >= 3 && sid <= 6) { // ?, ?!, ?., ?~
            ending = 6; // '?'
            continue;
        }
        if (sid == 7) { // '#' accent phrase boundary
            if (nMora > 0 && morae[nMora - 1].sep == 0)
                morae[nMora - 1].sep = 3; // '<sp>'
            continue;
        }
        if (sid == 8) { // '[' rise (implied by accent structure)
            continue;
        }
        if (sid == 9) { // ']' accent fall
            if (nMora > 0)
                morae[nMora - 1].fall = true;
            continue;
        }

        int cid = kSaanToChibiPhone[sid];
        if (cid < 0)
            continue;
        if (isNucleus(cid)) {
            if (nMora >= MaxTokens)
                return -1;
            morae[nMora++] = {uint8_t(pendingOnset), uint8_t(cid), 0, false};
            pendingOnset = 0;
        } else {
            // Consonant onset (if an unmatched onset was somehow pending, drop/overwrite)
            pendingOnset = cid;
        }
    }

    if (nMora == 0)
        return 0;

    // Strip any trailing separator before ending token
    morae[nMora - 1].sep = 0;
    if (ending == 5 && utf8_text && textEndsExclamation(utf8_text, utf8_len))
        ending = 7; // '!'

    // Assign chibi-tts pitch per accent phrase (exact logic from yomi.inc:300-326)
    uint8_t pitch[MaxTokens];
    int start = 0;
    while (start < nMora) {
        int end = start;
        int drop = -1;
        do {
            if (morae[end].fall && drop < 0)
                drop = end;
        } while (!morae[end++].sep && end < nMora);
        bool nextIsBoundary = (end == nMora) || (morae[end - 1].sep == 5);
        if (drop == end - 1)
            drop = -1;
        for (int j = start; j < end; j++) {
            bool high = (drop == start) ? (j == start) : (j > start && (drop < 0 || j <= drop));
            bool isEndFall = (j == end - 1 && morae[j].fall && !(nextIsBoundary && (end - start) > 1));
            pitch[j] = uint8_t((j == drop || isEndFall) ? 3 : (high ? 2 : 1));
        }
        start = end;
    }

    int outN = 0;
    auto emit = [&](int id, int p) -> bool {
        if (outN >= out_cap)
            return false;
        out_tokens[outN++] = uint8_t((id << 2) | (p & 3));
        return true;
    };

    if (!emit(1, 0)) // <bos>
        return -1;
    for (int i = 0; i < nMora; i++) {
        if (morae[i].onset && !emit(morae[i].onset, pitch[i]))
            return -1;
        if (!emit(morae[i].nuc, pitch[i]))
            return -1;
        if (morae[i].sep && !emit(morae[i].sep, 0))
            return -1;
    }
    if (!emit(ending, 0) || !emit(2, 0)) // ending + <eos>
        return -1;
    return outN;
}

int chibi_tts_synth(const uint8_t *tokens, int n_tokens,
                    chibi_pcm_sink_t sink, void *sink_ctx,
                    chibi_stats_t *stats) {
    using namespace chibi_msw;
    if (!ws || !ttsBase || !decBase || !tokens || !sink)
        return -2;
    if (n_tokens < 3 || n_tokens > MaxTokens)
        return -1;

    int id[MaxTokens], counts[MaxTokens], reduced[MaxTokens];
    bool hasPhone = false;
    model = ttsBase;
    const float *tokW = fp(chibi_msw::tokens);
    const float *strW = fp(chibi_msw::stress);
    const float *voiW = fp(chibi_msw::voice);

    const int64_t t0 = nowUs();
    for (int t = 0; t < n_tokens; t++) {
        int v = tokens[t];
        id[t] = v >> 2;
        if (id[t] >= 53 || !id[t] || (id[t] == 1) != (t == 0) || (id[t] == 2) != (t == n_tokens - 1))
            return -2;
        hasPhone |= (id[t] >= 8);
        int st = v & 3;
        float *dst = ws->u.encPhase.state + t * C;
        const float *tw = tokW + id[t] * C;
        const float *sw = strW + st * C;
        for (int i = 0; i < C; i++)
            dst[i] = tw[i] + sw[i] + voiW[i];
    }
    if (!hasPhone)
        return -2;

    // Phase A: Encoder (4 blocks) + Duration predictor
    runEncoder(n_tokens);
    int outputFrames = runDurations(n_tokens, id, counts);
    if (outputFrames < 1 || outputFrames > MaxFrames)
        return -1;
    const int64_t t1 = nowUs();

    // Phase B: Batched distilled decoder + pitch refinement + linear expansion
    int decFrames = runDistilledDecode(n_tokens, id, counts, reduced);
    expandFeatures(n_tokens, counts, reduced, decFrames, outputFrames);
    const int64_t t2 = nowUs();

    // Phase C: Streaming 20-frame vocoder (voiced on Core 0, noise on Core 1)
    auto &voc = ws->u.vocPhase;
    memset(voc.vPrev, 0, sizeof(voc.vPrev));
    memset(voc.nPrev, 0, sizeof(voc.nPrev));
    float pulsePhase = 0.f;
    uint32_t rngState = 0x9E3779B9u;

    // Pre-generate frame 0 voiced pulse (256 samples) and first half of frame 0 noise (128 samples)
    pulseFrame(ws->pitch, 0, outputFrames, pulsePhase, voc.vCur);
    whiteSamples(128, rngState, voc.nCur);

    const int totalSamples = outputFrames * Hop;
    const int leadEdge = counts[0] * 64;
    const int trailEdge = counts[n_tokens - 1] * 64;
    const int leadCut = counts[0] * 128;

    int produced = 0;
    bool stopped = false;

    for (int a = 0; a < outputFrames; a += VocChunk) {
        const int n = std::min(VocChunk, outputFrames - a);
        const int b = a + n;
        const int nSamp = n * Hop;

        // Build exact voiced source window [a*256 - 256 .. b*256 + 256)
        memcpy(voc.vSrc, voc.vPrev, 256 * sizeof(float));
        memcpy(voc.vSrc + 256, voc.vCur, 256 * sizeof(float));
        for (int f = a + 1; f <= b; f++) {
            float *dst = voc.vSrc + 256 + (f - a) * Hop;
            if (f < outputFrames)
                pulseFrame(ws->pitch, f, outputFrames, pulsePhase, dst);
            else
                memset(dst, 0, Hop * sizeof(float));
        }
        memcpy(voc.vPrev, voc.vSrc + nSamp, 256 * sizeof(float));
        memcpy(voc.vCur, voc.vSrc + nSamp + 256, 256 * sizeof(float));

        // Build exact noise source window [a*256 - 128 .. b*256 + 128)
        memcpy(voc.nSrc, voc.nPrev, 128 * sizeof(float));
        memcpy(voc.nSrc + 128, voc.nCur, 128 * sizeof(float));
        const int nRealEnd = (outputFrames - a) * Hop + 128; // index in nSrc where utterance ends
        const int nNeed = nSamp + 256;
        const int nGenEnd = std::min(nNeed, nRealEnd);
        if (nGenEnd > 256)
            whiteSamples(nGenEnd - 256, rngState, voc.nSrc + 256);
        if (nGenEnd < nNeed)
            memset(voc.nSrc + nGenEnd, 0, (nNeed - nGenEnd) * sizeof(float));
        memcpy(voc.nPrev, voc.nSrc + nSamp, 128 * sizeof(float));
        memcpy(voc.nCur, voc.nSrc + nSamp + 128, 128 * sizeof(float));

        // Run voiced (Core 0) and noise (Core 1) spectral synthesis in parallel
        const int avail = std::min(outputFrames - a, n + 2);
        both([&](int core) {
            if (core == 0) {
                processDistilled<512>(ws->voicedPlan, avail, ws->h + a * 98, voc.vSrc, voc.vOut, n, a);
            } else {
                processDistilled<256>(ws->unvoicedPlan, avail, ws->g + a * 36, voc.nSrc, voc.nOut, n, a);
            }
        });

        // Sum voiced + noise with edge cosine fade (matches tts.cpp:918-922)
        const int baseIdx = a * Hop;
        for (int i = 0; i < nSamp; i++) {
            float v = voc.vOut[i] + voc.nOut[i];
            int gi = baseIdx + i;
            int edge = (gi < leadCut) ? leadEdge : trailEdge;
            int pos = (gi < leadCut) ? gi : (totalSamples - gi);
            if (pos < 2 * edge && edge > 0)
                v *= (pos <= edge) ? 0.f : (.5f - .5f * cosf(3.14159265f * (pos - edge) / edge));
            voc.vOut[i] = v;
        }

        produced += nSamp;
        if (!sink(voc.vOut, nSamp, sink_ctx)) {
            stopped = true;
            break;
        }
    }
    const int64_t t3 = nowUs();

    if (stats) {
        stats->enc_ms = (t1 - t0) / 1000.0;
        stats->dec_ms = (t2 - t1) / 1000.0;
        stats->voc_ms = (t3 - t2) / 1000.0;
        stats->n_tokens = n_tokens;
        stats->n_frames = outputFrames;
        stats->samples = produced;
        memcpy(stats->voice, voiceName, sizeof(stats->voice));
    }
    return stopped ? 1 : 0;
}

} // extern "C"
