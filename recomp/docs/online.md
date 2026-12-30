# Races on one's own network (LAN)

Main menu > Multiplayer > LAN: up to 8 players, each with the port on a computer of their own, and the computer's racers in the places they leave free. One
player hosts, the others find the session and join. There is no server on the internet: it is in the game of who hosts.

## How it fits together

```
the game's thread
  lan_menu.cpp      the pages, made of the game's own Options screen; lan_choice.cpp, what there is to choose: tracks, cars, classes, paints
  lan_race.cpp      the race: loaded, started when the host says so, stepped, left again
  lan_results.cpp   the finish, the time to finish, who is knocked out, the places and times, the players' names
  lan_marks.cpp     who is who on the minimap and by the arrows at the bottom: the police blue, players light blue, the computer's racers as the game has them
  lan_bots.cpp      the computer's racers: whose game drives them, their cars, Catch-up
  lan_cop.cpp       Be the Cop: the game's own for who is the police, one or two, and what the others' games hear of it
  lan_police.cpp    the police cars that nobody plays, of any other race; lan_police.h, whose each police car is and its message
  lan_rules.cpp     what such a race does not have, and what its host has set
  lan_cars.cpp      the others' cars and the shared traffic; lan_clock.h, the others' race clocks; lan_traffic.h, whose each traffic car is
  car_motion.h      how a car moves between two words of it, only numbers; game_car.h, a car of the game's world as it is read and moved
  lan_hub.cpp       the one client, started with hp2.ini's words, and every frame's work
  lan_words.h       the line that stays: who is still loading, when the race starts, who is waited for
  race_notices.h    the notices, which rows they are and where: who left, who is arrested, the time left to finish. pcmenu.cpp draws them by objects of
                    the game's interface, the same in the menus, over the loading screen and in the race (there under the mirror)
a thread of its own
  lan_client.cpp    looks for races (lan_finder.cpp), is in one, takes the cars' messages both ways; the game calls it and never waits for it
another, in the game of who hosts
  lan_server.cpp    the lobbies, the start, the passing on of the cars' places
both
  lan_kinds.h       the kinds of race and their rules, only numbers: laps, tracks, points, who comes before whom
between them
  lan_msg.h         what the client and the server say to each other by TCP: structs that list their own fields
  lan_wire.h        the frames and packets it goes in; car_messages.h, what the games say to each other about the cars
  lan_sock.cpp      the sockets (Windows, and POSIX); lan_firewall.cpp, whether Windows' firewall lets the others in
```

Every computer runs its own car and sends where it is about 30 times a second; the others' cars are shown from what they send. So a slow computer
holds nobody up, and players with different frame rates race together.

## The network

- **Port 20362**, TCP and UDP (`lan_port`), opened by who hosts and only while they do. Windows' firewall asks the host once; a guest opens nothing.
- **TCP** has the lobby, and a race's finishes, laps and arrests. **UDP** has the cars' places: a lost one is not waited for. Where UDP does not get
  through, both sides send the places by TCP, and by UDP again once it does (`LAN_KNOCK`, every 0.7 s).
- **No old places.** What is put into TCP while the network is cut comes seconds later. So places go by TCP only while it moves: nothing waits in
  it, and something came by it within 1.5 s (`LAN_BEAT`, sent and sent back every 0.7 s while UDP does not get through). Of places that come at
  once only the newest four of a car are kept, and one older than the newest says nothing of its sender's clock (`lan_clock.h`).
- **Finding a race:** out of a race the game asks each network's broadcast address once a second, and the address in `lan_address`; who hosts
  answers. Radmin passes broadcasts on; Tailscale does not, and needs the address. That address is asked by TCP too (`LAN_WHO`), every 1.5 s: a
  race is found where UDP does not get through, and the pages say how it is there: a race is open, none is, or nobody answers.
- **The firewall** of the host is read, never changed (`INetFwPolicy2`): when the profiles in use do not let speed.exe in by TCP and UDP, the LAN
  page and the host's lobby have a Firewall row, which says what to do. Other makers' firewalls are not seen.
