"""Shared readers for the Compendium prototype: PSARC, IGHW text tables, textures (DXT/ARGB -> PNG), SWF tags."""
import hashlib
import json
import os
import struct
import zlib
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent


def be32(b, o):
    return struct.unpack_from(">I", b, o)[0]


# ------------------------------------------------------------------------------------------------ PSARC

class Psarc:
    """PSAR v1.x (zlib). TOC entry: md5[16], u32 first block, u40 size, u40 offset. Entry 0 = file name list."""

    def __init__(self, path):
        self.path = str(path)
        self.f = open(self.path, "rb")
        h = self.f.read(32)
        assert h[:4] == b"PSAR", path
        self.comp = h[8:12]
        toc_len, self.esize, self.n, self.bsize, self.flags = struct.unpack(">5I", h[12:32])
        toc = h + self.f.read(toc_len - 32)
        self.entries = []
        o = 32
        for i in range(self.n):
            e = toc[o:o + self.esize]
            blk = be32(e, 16)
            size = int.from_bytes(e[20:25], "big")
            off = int.from_bytes(e[25:30], "big")
            self.entries.append((blk, size, off))
            o += self.esize
        nb = 2 if self.bsize <= 0x10000 else (3 if self.bsize <= 0x1000000 else 4)
        zs = toc[o:toc_len]
        self.zsizes = [int.from_bytes(zs[i:i + nb], "big") for i in range(0, len(zs) - nb + 1, nb)]
        names = self._read(0).decode("utf-8", "replace").replace("\r", "").split("\n")
        self.names = {}
        for i, nm in enumerate(names):
            if nm:
                self.names[nm.lstrip("/").lower()] = i + 1

    def _read(self, idx):
        blk, size, off = self.entries[idx]
        out = bytearray()
        self.f.seek(off)
        while len(out) < size:
            zs = self.zsizes[blk] if blk < len(self.zsizes) else 0
            want = min(self.bsize, size - len(out))
            if zs == 0:
                zs = self.bsize
            data = self.f.read(zs)
            if zs == want and not (data[:2] in (b"\x78\xda", b"\x78\x9c", b"\x78\x01", b"\x78\x5e") and zs < self.bsize):
                out += data
            else:
                try:
                    out += zlib.decompress(data)
                except zlib.error:
                    out += data
            blk += 1
        return bytes(out[:size])

    def list(self):
        return list(self.names.keys())

    def read(self, name):
        i = self.names.get(name.lstrip("/").lower())
        return None if i is None else self._read(i)


# ------------------------------------------------------------------------------------------------ IGHW

def ighw_sections(b):
    """{id: (offset, count_or_size, flags)} from the IGHW section table at 0x20 (16-byte entries)."""
    if b[:4] != b"IGHW":
        return {}
    n = be32(b, 8)
    out = {}
    for i in range(n):
        sid, off, cnt, size = struct.unpack_from(">4I", b, 0x20 + i * 16)
        out.setdefault(sid, []).append((off, cnt, size))
    return out


def cstr(b, o):
    e = b.find(b"\0", o)
    return b[o:e].decode("utf-8", "replace")


def text_table(b):
    """IGHW text table -> (ordered list of (key, string) in key order, dict key->string).
    R1: header at 0x50 {u32 0, u32 hash-list off, u32 entry off, u32 blob off, u32 n_hash, u32 n_entry};
    entries 8 bytes {u32 key, u32 string offset}. R2/R3: entries 12 bytes {u32 key, u32 tag-name offset or ~0,
    u32 string offset}."""
    hoff, eoff, soff, nh, ne = struct.unpack_from(">5I", b, 0x54)
    esz = (soff - eoff) // ne if ne else 8
    # the section table gives the exact size
    secs = []
    for i in range(be32(b, 8)):
        sid, off, size, _ = struct.unpack_from(">4I", b, 0x20 + i * 16)
        secs.append((off, size))
    for off, size in secs:
        if off == eoff:
            esz = size // ne
    items = []
    for i in range(ne):
        o = eoff + i * esz
        key = be32(b, o)
        so = be32(b, o + esz - 4)
        tag = None
        if esz >= 12:
            to = be32(b, o + 4)
            if to != 0xFFFFFFFF and to < len(b):
                tag = cstr(b, to)
        items.append((key, cstr(b, so) if so < len(b) else "", tag, so))
    return items


# ------------------------------------------------------------------------------------------------ textures

GCM_B8, GCM_A1R5G5B5, GCM_A4R4G4B4, GCM_R5G6B5, GCM_A8R8G8B8 = 0x81, 0x82, 0x83, 0x84, 0x85
GCM_DXT1, GCM_DXT23, GCM_DXT45 = 0x86, 0x87, 0x88
GCM_LN = 0x20


def _565(c):
    c = c.astype(np.uint32)
    r, g, b = (c >> 11) & 31, (c >> 5) & 63, c & 31
    return np.stack([(r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)], -1).astype(np.int32)


