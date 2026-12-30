# Technical notes

For playing the game see [README.md](README.md). This file is for building the port and finding your way around the repository.

## Building

What a build needs: this repository, your disc image, and

| Tool | Version used |
|---|---|
| LLVM (clang++, lld) | 23.1.4 |
| CMake | 4.4.3 |
| Ninja | 1.13.2 |
| Vulkan SDK (headers, glslc, spirv-cross) | 1.4.363.0 |
| Windows SDK (its libraries, fxc) | 10.0.26100.0 |
| Python | 3.14 |

1. The game's program from your disc: start a built or released `speed.exe` once and install, or copy `SLUS_203.62` out of the disc image.
2. Generate the C++ from it:

   ```
   python tools/recomp/gen.py --elf <path>\SLUS_203.62 --hooks recomp/renderer/game/hooks.txt --out work/recomp/gen_nr2
   ```

   `hooks.txt` names the game's functions that the renderer answers itself. The PS2's sound driver, a program of its second
   processor, is translated the same way, into `work/recomp/gen/`. The port plays the sound by a driver of its own
   (`recomp/runtime/sound_driver.cpp`) and takes this one only with `sound_driver=0` in hp2.ini, but a build needs both:

   ```
   python tools/recomp/gen_iop.py --irx <game folder>\data\IRX253\STREAM.IRX
   ```
3. Build:

   ```
   python recomp/renderer/build.py --game
   ```

   `speed.exe` appears in `recompwin/`; the build folder is `work/recomp2/build`. `build.py` finds the tools where their installers
   put them, else by `PATH`. SDL3 is built from `third_party/SDL3-3.4.18.tar.gz`. The Saves Manager `savestransfer.exe` is built first:
   `speed.exe` carries it and its setup puts it in the game's folder.

   Without `--game` it builds the libraries' tests and the viewer `speed2.exe` too and runs the tests. They read the game's files, so
   the game has to be installed in `recompwin/` for that.

   The game's code is laid out by `recomp/pgo/speed.profdata`: counts of what the game really runs (five demos, the menus, a race).
   It changes no result, only the speed, about a seventh less processor time. The file was written by LLVM 23's `llvm-profdata`,
   and an older clang does not read it.

The same tools give the same `speed.exe` as in Releases, and with the same disc image the first start gives the same folder.

## Layout

| Path | What |
|---|---|
| `recomp/runtime/` | the runtime: the PS2's hardware where the game needs it, sound, input, menus, the first start's setup |
| `recomp/renderer/` | the renderer, Vulkan 1.3 and Direct3D 11 (`README.md` there); `recomp/renderer/game/` joins the game to it (`README.md` there); `build.py` builds everything |
| `recomp/data/` | what the exe carries inside: the port's texts in six languages and for the Russian disc, the cursor, the README, the names of the disc's files, larger pictures of the HUD, the fonts and the logos, the driver's gestures after the finish; `recomp/data/patch/` has the patches the port applies |
| `recomp/savestransfer/` | the Saves Manager: PS2 memory cards (images, PCSX2 folder cards) and `.psu`/`.max`/`.cbs` save files to and from the port's profiles, its icon's maker and its tests (`README.md` there) |
| `recomp/symbols/` | the recompiler's table of the game's functions |
| `recomp/pgo/` | the counts the game is built by |
| `recomp/docs/` | notes on the data files, the menus, the languages, the races on a LAN and the cheat codes |
| `tools/recomp/` | the recompilers (`gen.py` for the game, `gen_iop.py` for its sound driver), the language files' source (`make_lang.py`, the Russian disc's strings in `lang_ru.py`) and the makers of the patches' tables (`make_disc_patch.py`, `make_layouts.py`, `make_traffic_patch.py`) |
| `third_party/` | SDL3's source archive |

## Credits