- **Who may race together:** `lan_fit` (the messages' version `kLanProtocol`, the car table, the number of tracks, and whether Playable Traffic
  Cars is on). A race of another kind is listed with what it has ("Host has another game version", "Host has Traffic Cars mod") and not joined; the
  help line says what to do (`lan_unfit`, `lan_unfit_words`). Count `kLanProtocol` up with a change to the lobby's messages, to a car's state or to
  the race's rules.
- **A broken connection:** the place is kept 10 s and taken back.
- **The race is its host's.** The host quits it by the pause menu while others still race: it is over for everybody (`TellStop`), the words over the race
  say so for four seconds, and then all are back in the lobby, where the host may start the next one. The host leaves the session, or its game is gone
  (closed, or off the network, noticed after 10 to 21 s): the race is over the same way, and the session with it. The pause menu tells the host before
  (`lan_quit_question`). A race of a series that ends so does not count: nobody has points of it or is out, and it is raced again when the host says so. A
  host who has finished, is out or is arrested ends nothing.

## The kinds of race

| Race Type | |
|---|---|
| Single Race | any track, 1 to 8 laps |
| Hot Pursuit | as a Single Race, with police cars after everybody; up to 6 racers, so that there are two at the least |
| Be the Cop | one or two players are the police (two from 4 cars up), the others race; up to 7 cars, tracks that go round |
| Knockout | as many races as there are racers but one, 2 laps each; the last of each is out and watches from the lobby |
| Lap Knockout | one race, as many laps as there are racers but one; the last of each lap is out |
| Tournament | 3 to 8 races, 2 laps each, 10, 6, 4, 3, 2, 1 points for the places |

Laps, points and which tracks there are for a kind are the game's own (`lan_kinds.h`). A track from one place to another counts as one lap.

- **A series** (Knockout, Tournament) is the server's: ordinary races one after another, each started 10 s after everybody is back in the lobby,
  unless the host holds it. The lobby has the points, or who is out. Who leaves a race of a Knockout is the one who is out of it.
- **Lap Knockout** (`lan_lap_we_are_out`): each game says at what time its player ended each lap (message 4), and takes out only its own player: when
  so many others have ended the lap before them that they are the last. The others are told, and the car blinks and is gone. The last one in has won
  at once.
- **Be the Cop** (`lan_cop.cpp`): the police's game is the game's own Be the Cop, with the others' cars as the racers: the horn picks whom to chase, a
  car stopped next to the police's is arrested, and the time is 1.5 times what the laps take. It tells the others' games five times a second whom it
  chases, how beaten up each car is by it and who is arrested (message 5). In the racers' games the police's car is one more car on the road, and no racer.
  The police wins when everybody is arrested. Road blocks and the helicopter are not there: they would be cars of the police's world alone.
- **Two cops** each play that game and have one job. The host names them, or chance does; they have the last two places (`TellRace::police`), and the
  second begins 9 m behind the first. A car is beaten up by the blows of both (`SharedDamage`), and a blow to one that both chase is the nearer cop's. An
  arrest by one counts for both, their time is the same and stands still while either arrests somebody (`CopClock`), and they win or lose together. The
  horn does not pick the other cop, and there is no triangle over their car. When one leaves, the other goes on alone.
- **How it ended** is said by each player's own game (`LanOutcome`): a time, or out of time, knocked out, arrested, and how far they came; the results
  are in the same order everywhere (`lan_order`).

## The race

It is the same for everybody: no speed boost (Speed Boost for All Cars neither) unless the host gives it to all, no zones (Zone Freeze, Zone Zoom),
no Jump Camera, no Slow Motion, no Photo Mode, no debug cameras, no replay, no debug menu, and the race goes on behind the pause menu.

- **The others' cars** (`lan_cars.cpp`): a state (message 1, `StateMessage`, 86 bytes) has the time of the race its place is of, and the time it was
  as the state was said. By the second each computer knows how the sender's clock goes against its own (`lan_clock.h`), so at every step the car is
  put where its own game has it at that time: on from its newest state by its speed and round the bend it is in. What is still wrong is made up in a
  tenth of a second.
  - *What its driver does* is in it too: how far the front wheels are turned, the brake, reverse, the horn, the headlights that the horn flashes by day, and
    the tyres that are burst. The car in our world gets the same (`Player::act`, `Player::looks`), so its wheels turn, its brake and reverse lights burn and
    its horn is heard; the brake is set after the step only, for its lights: the car goes as it is said to go.
