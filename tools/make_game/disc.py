"""Read files needed by the PC tools from an original USA PS2 disc image."""
import contextlib, hashlib, os, sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'p3fes/scripts/native_assets'))
import p3fes_unpack as unpack

ELF = 'SLUS_216.21'
ELF_SHA1 = '3929cd7c02be944f25ec6b924e5f1eab9bc5e9cb'
CVMS = ('BGM.CVM', 'BTL.CVM', 'DATA.CVM')
SECTOR = 2048
CHUNK = 8 << 20


class DiscError(Exception):
    pass


@contextlib.contextmanager
def open_disc(iso):
    """(name, size, window, offset) of every file the port reads. The executable is checked first."""
    with open(iso, 'rb') as file:
        window = unpack.Window(file, 0, os.fstat(file.fileno()).st_size)
        if not unpack.has_pvd(window, 16 * SECTOR):
            raise DiscError('This is not a plain .iso file. If the disc image is packed (.zip, .7z) unpack it first; '
                            'if it is a .bin or .chd file, convert it to .iso first.')
        wanted = []
        for entry in unpack.list_files(window):
            parts = [p[:-1] if len(p) > 1 and p.endswith('.') else p for p in entry['path'].strip('/').split('/')]
            if (len(parts) == 1 and parts[0].upper() in (ELF, 'SYSTEM.CNF', *CVMS)) or parts[0].upper() == 'LIB31':
                parts = [p.upper() if len(parts) == 1 else p for p in parts]
                if parts[0].upper() == 'LIB31':
                    parts[0] = 'LIB31'
                wanted.append(('/'.join(parts), entry['size'], window, entry['lba'] * SECTOR))
        names = {w[0] for w in wanted}
        if ELF not in names:
            raise DiscError('This is not the USA version of Persona 3 FES (SLUS-21621). Other versions do not work.')
        elf = next(w for w in wanted if w[0] == ELF)
        if hashlib.sha1(window.read_at(elf[3], elf[1])).hexdigest() != ELF_SHA1:
            raise DiscError('The game program on this disc is not the original one of the USA version (SLUS-21621).')
        missing = [n for n in (*CVMS, 'SYSTEM.CNF') if n not in names]
        if missing:
            raise DiscError(f'The disc image has no {", ".join(missing)}. It is not complete.')
        yield wanted


def copy(wanted, target, progress):
    total, done = sum(w[1] for w in wanted), 0
    for name, size, window, offset in wanted:
        path = target / name
        path.parent.mkdir(parents=True, exist_ok=True)
        if not (path.exists() and path.stat().st_size == size):
            part = path.with_name(path.name + '.part')
            with part.open('wb') as out:
                at = 0
                while at < size:
                    data = window.read_at(offset + at, min(CHUNK, size - at))
                    if not data:
                        raise DiscError(f'The disc image ends in the middle of {name}. It is not complete.')
                    out.write(data)
                    at += len(data)
                    progress(done + at, total)
            part.replace(path)
        done += size
        progress(done, total)


@contextlib.contextmanager
def as_file(window, offset, size):
    """The volume inside a CVM that is itself inside the disc image, and its files."""
    inner = unpack.open_cvm(window.f, {'lba': offset // SECTOR, 'size': size})
    if inner is None:
        raise DiscError('A .CVM file on this disc cannot be read.')
    yield inner


def films(entries):
    """Name: entry. One film is on the disc twice; the one in /SFD is taken."""
    found = {}
    for entry in entries:
        path = Path(entry['path'])
        if path.suffix.upper() == '.SFD' and (path.stem.upper() not in found or entry['path'].upper().startswith('/SFD/')):
            found[path.stem.upper()] = entry
    return dict(sorted(found.items()))


def write(inner, entry, path):
    view, at = unpack.FileView(inner, entry), 0
    with path.open('wb') as out:
        while at < entry['size']:
            data = view.read_at(at, min(CHUNK, entry['size'] - at))
            if not data:
                raise DiscError(f'The disc image ends in the middle of {entry["path"]}. It is not complete.')
            out.write(data)
            at += len(data)
