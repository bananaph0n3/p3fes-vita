"""The two files a player can put next to the disc image: the HD cutscenes and the HD art, one file each.

    bundle.py cutscenes <folder with the .mp4 files> <disc.iso> <out.pak>     the picture only; the sound always comes from the player's disc
    bundle.py art <hd.idx> <hd.pak> <words.txt> <out.pak>                     without letters and without the pictures listed in words.txt

The disc image is the original USA one: the lengths and sizes of its films tell the port whether an HD picture fits the player's disc."""
import json, os, re, struct, subprocess, sys, tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'p3fes/scripts/native_assets'))
# Films that are a page of text: they stay as they are on the player's disc, in his language.
TEXT_FILMS = {'GAME_START'}


def ffmpeg():
    if os.environ.get('IMAGEIO_FFMPEG_EXE'):
        return os.environ['IMAGEIO_FFMPEG_EXE']
    try:
        import imageio_ffmpeg
        return imageio_ffmpeg.get_ffmpeg_exe()
    except ImportError:
        return 'ffmpeg'


def disc_films(iso, names):
    """NAME: (pictures, width, height, samples of its sound)"""
    import p3fes_unpack as unpack
    with open(iso, 'rb') as file:
        window = unpack.Window(file, 0, os.fstat(file.fileno()).st_size)
        data = next((e for e in unpack.list_files(window) if e['path'].upper().rstrip('.') == '/DATA.CVM'), None)
        if data is None:
            raise ValueError('DATA.CVM is missing from the disc.')
        cvm = unpack.open_cvm(file, data)
        if cvm is None:
            raise ValueError('DATA.CVM cannot be read.')
        inner, entries = cvm
        for e in entries:
            path = e['path'].upper()
            if not (path.startswith('/SFD/') and path.endswith('.SFD')):
                continue
            name = path[5:-4]
            if name not in names:
                continue
            sound, picture = bytearray(), bytearray()
            raw, at = inner.read_at(e['lba'] * 2048, e['size']), 0
            while at + 6 <= len(raw):
                if raw[at:at + 3] != b'\0\0\1' or raw[at + 3] < 0xB9:
                    at = raw.find(b'\0\0\1', at + 1)
                    if at < 0:
                        break
                    continue
                code = raw[at + 3]
                if code in (0xB9, 0xBA):
                    at += 4 if code == 0xB9 else 12
                    continue
                length, = struct.unpack_from('>H', raw, at + 4)
                if code in (0xC0, 0xE0):
                    b, i = raw[at + 6:at + 6 + length], 0
                    while i < len(b) and b[i] == 0xFF:
                        i += 1
                    if i >= len(b):
                        at += 6 + length
                        continue
                    if b[i] >> 6 == 1:
                        i += 2
                    if i >= len(b):
                        at += 6 + length
                        continue
                    i += {2: 5, 3: 10}.get(b[i] >> 4, 1 if b[i] == 0x0F else 0)
                    (sound if code == 0xC0 else picture).extend(b[i:])
                at += 6 + length
            start = picture.find(b'\0\0\1\xB3')
            if start < 0 or start + 8 > len(picture) or len(sound) < 16:
                raise ValueError(f'Cannot read the picture or sound header of {path}.')
            head = picture[start + 4:start + 8]
            yield name, (len(re.findall(b'\0\0\1\0', picture)), head[0] << 4 | head[1] >> 4, (head[1] & 15) << 8 | head[2], struct.unpack_from('>I', sound, 12)[0])


def cutscenes(folder, iso, out):
    out, iso = Path(out), Path(iso)
    names = sorted(p.stem for p in Path(folder).glob('*.mp4') if p.stem not in TEXT_FILMS)
    if not names:
        raise ValueError('No HD cutscenes to pack.')
    if len(names) > 256 or any(len(n.encode()) >= 24 for n in names):
        raise ValueError('The cutscene names do not fit the pack format.')
    # The numbers can also come from a .json file, {"NAME": [pictures, width, height, samples]}.
    films = json.loads(iso.read_text(encoding='utf-8')) if iso.suffix.lower() == '.json' else dict(disc_films(iso, set(names)))
    missing = [n for n in names if n not in films]
    if missing:
        raise ValueError(f'Not on the disc: {", ".join(missing)}')
    at = (16 + 64 * len(names) + 4095) // 4096 * 4096
    table = []
    part = out.with_name(out.name + '.part')
    with part.open('wb') as pack, tempfile.TemporaryDirectory(dir=out.parent) as temp:
        for name in names:
            silent = Path(temp) / 'film.mp4'
            subprocess.run([ffmpeg(), '-y', '-v', 'error', '-i', str(Path(folder) / (name + '.mp4')), '-map', '0:v:0', '-an', '-c:v', 'copy', '-map_metadata', '-1', '-movflags', '+faststart', str(silent)], check=True)
            data = silent.read_bytes()
            pack.seek(at)
            pack.write(data)
            table.append(struct.pack('<24sQQ4I8x', name.encode(), at, len(data), *films[name]))
            at = (at + len(data) + 4095) // 4096 * 4096
            print(name, len(data), *films[name], flush=True)
        pack.seek(0)
        pack.write(struct.pack('<4s3I', b'P3FC', 1, len(table), 0) + b''.join(table))
    part.replace(out)


def art(index, pictures, words, out):
    out = Path(out)
    raw = Path(index).read_bytes()
    if len(raw) < 16 or raw[:8] != b'P3HD\x01\0\0\0':
        raise ValueError('The art index has an invalid header.')
    count, = struct.unpack_from('<I', raw, 8)
    if count > 65536 or len(raw) != 16 + 32 * count:
        raise ValueError('The art index has an invalid size.')
    left_out = set(Path(words).read_text(encoding='ascii').lower().split())
    entries = list(struct.iter_unpack('<QIII2HB7s', raw[16:]))
    # The same picture can have several hashes. Leave it out under every hash.
    excluded = {e[1] for e in entries if e[6] == 2 or f'{e[0]:016x}' in left_out}
    keep = [e for e in entries if e[1] not in excluded]
    at = (16 + 32 * len(keep) + 15) // 16
    part = out.with_name(out.name + '.part')
    with open(pictures, 'rb') as source, part.open('wb') as pack:
        table, places = [], {}
        for e in keep: # in the order of the hashes
            if e[1] not in places:
                source.seek(e[1] * 16)
                data = source.read(e[2])
                if len(data) != e[2]:
                    raise ValueError('The art data ends before the end of the index.')
                pack.seek(at * 16)
                pack.write(data)
                places[e[1]] = at
                at += (len(data) + 15) // 16
            table.append(struct.pack('<QIII2HB7s', e[0], places[e[1]], *e[2:]))
        pack.seek(0)
        pack.write(struct.pack('<4s3I', b'P3FA', 1, len(table), 0) + b''.join(table))
    part.replace(out)
    print(f'{len(keep)} of {count} pictures, {os.path.getsize(out)} bytes')


if __name__ == '__main__':
    {'cutscenes': cutscenes, 'art': art}[sys.argv[1]](*sys.argv[2:])
