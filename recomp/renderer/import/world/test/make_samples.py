"""Writes samples.h: what a second reader of the same files, sharing no code with import/, finds in them.

  python make_samples.py DATA samples.h

For every track: some of its placed models as sums over their triangles, some of its pictures as sums over all their levels, and where
its things stand, in both directions. The test compares the converted tracks with them. Needs numpy; run it again only if the choice of
samples changes.
"""
import os
import struct
import sys
import zlib

import numpy as np

MODELS, PICTURES_OF_EACH_DEPTH = 16, 4
STANDS_IN = 0xFF91E772                                  # a picture no file has: its models are not compared


def chunks(b, at, end):
    while at + 8 <= end:
        kind, size = struct.unpack_from("<II", b, at)
        yield kind, at + 8, size
        at += 8 + size


def aligned(at, to=16):
    return (at + to - 1) // to * to


def solids_of(b):
    found = {}
    for kind, at, size in chunks(b, 0, len(b)):
        if kind == 0x80034000:
            for k, p, z in chunks(b, at, at + size):
                if k == 0x80034002:
                    parts = {i: (q, s) for i, q, s in chunks(b, p, p + z)}
                    found.setdefault(struct.unpack_from("<I", b, aligned(parts[0x34003][0]) + 8)[0], parts)
    return found


def vertex_numbers(b, at, end):
    """Follows the orders of one packet: {place: [words]}."""
    memory = {}
    while at + 4 <= end:
        order, = struct.unpack_from("<I", b, at)
        at += 4
        command = order >> 24 & 0x7F
        if command & 0x60 != 0x60:
            if command in (0x14, 0x15, 0x17):
                break
            continue
        count, fields, size, place = order >> 16 & 255 or 256, (command >> 2 & 3) + 1, command & 3, order & 0x3FF
        letter = {0: "I", 1: "h", 2: "b", 3: "H"}[size]
        if order >> 14 & 1:
            letter = letter.upper()
        if size == 3:
            fields = 1
        values = struct.unpack_from("<%d%s" % (count * fields, letter), b, at)
        for i in range(count):
            memory[place + i] = values[i * fields:(i + 1) * fields]
        at += (struct.calcsize("<%d%s" % (count * fields, letter)) + 3) // 4 * 4
    return memory


def silent(seeds, loops, count):
    bits, register = [], seeds[0] & 0x7FFFFF
    for n, loop in enumerate(range(11 - loops, 12)):
        register = {0: seeds[0], 4: seeds[2], 8: seeds[3]}.get(loop, register) & 0x7FFFFF
        for _ in range(4 if n else 7):
            register = (register << 1 | (register >> 22 ^ register >> 4) & 1) & 0x7FFFFF
            bits.append(register >> 15 & 1)
    return (bits + [1] * count)[:count]


def as_float(word):
    return struct.unpack("<f", struct.pack("<I", word))[0]


