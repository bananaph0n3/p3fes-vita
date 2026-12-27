#!/usr/bin/env python3
"""HD textures for the 2-D art: from the game's pictures to the pack that the runtime loads (see p3fes_hd_textures.h).

  hd_pack.py extract <disc folder> <originals>           every TMX picture in DATA.CVM and BTL.CVM, as the renderer gets it, and
                                                         the letters of FONT0 to FONT3
  hd_pack.py prepare <originals> <gpu-in> [uses.txt ...]  the 2-D ones for the upscaler, in folders of 500; run again to go on
  (upscaler: every folder of gpu-in to a folder of the same name in gpu-out, 2x, png, same file names)

  hd_pack.py pack <originals> <gpu-out> <cache> <target>  hd.idx and hd.pak for ux0:data/p3fes; run again to go on (needs lz4)
  hd_pack.py match <target> <hd-dump>                     which of the 2-D pictures that the game has dumped are in
                                                         the pack, and that none of the scene is

In gpu-in <hash>-rgb.png holds the colours, spread into the transparent texels, and <hash>-a.png the alpha (none if it is the same
everywhere). FONTn-<number>-a.png is a letter: the game colours these shapes with palettes, so each is needed only once. Every
picture has PAD texels more on each side.

Originals are named <hash>_<width>x<height>.rgba. The uses.txt files come from the game (P3FES_TEXTURE_DUMP=2d): "2d", "world" or
"3d", hash, size, owner. A texture that was ever seen in the 3-D part stays as it is.
"""
import collections, os, re, struct, sys
from pathlib import Path
import numpy as np

PAD = 8  # clamped edge around every picture for the upscaler, cut off again afterwards
MASK = (1 << 64) - 1


def mix(v):
    v &= MASK
    v = ((v ^ (v >> 30)) * 0xBF58476D1CE4E5B9) & MASK
    v = ((v ^ (v >> 27)) * 0x94D049BB133111EB) & MASK
    return v ^ (v >> 31)


def texture_hash(width, height, rgba):
    """The same as p3fes_hd_textures::hash: two sums of products over pairs of texels."""
    t = np.frombuffer(rgba, dtype='<u4')
    if t.size % 2:
        t = np.append(t, np.uint32(0))
    lo, hi = t[0::2], t[1::2]
    n = np.arange(1, lo.size + 1, dtype=np.uint32)
    with np.errstate(over='ignore'):
        k1, k2 = n * np.uint32(0x9E3779B1), n * np.uint32(0x85EBCA77)
        a = np.sum((lo ^ k1).astype(np.uint64) * (hi ^ k2).astype(np.uint64), dtype=np.uint64)
        b = np.sum((lo + k2).astype(np.uint64) * (hi + k1).astype(np.uint64), dtype=np.uint64)
    return mix(int(a) + mix(int(b) + ((width << 32) | height)))


