"""Запись PSD со слоями (RGB 8 бит, сжатие RLE)."""
from __future__ import annotations

import struct

import numpy as np


def _packbits_rows(plane: np.ndarray) -> tuple[list[int], bytes]:
    """Сжать плоскость построчно (PackBits) сразу целыми полосами строк — без цикла по пикселям.
    Результат байт в байт такой же, как у _packbits_rows_slow."""
    h, w = plane.shape
    counts: list[int] = []
    chunks: list[bytes] = []
    band = max(1, 2_000_000 // max(1, w))          # полосами, чтобы не съедать много памяти
    for y0 in range(0, h, band):
        c, d = _packbits_band(np.ascontiguousarray(plane[y0:y0 + band]))
        counts += c
        chunks.append(d)
    return counts, b"".join(chunks)


def _packbits_band(plane: np.ndarray) -> tuple[list[int], bytes]:
    h, w = plane.shape
    flat = plane.ravel()
    n = flat.size
    # серии одинаковых байтов; новая строка всегда начинает новую серию
    brk = np.empty(n, bool)
    brk[0] = True
    np.not_equal(flat[1:], flat[:-1], out=brk[1:])
    brk[::w] = True
    starts = np.flatnonzero(brk)
    lens = np.diff(np.append(starts, n))
    long = lens >= 4
    rowstart = (starts % w) == 0
    # группы: длинная серия — отдельно; короткие подряд в одной строке — один «литерал»
    newg = long.copy()
    newg[1:] |= long[:-1]
    newg |= rowstart
    gid = np.cumsum(newg) - 1
    gstart = starts[newg]
    glen = np.bincount(gid, weights=lens).astype(np.int64)
    glong = long[newg]
    # куски не длиннее 128
    nch = (glen + 127) // 128
    g = np.repeat(np.arange(gstart.size), nch)
    j = np.arange(g.size) - np.repeat(np.cumsum(nch) - nch, nch)
    cstart = gstart[g] + 128 * j
    clen = np.minimum(128, glen[g] - 128 * j)
    clong = glong[g]
    crow = cstart // w
    size = np.where(clong, 2, 1 + clen)
    off = np.cumsum(size) - size
    out = np.empty(int(size.sum()), np.uint8)
    head = np.where(clong, np.where(clen >= 2, 257 - clen, 0), clen - 1)
    out[off] = head.astype(np.uint8)
    out[off[clong] + 1] = flat[cstart[clong]]
    lit = ~clong
    lo, ls, ll = off[lit], cstart[lit], clen[lit]
    if ll.size:
        r = np.repeat(np.arange(ll.size), ll)
        k = np.arange(r.size) - np.repeat(np.cumsum(ll) - ll, ll)
        out[lo[r] + 1 + k] = flat[ls[r] + k]
    counts = np.bincount(crow, weights=size, minlength=h).astype(np.int64)
    return counts.tolist(), out.tobytes()


def _packbits_rows_slow(plane: np.ndarray) -> tuple[list[int], bytes]:
    """Прежний построчный вариант — оставлен для сверки."""
    h, w = plane.shape
    counts: list[int] = []
    chunks: list[bytes] = []
    for y in range(h):
        row = plane[y]
        change = np.flatnonzero(row[1:] != row[:-1]) + 1
        starts = np.concatenate(([0], change))
        lens = np.diff(np.concatenate((starts, [w])))
        long_idx = np.flatnonzero(lens >= 4)
        rb = row.tobytes()
        parts: list[bytes] = []
        pos = 0

        def literal(a: int, b: int) -> None:
            while a < b:
                n = min(128, b - a)
                parts.append(bytes((n - 1,)))
                parts.append(rb[a:a + n])
                a += n

        for i in long_idx:
            s, n = int(starts[i]), int(lens[i])
            if s > pos:
                literal(pos, s)
            v = rb[s:s + 1]
            while n > 0:
                k = min(128, n)
                if k == 1:
                    parts.append(b"\x00" + v)
                else:
                    parts.append(bytes((257 - k,)) + v)
                n -= k
            pos = s + int(lens[i])
        if pos < w:
            literal(pos, w)
        data = b"".join(parts)
        counts.append(len(data))
        chunks.append(data)
    return counts, b"".join(chunks)


def _channel(plane: np.ndarray) -> bytes:
    counts, data = _packbits_rows(np.ascontiguousarray(plane))
    return struct.pack(">H", 1) + struct.pack(f">{len(counts)}H", *counts) + data


def _pascal(name: bytes, pad: int) -> bytes:
    name = name[:255]
    b = bytes((len(name),)) + name
    while len(b) % pad:
        b += b"\x00"
    return b


# режимы наложения слоя, как их называет фотошоп
BLEND_KEYS = {"normal": b"norm", "multiply": b"mul ", "screen": b"scrn", "overlay": b"over", "softlight": b"sLit"}


def write_psd(path: str, width: int, height: int, layers: list[dict], composite: np.ndarray) -> None:
    """layers: снизу вверх; каждый {name, image (HxWx3|4 uint8), left, top, visible}."""
    recs = []
    chans = []
    for k, L in enumerate(layers):
        img = L["image"]
        if img.shape[2] == 3:
            img = np.dstack([img, np.full(img.shape[:2], 255, np.uint8)])
        left, top = int(L.get("left", 0)), int(L.get("top", 0))
        # обрезать по холсту
        x0, y0 = max(0, -left), max(0, -top)
        x1 = min(img.shape[1], width - left)
        y1 = min(img.shape[0], height - top)
        if x1 <= x0 or y1 <= y0:
            img = np.zeros((1, 1, 4), np.uint8)
            left = top = 0
        else:
            img = img[y0:y1, x0:x1]
            left, top = left + x0, top + y0
        h, w = img.shape[:2]
        cdata = [_channel(img[:, :, 3]), _channel(img[:, :, 0]), _channel(img[:, :, 1]), _channel(img[:, :, 2])]
        name = L.get("name", f"Layer {k}")
        ascii_name = name.encode("ascii", "replace") or b"Layer"
        uni = name.encode("utf-16-be")
        luni = struct.pack(">I", len(name)) + uni
        if len(luni) % 2:
            luni += b"\x00"
        extra = struct.pack(">I", 0) + struct.pack(">I", 0) + _pascal(ascii_name, 4)
        extra += b"8BIM" + b"luni" + struct.pack(">I", len(luni)) + luni
        flags = 0 if L.get("visible", True) else 2
        rec = struct.pack(">iiii", top, left, top + h, left + w) + struct.pack(">H", 4)
        for cid, cd in zip((-1, 0, 1, 2), cdata):
            rec += struct.pack(">hI", cid, len(cd))
        mode = BLEND_KEYS.get(L.get("blend") or "normal", b"norm")
        rec += b"8BIM" + mode + bytes((255, 0, flags, 0)) + struct.pack(">I", len(extra)) + extra
        recs.append(rec)
        chans.append(b"".join(cdata))
    layer_info = struct.pack(">h", len(layers)) + b"".join(recs) + b"".join(chans)
    if len(layer_info) % 2:
        layer_info += b"\x00"
    lmi = struct.pack(">I", len(layer_info)) + layer_info + struct.pack(">I", 0)

    comp = composite[:, :, :3]
    all_counts: list[int] = []
    all_data: list[bytes] = []
    for c in range(3):
        counts, data = _packbits_rows(np.ascontiguousarray(comp[:, :, c]))
        all_counts += counts
        all_data.append(data)
    with open(path, "wb") as f:
        f.write(b"8BPS" + struct.pack(">H", 1) + b"\x00" * 6 + struct.pack(">HIIHH", 3, height, width, 8, 3))
        f.write(struct.pack(">I", 0))  # color mode data
        f.write(struct.pack(">I", 0))  # image resources
        f.write(struct.pack(">I", len(lmi)) + lmi)
        f.write(struct.pack(">H", 1) + struct.pack(f">{len(all_counts)}H", *all_counts) + b"".join(all_data))
