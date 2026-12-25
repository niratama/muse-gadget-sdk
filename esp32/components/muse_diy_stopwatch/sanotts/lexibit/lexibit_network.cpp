/* SPDX-License-Identifier: Apache-2.0
 *
 * Flash-mmap LBQ9 neural inference for LexiBit-Yomi on ESP32-S3 and host.
 * Supports both exact Q4/Q8 x f32 (reference) and Q4/Q8 x s8 PIE SIMD
 * (`ee.vmulas.s8.accx` on ESP32-S3) with zero persistent weight RAM.
 */
#include "lexibit_internal.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#if __cplusplus >= 202002L
#include <bit>
#endif

namespace lexibit {

namespace {

constexpr size_t KANA = 128;
constexpr size_t PHRASE = 64;
constexpr size_t CTX_DIM = 32;
constexpr size_t EDGE_CTX_DIM = 16;
constexpr float ALIBI_SLOPES[4] = {0.5f, 0.25f, 0.125f, 0.0625f};
constexpr size_t DILATIONS_V1[4] = {1, 2, 4, 1};
constexpr size_t DILATIONS_V2[4] = {1, 2, 4, 8};

struct TensorView {
    uint16_t rows;
    uint16_t cols;
    uint16_t grp;
    uint16_t flags; // bit0 = q4
    const uint16_t *scales;
    const uint8_t *data;
    size_t groups_per_row;
    size_t pad_cols;
    size_t row_bytes;
};

inline TensorView parse_tensor(const uint8_t *p)
{
    TensorView t{};
    memcpy(&t.rows, p + 0, 2);
    memcpy(&t.cols, p + 2, 2);
    memcpy(&t.grp,  p + 4, 2);
    memcpy(&t.flags, p + 6, 2);
    t.groups_per_row = (t.cols + t.grp - 1u) / t.grp;
    t.pad_cols = t.groups_per_row * t.grp;
    size_t sc_off = 16;
    size_t sc_bytes = size_t(t.rows) * t.groups_per_row * 2u;
    size_t dat_off = (sc_off + sc_bytes + 15u) & ~size_t(15u);
    t.scales = reinterpret_cast<const uint16_t *>(p + sc_off);
    t.data = p + dat_off;
    t.row_bytes = (t.flags & 1u) ? (t.pad_cols / 2u) : t.pad_cols;
    return t;
}

inline float bits_to_f32(uint32_t bits)
{
#if __cplusplus >= 202002L
    return std::bit_cast<float>(bits);
#else
    union { uint32_t u; float f; } v;
    v.u = bits;
    return v.f;
#endif
}

inline float fp16_to_f32(uint16_t s)
{
    if (s < 1024u)
        return float(s) * (1.0f / 16777216.0f);
    return bits_to_f32((uint32_t(s) + (112u << 10)) << 13);
}

inline int nearest_i(float x)
{
#if defined(CONFIG_IDF_TARGET_ESP32S3)
    int a;
    asm("round.s %0,%1,0" : "=a"(a) : "f"(x));
    return a;
#else
    return int(nearbyintf(x));
#endif
}

template <int N>
inline void dot_s8_batch(const int8_t *w, const int8_t *x, size_t stride, size_t nb, int32_t *dots)
{
    static_assert(N == 64 || N == 32);
#if defined(CONFIG_IDF_TARGET_ESP32S3)
    const int32_t step = int32_t(stride) - N;
    int32_t cnt = int32_t(nb);
    int32_t tmp = 0;
    if constexpr (N == 64) {
        asm volatile("ee.vld.128.ip q4,%[w],16\n"
                     "ee.vld.128.ip q5,%[w],16\n"
                     "ee.vld.128.ip q6,%[w],16\n"
                     "ee.vld.128.ip q7,%[w],16\n"
                     "1:\n"
                     "ee.zero.accx\n"
                     "ee.vld.128.ip q0,%[x],16\n"
                     "ee.vld.128.ip q1,%[x],16\n"
                     "ee.vmulas.s8.accx.ld.ip q2,%[x],16,q0,q4\n"
                     "ee.vmulas.s8.accx.ld.ip q3,%[x],16,q1,q5\n"
                     "ee.vmulas.s8.accx q2,q6\n"
                     "ee.vmulas.s8.accx q3,q7\n"
                     "add %[x],%[x],%[step]\n"
                     "addi %[cnt],%[cnt],-1\n"
                     "rur.accx_0 %[tmp]\n"
                     "s32i %[tmp],%[dots],0\n"
                     "addi %[dots],%[dots],4\n"
                     "bnez %[cnt],1b\n"
                     : [w] "+&a"(w), [x] "+&a"(x), [cnt] "+&a"(cnt), [dots] "+&a"(dots), [tmp] "=&a"(tmp)
                     : [step] "a"(step)
                     : "memory");
    } else {
        asm volatile("ee.vld.128.ip q4,%[w],16\n"
                     "ee.vld.128.ip q5,%[w],16\n"
                     "1:\n"
                     "ee.zero.accx\n"
                     "ee.vld.128.ip q0,%[x],16\n"
                     "ee.vld.128.ip q1,%[x],16\n"
                     "ee.vmulas.s8.accx q0,q4\n"
                     "ee.vmulas.s8.accx q1,q5\n"
                     "add %[x],%[x],%[step]\n"
                     "addi %[cnt],%[cnt],-1\n"
                     "rur.accx_0 %[tmp]\n"
                     "s32i %[tmp],%[dots],0\n"
                     "addi %[dots],%[dots],4\n"
                     "bnez %[cnt],1b\n"
                     : [w] "+&a"(w), [x] "+&a"(x), [cnt] "+&a"(cnt), [dots] "+&a"(dots), [tmp] "=&a"(tmp)
                     : [step] "a"(step)
                     : "memory");
    }
#else
    for (size_t b = 0; b < nb; b++) {
        const int8_t *xb = x + b * stride;
        int32_t sum = 0;
        for (int i = 0; i < N; i++)
            sum += int32_t(xb[i]) * int32_t(w[i]);
        dots[b] = sum;
    }
#endif
}

// Compact 512-byte lookup table: 1 byte -> packed little-endian {lo_s8, hi_s8}
struct NibbleLut {
    uint16_t pair16[256];
    constexpr NibbleLut() : pair16{}
    {
        for (int b = 0; b < 256; b++) {
            int lo = b & 15; if (lo >= 8) lo -= 16;
            int hi = b >> 4; if (hi >= 8) hi -= 16;
            pair16[b] = uint16_t(uint8_t(int8_t(lo))) | (uint16_t(uint8_t(int8_t(hi))) << 8);
        }
    }
    inline int8_t lo(uint8_t b) const { return int8_t(pair16[b] & 0xFFu); }
    inline int8_t hi(uint8_t b) const { return int8_t(pair16[b] >> 8); }
};
constexpr NibbleLut kNib{};

inline void unpack_q4_64(const uint8_t *src32, uint32_t *dst16)
{
    if ((reinterpret_cast<uintptr_t>(src32) & 3u) == 0) {
        const auto *s = reinterpret_cast<const uint32_t *>(src32);
        for (int i = 0; i < 8; i++) {
            uint32_t w = s[i];
            dst16[2 * i]     = uint32_t(kNib.pair16[w & 0xFFu]) | (uint32_t(kNib.pair16[(w >> 8) & 0xFFu]) << 16);
            dst16[2 * i + 1] = uint32_t(kNib.pair16[(w >> 16) & 0xFFu]) | (uint32_t(kNib.pair16[w >> 24]) << 16);
        }
    } else {
        for (int i = 0; i < 8; i++) {
            const uint8_t *p = src32 + i * 4;
            dst16[2 * i]     = uint32_t(kNib.pair16[p[0]]) | (uint32_t(kNib.pair16[p[1]]) << 16);
            dst16[2 * i + 1] = uint32_t(kNib.pair16[p[2]]) | (uint32_t(kNib.pair16[p[3]]) << 16);
        }
    }
}

void dequant_1d(const TensorView &t, float *dst)
{
    const size_t n = t.cols;
    const size_t grp = t.grp;
    const bool q4 = (t.flags & 1u) != 0;
    for (size_t g = 0; g < t.groups_per_row; g++) {
        float sc = fp16_to_f32(t.scales[g]);
        size_t base = g * grp;
        size_t lim = std::min(n - base, grp);
        if (q4) {
            const uint8_t *p = t.data + base / 2u;
            for (size_t i = 0; i < lim; i += 2) {
                uint8_t b = p[i / 2u];
                dst[base + i] = float(kNib.lo(b)) * sc;
                if (i + 1 < lim) dst[base + i + 1] = float(kNib.hi(b)) * sc;
            }
        } else {
            const int8_t *p = reinterpret_cast<const int8_t *>(t.data + base);
            for (size_t i = 0; i < lim; i++)
                dst[base + i] = float(p[i]) * sc;
        }
    }
}

void add_row_scaled(const TensorView &t, size_t row, float weight, float *dst)
{
    const size_t n = t.cols;
    const size_t grp = t.grp;
    const bool q4 = (t.flags & 1u) != 0;
    const uint16_t *sc_row = t.scales + row * t.groups_per_row;
    const uint8_t *dat_row = t.data + row * t.row_bytes;
    for (size_t g = 0; g < t.groups_per_row; g++) {
        float sc = fp16_to_f32(sc_row[g]) * weight;
        size_t base = g * grp;
        size_t lim = std::min(n - base, grp);
        if (q4) {
            const uint8_t *p = dat_row + base / 2u;
            for (size_t i = 0; i < lim; i += 2) {
                uint8_t b = p[i / 2u];
                dst[base + i] += float(kNib.lo(b)) * sc;
                if (i + 1 < lim) dst[base + i + 1] += float(kNib.hi(b)) * sc;
            }
        } else {
            const int8_t *p = reinterpret_cast<const int8_t *>(dat_row + base);
            for (size_t i = 0; i < lim; i++)
                dst[base + i] += float(p[i]) * sc;
        }
    }
}

struct LinearTileBuf {
    alignas(16) int8_t xq[2048];
    union {
        alignas(16) int8_t i8[64];
        uint32_t u32[16];
    } wbuf;
    float x_scales[8][32];
    float acc[32];
    int32_t dots[32];
    float bias[512];
};

// Isolated small-frame hot kernel so Xtensa GCC keeps locals in registers / short SP offsets.
__attribute__((noinline))
void linear_apply_int8(const TensorView &w, const float *x, size_t m, float *y, LinearTileBuf &tb)
{
    constexpr size_t kMaxTile = 32;
    const size_t out_dim = w.rows;
    const size_t in_dim = w.cols;
    const size_t grp = w.grp;
    const size_t gpr = w.groups_per_row;
    const size_t pad_in = w.pad_cols;
    const bool q4 = (w.flags & 1u) != 0;
    const size_t max_b = std::min<size_t>(kMaxTile, 2048u / pad_in);
    const bool q8_aligned = !q4 && ((reinterpret_cast<uintptr_t>(w.data) & 15u) == 0) &&
                            ((w.row_bytes & 15u) == 0);

    for (size_t r0 = 0; r0 < m; r0 += max_b) {
        const size_t nb = std::min(max_b, m - r0);
        // Quantize all `nb` rows in this tile once (zero-padding tail if in_dim < pad_in).
        for (size_t b = 0; b < nb; b++) {
            const float *xr = x + (r0 + b) * in_dim;
            int8_t *xqb = tb.xq + b * pad_in;
            for (size_t g = 0; g < gpr; g++) {
                const size_t base = g * grp;
                const size_t lim = std::min(in_dim - base, grp);
                const float *xg = xr + base;
                float mx = 0.0f;
                for (size_t i = 0; i < lim; i++) {
                    float a = xg[i] < 0 ? -xg[i] : xg[i];
                    if (a > mx) mx = a;
                }
                float xsc = mx > 1e-12f ? (mx / 127.0f) : 1.0f;
                float inv = mx > 1e-12f ? (127.0f / mx) : 0.0f;
                tb.x_scales[g][b] = xsc;
                int8_t *dst = xqb + base;
                for (size_t i = 0; i < lim; i++) {
                    int q = nearest_i(xg[i] * inv);
                    if (q > 127) q = 127;
                    if (q < -127) q = -127;
                    dst[i] = int8_t(q);
                }
                for (size_t i = lim; i < grp; i++)
                    dst[i] = 0;
            }
        }

        // Stream weights once per tile; dot_s8_batch holds weights in q4..q7 across all `nb` rows.
        for (size_t o = 0; o < out_dim; o++) {
            const uint16_t *sc_row = w.scales + o * gpr;
            const uint8_t *dat_row = w.data + o * w.row_bytes;
            const float b0 = tb.bias[o];
            for (size_t b = 0; b < nb; b++) tb.acc[b] = b0;

            if (q4) {
                for (size_t g = 0; g < gpr; g++) {
                    unpack_q4_64(dat_row + g * 32u, tb.wbuf.u32);
                    const float wsc = fp16_to_f32(sc_row[g]);
                    const float *xs = tb.x_scales[g];
                    dot_s8_batch<64>(tb.wbuf.i8, tb.xq + g * 64u, pad_in, nb, tb.dots);
                    for (size_t b = 0; b < nb; b++)
                        tb.acc[b] += float(tb.dots[b]) * (wsc * xs[b]);
                }
            } else if (grp == 64u) {
                for (size_t g = 0; g < gpr; g++) {
                    const int8_t *wp;
                    if (q8_aligned) {
                        wp = reinterpret_cast<const int8_t *>(dat_row + g * 64u);
                    } else {
                        memcpy(tb.wbuf.i8, dat_row + g * 64u, 64u);
                        wp = tb.wbuf.i8;
                    }
                    const float wsc = fp16_to_f32(sc_row[g]);
                    const float *xs = tb.x_scales[g];
                    dot_s8_batch<64>(wp, tb.xq + g * 64u, pad_in, nb, tb.dots);
                    for (size_t b = 0; b < nb; b++)
                        tb.acc[b] += float(tb.dots[b]) * (wsc * xs[b]);
                }
            } else {
                for (size_t g = 0; g < gpr; g++) {
                    const int8_t *wp;
                    if (q8_aligned) {
                        wp = reinterpret_cast<const int8_t *>(dat_row + g * 32u);
                    } else {
                        memcpy(tb.wbuf.i8, dat_row + g * 32u, 32u);
                        wp = tb.wbuf.i8;
                    }
                    const float wsc = fp16_to_f32(sc_row[g]);
                    const float *xs = tb.x_scales[g];
                    dot_s8_batch<32>(wp, tb.xq + g * 32u, pad_in, nb, tb.dots);
                    for (size_t b = 0; b < nb; b++)
                        tb.acc[b] += float(tb.dots[b]) * (wsc * xs[b]);
                }
            }

            for (size_t b = 0; b < nb; b++) {
                y[(r0 + b) * out_dim + o] = tb.acc[b];
            }
        }
    }
}

// Linear: Y[m, out] = X[m, in] @ W[out, in]^T + bias[out]
void linear_apply(const TensorView &w, const TensorView *bias,
                  const float *x, size_t m, float *y, bool use_int8)
{
    const size_t out_dim = w.rows;
    const size_t in_dim = w.cols;
    const size_t grp = w.grp;
    const size_t gpr = w.groups_per_row;
    const size_t pad_in = w.pad_cols;
    const bool q4 = (w.flags & 1u) != 0;

    if (use_int8 && in_dim >= 32u && (grp == 64u || grp == 32u) && pad_in <= 512u && gpr <= 8u) {
        LinearTileBuf tb;
        if (bias) dequant_1d(*bias, tb.bias);
        else memset(tb.bias, 0, out_dim * sizeof(float));
        linear_apply_int8(w, x, m, y, tb);
        return;
    }

    float bias_buf[512];
    if (bias) {
        dequant_1d(*bias, bias_buf);
    } else {
        memset(bias_buf, 0, out_dim * sizeof(float));
    }

    // Scalar Q4/Q8 x f32 path (exact parity with Rust reference!)
    for (size_t r = 0; r < m; r++) {
        const float *xr = x + r * in_dim;
        float *yr = y + r * out_dim;
        for (size_t o = 0; o < out_dim; o++) {
            const uint16_t *sc_row = w.scales + o * gpr;
            const uint8_t *dat_row = w.data + o * w.row_bytes;
            float acc = bias_buf[o];
            for (size_t g = 0; g < gpr; g++) {
                float sc = fp16_to_f32(sc_row[g]);
                size_t base = g * grp;
                size_t lim = std::min(in_dim - base, grp);
                float gsum = 0.0f;
                const float *xg = xr + base;
                if (q4) {
                    const uint8_t *p = dat_row + base / 2u;
                    for (size_t i = 0; i < lim; i += 2) {
                        uint8_t b = p[i / 2u];
                        gsum += xg[i] * float(kNib.lo(b));
                        if (i + 1 < lim) gsum += xg[i + 1] * float(kNib.hi(b));
                    }
                } else {
                    const int8_t *p = reinterpret_cast<const int8_t *>(dat_row + base);
                    for (size_t i = 0; i < lim; i++)
                        gsum += xg[i] * float(p[i]);
                }
                acc += gsum * sc;
            }
            yr[o] = acc;
        }
    }
}

void layer_norm(const float *x, size_t m, size_t d,
                const TensorView &g_t, const TensorView &b_t, float *y)
{
    float gain[256], bias[256];
    dequant_1d(g_t, gain);
    dequant_1d(b_t, bias);
    const float inv_d = 1.0f / float(d);
    for (size_t r = 0; r < m; r++) {
        const float *xr = x + r * d;
        float *yr = y + r * d;
        float sum = 0.0f;
        for (size_t i = 0; i < d; i++) sum += xr[i];
        float mean = sum * inv_d;
        float var = 0.0f;
        for (size_t i = 0; i < d; i++) {
            float df = xr[i] - mean;
            var += df * df;
        }
        float sc = 1.0f / sqrtf(var * inv_d + 1e-5f);
        for (size_t i = 0; i < d; i++)
            yr[i] = (xr[i] - mean) * sc * gain[i] + bias[i];
    }
}

inline float fast_exp_neg(float x)
{
    // Fast exp(-x) clamped to [-80, 80] (matches chibi_tts.cpp fastExp).
    float z = -x;
    if (z < -80.0f) return 0.0f;
    if (z > 80.0f) z = 80.0f;
    int n = nearest_i(z * 1.44269504f);
    float r = z - float(n) * 0.69314718f;
    float scale = bits_to_f32(uint32_t(n + 127) << 23);
    return scale * (1.0f + r * (1.0f + r * (0.5f + r * (0.16666667f + r * (0.04166667f + 0.00833333f * r)))));
}

inline float silu_f(float x) { return x / (1.0f + fast_exp_neg(x)); }

struct BumpArena {
    uint8_t *base = nullptr;
    size_t cap = 0;
    size_t used = 0;
    bool overflow = false;

