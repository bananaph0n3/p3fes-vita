<div align="center">

<img src="p3fes/branding/p3fes-vita-poster.png" alt="Persona 3 FES running natively on PS Vita. 30 fps in town, in Tartarus and in fights. Playable start to finish. HD 2D art, HD cutscenes, direct party control, 2x MSAA, 16:9." width="70%">

# Persona 3 FES on PS Vita

**A native port of the PlayStation 2 game, tuned on a real PS Vita. No emulator.**

![Platform](https://img.shields.io/badge/platform-PS%20Vita-1b8cff)
![Based on](https://img.shields.io/badge/based%20on-p3fes--recompiled-17a35b)
![Status](https://img.shields.io/badge/status-playable%2C%20in%20testing-e0a020)
![License](https://img.shields.io/badge/license-GPL--3.0-555)

</div>

> [!IMPORTANT]
> There are no game files here. You need **your own copy** of Persona 3 FES, NTSC-U, `SLUS-21621`.

## Where this comes from

This is a fork, and it stands on other people's work:

- **[p3fes-recompiled](https://github.com/frangarcj/p3fes-recompiled) by frangarcj** turned the game's code into C++, got it running on PC and Vita, and
  started the Vita renderer, the native music and movies, and the widescreen layout.
- **[PS2Recomp](https://github.com/ran-j/PS2Recomp) by ran-j and contributors** is the recompiler and runtime under it.

What this fork adds is the work that came after that first Vita version: making it run at speed on the real console, fixing
what broke in play, and a few options the original never had. The original README is kept in
[UPSTREAM_README.md](UPSTREAM_README.md), with the technical background, build steps and full credits.

## Speed on the real console

The PS2 game runs its 3D scenes at 30 frames per second, so 30 is the goal.

The full moon nights are the heaviest parts of the story, with crowded scenes and big fights. These are averages from logs
recorded on a PS Vita.

| Night | Average fps | | Night | Average fps |
|---|:---:|---|---|:---:|
| April 9 | 29.2 | | October 4 | 29.4 |
| May 9 | 29.5 | | November 3 | 29.8 |
| June 8 | 29.6 | | December 2 | 29.2 |
| July 7 | 29.7 | | December 31 | 29.9 |
| August 6 | 29.6 | | January 31 | 29.7 |
| September 5 | 29.6 | | | |

<sub>Each night was measured with the build of that day, played by the port's own test bot. January 31 covers the last fight
only. Loading screens are included, and short dips below these averages still happen.</sub>

Some places before and after, on the same console:

| Place | Before | After |
|---|:---:|:---:|
| School, 2nd floor hallway by day | 19 fps | 30 fps |
| School lobby by day, without a crowd | 25 fps | 30 fps |
| Tartarus, floor 215 | 23 to 30 fps | 28 to 30 fps |

[Video Showcase](https://youtu.be/bQiiX6mrYFQ)
## What is new in this fork

**Picture**
- **HD 2D art.** An optional pack with 5,457 upscaled images: menus, portraits, letters, HUD. You make it from your own disc.
- **HD cutscenes.** All 41 movies upscaled to the Vita's 960 × 544, also made from your own disc.
- **2x MSAA** for smoother 3D edges.
- Characters, shadows, effects and menus are sent to the Vita's graphics chip in batches instead of one part at a time.
- Many fixes to what sits where in 16:9: party panels, dialogue boxes, cut-ins, the calendar, battle results.
- Frames are paced evenly, so motion looks steadier at the same frame rate.

**Sound**
- Story voices, battle lines and sound effects play natively. The guest sound code used to cost up to a third of a frame.

**Play**
- **Direct party control (optional).** Give every party member their own orders, from a new "Direct Commands" entry in
  Tactics. The game asks when you start a New Game, and you can switch it with TRIANGLE on the title menu. The original
  has no direct control, and that stays the default.
- A fight that could hang for good, and story scenes that froze on certain sounds, are fixed.

**Testing**
- A story bot inside the port plays the game by itself, keeps a log per day, and restarts from its last save.
- A test menu jumps to places, scenes and fights. It is **off by default**, so it can't get in the way of a normal game. To
  use it, set TEST MENU to ON in the game's Config, choose CONFIRM, then press L1 + R1 + SELECT.

## What to expect

*The Journey* is playable from the first day to the credits. The story bot played it through in an emulator, saw the ending
and saved the clear data. It needed a hand a few times, and it skipped past the night of January 31, so that last fight was
run separately on a real Vita.

- [x] Title screen, New Game, saving and loading
- [x] School, dorm, city, Tartarus and battles
- [x] *The Journey*, first day to credits (story bot, in an emulator)
- [x] All eleven full moon nights run and measured on a real Vita (the last one: its fight)
- [ ] The same run by a person, all on a Vita
- [ ] *The Answer*, played start to finish
- [ ] Every skill and persona checked for speed and looks
- [ ] A download for this fork

Known rough edges: the heaviest group skills can still drop frames, and a few short hitches remain when scenes load.

## Installing

See **[INSTALL.md](INSTALL.md)**. In short: a Vita with custom firmware, about 6 GB of space, and your own USA disc (`SLUS-21621`). There is no
ready-made package here yet, so for now you build it from your own disc.

The HD art and cutscenes are optional and separate. You make them from your own disc with the scripts in [tools/hd](tools/hd/README.md).

## Credits

- **frangarcj** for [p3fes-recompiled](https://github.com/frangarcj/p3fes-recompiled), which this is a fork of.
- **ran-j** and contributors for [PS2Recomp](https://github.com/ran-j/PS2Recomp).
- **Rinnegatamante** for vitaGL, vitaShaRK and librw-vita.
- **Alexankitty**, whose "Direct Commands" mod gave the idea for direct party control, and **TGE** for the older cheat. The
  code here was written from scratch.
- Everyone listed in the [original credits](UPSTREAM_README.md#credits), including the PCSX2 team and the authors of the
  Persona 3 FES and Persona 4 decompilations.

Most of this fork's code was written with AI assistants (Claude, Codex and Gemini) and tested by hand on a real PS Vita.

---

*Persona 3 FES* is © ATLUS / SEGA. This is an unofficial, non-commercial fan project, not affiliated with or endorsed by
ATLUS or SEGA. Licensed under [GPL-3.0](LICENSE).
