# recomp/renderer

Two programs share these libraries. `recompwin/speed.exe` is the game, drawn by `render/`: see `game/README.md`. `speed2.exe`, a
viewer of tracks and cars, came first and stays in the build folder as a way to look at a picture without the game. The rest of this page is about the
libraries and the viewer.

The game's new program: 64-bit, Vulkan 1.3 or Direct3D 11. The console exists in one folder, `import/`, which turns the disc's files into the plain
descriptions of `world/`; nothing else knows it was there. `check/` holds that line at every build, without a list of exceptions.

## Folders

| Folder | What | May include |
|---|---|---|
| `core/` | maths, names, log, threads, files, pictures (PNG), tests | core |
| `world/` | what a track, a car, a sound is: data, no behaviour | core, world |
| `import/` | the disc's files to `world/`; namespace `disc` (`import` is a word of the language) | core, world, import |
| `render/` | draws a `Frame`; `render/shaders/` | core, world, render |
| `audio/` | the mixer | core, world, audio |
| `platform/` | window, input, clock, sound device, settings file; the only place with system headers, but for `render/vulkan/surface_windows.cpp` and `render/d3d11/` | core, platform |
| `app/` | the program: puts the others together | all; of import only `import/*.h` |
| `game/` | the game joined to `render/`; the only folder that knows the recompiled program, and outside the gate for that | all, `recomp/runtime` |
| `check/` | the gate: `no_ps2.py` reads the source and the finished program, `build_inputs.py` asks the build what it was made of; and the copy of the program | |

## Libraries

`import_common`, `import_world`, `import_car`, `import_screens`, `import_sound`, `core`, `world`, `render`, `audio`, `platform`, `app`; the
programs are `speed2` and `speed2_check`. The headers the others build on are `world/*.h`, `import/*.h`, `render/frame.h`, `render/settings.h`,
`render/renderer.h`, `render/visibility.h`, `platform/*.h` and `audio/*.h`: a change there touches several libraries, so make it in one go and run
all tests.

## Build

    python build.py                      everything, all tests, the gate, and the game into recompwin/
    python build.py --game               the game alone, without tests
    python build.py render               one library, its test and the gate over its folder
    python build.py --no-tests           everything but the tests
    python build.py --android            the libraries for arm64

The tools are found by themselves where their installers put them, else by `PATH`: LLVM, CMake, Ninja, the Vulkan SDK (glslc, spirv-cross) and the Windows
SDK (fxc). The game's code has to be generated before (`game/README.md`), and the tests read the game's own files: a game installed into `recompwin/`.

The build folder is `work/recomp2/build`; `speed2.exe` there has a `speed2.ini` that points at the game's data. New `.cpp`, `test/*.cpp` and shader files are found by themselves.
A shader `solid.frag` is `render::shaders::solid_frag` in `render/shaders.h`; shared parts are `.glsl` files. `speed2_check.exe` is the
same program with all addresses below 4 GB taken away before its first line, and an owner demanded for every block of memory above 16 MB
(`core/big_block.h`: the owners are a list, a new one is added there). The tests run it: its own `--selftest`, and a 3840x2160 picture of a track
shown after another one.

**The gate** cannot read minds. It knows words, scales, includes, casts and files of an unknown kind, and that everything the compiler took in is
in this folder or belongs to the system. One block of memory with offsets into it, a command list under an innocent name, the importer called in the
middle of a race, an old limit written as a bare number: these it cannot see. The first is what `speed2_check.exe` is for, the others need a reader.
Its description says the same.

A file `*_windows.cpp`, `*_android.cpp` or in a folder `windows/`, `android/` is built for that system alone. Everything else must build for both:
no system headers, no x86 instructions without the NEON ones beside them.

Tests are plain programs: `CHECK(...)` of `core/testing.h`, `TEST_DATA` is the game's data folder, `TEST_OUTPUT` a folder to write to.

## Two ways to the card