- [@Romalu86](https://github.com/Romalu86) - for collaboration in development, sharing DS code.
- [@vitorinii](https://github.com/vitorinii) - for reference and collaboration on netcode.
- [@ElTioRata](https://github.com/ElTioRata) & [RockeyLol](https://discord.com/users/416609502188666881) - for helping and providing
  upscaled 2D assets in game
- [@Saryx22](https://github.com/Saryx22) - for the HDR lighting: the sun, lamps, sparks and glints lighter than white, and the fix for dark patches in textures of mods
- **Gamepad layouts with the triggers** — "Trigger control mappings", a PCSX2 patch by **Silent**. It gives the gamepad four more
  layouts with the throttle and the brake on the triggers (E to H in Options > Controls > Gamepad > Layouts). The patch is
  `recomp/data/patch/SLUS-20362_1D2818AF_triggers.pnach`, as its author made it; `recomp/runtime/layouts_patch.h` is the same
  as a table, and the port applies it when the game starts.
- **Reset during a chase** — pull request 10 by **spartaque12**. On the PS2, resetting the car (Select, **R** on the keyboard)
  at any point in a pursuit is an arrest, even with every cop out of sight; with this change it is an arrest only when a cop is
  close to the car, and otherwise the chase goes on. The hook on `RealDriver::JoyHandler_ResetCar` is in
  `recomp/renderer/game/game_fixes.cpp`; `HP2_PS2RESET` brings back the PS2's rule.
- **Speed Boost for All Cars** and **Disable Catchup** (Options > Extras) — two PCSX2 patches by **Silent**: the boost a police
  car has in You're the Cop for every car and mode, and the game's Catch-up off in Quick Race and the career. The port does what
  the patches do in hooks of the same functions (`recomp/runtime/pcsettings.cpp`), switched from the menu.
- **Playable Traffic Cars** (Options > Extras) — the mod "Playable traffic cars" v1.4.1 by **379Felipe**, with thanks there to
  **Xanvier** and **nlgzrgn**. Its changes are in `recomp/runtime/traffic_patch.h` (made from the mod's patch by
  `tools/recomp/make_traffic_patch.py`), laid over the game while the switch is on.
- **Button icons** of the gamepads (Xbox, PlayStation, Nintendo) — made by **[Aero_](https://github.com/AeroWidescreen)** for
  [NFS-XtendedInput](https://github.com/xan1242/NFS-XtendedInput) (MIT license, `recomp/data/logo/PAD_ICONS_LICENSE.txt`), here with
  dark bodies and without the white rim.
- **DirectInput gamepads** — [@jackiebrown098](https://github.com/jackiebrown098) found why the port did not see them (issue 53: SDL was
  built without its DirectInput part), made it work on an arcade cabinet and gave the button mapping of the Sanwa gamepads
  (`recomp/runtime/pad.cpp`).
- **SMAA** by Jorge Jimenez and others (MIT license, `LICENSE.txt` in `recomp/renderer/render/shaders/smaa/`): the antialiasing
  shader (there) and its tables (`recomp/renderer/render/smaa_*`).
- **RCAS**, the sharpening of **AMD's** FidelityFX Super Resolution 1 (MIT license, `sharp_LICENSE.txt` in
  `recomp/renderer/render/shaders/`): Moderate and Sharp of the TAA antialiasing (`sharp.glsl` there).
- **[ps2sdk](https://github.com/ps2dev/ps2sdk)** (Academic Free License 2.0) — the sound chip's effect presets and registers, and
  **psx-spx** by Martin Korth, the description of the PlayStation's sound chip that `recomp/runtime/spu2.cpp` is written from.
- **[mymc+](https://git.sr.ht/~thestr4ng3r/mymcplus)**, **Haruhiko Okumura's** LZARI and **Mark Adler's** puff.c — the save files' formats and
  their packing in the Saves Manager (`recomp/savestransfer/`).
- **SDL3** (zlib license), for gamepads: `third_party/`.
