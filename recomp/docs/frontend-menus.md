# The game's menus (Flailer UI) and the port's own items

How the menus of this disc (SLUS_203.62, NTSC) are built, and how the port adds its own to them.
Code: `recomp/runtime/pcmenu.{h,cpp}` (the mechanism), `pcsettings.cpp` (the PC settings),
`pcconfig.{h,cpp}` (`hp2.ini`). The format is taken apart in `work/ref/NFSHP2-3DS/docs/formats/flailer-*.md`
(the addresses there are PAL / demo ones; everywhere below they are the US retail's).

## How the game's menus are built

- The whole interface is Flailer data in `FRONTEND\FRONTB.BUN` (project `255842fd`, 41 screens; also
  `GLOBALB`, `INGAMEB`). A screen is a list of objects: **text** (`FlailerTextChunk`, a string and a
  `LanguageID` in `FE_*.BIN`) and **bitmap**. In memory these are linked lists: the projects are a `bTList` at
  `gp-22424`, a project has its `ScreenList` (+12), a screen its `ObjectList` (+32); a node has `Next/Prev` at the start
  of its payload, and an empty list points to itself. The retail's object offsets are at the start of `pcmenu.cpp`.
- A menu item is a text object named `MENUITEM_n` (n = 0..15); there are no other tables. The menu is built anew on
  every activation of the screen (`FlailerScreen::Activate`); the navigation, the orange highlight and the Up/Down sound
  are done by the shared code of `FlailerMenu`.
- A screen's behaviour is a C++ class; its `Callback(msg, data)` is registered in a `FlailerScreenConfig`
  (the screen's name for `ChangeToScreen`, the callback, the hash of the Flailer screen). The configs are built by
  `__17FlailerScreenList` (0x16c218) from the list at `gp-21272`. `msg`: `ScreenMessage` from
  `work/ccc/types.cpp` (1 SELECT, 4 HIGHLIGHT, 6/7 PAD_LEFT/RIGHT, 11 ACTIVATE, 12 UNACTIVATE,
  18 TICK); `data` is `ScreenCallbackData {ItemHash, Port, Param, Noise}`; `Noise` is the sound (1 Left, 2 Right).
- The Options, Audio and other screens derive from `OptionsScreenBase` (0x1f4c98): a floating hint at the bottom
  (`tAnimatedBlurb` at `this+100`), two lines `MI_OVERSCORE/MI_UNDERSCORE`, the bars `MI_n_MASK`.
  `tOptionsScreen` (ctor 0x1eebb8, `HandleEvent` 0x1eeca8, `Callback` 0x1eef00): `this+0` is the screen's
  hash, the live instance is at `gp-16888`. On NTSC its ctor hides `MENUITEM_7` ("Languages")
  through `GrayMenuItem(item, 2, screen)`.
- The values on the right (`TRACKMAP`, `UNITS`...) and the arrows `LEFT_ARROW/RIGHT_ARROW` are just objects of Display Options.
  A string can be written directly: `FlailerTextChunk::SetString` (0x140e20) clears the `LanguageID`,
  so `FE_*.BIN` need not be changed. The hint is `tAnimatedBlurb::NewText(char*)` (0x249518).

## The port's mechanism

1. **Hooks on the game's functions.** A line `hook <name>` in `recomp/runtime/hle_names.txt`; `tools/recomp/gen.py`
   keeps the recompiled body as `F_xxxxxxxx_orig` and calls `HOOK_<name>(Ctx &c, void (*orig)(Ctx &))`
   from `pcmenu.cpp`. The hook runs before, after or instead of the original. Names with `$` do not make an
   identifier, so such functions cannot be hooked. `gen.py` writes files only when they change, so a
   new hook rebuilds one piece of the code.
2. **Calls into the game from the host:** `pc_call(address, a0..a3, t0)` (saves and restores the registers).
   The addresses are in `namespace fn` in `pcmenu.cpp`.
3. **Changing the Flailer data in memory**: a hook on `LoaderFlailerChunk`, after `FRONTB` is loaded, clones the
   `OPTIONS` screen (plus the arrows and the value from `DISPLAY`) into a new screen; the memory comes from `bMalloc`
   and **is freed when `FRONTB` is unloaded** (a hook on `UnloaderFlailerChunk`), or the race crashes on a
   large allocation (the heap was left fragmented). Any new allocation in a menu frame goes only this way.
4. **Pages** (`pcmenu.h`): a `PcPage` is a screen of at most 7 rows `PcRow {label, blurb, value(), change(dir)}`.
   `pc_add_page` is called from `pc_settings_register()` before the list of screens is made. A page gets the
   hash `bStringHash("NAME_IN_CAPITALS_WITH_UNDERSCORES")` and its own `FlailerScreenConfig` with the callback
   `tOptionsScreen::Callback`, and `HandleEvent` is hooked: for a page the host handles the events
   (Select/Left/Right → `change`, Highlight → the hint and the arrows), and `TICK` goes to the game.
   Back is always the screen's message 17: with `Param` set to 0 the screen stays (`on_back`). Whether a page is the screen
   that is up is asked of `page_live()`, never by its object's address alone: the heap gives it to the next screen.
   Help shows the list of the page's config, one list for all pages, filled by the rows (`page_help`).
   `pc_options_row(label, blurb, page)`: the seventh item of Options (once "Languages") opens the page.
5. Helpers: `pc_open_page(name)` (an item that leads to another page; "Back" already works through
   the stack of screens), `pc_refresh_page()`, `pc_set_blurb(text)`, `pc_on_frame(fn)` (once a menu frame).

### How to add a screen (profiles, for example)

```cpp
PcPage &p = pc_add_page("PC Profiles", "Profiles");   // the screen's name and its title
p.rows.push_back({"Driver", "Pick the profile.",
                  [] { return current_profile_name(); },   // the value on the right (null: a row that is an action)
                  [](int dir) { next_profile(dir); }});    // dir -1/+1, 0 for an action row
pc_options_row(...) or a row of another page with pc_open_page("PC Profiles");
```
Limits: no more than 7 rows (the screen is 640x480), a row's text up to 23 characters; for a layout of your own,
clone another screen (`clone_object`/`build_page` in `pcmenu.cpp`).

## Quit Game in the main menu

The screen `NEW_MAIN_MENU` (`ae0f8aa1`, the class `NewMainMenu`) has three rows 55 apart in its data, but the game's
code finds the rows by their names: the menu takes `MENUITEM_n`, the slide-in `MENUITEM_n_GROUP` and `MI_n_MASK`,
and `SelectionSet` the table at `0x31BE40`, which already has `MI_4_MASK` and `MI_5_MASK`. So when `FRONTB` loads,
`add_exit_row` simply clones the objects of the fourth row and cuts the panel below the third row
(the memory is freed with the bundle, as for the pages). `NewMainMenu::HandleEvent` knows only rows 1..3,
so for the fourth the hook handles Highlight (the animation, the hint) and Select (`pc_ask_exit`: the question
"Leave the game?" with Quit Game and Cancel; Quit Game is `window_quit`, the same path as closing the window).
Back (message 17), which does nothing on the PS2, asks the same; the screen has an Exit hint beside Help for it, and a line in its
Help (`main_menu_help`). Triangle is a letter of many cheat codes typed on this screen; `EasterEggs` hears the buttons by its own
handlers, under the question too, and no code has Cross, so by the code they still work.

## The port's questions and messages

`pc_ask` (two buttons) and `pc_tell` (one) go through `FlailerScreenList::SummonPopup` with a screen of the port's, `PC_QUESTION`
(`bbe2ef49`). `add_question_window` makes it as `FRONTB` loads, from the game's own question (`037f3133`): the same title bar, lines and
panel in layers 16 to 19, over any menu, so nothing of the menu has to be hidden. What differs: the dark sheet is as Help's, the
panel is dense and nearly black, and there are up to eight lines, outside the group by which the game breaks a text (three lines of 25
letters). `question_place` breaks the text by words and real width and sets the window's height and place by the number of lines;
a title or a button too long for its place is made narrower. The game's own window stays as it is for the game's own questions.
Until 2026-12-31 the memory card's window (`0ce3f7ce`) was used, with its black sheet and its text off the middle (issue #133).

## Traces of the PS2 (`pcplatform.cpp`)

- **Texts.** `FE_ENGLISH` is changed once when it loads (a hook on `Loader__15LanguageManagerP6bChunk`): `kText` gives a
  new string by `LanguageID`; its entry in the ID table and the same offsets in the table of English hashes are moved
  to a copy in the guest's memory, so every reader sees the new text. On the way, "✕ START" is shortened to "✕" in the
  whole pool: it is one and the same menu button. The title screen's caption is "PRESS ENTER" or "PRESS START" by the device.
- **Icons.** The characters 0x80..0x9d are drawn from the sheet `BUTTONSOUT` (4 bits, 128x256, swizzled, the glyph table at
  `0x2f09c0`). `pc_paint_buttons` paints the whole sheet again in the guest's memory: a key is a keycap with its label in
  the game's `FONT_A`, a gamepad the coloured A/B/X/Y, LB/RB/LT/RT, the d-pad. It is called every menu frame and when the
  player's mode changes, and works only if the bindings, the device or the context changed. The game loads the textures again,
  so the change shows at once (checked).
- **Taken out of the menus.** The Controller screens with the DualShock (their row is now Controls) and Display → Calibrate Display
  (lining the picture up on a TV). The Display screen is called HUD.
- **Saves.** `saves/save.dat` beside the exe, see `work/memcard/README.md`.

## Controls

Two layouts; `pc_car_input()` (`pcmenu.cpp`) chooses between them by `Player::SetInputMode` (a hook) and the state
`CurrentGameFlowState`: the modes 2, 3, 4, 5, 7 are driving, the rest and all of the frontend are the menu.

| | Keyboard | Gamepad |
|---|---|---|
| Menu, fixed | arrows, Enter ✕, Esc △, F1 ○, Space □, Q/E L1/R1, 1/2 L2/R2, Backspace Select | d-pad, stick, A ✕, B △, Y ○ (on PlayStation as on the PS2), X □, LB/RB, LT/RT, Start, Back |
| Driving, can be changed | `key_*` in `hp2.ini`: ↑/W throttle, ↓/S brake, ←/A and →/D steering, Space handbrake, C view, Q look back, H horn, Shift boost, Z/X gears, R reset, Tab HUD | `pad_*`: RT/A throttle, LT/X brake, stick and d-pad steering, RB handbrake, Y view, LB look back, B horn, ↓ boost, L3/R3 gears, Back reset, Start pause |

Esc in a race is always the pause (on the screens inside a race Enter = ✕). In the pause Esc sends START (closes it) and △ (on a
question, "no"). The actions are labelled after the game's layout A; there is no layout screen any more. R3 ("Speed Boost")
had no binding at all before.

## The port's settings

Options: Audio, Controls, Graphics, HUD, Save/Load, Player Names, Credits. All seven rows of the screen are the port's: rows 2 and 3
open the port's pages, rows 4..7 on Select pass the game its item one number lower (`options_event`), the hints are the strings
100021..100026 of `kText`. There is no PC Settings any more.

Challenge (one screen for both modes) and You're the Cop begin with the port's own row Start Race, `MENUITEM_0`, the game's rows one down with their
numbers kept (`add_start_row`, `start_row_frame`, `menu_select` in `pcmenu.cpp`). Its Select is Players' to the game: on to the car and the track. On the rows with a value
Select is Right, the next value (`start_screen_value`), where the game went on to the cars from each of them; Setup and the screen behind it are the game's. Their Help has two
Select lines of the port's for that (`start_row_help`).

With Extras > More Challenge Modes on, Race Type has seven values, not four: Time Trial, Delivery and Tournament after the game's (`challenge_modes.cpp`,
hooks in `runtime/hle_names.txt`). They are the career's modes on top of Free Run (the first two) and Knockout: the save keeps those, hp2.ini's
`challenge_mode` which mode is meant. A race of theirs is told by the race's parameters alone (`race_mode`). Skill Level sets the target time
(`target_seconds`: the career's ten times, or the route's length at the car class's speed) and is not greyed in World Racing then. The track screen
leaves out the tracks a mode has no use for. A Tournament's setup is Knockout's with the row Races (3 to 8, `tournament_races`). The points' tables,
the results and the verdict's screen are the game's own, which it keeps for the career's game types.

The same switch makes the row Opponents of Single Race's setup go by one: 1 to 6 and Full Grid (7) in World Racing, 1, 2 and Full Grid (3) in Hot
Pursuit, None, 1 and Full Grid (2) for two players. The save knows none, one and the full grid only, so a number between is the full grid there and
`opponents_race` / `opponents_pursuit` of hp2.ini; `SetupRaceParametersAfterRaceSetup` then gets that count and the starting places behind it.

With Extras > Any Lap Count on, the track screen's lap window goes 1 to 8 one by one (`lap_count.cpp`), and its Best Total Time shows the times for all of
them. The game has lists of best times for 1 to 8 and 10 laps, nine lines for lap times, and no list for 9: hence 8. With the row Off a count the game does
not have goes back to 2 as the window opens.

The pages are made in `pcsettings.cpp` (`pc_settings_register`), each row with its help line there. All rows work at once but
Renderer, Select GPU and Playable Traffic Cars, which ask and start the game again.

| Page | Rows |
|---|---|
| Audio | Master Volume (the list's first row, 0..100 %, to the speakers only, not into `HP2_WAVOUT`), then the game's own; Audio Mode has a fourth word, 5.1 Surround, and a row Subwoofer under it, greyed in the other three modes |
| Graphics | Resolution (a page), Frame Rate, VSync, Draw Distance, Level of Detail, Reflections, Shadows, Show FPS, Advanced (a page) |
| Graphics > Resolution | Window, Resolution, Monitor, Aspect Ratio, Render Scale, Renderer, Select GPU |
| Graphics > Advanced | Antialiasing, Particles, Texture Filtering, Ambient Occlusion, Bloom, Track Animations, HDR, Brightness, Contrast, Gamma, Defaults |
| Controls | Keyboard, Gamepad, Steering Wheel, Player 2 Controls, Button Icons |
| Pause > Options > Display | Field of View, beside the game's own rows (`pcmenu.cpp`, `pcfov.cpp`) |

Audio Mode's 5.1 Surround (here and in the pause's Audio) is the game's own mode 2 with `surround=1` in hp2.ini; the profile's save keeps
the game's three modes. The sound chip then mixes its voices a second time onto the speakers round the player (`runtime/speakers.h`, `spu2.cpp`),
each by the angle the game keeps for it in `m_aVoice` (`voices_place`, `hle_iop.cpp`), between the two speakers it lies between: 30 and 110 degrees in
5.1, 30, 90 and 150 in 7.1. Straight ahead is half in the centre and half in the two beside it; music and films stay left and right, the police's
speech is the centre's, the echo is all round on its side. `audio_wasapi.cpp` opens the output with all its channels when Windows has it set to 4 or
more with a pair behind. On two speakers it sounds as Dolby Pro Logic II does. speed.log says which: `audio: the sound goes out in N channels`.

Subwoofer (`subwoofer` in hp2.ini, 1 at first) fills the bass speaker's channel with the lows of everything, below 90 Hz and at half their level; the
other speakers keep theirs. Its row is `MENUITEM_12` in Options > Audio (`add_sub_row`; `menu_row_move` puts it after `MENUITEM_8` in the menu's
order) and `MENUITEM_7` in the pause's Audio (`sub_row_add`). In the game's three modes it is greyed with `GrayMenuItem`, the menu steps over it, and
the list's mask then goes two rows (`sub_row_stepped_over`).

Master Volume is the object `MENUITEM_0`: `FlailerMenu` gathers the items 0..15, so it becomes the first. When `FRONTB` loads,
`add_master_row` moves the 26 objects of the table at `0x2b9c30` one row down, and a hook on the constructor sets the visible range
`MENUITEM_0..6` and the starting mask. Audio has its hint at `this+372`, and `this+100` is the volumes: nothing may be written there.

A trap of `gen.py`: a hook by name is silently not made if the frozen table does not give that name to the address (for functions with
`how: neighbour` and a low `ratio`). That happened with `HandleEvent__18AudioOptionsScreen`. The check: `work/recomp/gen` must have
`HOOK_<name>`, otherwise `hle_names.txt` needs the address written out.

## Gamepads (`pad.cpp`, SDL3)

SDL3 3.4.18 is in `work/ref/sdl3` and is built statically, with no sound and no video, the gamepad only. The masks stay XInput bits,
so `hp2.ini` does not depend on the device. `pad_is_playstation` looks at the gamepad's type; `icons` in `hp2.ini` and Button Icons
override it, which is needed, for example, with DS4Windows, where a DualSense shows as an Xbox pad. The icons and the menu layout
depend on the type: PlayStation as on the PS2 (✕ enter, △ back, ○ help), Xbox as on a PC (A, B, Y). On PlayStation `pc_paint_buttons` copies
the disc's original icons into the cells, and for the keyboard and Xbox it draws its own. In a key script the vk `FE` means "as if a
PlayStation gamepad".

`hp2.ini` is beside the exe (made with the defaults; `HP2_INI=<path>` for another file), and environment variables override it.
What draws is `recomp/renderer` (its README): Vulkan 1.3, or Direct3D 11 where Vulkan does not start.
Binding: a key that is taken already swaps places with the button that had it.

## Tests

- `HP2_PCGOTO="PC Graphics,700"`: on the frontend's 700th tick the game goes to the screen by itself;
  `HP2_PADSCRIPT` (see `hle_iop.cpp`): buttons; `HP2_NATIVESHOT=<file with %d>` and `HP2_NATIVESHOTN=<frames>`: shots of the renderer's
  picture; `HP2_FLDUMP=<file>`: a dump of all Flailer projects (the name, place and text of every object);
  `HP2_CAPTEST=<vk>`: a test key press while binding a key; always `HP2_INI=<test file>`
  and `HP2_MEMCARD=<test folder>`.
- `HP2_KEYSCRIPT=<file>`: the keyboard by a script through the real layouts, without the window's focus: lines
  `<frame or +N> <vk, hex> [frames]`; vk `FF` is "as if a gamepad is in use" (the icons). `HP2_PADSCRIPT` goes around
  the layouts: PS2 buttons directly. The game ignores presses during the animation of a change of screen.
- A race: the command from the task; 30 fps holds, no `FATAL`.
- A trap: bash substitutions eat `\\`, so files with backslashes are written with the Write/Edit tool.

## Not done / known

- Not checked with a real gamepad: the buttons, the stick, the sensitivity and the vibration (`scePadSetActDirect` → `SDL_RumbleGamepad`).
- Display → Player 2 Options stays: the second player is not connected (`scePadRead` of port 1 is empty, except in a test with `HP2_PAD2=1`),
  but the game still counts him.
- The screens inside a race show the driving icons, except ✕ and START; in the FINISH mode, the menu's icons.
- With `HP2_NOSOUND=1`, after going back from a race to the main menu an assert fires in `bSample::LockVoice`
  (2026-11-03, one run, some 30 s into the menu). With the real driver (`HP2_NOAUDIO=1`) the same
  path goes through, so long menu tests are better run with `HP2_NOAUDIO`.

## The mouse in the menus

`mouse_frame` in `pcmenu.cpp`, once a frame from `Tick__17FlailerScreenList`. Pointing at a row of `FlailerMenu` moves the highlight
there, a left click on a row is Enter, the right button does nothing. Everything goes as presses through `window_pad`, so the choice, the
sound and the skipping of grey rows are done by the game's code.
On screens without `FlailerMenu` rows (the car choice, the event tree) there is no pointing, and a click works as Enter. Value arrows:
only the objects `LEFT_ARROW` and `RIGHT_ARROW`; `LEFT_ARROW_SELECT` and the others are not handled yet.
An object's coordinates are in 640x480; on the screen `x * 0.8`, the middle of a row `y * 448 / 480 + 15` (measured on shots of Options and
the pause).
The pointer shows while the player is not driving. `data\ui\cursor.cur` or `data\ui\cursor.ani` replaces the Windows arrow.
A check without a person: `HP2_MOUSESCRIPT=<file>`, lines `<frame> <x> <y> [1 pressed]` in 512x448 coordinates.

## The pause menu

`center_pause_menu`: on the screen `605d2bf1` everything but the darkening is moved by -90 in X, and the logo is centred over the panel.
`HP2_NATIVEEXACT=1` turns it off. The other screens inside the pause are unchanged.

## The event tree's background (issue 39)

The menus' background animation (`tGlobalBackgroundAnimation`, FlailerScreenList +456) takes a random texture of its list at every
screen change and every 50 s; the list is GRID_BLUEPRINT1/2. On the event tree (Championship / Ultimate Racer) the game's
`tCarLogoAnimation::SetEvent` (0x1f8e18) also adds the event's CARLOGO_ textures, and `ChangeToScreen` activates the screen before
it resets the background, so a car logo could slide through the left grid instead of a blueprint (one time in three with a one-car
event; on the PS2 too). `HOOK_SetEvent__17tCarLogoAnimationP9EventInfo` (`pcmenu.cpp`) puts the list back to the two blueprints
after the call; the logo over the map is untouched.