What is drawn, in which order and with which shaders is written once, in `render/` and `render/shaders/`. It speaks to a card through `render/card/`
(`Commands`, `Memory`, `Copies`, `TextureTable`, `Window`, `DrawnFrame`), and `render/pipes.inc` lists every pipe with its states. Two folders answer:
`render/vulkan/` and `render/d3d11/`. A change of a pass or a shader reaches both; a new call of the card is to be written in both.

`CardTraits` says where they differ. Direct3D 11 has no array of all pictures and no many-draws command that counts for itself, so there:
- pictures of one size and kind lie in piles, and a draw sees a window of twelve piles (`TextureWindow`, `PAGES` in the shaders);
- a compute shader copies the triangles of the seen things of a bucket into one list, which one command draws (`gather.*`, `cull_emit_merged.glsl`, `MERGED`).
  A mesh may have 2^18 vertices for that, a row 2^14 draws.

The shaders of Direct3D 11 are made of the same GLSL at the build: `tools/direct3d_shaders.py`, spirv-cross and fxc. A fragment shader must take its input in
the shape its vertex shader gives it (`joined` there). `firstbithigh` of fxc is unsigned: no arithmetic below zero on `findMSB` before a clamp (`ao.frag`).

`test_render` draws every picture by both ways on every card and compares them; `test_render vulkan` or `direct3d11` takes one, `test_render cards` only what a
card is asked for by itself (two seconds). The viewer: `--by`.

Nothing is decided by a card's maker where it can be measured: `render/card/level_check.h` reads a picture of known levels through the player's filter when the
renderer starts and when the filter is changed, and corrects what the card shows too small.

## Conventions

**Units.** Metres, seconds, radians, Hz. Names say so where it could be doubted (`fade_in_seconds`).

**Axes.** Right-handed, z up. A car's own space: x forward, y left, z up, the origin on the ground below its middle as the data has it. A heading of 0
looks along x and grows from x towards y, to the left. Wheels: 0 front left, 1 front right, 2 rear right, 3 rear left.

**Matrices.** Column vectors: `(a * b) * v == a * (b * v)`. In memory a matrix is its columns one after another, as GLSL's `mat4`. Placements are
`core::Affine`: three axes and an origin. A placement may mirror (`determinant` below 0): the triangles' winding turns with it.

**Camera.** `world/camera.h` has the only functions that make a camera into matrices. View space: x right, y down, z ahead. Clip space is Vulkan's, with
depth 1 at the near plane and 0 at the far one: clear to 0, compare with greater, 32-bit float.

**Triangles.** Counter-clockwise from the front, which is `VK_FRONT_FACE_COUNTER_CLOCKWISE` with the camera above. The game draws both sides of
everything: do not cull by winding unless a material or a mesh is known to be closed.

**Pictures.** Rows from the top, v down, 0..1 over the picture. RGBA, a byte each, alpha 255 is all of it, colours not multiplied by alpha.

**Colours.** Numbers from 0 to 1; vertex colours, tints and lights may go up to 2, which doubles what they fall on. The game's look is made by blending
and lighting in display values, not in linear light: pictures are read as `R8G8B8A8_UNORM`, never `_SRGB`, sums are clamped to 1 where the
game's were, and the world is drawn, blended and fogged in that space. Only HDR output converts, at the very end.

**Reflections.** Six small pictures round the car a player's camera follows, a cube for each player (`Surroundings`), and paint and glass look into it
(`shaders/around.glsl`). They look 32 metres far, as the game's, the sky apart (`View::farthest`); on High as far as the eye.
High works the direction out in every pixel. Below it the place is worked out at the triangles' corners and laid between them as the game's round picture has it, so
the reflection keeps to the panels of the body. A showroom has the game's own round picture instead (`Frame::surroundings`).

**Fog.** `world::fog_cover` and `render/shaders/fog.glsl` are the same sum. It has no steps. The sky is under all of it.

**Wet roads.** A puddle is a hole in the ground: under it lie the trees upside down and the sky, over it a see-through road that writes depth. The game draws
whatever is see-through and not sorted by distance (`Material::sorted`) with the solid world, and so does the renderer (`Part::see_through_world`): first the
sky, for it shows through, then these, then ambient occlusion, the cars and the shadows. So the shade of a car lies on a puddle as on the road beside it, and
fog covers the puddle with all that shows through it by how far the puddle is (`PlayerView::air`). The sun's shine of a wet road is a surface of its own over
it, a black picture whose alpha is the gloss map (`Pipe::road_added`).

