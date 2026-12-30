Need for Speed: Hot Pursuit 2 - Windows port

INSTALLING
  You need your own copy of the game: Need for Speed: Hot Pursuit 2 for PlayStation 2, USA (SLUS-20362), Europe (SLES-50731, v1.00 or v2.00), Asia (SLPM-65181) or Korea (SLPM-67527),
  or one of two Russian translations (made from the USA disc, and Alex Lee's from the Europe v1.00 disc),
  as a disc image (.iso) or as the disc itself in a DVD drive.
  Start the downloaded speed.exe and choose Install. It asks for the disc image (Browse) or takes the disc from the drive (From drive),
  and for the folder to install into (any folder you like), and puts everything the game needs there (about 3 GB). The disc is only read.
  Then the game starts.

UPDATING
  Start the new speed.exe (anywhere but in the game's folder) and choose Update. It asks for the folder the game is installed in and
  replaces the program and the port's own files there. Your settings, saves and replays stay as they are; no disc is needed.

RUNNING
  Start speed.exe in the game's folder (or the shortcut on the desktop). The folder can be moved anywhere: the game needs nothing outside it.
  Profiles: the game asks at every start. Each is a folder of saves\ with its save.dat and controls.ini.
  Two players: Hot Pursuit > Challenge > Players.

RACES ON YOUR OWN NETWORK (Multiplayer > LAN)
  Up to 8 players, each with the port on a computer of their own, all with the same speed.exe. One player chooses Host Game, types a
  name for the session, sets the race and chooses Start Host; the others choose Join Game. When Windows asks about the firewall, the
  host allows private networks. If the session is not in the list, choose TCP/IP connection and type the host's address (Your address on
  the host's LAN page). The race is its host's: when the host quits it, it is over for everybody and all are back in the lobby.
  Race Type: Single Race; Hot Pursuit, with the police after everybody (up to 6 players); Be the Cop, one or two players are the police
  and stop the others (up to 7 players); Knockout, race after race, the last of each is out; Lap Knockout, the last of each lap is out;
  Tournament, 3 to 8 races with points.
  The host sets the rest too, on the Host Game page or in the lobby's Race settings, the same for everybody: track, direction, laps,
  Car Restrictions (All, the game's own Class 1 to 5, NFS Editions, Police), Car for all, Damage, Traffic (the same cars on the road for
  all) and, in Knockout, Lap Knockout and Tournament, Police. Computer Racers adds the computer's cars to a race of any type; Computer
  Skill says how good they are, and with Catch-up they wait for you when ahead and hurry when behind. On the map the police is blue,
  other players are light blue, the computer's racers are green. To drive traffic cars, every player turns on Options > Extras >
  Playable Traffic Cars; they are then in the class All.
  Extras, on the same pages: Extra Cars & Liveries, Speed Boost (4 seconds, then 6 seconds until the next one), Handling (Players choose,
  Classic or Extreme), Collisions (Off: the players' cars go through each other), Effect (the game's and Photo Mode's) and Filter
  (Photo Mode's). Your own settings are back after the race. Zone Freeze, Zone Zoom and the Jump Camera are off in such races.

SAVES FROM A PS2 OR AN EMULATOR (savestransfer.exe)
  The Saves Manager in the game's folder moves saves between the port and PS2 memory cards. It reads PCSX2's memory cards by itself,
  and other cards and save files you add or drop on its window: memory card images .ps2 and .mcd (PCSX2, AetherSX2, NetherSX2),
  PCSX2 folder cards, and .psu, .max and .cbs save files. Saves of every disc the port installs from are taken.
  Import: choose a save, type a name, press Import as new profile. It becomes a new profile; profiles you have are never changed.
  Export: choose a profile, press Export to a card or file..., choose the disc the card is played with and where the save goes
  (a card image, a folder card, or a .psu, .max or .cbs file). It is written as the game writes it, with its icon.
  Delete from card... takes a save off a card. Before a card image is changed, its copy as it was is kept beside it (.bak).
  Help in its window has the details. Close PCSX2, or eject the card, before writing on a card.

SETTINGS
  Options > Graphics   frame rate (30, 60, or one of the monitor's own rates above 60; above 60 the race still runs at 60
                       with pictures drawn between its frames; fullscreen sets the monitor to the rate chosen, 30 and 60
                       to 60 Hz, and gives it back on Alt+Tab and at the end; a window keeps the desktop's rate),
                       draw distance (Original, Advanced: twice as far, High: four times, Maximum: six times),
                       level of detail (Original: as on the PS2; Maximum: scenery and cars at their most detailed models at any
                       distance, wheels that blur as they spin, and up to 96 knocked-over things lying in a race where the PS2
                       has room for 32, and dents on every racer and police car, not yours alone; those two change with
                       the next track loaded),
                       reflections, shadows (PS2, or Optimized, High, Very High: in a race the car's own outline from the sun,
                       each finer than the one before; at Very High a car's side mirrors shade its body too, but not
                       while you look from the cockpit), frame counter
                       Resolution: window mode, resolution (in fullscreen too: the picture is fitted to the monitor
                       and keeps its shape; ultrawide ones, 21:9 and 32:9, are there too), monitor (the screen the game is shown on),
                       aspect ratio (as wide as the resolution, or 4:3), render scale (20 to 200 % of the resolution),
                       Renderer (Vulkan 1.3 or DirectX 11: where Vulkan does not start, the game takes DirectX 11 by
                       itself; changing it restarts the game),
                       Select GPU (the graphics card that draws the game; changing it restarts the game)
                       Advanced: antialiasing (off, SMAA 2x or 4x, or TAA: soft, moderate or sharp), particles (smoke,
                       sparks, dust: Original, or Advanced: the same with soft edges), texture filtering (None: raw
                       pixels, PS2: as on the PS2, or AF 2x to 16x: sharp far away), ambient occlusion (soft shading
                       where surfaces meet), bloom (a glow round the light parts of the picture), track animations (water
                       wheels, propellers, flags and water move smoothly), HDR (brighter lights on an HDR display; HDR has to
                       be on in Windows, the row is grey without it), brightness, contrast, gamma.
                       They all apply at once, no restart (Renderer and Select GPU alone restart the game).
  Pause > Options      Damage: Quick Race remembers what you choose here and begins the next race with it (Off the first time)
  Pause > Options > Display    Field of View (Narrow, Normal or Wide), beside the game's own rows
  Pause > Photo Mode   in a race for one player: the race stands still and the camera goes round your car, closer and farther, or to
                       the track's own cameras; effects and filters; Take Photo saves the picture as a PNG in the profile's
                       screenshots folder. The keys and buttons are at the bottom of the screen, Hide Controls takes them away
  Options > HUD        map, mirror, units, standings and other race display elements
                       Leaderboard: Off, On, and Time Only: the gaps to the other cars stay on screen instead of giving way to
                       the drivers' and cars' names (also in Pause > Options > Display)
                       Minimap Position: the track map of a race for one player at its own place (Default) or in the lower left
                       corner (Bottom)
                       HUD Scale, on a wide screen: Dynamic: the HUD at the picture's edges; 4:3: in the middle, as on a 4:3 screen
  Options > Controls   Keyboard: a key for each thing the car does, both players' in one list (player 2's keys have
                       P2 before their names and are used when player 2 has half of the keyboard). Gamepad: the game's
                       own layouts (A to H), layout I (a modern one: the triggers are the pedals, the right stick
                       turns the camera around the car) and layout J, your own (Square / X on the gamepad or Delete
                       opens its buttons; the right stick there is the camera, the pedals or nothing). Select Device
                       there: Automatic, a gamepad by name, or None (never the same one for both). Player 2 Controls:
                       the gamepad chosen there, or the keyboard.
                       In the menus the mouse takes the row under the pointer at once, a click chooses it
                       Up to 16 gamepads can be plugged in and chosen in Select Device; two of them play. The older ones of DirectInput
                       and arcade sticks too (of Xbox ones Windows gives four). One that the game does not see needs a line in
                       gamecontrollerdb.txt, the list of gamepads that many games read: put it beside speed.exe. speed.log names
                       such a device and gives the number its line begins with
                       Gamepad > Advanced: each player's gamepad: dead zones of the stick and the triggers, Steering, Vibration
                       Strength (0 % is off) and Vibration Mode (Original: as the game plays it; Responsive: it follows the car at
                       once and does not linger). With a DualSense also Adaptive Triggers (they kick at a gear change and stiffen when
                       a tyre is blown); with a DualSense or a DualShock 4 on a cable Police Radio Speaker (the police radio
                       from the gamepad's own speaker) and its volume
                       Button Icons: the buttons the game shows, Xbox, PlayStation or Nintendo; Auto: by the gamepad
  Steering wheel       a wheel Windows knows (tried on none yet; meant first for a Logitech G920) is the game's own wheel: its
                       own layout, the Calibration row of Controls > Gamepad > Layouts, and force feedback where the wheel's
                       software gives it (Logitech G HUB must be running). Options > Controls >
                       Steering Wheel: each player's wheel (Select Device), its calibration, force feedback on or off, and Advanced:
                       the strength of each force, Rotation (how many degrees are full lock in the game), Set Rotation and
                       Invert Steering. In hp2.ini only: wheel=0 leaves wheels alone; wheel_range is the wheel's rotation
                       as its software has it (Operating Range in G HUB, 900 for a G920)
                       With Logitech's own LogitechSteeringWheelEnginesWrapper.dll (from its Steering Wheel SDK, not part of
                       the port) put beside speed.exe, the game sets the wheel's rotation to Rotation itself
  Options > Audio      master volume and volumes by sound type
                       Audio Mode: Mono, Stereo and Dolby Pro Logic II as on the PS2, and 5.1 Surround: every sound plays on the
                       speakers on its side, those behind you on the rear ones (Windows must be set to 5.1 or 7.1; on a stereo
                       output it is Dolby Pro Logic II). Subwoofer: in 5.1 Surround the low sounds play on it as well
                       In a race of one player posts, trees and walls close to your car throw its sound back, from their side
                       JukeBox Music: where each song plays. Racing/Pursuit, beside the game's own choices: in races with and
                       without police, not in the menus. Shuffle: the songs in a random order
  Options > Languages  English, French, German, Italian, Spanish or Swedish: the texts and the speech, at once.
                       A disc rebuilt in Russian (the USA one, or Alex Lee's Europe v1.00 one, all in capitals) installs as
                       well: Russian is then the first language, in place of English,
                       and a change between Russian and another language starts the game again (they use different fonts)
  Options > Extras     bonus things. DEBUG.not.pretty: the developers' own Debug menu, an item in the pause menu, as they left it
                       Debug Cameras: Backspace in a race for one player goes round the developers' cameras. While one of them is on,
                       the keyboard moves it and not the car; a gamepad still drives
                       Cheat Menu: with it on, F8 in the menus opens the game's cheats (effects, cars, cop cars, tracks),
                       each On or Off; what is on is remembered. All Cars and All Tracks there open every one at once;
                       turned off, they leave the ones you chose yourself
                       Playable Traffic Cars: the mod "Playable traffic cars" v1.4.1 by 379Felipe (thanks there to
                       Xanvier and nlgzrgn), laid over the game while it is on: the fifteen traffic cars can be
                       chosen as your car, some cars have more skins, the NFS Edition cars turn up as opponents,
                       the bus, the ambulance and the fire truck as traffic, and You're the Cop has the
                       point-to-point tracks. Switching it asks, then restarts the game
                       No Intro Movies: the game starts without its opening films, straight on the title screen
                       Disable Catchup: Quick Race and the career start with the game's own Catch-up off (the opponents
                       are not sped up when behind you nor held back when ahead); for races started after the switch
                       No Championship Traffic: World Racing's Championship events have no civilian traffic, as Quick
                       Race's Traffic Off has it (Ultimate Racer and the other modes keep theirs); for races started after
                       the switch
                       Slow Motion: the game's slow motion, by the Zone Slow Motion key or by a gamepad's two sticks
                       pressed together; the same again turns it off. With this off the key does nothing
                       Speed Boost for All Cars: the boost a police car has in You're the Cop, in every car and mode
                       (the Speed Boost key, or a press of the right stick); it lasts four seconds
                       No Black Bars: Replays: a replay with its controls hidden has no black bars; All: none before the
                       start, in arrests, after the finish and in the demos either; Off: as in the original game
                       Logo on Replays: the game's logo in the corner of a replay, On or Off
                       Busted in Color: the scenes of an arrest and a ticket in color instead of black and white
                       Cockpit View: the view from the driver's seat that the game has for the Ferrari F50, 360 Spider
                       and 550 Barchetta (and the F50 and 550 Barchetta Hot Pursuit editions) and never showed; it is
                       the fourth camera, after the two behind the car. For races started after the switch
                       Hood Camera: one more camera, above the hood of your car, as the later games of the series have it; it
                       comes after the cockpit view (or after the two behind the car) and before the bumper, with the one
                       speedometer on the right as the views behind the car have. One player only, not for the bus and the fire
                       truck; it works at once
                       Headlights Always On: headlights and tail lights glow on every track and in the car selection; it is
                       the lamps alone, no light falls on the road. It works at once
                       Alpha Cameras: on the 3 and the 2 of the countdown, and after the finish line till the table of results,
                       your car is seen from close by, after the finish each time by another of the cameras the game has for it
                       and never used. Where walls or cars leave no room for them the usual camera stays. After the finish
                       the driver is glad or upset, by the place. One player only
                       Extra Cars & Liveries: fourteen more paints from the game's alpha version, as further squares in the car
                       selection, and two more cars, the BMW M5 and Z8 NFS Editions.
                       Six the game never had: Viper GTS blue, and blue with silver stripes; Corvette Magnetic Red and Light
                       Pewter; McLaren F1 LM yellow; Porsche 911 Turbo NFS Edition red and white. Eight in another shade: 911 Turbo,
                       BMW M5, Jaguar XKR, Diablo (green and violet), and the NFS Editions of the Murcielago, Opel Speedster
                       and Vauxhall VX220.
                       The two cars are in the car selection of Challenge and Quick Race and have more power, as the
                       other NFS Editions; the M5 is white and blue, or gold, the colour the released game had for it
                       and never used; alpha_records.ini in the profile's folder remembers which records were set in
                       them.
                       All of it is for the player; opponents keep the game's own. It counts from the next car selection on
                       More Challenge Modes: three of the career's kinds of race in Challenge > Race Type, with your own car, track and
                       Skill Level (it sets the target time). Time Trial: a lap within the target time, three laps to do it in. Delivery:
                       the finish of a point-to-point track within the target time. Tournament: 3 to 8 races with points, the top three
                       overall pass. Time Trial and Delivery are for one player. No cars or tracks are won in them.
                       It also gives Single Race any number of opponents in Setup: 1 to 6 or Full Grid in World Racing, 1, 2 or Full
                       Grid in Hot Pursuit, None, 1 or Full Grid for two players. The cars won with a Full Grid still need it
                       Any Lap Count: 1 to 8 laps, one by one, in the lap window after the choice of a track (Single Race, and
                       You're the Cop for two players), where the game has 2, 4 and 8. Every number has its own best times
                       Logs: speed.log and render.log, the files to send with a report of a fault, On or Off. Switching it
                       asks, then restarts the game
  Alt+Enter toggles fullscreen.
  In hp2.ini / controls.ini only: [keyboard] actions=0 puts the keys back on the old way (each key presses a button of
                       a PS2 pad); it is there until the new way is proven; mouse_direct=0 puts the menus' pointer
                       back on its old way (the highlight walks to the row, a step at a time)
  In hp2.ini only: ambient_occlusion_strength (percent, 10 to 300),
  shadow_softness (the soft edge of the shadows at High and up, percent, 25 to 200),
  hud_smooth (above 60 FPS the HUD moves between the game's frames too; 0: it is drawn as the game draws it, 60 times a second),
  hud_steady (on a wide picture a part of the HUD that stands still keeps its place whatever passes by it; 0: as it was),
  hud_anchors (on a wide picture each part of the HUD is put by the edge or the middle its place in the game's layout
  says; 0: by what is drawn near it in each frame, as it was),
  draw_distance (100 to 600 percent, 100 is the PS2's; the menu has 100, 200, 400 and 600),
  side_mirrors (1: with Reflections at Advanced or High the mirrors of your own car show the rear-view mirror's
  picture: one player, with the mirror of the HUD on; 0: the mirrors are always as the game draws them),
  sound_driver (1: the port's own sound driver plays the sounds and the music; 0: the PS2's, as up to 0.19; if something
  sounds wrong, try 0 and say in the report whether it helped),
  card_counts_draws (1: with Vulkan the graphics card counts by itself what it has to draw; 0: it does not; if a race
  ends with "The graphics card stopped answering", try 0 and say in the report whether it helped),
  memory_128 (1: the game may use 128 MB of memory, which big mods need; 0: only what it had on the PS2).
  A cursor.cur or cursor.ani file in data\ui replaces the mouse pointer.

WHAT IS IN THIS FOLDER
  speed.exe            the game
  savestransfer.exe    the Saves Manager: saves to and from PS2 memory cards and save files (see above); the game does not need it
  README.txt           this file
  data\                the game's files from your disc, one file each (data\index.txt lists them), and data\SLUS_203.62, its program.
                       What the disc keeps compressed (tracks, cars, menus) is unpacked here: plain files, ready to edit
  data\lang\           the port's own texts in each language (Options > Languages)
  data\original\       only after a rebuilt disc (the Russian one): the disc's own fonts, used for the other languages
  saves\               your profiles, a folder each with its save.dat, controls.ini, jukebox.ini (the songs) and screenshots\ (Photo Mode)
  hp2.ini              settings
  cache\               the renderer's compiled shaders; may be deleted, the game makes them again
  render.log           what the renderer wrote in the last run; send it along with speed.log if the picture is wrong
  speed.log            log of the last run, 4 MB at most. If the game crashed, the reason is usually near the end (a FATAL
                       or a "crash:" line). Options > Extras > Logs turns the logs on and off
  speed_prev.log       log of the run before the last. After a crash, send this one if the game has been started again since.
