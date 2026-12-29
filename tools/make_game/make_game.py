"""Build the Vita VPK, or make either optional HD pack from the original USA ISO.

    make_game.py game [disc.iso]
    make_game.py art [disc.iso]
    make_game.py cutscenes [disc.iso]

The finished VPK and packs go in YOUR-GAME. Build files stay in make-game.
"""
from contextlib import contextmanager

import ctypes, hashlib, json, os, re, shutil, subprocess, sys, tarfile, time, zipfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(ROOT / 'tools/hd'))
import bundle
import disc

WORK = ROOT / 'make-game'
TOOLS, DOWNLOADS, BUILD, FILMS, ART = (WORK / n for n in ('tools', 'downloads', 'build', 'films', 'art'))
GAME = ROOT / 'YOUR-GAME'
DATA = GAME / 'data/p3fes'
DISC_FILES = WORK / 'disc-files'
MOVIES = WORK / 'hd-movies'
HD_ART = DATA / 'P3FES-HD-Art.pak'
HD_FILMS = DATA / 'P3FES-HD-Cutscenes.pak'
VPK = GAME / 'P3FES-Vita.vpk'
LOG = WORK / 'log.txt'
WINDOWS = os.name == 'nt'
EXE = '.exe' if WINDOWS else ''
NEEDS_GB = 20

GITHUB = 'https://github.com/'
SDK = 'vitasdk/autobuilds/releases/download/sdk-snapshot-20260926.790.1/'
FILES = {  # name: (address, SHA-256, what it is for)
    'cmake': ('Kitware/CMake/releases/download/v3.31.8/cmake-3.31.8-windows-x86_64.zip',
              '81aa9964dbabd71fe02e7ec50472fd3ad56138c49944515ece9001efbff8d719'),
    'ninja': ('ninja-build/ninja/releases/download/v1.13.2/ninja-win.zip',
              '07fc8261b42b20e71d1720b39068c2e14ffcee6396b76fb7a795fb460b78dc65'),
    'git': ('git-for-windows/git/releases/download/v2.51.0.windows.1/MinGit-2.51.0-64-bit.zip',
            'c2c955a21fa99889d83f485f24fa5d9a38fffc2d509d4022385510e11c26b250'),
    'llvm': ('mstorsjo/llvm-mingw/releases/download/20261117/llvm-mingw-20261117-ucrt-x86_64.zip',
             '4d002e330a0f703625aa5ccbc37e96f8f824413e163bfc7336774aabd2c3a412'),
    'vitasdk': (SDK + 'vitasdk-x86_64-w64-mingw32-2026-09-26_08-49-25.tar.bz2',
                '0d32ac3f8c91f98e964457365e9857ee8f9f244cc7ea3faf53c65607cd1261eb'),
    'upscaler': ('xinntao/Real-ESRGAN/releases/download/v0.2.5.0/realesrgan-ncnn-vulkan-20220424-windows.zip',
                 'abc02804e17982a3be33675e4d471e91ea374e65b70167abc09e31acb412802d'),
}
WORKFLOW = (ROOT / '.github/workflows/release-vita.yml').read_text(encoding='utf-8')
FIRST_FILMS = ('P3CTOP2', 'P3CTOP')  # shown first when the game starts


class Stop(Exception):
    """Something the player has to know; shown without a traceback."""


# ---- what is on the screen ---------------------------------------------------------------------------------------------------------
line_open = False


def say(text=''):
    global line_open
    print(('\n' if line_open else '') + text, flush=True)
    line_open = False
    note(text)


def note(text):
    LOG.parent.mkdir(parents=True, exist_ok=True)
    with LOG.open('a', encoding='utf-8') as out:
        out.write(time.strftime('%H:%M:%S ') + text + '\n')


def progress(text):
    global line_open
    width = max(20, shutil.get_terminal_size((100, 20)).columns - 1)
    print('\r' + text[:width].ljust(width), end='', flush=True)
    line_open = True


def step(number, total, text):
    say()
    say(f'[{number}/{total}] {text}')


