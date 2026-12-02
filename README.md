# wup-retroarch

**RetroArch on the Wii U GamePad**, for [wup-homebrew](https://github.com/ravensclawx/wup-homebrew) 2.1: RetroArch
1.19.1 with its RGUI menu, and its cores loaded as it runs, as on a computer.

Get it from the Homebrew Menu's **App Store** (+). It comes with its cores:

| Core | Plays | Files |
|---|---|---|
| Gambatte | Game Boy, Game Boy Color | `.gb` `.gbc` |
| QuickNES | NES, Famicom | `.nes` |

Copy your games to `/apps/retroarch/roms` over File Sharing, then **Load Content**: RetroArch picks the core from the
file.

## Controls

| | |
|---|---|
| D-pad, sticks | move; the menu |
| A / B | confirm / back in the menu; the game's A and B |
| + / − | Start / Select |
| L, R, ZL, ZR, X, Y | the game's (Gambatte: ZR fast-forwards) |
| Home | the Quick Menu over a game; with no game, back to the Homebrew Menu |

## Where things are

Everything of RetroArch's is in its own folder, `/apps/retroarch/`:

| | |
|---|---|
| `roms/` | your games |
| `cores/` | the cores (`*_libretro.so`) |
| `info/` | their info files (names, systems, file types) |
| `saves/`, `states/` | battery saves and save states |
| `retroarch.cfg` | RetroArch's settings |
| `logs/abort.txt` | left behind if RetroArch or a core gives up: what, where, and the memory free |

## How it's made

The GamePad is an ARM9 at 108 MHz with no floating-point unit and 4 MB of RAM, about 1.7 MB of it RetroArch's heap.
RetroArch and the cores are fetched at pinned versions and built unmodified except for what `gen.py` applies, each
change a small checked edit in `#ifdef __WUP__`:

- **Drivers** (`src/wup_drivers.c`): video on the pad's 8-bit screen through a palette that fills as colours appear
  (half the memory and the writes of RGB565: the rest of that screen's memory is heap), integer scaling with word
  stores, adaptive vsync; audio into libwup's ring; the controller with a built-in profile; the platform.
- **Cores as libraries**: each core is an ARM ELF shared object (`cores/*/app.cfg`, `shared = yes`), loaded with
  libwup's `dlopen`. RetroArch is built with `HAVE_DYNAMIC` and exports its C library and runtimes to them.
- **Speed**: RetroArch's audio path made integer (it converted every sample to float and back); Gambatte's integer
  filter; a core's name read from its info file instead of loading it twice.
- **Memory**: path buffers the size of the pad's paths (fourteen were 8 KB each), RGUI's background drawn rather
  than kept, tables sized by their entries. A ROM is read from its file straight into the core's memory, never held
  twice; Gambatte pages a ROM that does not fit (bank 0 resident, the rest through 16 KB slots).
- QuickNES leaves out mapper 85 (VRC7: two Japanese games) and its sound chip's tables.

## Building

    python3 ../libwup/tools/wupbuild.py .          # RetroArch and its cores -> build/apps/

next to a checkout of wup-homebrew (`../libwup`). `python3 ../wup-homebrew/menu/tools/mkrepo.py .` makes the App Store
package: RetroArch, the cores and their info files at their places on the pad.

## Licences

RetroArch: GPL-3.0-or-later (this repository's licence). Gambatte: GPL-2.0. QuickNES: LGPL-2.1-or-later. The core
info files: MIT (libretro-core-info). No games are included.
