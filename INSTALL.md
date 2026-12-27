# Installing on a PS Vita

## You need

- A PS Vita or PS TV with custom firmware (HENkaku or Ensō) and [VitaShell](https://github.com/TheOfficialFloW/VitaShell)
- `libshacccg.suprx`, the shader compiler that many homebrew games use. If you don't have it, the homebrew app ShaRKF00D installs it for you.
- About 6 GB free on `ux0:`
- **Your own copy** of Persona 3 FES for PS2, USA version, `SLUS-21621`, as an ISO. Other regions don't work.

Recommended: the plugin **CapUnlocker** in the `*KERNEL` part of your taiHEN config. It opens the Vita's fourth processor core to the port, which
helps in Tartarus and in fights. The port runs without it.

## 1. Get the VPK

There is no download in this repository yet. Build it from your own disc, see [Building](#building).

Copy the `.vpk` file to the Vita with VitaShell and install it there.

## 2. Prepare the game's files

1. On a PC, open frangarcj's **[data tool](https://frangarcj.github.io/p3fes-recompiled/)** in Chrome or Edge.
2. Pick your ISO and save the zip. It is made inside your browser, and nothing is uploaded.
3. Extract the zip to the root of `ux0:`. You should then have the folder `ux0:data/p3fes/`.

## 3. Settings for this fork

Open `ux0:data/p3fes/runtime.cfg` in a text editor and add these two lines. They put the sound chip's work on a core of its own:

```
PS2X_IOP_THREAD=1
PS2X_VITA_IOP_CORE=3
```

## 4. Play

Start the game from the Vita's home screen. The first start takes longer than later ones.

| In the game | |
|---|---|
| Direct party control | TRIANGLE on the title menu, or the question in New Game. Off by default. |
| Test menu | Config, TEST MENU, ON, then CONFIRM. Open it with L1 + R1 + SELECT. Off by default. |

Your saves are in `ux0:data/p3fes/memcards/`. Keep a copy of that folder: this is still in testing.

## 5. Optional: HD art and cutscenes

They are separate files that you make from your own disc. See [tools/hd](tools/hd/README.md).

## Updating

Install the new VPK over the old one. Your saves and the game's files stay.

## Something went wrong?

- **Error about `libshacccg.suprx`:** see the list at the top.
- **Black screen or a stop at the start:** check that `ux0:data/p3fes/` holds `SLUS_216.21`, `DATA.CVM`, `BTL.CVM`, `BGM.CVM`, `SYSTEM.CNF` and `LIB31/`.
- **Reporting a bug:** attach `ux0:data/p3fes/runtime.log`, and say what you were doing and which Vita and firmware you have. The log is written anew at
  every start, so copy it first.

## Building

You need Linux (or WSL), [VitaSDK](https://vitasdk.org/) and the file `SLUS_216.21` from your own disc. The versions of VitaSDK, vitaShaRK and
vitaGL that fit, with the patches for vitaGL, are listed in [release-vita.yml](.github/workflows/release-vita.yml). With those installed:

```sh
p3fes/scripts/release/build_vita_release.sh --elf /path/to/SLUS_216.21 --version v0.1.0
```

The VPK is then in `dist/`. The first build takes a few hours. **Don't share it:** it holds the game's program, translated for the Vita.
