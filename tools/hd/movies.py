#!/usr/bin/env python3
"""Upscales the movies of your own Persona 3 FES disc for the PS Vita (960 x 544, H.264 the Vita's video chip plays).

  python movies.py <disc folder> <output folder> --upscaler <realesrgan-ncnn-vulkan> [--ffmpeg <ffmpeg>] [--only NAME ...]

<disc folder> holds DATA.CVM. The upscaler is Real-ESRGAN ncnn Vulkan with the model realesr-animevideov3. Finished movies are
skipped, so it can be stopped and started again. Copy the .mp4 files to ux0:data/p3fes/native_movies/ on the Vita.
Needs Python 3.9 or later with numpy and Pillow, and ffmpeg.
"""
import argparse, json, os, re, shutil, subprocess, sys, tempfile
from pathlib import Path
import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'p3fes/scripts/native_assets'))
import p3fes_unpack as unpack

BATCH = 240 # pictures at a time, so that the disk does not fill up


def movies(cvm):
    window, entries = unpack.open_cvm(cvm, {'lba': 0, 'size': os.fstat(cvm.fileno()).st_size})
    found = {}
    for entry in entries:
        path = Path(entry['path'])
        if path.suffix.upper() == '.SFD' and (path.stem.upper() not in found or entry['path'].upper().startswith('/SFD/')):
            found[path.stem.upper()] = entry
    return window, dict(sorted(found.items()))


def probe(ffmpeg, path):
    """Size and rate, from what ffmpeg says about its input (ffprobe is not always there)."""
    text = subprocess.run([ffmpeg, '-hide_banner', '-i', str(path)], capture_output=True, text=True, errors='replace').stderr
    line = next(l for l in text.splitlines() if 'Video:' in l)
    width, height = map(int, re.search(r'[ ,](\d{3,4})x(\d{3,4})', line).groups())
    rate = re.search(r'([\d.]+) fps', line)
    return width, height, '30000/1001' if not rate or rate[1] == '29.97' else rate[1]


def count(ffmpeg, path):
    """About how many pictures it has."""
    text = subprocess.run([ffmpeg, '-hide_banner', '-i', str(path)], capture_output=True, text=True, errors='replace').stderr
    long = re.search(r'Duration: (\d+):(\d+):([\d.]+)', text)
    if long:
        return int((int(long[1]) * 3600 + int(long[2]) * 60 + float(long[3])) * 30000 / 1001)
    return 0


def convert(args, sfd, target, work, report=lambda done: print(f'  {done} pictures', flush=True), *, video_only=False):
    width, height, rate = probe(args.ffmpeg, sfd)
    # The Vita fits a movie by its size in square pixels: wide ones fill the screen, 4:3 ones keep their shape.
    shape = '960:544' if height < 400 else '776:544'
    small, large = work / 'small', work / 'large'
    small.mkdir()
    large.mkdir()
    reader = subprocess.Popen([args.ffmpeg, '-hide_banner', '-loglevel', 'error', '-i', str(sfd), '-map', '0:v:0', '-r', rate,
                               '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-'], stdout=subprocess.PIPE)
    sound_input = [] if video_only else ['-i', str(sfd), '-map', '1:a:0']
    sound_codec = ['-an'] if video_only else ['-c:a', 'aac', '-ar', '48000', '-ac', '2', '-b:a', '128k']
    writer = subprocess.Popen(
        [args.ffmpeg, '-hide_banner', '-loglevel', 'error', '-y', '-f', 'image2pipe', '-c:v', 'png', '-framerate', rate, '-i', '-', *sound_input,
         '-map', '0:v:0',
         '-vf', f'scale={shape}:flags=lanczos+accurate_rnd:in_range=pc:out_range=tv:out_color_matrix=bt601,format=yuv420p,setsar=1',
         '-c:v', 'libx264', '-profile:v', 'baseline', '-level:v', '3.1', '-preset', 'fast', '-crf', '18', '-maxrate', '4M', '-bufsize', '4M',
         '-color_range', 'tv', *sound_codec, '-movflags', '+faststart', '-f', 'mp4', str(target)],
        stdin=subprocess.PIPE)
    done, size = 0, width * height * 3
    while True:
        names = []
        while len(names) < BATCH:
            data = reader.stdout.read(size)
            if len(data) < size:
                break
            names.append(f'{len(names):05}.png')
            Image.fromarray(np.frombuffer(data, np.uint8).reshape(height, width, 3)).save(small / names[-1], compress_level=1)
        if not names:
            break
        if args.upscaler == 'none': # to try the rest without a graphics card
            for name in names:
                shutil.copy(small / name, large / name)
        else:
            exe = Path(args.upscaler).resolve()
            subprocess.run([str(exe), '-i', str(small), '-o', str(large), '-n', 'realesr-animevideov3', '-s', '2', '-f', 'png'],
                           cwd=exe.parent, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for name in names:
            writer.stdin.write((large / name).read_bytes())
            (large / name).unlink()
            (small / name).unlink()
        done += len(names)
        report(done)
    writer.stdin.close()
    if reader.wait() or writer.wait():
        raise RuntimeError('ffmpeg reported an error, see above')
    return done


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('disc', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--upscaler', required=True)
    parser.add_argument('--ffmpeg', default='ffmpeg')
    parser.add_argument('--only', nargs='*', default=[])
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    with (args.disc / 'DATA.CVM').open('rb') as cvm:
        window, found = movies(cvm)
        wanted = [name.upper() for name in args.only] or list(found)
        for number, name in enumerate(wanted, 1):
            final = args.output / f'{name}.mp4'
            if final.exists():
                continue
            print(f'{number} of {len(wanted)}: {name}', flush=True)
            with tempfile.TemporaryDirectory() as folder:
                work = Path(folder)
                sfd = work / f'{name}.sfd'
                unpack.write_range(unpack.FileView(window, found[name]), 0, found[name]['size'], str(sfd))
                part = args.output / f'{name}.part'
                convert(args, sfd, part, work)
                part.replace(final)


if __name__ == '__main__':
    main()
