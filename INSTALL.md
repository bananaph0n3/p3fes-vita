# Installing on a PS Vita

## What you need

- A PS Vita or PS TV with custom firmware (HENkaku or Ensō), VitaShell, and **Enable Unsafe Homebrew** turned on in HENkaku Settings.
- `libshacccg.suprx`. The homebrew app ShaRKF00D can install it.
- An ISO of your own Persona 3 FES USA disc (`SLUS-21621`). For the first start, leave space for both the ISO and the files the port installs.

Translations based on the USA disc generally work. Only a Spanish undub was tested, alongside the original USA disc. PAL and Japanese discs do not work. Direct Commands, the Test Menu, and the port's question at New Game stay in English.

## Build and install

1. On 64-bit Windows 10 or 11, extract the project ZIP to a short folder path without spaces. Allow about 20 GB of free space and an internet connection for the build tools.
2. Drop your original USA ISO onto `MAKE-GAME.bat`, or start the batch file and choose the ISO. If interrupted, start it again.
3. Install `YOUR-GAME/P3FES-Vita.vpk` with VitaShell. The VPK contains no art or cutscenes.
4. Copy the ISO you want to play into `ux0:data/p3fes/`. This can be the original USA ISO or a translation based on it.
5. Start the game. The first start installs the disc files. The port sets the Vita's clock itself.

## Optional HD files

Both packs go next to the ISO in `ux0:data/p3fes/`. Build either pack on Windows with a graphics card that supports Vulkan. Use the original USA ISO to make the packs.

| Pack | How to make it |
| --- | --- |
| `P3FES-HD-Art.pak` | Run `MAKE-GAME.bat --hd-art` in Command Prompt. The pack leaves out letters and images with words. |
| `P3FES-HD-Cutscenes.pak` | Run `HD-CUTSCENES.bat`. It can take hours. Start it again after an interruption to resume. |

Copy the finished packs from `YOUR-GAME/data/p3fes/`. You can rename them as long as they end in `.pak`. The port identifies cutscenes by the `P3FC` file header and art by `P3FA`.

Without the HD cutscene pack, films use the disc's picture. Sound always comes from the disc. Supported translation subtitles still appear over HD video. If subtitles are burned into the disc picture, the HD video covers them.

## In the game

- **Direct Commands** is off by default. Press Triangle on the title menu or use the question at New Game.
- **Test Menu** is off by default. In Config, set **TEST MENU** to **ON** and select **CONFIRM**. Press L1 + R1 + Select to open it.
- Saves are in `ux0:data/p3fes/memcards/`. A copy of every save also goes into the game's normal Vita save data, where save managers such as Apollo
  find it. If you restore a save there, the game takes it over at the next start.

## Updates and problems

- To update from 1.0.0, install the new VPK and open it. Don't delete the old bubble yourself: the first start takes the HD art and cutscenes out
  of it and then removes it. Later versions install over the new one. Saves stay in both cases.
- If the game asks for a disc, check that your file is a plain `.iso` in `ux0:data/p3fes/`.
- If a Windows script stops, check `make-game/log.txt`, then try again.
- For a bug report, copy `ux0:data/p3fes/runtime.log` before restarting the game. Say what you were doing and which disc version you used.
- The installer writes `ux0:data/p3fes/runtime.cfg`. Set `PS2X_MEASURE=1` there if you need performance measurements.

## Build on Linux

With VitaSDK and the dependencies listed in `.github/workflows/release-vita.yml`, run the release script with the executable from your original USA disc.

```sh
p3fes/scripts/release/build_vita_release.sh --elf SLUS_216.21 --version v0.1.0
```

Keep your build output, ISO, and HD packs for personal use.
