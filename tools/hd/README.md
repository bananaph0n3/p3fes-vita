# HD art and cutscenes from your own disc

The port plays without these files. With them, the 2D art (menus, portraits, letters, HUD) and the 41 movies are sharper.

They are made from the game's own pictures and films, so **they can't be shared here, and please don't share yours.** These scripts make them on
your PC from your own copy of the disc.

## You need

- The files `DATA.CVM` and `BTL.CVM` from your own `SLUS-21621` disc, together in one folder
- Python 3.9 or later: `pip install numpy pillow lz4`
- [ffmpeg](https://ffmpeg.org/download.html) (for the movies)
- [Real-ESRGAN ncnn Vulkan](https://github.com/xinntao/Real-ESRGAN/releases) with its `realesr-animevideov3` model, and a graphics card with Vulkan

## Cutscenes

```sh
python tools/hd/movies.py <disc folder> movies-hd --upscaler path/to/realesrgan-ncnn-vulkan
```

This takes hours, depending on your graphics card. You can stop it and start it again: finished movies are skipped. Then copy the
`.mp4` files to `ux0:data/p3fes/native_movies/` on the Vita and replace the ones that are there.

## 2D art

```sh
python tools/hd/hd_pack.py extract <disc folder> originals
python tools/hd/hd_pack.py prepare originals gpu-in
```

Now upscale every numbered folder in `gpu-in` to a folder of the same name in `gpu-out`:

```sh
# Linux, macOS, Git Bash
for f in gpu-in/*/; do n=$(basename "$f"); mkdir -p gpu-out/$n; realesrgan-ncnn-vulkan -i gpu-in/$n -o gpu-out/$n -n realesr-animevideov3 -s 2 -f png; done
```

```bat
rem Windows command prompt
for /D %f in (gpu-in\*) do mkdir gpu-out\%~nxf & realesrgan-ncnn-vulkan -i %f -o gpu-out\%~nxf -n realesr-animevideov3 -s 2 -f png
```

And make the pack:

```sh
python tools/hd/hd_pack.py pack originals gpu-out cache hd
```

Copy `hd.idx` and `hd.pak` from the folder `hd` to `ux0:data/p3fes/`. The game finds them at the next start. To go back, delete the two files.