def lasting(seconds):
    minutes = round(seconds / 60)
    if minutes < 1:
        return 'a minute'
    if minutes < 90:
        return f'{minutes} minute{"s" if minutes != 1 else ""}'
    return f'{minutes // 60} h {minutes % 60:02} min'


class Share:
    """'37%, 12 minutes left' for a piece of work whose size is known. Starts anew counts from where it began this time."""
    def __init__(self, text):
        self.text, self.begin, self.first, self.shown = text, time.time(), None, 0.0

    def __call__(self, done, total):
        now = time.time()
        if self.first is None:
            self.first = done
        if now - self.shown < 0.3 and done < total:
            return
        self.shown = now
        gone, made = now - self.begin, done - self.first
        left = f', about {lasting(gone * (total - done) / made)} left' if gone > 20 and made > 0 and done < total else ''
        progress(f'      {self.text}: {100 * done // max(total, 1)}%{left}')


# ---- running things ----------------------------------------------------------------------------------------------------------------
def environment(sdk=False):
    env = {k: v for k, v in os.environ.items() if k not in ('VITASDK', 'IMAGEIO_FFMPEG_EXE', 'PYTHONPATH', 'CC', 'CXX', 'CFLAGS', 'CXXFLAGS')}
    if WINDOWS:
        paths = [TOOLS / 'ninja', TOOLS / 'git/cmd', only(TOOLS / 'cmake', 'cmake.exe').parent]
        paths.append(TOOLS / 'vitasdk/vitasdk/bin' if sdk else only(TOOLS / 'llvm', 'clang++.exe').parent)
        system = Path(env.get('SystemRoot', r'C:\Windows'))
        env['PATH'] = os.pathsep.join(map(str, [*paths, system / 'System32', system]))
    if sdk:
        env['VITASDK'] = sdk_folder().as_posix()
        env['PATH'] = str(sdk_folder() / 'bin') + os.pathsep + env['PATH']
    # The player's own git settings (line ends, hooks) must not change what is built; names are longer than Windows likes.
    env.update(GIT_CONFIG_NOSYSTEM='1', GIT_CONFIG_GLOBAL=os.devnull if not WINDOWS else 'NUL', GIT_TERMINAL_PROMPT='0', GIT_CONFIG_COUNT='4' if WINDOWS else '3',
               GIT_CONFIG_KEY_0='core.longpaths', GIT_CONFIG_VALUE_0='true', GIT_CONFIG_KEY_1='core.autocrlf', GIT_CONFIG_VALUE_1='false',
               GIT_CONFIG_KEY_2='advice.detachedHead', GIT_CONFIG_VALUE_2='false',
               GIT_CONFIG_KEY_3='http.sslBackend', GIT_CONFIG_VALUE_3='schannel')
    return env


def sdk_folder():
    return TOOLS / 'vitasdk/vitasdk'


def only(folder, name):
    found = list(folder.rglob(name))
    if len(found) < 1:
        raise Stop(f'{name} is missing in {folder}. Delete that folder and start again.')
    return min(found, key=lambda p: len(p.parts))


def tool(name):
    return str(only(TOOLS / name, name + '.exe')) if WINDOWS else shutil.which(name)


def run(command, what, env=None, cwd=None, line=None):
    """Runs it with its output in make-game/<log>; `line` sees every line."""
    log = WORK / (re.sub(r'\W+', '-', what.lower()) + '.txt')
    log.parent.mkdir(parents=True, exist_ok=True)
    note('run ' + ' '.join(map(str, command)))
    with log.open('w', encoding='utf-8', errors='replace') as out:
        process = subprocess.Popen(list(map(str, command)), cwd=cwd, env=env or environment(), stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                   stderr=subprocess.STDOUT, text=True, encoding='utf-8', errors='replace')
        try:
            for text in process.stdout:
                out.write(text)
                if line:
                    line(text)
        except BaseException:
            process.kill()
            raise
    if process.wait():
        lines = log.read_text(encoding='utf-8', errors='replace').splitlines()
        wrong = [l for l in lines if re.search(r'error|FAILED|fatal|No space|not enough memory', l, re.I)][-6:] or lines[-6:]
        raise Stop(f'{what} did not work. The last lines were:\n\n    ' + '\n    '.join(l[:300] for l in wrong) + f'\n\nAll of it is in {log}')