**Sizes on the screen.** A model's LOD goes by `world::seen_size`, a part of half the picture's height, and so does the size of a lamp's glow: no
resolution in it. What the disc tells in pixels of the old picture is converted in `import/common/seen_pixels.h`.

**Quads.** Pixels of the window, the origin at its top left, y down. The program lays the menus out; the renderer knows no other unit.

**Two moments.** The world moves 60 times a second, pictures are drawn at any rate between two steps. Everything that moves therefore comes twice in a
`render::Frame`: as it was at the step before and as it is. A camera that jumped has `cut`, an instance that jumped has `jumped`.

**Things that change by the clock.** The disc has them in few steps: water 6 to 20 pictures a second, flags 30 pages, windmills and propellers 30 places.
Water gets its pictures in between when the track is loaded (`LibraryBuilder::add_pictures_between`, `Material::in_between`), one for each step of the
world; a flag's cloth is made on the card for each picture (`cloth.comp`); a turning thing goes from place to place in each picture, and a round whose
last place is its first again leaves that one out (`frames_of_a_round`). `Frame::animation_step` above 0 is the original: none of this. Lamps, signs and
arrows blink as they are. What scrolls (seas, clouds, falls) goes evenly with either.

At a change a surface gets another image and stays all else that its own picture's record says: the pictures of one round are marked differently for how they
lie (repeated or stretched from the edge), and those marks do not count. A surface may wear any picture of the round and starts from it: four lamps with one
each are a running light (`LibraryBuilder::add_change`). The water of 21 to 26 goes by the clock that a pause does not stop (`pictures_in_real_time`).

**No cars in the shade.** Ambient occlusion reads the depth of the world without cars (`InstanceFlag::no_ao`, `render::Depth::world`). It is an order of
drawing, not a fix afterwards.

**Shaders.** Small and separate, one a material class. No shader does light, sun shadow and fog together, and none loops over cars: a car's shadow is a
box of its own.

**Numbers of things.** An id of `world/ids.h` is a place in one library. A `core::Key` goes stale when its object is removed. Pointers are never cut to
32 bits and never made of a base and an offset; files and mapped memory go through `core/bytes.h`.

**Errors.** `core::Result<T>` across a library's border, no exceptions. What the importers do not know is an error with a name, not a guess.

**Loading.** `disc::Loading` holds the files' blocks and drops them when it ends. After that the program uses `import/` only through the streams of
`import/sounds.h` and `import/movies.h`.

**Settings.** One file, `speed2.ini`, read by `platform/settings_file.h`. The environment is not read.

**Style.** C++20, one job a file, short English comments that say why. Types `LikeThis`, functions and variables `like_this`, constants `kLikeThis`,
members `like_this_`.

## Facts of the data worth knowing

- A track's file holds models that no section places, and their pictures are on no part of the disc. Convert the placed ones only.
- The game takes the first pack that has a picture of a name; the last one found moves to the front. The same name may be another picture on another track.
- Sections 90 to 99 are drawn from every zone, 100 and above only where a zone names them.
- A road's shine picture is laid with the road picture's own uv.
- The bits a scenery instance is left out by: 1 split screen (for speed alone: not heeded here), 4 driving backward, 8 driving forward,
  0x200 already placed in the world, 0x100 lifted by 2 m in the pictures of a car's surroundings (world::InstanceFlag::raised_in_reflection).
- Smaller levels are on the disc for most pictures and are used as they are; a replaced picture gets its own.
- A region's fog is told in steps of the console's depth, 4096 of its depths each (`import/world/fog_curve.cpp`): it begins 4 to 8 m ahead. What is
  nearer than 4 m counts as being there; only with the Heavy Fog cheat there is fog that near.
- Which car a folder of `CARS` holds is told by the folder: the names inside are not always its own (CHALLENGE's are another car's).