    void reset(void *mem, size_t bytes)
    {
        base = static_cast<uint8_t *>(mem);
        cap = bytes;
        used = 0;
        overflow = false;
    }

    float *alloc_f32(size_t count)
    {
        size_t off = (used + 15u) & ~size_t(15u);
        size_t need = count * sizeof(float);
        if (off + need > cap) {
            overflow = true;
            return nullptr;
        }
        used = off + need;
        return reinterpret_cast<float *>(base + off);
    }

    size_t mark() const { return used; }
    void rewind(size_t m) { used = m; }
};

void get_conv_dilations(size_t layers, uint16_t arch, size_t *out)
{
    if (arch == 1) {
        for (size_t i = 0; i < layers; i++) out[i] = 1;
        return;
    }
    if (layers == 8) {
        constexpr size_t d8[8] = {1, 1, 2, 4, 4, 2, 1, 1};
        memcpy(out, d8, sizeof(d8));
    } else if (layers == 5) {
        constexpr size_t d5[5] = {1, 2, 4, 2, 1};
        memcpy(out, d5, sizeof(d5));
    } else {
        for (size_t i = 0; i < layers; i++) {
            size_t e = std::min(i, layers - 1 - i);
            if (e > 2) e = 2;
            out[i] = size_t(1u) << e;
        }
    }
}

} // namespace

bool NetworkView::init(const uint8_t *base, size_t len, const NetConfig &cfg)
{
    if (!base || len < 16)
        return false;
    const uint32_t *h = reinterpret_cast<const uint32_t *>(base);
    if (h[0] != cfg.n_tensors || h[1] != cfg.d || h[2] != cfg.layers || h[3] != cfg.rank)
        return false;
    base_ = base;
    len_ = len;
    offs_ = h + 4;
    cfg_ = cfg;
    return true;
}

const uint8_t *NetworkView::tensor_ptr(uint32_t idx) const { return base_ + offs_[idx]; }

bool NetworkView::encode(const uint16_t *chars, const Vec<uint16_t> &parts_flat,
                         const Vec<uint32_t> &parts_off,
                         const float *feats8, size_t T, void *scratch, size_t scratch_bytes,
                         Vec<float> &x_out) const
{
    if (T == 0)
        return false;
    const size_t d = cfg_.d;
    const size_t p = d / 2;
    const size_t h = 2 * d;
    const size_t rank = cfg_.rank;

    BumpArena arena;
    arena.reset(scratch, scratch_bytes);

    auto T_chars   = parse_tensor(tensor_ptr(0));
    auto T_parts   = parse_tensor(tensor_ptr(1));
    auto T_compose = parse_tensor(tensor_ptr(2));
    auto T_inject  = parse_tensor(tensor_ptr(3));

    x_out.assign(T * d, 0.0f);
    float *x = x_out.data();

    // 1. Pool parts -> compose -> add chars + inject(feats)
    {
        size_t mk = arena.mark();
        float *pooled = arena.alloc_f32(T * p);
        float *proj = arena.alloc_f32(T * d);
        if (arena.overflow) return false;
        memset(pooled, 0, T * p * sizeof(float));
        for (size_t t = 0; t < T; t++) {
            float total = 0.0f;
            float *dst = pooled + t * p;
            uint32_t p0 = parts_off[t], p1 = parts_off[t + 1];
            for (uint32_t pos = 0; p0 + pos < p1; pos++) {
                uint16_t id = parts_flat[p0 + pos];
                if (id == 0) continue;
                float w = 1.0f / sqrtf(float(pos + 1));
                total += w;
                add_row_scaled(T_parts, id, w, dst);
            }
            if (total != 0.0f) {
                float inv = 1.0f / total;
                for (size_t k = 0; k < p; k++) dst[k] *= inv;
            }
        }
        linear_apply(T_compose, nullptr, pooled, T, x, use_int8_);
        for (size_t t = 0; t < T; t++)
            add_row_scaled(T_chars, chars[t], 1.0f, x + t * d);
        linear_apply(T_inject, nullptr, feats8, T, proj, false); // K=8 scalar
        for (size_t i = 0; i < T * d; i++) x[i] += proj[i];
        arena.rewind(mk);
    }

    // 2. Conv blocks (5 layers in LBQ9)
    size_t dilations[32];
    get_conv_dilations(cfg_.layers, cfg_.arch, dilations);
    uint32_t ti = 4;
    for (size_t li = 0; li < cfg_.layers; li++) {
        auto T_ng   = parse_tensor(tensor_ptr(ti++));
        auto T_nb   = parse_tensor(tensor_ptr(ti++));
        auto T_expw = parse_tensor(tensor_ptr(ti++));
        auto T_expb = parse_tensor(tensor_ptr(ti++));
        auto T_dww  = parse_tensor(tensor_ptr(ti++));
        auto T_dwb  = parse_tensor(tensor_ptr(ti++));
        auto T_outw = parse_tensor(tensor_ptr(ti++));
        auto T_outb = parse_tensor(tensor_ptr(ti++));

        size_t mk = arena.mark();
        float *norm = arena.alloc_f32(T * d);
        float *expanded = arena.alloc_f32(T * 2 * h);
        float *local = arena.alloc_f32(T * h);
        if (arena.overflow) return false;

        layer_norm(x, T, d, T_ng, T_nb, norm);
        linear_apply(T_expw, &T_expb, norm, T, expanded, use_int8_);

        float dw_w[5 * 256], dw_b[256];
        for (size_t tap = 0; tap < 5; tap++) {
            memset(dw_w + tap * h, 0, h * sizeof(float));
            add_row_scaled(T_dww, tap, 1.0f, dw_w + tap * h);
        }
        dequant_1d(T_dwb, dw_b);

        const size_t dil = dilations[li];
        const size_t center = 2 * dil;
        for (size_t i = 0; i < T; i++) {
            float *row = local + i * h;
            memcpy(row, dw_b, h * sizeof(float));
            for (size_t tap = 0; tap < 5; tap++) {
                size_t shift = tap * dil;
                if (i + shift >= center) {
                    size_t src_t = i + shift - center;
                    if (src_t < T) {
                        const float *w = dw_w + tap * h;
                        const float *v = expanded + src_t * 2 * h;
                        for (size_t k = 0; k < h; k++)
                            row[k] += w[k] * v[k];
                    }
                }
            }
            const float *gate = expanded + i * 2 * h + h;
            for (size_t k = 0; k < h; k++)
                row[k] *= silu_f(gate[k]);
        }

        // Reuse `norm` buffer for projection output!
        linear_apply(T_outw, &T_outb, local, T, norm, use_int8_);
        for (size_t i = 0; i < T * d; i++) x[i] += norm[i];
        arena.rewind(mk);
    }

    // 3. Attention + FFN + final norm
    {
        auto T_an_g = parse_tensor(tensor_ptr(ti++));
        auto T_an_b = parse_tensor(tensor_ptr(ti++));
        auto T_qkv  = parse_tensor(tensor_ptr(ti++));
        auto T_aout = parse_tensor(tensor_ptr(ti++));
        auto T_fn_g = parse_tensor(tensor_ptr(ti++));
        auto T_fn_b = parse_tensor(tensor_ptr(ti++));
        auto T_fi_w = parse_tensor(tensor_ptr(ti++));
        auto T_fi_b = parse_tensor(tensor_ptr(ti++));
        auto T_fo_w = parse_tensor(tensor_ptr(ti++));
        auto T_fo_b = parse_tensor(tensor_ptr(ti++));
        auto T_en_g = parse_tensor(tensor_ptr(ti++));
        auto T_en_b = parse_tensor(tensor_ptr(ti++));

        size_t mk = arena.mark();
        float *norm = arena.alloc_f32(T * d);
        float *qkv = arena.alloc_f32(T * 3 * rank);
        float *aout = arena.alloc_f32(T * rank);
        float *aw = arena.alloc_f32(T);
        if (arena.overflow) return false;

        layer_norm(x, T, d, T_an_g, T_an_b, norm);
        linear_apply(T_qkv, nullptr, norm, T, qkv, use_int8_);
        memset(aout, 0, T * rank * sizeof(float));

        const size_t head = rank / 4;
        const float scale = 1.0f / sqrtf(float(head));
        const bool alibi = (cfg_.arch == 2);

        for (size_t qi = 0; qi < T; qi++) {
            const float *qrow = qkv + qi * 3 * rank;
            float *dst = aout + qi * rank;
            for (size_t hi = 0; hi < 4; hi++) {
                const size_t ho = hi * head;
                const float *q = qrow + ho;
                float mx = -1e30f;
                for (size_t kj = 0; kj < T; kj++) {
                    const float *k = qkv + kj * 3 * rank + rank + ho;
                    float dot = 0.0f;
                    for (size_t u = 0; u < head; u++) dot += q[u] * k[u];
                    float sc = dot * scale;
                    if (alibi) {
                        size_t diff = qi >= kj ? (qi - kj) : (kj - qi);
                        sc -= ALIBI_SLOPES[hi] * float(diff);
                    }
                    aw[kj] = sc;
                    if (sc > mx) mx = sc;
                }
                float sum = 0.0f;
                for (size_t kj = 0; kj < T; kj++) {
                    aw[kj] = fast_exp_neg(mx - aw[kj]);
                    sum += aw[kj];
                }
                float inv = 1.0f / sum;
                for (size_t kj = 0; kj < T; kj++) {
                    float w = aw[kj] * inv;
                    const float *v = qkv + kj * 3 * rank + 2 * rank + ho;
                    for (size_t u = 0; u < head; u++) dst[ho + u] += w * v[u];
                }
            }
        }
        linear_apply(T_aout, nullptr, aout, T, norm, use_int8_);
        for (size_t i = 0; i < T * d; i++) x[i] += norm[i];
        arena.rewind(mk);

        // FFN
        float *fnorm = arena.alloc_f32(T * d);
        float *fexp = arena.alloc_f32(T * h);
        if (arena.overflow) return false;
        layer_norm(x, T, d, T_fn_g, T_fn_b, fnorm);
        linear_apply(T_fi_w, &T_fi_b, fnorm, T, fexp, use_int8_);
        for (size_t i = 0; i < T * h; i++) fexp[i] = silu_f(fexp[i]);
        linear_apply(T_fo_w, &T_fo_b, fexp, T, fnorm, use_int8_);
        for (size_t i = 0; i < T * d; i++) x[i] += fnorm[i];

        // Final norm -> copy back into x
        layer_norm(x, T, d, T_en_g, T_en_b, fnorm);
        memcpy(x, fnorm, T * d * sizeof(float));
        arena.rewind(mk);
    }
    return true;
}

bool NetworkView::score_with_context(const float *x, size_t T,
                                     const Vec<Arc> &arcs,
                                     const uint8_t *contexts,
                                     const float *edge_feats8,
                                     void *scratch, size_t scratch_bytes,
                                     Vec<float> &scores7_out) const
{
    const size_t E = arcs.size();
    scores7_out.assign(E * 7, 0.0f);
    if (E == 0) return true;

    const size_t d = cfg_.d;
    const size_t p = d / 2;
    const size_t tail = 32 + (cfg_.arch == 2 ? EDGE_CTX_DIM : 0) + 8;

    uint32_t ti = 4 + uint32_t(cfg_.layers) * 8 + 12;
    auto T_kana = parse_tensor(tensor_ptr(ti++));
    TensorView T_ectx{};
    if (cfg_.arch == 2) T_ectx = parse_tensor(tensor_ptr(ti++));
    auto T_sem_w  = parse_tensor(tensor_ptr(ti++));
    auto T_tail_w = parse_tensor(tensor_ptr(ti++));
    auto T_tail_b = parse_tensor(tensor_ptr(ti++));
    auto T_eout_w = parse_tensor(tensor_ptr(ti++));
    auto T_eout_b = parse_tensor(tensor_ptr(ti++));

    BumpArena arena;
    arena.reset(scratch, scratch_bytes);
    float *sem = arena.alloc_f32(T * 3 * p);
    float *prefix_mean = arena.alloc_f32((T + 1) * p);
    float *tail_in = arena.alloc_f32(E * tail);
    float *edge_hid = arena.alloc_f32(E * p);
    if (arena.overflow) return false;

    linear_apply(T_sem_w, nullptr, x, T, sem, use_int8_);

    memset(prefix_mean, 0, p * sizeof(float));
    double sum_f64[256] = {};
    for (size_t t = 0; t < T; t++) {
        const float *mp = sem + t * 3 * p + 2 * p;
        float *dst = prefix_mean + (t + 1) * p;
        for (size_t k = 0; k < p; k++) {
            sum_f64[k] += double(mp[k]);
            dst[k] = float(sum_f64[k]);
        }
    }

    for (size_t idx = 0; idx < E; idx++) {
        float *dst = tail_in + idx * tail;
        memset(dst, 0, 32 * sizeof(float));
        // Pool katakana IDs of arc.entry.reading
        const Str &rd = arcs[idx].entry.reading;
        const auto *u = reinterpret_cast<const uint8_t *>(rd.data());
        size_t pos_b = 0, mpos = 0;
        float total = 0.0f;
        while (pos_b + 3 <= rd.size()) {
            uint32_t cp = ((uint32_t)(u[pos_b] & 0x0Fu) << 12) |
                          ((uint32_t)(u[pos_b + 1] & 0x3Fu) << 6) |
                          uint32_t(u[pos_b + 2] & 0x3Fu);
            pos_b += 3;
            uint32_t id = (cp > 0x30A0u) ? (cp - 0x30A0u) : 0u;
            if (id > 0 && id < KANA) {
                float w = 1.0f / sqrtf(float(mpos + 1));
                total += w;
                add_row_scaled(T_kana, id, w, dst);
            }
            mpos++;
        }
        if (total != 0.0f) {
            float inv = 1.0f / total;
            for (size_t k = 0; k < 32; k++) dst[k] *= inv;
        }
        size_t off = 32;
        if (cfg_.arch == 2) {
            memset(dst + off, 0, EDGE_CTX_DIM * sizeof(float));
            add_row_scaled(T_ectx, contexts[idx], 1.0f, dst + off);
            off += EDGE_CTX_DIM;
        }
        memcpy(dst + off, edge_feats8 + idx * 8, 8 * sizeof(float));
    }

    linear_apply(T_tail_w, &T_tail_b, tail_in, E, edge_hid, use_int8_); // tail=56 -> pad 64 PIE
    for (size_t idx = 0; idx < E; idx++) {
        size_t i = arcs[idx].start;
        size_t j = arcs[idx].end;
        const float *sv = sem + i * 3 * p;
        const float *ev = sem + (j - 1) * 3 * p + p;
        const float *pi = prefix_mean + i * p;
        const float *pj = prefix_mean + j * p;
        float inv_len = 1.0f / float(j - i);
        float *hr = edge_hid + idx * p;
        for (size_t k = 0; k < p; k++) {
            float v = hr[k] + sv[k] + ev[k] + (pj[k] - pi[k]) * inv_len;
            hr[k] = silu_f(v);
        }
    }
    linear_apply(T_eout_w, &T_eout_b, edge_hid, E, scores7_out.data(), use_int8_); // in=64, out=7 PIE
    return true;
}

bool NetworkView::oov(const float *x, size_t T, size_t pos, float logits512[512]) const
{
    if (pos >= T) return false;
    uint32_t ti = 4 + uint32_t(cfg_.layers) * 8 + 12 + (cfg_.arch == 2 ? 7u : 6u);
    auto T_u0w = parse_tensor(tensor_ptr(ti++));
    auto T_u0b = parse_tensor(tensor_ptr(ti++));
    auto T_u1w = parse_tensor(tensor_ptr(ti++));
    auto T_u1b = parse_tensor(tensor_ptr(ti++));
    float hid[64];
    linear_apply(T_u0w, &T_u0b, x + pos * cfg_.d, 1, hid, use_int8_);
    for (int i = 0; i < 64; i++) hid[i] = silu_f(hid[i]);
    linear_apply(T_u1w, &T_u1b, hid, 1, logits512, use_int8_);
    return true;
}

bool NetworkView::prosody_with_context(const uint8_t *ids3, const float *feats24, size_t M,
                                       const float *word_x, size_t n_words, const uint16_t *mora_word,
                                       void *scratch, size_t scratch_bytes,
                                       Vec<float> &scores5_out) const
{
    scores5_out.assign(M * 5, 0.0f);
    if (M == 0) return true;

    uint32_t ti = 4 + uint32_t(cfg_.layers) * 8 + 12 + (cfg_.arch == 2 ? 7u : 6u) + 4u;
    const uint16_t pcounts[2] = {cfg_.pitch0, cfg_.pitch1};
    const size_t *dils = (cfg_.arch == 2) ? DILATIONS_V2 : DILATIONS_V1;
    const size_t row_w = PHRASE + (cfg_.arch == 2 ? CTX_DIM : 0);

    int n_heads = 0;
    for (int hi = 0; hi < 2; hi++) {
        uint16_t pc = pcounts[hi];
        if (pc == 0) continue;
        n_heads++;

        auto T_pctx  = parse_tensor(tensor_ptr(ti++));
        auto T_pkana = parse_tensor(tensor_ptr(ti++));
        TensorView T_cpw{}, T_cpb{};
        if (cfg_.arch == 2) {
            T_cpw = parse_tensor(tensor_ptr(ti++));
            T_cpb = parse_tensor(tensor_ptr(ti++));
        }
        auto T_prjw = parse_tensor(tensor_ptr(ti++));
        auto T_prjb = parse_tensor(tensor_ptr(ti++));

        BumpArena arena;
        arena.reset(scratch, scratch_bytes);
        float *word_ctx = (cfg_.arch == 2) ? arena.alloc_f32(n_words * CTX_DIM) : nullptr;
        float *pin      = arena.alloc_f32(M * row_w);
        float *pstem    = arena.alloc_f32(M * PHRASE);
        float *bx       = arena.alloc_f32(M * PHRASE);
        float *bnorm    = arena.alloc_f32(M * PHRASE);
        float *bproj    = arena.alloc_f32(M * 3 * PHRASE);
        float *bdelta   = arena.alloc_f32(M * PHRASE);
        float *bout     = arena.alloc_f32(M * 5);
        float *htot     = arena.alloc_f32(M * 5);
        if (arena.overflow) return false;

        if (cfg_.arch == 2)
            linear_apply(T_cpw, &T_cpb, word_x, n_words, word_ctx, use_int8_);

        for (size_t m = 0; m < M; m++) {
            float *dst = pin + m * row_w;
            memset(dst, 0, row_w * sizeof(float));
            add_row_scaled(T_pctx, ids3[m * 3 + 0], 1.0f, dst);
            add_row_scaled(T_pkana, ids3[m * 3 + 1], 1.0f, dst + 16);
            add_row_scaled(T_pkana, ids3[m * 3 + 2], 1.0f, dst + 28);
            for (size_t k = 0; k < 24; k++) dst[40 + k] = 3.0f * feats24[m * 24 + k];
            if (cfg_.arch == 2) {
                memcpy(dst + 64, word_ctx + size_t(mora_word[m]) * CTX_DIM, CTX_DIM * sizeof(float));
            }
        }
        linear_apply(T_prjw, &T_prjb, pin, M, pstem, use_int8_);

        memset(htot, 0, M * 5 * sizeof(float));
        for (uint16_t bi = 0; bi < pc; bi++) {
            memcpy(bx, pstem, M * PHRASE * sizeof(float));
            for (int ci = 0; ci < 4; ci++) {
                auto T_cng = parse_tensor(tensor_ptr(ti++));
                auto T_cnb = parse_tensor(tensor_ptr(ti++));
                auto T_cw  = parse_tensor(tensor_ptr(ti++));
                auto T_cb  = parse_tensor(tensor_ptr(ti++));
                layer_norm(bx, M, PHRASE, T_cng, T_cnb, bnorm);
                linear_apply(T_cw, nullptr, bnorm, M, bproj, use_int8_);
                float cb[PHRASE];
                dequant_1d(T_cb, cb);
                size_t dil = dils[ci];
                for (size_t t = 0; t < M; t++) {
                    float *dst = bdelta + t * PHRASE;
                    const float *mid = bproj + t * 3 * PHRASE + PHRASE;
                    for (size_t k = 0; k < PHRASE; k++) dst[k] = cb[k] + mid[k];
                    if (t >= dil) {
                        const float *lft = bproj + (t - dil) * 3 * PHRASE;
                        for (size_t k = 0; k < PHRASE; k++) dst[k] += lft[k];
                    }
                    if (t + dil < M) {
                        const float *rgt = bproj + (t + dil) * 3 * PHRASE + 2 * PHRASE;
                        for (size_t k = 0; k < PHRASE; k++) dst[k] += rgt[k];
                    }
                    for (size_t k = 0; k < PHRASE; k++)
                        bx[t * PHRASE + k] += silu_f(dst[k]);
                }
            }
            auto T_fng = parse_tensor(tensor_ptr(ti++));
            auto T_fnb = parse_tensor(tensor_ptr(ti++));
            auto T_lw  = parse_tensor(tensor_ptr(ti++));
            auto T_lb  = parse_tensor(tensor_ptr(ti++));
            layer_norm(bx, M, PHRASE, T_fng, T_fnb, bnorm);
            linear_apply(T_lw, &T_lb, bnorm, M, bout, use_int8_); // in=64, out=5 PIE
            for (size_t i = 0; i < M * 5; i++) htot[i] += bout[i];
        }
        float inv_b = 1.0f / float(pc);
        for (size_t i = 0; i < M * 5; i++) scores5_out[i] += htot[i] * inv_b;
    }
    if (n_heads == 2) {
        for (float &v : scores5_out) v *= 0.5f;
    }
    return true;
}

} // namespace lexibit
