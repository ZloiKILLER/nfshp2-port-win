# game/: the game joined to its renderer

`recompwin/speed.exe` is the recompiled game: its code out of the disc's program (`work/recomp/gen_nr2`, made by `tools/recomp/gen.py`), its Windows side
(`recomp/runtime`), and for the picture this folder with the libraries `core`, `world`, `import` and `render`. Up to 0.18 another renderer drew it, which was
`native.cpp`, `native_vk.cpp` and `vk_d3d11.cpp` of `recomp/runtime`: comments that name these files mean that one. It is not here any more.
It draws with Vulkan 1.3 or Direct3D 11 (`hp2.ini`, `renderer=`); if the one chosen does not start, the other is taken and written there (`engine.cpp`, `start`).

## The cut

The game decides what is shown and where; its own draw calls are answered here (`hooks.txt`: `HOOK_<name>` functions). Nothing below them runs any more:
no draw lists, packets, VIF, GIF, GS registers or simulated video memory. This folder is the only one that reads the game's memory for drawing. It fills
one `render::Frame` a step and hands it to the renderer's thread (`engine.cpp`), which draws as many pictures of it as Frame Rate asks for.

| File | What |
|---|---|
| `display_frame.cpp` | The game's `eDisplayFrame` with the PS2's part left out: the order of its calls is the game's |
| `scene.*` | What was drawn in a frame, put together |
| `models.*`, `objects.*` | Solids out of the game's memory, once each; cars, drivers, props, the sky, with their places a step before |
| `track.*` | The track from the disc's files by `import/`, on a thread of its own |
| `lamps.*` | The tunnels' lamps over a car, and the roof that keeps the sun off, for its shadows |
| `views.*` | Cameras, places on the window, fog, focus, a player's half in grey |
| `pictures.*` | The game's pictures, decoded once by `recomp/runtime/native_tex.cpp` (so `data/replace` works) |
| `flat.*`, `wide.*`, `wide_rules.inc` | Everything 2D, and its places on wide pictures |
| `map_colours.*` | The minimap's marks in the player's own colours: `data/replace/minimap.ini`, read by `app/map_colours.*`; on the LAN, whose mark each is |
| `effects.*` | Smoke, sparks, rain, glows, lightning |
| `marks.*` | Tyre marks: the game's own way at Level of Detail Original; at Maximum seen four times as far, without steps, and 1024 sets kept, not 128 |
| `engine.*`, `screen.*` | The renderer's thread, the window, the player's settings, photographs, HDR |
| `game_fixes.cpp` | What `native.cpp` held that is not drawing: 60 steps a second, the rates of things that went by the frame, and the like |
| `steps60.cpp` | A race at 60 steps a second counted in the PS2's steps of 1/30 s: the clocks, the cops, the opponents, dust, sounds |
| `knock_over.*` | At Level of Detail Maximum 96 knocked-over things at once in a race, not 32, and none taken away for want of a place, with the room a replay's snapshots need for them; at Original and in the demos the PS2's sizes |
| `two_players.cpp` | What the split screen lacked against one player's picture: a rocket's flash, each player's own, and two gestures of the driver |
| `ferns.*` | The ferns and low bushes by the road: a car presses them down, they lie for 20 s, rise and can be pressed again (`app/pressed_plants.*`), where the game threw them up and took them away |
| `race_rules.*` | What a race is loaded with of the port's own rules, for a replay to go by the same; the BMWs' glass, where the pieces of a broken lamp or window fly from, the film of an arrest |
| `dents.cpp` | Dents on every racer and police car at Level of Detail Maximum; the bodies' copies lie past the PS2's 32 MB |
| `lamps_on.*` | Extras, Headlights Always On: the lamps lit on every track and in the car selection |
| `alpha_cameras.*` | Extras, Alpha Cameras: after the finish one of the disc's eleven unused close shots, or its mirror, and a shot on the 3 and on the 2 of the countdown, where walls and cars leave them room (`app/close_shots.*`) |
| `alpha_cars.*` | Extras, Extra Cars & Liveries: fourteen paints of A0.98 as further squares in the car selection |
| `alpha_editions.*` | the same row's two cars, the NFS Editions of the BMW M5 and Z8: lines 64 and 65 of the table of cars; in saves and replays the ordinary car with a paint of its own; records in `alpha_records.ini` |
| `driver_after_finish.cpp` | Alpha Cameras: the driver's eight gestures of A0.98 after the finish, glad or upset by the place (in the exe, `recomp/data/driver`) |
| `wall_echo.cpp` | The echo off walls, left and right apart: the engine's sound off posts and walls, and the tunnels' echo near a wall |
| `stand_ins.cpp`, `old_file.h` | What the game calls of the PS2's own drawing, and the Windows side of the picture |
| `addresses.txt`, `make_addresses.py` | Names of the game's functions and variables to addresses, out of a table of the retail program's symbols |

Rules that need no game to be tried are in `../app/` and have their tests there: `light_rules` and `glows` (the viewer uses them too), `tyre_marks`, `camera_focus`
(how a camera's focus softens), `pressed_plants` (when and how far), `picture_box` (the picture's place on a window of another shape), `car_shade` (the plain shade as it lies on the ground), `last_places`
(what was where a step before: cars that blink or stand at two places, things of one kind, strips; when another camera takes over), `squares_before` (the same for the
letters of a text and the marks of the map).

## Build

    python build.py --game               the game alone; without --game: all tests and the gate as well

After a change of `hooks.txt` the game's code has to be made again:

    python tools/recomp/gen.py --elf <SLUS_203.62> --out work/recomp/gen_nr2 --hooks recomp/renderer/game/hooks.txt

Never without `--out` and `--hooks`. The sound's program is made once, by `tools/recomp/gen_iop.py`, into `work/recomp/gen`.

`savestransfer.exe` (`recomp/savestransfer`) and the checks of the menus' translations (`tools/recomp/check_lang.py`) and of the addresses the game is called at (`tools/recomp/check_calls.py`) are parts of the same build. `speed.pdb` and `speed.map`
stay in the build folder. The game's code is built by the counts of `recomp/pgo/speed.profdata`; new ones are taken by playing a build of `build.py --count`.

## Logs

`speed.log` (the game's side, as before) and `render.log` (the renderer: card, pipelines, sizes, what it could not do), both beside the program.