def sha256(path):
    with path.open('rb') as file:
        return hashlib.file_digest(file, 'sha256').hexdigest()


def download(name, address, expected, strict=True):
    path = DOWNLOADS / address.rsplit('/', 1)[1]
    if path.exists() and (sha256(path) == expected or not strict):
        return path
    DOWNLOADS.mkdir(parents=True, exist_ok=True)
    part = path.with_name(path.name + '.part')
    for attempt in range(3):
        part.unlink(missing_ok=True)
        say(f'      Downloading {name}')
        got = subprocess.run(['curl.exe' if WINDOWS else 'curl', '--fail', '--location', '--retry', '3', '--connect-timeout', '30', '--progress-bar',
                              '--output', str(part), address])
        if got.returncode == 0 and (sha256(part) == expected or not strict):
            if sha256(part) != expected:
                note(f'{name}: a newer version than the one this was tested with')
            part.replace(path)
            return path
        time.sleep(3)
    raise Stop(f'{name} could not be downloaded from\n    {address}\nCheck the internet connection and start again.')


def unpack(archive, target):
    fresh = target.with_name(target.name + '.new')
    shutil.rmtree(fresh, ignore_errors=True)
    fresh.mkdir(parents=True)
    if archive.suffix == '.zip':
        with zipfile.ZipFile(archive) as z:
            z.extractall(fresh)
    else:
        with tarfile.open(archive) as t:
            t.extractall(fresh, filter='data')
    shutil.rmtree(target, ignore_errors=True)
    for attempt in range(20): # a virus scanner may still be looking at the new files
        try:
            fresh.rename(target)
            return
        except PermissionError:
            time.sleep(1)
    fresh.rename(target)


def get(name):
    address, expected = FILES[name]
    target, mark = TOOLS / name, TOOLS / f'{name}.done'
    if mark.exists() and mark.read_text() == expected and target.exists():
        return
    archive = download(name, GITHUB + address, expected)
    progress(f'      Unpacking {name}')
    unpack(archive, target)
    mark.write_text(expected)
    archive.unlink(missing_ok=True)


def awake(on):
    if WINDOWS: # the PC does not go to sleep while this runs; the screen may
        ctypes.windll.kernel32.SetThreadExecutionState(0x80000001 if on else 0x80000000)


def no_freezing_click():
    """A click into the window would start selecting text there, and Windows then stops the whole program until a key is pressed."""
    if WINDOWS:
        kernel = ctypes.windll.kernel32
        kernel.GetStdHandle.restype = ctypes.c_void_p
        window, mode = ctypes.c_void_p(kernel.GetStdHandle(-10)), ctypes.c_uint32()
        if kernel.GetConsoleMode(window, ctypes.byref(mode)):
            kernel.SetConsoleMode(window, (mode.value | 0x80) & ~0x40) # extended flags, no quick edit


def memory_gb():
    if not WINDOWS:
        return os.sysconf('SC_PAGE_SIZE') * os.sysconf('SC_PHYS_PAGES') / 2**30

    class Status(ctypes.Structure):
        _fields_ = [('length', ctypes.c_uint32), ('load', ctypes.c_uint32)] + [(n, ctypes.c_uint64) for n in 'abcdefg']
    status = Status(length=ctypes.sizeof(Status))
    ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(status))
    return status.a / 2**30


def jobs():
    # One file of the game's program needs up to about 1 GB to compile.
    return max(1, min(os.cpu_count() or 1, int((memory_gb() - 3) / 1.1)))