def triangles_of(b, parts, origin):
    head, entries, data = (aligned(parts[k][0]) for k in (0x34003, 0x34004, 0x34005))
    pictures = parts[0x34006][0]
    for i in range(struct.unpack_from("<h", b, head + 0x34)[0]):
        entry = entries + 64 * i
        at, words, flags = struct.unpack_from("<IHH", b, entry + 8)
        if flags & 0x400:
            continue
        picture, = struct.unpack_from("<I", b, pictures + 8 * b[entry])
        m = vertex_numbers(b, data + at, data + at + words * 16)
        count, loops = m[0][0] & 255, m[0][1] & 255
        vertices = []
        for v in range(count):
            row, lane = 2 + v // 4 * 3, v % 4
            place = [as_float(m[row + axis][lane]) for axis in range(3)]
            if origin is not None:
                place = [float(np.float32(p) - np.float32(o)) for p, o in zip(place, origin)]
            pair = m[32 + v // 2]
            u, w = (pair[3], pair[2]) if v % 2 else (pair[0], pair[1])
            vertices.append(struct.pack("<3fIIH", *place, u, w, m[52 + v][0] & 0xFFFF))
        quiet, start = silent(m[1], loops, count), 0
        for v in range(count):
            if quiet[v]:
                if v == 0 or not quiet[v - 1]:
                    start = v
            elif v >= 2:
                corners = [v - 2, v - 1, v] if (v - start) % 2 == 0 else [v - 2, v, v - 1]
                yield picture, [vertices[c] for c in corners]


def model_sum(b, parts, origin):
    total = count = 0
    pictures = set()
    for picture, corners in triangles_of(b, parts, origin):
        first = corners.index(min(corners))
        total += zlib.crc32(struct.pack("<I", picture) + b"".join(corners[first:] + corners[:first]))
        count += 1
        pictures.add(picture)
    return count, total & 0xFFFFFFFF, pictures


def bit(v, n):
    return v >> n & 1


def block_wide(x, y):                                   # of a page 8 blocks wide and 4 tall
    return bit(x, 0) | bit(y, 0) << 1 | bit(x, 1) << 2 | bit(y, 1) << 3 | bit(x, 2) << 4


def block_tall(x, y):                                   # of a page 4 blocks wide and 8 tall
    return bit(y, 0) | bit(x, 0) << 1 | bit(y, 1) << 2 | bit(x, 1) << 3 | bit(y, 2) << 4


def place_32(x, y, width):
    block = (y // 32 * width + x // 64) * 32 + block_wide(x // 8 % 8, y // 8 % 4)
    return block * 256 + 4 * (bit(x, 0) | bit(y, 0) << 1 | bit(x, 1) << 2 | bit(x, 2) << 3 | bit(y, 1) << 4 | bit(y, 2) << 5)


def place_8(x, y, width):
    block = (y // 64 * (width // 2) + x // 128) * 32 + block_wide(x // 16 % 8, y // 16 % 4)
    turned = bit(x, 2) ^ bit(y, 1) ^ bit(y, 2)
    return block * 256 + (bit(y, 1) | bit(x, 3) << 1 | bit(x, 0) << 2 | bit(y, 0) << 3 | bit(x, 1) << 4 | turned << 5 | bit(y, 2) << 6 | bit(y, 3) << 7)


def place_4(x, y, width):                               # in half bytes
    block = (y // 128 * (width // 2) + x // 128) * 32 + block_tall(x // 32 % 4, y // 16 % 8)
    turned = bit(x, 2) ^ bit(y, 1) ^ bit(y, 2)
    return block * 512 + (bit(y, 1) | bit(x, 3) << 1 | bit(x, 4) << 2 | bit(x, 0) << 3 | bit(y, 0) << 4 | bit(x, 1) << 5 | turned << 6 | bit(y, 2) << 7 | bit(y, 3) << 8)


def level_of(b, at, palette, bits, w, h, width, scattered):
    raw = np.frombuffer(b, np.uint8, w * h * bits // 8, at)
    x, y = np.meshgrid(np.arange(w), np.arange(h))
    if bits == 32:
        rgba = raw.reshape(h, w, 4).copy()
    else:
        if scattered:
            sent_w, sent_h = w // 2, h // (2 if bits == 8 else 4)
            sx, sy = np.meshgrid(np.arange(sent_w), np.arange(sent_h))
            to = place_32(sx, sy, width // 2)
            memory = np.zeros(int(to.max()) + 8192 * 64, np.uint8)
            for c in range(4):
                memory[to + c] = raw.reshape(sent_h, sent_w, 4)[:, :, c]
            place = place_8(x, y, width) if bits == 8 else place_4(x, y, width)
        else:
            memory, place = raw, y * w + x
        if bits == 8:
            index = memory[place]
            index = index & 0xE7 | (index & 8) << 1 | (index & 16) >> 1
        else:
            index = memory[place // 2] >> (place % 2 * 4).astype(np.uint8) & 15
        rgba = np.frombuffer(b, np.uint8, 4 * (256 if bits == 8 else 16), palette).reshape(-1, 4)[index]
    rgba = rgba.copy()
    rgba[:, :, 3] = np.minimum(255, (rgba[:, :, 3].astype(np.uint32) * 255 + 64) // 128)
    return rgba.tobytes()


def pictures_of(b):
    found = {}
    for kind, at, size in chunks(b, 0, len(b)):
        if kind == 0xB0300001:
            parts = {i: (q, s) for i, q, s in chunks(b, at, at + size)}
            records, base = parts[0x30300003], aligned(parts[0x30300004][0], 128)
            for r in range(records[0], records[0] + records[1] - 163, 164):
                found.setdefault(struct.unpack_from("<I", b, r + 0x20)[0], (b, r, base))
    return found


def picture_sum(b, r, base):
    w, h, bits = struct.unpack_from("<hhB", b, r + 0x24)
    pixels, palette, _, _, other = struct.unpack_from("<5I", b, r + 0x30)
    if other:
        return None
    levels = 1 + b[r + 0x6E] if b[r + 0x70] >= 2 else 1
    at, crc = base + pixels, 0
    for level in range(levels):
        lw, lh = max(1, w >> level), max(1, h >> level)
        texels = np.frombuffer(level_of(b, at, base + palette, bits, lw, lh, b[r + 0x54 + 4 * level], b[r + 0x55 + 4 * level] == 1), np.uint8).reshape(-1, 4).copy()
        texels[texels[:, 3] == 0] = 0                   # the colour of what is never seen: the import puts another there
        crc = zlib.crc32(texels.tobytes(), crc)
        at += lw * lh * bits // 8
    return bits, w, h, levels, crc


def own_size(axes):
    """The axes made 1 long and square to each other in the game's order, in single precision as the import does it."""
    def cross(a, c):
        return np.array([a[1] * c[2] - a[2] * c[1], a[2] * c[0] - a[0] * c[2], a[0] * c[1] - a[1] * c[0]], np.float32)

    def one(a):
        return a * (np.float32(1) / np.sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]))

    rows = np.array(axes, np.float32).reshape(3, 3)
    x = one(rows[0])
    z = one(cross(x, rows[1]))
    return [float(v) for row in (x, cross(z, x), z) for v in row]


def places_of(b):
    """(models by level, whether all of them face the camera, bits, position, axes) of everything that stands on the track."""
    falling = {struct.unpack_from("<2h", b, at + i + 4) for kind, at, size in chunks(b, 0, len(b)) if kind == 0x34027 for i in range(0, size - 7, 8)}
    for kind, at, size in chunks(b, 0, len(b)):
        if kind != 0x80034100:
            continue
        parts = {i: (q, s) for i, q, s in chunks(b, at, at + size)}
        kinds, (things, bytes_) = parts[0x34102][0], parts[0x34103]
        section, = struct.unpack_from("<i", b, aligned(parts[0x34101][0]) + 8)
        for number, p in enumerate(range(aligned(things), things + bytes_ - 47, 48)):
            k = kinds + 40 * struct.unpack_from("<H", b, p + 12)[0]
            models = struct.unpack_from("<3I", b, k)
            facing = all(b[k + 32 + i] for i in range(3) if models[i])
            axes = [a / 16384 for a in struct.unpack_from("<9h", b, p + 28)]
            yield models, facing, struct.unpack_from("<H", b, p + 14)[0], struct.unpack_from("<3f", b, p + 16), own_size(axes) if (section, number) in falling else axes


def main():
    data, out = sys.argv[1:]
    read = lambda name: open(os.path.join(data, name), "rb").read()
    shared_models = solids_of(read("GLOBAL/INGAMEB.BUN"))
    shared_pictures = [pictures_of(read("GLOBAL/" + f)) for f in ("DYNTEX.tex", "INGAMEB.BUN", "GLOBALB.BUN")]
    skies = (zlib.crc32(b""), 0xBE43EDBB, 0x72923C81)
    models, pictures, tracks = [], [], []
    for number in range(11, 67):
        if not os.path.exists(os.path.join(data, "TRACKS/TEX%dTRACK.tex" % number)):
            continue
        b = read("TRACKS/TRACKB%d.BUN" % number)
        solids = solids_of(b)
        origins, placed, standing = {}, set(), {0: [0, 0], 1: [0, 0]}
        for names, facing, bits, position, axes in places_of(b):
            if names[0] in skies:
                continue
            there = [n for n in names if n and (n in solids or n in shared_models)]
            if not there:
                continue
            for backward in (0, 1):
                if bits & (0x10 | (4 if backward else 8)):
                    continue
                straight = bits & 0x200 or facing
                floats = [1, 0, 0, 0, 1, 0, 0, 0, 1] if straight else axes
                standing[backward][0] += 1
                standing[backward][1] += zlib.crc32(struct.pack("<I12f", names[0], *floats, *position))
            for n in there:
                if n in solids:
                    placed.add(n)
                    if bits & 0x200:
                        origins[n] = position
        tracks.append((number, standing[0][0], standing[0][1] & 0xFFFFFFFF, standing[1][0], standing[1][1] & 0xFFFFFFFF))
        used, names = set(), sorted(placed)
        # half of the sample from those that were moved: the ground, the road
        moved, still = [n for n in names if n in origins], [n for n in names if n not in origins]
        for some in (moved, still):
            for n in some[::max(1, len(some) // (MODELS // 2))][:MODELS // 2]:
                count, total, of = model_sum(b, solids[n], origins.get(n))
                if STANDS_IN not in of:
                    models.append((number, n, count, total))
        for n in names[::4]:
            used |= {struct.unpack_from("<I", b, solids[n][0x34006][0] + i)[0] for i in range(0, solids[n][0x34006][1] - 7, 8)}
        packs = [pictures_of(read("TRACKS/TEX%d%s.tex" % (number, s))) for s in ("TRACK", "LOCATION")] + shared_pictures
        by_depth = {}
        for n in sorted(used):
            record = next((p[n] for p in packs if n in p), None)
            if record:
                by_depth.setdefault(record[0][record[1] + 0x28], []).append((n, record))
        for some in by_depth.values():
            for n, record in some[::max(1, len(some) // PICTURES_OF_EACH_DEPTH)][:PICTURES_OF_EACH_DEPTH]:
                found = picture_sum(*record)
                if found:
                    pictures.append((number, n) + found)
    lines = ["// Written by make_samples.py: what a second reader finds in the disc's tracks.", "#pragma once", "#include <cstdint>", "", "namespace samples {", "",
             "struct Model { int track; std::uint32_t name; int triangles; std::uint32_t sum; };",
             "struct Picture { int track; std::uint32_t name; int bits, width, height, levels; std::uint32_t sum; };",
             "struct Places { int track, forward; std::uint32_t forward_sum; int backward; std::uint32_t backward_sum; };", ""]
    lines += ["inline constexpr Places kPlaces[] = {"] + ["    {%d, %d, 0x%08x, %d, 0x%08x}," % t for t in tracks] + ["};", ""]
    lines += ["inline constexpr Model kModels[] = {"] + ["    {%d, 0x%08x, %d, 0x%08x}," % m for m in models] + ["};", ""]
    lines += ["inline constexpr Picture kPictures[] = {"] + ["    {%d, 0x%08x, %d, %d, %d, %d, 0x%08x}," % p for p in pictures] + ["};", "", "} // namespace samples", ""]
    with open(out, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines))
    print(len(tracks), "tracks,", len(models), "models,", len(pictures), "pictures")


main()