def colours16(v):
    v = v.astype(np.uint32)
    c = lambda s: (((v >> s) & 31) * 255 // 31).astype(np.uint8)
    return np.stack([c(0), c(5), c(10), np.where(v & 0x8000, 255, 0).astype(np.uint8)], axis=-1)


def colours32(raw):
    c = np.frombuffer(raw, np.uint8).reshape(-1, 4).copy()
    c[:, 3] = np.minimum(255, c[:, 3].astype(np.uint16) * 2)
    return c


def decode_tmx(data, off):
    """(width, height, rgba) of the TMX picture whose header starts at off, or None."""
    if off < 0 or off + 64 > len(data):
        return None
    size, = struct.unpack_from('<I', data, off + 4)
    pal_format, (width, height, fmt) = data[off + 17], struct.unpack_from('<HHB', data, off + 18)
    bits = {0: 32, 1: 24, 2: 16, 0x13: 8, 0x14: 4}.get(fmt)
    if bits is None or not (1 <= width <= 1024 and 1 <= height <= 1024) or size < 64 or off + size > len(data):
        return None
    entries = {8: 256, 4: 16}.get(bits, 0)
    entry = 2 if pal_format == 2 else 4
    n, at = width * height, off + 64
    pixels = at + entries * entry
    need = (n * bits + 7) // 8
    if pixels + need > off + size:
        return None
    raw = data[pixels:pixels + need]
    if entries:
        table = data[at:pixels]
        pal = colours16(np.frombuffer(table, '<u2')) if entry == 2 else colours32(table)
        index = np.frombuffer(raw, np.uint8)
        if bits == 8:
            index = (index & 0xE7) | ((index & 8) << 1) | ((index & 16) >> 1)
        else:
            index = np.stack([index & 15, index >> 4], axis=-1).reshape(-1)[:n]
        out = pal[index]
    elif bits == 32:
        out = colours32(raw)
    elif bits == 24:
        out = np.concatenate([np.frombuffer(raw, np.uint8).reshape(-1, 3), np.full((n, 1), 255, np.uint8)], axis=1)
    else:
        out = colours16(np.frombuffer(raw, '<u2'))
    return width, height, out.astype(np.uint8).tobytes()


def extract(disc, target):
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'p3fes/scripts/native_assets'))
    import p3fes_unpack as cvm
    target.mkdir(parents=True, exist_ok=True)
    seen, copies = {}, 0
    with (target / 'sources.txt').open('w', encoding='utf-8') as sources:
        for archive in ('DATA.CVM', 'BTL.CVM'):
            path = Path(disc) / archive
            with path.open('rb') as file:
                inner, entries = cvm.open_cvm(file, {'lba': 0, 'size': path.stat().st_size})
                for e in entries:
                    if e['size'] > 32 << 20 or e['path'].startswith(('/SFD/', '/SOUND')) or e['path'].endswith(('.SE', '.ADX', '.BVP')):
                        continue
                    data = cvm.FileView(inner, e).read_at(0, e['size'])
                    if re.fullmatch(r'/FONT/FONT\d\.FNT', e['path']):
                        np.save(target / Path(e['path']).stem, font_shapes(data))
                    for hit in re.finditer(rb'TMX0', data):
                        picture = decode_tmx(data, hit.start() - 8)
                        if picture is None:
                            continue
                        copies += 1
                        w, h, rgba = picture
                        key = texture_hash(w, h, rgba)
                        if key in seen:
                            if seen[key] != (w, h, hash(rgba)):
                                raise SystemExit(f'two pictures with the hash {key:016X}')
                            continue
                        seen[key] = (w, h, hash(rgba))
                        name = data[hit.start() + 28:hit.start() + 56].split(b'\0')[0].decode('ascii', 'replace')
                        print(f'{key:016X} {w}x{h} {archive[:-4]}{e["path"]} {hit.start() - 8:X} {name}', file=sources)
                        (target / f'{key:016X}_{w}x{h}.rgba').write_bytes(rgba)
            print(archive, copies, 'pictures,', len(seen), 'different', flush=True)


def font_shapes(data):
    """The letters of a FONTn.FNT as numbers 0 to 15 into the palette: array (letters, height, width)."""
    header, = struct.unpack_from('<I', data)
    count, width, height = struct.unpack_from('<HHH', data, 14)
    cuts, = struct.unpack_from('<I', data, header + 64)
    at = header + 68 + cuts + 4 * count + 4
    head, tree_bytes, stream_bytes = struct.unpack_from('<III', data, at)
    places, = struct.unpack_from('<I', data, at + 24)
    tree = [struct.unpack_from('<HH', data, i + 2) for i in range(at + head, at + head + tree_bytes, 6)]
    stream = at + head + tree_bytes + places
    need, out, node = count * width * height // 2, bytearray(), 0
    for byte in data[stream:stream + stream_bytes]:
        for bit in range(8):
            node = tree[node][(byte >> bit) & 1]
            if tree[node][0] == 0:
                out.append(tree[node][1])
                node = 0
        if len(out) >= need:
            break
    packed = np.frombuffer(bytes(out[:need]), np.uint8)
    return np.stack([packed & 15, packed >> 4], axis=-1).reshape(count, height, width)