# ---- the disc ----------------------------------------------------------------------------------------------------------------------
def choose_iso(argument):
    if argument:
        path = Path(argument.strip('"'))
        if not path.is_file():
            raise Stop(f'There is no file {path}')
        return path
    here = sorted(ROOT.glob('*.iso'))
    if len(here) == 1:
        return here[0]
    if WINDOWS:
        say('Choose your Persona 3 FES disc image (.iso) in the window that opens.')
        script = ("Add-Type -AssemblyName System.Windows.Forms; $d = New-Object System.Windows.Forms.OpenFileDialog; "
                  "$d.Title = 'Your Persona 3 FES disc image'; $d.Filter = 'Disc image (*.iso)|*.iso|All files|*.*'; "
                  "$o = New-Object System.Windows.Forms.Form; $o.TopMost = $true; "
                  "if ($d.ShowDialog($o) -eq 'OK') { [Console]::OutputEncoding = [Text.Encoding]::UTF8; $d.FileName }")
        got = subprocess.run(['powershell', '-NoProfile', '-STA', '-Command', script], capture_output=True, text=True, encoding='utf-8').stdout.strip()
        if got:
            return Path(got)
    raise Stop('No disc image was chosen. Drop your .iso file on MAKE-GAME.bat, or put it next to it.')


def done(name, value=None):
    """Remembers finished steps in make-game/done.json."""
    path = WORK / 'done.json'
    state = json.loads(path.read_text()) if path.exists() else {}
    if value is None:
        return state.get(name)
    state[name] = value
    part = path.with_suffix('.part')
    part.write_text(json.dumps(state, indent=1))
    part.replace(path)


@contextmanager
def source_disc(argument):
    previous = done('original iso')
    iso = Path(previous) if not argument and previous and Path(previous).is_file() else choose_iso(argument)
    try:
        with disc.open_disc(iso) as wanted:
            say(f'The disc is ready: {iso.name}')
            done('original iso', str(iso.resolve()))
            yield iso, wanted
    except (disc.DiscError, disc.unpack.ToolError) as error:
        raise Stop(str(error)) from error


# ---- the game's program ------------------------------------------------------------------------------------------------------------
def pin(key):
    return re.search(rf'^  {key}: (\S+)$', WORKFLOW, re.M)[1]


def libraries():
    """vitaShaRK and vitaGL in the versions and with the patches that the port needs, as release-vita.yml makes them."""
    key = hashlib.sha256((FILES['vitasdk'][1] + WORKFLOW.split('jobs:')[0]).encode()).hexdigest()[:16]
    if done('libraries') == key:
        return
    sdk = sdk_folder()
    for name, sums in (('sdl2', 'SDL2'), ('libmathneon', 'MATHNEON'), ('SceShaccCgExt', 'SHACCCGEXT'), ('taihen', 'TAIHEN')):
        archive = download(name, f'{GITHUB}vitasdk/packages/releases/download/master/{name}.tar.xz', pin(f'PKG_{sums}_SHA256'), strict=False)
        with tarfile.open(archive) as t:
            t.extractall(sdk / 'arm-vita-eabi', filter='data')
    library('vitaShaRK', pin('VITASHARK_COMMIT'), 'vitashark')
    library('vitaGL', pin('VITAGL_COMMIT'), 'vitaGL')
    done('libraries', key)