- **The computer's racers** (`lan_bots.cpp`): the host's word: Computer Racers, how many; Computer Skill, Easy, Medium or Hard; Catch-up, On or Off.
  - *How many:* two fewer than the kind has players at the most. They are seats of the lobby as the players' are, after them, and as many as there is room for:
    a player who joins takes the place of one, and when they leave it is back. A race needs two players to start; a series goes on with one.
  - *Whose they are:* one player's game drives all of them, the **keeper**: the host's, and as that one is home, out or gone the next one that still drives
    (`whose`; in Be the Cop a racer's before the police's). Each game comes to the same by itself. For each of them it says what a game says of its own
    player: the state, the laps, the finish, in a message 8 (`MSG_BOT`: the seed, the slot, that message); the others show them as they show a player's car.
    When another game becomes the keeper it drives them on from where they are in its world.
  - *How it ends for them* is the keeper's word, to the others and to the server (`SayBotDone`); the first word counts. They start nobody's 30 seconds, and
    have as long as the players have. When no player is on the road any more nobody waits for them: they get the times that they would have had, as in the
    game's own races (`lan_finish_the_bots`).
  - *Catch-up* On: they are slower ahead of the players and faster behind, as in any race of the game. Of several players the front half of them keeps to the
    first, the others to the last, as in the game's race of two on one screen (`HOOK_CalculateDistanceAndPositionBoost`). Off: they drive as their skill and
    their cars let them; the game's other adjustment, by how fast the player is on each road, is off too.
  - *On the road* a racer of the computer's goes as on rails while no player sees it, and that is asked of all the players
    (`HOOK_GetDistanceToClosestPlayer__5WorldPC8bVector3`).
  - *Their cars* are picked by the seed as Random's are. With no class set each has one of the class that a player has.
  - *In the kinds of race:* in a Knockout and a Lap Knockout they are knocked out as players are, in a Tournament they have points, in a Hot Pursuit the
    police of their keeper's game chases and arrests them. In Be the Cop they are never the police, and are chased and arrested like the players: the cop's
    game says so, and a car that is beaten up is slow in the keeper's game (`drive_beaten_up`).
- **The time to finish** (`lan_finish.h`): 30 seconds, from the first player over the line, by that player's own game; not for the police. The car of a player who
  left, which the computer drives, starts nothing, wherever it is.
- **The words on the finish line** and the voice after them (`lan_finish_words`): the place that the results will have, among the players over
  the line, or "Time up!". (The game counts the cars of who left too, and has 0 for who ran out of time.)
- **The cars** picked by the seed are of the disc's race cars only, whatever car stands in the player's own place, so that every game picks the
  same. The port's own cars and paints (Extra Cars & Liveries) are for who picks them, and only with that mod.
- **Car classes** are the game's own (the car table's class, "Class 1" to "Class 5" in its car selection), then NFS Editions and Police. Traffic cars
  are driven with Extras > Playable Traffic Cars on, by everybody in the race: they are in the class All then, but the Bus, and Random never gives one.
- **Laps:** 1 to 8, the host's where the kind leaves them to choose, whatever Any Lap Count is.
- **Damage** (the host's, On or Off): the cars show it. The pause menu's own row is dead in such a race.
- **Traffic** (`lan_traffic.h`): the game's six cars, of the same three kinds and colours in every game, by the seed. Each car is driven by one
  player's game, shared out by the seed among who is there, and by another when that player leaves; it sends their places 15 times a second (message
  6) and the others show them as they show a player's car. A touch is worked out where it happens and by the game that drives the car
  (`HOOK_Resolve__7Contact`). A car is put down ahead again (`TrafficTeleporter`) only by who drives it, and not in another player's sight.
- **A car of another game's thrown away** by our world's step, five metres and more off where the step should have taken it, is put down anew
  with its wheels and forces (`Shown::stays`): its body alone put right, it was seen to be thrown again and again.
