#!/usr/bin/env python3
"""Turns a voice of kome-tts into the form that lib/mame-tts-esp32 loads, as a C array.

usage: convert_kome_voice.py voice-30kb.lzma ../lib/mame-tts-esp32/src/models/kome-voice-30kb.inc

The numbers stay the same; only how they are packed changes:
- weights of 3 bits become 4 bits (the same half-integer levels);
- the width is filled up with zeros to a multiple of 8, for the vector instructions. The root mean
  square of a wider row is smaller, which the factors k below undo;
- the symbols of English, which kome-tts lacks, and the voices 2 and 3 are filled up as well.
Needs numpy.
"""
import json
import lzma
import struct
import sys

import numpy as np

SYMBOLS, VOICES, PARAMS = 93, 4, 135


def read(path):
    """-> name, settings, {tensor: (values, None) or (codes of 4 bits, scales)}"""
    with open(path, "rb") as f:
        b = f.read()
    if b[:6] == b"\xfd7zXZ\0":
        b = lzma.decompress(b)
    n = struct.unpack("<I", b[:4])[0]
    head, at, tensors = json.loads(b[4 : 4 + n]), 4 + n, {}
    for name, shape, bits, axis in head["t"]:
        size = int(np.prod(shape))
        if bits == 16:
            tensors[name] = np.frombuffer(b, "<f2", size, at).reshape(shape).astype("f8"), None
            at += 2 * size
            continue
        count = size // shape[axis]
        scales = np.frombuffer(b, "<f2", count, at).astype("f8")
        at += 2 * count
        packed = np.frombuffer(b, "u1", (size * bits + 7) // 8, at)
        at += len(packed)
        each = np.unpackbits(packed, bitorder="little")[: size * bits].reshape(size, bits)
        codes = (each * (1 << np.arange(bits))).sum(1).reshape(shape)
        tensors[name] = codes + 8 - (1 << (bits - 1)), scales
    if at != len(b):
        raise SystemExit(f"{path}: {len(b)} bytes, but its tensors end at {at}")
    return head["name"], head["cfg"], tensors


def convert(path):
    name, cfg, t = read(path)
    d, wide = cfg["d"], (cfg["d"] + 7) // 8 * 8
    hidden, k = 2 * wide, (wide / d) ** 0.5
    if cfg["ex"] != 2 or cfg["eb"] != 1 or cfg["db"] != 1 or t["v1"][0].shape[0] != 2:
        raise SystemExit(f"{path}: another architecture: {cfg}")

    def put(a, shape, rest):
        o = np.full(shape, rest, a.dtype)
        o[tuple(slice(0, m) for m in a.shape)] = a
        return o

    def half(a, factor=1.0):
        return a.shape, 16, 0, a * factor, None

    def packed(tensor, shape, axis, factor=1.0):
        codes, scales = t[tensor]
        return shape, 4, axis, put(codes, shape, 8), put(scales * factor, (int(np.prod(shape)) // shape[axis],), 0)

    def voices(tensor, factor=1.0):  # 0 and 1 as they are; 2 and 3, the English ones, are 1 again
        a = put(t[tensor][0], (2, wide), 0)
        return half(a[[0, 1, 1, 1]], factor)

    out = {
        "tok": packed("tok", (SYMBOLS, wide), 1),
        "pit": packed("pit", (4, wide), 1),
        "v1": voices("v1"),
        "v2": voices("v2", k),
        "pos": half(put(t["pos"][0], (4, wide), 0), k),
        "dur": packed("dur", (wide, 2), 0, 1 / k),
        "durb": half(t["durb"][0]),
        "out": packed("out", (wide, PARAMS), 0, 1 / k),
        **{q: half(t[q][0]) for q in ("outb", "mean", "std")},
    }
    for p, loops in (("enc", cfg["el"]), ("dec", cfg["dl"])):
        out[f"{p}.g"] = half(put(t[f"{p}.g"][0], (loops, wide), 0), 1 / k)
        out[f"{p}.b"] = half(put(t[f"{p}.b"][0], (loops, wide), 0))
        out[f"{p}.dw.0"] = packed(f"{p}.dw.0", (wide, 1, 7), 2)
        out[f"{p}.w1.0"] = packed(f"{p}.w1.0", (wide, hidden), 0)
        out[f"{p}.w2.0"] = packed(f"{p}.w2.0", (hidden, wide), 0, k)

    table, body = [], b""
    for tensor, (shape, bits, axis, a, scales) in out.items():
        table.append([tensor, list(shape), bits, axis])
        if bits == 16:
            body += a.astype("<f2").tobytes()
            continue
        c = a.reshape(-1).astype("u1")
        c = np.append(c, np.zeros(len(c) % 2, "u1"))
        body += scales.astype("<f2").tobytes() + (c[0::2] | c[1::2] << 4).tobytes()
    # real: the columns that hold numbers. The rows of tok and pit have one scale for all columns, so
    # that their padding is not zero; the engine clears it.
    settings = {"d": wide, "real": d, "ex": 2, "eb": 1, "el": cfg["el"], "db": 1, "dl": cfg["dl"], "wbits": 4}
    head = json.dumps({"cfg": settings, "name": name, "t": table}, separators=(",", ":")).encode()
    head += b" " * (-len(head) % 4)
    return struct.pack("<I", len(head)) + head + body


def main():
    source, target = sys.argv[1:]
    b = convert(source)
    words = struct.unpack(f"<{(len(b) + 3) // 4}I", b + b"\0" * (-len(b) % 4))
    with open(target, "w", encoding="ascii") as f:
        f.write(f"// {len(b)} bytes, written by m5/tools/convert_kome_voice.py from {source.split('/')[-1]} of kome-tts\n")
        for i in range(0, len(words), 16):
            f.write(",".join(f"{w:#x}" for w in words[i : i + 16]) + ",\n")
    print(f"{target}: {len(b)} bytes")


if __name__ == "__main__":
    main()