def library(name, commit, header):
    say(f'      Building {name}')
    source, objects, env, git = BUILD / name, BUILD / (name + '-objects'), environment(sdk=True), tool('git') if not WINDOWS else str(TOOLS / 'git/cmd/git.exe')
    remove(source)
    remove(objects)
    source.mkdir(parents=True)
    objects.mkdir()

    def ask(*args):
        return subprocess.run([git, *args], cwd=source, env=env, check=True, capture_output=True, text=True).stdout.strip()
    ask('init', '--quiet')
    for attempt in range(4):
        try:
            ask('fetch', '--quiet', '--depth', '1', f'{GITHUB}Rinnegatamante/{name}', commit)
            break
        except subprocess.CalledProcessError as error:
            note(error.stderr)
            if attempt == 3:
                raise Stop(f'{name} could not be downloaded. Check the internet connection and start again.')
            time.sleep(5)
    ask('checkout', '--quiet', 'FETCH_HEAD')
    gl = name == 'vitaGL'
    if gl:
        for patch in sorted((ROOT / pin('VITAGL_PATCHES')).glob('*.patch')):
            plain = objects / patch.name # a download may have changed the line ends
            plain.write_bytes(patch.read_bytes().replace(b'\r\n', b'\n'))
            ask('apply', '--index', '--whitespace=nowarn', str(plain))
        if ask('write-tree') != pin('VITAGL_TREE'):
            raise Stop('The source of vitaGL is not what was expected. Download this project again.')
    flags = ['-g', '-Wl,-q', '-O3' if gl else '-O2', '-ffast-math', '-mtune=cortex-a9', '-mfpu=neon']
    if gl:
        flags += ['-Wno-incompatible-pointer-types', '-Wno-stringop-overflow', '-mfp16-format=ieee', f'-DVGL_GIT_HASH="{commit[:7]}"', '-Isource']
        wanted = dict(re.findall(r'(\w+)=(\d+)', WORKFLOW.split('  VITAGL_FLAGS: >-')[1].split('#')[0]))
        rules = re.findall(r'ifeq \(\$\((\w+)\),(\d+)\)\nCFLAGS \+= (.+)', (source / 'Makefile').read_text())
        enabled = {k: options for k, v, options in rules if wanted.get(k) == v}
        if set(enabled) != set(wanted):
            raise Stop('The source of vitaGL is not what was expected. Download this project again.')
        for options in enabled.values():
            flags += options.split()
    else:
        flags.append('-ftree-vectorize')
    files = [f for f in ask('ls-files', 'source').splitlines() if f.endswith(('.c', '.cpp', '.S'))]
    compiler = str(sdk_folder() / 'bin/arm-vita-eabi-')

    def compile_file(path):
        cpp = path.endswith('.cpp')
        out = objects / (Path(path).stem + '.o')
        got = subprocess.run([compiler + ('g++' if cpp else 'gcc') + EXE, *flags, *(['-fexceptions', '-std=gnu++11', '-Wno-write-strings'] if cpp else []),
                              '-c', path, '-o', str(out)], cwd=source, env=env, capture_output=True, text=True, errors='replace')
        if got.returncode:
            raise Stop(f'{name} could not be built: {got.stderr[-800:]}')
        return out
    with ThreadPoolExecutor(jobs()) as pool:
        made = list(pool.map(compile_file, files))
    archive = objects / f'lib{header}.a'
    subprocess.run([compiler + 'gcc-ar' + EXE, 'rcs', str(archive), *map(str, made)], env=env, check=True)
    shutil.copyfile(archive, sdk_folder() / 'arm-vita-eabi/lib' / archive.name)
    shutil.copyfile(source / 'source' / f'{header}.h', sdk_folder() / 'arm-vita-eabi/include' / f'{header}.h')


def remove(folder):
    def writable(function, path, _): # git writes its files read-only
        os.chmod(path, 0o700)
        function(path)
    if folder.exists():
        shutil.rmtree(folder, onexc=writable)


def compiled(text):
    share = Share(text)

    def line(output):
        m = re.match(r'\[(\d+)/(\d+)\]', output)
        if m:
            share(int(m[1]), int(m[2]))
    return line


def counted(text, total):
    """For hd_pack.py: a line with `total`, then how many are done, a number at a time."""
    share, state = Share(text), {'total': 0}

    def line(output):
        found = re.search(total, output)
        if found:
            state['total'] = int(found[1])
        elif output.strip().isdigit() and state['total']:
            share(int(output), state['total'])
    return line