- **Police** (`lan_police.h`, `lan_police.cpp`): always in a Hot Pursuit, never in a Single Race or Be the Cop, and the host's word, Off or On, in the
  other kinds. The game has eight places for racers and police together, so
  there are as many police cars as the racers leave free, and none with eight. They are the same cars in every game, by their number.
  - *Whose they are.* The game's own police (`tCopManager`) works in each game for that game's player only: the speed traps, the chase, the road block,
    the spike strip, the ticket and the arrest are worked out there and wait for nobody. The police cars it has out are that game's, and it tells the
    others 30 times a second where they are and what they do (message 7, `PoliceMessage`), or four times a second that it has none. Any other police
    car is free: hidden, and for whoever needs it next.
  - *Theirs in our world* are shown as the traffic is (`lan_cars.cpp`), with their lights and siren, and our police leaves them alone
    (`HOOK_Think__6tAICop`). One that waits by the road or patrols and sees our car speed is ours from then on, as the game's own rules say who is
    chased. Two games may have taken the same one at once: it is whose it is busy for (chases, blocks, writes a ticket, is wrecked), else the lower
    slot's (`PoliceSays::owner`), and every game comes to the same.
  - *Comes and goes* only out of every player's sight, 250 m as in the game (`HOOK_GetDistanceToClosestPlayer__5WorldPC8bVector2`).
  - *Spike strips* lie in every game's world, and each game asks only of the cars it drives whether they went over one; the others hear of the tyres with the
    car's state.
  - *An arrest*, at the third stop, ends that player's race (`kArrested`): the others are told, and the car blinks and is gone.
  - *Behind the results* the game puts its world back to the best moments of the race: all the police cars there are that game's own, each with its
    driver (`lan_world_put_back`), and the others are told that it has none.
  - *Not there:* the helicopter and the barrels at a road block. The game has one helicopter for a world, and neither would be the others' too.
- **Extras** (`race_mods.h`): the host's, the same for everybody in the race, whatever each has in the main menu's. Chosen on the Host page and in Race
  settings (Extras), seen by the guests in the lobby, kept in hp2.ini (`lan_mods`, `lan_filter`) for the next race; one word of bits, `mods`, and the
  filter's number in the race's settings (`LanRules`). Damage, Traffic and Police are bits of that word too, with rows of their own beside the track and the laps. An
  old race's word stays with it: what the host changes counts from the next start.

  | Row | |
  |---|---|
  | Extra Cars & Liveries | the BMW M5 and Z8 NFS Editions and the fourteen paints can be picked. Off again: who had one is Random |
  | Speed Boost | every car has the game's boost of 4 s, then waits 6 s (`HOOK_NitroAvailable__10RealDriver`) |
  | Handling | Players choose, Classic or Extreme. The profile's own comes back after the race |
  | Collisions | Off: two players' cars never become a contact (`HOOK_TestForContact__20CollisionBodyWitnessPt6bTList1Z7Contact`); walls stay |
  | Effect | one of the game's own: Motion Blur, Black & White, Heavy Fog, R/C Car, Video Mode, Chrome Cars; or of Photo Mode's |
  | Filter | one of Photo Mode's (`photo_filters.h`), over the race's picture |

Not there: chat.

## hp2.ini

| | |
|---|---|
| `lan_port` | the port of who hosts, the same for everybody |
| `lan_session` | the name of the last session hosted, asked for before the next |
| `lan_address` | TCP/IP connection: a host whose session does not show in the list by itself |
| `lan_locked`, `online_password` | 1: the races opened there have that password |
| `lan_mods`, `lan_filter` | what the host sets for everybody: Damage, Traffic, Police and the page Extras; the filter's number in Photo Mode's list |
| `online_gears` | 0 automatic, 1 manual, 2 semi-automatic: the lobby's Car settings, Transmission |
| `online_guest`, `online_pid` | the four digits, and a random id that tells two players with the same digits apart |

## Trying it

Two computers on one network, or two copies of the game's folder on one (each has its own hp2.ini). First: **Multiplayer** > **LAN** > **Host Game** >
a name for the session > **Start Host**; when Windows asks about the firewall, allow private networks. Second: **LAN** > **Join Game**. If the list stays empty: the host's **Your
address** goes into the second player's **TCP/IP connection**. Both need the same version of the port.

For a report of a fault send `speed.log` of both; the LAN's lines begin with `lan:`. With the variable `HP2_NETDEBUG=1` it
has every car's place each second, and each step's from 30 to 33 s of the race (`HP2_NETTRACE=FROM-TO`: from and to these ms; `all`: always).