# Pictures of the scene: skills, models, effects, fields, the balloons over heads, effects of events.
WORLD = re.compile(r'BTL/(SKILL|MODEL|BATTLE/EFFECT|SND_BENC/BOSS)/|DATA/(EFFECT|FIELD|ICON)/|DATA/EVENT/.*\.(PM\d|EPL|BED)$')


def spread(rgb, empty):
    """The colours of the nearest texels that show anything, for up to 24 texels; the rest gets the mean."""
    rgb, empty = rgb.astype(np.uint16), empty.copy()
    mean = rgb[~empty].mean(axis=0) if (~empty).any() else 0
    for _ in range(24):
        if not empty.any():
            break
        p, known = np.pad(rgb, ((1, 1), (1, 1), (0, 0))), np.pad(~empty, 1)
        total, n = np.zeros_like(rgb), np.zeros(empty.shape, np.uint16)
        for dy in range(3):
            for dx in range(3):
                part = known[dy:dy + empty.shape[0], dx:dx + empty.shape[1]]
                total += np.where(part[..., None], p[dy:dy + empty.shape[0], dx:dx + empty.shape[1]], 0).astype(np.uint16)
                n += part
        new = empty & (n > 0)
        rgb[new] = total[new] // n[new][:, None]
        empty &= ~new
    rgb[empty] = mean
    return rgb.astype(np.uint8)


def prepare_one(job):
    from PIL import Image
    source, folder, name = job
    wide = lambda a: np.pad(a, ((PAD, PAD), (PAD, PAD)) + ((0, 0),) * (a.ndim - 2), mode='edge')
    if source.suffix == '.npy':
        a = np.load(source)[int(name.split('-')[1])].astype(np.uint8) * 17
        Image.fromarray(wide(a)).convert('RGB').save(folder / f'{name}-a.png', compress_level=1)
        return
    w, h = map(int, source.stem.split('_')[1].split('x'))
    t = np.frombuffer(source.read_bytes(), np.uint8).reshape(h, w, 4)
    if t[..., 3].min() != t[..., 3].max():
        Image.fromarray(wide(t[..., 3])).convert('RGB').save(folder / f'{name}-a.png', compress_level=1)
    Image.fromarray(wide(spread(t[..., :3], t[..., 3] == 0))).save(folder / f'{name}-rgb.png', compress_level=1)