def program():
    """From SLUS_216.21 to the VPK."""
    compiler = only(TOOLS / 'llvm', 'clang++.exe') if WINDOWS else None
    host, vita, cmake, parallel = BUILD / 'host', BUILD / 'vita', tool('cmake'), str(jobs())
    note(f'{os.cpu_count()} processors, {memory_gb():.1f} GB, {parallel} at a time')
    cxx = [f'-DCMAKE_C_COMPILER={compiler.with_name("clang.exe").as_posix()}', f'-DCMAKE_CXX_COMPILER={compiler.as_posix()}'] if WINDOWS else []
    progress('      Getting the translator ready')
    run([cmake, '-S', ROOT, '-B', host, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', *cxx, '-DPS2X_BUILD_RECOMP=ON', '-DPS2X_BUILD_RUNTIME=OFF',
         '-DPS2X_BUILD_ANALYZER=OFF'], 'Preparing the translator')
    run([cmake, '--build', host, '--target', 'ps2_recomp', '--parallel', parallel], 'Building the translator', line=compiled('Building the translator'))
    translator = only(host, 'ps2_recomp' + EXE)

    inputs = [translator, ROOT / 'p3fes/p3fes.toml', ROOT / 'p3fes/p3fes_map.csv', DISC_FILES / disc.ELF]
    key = hashlib.sha256(''.join(sha256(p) for p in inputs).encode()).hexdigest()[:16]
    code = BUILD / 'code'
    if done('code') != key or not code.exists():
        progress('      Translating the game\'s program')
        fresh = BUILD / 'code-new'
        remove(fresh)
        fresh.mkdir(parents=True)
        for path in inputs[1:]:
            shutil.copyfile(path, fresh / path.name)
        run([translator, 'p3fes.toml'], 'Translating the program', cwd=fresh)
        if sum(1 for _ in (fresh / 'output').glob('*.cpp')) < 10000:
            raise Stop('The game\'s program was not translated completely.')
        remove(code)
        (fresh / 'output').rename(code)
        remove(fresh)
        done('code', key)
    overrides = ROOT / 'ps2xRuntime/src/lib/game_overrides'
    floors, fresh = overrides / 'p3fes_native_floors_code.inc', BUILD / 'floors.inc'
    run([sys.executable, ROOT / 'p3fes/scripts/floor_plan_code.py', code, fresh], 'Making the floor plans')
    if not floors.exists() or floors.read_bytes() != fresh.read_bytes():
        shutil.copyfile(fresh, floors)

    env = environment(sdk=True)
    progress('      Preparing the game')
    off = ['BUILD_RECOMP', 'BUILD_ANALYZER', 'ENABLE_FFMPEG', 'ENABLE_LTO', 'ENABLE_DEBUG_UI', 'ENABLE_RUNTIME_LOGS', 'VITA_LIBPERF', 'ENABLE_SCCACHE']
    run([cmake, '-S', ROOT, '-B', vita, '-G', 'Ninja', f'-DCMAKE_TOOLCHAIN_FILE={sdk_folder().as_posix()}/share/vita.toolchain.cmake',
         '-DCMAKE_BUILD_TYPE=Release', '-DPS2X_VITA_SDL2_SHIM=ON', '-DPS2X_VITA_CREATE_PACKAGE=ON', '-DPS2X_VITA_TITLEID=P3FESVITA',
         '-DPS2X_VITA_VERSION=01.00', f'-DPS2X_RECOMP_OUTPUT={code.as_posix()}', *[f'-DPS2X_{n}=OFF' for n in off]], 'Preparing the game', env=env)
    run([cmake, '--build', vita, '--target', 'ps2xRuntime/ps2EntryRunner.vpk', '--parallel', parallel], 'Building the game', env=env,
        line=compiled('Building the game'))
    made = vita / 'ps2xRuntime/ps2EntryRunner.vpk'
    with zipfile.ZipFile(made) as z:
        names = {n for n in z.namelist() if not n.endswith('/')}
        if z.testzip() or names != {'eboot.bin', 'sce_sys/param.sfo'} or b'P3FESVITA' not in z.read('sce_sys/param.sfo'):
            raise Stop(f'The VPK is not complete: {sorted(names)}')
    GAME.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(made, VPK.with_suffix('.part'))
    VPK.with_suffix('.part').replace(VPK)


# ---- cutscenes and HD --------------------------------------------------------------------------------------------------------------
def upscaler():
    get('upscaler')
    exe = only(TOOLS / 'upscaler', 'realesrgan-ncnn-vulkan.exe')
    if not done('graphics card'):
        from PIL import Image
        test, out = WORK / 'test-in', WORK / 'test-out'
        for folder in (test, out):
            shutil.rmtree(folder, ignore_errors=True)
            folder.mkdir(parents=True)
        Image.linear_gradient('L').convert('RGB').resize((64, 64)).save(test / 'a.png')
        try:
            upscale(exe, test, out)
            with Image.open(out / 'a.png') as made:
                if made.size != (128, 128) or made.convert('L').getextrema()[1] < 128:
                    raise OSError('wrong picture')
        except (OSError, subprocess.SubprocessError) as error:
            note(f'upscaler: {error!r}')
            return None
        finally:
            for folder in (test, out):
                shutil.rmtree(folder, ignore_errors=True)
        done('graphics card', True)
    return exe