def decode_dxt(data, w, h, fmt, row_blocks=None):
    """DXT1/3/5 level 0 -> (h, w, 4) uint8. row_blocks: blocks per row in memory (pitch), default ceil(w/4)."""
    bw, bh = (w + 3) // 4, (h + 3) // 4
    rb = row_blocks or bw
    bs = 8 if fmt == "DXT1" else 16
    need = rb * bh * bs
    data = bytes(data[:need]).ljust(need, b"\0")
    blk = np.frombuffer(data, np.uint8).reshape(bh, rb, bs)[:, :bw].reshape(-1, bs)
    col = blk[:, bs - 8:]
    # PS3 DXT colour words are little-endian like on PC
    c0 = col[:, 0:2].copy().view("<u2")[:, 0]
    c1 = col[:, 2:4].copy().view("<u2")[:, 0]
    idx = col[:, 4:8].copy().view("<u4")[:, 0]
    four = (c0 > c1) | (fmt != "DXT1")
    p0, p1 = _565(c0), _565(c1)
    p2 = np.where(four[:, None], (2 * p0 + p1 + 1) // 3, (p0 + p1) // 2)
    p3 = np.where(four[:, None], (p0 + 2 * p1 + 1) // 3, 0)
    pal = np.stack([p0, p1, p2, p3], 1)
    sel = (idx[:, None] >> (2 * np.arange(16, dtype=np.uint32))) & 3
    rgb = np.take_along_axis(pal, sel[:, :, None].astype(np.int64), 1)
    if fmt == "DXT1":
        a = np.where((~four[:, None]) & (sel == 3), 0, 255)
    elif fmt == "DXT3":
        bits = blk[:, 0:8].copy().view("<u8")[:, 0]
        a = ((bits[:, None] >> (4 * np.arange(16, dtype=np.uint64))) & 15).astype(np.int32) * 17
    else:
        a0, a1 = blk[:, 0].astype(np.int32), blk[:, 1].astype(np.int32)
        bits = np.zeros(len(blk), np.uint64)
        for i in range(6):
            bits |= blk[:, 2 + i].astype(np.uint64) << np.uint64(8 * i)
        ai = ((bits[:, None] >> (3 * np.arange(16, dtype=np.uint64))) & 7).astype(np.int32)
        eight = (a0 > a1)[:, None]
        k = np.arange(8)
        pal8 = np.where(k == 0, a0[:, None], np.where(k == 1, a1[:, None], ((8 - k) * a0[:, None] + (k - 1) * a1[:, None] + 3) // 7))
        pal6 = np.where(k == 0, a0[:, None], np.where(k == 1, a1[:, None], np.where(k == 6, 0, np.where(k == 7, 255,
                        ((6 - k) * a0[:, None] + (k - 1) * a1[:, None] + 2) // 5))))
        a = np.take_along_axis(np.where(eight, pal8, pal6), ai, 1)
    px = np.concatenate([rgb, a[:, :, None]], 2).astype(np.uint8)
    img = px.reshape(bh, bw, 4, 4, 4).transpose(0, 2, 1, 3, 4).reshape(bh * 4, bw * 4, 4)
    return np.ascontiguousarray(img[:h, :w])


def _morton(x, y):
    """Interleave x (even bits) and y (odd bits)."""
    def spread(v):
        v = v.astype(np.uint64)
        out = np.zeros_like(v)
        for i in range(16):
            out |= ((v >> np.uint64(i)) & np.uint64(1)) << np.uint64(2 * i)
        return out
    return spread(x) | (spread(y) << np.uint64(1))


def _swizzle_index(w, h):
    """RSX swizzle: Morton order inside the power-of-two rectangle, x bit first; extra bits of the longer side on top."""
    lw = max(0, (w - 1).bit_length())
    lh = max(0, (h - 1).bit_length())
    W, H = 1 << lw, 1 << lh
    ys, xs = np.mgrid[0:h, 0:w]
    xs = xs.astype(np.uint64)
    ys = ys.astype(np.uint64)
    m = min(lw, lh)
    mask = np.uint64((1 << m) - 1)
    low = _morton(xs & mask, ys & mask)
    if lw > lh:
        hi = (xs >> np.uint64(m)) << np.uint64(2 * m)
    else:
        hi = (ys >> np.uint64(m)) << np.uint64(2 * m)
    return (low | hi).astype(np.int64), W * H


def decode_argb(data, w, h, swizzled, pitch=0):
    """A8R8G8B8 (bytes A,R,G,B) -> RGBA."""
    if swizzled:
        idx, n = _swizzle_index(w, h)
        raw = np.frombuffer(bytes(data[:n * 4]).ljust(n * 4, b"\0"), np.uint8).reshape(-1, 4)
        px = raw[idx.reshape(-1)].reshape(h, w, 4)
    else:
        rowb = pitch or w * 4
        need = rowb * h
        raw = np.frombuffer(bytes(data[:need]).ljust(need, b"\0"), np.uint8).reshape(h, rowb)[:, :w * 4]
        px = raw.reshape(h, w, 4)
    return np.ascontiguousarray(px[:, :, [1, 2, 3, 0]])


def decode_tex(data, w, h, gcm, pitch=0):
    base = gcm & ~0x60
    ln = bool(gcm & GCM_LN)
    if base in (GCM_DXT1, GCM_DXT23, GCM_DXT45):
        fmt = {GCM_DXT1: "DXT1", GCM_DXT23: "DXT3", GCM_DXT45: "DXT5"}[base]
        bs = 8 if fmt == "DXT1" else 16
        rb = (pitch // bs) if (ln and pitch) else None
        if rb is not None and rb < (w + 3) // 4:
            rb = None
        return decode_dxt(data, w, h, fmt, rb)
    if base == GCM_A8R8G8B8:
        return decode_argb(data, w, h, not ln, pitch if ln else 0)
    if base == GCM_B8:
        n = w * h
        g = np.frombuffer(bytes(data[:n]).ljust(n, b"\0"), np.uint8).reshape(h, w)
        return np.stack([g, g, g, np.full_like(g, 255)], -1)
    return None


def fmt_name(gcm):
    return {GCM_DXT1: "DXT1", GCM_DXT23: "DXT3", GCM_DXT45: "DXT5", GCM_A8R8G8B8: "A8R8G8B8", GCM_B8: "B8"}.get(gcm & ~0x60, "0x%02x" % gcm)


def parse_tex_records(header, sec_id):
    """IGHW texture header: section sec_id of 0x20-byte records -> list of dicts."""
    secs = ighw_sections(header)
    if sec_id not in secs:
        return []
    off, cnt, size = secs[sec_id][0]
    n = cnt & 0xFFFFFF
    out = []
    for i in range(n):
        r = header[off + i * 0x20: off + i * 0x20 + 0x20]
        if len(r) < 0x20:
            break
        o, fmt, addr, c0, remap, filt, rect, c3 = struct.unpack(">8I", r)
        out.append({"offset": o, "gcm": (fmt >> 8) & 0xFF, "mips": fmt >> 16, "dim": (fmt >> 4) & 0xF,
                    "cube": bool(fmt & 4), "w": rect >> 16, "h": rect & 0xFFFF, "pitch": c3 & 0xFFFFF})
    return out


def save_png(rgba, path):
    from PIL import Image
    Path(path).parent.mkdir(parents=True, exist_ok=True)
    Image.fromarray(rgba, "RGBA").save(path)


# ------------------------------------------------------------------------------------------------ SWF

def swf_body(f):
    if f[:3] in (b"CWS", b"CFX"):
        return f[:8] + zlib.decompress(f[8:])
    return f


def swf_tags(f):
    """yield (tag, payload) of a SWF / GFX file."""
    d = swf_body(f)
    nb = d[8] >> 3
    o = 8 + (5 + 4 * nb + 7) // 8 + 4
    while o + 2 <= len(d):
        h = d[o] | (d[o + 1] << 8)
        o += 2
        tag, ln = h >> 6, h & 63
        if ln == 63:
            ln = struct.unpack_from("<I", d, o)[0]
            o += 4
        yield tag, d[o:o + ln]
        if tag == 0:
            break
        o += ln


def write_json(path, obj):
    Path(path).parent.mkdir(parents=True, exist_ok=True)
    with open(path, "w", encoding="utf-8") as fh:
        json.dump(obj, fh, ensure_ascii=False, indent=1)


# ------------------------------------------------------------------------------------------------ R2/R3 tag names

def djb2x(s):
    h = 5381
    for c in s.encode():
        h = ((h * 33) ^ c) & 0xFFFFFFFF
    return h


def tag_table(eboot, n, probe_tag="LOBBY_OPTION_NEWGAME"):
    """Table layout: {u16 start, u16 count}[256] buckets (by hash>>24) ... u32 hash[n] at +4n, u16 id[n] at +8n.
    Hashes are grouped by top byte. Locate via a known tag's hash; return ({hash: id}, offset of hash array)."""
    probe = struct.pack(">I", djb2x(probe_tag))
    p = eboot.find(probe)
    while p >= 0:
        if p % 4 == 0:
            s = p
            while s >= 4 and eboot[s - 4] <= eboot[s] and eboot[s - 4:s] != b"\0\0\0\0":
                s -= 4
            if s + 6 * n <= len(eboot):
                H = struct.unpack_from(">%dI" % n, eboot, s)
                V = struct.unpack_from(">%dH" % n, eboot, s + 4 * n)
                nz = [h for h in H if h]
                if all((nz[i] >> 24) <= (nz[i + 1] >> 24) for i in range(len(nz) - 1)) and max(V) < n:
                    return dict(zip(H, V)), s
        p = eboot.find(probe, p + 1)
    raise RuntimeError("tag hash table not found in EBOOT")
