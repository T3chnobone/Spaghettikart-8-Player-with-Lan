# Players, profiles and the new menus

## Joining on the main menu
- The player who presses START on the title screen gets SELECT PROFILE first,
  with the cursor on the profile player 1 used last (the default profile):
  Up/Down, A picks a profile (or CREATE PROFILE / REMOVE PROFILE), B carries on
  with the profile shown as IN USE. Then the main menu.
  The profile screens (SELECT PROFILE, CREATE PROFILE, REMOVE PROFILE) look
  like the pause menu on a black background: the choices in yellow, the chosen
  one in rainbow colours with the pause menu's spinning cube beside it.
- Press START (or A) on a controller to join. Up to 8 players.
- Each player gets a small pad in their colour along the bottom of the screen,
  player 1 on the right: blue, red, orange, green, purple, pink, turquoise, brown.
- Under the pad is the player's profile name. While the arrows show, Left/Right
  picks a profile; press START again to settle it and the arrows go away.
  (Player 1, who drives the menus, uses C-Left / C-Right to pick again.)
- B (the right face button on most pads) leaves and frees the slot.
- The first player in drives the menus. In every menu, B goes back.
- Only that player drives the menus: the main menu, options, the course
  select, the results and records screens. On the character select everyone
  picks their own character (several may pick the same one; once everyone has
  picked, each player's portrait goes to where their view will be), but only
  that player can confirm OK or go back to
  the main menu. The one exception is RETIRE, which only the player who paused
  controls.
- The main menu's OK sits at the bottom left, away from the players' pads.
- Joining is only on the main menu; the character select keeps the players who
  joined there (B before picking still lets a player leave).

## Pad-Hub
The game works with [Pad-Hub](https://github.com/T3chnobone/Pad-Hub). When Pad-Hub is
running the game connects to it by itself; without it nothing changes.
- Each joined player's pad picture is Pad-Hub's picture of the pad they hold
  (Xbox 360, Xbox One, PS4 or PS5; other pads use the Xbox 360 picture), the size of
  the old pad, with the white plastic in the player's colour.
- PS4 and PS5 pads: the light bar lights in the player's colour, and the picture
  shows it. A colour picked in Pad-Hub after that shows on the picture too.
- Xbox 360 pads: the ring on the picture lights the player number: 1 top left,
  2 top right, 3 bottom left, 4 bottom right; 5 the top half, 6 the right half,
  7 the bottom half, 8 the left half. (The real pad's ring is lit by Windows.)
- Players another game has in its Pad-Hub lobby (for example GoldenEye) join the
  main menu by themselves, in the same player number when it's free. Names don't
  come across from other games: each player picks their profile with the arrows,
  like a normal join (after restarting this game, players get their own profile back).
  Pad-Hub keeps a game's last lobby after it closes, so this works when you quit
  one game and then start this one.
- The game tells Pad-Hub who has joined, their profile and colour, and who drives
  the menus.

## Game modes
- GRAND PRIX: 1 to 8 players. With 2 players the screen is always split top
  and bottom, with the HUD placed as in the original 2-player split.
- TIME TRIAL: 1 to 8 players. Everyone races as ghosts and nobody can bump
  anyone. The others' ghosts only appear once they have left the start line.
  Times are saved under each player's profile. As each player crosses the
  line, the course's best times and best lap show over their own screen and
  update as the others finish; once everyone is done the full board fills the
  screen. Course records also show who drove the single fastest lap. With
  1 player no extra board is shown: the game's own BEST RECORDS panel is
  used, and the time is still saved under the profile. The boards use the
  game's records style: black background, yellow headings, green times.
- TIME TRIAL ghosts (1 player): after every run the best race time and best
  lap are saved, and the run is kept as the profile's ghost for that course
  when it beats their own best. SAVE GHOST on the results menu asks "SAVE YOUR
  GHOST FOR <course>?" (QUIT / SAVE) and keeps that run as the profile's ghost
  there, even a slower one (one ghost per profile per course, every course). On the course
  select, Left/Right under the course picture picks whose ghost to race: any
  profile's best, or NONE. Ghosts are kept in the ghosts folder next to
  Spaghettify.exe.
- After a Time Trial the game's records panel shows only the course record
  and the best lap, each with the profile name of who set it.
- The course select's BEST RECORDS and BEST LAP show the profile name of who
  set them (records from before profiles still show the driver).
- VERSUS and LOCAL LAN as before.
- BATTLE on a split screen: one shared minimap, placed in an empty corner of
  the screen if there is one, otherwise where the views meet (one per display
  when the game spans several).
- BATTLE has no HUD layouts to cycle (C-Right does nothing): speed and race
  positions mean nothing there.
- Every player can zoom their own camera out (C-Up / right stick up).
- DATA opens a records page per track, starting with Luigi Raceway, as a
  carousel: the track on a big card (name, picture, record and best lap), the
  tracks either side dimmed at the edges, flashing arrows, a dot per track and
  the top 4 underneath. Left/Right (D-pad, stick, L/R) go through all 16
  tracks, B goes back.
- The DATA page, the track records and the LAN setup screen fill the whole
  window in widescreen.
- Split-screen HUD, like the original game:
  - 2 players: item box top centre, place bottom left, lap top left with the
    rank icons, minimap bottom right (C-Right turns it on and off). No TIME or
    speedometer. The race positions run along the line between the views.
  - 3+ players: item box top left, lap top right, place in the outer bottom
    corner. No minimap, timer or rank icons; a spare part of the screen (3
    players: the empty quarter) shows the course map.
- One view on its own (a LAN PC with one player): the minimap and the
  speedometer sit on the middle right.
- Players may always pick the same character, in every mode.
- In races, battles and Time Trials, other human players have a small pointer
  in their colour above their kart, with their profile name in plain white
  letters above it. Both get smaller the further away the kart is; far-off
  karts show just the pointer.

## Pausing (2-8 players)
- Anyone can pause. The top of the screen, in the middle, shows whose profile
  paused the game.
- The player who drives the main menu gets the full pause menu, including quit.
- Everyone else gets the same pause screen with CONTINUE GAME and RETIRE.
  RETIRE ends that player's race and the others carry on. Lakitu comes and
  lifts their kart off the course; once it has faded away it's gone (not
  drawn, can't be bumped, off the map; in a battle their balloons go), their
  screen goes black, and they are placed last. The race doesn't wait for them.
- In VS, a player who retires also leaves the lobby, as if they'd left on the
  main menu: RACE AGAIN, COURSE CHANGE and DRIVER CHANGE carry on without
  them, and if fewer than 2 players are left it's back to the main menu.

## Button prompts
- Every on-screen "press" hint shows a button picture: the four face buttons as
  a diamond with the one to press filled in red (bottom = A / confirm, right =
  B / back), a D-pad with the directions to use, a START pill and a bumper with an L
  for Z (use item, which is on LB),
  in Mario's colours (red, blue, yellow).

## Options
- The Options screen shows RETURN TO GAME SELECT, ERASE ALL DATA, PROFILES and
  VIDEO SETTINGS. SOUND MODE and COPY CONTROLLER PAK are gone.
- PROFILES: the profiles at the top (Up/Down, A uses one for player 1), then
  - CREATE PROFILE: a name keyboard. Up/Down letter, Left/Right move, A next,
    B delete, START save, START+B cancel. The new profile goes to player 1.
  - REMOVE PROFILE: Up/Down choose, A removes (with a yes/no), B back.
    Any profile can be removed. There is no built-in PLAYER profile any more:
    the default is the profile player 1 used last (marked LAST USED). PLAYER
    only stands in until the first profile is created.
- VIDEO SETTINGS: Left/Right changes a setting, B back. Saved at once.
  - RESOLUTION: the picture's internal resolution (50% to 400% of the window).
  - GRAPHICS: REGULAR, HD or 4K. REGULAR loads no texture pack, HD loads
    GhostlyDark's MK64 Reloaded 1080p pack (`...-sk-hd.o2r`) and 4K loads the
    4K one (`...-sk-4k.o2r`) from the mods folder. Other mods always load. The
    pack is picked when the game starts, so after a change A on the row restarts
    the game.
    "MISSING" means that pack isn't in the mods folder. The setup downloads
    both packs (optional, ticked by default).
  - ANTI-ALIASING: off, 2x, 4x, 8x.
  - FULL SCREEN: on or off.
  - SPAN MONITORS: on or off. Stretches the game window across the monitors
    ticked in the Local Play settings (all of them by default). Shows ONE
    MONITOR when only one is connected.
  - PER DISPLAY: how many players' views each display shows when the window
    spans several: AUTO (shared out evenly) or 1-8. Each display is filled up
    to that number before the next one is used (8 players at 4 per display
    fill two displays; 4 players at 4 per display all go on the first). If the
    displays can't hold everyone that way, the rest are shared out evenly.
    Greyed out and skipped by the cursor with only one display (ONE DISPLAY)
    or while SPAN MONITORS is off (SPAN OFF).
  - VSYNC: on or off (ALWAYS ON where the renderer can't turn it off).
  - RENDERER: DIRECTX or OPENGL (whichever this PC offers). Used from the next
    start: A on the row restarts the game, as for GRAPHICS.

Profiles are kept in profiles.json next to Spaghettify.exe.

## Controls
- Use item (the N64 Z button) is on **LB** on a gamepad; the N64 L button
  moved to LT. Pads saved with the old layout (Z on LT) are moved over once,
  the first time the game sees them. Each player can still remap buttons in
  Settings > Controller.