def upscale(exe, source, target):
    subprocess.run([str(exe), '-i', str(source), '-o', str(target), '-n', 'realesr-animevideov3', '-s', '2', '-f', 'png'], cwd=exe.parent, check=True,
                   stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=3600)


def hd_art(exe, wanted):
    if not ART.exists():
        done('art found', False)
        done('art taken', False)
    script, originals, small, large = ROOT / 'tools/hd/hd_pack.py', ART / 'originals', ART / 'small', ART / 'large'
    if not done('art taken') or not small.is_dir():
        progress('      Taking the pictures out of the game\'s files')
        if not done('art found') or not (originals / 'sources.txt').exists():
            disc.copy([item for item in wanted if item[0] in ('DATA.CVM', 'BTL.CVM')], DISC_FILES, Share('Copying the art files'))
            run([sys.executable, script, 'extract', DISC_FILES, originals], 'Taking out the pictures')
            done('art found', True)
        run([sys.executable, script, 'prepare', originals, small], 'Preparing the pictures', line=counted('Getting the pictures ready', r'(\d+) to do;'))
        done('art taken', True)
    folders, share = sorted(p for p in small.iterdir() if p.is_dir()), Share('Making the 2D art sharper')
    total, at = sum(len(list(f.glob('*.png'))) for f in folders), 0
    for folder in folders:
        target, wanted = large / folder.name, len(list(folder.glob('*.png')))
        share(at, total)
        if not target.exists() or len(list(target.glob('*.png'))) != wanted:
            target.mkdir(parents=True, exist_ok=True)
            upscale(exe, folder, target)
            if len(list(target.glob('*.png'))) != wanted:
                raise OSError(f'{folder.name}: not all pictures came back')
        at += wanted
        share(at, total)
    run([sys.executable, script, 'pack', originals, large, ART / 'cache', ART / 'pack'], 'Packing the pictures',
        line=counted('Packing the pictures for the Vita', r'(\d+) to do,'))
    DATA.mkdir(parents=True, exist_ok=True)
    bundle.art(ART / 'pack/hd.idx', ART / 'pack/hd.pak', ROOT / 'tools/hd/words.txt', HD_ART)


def hd_cutscenes(exe, inner, found):
    import argparse
    import movies

    names = [n for n in FIRST_FILMS if n in found]
    names.extend(n for n in found if n not in FIRST_FILMS and n not in bundle.TEXT_FILMS)
    MOVIES.mkdir(parents=True, exist_ok=True)
    left = [name for name in names if not (MOVIES / f'{name}.mp4').exists()]
    say(f'{len(names) - len(left)} of {len(names)} cutscenes are ready.')
    say('Press Ctrl+C to stop. Start HD-CUTSCENES.bat again to pick up with the next cutscene.')
    args = argparse.Namespace(ffmpeg=bundle.ffmpeg(), upscaler=str(exe))
    scratch = WORK / 'scratch'
    for number, name in enumerate(left, len(names) - len(left) + 1):
        remove(scratch)
        scratch.mkdir(parents=True)
        source = scratch / f'{name}.sfd'
        disc.write(inner, found[name], source)
        pictures = movies.count(args.ffmpeg, source)

        def report(count):
            progress(f'{number} of {len(names)}  {name}: {min(100, 100 * count // max(pictures, 1))}%')

        report(0)
        part = MOVIES / f'{name}.part'
        movies.convert(args, source, part, scratch, report, video_only=True)
        part.replace(MOVIES / f'{name}.mp4')
        say(f'{number} of {len(names)}  {name}: done')
    remove(scratch)


# ---- what to make ------------------------------------------------------------------------------------------------------------------
def check_place():
    path = str(ROOT)
    if WINDOWS and (len(path) > 90 or not re.fullmatch(r'[A-Za-z]:[A-Za-z0-9_.\\()-]*', path)):
        raise Stop(f'This folder has a long name, or one with spaces or special letters:\n    {path}\n\nMove it to a short one, such as C:\\p3fes, and start again.')
    free = shutil.disk_usage(ROOT).free / 2**30
    if free < NEEDS_GB and not VPK.exists():
        raise Stop(f'This needs about {NEEDS_GB} GB of free space here, and there are {free:.0f} GB.')


