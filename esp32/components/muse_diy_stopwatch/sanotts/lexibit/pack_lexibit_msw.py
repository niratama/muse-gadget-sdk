#!/usr/bin/env python3
"""Pack LexiBit-Yomi Fast (LBQ9) + pruned LOUDS flash-mmap lexicon + static tables
into a single 16-byte-aligned, zero-RAM flash-mmap container (LXB1) for ESP32-S3.

Target partition: lexibit_data (0x1B0000 = 1,769,472 B = 1,728 KiB).
"""

from __future__ import annotations

import argparse
import lzma
import struct
import zlib
from collections import deque
from pathlib import Path
import numpy as np

# ---------------------------------------------------------------------------
# 1. LBE1 / LBE2 rANS unpacker (exact port of runtime/src/network/entropy.rs)
# ---------------------------------------------------------------------------
SCALE = 1 << 12
MASK = SCALE - 1
LOW = 1 << 16


def unpack_lbe1(data: bytes) -> bytes:
    header_sz = 16 + 512 + 16
    magic = data[:4]
    if magic != b"LBE1":
        raise ValueError(f"Expected LBE1, got {magic!r}")
    n, size, crc_want = struct.unpack_from("<3I", data, 4)
    inp = memoryview(data)[header_sz:]
    assert size == len(inp)
    freqs = struct.unpack_from("<256H", data, 16)
    states = list(struct.unpack_from("<4I", data, 528))

    table = [0] * SCALE
    used = 0
    for sym, f in enumerate(freqs):
        if f == 0:
            continue
        low = ((f - 1) << 8) | sym
        for off in range(f):
            table[used + off] = (off << 20) | low
        used += f
    assert used == SCALE

    out = bytearray(n)
    pos = 0
    inp_bytes = bytes(inp)
    inp_len = len(inp_bytes)

    # Fast loop using local vars
    t_arr = table
    s0, s1, s2, s3 = states
    full = (n // 4) * 4
    i = 0
    while i < full:
        # 4 lanes
        sl = t_arr[s0 & MASK]; x = (s0 >> 12) * (1 + ((sl >> 8) & MASK)) + (sl >> 20)
        if x < LOW:
            s0 = (x << 16) | inp_bytes[pos] | (inp_bytes[pos + 1] << 8); pos += 2
        else:
            s0 = x
        out[i] = sl & 0xFF

        sl = t_arr[s1 & MASK]; x = (s1 >> 12) * (1 + ((sl >> 8) & MASK)) + (sl >> 20)
        if x < LOW:
            s1 = (x << 16) | inp_bytes[pos] | (inp_bytes[pos + 1] << 8); pos += 2
        else:
            s1 = x
        out[i + 1] = sl & 0xFF

        sl = t_arr[s2 & MASK]; x = (s2 >> 12) * (1 + ((sl >> 8) & MASK)) + (sl >> 20)
        if x < LOW:
            s2 = (x << 16) | inp_bytes[pos] | (inp_bytes[pos + 1] << 8); pos += 2
        else:
            s2 = x
        out[i + 2] = sl & 0xFF

        sl = t_arr[s3 & MASK]; x = (s3 >> 12) * (1 + ((sl >> 8) & MASK)) + (sl >> 20)
        if x < LOW:
            s3 = (x << 16) | inp_bytes[pos] | (inp_bytes[pos + 1] << 8); pos += 2
        else:
            s3 = x
        out[i + 3] = sl & 0xFF
        i += 4

    rem_states = [s0, s1, s2, s3]
    for r in range(n - full):
        st = rem_states[r]
        sl = t_arr[st & MASK]
        x = (st >> 12) * (1 + ((sl >> 8) & MASK)) + (sl >> 20)
        if x < LOW:
            st = (x << 16) | inp_bytes[pos] | (inp_bytes[pos + 1] << 8); pos += 2
        else:
            st = x
        rem_states[r] = st
        out[full + r] = sl & 0xFF

    assert pos == inp_len and rem_states == [LOW, LOW, LOW, LOW]
    crc = zlib.crc32(data[:12])
    crc = zlib.crc32(data[16:header_sz], crc)
    crc = zlib.crc32(out, crc) & 0xFFFFFFFF
    assert crc == crc_want, f"LBE1 CRC mismatch: {crc:#x} != {crc_want:#x}"
    return bytes(out)


def parse_lbq_header(hdr: bytes):
    magic = hdr[:4]
    bmap = {
        b"LBQ1": ([0, 0], 1), b"LBQ2": ([1, 0], 1), b"LBQ3": ([3, 0], 1), b"LBQ4": ([3, 1], 1), b"LBQ5": ([3, 3], 1),
        b"LBQ6": ([0, 0], 2), b"LBQ7": ([1, 0], 2), b"LBQ8": ([3, 0], 2), b"LBQ9": ([3, 1], 2), b"LBQA": ([3, 3], 2),
    }
    pitch_counts, arch = bmap[magic]
    d, layers, rank, grp = struct.unpack_from("<4H", hdr, 4)
    assert grp == 64
    return d, layers, rank, pitch_counts, arch


def lbq_layout_specs(hdr: bytes):
    d, layers, rank, pitch_counts, arch = parse_lbq_header(hdr)
    p = d // 2
    h = 2 * d
    KANA, PHRASE, CTX_DIM, EDGE_CTX_DIM = 128, 64, 32, 16
    specs = []
    def push_spec(cnt, q4):
        specs.append(((cnt + 63) // 64, (cnt + 1) // 2 if q4 else cnt, q4))
    def push_mat(r, c): push_spec(r * c, r * c >= 8192)
    def push_lin(o, i, bias=True):
        push_mat(o, i)
        if bias: push_spec(o, False)
    def push_norm(dim):
        push_spec(dim, False); push_spec(dim, False)

    push_mat(1024, d)
    push_spec(1024 * p, False)
    push_lin(d, p, False)
    push_lin(d, 8, False)
    for _ in range(layers):
        push_norm(d)
        push_lin(2 * h, d, True)
        push_spec(5 * h, False)
        push_spec(h, False)
        push_lin(d, h, True)
    push_norm(d)
    push_lin(3 * rank, d, False)
    push_lin(d, rank, False)
    push_norm(d)
    push_lin(h, d, True)
    push_lin(d, h, True)
    push_norm(d)
    push_mat(KANA, 32)
    if arch == 2:
        push_mat(256, EDGE_CTX_DIM)
    tail = 32 + (EDGE_CTX_DIM if arch == 2 else 0) + 8
    push_lin(p, 3 * d + tail, True)
    push_lin(7, p, True)
    push_lin(64, d, True)
    push_lin(4 * KANA, 64, True)
    for pc in [x for x in pitch_counts if x != 0]:
        push_mat(256, 16)
        push_mat(KANA, 12)
        if arch == 2:
            push_lin(CTX_DIM, d, True)
            push_lin(PHRASE, PHRASE + CTX_DIM, True)
        else:
            push_lin(PHRASE, PHRASE, True)
        for _ in range(pc):
            for _ in range(4):
                push_norm(PHRASE)
                push_lin(PHRASE, 3 * PHRASE, True)
            push_norm(PHRASE)
            push_lin(5, PHRASE, True)
    return specs


def unpack_lbq(data: bytes) -> bytes:
    if data[:4] == b"LBE1":
        return unpack_lbe1(data)
    if data[:4] == b"LBE2":
        lbq_hdr = data[4:20]
        specs = lbq_layout_specs(lbq_hdr)
        lens = struct.unpack_from("<4I", data, 20)
        cur = 36
        parts = []
        for l in lens:
            parts.append(unpack_lbe1(data[cur:cur + l]))
            cur += l
        s_lo, s_hi, w4, w8 = parts
        raw = bytearray(lbq_hdr)
        i_s = i_w4 = i_w8 = 0
        for groups, wb, is_q4 in specs:
            for k in range(i_s, i_s + groups):
                raw.append(s_lo[k])
                raw.append(s_hi[k])
            i_s += groups
            if is_q4:
                raw.extend(w4[i_w4:i_w4 + wb]); i_w4 += wb
            else:
                raw.extend(w8[i_w8:i_w8 + wb]); i_w8 += wb
        assert i_s == len(s_lo) == len(s_hi) and i_w4 == len(w4) and i_w8 == len(w8)
        return bytes(raw)
    return data


# ---------------------------------------------------------------------------
# 2. Dequantize LBQ -> Pre-factor (edge_sem/edge_tail, pitch_conv, dw) ->
#    Re-pack row-aligned Q4/Q8 tensors for zero-copy flash-mmap PIE SIMD!
# ---------------------------------------------------------------------------
def decode_fp16_scales(raw_u16: np.ndarray) -> np.ndarray:
    return raw_u16.view(np.float16).astype(np.float32)


class LbqReader:
    def __init__(self, data: bytes):
        self.d, self.layers, self.rank, self.pitch_counts, self.arch = parse_lbq_header(data[:16])
        crc = zlib.crc32(data[:12])
        crc = zlib.crc32(data[16:], crc) & 0xFFFFFFFF
        assert crc == struct.unpack_from("<I", data, 12)[0], "LBQ CRC mismatch"
        self.buf = memoryview(data)[16:]
        self.pos = 0

    def take(self, n: int) -> bytes:
        out = bytes(self.buf[self.pos:self.pos + n])
        self.pos += n
        return out

    def tensor(self, count: int, q4: bool) -> np.ndarray:
        groups = (count + 63) // 64
        scales = np.frombuffer(self.take(groups * 2), dtype="<u2").view(np.float16).astype(np.float32)
        packed = np.frombuffer(self.take((count + 1) // 2 if q4 else count), dtype=np.uint8)
        if q4:
            lo = ((packed.astype(np.int16) << 12) >> 12).astype(np.float32)
            hi = ((packed.astype(np.int16) << 8) >> 12).astype(np.float32)
            vals = np.empty(len(packed) * 2, dtype=np.float32)
            vals[0::2] = lo
            vals[1::2] = hi
            vals = vals[:count]
        else:
            vals = packed.view(np.int8).astype(np.float32)
        s_rep = np.repeat(scales, 64)[:count]
        return vals * s_rep

    def int8(self, count: int) -> np.ndarray:
        return self.tensor(count, False)

    def matrix(self, rows: int, cols: int) -> np.ndarray:
        return self.tensor(rows * cols, rows * cols >= 8192).reshape(rows, cols)

    def finish(self):
        assert self.pos == len(self.buf)


def quantize_row_aligned(arr: np.ndarray, q4: bool, grp: int) -> bytes:
    """Pack 2D (rows, cols) or 1D (cols,) tensor row-by-row with group size `grp`.
    Format:
      uint16_t rows, cols, grp, flags (bit0 = q4)
      [16-byte aligned] uint16_t scales[rows * groups_per_row] (IEEE fp16)
      [16-byte aligned] packed data[rows * row_bytes]
    """
    if arr.ndim == 1:
        mat = arr.reshape(1, -1)
    else:
        mat = arr
    rows, cols = mat.shape
    groups_per_row = (cols + grp - 1) // grp
    pad_cols = groups_per_row * grp
    if pad_cols != cols:
        padded = np.zeros((rows, pad_cols), dtype=np.float32)
        padded[:, :cols] = mat
    else:
        padded = mat.astype(np.float32, copy=False)

    blocks = padded.reshape(rows, groups_per_row, grp)
    max_abs = np.max(np.abs(blocks), axis=2)
    qmax = 7.0 if q4 else 127.0
    scales_f32 = np.maximum(max_abs / qmax, np.float32(2.0 ** -24))
    scales_f16 = scales_f32.astype(np.float16)
    # Clamp subnormals/zeros to smallest positive fp16 (1 = 2^-24)
    s_u16 = scales_f16.view(np.uint16).copy()
    s_u16[s_u16 == 0] = 1
    s_real = s_u16.view(np.float16).astype(np.float32)[:, :, None]

    q = np.rint(blocks / s_real)
    if q4:
        q = np.clip(q, -8, 7).astype(np.int8)
        # Pack low nibble = even, high nibble = odd
        q_u = (q.astype(np.int16) & 0x0F).astype(np.uint8)
        q_flat = q_u.reshape(rows, pad_cols)
        packed = (q_flat[:, 0::2] | (q_flat[:, 1::2] << 4)).astype(np.uint8)
        data_bytes = packed.tobytes()
    else:
        q = np.clip(q, -127, 127).astype(np.int8)
        data_bytes = q.reshape(rows, pad_cols).tobytes()

    out = bytearray()
    out.extend(struct.pack("<4H", rows, cols, grp, 1 if q4 else 0))
    while len(out) % 16: out.append(0)
    out.extend(s_u16.tobytes())
    while len(out) % 16: out.append(0)
    out.extend(data_bytes)
    while len(out) % 16: out.append(0)
    return bytes(out)


def pack_weights_section(lbq_raw: bytes):
    r = LbqReader(lbq_raw)
    d, layers, rank, pitch_counts, arch = r.d, r.layers, r.rank, r.pitch_counts, r.arch
    p = d // 2
    h = 2 * d
    KANA, PHRASE, CTX_DIM, EDGE_CTX_DIM = 128, 64, 32, 16

    tensors: list[tuple[str, bytes]] = []
    def add_t(name: str, arr: np.ndarray, q4: bool, grp: int = 64):
        tensors.append((name, quantize_row_aligned(arr, q4, grp)))
    def add_f32_1d(name: str, arr: np.ndarray):
        # Small 1D vectors (norms, biases) stored as Q8 with grp=len (exact enough & tiny) or raw fp32!
        # Wait: norms + biases total < 12K floats (~48 KiB f32 vs ~12 KiB Q8). Q8 grp=64 is exact to original LBQ!
        add_t(name, arr, False, 64)
    def add_linear(name: str, rows: int, cols: int, bias: bool):
        w = r.matrix(rows, cols)
        # Choose grp so cols is a multiple of grp for clean row-aligned PIE SIMD
        grp = 64 if (cols % 64 == 0) else (32 if (cols % 32 == 0) else 64)
        q4 = (rows * cols >= 8192) and (cols % 64 == 0)
        add_t(name + ".w", w, q4, grp)
        if bias:
            b = r.int8(rows)
            add_f32_1d(name + ".b", b)

    # 0. Embeddings + compose + inject
    add_t("chars", r.matrix(1024, d), True, 64)
    add_t("parts", r.int8(1024 * p).reshape(1024, p), False, 64)
    add_linear("compose", d, p, False)
    add_linear("inject", d, 8, False)

    # 1. Conv blocks
    for li in range(layers):
        add_f32_1d(f"b{li}.norm.g", r.int8(d))
        add_f32_1d(f"b{li}.norm.b", r.int8(d))
        add_linear(f"b{li}.expand", 2 * h, d, True)
        dw = r.int8(5 * h).reshape(h, 5).T.copy()  # pre-transposed to [5, h]!
        add_t(f"b{li}.dw.w", dw, False, 64)
        add_f32_1d(f"b{li}.dw.b", r.int8(h))
        add_linear(f"b{li}.out", d, h, True)

    # 2. Attention + FFN + final norm
    add_f32_1d("attn.norm.g", r.int8(d))
    add_f32_1d("attn.norm.b", r.int8(d))
    add_linear("attn.qkv", 3 * rank, d, False)
    add_linear("attn.out", d, rank, False)
    add_f32_1d("attn.ffn.g", r.int8(d))
    add_f32_1d("attn.ffn.b", r.int8(d))
    add_linear("attn.ff_in", h, d, True)
    add_linear("attn.ff_out", d, h, True)
    add_f32_1d("enc.norm.g", r.int8(d))
    add_f32_1d("enc.norm.b", r.int8(d))

    # 3. Edge scorer (PRE-FACTORED into edge_sem [3*p, d] and edge_tail [p, tail]!)
    add_t("kana", r.matrix(KANA, 32), False, 32)
    if arch == 2:
        add_t("edge_ctx", r.matrix(256, EDGE_CTX_DIM), False, 16)
    tail = 32 + (EDGE_CTX_DIM if arch == 2 else 0) + 8
    edge0_w = r.matrix(p, 3 * d + tail)
    edge0_b = r.int8(p)
    w_sem = np.concatenate([edge0_w[:, 0:d], edge0_w[:, d:2*d], edge0_w[:, 2*d:3*d]], axis=0)  # (3*p, d)
    w_tail = edge0_w[:, 3*d:3*d + tail].copy()  # (p, tail)
    add_t("edge_sem.w", w_sem, True, 64)
    add_t("edge_tail.w", w_tail, False, 64)
    add_f32_1d("edge_tail.b", edge0_b)
    add_linear("edge_out", 7, p, True)

    # 4. Unknown OOV head
    add_linear("unk0", 64, d, True)
    add_linear("unk1", 4 * KANA, 64, True)

    # 5. Phrase heads (PRE-STACKED pitch conv [3*PHRASE, PHRASE]!)
    for hi, pc in enumerate([x for x in pitch_counts if x != 0]):
        add_t(f"ph{hi}.ctx", r.matrix(256, 16), False, 16)
        add_t(f"ph{hi}.kana", r.matrix(KANA, 12), False, 16)
        if arch == 2:
            add_linear(f"ph{hi}.ctx_proj", CTX_DIM, d, True)
            add_linear(f"ph{hi}.proj", PHRASE, PHRASE + CTX_DIM, True)
        else:
            add_linear(f"ph{hi}.proj", PHRASE, PHRASE, True)
        for bi in range(pc):
            for ci in range(4):
                add_f32_1d(f"ph{hi}.b{bi}.c{ci}.norm.g", r.int8(PHRASE))
                add_f32_1d(f"ph{hi}.b{bi}.c{ci}.norm.b", r.int8(PHRASE))
                cw = r.matrix(PHRASE, 3 * PHRASE)
                cb = r.int8(PHRASE)
                stacked = np.concatenate([cw[:, 0:PHRASE], cw[:, PHRASE:2*PHRASE], cw[:, 2*PHRASE:3*PHRASE]], axis=0)
                add_t(f"ph{hi}.b{bi}.c{ci}.w", stacked, True, 64)
                add_f32_1d(f"ph{hi}.b{bi}.c{ci}.b", cb)
            add_f32_1d(f"ph{hi}.b{bi}.norm.g", r.int8(PHRASE))
            add_f32_1d(f"ph{hi}.b{bi}.norm.b", r.int8(PHRASE))
            add_linear(f"ph{hi}.b{bi}.logits", 5, PHRASE, True)

    r.finish()

    # Pack tensor directory + blobs
    n_t = len(tensors)
    dir_bytes = 16 + n_t * 4
    while dir_bytes % 16: dir_bytes += 1
    body = bytearray()
    offs = []
    for _, blob in tensors:
        offs.append(dir_bytes + len(body))
        body.extend(blob)
    sec = bytearray()
    sec.extend(struct.pack("<4I", n_t, d, layers, rank))
    for o in offs:
        sec.extend(struct.pack("<I", o))
    while len(sec) < dir_bytes:
        sec.append(0)
    sec.extend(body)
    return bytes(sec), (d, layers, rank, pitch_counts, arch), n_t


# ---------------------------------------------------------------------------
# 3. Pack Vocab (vocab.xz -> flash-mmap binary sorted arrays)
# ---------------------------------------------------------------------------
def pack_vocab_section(vocab_xz_path: Path) -> bytes:
    raw = lzma.decompress(vocab_xz_path.read_bytes())
    pos = 0
    assert raw[:4] == b"LYT2"; pos = 4
    def u16():
        nonlocal pos; v = struct.unpack_from("<H", raw, pos)[0]; pos += 2; return v
    def u32():
        nonlocal pos; v = struct.unpack_from("<I", raw, pos)[0]; pos += 4; return v
    def read_bank():
        n = u16()
        items = sorted((u32(), i) for i in range(1, n + 1))
        return items
    def read_ranges():
        n = u16()
        return [(u32(), u32()) for _ in range(n)]

    chars = read_bank()
    parts = read_bank()
    cnt = u32()
    deltas = struct.unpack_from(f"<{cnt}I", raw, pos); pos += 4 * cnt
    lengths = raw[pos:pos + cnt]; pos += cnt
    ids_entries = []
    ids_pool = []
    code = 0
    for dlt, ln in zip(deltas, lengths):
        code += dlt
        off = len(ids_pool)
        for _ in range(ln):
            ids_pool.append(u16())
        ids_entries.append((code, (off << 8) | ln))
    n_ph = u16()
    phonetics = sorted((u32(), u32()) for _ in range(n_ph))
    decimal = read_ranges()
    pauses = read_ranges()
    assert pos == len(raw)

    # Header: counts + offsets (all 4-byte aligned)
    def align4(b: bytearray):
        while len(b) % 4: b.append(0)

    hdr_sz = 20 * 4
    blob = bytearray(hdr_sz)

    def put_u32_arr(arr):
        align4(blob); off = len(blob)
        blob.extend(struct.pack(f"<{len(arr)}I", *arr))
        return off

    def put_u16_arr(arr):
        align4(blob); off = len(blob)
        blob.extend(struct.pack(f"<{len(arr)}H", *arr))
        return off

    chars_cp_off = put_u32_arr([c for c, _ in chars])
    chars_id_off = put_u16_arr([i for _, i in chars])
    parts_cp_off = put_u32_arr([c for c, _ in parts])
    parts_id_off = put_u16_arr([i for _, i in parts])
    ids_cp_off   = put_u32_arr([c for c, _ in ids_entries])
    ids_meta_off = put_u32_arr([m for _, m in ids_entries])
    ids_pool_off = put_u16_arr(ids_pool)
    ph_from_off  = put_u32_arr([a for a, _ in phonetics])
    ph_to_off    = put_u32_arr([b for _, b in phonetics])
    dec_off      = put_u32_arr([x for pair in decimal for x in pair])
    pau_off      = put_u32_arr([x for pair in pauses for x in pair])
    struct.pack_into(
        "<20I", blob, 0,
        len(chars), len(parts), len(ids_entries), len(phonetics), len(decimal), len(pauses),
        chars_cp_off, chars_id_off, parts_cp_off, parts_id_off,
        ids_cp_off, ids_meta_off, ids_pool_off,
        ph_from_off, ph_to_off, dec_off, pau_off, len(ids_pool), 0, 0
    )
    while len(blob) % 16: blob.append(0)
    return bytes(blob)


# ---------------------------------------------------------------------------
# 4. Pack Pruned Flash-Mmap LOUDS Lexicon (from dictionary.lyx)
# ---------------------------------------------------------------------------
def decode_lyx1(dict_path: Path):
    d = dict_path.read_bytes()
    magic, flags, l0, l1, l2, size, crc = struct.unpack_from("<4sBBBBII", d, 0)
    assert magic == b"LYX1"
    raw = lzma.decompress(d[16:]) if (flags & 1) else d[16:]
    n, count, symbols, nbases, delta_bytes = struct.unpack_from("<5I", raw, 0)
    pos = 20
    body = raw
    cut = len(body) - (65536 + count)
    ctx_bytes = body[cut:cut + count]
    conn_bytes = body[cut + count:]
    body = body[:cut]

    def take(k):
        nonlocal pos; out = body[pos:pos + k]; pos += k; return out
    def varint():
        nonlocal pos; val = 0
        for i in range(5):
            b = body[pos]; pos += 1; val |= (b & 127) << (7 * i)
            if b < 128: return val
        raise ValueError("bad varint")
    def read_kana():
        nonlocal pos; out = []
        while True:
            b = body[pos]; pos += 1; out.append(b & 127)
            if b >= 128: return bytes(out)

    bases = {}
    for _ in range(nbases):
        ch = chr(varint()); k = body[pos]; pos += 1
        bases[ch] = [read_kana() for _ in range(k)]
    alphabet = [chr(varint()) for _ in range(symbols)]
    topo_bytes = take((2 * n - 1 + 7) // 8)
    term_bytes = take((n + 7) // 8)

    class Bits:
        def __init__(self, data): self.data = data; self.p = 0
        def get(self, w):
            i, sh = self.p >> 3, self.p & 7
            v = self.data[i] >> sh
            if sh + w > 8: v |= self.data[i + 1] << (8 - sh)
            self.p += w
            return v & ((1 << w) - 1)

    tb = Bits(topo_bytes); trm = Bits(term_bytes)
    parents = [0] * n; sym_of = [0] * n; is_term = [False] * n; nodes_len = 1
    for i in range(n):
        code = 0
        while tb.get(1):
            code += varint(); sym_of[nodes_len] = code; parents[nodes_len] = i; nodes_len += 1; code += 1
        is_term[i] = bool(trm.get(1))
    assert nodes_len == n

    heads = take(count)
    costs_bits = Bits(take((count + 1) // 2))
    extras = [varint() for h in heads if (h & 7) == 7]
    deltas = Bits(take(delta_bytes))
    exc_pos = pos

    def literal(c):
        o = ord(c)
        if 0x3041 <= o <= 0x3096: return chr(o + 96)
        if 0x30A1 <= o <= 0x30FA or c in ("ー", "・"): return c
        return None

    V1 = dict(zip("カキクケコサシスセソタチツテトハヒフヘホ", "ガギグゲゴザジズゼゾダヂヅデドバビブベボ"))
    V5 = dict(zip("ハヒフヘホ", "パピプペポ"))

    def restore(word, mode):
        out = []
        prev = None
        for i, c in enumerate(word):
            c = prev if (c == "々" and prev is not None) else c
            prev = c
            lit = literal(c)
            if lit is not None:
                if lit != "・": out.append(lit)
            else:
                opts = bases[c]
                w = 2 if len(opts) <= 4 else (3 if len(opts) <= 8 else 4)
                idx = 0 if mode == 0 else deltas.get(w)
                st = len(out)
                out.extend(chr(0x30A0 + b) for b in opts[idx])
                if mode == 2:
                    op = deltas.get(3)
                    if op == 1: out[st] = V1[out[st]]
                    elif op == 5: out[st] = V5[out[st]]
                    elif op in (2, 3, 4):
                        out.pop()
                        mk = {2: "ッ", 3: "ン", 4: "イ"}[op]
                        nxt = literal(word[i + 1]) if i + 1 < len(word) else None
                        if nxt != mk: out.append(mk)
        return bytes(ord(c) - 0x30A0 for c in out)

    all_entries = []
    rec_i = 0; ext_i = 0; pos = exc_pos
    for i in range(n):
        if not is_term[i]: continue
        w = []; cur = i
        while cur != 0: w.append(alphabet[sym_of[cur]]); cur = parents[cur]
        w.reverse(); surf = "".join(w)
        recs = []
        while True:
            h = heads[rec_i]; mode = h >> 6; acc = h & 7
            if acc == 7: acc += extras[ext_i]; ext_i += 1
            rd = read_kana() if mode == 3 else restore(w, mode)
            cost = costs_bits.get(4)
            join = (h >> 3) & 3
            ctx = ctx_bytes[rec_i]
            recs.append((rd, acc, join, cost, ctx))
            rec_i += 1
            if (h & 32) == 0: break
        all_entries.append((surf, recs))
    assert rec_i == count
    return d[:16], all_entries, bases, conn_bytes


def pack_lexicon_section(
    dict_path: Path,
    words_tsv_path: Path | None,
    max_lexicon_bytes: int,
    full_dict: bool = False,
) -> tuple[bytes, dict]:
    dict_hdr16, all_entries, bases, conn_bytes = decode_lyx1(dict_path)
    en_keep = set()
    if words_tsv_path and words_tsv_path.exists():
        for line in words_tsv_path.read_text(encoding="utf-8").splitlines()[1:]:
            if "\t" in line:
                en_keep.add(line.split("\t", 1)[0].strip().lower())
    # Keep key tech/acronym entries with natural Japanese readings & trained accents.
    # (battery/stopwatch fall through to msw_en_words for バッテリー/ストップウォッチ;
    #  OTA/NG fall through to letter-by-letter オーティーエー/エヌジー instead of オータ/エング.)
    en_core = {
        "wifi", "github", "bluetooth", "muse", "iphone",
        "python", "rust", "google", "push", "pull", "json", "yaml",
        "wasm", "claude", "gemini", "openai", "macos", "linux", "android",
        "ai", "api", "usb", "cpu", "gpu", "ram", "rom", "led", "lcd", "gps",
        "pdf", "url", "sdk", "ble", "tts", "asr", "pcm", "wav",
        "ok", "pc", "tv", "os", "id", "ip", "ui", "ux",
        "thank you", "hello", "sorry", "please", "timer", "weather", "update",
    }
    en_keep.update(en_core)

    if full_dict:
        return build_louds_blob(dict_hdr16, all_entries, bases, conn_bytes)

    def is_hira(s: str) -> bool:
        return all(0x3041 <= ord(c) <= 0x3096 for c in s)
    def has_kanji(s: str) -> bool:
        return any(0x3400 <= ord(c) <= 0x9FFF for c in s)
    def has_hira(s: str) -> bool:
        return any(0x3041 <= ord(c) <= 0x3096 for c in s)

    # Unified priority ranking -> binary-search maximum count that fits max_lexicon_bytes!
    # (General English words are now covered by msw_en_words in .rodata, so only keep en_core here.)
    ranked = []  # (tier, subkey, surface, recs)
    for s, recs in all_entries:
        if s.isascii():
            sl = s.lower()
            if sl in en_core:
                ranked.append((1, len(s), s, recs))
        else:
            mc = min(r[3] for r in recs)
            okuri = has_kanji(s) and has_hira(s)
            if mc <= 5:
                ranked.append((0, mc * 10 + len(s), s, recs))
            elif len(s) == 1 and mc <= 9:
                ranked.append((1, mc, s, recs))
            elif is_hira(s) and len(s) <= 5 and mc <= 9:
                ranked.append((2, mc * 10 + len(s), s, recs))
            elif okuri and mc == 6:
                ranked.append((3, len(s), s, recs))
            elif mc == 6:
                ranked.append((4, len(s), s, recs))
            elif okuri and mc == 7:
                ranked.append((5, len(s), s, recs))
            elif mc == 7:
                ranked.append((6, len(s), s, recs))
            elif len(s) == 1:
                ranked.append((7, mc, s, recs))
            elif okuri and mc == 8:
                ranked.append((8, len(s), s, recs))
            elif mc == 8:
                ranked.append((9, len(s), s, recs))

    ranked.sort(key=lambda t: (t[0], t[1], t[2]))
    pairs = [(s, recs) for _, _, s, recs in ranked]

    lo, hi = 1, len(pairs)
    best_blob = None
    best_stats = None
    while lo <= hi:
        mid = (lo + hi) // 2
        blob, stats = build_louds_blob(dict_hdr16, pairs[:mid], bases, conn_bytes)
        if len(blob) <= max_lexicon_bytes:
            best_blob, best_stats = blob, stats
            lo = mid + 1
        else:
            hi = mid - 1
    assert best_blob is not None, "Could not fit lexicon in budget!"
    return best_blob, best_stats


def build_louds_blob(dict_hdr16: bytes, entries, bases, conn_bytes: bytes) -> tuple[bytes, dict]:
    # Build alphabet sorted by Unicode codepoint
    syms = sorted({ord(c) for s, _ in entries for c in s})
    sym_to_id = {cp: i for i, cp in enumerate(syms)}
    n_syms = len(syms)
    assert n_syms < 65535

    # Build trie (dict of sym_id -> child_node_idx)
    children: list[dict[int, int]] = [{}]
    term_recs: list[tuple[str, list] | None] = [None]
    for s, recs in entries:
        node = 0
        for ch in s:
            cid = sym_to_id[ord(ch)]
            nxt = children[node].get(cid)
            if nxt is None:
                nxt = len(children)
                children[node][cid] = nxt
                children.append({})
                term_recs.append(None)
            node = nxt
        term_recs[node] = (s, recs)

    def literal_kana_id(c: str) -> int | None:
        o = ord(c)
        if 0x3041 <= o <= 0x3096:
            return o + 96 - 0x30A0
        if 0x30A1 <= o <= 0x30FA or o == 0x30FC:
            return o - 0x30A0
        if c == "・":
            return -1
        return None

    def base_restore_bytes(word: str) -> bytes | None:
        out_b = bytearray()
        prev_c = None
        for ch in word:
            ch = prev_c if (ch == "々" and prev_c is not None) else ch
            prev_c = ch
            lit = literal_kana_id(ch)
            if lit is not None:
                if lit >= 0:
                    out_b.append(lit)
            else:
                opts = bases.get(ch)
                if not opts:
                    return None
                out_b.extend(opts[0])
        return bytes(out_b)

    bfs_order = [0]
    bfs_sym = [0]
    q = deque([0])
    louds_bits = bytearray()
    louds_bit_len = 0
    def push_bit(buf, bit_len, b):
        byte_i = bit_len >> 3
        if byte_i >= len(buf): buf.append(0)
        if b: buf[byte_i] |= 1 << (bit_len & 7)
        return bit_len + 1

    term_bits = bytearray()
    term_bit_len = 0
    term_block_offs: list[int] = []  # 1 uint32 per 8 terminals
    payload = bytearray()
    n_recs = 0
    n_terms = 0
    root_child = [0] * n_syms

    bfs_idx = 0
    while q:
        u = q.popleft()
        ch_map = children[u]
        for sym_id in sorted(ch_map.keys()):
            v = ch_map[sym_id]
            child_bfs = len(bfs_order)
            bfs_order.append(v)
            bfs_sym.append(sym_id)
            if bfs_idx == 0:
                root_child[sym_id] = child_bfs
            q.append(v)
            louds_bit_len = push_bit(louds_bits, louds_bit_len, 1)
        louds_bit_len = push_bit(louds_bits, louds_bit_len, 0)

        item = term_recs[u]
        if item is not None:
            surf, recs = item
            term_bit_len = push_bit(term_bits, term_bit_len, 1)
            if (n_terms & 7) == 0:
                term_block_offs.append(len(payload))
            n_terms += 1

            br = base_restore_bytes(surf)
            lit_suf = []
            for ch in reversed(surf):
                lit = literal_kana_id(ch)
                if lit is not None and lit >= 0:
                    lit_suf.append(lit)
                else:
                    break
            lit_suf.reverse()

            prev_rd = None
            for ri, (rd, acc, join, cost, ctx) in enumerate(recs):
                more = 1 if (ri + 1 < len(recs)) else 0
                assert 0 <= acc <= 31 and 0 <= join <= 3 and 0 <= cost <= 15
                b0 = (acc & 31) | ((join & 3) << 5) | (more << 7)
                b2 = ctx & 255
                if br is not None and rd == br:
                    b1 = (cost & 15) | (1 << 4)  # mode=1: RESTORE_BASE (0 reading bytes)
                    payload.extend((b0, b1, b2))
                elif prev_rd is not None and rd == prev_rd:
                    b1 = (cost & 15) | (2 << 4)  # mode=2: SAME_PREV (0 reading bytes)
                    payload.extend((b0, b1, b2))
                else:
                    trim = 0
                    max_k = min(3, len(lit_suf), len(rd) - 1)
                    for k in range(1, max_k + 1):
                        if rd[-k:] == bytes(lit_suf[-k:]):
                            trim = k
                    b1 = (cost & 15) | (trim << 6)  # mode=0: raw + trailing literal kana trim (0..3)
                    payload.extend((b0, b1, b2))
                    rb = bytearray(rd[:len(rd) - trim])
                    rb[-1] |= 0x80
                    payload.extend(rb)
                prev_rd = rd
                n_recs += 1
        else:
            term_bit_len = push_bit(term_bits, term_bit_len, 0)
        bfs_idx += 1

    n_nodes = len(bfs_order)
    assert louds_bit_len == 2 * n_nodes - 1
    assert term_bit_len == n_nodes

    # Pad bitvectors to uint64 boundary
    while len(louds_bits) % 8: louds_bits.append(0)
    while len(term_bits) % 8: term_bits.append(0)

    # Build select0 directory for louds_bits: every 64 zeros -> store bit position of zero #(k*64)
    # Wait: even simpler AND faster for O(1) select0: store `zeros_before_word[w]` (uint32) every 4 uint64 words (256 bits) -> binary search or direct!
    # Better: store `select0_pos[k]` = exact bit index of the (k*64)-th zero!
    # Look how fast that is: `select0(z)` jumps straight to `bit = select0_pos[z >> 6]`, then scans at most 64 zeros (usually 1-2 uint64 words!!)! ZERO binary search!
    select0_dir = []
    z_cnt = 0
    for byte_i, b in enumerate(louds_bits):
        for bit_i in range(8):
            pos_b = byte_i * 8 + bit_i
            if pos_b >= louds_bit_len:
                break
            if ((b >> bit_i) & 1) == 0:
                if (z_cnt & 63) == 0:
                    select0_dir.append(pos_b)
                z_cnt += 1
    assert z_cnt == n_nodes

    # Build rank1 directory for term_bits: every 64 bits (1 uint64 word) -> uint32 cumulative popcount before word w!
    term_rank_dir = []
    ones = 0
    n_term_words = len(term_bits) // 8
    for w in range(n_term_words):
        term_rank_dir.append(ones)
        word = struct.unpack_from("<Q", term_bits, w * 8)[0]
        ones += word.bit_count()
    assert ones == n_terms

    # Pack bases (sorted by cp: uint32 cp[], uint32 off[] -> 1-byte kana with |0x80)
    bases_sorted = sorted((ord(ch), row[0]) for ch, row in bases.items())
    bases_cp = [cp for cp, _ in bases_sorted]
    bases_off = []
    bases_pool = bytearray()
    for _, rd in bases_sorted:
        bases_off.append(len(bases_pool))
        rb = bytearray(rd)
        rb[-1] |= 0x80
        bases_pool.extend(rb)

    # Assemble flash-mmap Lexicon section
    def align4(b: bytearray):
        while len(b) % 4: b.append(0)
    def align8(b: bytearray):
        while len(b) % 8: b.append(0)

    hdr_sz = 16 + 24 * 4  # 16B orig dict_hdr + 24 uint32s = 112 B
    blob = bytearray(hdr_sz)
    blob[:16] = dict_hdr16

    def put_bytes(data: bytes, align=4):
        while len(blob) % align: blob.append(0)
        off = len(blob)
        blob.extend(data)
        return off

    alpha_off = put_bytes(struct.pack(f"<{n_syms}I", *syms), 4)
    root_off  = put_bytes(struct.pack(f"<{n_syms}I", *root_child), 4)
    louds_off = put_bytes(bytes(louds_bits), 8)
    sel0_off  = put_bytes(struct.pack(f"<{len(select0_dir)}I", *select0_dir), 4)
    term_off  = put_bytes(bytes(term_bits), 8)
    rank_off  = put_bytes(struct.pack(f"<{len(term_rank_dir)}I", *term_rank_dir), 4)
    sym_off   = put_bytes(struct.pack(f"<{n_nodes}H", *bfs_sym), 4)
    poff_off  = put_bytes(struct.pack(f"<{len(term_block_offs)}I", *term_block_offs), 4)
    pay_off   = put_bytes(bytes(payload), 4)
    conn_off  = put_bytes(conn_bytes, 4)
    bcp_off   = put_bytes(struct.pack(f"<{len(bases_cp)}I", *bases_cp), 4)
    boff_off  = put_bytes(struct.pack(f"<{len(bases_off)}I", *bases_off), 4)
    bpool_off = put_bytes(bytes(bases_pool), 4)
    while len(blob) % 16: blob.append(0)

    struct.pack_into(
        "<24I", blob, 16,
        n_nodes, n_terms, n_recs, n_syms, len(bases_sorted),
        len(louds_bits) // 8, len(select0_dir), len(term_bits) // 8, len(payload),
        alpha_off, root_off, louds_off, sel0_off, term_off, rank_off,
        sym_off, poff_off, pay_off, conn_off, bcp_off, boff_off, bpool_off,
        1, 0  # h[22]=1: compressed payload (base/prev/trim) + block-8 uint32 offsets
    )
    stats = {
        "nodes": n_nodes, "surfaces": n_terms, "records": n_recs,
        "symbols": n_syms, "bases": len(bases_sorted), "bytes": len(blob),
    }
    return bytes(blob), stats


# ---------------------------------------------------------------------------
# 5. Main: Assemble LXB1 container
# ---------------------------------------------------------------------------
def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--dict", type=Path, required=True, help="dictionary.lyx")
    ap.add_argument("--model", type=Path, required=True, help="lexibit-yomi-fast.lbq")
    ap.add_argument("--runtime-data", type=Path, required=True, help="lexibit-yomi/runtime/data dir")
    ap.add_argument("--words-tsv", type=Path, default=None, help="optional chibi-yomi words.tsv for EN filter")
    ap.add_argument("--max-total", type=int, default=0x1B0000, help="Max LXB1 bytes (default 1,769,472 = 1728 KiB)")
    ap.add_argument("--full-dict", action="store_true", help="Do not prune lexicon (for host parity testing)")
    ap.add_argument("-o", "--out", type=Path, required=True, help="Output LXB1 binary path")
    args = ap.parse_args()

    print("1/4 Unpacking and pre-factoring LBQ weights...")
    lbq_raw = unpack_lbq(args.model.read_bytes())
    weights_sec, (d, layers, rank, pitch_counts, arch), n_tensors = pack_weights_section(lbq_raw)
    print(f"    LBQ arch={arch} d={d} L={layers} rank={rank} pitch={pitch_counts}: {n_tensors} tensors, {len(weights_sec):,} B ({len(weights_sec)/1024:.1f} KiB)")

    print("2/4 Packing static tables (vocab, slash, reading)...")
    vocab_sec = pack_vocab_section(args.runtime_data / "vocab.xz")
    slash_raw = lzma.decompress((args.runtime_data / "slash.xz").read_bytes())
    slash_sec = slash_raw + b"\x00" * ((16 - len(slash_raw) % 16) % 16)
    reading_raw = (args.runtime_data / "reading.bin").read_bytes()
    reading_sec = reading_raw + b"\x00" * ((16 - len(reading_raw) % 16) % 16)
    print(f"    vocab={len(vocab_sec):,} B, slash={len(slash_sec):,} B ({len(slash_raw)//8} rows), reading={len(reading_sec):,} B")

    fixed_used = 128 + len(weights_sec) + len(vocab_sec) + len(slash_sec) + len(reading_sec)
    max_lex = args.max_total - fixed_used
    print(f"3/4 Packing flash-mmap LOUDS lexicon (budget={max_lex:,} B = {max_lex/1024:.1f} KiB)...")
    lex_sec, lstats = pack_lexicon_section(args.dict, args.words_tsv, max_lex, full_dict=args.full_dict)
    print(f"    lexicon: {lstats['surfaces']:,} surfaces, {lstats['records']:,} records, {lstats['nodes']:,} nodes, {lstats['bytes']:,} B ({lstats['bytes']/1024:.1f} KiB)")

    print("4/4 Writing LXB1 container...")
    out = bytearray(128)
    def append_sec(sec: bytes) -> tuple[int, int]:
        assert len(out) % 16 == 0
        off = len(out)
        out.extend(sec)
        while len(out) % 16: out.append(0)
        return off, len(sec)

    lbq_off, lbq_len = append_sec(weights_sec)
    voc_off, voc_len = append_sec(vocab_sec)
    sla_off, sla_len = append_sec(slash_sec)
    rdg_off, rdg_len = append_sec(reading_sec)
    lex_off, lex_len = append_sec(lex_sec)

    total = len(out)
    crc = zlib.crc32(out[128:]) & 0xFFFFFFFF
    struct.pack_into(
        "<4s3I 10I 6H 2I", out, 0,
        b"LXB1", 1, total, crc,
        lbq_off, lbq_len, voc_off, voc_len, sla_off, len(slash_raw),
        rdg_off, len(reading_raw), lex_off, lex_len,
        d, layers, rank, arch, pitch_counts[0], pitch_counts[1],
        n_tensors, 0
    )
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(out)
    print(f"DONE -> {args.out}: {total:,} B ({total/1024:.1f} KiB / {args.max_total/1024:.1f} KiB limit), CRC32={crc:#010x}")


if __name__ == "__main__":
    main()