def prepare(originals, target, uses):
    import multiprocessing
    scene = {l.split()[1] for f in uses for l in open(f, errors='replace') if l.startswith('3d ')}
    jobs, plain, world = [], 0, 0
    for line in (originals / 'sources.txt').open(encoding='utf-8'):
        key, size, path = line.split()[:3]
        if key in scene or WORLD.search(path):
            world += 1
            continue
        source = originals / f'{key}_{size}.rgba'
        t = np.fromfile(source, '<u4')
        if t.min() == t.max() or not (t >> 24).any():
            plain += 1
            continue
        jobs.append((source, key))
    for font in sorted(originals.glob('FONT*.npy')):
        shapes = np.load(font)
        jobs += [(font, f'{font.stem}-{i:03d}') for i in range(len(shapes)) if shapes[i].any()]
    todo = []
    for i, (source, name) in enumerate(jobs):
        folder = target / f'{i // 500:03d}'
        if i % 500 == 0:
            folder.mkdir(parents=True, exist_ok=True)
            done = {p.name for p in folder.iterdir()}
        if f'{name}-{"a" if source.suffix == ".npy" else "rgb"}.png' not in done: # the colours are written last
            todo.append((source, folder, name))
    print(len(jobs), 'pictures in', (len(jobs) + 499) // 500, 'folders,', len(todo), 'to do;', world, 'of the scene,', plain, 'of one colour left out', flush=True)
    with multiprocessing.Pool(4) as pool:
        for n, _ in enumerate(pool.imap_unordered(prepare_one, todo, 8), 1):
            if n % 500 == 0:
                print(n, flush=True)
    print('done')


# ---- the pack: see struct Entry and enum Kind in p3fes_hd_textures.h
LARGE, SMALL, LETTER = 0, 1, 2
SMALL_SIDE, EDGE = 64, 4


LEVELS = [np.array([v << 3 | v >> 2 for v in range(32)], np.float32), np.array([v << 2 | v >> 4 for v in range(64)], np.float32)]
LEVELS.append(LEVELS[0])  # red, green, blue: what the 5, 6 and 5 bits of an end stand for
PART = np.array([1, 0, 2 / 3, 1 / 3], np.float32)  # of end 0 in each of the four steps


def middle_table(levels):
    """For every value the two ends whose step 2 comes closest, near together where several do."""
    e0, e1 = np.meshgrid(np.arange(len(levels)), np.arange(len(levels)), indexing='ij')
    made, apart = (2 * levels[e0] + levels[e1]) / 3, np.abs(levels[e0] - levels[e1])
    best = [np.argmin(np.abs(made - v) + apart * 0.01) for v in range(256)]
    return e0.reshape(-1)[best].astype(np.uint32), e1.reshape(-1)[best].astype(np.uint32)


MIDDLE = [middle_table(levels) for levels in LEVELS]


def pack565(e):
    return e[..., 0] << 11 | e[..., 1] << 5 | e[..., 2]


def one_colour(c):
    v = c.astype(np.int64)
    return tuple(pack565(np.stack([MIDDLE[k][end][v[:, k]] for k in range(3)], -1)) for end in (0, 1))


def colour_ends(c, shown):
    """End 0, end 1 and the steps for blocks of 16 colours."""
    weight = shown.astype(np.float32)[..., None]
    n = weight.sum(1)
    mean = (c * weight).sum(1) / n
    d = (c - mean[:, None]) * weight
    spread_ = np.einsum('nik,nil->nkl', d, d)
    axis = np.ones((len(c), 3), np.float32) + spread_[:, 1] * 1e-3
    for _ in range(5):
        axis = np.einsum('nkl,nl->nk', spread_, axis)
        axis /= np.maximum(np.abs(axis).max(1, keepdims=True), 1e-6)
    axis /= np.maximum(np.linalg.norm(axis, axis=1, keepdims=True), 1e-6)
    along = np.einsum('nik,nk->ni', c - mean[:, None], axis)
    lo, hi = np.where(shown, along, 1e9).min(1), np.where(shown, along, -1e9).max(1)
    where = np.clip((along - lo[:, None]) / np.maximum(hi - lo, 1e-6)[:, None], 0, 1)  # 1: at end 0
    best = np.full(len(c), np.inf, np.float32)
    kept = np.zeros((len(c), 2, 3), np.uint32)
    kept_steps = np.full((len(c), 16), 2, np.uint32)

    def attempt(steps):
        """The best ends for these steps, each channel by itself, and then the best steps for those ends."""
        nonlocal best, kept, kept_steps
        p = PART[steps] * shown
        o = shown - p
        aa, bb, ab = (p * p).sum(1), (o * o).sum(1), (p * o).sum(1)
        det = aa * bb - ab * ab
        ac, bc = np.einsum('ni,nik->nk', p, c), np.einsum('ni,nik->nk', o, c)
        good, det = det > 1e-3, np.where(det > 1e-3, det, 1)
        ends = np.empty((len(c), 2, 3), np.uint32)
        for k in range(3):
            levels = LEVELS[k]
            # exact solution, or the table when all texels have the same step
            x = np.clip(np.where(good, (ac[:, k] * bb - bc[:, k] * ab) / det, mean[:, k]), 0, 255)
            y = np.clip(np.where(good, (bc[:, k] * aa - ac[:, k] * ab) / det, mean[:, k]), 0, 255)
            i0, i1 = np.rint(x / 255 * (len(levels) - 1)).astype(np.int64), np.rint(y / 255 * (len(levels) - 1)).astype(np.int64)
            least = np.full(len(c), np.inf, np.float32)
            for d0 in range(-2, 3):
                j0 = np.clip(i0 + d0, 0, len(levels) - 1)
                e0 = levels[j0]
                for d1 in range(-2, 3):
                    j1 = np.clip(i1 + d1, 0, len(levels) - 1)
                    e1 = levels[j1]
                    off = aa * e0 * e0 + bb * e1 * e1 + 2 * ab * e0 * e1 - 2 * ac[:, k] * e0 - 2 * bc[:, k] * e1
                    better = off < least
                    least = np.where(better, off, least)
                    ends[better, 0, k], ends[better, 1, k] = j0[better], j1[better]
        return choose(ends)

    def choose(ends):
        nonlocal best, kept, kept_steps
        real = np.stack([LEVELS[k][ends[..., k]] for k in range(3)], -1)
        colours = np.einsum('sp,npk->nsk', np.stack([PART, 1 - PART], -1), real)
        off = np.stack([((c - colours[:, None, s]) ** 2).sum(-1) for s in range(4)], -1)
        steps = off.argmin(-1)
        error = (np.take_along_axis(off, steps[..., None], -1)[..., 0] * shown).sum(1)
        better = error < best
        best[better], kept[better], kept_steps[better] = error[better], ends[better], steps[better]
        return steps

    order = np.array([1, 3, 2, 0])  # steps from end 1 to end 0
    steps = attempt(order[np.rint(where * 3).astype(np.int64)])
    attempt(attempt(steps))
    # two colours, or nearly: they may be hit better by steps between the ends
    for far, near in ((2, 3), (2, 1), (0, 3)):
        attempt(np.where(where > 0.5, far, near))
    middle = np.clip(np.rint(mean), 0, 255).astype(np.int64)
    choose(np.stack([np.stack([MIDDLE[k][end][middle[:, k]] for k in range(3)], -1) for end in (0, 1)], 1))
    return pack565(kept[:, 0]), pack565(kept[:, 1]), kept_steps


def dxt5(t):
    """Rows of DXT5 blocks for the RGBA picture t, sides multiples of 4: array (rows, columns, 16) of bytes."""
    h, w = t.shape[:2]
    b = t.reshape(h // 4, 4, w // 4, 4, 4).swapaxes(1, 2).reshape(-1, 16, 4)
    out = np.zeros((len(b), 16), np.uint8)
    # alpha: eight steps from the highest to the lowest value
    a = b[..., 3].astype(np.int32)
    a0, a1 = a.max(1), a.min(1)
    span = np.maximum(a0 - a1, 1)[:, None]
    step = ((a0[:, None] - a) * 14 + span) // (2 * span)
    code = np.where(step == 0, 0, np.where(step == 7, 1, step + 1)).astype(np.uint64)
    code[a0 == a1] = 0
    bits = (code << (np.arange(16, dtype=np.uint64) * np.uint64(3))).sum(1, dtype=np.uint64)
    out[:, 0], out[:, 1] = a0, a1
    out[:, 2:8] = bits.astype('<u8').view(np.uint8).reshape(-1, 8)[:, :6]
    # colour: blocks of one colour from the tables; else the ends of the longest axis of the texels that show, then the best ends for
    # the steps found, a few times
    some = np.nonzero(a0 > 0)[0]
    c, shown = b[some, :, :3].astype(np.float32), a[some] > 0
    kept0, kept1, kept_steps = np.zeros(len(some), np.uint32), np.zeros(len(some), np.uint32), np.zeros((len(some), 16), np.uint32)
    hi, lo = np.where(shown[..., None], c, -1).max(1), np.where(shown[..., None], c, 256).min(1)
    one = (hi - lo).max(1) == 0
    kept0[one], kept1[one] = one_colour(hi[one])
    kept_steps[one] = 2
    many = np.nonzero(~one)[0]
    for i in range(0, len(many), 16384):
        part = many[i:i + 16384]
        kept0[part], kept1[part], kept_steps[part] = colour_ends(c[part], shown[part])
    # The Vita reads step 3 as black when end 0 is not the larger number, as in DXT1 (the emulator does not): then the other way round
    turned = kept0 < kept1
    kept0[turned], kept1[turned] = kept1[turned], kept0[turned].copy()
    kept_steps[turned] ^= 1
    kept_steps[kept0 == kept1] = 0
    steps = (kept_steps << (np.arange(16, dtype=np.uint32) * 2)).sum(1, dtype=np.uint32)
    out[some, 8:12] = (kept0 | kept1 << 16).astype('<u4').view(np.uint8).reshape(-1, 4)
    out[some, 12:16] = steps.astype('<u4').view(np.uint8).reshape(-1, 4)
    return out.reshape(h // 4, w // 4, 16)


def undxt5(blocks):
    """The picture again, to measure what the format costs."""
    rows, columns = blocks.shape[:2]
    b = blocks.reshape(-1, 16)
    a0, a1 = b[:, 0].astype(np.int32), b[:, 1].astype(np.int32)
    bits = np.concatenate([b[:, 2:8], np.zeros((len(b), 2), np.uint8)], 1).copy().view('<u8')[:, 0]
    code = (bits[:, None] >> (np.arange(16, dtype=np.uint64) * np.uint64(3))) & np.uint64(7)
    table = np.stack([a0, a1] + [((7 - k) * a0 + k * a1) // 7 for k in range(1, 7)], 1)
    alpha = np.take_along_axis(table, code.astype(np.int64), 1)
    ends = b[:, 8:12].copy().view('<u2').astype(np.int32)
    real = np.stack([LEVELS[0][ends >> 11], LEVELS[1][ends >> 5 & 63], LEVELS[2][ends & 31]], -1).astype(np.int32)
    colours = np.stack([real[:, 0], real[:, 1], (2 * real[:, 0] + real[:, 1]) // 3, (real[:, 0] + 2 * real[:, 1]) // 3], 1)
    steps = b[:, 12:16].copy().view('<u4')[:, 0][:, None] >> (np.arange(16, dtype=np.uint32) * 2) & 3
    rgb = np.take_along_axis(colours, steps.astype(np.int64)[..., None], 1)
    t = np.concatenate([rgb, alpha[..., None]], -1).astype(np.uint8)
    return t.reshape(rows, columns, 4, 4, 4).swapaxes(1, 2).reshape(rows * 4, columns * 4, 4)


def gpu_order(rows, columns):
    """For every place in memory the number of its block: squares in Morton order (y is the lower bit), one after the other."""
    side = min(rows, columns)
    y, x = np.mgrid[0:rows, 0:columns].astype(np.uint32)
    place = np.zeros((rows, columns), np.uint32)
    for bit in range(side.bit_length() - 1):
        place |= (y >> bit & 1) << (2 * bit) | (x >> bit & 1) << (2 * bit + 1)
    place += (y // side + x // side) * side * side
    order = np.empty(rows * columns, np.uint32)
    order[place.reshape(-1)] = np.arange(rows * columns)
    return order


def around(a):
    """Lowest and highest value among each texel and its neighbours, twice as large."""
    p = np.pad(a, 1, mode='edge')
    parts = [p[y:y + a.shape[0], x:x + a.shape[1]] for y in range(3) for x in range(3)]
    return [np.repeat(np.repeat(f(parts, axis=0), 2, 0), 2, 1) for f in (np.min, np.max)]


def upscaled(path, original, edge):
    """One channel or three of the upscaler's picture without its margin but with `edge` texels of it."""
    from PIL import Image
    cut = 2 * PAD - edge
    a = np.asarray(Image.open(path).convert('RGB'))
    want = (2 * (original.shape[0] + 2 * PAD), 2 * (original.shape[1] + 2 * PAD))
    if a.shape[:2] != want:
        raise ValueError(f'{path}: {a.shape[:2]}, wanted {want}')
    return a[cut:a.shape[0] - cut, cut:a.shape[1] - cut]


def within(a, original, edge):
    """Keeps flat parts flat: nothing leaves the range of the original texels around it."""
    low, high = around(np.pad(original, edge // 2, mode='edge') if edge else original)
    return np.clip(a, low, high)


def same_colours(rgb, t, edge):
    """The upscaler makes everything two to five steps lighter: the mean of the original again, and no colour that is not near by."""
    inner = rgb[edge:rgb.shape[0] - edge, edge:rgb.shape[1] - edge].astype(np.float32)
    shown = t[..., 3] > 0
    small = inner.reshape(t.shape[0], 2, t.shape[1], 2, 3).mean((1, 3))
    lighter = (small - t[..., :3])[shown].mean(0) if shown.any() else 0
    even = np.clip(np.rint(rgb - lighter), 0, 255).astype(np.uint8)
    return np.dstack([within(even[..., k], t[..., k], edge) for k in range(3)])


def hd_picture(job):
    """Kind, and the RGBA picture that becomes blocks (a letter: its shape)."""
    source, folder, name, _ = job
    if source.suffix == '.npy':
        shape = np.load(source)[int(name.split('-')[1])] * np.uint8(17)
        return LETTER, within(upscaled(folder / f'{name}-a.png', shape, EDGE)[..., 1], shape, EDGE)
    w, h = map(int, source.stem.split('_')[1].split('x'))
    t = np.frombuffer(source.read_bytes(), np.uint8).reshape(h, w, 4)
    kind = SMALL if max(w, h) <= SMALL_SIDE else LARGE
    edge = EDGE if kind == SMALL else 0
    rgb = same_colours(upscaled(folder / f'{name}-rgb.png', t, edge), t, edge)
    if (folder / f'{name}-a.png').exists():
        alpha = within(upscaled(folder / f'{name}-a.png', t, edge)[..., 1], t[..., 3], edge)
    elif t[..., 3].min() != t[..., 3].max():
        raise ValueError(f'{name}: no alpha')
    else:
        alpha = np.full(rgb.shape[:2], t[0, 0, 3], np.uint8)
    return kind, np.dstack([rgb, alpha])


def pack_one(job):
    import lz4.block
    name, target = job[2:]
    kind, picture = hd_picture(job)
    if kind == LETTER:
        data = picture.tobytes()
    else:
        blocks = dxt5(picture)
        data = blocks.reshape(-1, 16)[gpu_order(*blocks.shape[:2])].tobytes() if kind == LARGE else blocks.tobytes()
    packed = lz4.block.compress(data, mode='high_compression', compression=9, store_size=False)
    if len(packed) >= len(data):
        packed = data
    part = target / f'{name}.tmp'
    part.write_bytes(struct.pack('<BI', kind, len(data)) + packed)
    part.replace(target / f'{name}.bin')


def lowered(rgba):
    """Portraits go through RenderWare's 0-to-255 alpha and back, which costs every value between a step; 127 comes out as opaque."""
    t = np.frombuffer(rgba, np.uint8).copy()
    a = t[3::4].astype(np.int32)
    gs = np.where(a == 255, 128, a // 2)
    t[3::4] = np.where(gs == 127, 255, np.minimum(255, (gs * 255 // 128) * 128 // 255 * 2))
    return t.tobytes()


def letter_hash(shape):
    """The hash over which texels share a colour, as letterHash in p3fes_hd_textures.cpp."""
    _, first, back = np.unique(shape.reshape(-1), return_index=True, return_inverse=True)
    label = np.empty(len(first), np.uint32)
    label[np.argsort(first)] = np.arange(len(first))
    return texture_hash(shape.shape[1], shape.shape[0], label[back.reshape(-1)].astype('<u4').tobytes())


def pack(originals, upscaled_folder, cache, target):
    import multiprocessing
    cache.mkdir(parents=True, exist_ok=True)
    jobs, odd = [], 0
    done = {p.stem for p in cache.glob('*.bin')}
    names = {}
    for folder in sorted(upscaled_folder.iterdir()):
        if folder.is_dir():
            for p in folder.iterdir():
                name, _, what = p.stem.rpartition('-')
                if what == ('a' if name.startswith('FONT') else 'rgb'):
                    names[name] = folder
    sizes = {p.name[:16]: p for p in originals.glob('*.rgba')}
    for name, folder in names.items():
        source = originals / f'{name.split("-")[0]}.npy' if name.startswith('FONT') else sizes[name]
        if source.suffix == '.rgba':
            w, h = map(int, source.stem.split('_')[1].split('x'))
            if w & (w - 1) or h & (h - 1) or min(w, h) < 8 or w > 1024 or h > 512:
                odd += 1
                continue
        jobs.append((source, folder, name, cache))
    todo = [j for j in jobs if j[2] not in done]
    print(len(jobs), 'pictures,', len(todo), 'to do,', odd, 'of an odd size left out', flush=True)
    with multiprocessing.Pool(4) as pool:
        for n, _ in enumerate(pool.imap_unordered(pack_one, todo, 4), 1):
            if n % 250 == 0:
                print(n, flush=True)
    target.mkdir(parents=True, exist_ok=True)
    entries, at, plain = {}, 0, 0
    with (target / 'hd.pak').open('wb') as file:
        for source, _, name, _ in jobs:
            raw = (cache / f'{name}.bin').read_bytes()
            kind, size = struct.unpack_from('<BI', raw)
            if source.suffix == '.npy':
                shape = np.load(source)[int(name.split('-')[1])]
                h, w = shape.shape
                keys = [letter_hash(shape), letter_hash(np.minimum(shape, 14))] # some palettes end with the same white twice
            else:
                w, h = map(int, source.stem.split('_')[1].split('x'))
                keys = [int(name, 16), texture_hash(w, h, lowered(source.read_bytes()))]
            if all(k in entries for k in keys):
                continue
            for key in keys:
                entries.setdefault(key, struct.pack('<QIIIHHB7x', key, at // 16, len(raw) - 5, size, w, h, kind))
            file.write(raw[5:] + bytes(-(len(raw) - 5) % 16))
            at, plain = file.tell(), plain + size
    with (target / 'hd.idx').open('wb') as file:
        file.write(struct.pack('<4sIII', b'P3HD', 1, len(entries), 0))
        file.write(b''.join(entries[k] for k in sorted(entries)))
    print(len(entries), 'entries,', at >> 20, 'MB on the card,', plain >> 20, 'MB unpacked')


def match(target, dump):
    raw = (target / 'hd.idx').read_bytes()
    known = {struct.unpack_from('<Q', raw, 16 + 32 * i)[0] for i in range((len(raw) - 16) // 32)}
    count, scene, both = collections.Counter(), set(), set()
    uses = {tuple(line.split()[:4]) for line in (dump / 'uses.txt').open(errors='replace')}
    screen = {key for use, key, _, _ in uses if use == '2d'}
    seen = set()
    for use, key, size, owner in sorted(uses):
        if use != '2d':
            scene.add(key)
            if int(key, 16) in known:
                both.add(key)
                print('in the pack and in the scene', use, key, size, 'also 2-D' if key in screen else '')
            continue
        if key in seen:
            continue
        seen.add(key)
        w, h = map(int, size.split('x'))
        found = int(key, 16) in known
        if not found and max(w, h) <= SMALL_SIDE:
            t = np.fromfile(dump / f'{key}_{size}.rgba', '<u4').reshape(h, w)
            found = len(np.unique(t)) <= 16 and letter_hash(t) in known
        count[found] += 1
        if not found:
            print('missing', key, size, owner)
    print(count[True], 'of the 2-D pictures found,', count[False], 'missing;', len(scene), 'pictures of the scene,', len(both), 'of them in the pack')


if __name__ == '__main__':
    if len(sys.argv) == 4 and sys.argv[1] == 'extract':
        extract(sys.argv[2], Path(sys.argv[3]))
    elif len(sys.argv) == 6 and sys.argv[1] == 'pack':
        pack(*map(Path, sys.argv[2:]))
    elif len(sys.argv) == 4 and sys.argv[1] == 'match':
        match(Path(sys.argv[2]), Path(sys.argv[3]))
    elif len(sys.argv) >= 4 and sys.argv[1] == 'prepare':
        prepare(Path(sys.argv[2]), Path(sys.argv[3]), sys.argv[4:])
    else:
        raise SystemExit(__doc__)