def make_game(argument):
    say('Build the Persona 3 FES VPK from your original USA disc.')
    check_place()
    begin = time.time()
    with source_disc(argument) as (_, wanted):
        step(1, 3, 'Getting the tools')
        if WINDOWS:
            for name in ('cmake', 'ninja', 'git', 'llvm', 'vitasdk'):
                get(name)
        libraries()

        step(2, 3, 'Reading the game program')
        disc.copy([item for item in wanted if item[0] == disc.ELF], DISC_FILES, Share('Copying the program'))

    step(3, 3, 'Building the VPK for the Vita')
    program()
    say(f'Done after {lasting(time.time() - begin)}. Install YOUR-GAME/P3FES-Vita.vpk using VitaShell.')
    say('Copy the ISO you want to play to ux0:data/p3fes on the Vita.')
    say('For optional HD packs, run MAKE-GAME.bat --hd-art or HD-CUTSCENES.bat.')
    if WINDOWS and sys.stdout.isatty():
        os.startfile(GAME)


def make_art(argument):
    if HD_ART.is_file():
        say('The art pack is ready. Copy P3FES-HD-Art.pak from YOUR-GAME/data/p3fes to ux0:data/p3fes.')
        return
    with source_disc(argument) as (_, wanted):
        exe = upscaler()
        if exe is None:
            raise Stop('HD art needs a graphics card with Vulkan and its newest driver.')
        hd_art(exe, wanted)
    say('Copy P3FES-HD-Art.pak from YOUR-GAME/data/p3fes to ux0:data/p3fes.')


def make_cutscenes(argument):
    if HD_FILMS.is_file():
        say('The cutscene pack is ready. Copy P3FES-HD-Cutscenes.pak from YOUR-GAME/data/p3fes to ux0:data/p3fes.')
        return
    with source_disc(argument) as (iso, wanted):
        exe = upscaler()
        if exe is None:
            raise Stop('HD cutscenes need a graphics card with Vulkan and its newest driver.')
        _, size, window, offset = next(item for item in wanted if item[0] == 'DATA.CVM')
        with disc.as_file(window, offset, size) as (inner, entries):
            found = disc.films([e for e in entries if e['path'].upper().startswith('/SFD/')])
            if not found or not (set(found) - bundle.TEXT_FILMS):
                raise Stop('No cutscenes were found on this disc.')
            hd_cutscenes(exe, inner, found)
        DATA.mkdir(parents=True, exist_ok=True)
        say('Packing the HD cutscenes')
        bundle.cutscenes(MOVIES, iso, HD_FILMS)
    say('Copy P3FES-HD-Cutscenes.pak from YOUR-GAME/data/p3fes to ux0:data/p3fes.')


def alone():
    """Two at the same time would spoil each other's files. The lock goes away with the program."""
    WORK.mkdir(parents=True, exist_ok=True)
    lock = (WORK / 'running').open('w')
    try:
        if WINDOWS:
            import msvcrt
            msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        raise Stop('This is already running in another window.')
    return lock


def main():
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding='utf-8', errors='replace')
    awake(True)
    no_freezing_click()
    lock = None
    try:
        lock = alone()
        action = sys.argv[1] if len(sys.argv) > 1 else 'game'
        argument = sys.argv[2] if len(sys.argv) > 2 else None
        {'game': make_game, 'art': make_art, 'cutscenes': make_cutscenes}[action](argument)
    except Stop as error:
        say()
        say(f'STOPPED: {error}')
        return 1
    except KeyboardInterrupt:
        say()
        say('Stopped. Start it again to go on.')
        return 1
    except Exception as error: # everything else, with the details in the log
        import traceback
        note(traceback.format_exc())
        full = isinstance(error, OSError) and error.errno == 28
        say()
        say('STOPPED: the disk is full. Make room and start again.' if full else f'STOPPED: {error}\nThe details are in {LOG}. Start it again to go on.')
        return 1
    finally:
        awake(False)
        if lock:
            lock.close()
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
