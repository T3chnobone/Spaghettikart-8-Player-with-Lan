# MMV3

Play the classic 1998 PC tabletop racer `MICRO.EXE` on modern Windows PCs: widescreen up to 4K, up to 8
gamepads, AI-upscaled HD textures, post-process shaders, and fixes for problems the original never had
to deal with.

MMV3 is a drop-in `ddraw.dll` for the original 1998 `MICRO.EXE`. It replaces the game's DirectDraw /
Direct3D 5 renderer with OpenGL 3.3 and adds SDL2 gamepad support. The game itself is unchanged on disk.
Everything is applied while it runs and removed again by deleting the DLL.

> **No game files are included.** You need your own original disc (or a disc image made from it).
> The setup reads the game from it.

**[Download the setup](../../releases/latest)** (`MMV3-Setup-<version>.exe`) and see [Install with the setup](#install-with-the-setup).

---

## Main features

**Easy install**
- **One setup for everything (new in 0.9.0).** Point it at your disc, a disc image (`.iso`, `.cue/.bin`,
  `.img`, `.mdf`) or the drive with the disc in it. It checks that it really is the game, copies the
  graphics, textures, videos, music and sound effects, and downloads the newest MMV3 release from GitHub.
- **CD music without the CD (new in 0.9.0).** The setup rips the disc's music tracks to `music\trackNN.wav`
  and MMV3 plays them in place of the CD audio, with the in-game music volume.
- **HD textures in one click.** The setup can save every texture from your own copy of the game and
  upscale it 2x, 3x or 4x with Real-ESRGAN on your graphics card.

**Up to 8 players on gamepads**
- Xbox, PlayStation, Switch Pro and hundreds of other pads, up to 8 at once, with hot-plug.
- **Join with Start** on the main menu, with a **saved profile per pad** (your character) chosen on a card
  at the side of the screen.
- **8 gamepads in Player Share:** every player gets a pad of their own, and pairs pick their teams with A.
- **Player one runs the menus**; other pads only join. Modes that need 4 players say how many are missing.
- **Start pauses** a race, **Back** opens the Esc menu, **B** always goes back a screen.
- No attract-mode demo race kicking in while players are signed in.

**Graphics**
- Any resolution: borderless fullscreen or a window at 1080p, 1440p, 4K or ultrawide (Alt+Enter).
- **Widescreen** races and menus: None (4:3), Stretched, or Wide (shows more of the track), with the HUD at
  the screen edges.
- **F1 settings menu** in game for every option, saved to `mmv3.ini`.
- MSAA, FXAA and SMAA, mipmaps and anisotropic filtering, supersampling (`render_scale`).
- **Screen effects:** scanlines or a CRT TV look, plus your own GLSL shaders.
- Soft shadows, ambient occlusion, per-pixel lighting, bloom, smooth shading and subdivision of the 3D
  models, and experimental frame smoothing beyond the game's 25 frames per second.
- **Subpixel precision:** no more wobbling and shimmering models at high resolutions.
- **HD texture packs:** replace any texture with a PNG. `texdump.exe` saves all track and menu textures
  without playing; the texture upscaler (Real-ESRGAN, tile-aware so atlas pages stay seamless) makes
  2x, 3x or 4x versions of them.

**Fixes**
- Driving school no longer crashes on the first lesson.
- No missing track pieces or black gaps at the sides of wide screens; round shadows again; frozen
  character videos play on; correct back-face culling and colour keys; high-DPI screens render at full
  resolution; the idle loop no longer keeps a CPU core at 100%.
- Screenshots with F12, and `mmv3.log` for bug reports.

---

## What's new

### Gamepads and players
- **New in 0.7.7: B always goes back.** The right face button (B / Circle) now goes back a step on the screens
  before and between races too (course select, "press fire" and the other pre-race screens), as it already
  did on the main menus, the character screen and the controller screen.
- **New in 0.7.6: Back opens the Esc menu in races.** Back (Select / Share / -) on any pad during a race does
  the same as Esc on the keyboard. `back_escape = 0` turns it off.
- **New in 0.7.2: Start pauses the race.** Press Start on any pad during a race to bring up the game's own
  PAUSED screen, and Start again to carry on, the same as P on the keyboard. Start still joins and picks
  player one on the main menu. `start_pause = 0` turns it off.
- **New in 0.5.3: not enough players.** TEAMS, KNOCKOUT and PLAYER SHARE need 4 players (PLAYER SHARE puts two on
  each pad). If fewer pads have joined, the mode is not started: the menu goes back and says
  how many players the mode needs. Join more pads with Start on the main menu. `require_players = 0` turns this off.
- **New in 0.5.3:** "PRESS F1 FOR SETTINGS" only shows on the main menu, not in races or on the other menu screens.

### Graphics
- **New in 0.8.1:** Widescreen and Widescreen menus have a third choice, Wide, which shows more of the track
  (or menu) at the sides instead of stretching the picture. In Wide races the HUD sits at the screen edges.
- **New in 0.8.0: a shorter Graphics page.** Widescreen and Widescreen menus now offer just None (4:3 with black
  bars) or Stretched. The HUD always sits at the screen edges. Texture filter, Sharpen, Colour boost, Colour grading
  and Tilt-shift are gone from the menu; those effects are off. `race_screen` / `menu_screen = wide` in
  `mmv3.ini` still gives the extended wide view.
- **New in 0.7.8: upscaled textures by scale.** Texture Upscaler 1.1 saves into `textures\upscaled\2x`, `3x` or
  `4x`. The port loads all of them and uses the largest copy of each texture (`upscaled_scale` picks another).
  Files left directly in `textures\upscaled\` by upscaler 1.0 still work, below the scale folders.
- **New in 0.7.3: AI-upscaled textures.** The separate `upscale.exe` tool upscales every texture in
  `textures\dump\` 4x with Real-ESRGAN and saves them to `textures\upscaled\`, which the port now loads
  automatically. Your own edited files elsewhere in `textures\` still win over the upscaled ones, and
  `textures\dump\` is never used as a replacement. See "HD texture packs" below.
- **New in 0.7.1: screen shaders in F1 > Graphics.** Sharpen, Colour boost and a Screen effect (Off, Scanlines or
  CRT) can now be switched in game. They edit the same `shaders =` list in `mmv3.ini`, so your own shaders stay in it.
- **New in 0.6.9: texture dumping saves every texture.** Before, only the first three textures were dumped (and
  replaced): the game loads all its textures through the same few staging surfaces, and the port took that for a
  video. Textures are now also saved as soon as the game loads them, so a race dumps the whole track's texture
  pages and cars even if you never see them. HD replacements now work for every texture as well.
- **New in 0.5.2: widescreen settings in F1 > Graphics.** Widescreen (On, Off with black bars, or Stretched),
  widescreen front-end menus, and the HUD at the screen edges can now be changed in game instead of only in `mmv3.ini`.
- **New in 0.5.1: subpixel precision.** The game rounded every corner of its 3D models to a whole pixel of
  its 640x480 screen, so at high resolutions the cars and scenery wobbled and shimmered as they moved. The
  port now draws them at their exact positions. It is on by default; **Subpixel precision** in F1 > Graphics turns it off.
- **Fixed in 0.4.8:** thin horizontal and vertical lines across tiled menu backgrounds (such as Select Course)
  at high resolutions. Each tile's edge was being filtered together with the opposite edge of its texture.
- **New in 0.4.0: a Graphics page in the F1 menu** with mipmaps, anisotropic filtering, MSAA, SMAA, HD texture
  packs and texture dumping, soft shadows, ambient occlusion, per-pixel lighting, bloom, colour grading,
  tilt-shift, draw distance, smooth shading and subdivision of the 3D models, and experimental frame smoothing.
- **Any resolution.** Borderless fullscreen or a window at 1080p, 1440p, 4K or ultrawide. Alt+Enter switches between them.
- **Real widescreen in races.** The 3D view is widened to fill the screen instead of being stretched or
  boxed in. The front-end menus stay 4:3 so they look as designed.
- **HUD at the screen edges.** In widescreen races, the race positions, lap counter and timer move out
  to the edges of the screen. Centred messages such as the countdown stay in the middle.
- **Sharper than the original.** The internal render resolution is independent of the window, with
  optional supersampling (`render_scale = 2.0` for 4x SSAA).
- **Shaders.** A post-processing chain with `fxaa`, `sharpen`, `crt`, `scanlines` and `color`. You can
  stack them, and adding your own GLSL file is easy.
- **Screenshots.** F12 saves `mmv3_000.bmp`, `mmv3_001.bmp`, ... next to `MICRO.EXE`.

### Settings menu (F1)
Press **F1** in the game to open the settings menu (the menus show a "PRESS F1 FOR SETTINGS" note at the
bottom; `f1_hint = 0` hides it). Use the arrow keys or any pad's D-pad/stick to pick
and change a setting; Enter or A selects, and F1, Esc or B closes it. Changes apply at once and are saved
to `mmv3.ini` when the menu closes. While it is open the game gets no input, so open it in the menus
or with the race paused.

| Setting | What it does |
|---|---|
| Display | Borderless fullscreen or a window (the same as Alt+Enter). |
| Window size | Size of the window in windowed mode, from 640x480 up to 4K (only sizes that fit your monitor). |
| Render resolution | Resolution the game is drawn at: Native (the screen's), 480p, 720p, 1080p, 1440p or 4K. The picture is scaled to the screen. |
| 8 gamepads | In "player share" games every player uses their own pad instead of two players sharing one. See below. |
| Graphics > | Opens the Graphics page below. Esc or B goes back to the main page. |

### Graphics (F1 > Graphics)
New in 0.4.0. Every option applies at once and is saved in the `[Graphics]` section of `mmv3.ini`.

| Setting | Values | What it does |
|---|---|---|
| Widescreen | None, Stretched, Wide | None keeps races 4:3 with black bars; Stretched stretches the picture to fill the screen; Wide shows more of the track (`race_screen`). |
| Widescreen menus | None, Stretched, Wide | The same for the front-end menus (`menu_screen`). |
| Screen effect | Off, Scanlines, CRT | Scanlines, or a CRT TV look with scanlines, mask and vignette (`scanlines` / `crt` in `shaders`). |
| Mipmaps | On / Off | Smaller copies of every texture for the distance, so floors and tables stop shimmering. |
| Anisotropic filter | Off, 2x to 16x | Keeps textures sharp when seen at a low angle. Needs mipmaps. |
| MSAA | Off, 2x, 4x, 8x | Multisample anti-aliasing: smooth polygon edges for much less than `render_scale = 2.0`. |
| Post anti-aliasing | Off, FXAA, SMAA | Edge smoothing after the picture is drawn. FXAA is the `fxaa` shader; SMAA is a built-in pass. |
| HD texture packs | On / Off | Replace the game's textures with PNG files from the `textures` folder. See below. |
| Dump textures | On / Off | Save every texture the game uses to `textures\dump`, named for the texture packs. |
| Soft shadows | On / Off | Soft edges on the shadows under the balls, cars and scenery. |
| Ambient occlusion | Off, Normal, Strong | Contact shading in corners and where objects meet the table. |
| Per-pixel lighting | On / Off | A light from the upper left with highlights on curved surfaces. |
| Bloom | Off, Low, High | A glow around bright and shiny surfaces. |
| Draw distance | Normal, Far, Max | Draws more beyond the left and right screen edges so nothing pops in. Max does no side culling at all. |
| Subpixel precision | On / Off | New in 0.5.1. Draws the corners of the 3D models at their exact positions instead of rounded to the game's 640x480 pixels, so models no longer wobble. |
| Smooth shading | On / Off | Neighbouring faces of the 3D models share their lighting, so car bodies and other curved parts look round. Edges sharper than `smooth_angle` (50 degrees) stay hard. |
| Subdivision | Off, 1, 2 | Splits each model triangle into 4 or 9 along a curved surface (PN triangles) to round off blocky outlines. Hard edges stay straight. |
| Frame smoothing | On / Off | **Experimental.** Extra frames between the game's 25 frames per second in races (see below). |

The HUD and menus are never touched by the 3D effects (ambient occlusion, lighting, shadows, bloom,
tilt-shift, smoothing): the port tells them apart by the game's 2D drawing layer.

### HD texture packs and texture dumping
Each texture the game uses has a name made from a hash of its pixels, such as `3f9a0c1d2e4b5a67.png`.

1. Turn on **Dump textures** (or `texture_dump = 1`) and play the tracks you want to change. Every texture
   is saved once to `textures\dump\` next to `ddraw.dll` when the game loads it, so one race on each track
   (and a walk through the menus) is enough. Videos are skipped.
2. Edit or upscale the PNGs (any size, with alpha; 2x or 4x of the original 256x256 works well).
3. Copy the files you changed into `textures\` (subfolders are fine, for example `textures\pool\`).
   Leave the file names as they are.
4. With **HD texture packs** on (the default), the game uses your file wherever that texture appears.
   Turning the option off and on in the F1 menu reloads the folder, so you can try edits without restarting.

`mmv3.log` lists the first replacements it loads and any file it could not read.

#### AI upscaling with upscale.exe
`upscale.exe` (separate download, `mmv3-upscale-1.0-win64.zip`) does steps 2 and 3 for every texture at once:

1. Dump the textures as in step 1 above.
2. Unzip the upscaler into `textures\`, so that `upscale.exe` and its `realesrgan` folder sit next to `dump`.
3. Double-click `upscale.exe`. It upscales each PNG in `dump\` 4x with Real-ESRGAN on the graphics card
   (any GPU with a Vulkan driver: NVIDIA, AMD or Intel, no internet needed) and writes it to
   `textures\upscaled\` with the same name, keeping the transparency. Textures it has already done are
   skipped, so run it again after dumping more.
4. Start the game with **HD texture packs** on. Files in `textures\upscaled\` are used like any other
   replacement; a file with the same name elsewhere in `textures\` (your own edit) is used instead.

`upscale.ini` next to the tool picks the model (`realesrgan-x4plus`, the default, for photo-like textures;
`realesrgan-x4plus-anime` for flat, clean art; `realesr-animevideov3` for speed) and the GPU.

### HD character videos (new in 0.9.4)
The character portraits on the character screens are short videos (`streams\<character>\*.smk`), only
96x128 pixels, drawn about twice that size. `upscale-videos.exe` upscales every frame of them with the same
Real-ESRGAN AI, once, and MMV3 shows the HD frames in their place while the videos play. Sound, timing and
lip sync are unchanged.

1. Unzip the upscaler download (1.4 or later) into `textures\`, so that `upscale-videos.exe` sits next to
   the `realesrgan` folder (the same place as `upscale.exe`).
2. Double-click `upscale-videos.exe` and press Enter. It reads the videos in the game's `streams` folder
   with the game's own `SMACKW32.DLL` and writes `videos\streams\<character>\<video>\00000.jpg`, ... next
   to the game. Videos already done are skipped, so it can be stopped and started again.
3. Start the game. With **HD texture packs** on and `hd_videos = 1` (both the default) the HD frames are
   used; a video without them plays as before.

`upscale-videos.exe --scale 2|3|4 --model NAME --quality 50-100 --redo --gpu N --tile N` change the defaults
(4x, `realesrgan-x4plus`, JPEG quality 92). `realesr-animevideov3` is faster and a little softer.
`mmv3.log` says which videos had HD frames.

### Frame smoothing (experimental)
The game draws 25 frames per second. With frame smoothing on, the port records each race frame and matches
every triangle to the same triangle in the frame before. Between the game's frames it draws the last frame
again with each triangle moved along its own motion, up to your monitor's refresh rate. The game itself
still runs at its own speed, and there is no added input lag because nothing waits for the next frame.
Moving things can overshoot a little when they change direction, and a frame where the game changes a
texture halfway through is shown as it is. Please report anything that looks wrong, with a screenshot (F12).

### Fixes
- **New in 0.9.1: driving school lessons with stand-in lesson videos.** A 1-frame stand-in lesson video is no
  longer opened at all, and each of the instructor's phrases is timed instead, so the lesson moves on by itself
  (A/fire still skips a phrase). Crash reports in the log now also list the game functions on the stack.
- **New in 0.7.9: driving school no longer crashes on the first lesson.** On installs whose lesson videos
  (`streams\driv\english\lesson*.smk`) are 1-frame stand-ins, the game closed the lesson video at once and then
  crashed seeking to the instructor's first phrase in it. The port now ignores video calls on a closed video, so the
  lessons run, silently. Copy the real lesson videos from the game CD into that folder to hear the instructor.
- **Missing track and floor in widescreen.** The game only drew what fits on a 4:3 screen. Track
  pieces, scenery, cars and the big floor/table tiles at the sides of a wide screen were thrown away,
  which left black saw-tooth gaps. They are now drawn across the whole screen.
- **Square shadows.** Objects such as the snooker balls are flat pictures on a square. The see-through
  corners of that square used to cut a square hole out of the shadow underneath. Shadows are round again.
- **Frozen character animations.** The character introduction videos could freeze on their first frame.
  A video that stalls now carries on playing.
- **Back-face culling and colour keys** behave like the 1998 3D cards did, so nothing is drawn inside
  out or with black boxes around it.
- **High-DPI screens.** Windows display scaling no longer makes the game render at a lower resolution.
- **CPU usage.** The game's idle loop no longer keeps one CPU core at 100%.

### Gamepads
- Xbox (XInput), PlayStation DualShock 4 / DualSense, Switch Pro and anything listed in
  [`gamecontrollerdb.txt`](https://github.com/mdqinc/SDL_GameControllerDB). Up to 8 pads, with hot-plug.
- **Menus:** A selects, B or Back goes back, Start acts as Enter, and the D-pad or left stick moves.
- **Gamepad debugger:** set `gamepad_debugger = 1` to see which pads SDL found and which player each one is.
- **Pause:** Start on any pad pauses a race and resumes it (like P on the keyboard).
- **Races:** A accelerates, B brakes/reverses, X and Y are the other two controls. RT also accelerates
  and LT also brakes. You can change the layout with `pad_buttons` in `mmv3.ini`.
- **8 gamepads in share games.** The game's "player share" mode lets up to 8 players race with two
  players on each controller. Turn on **8 gamepads** in the F1 menu (or `eight_gamepads = 1`) and every
  player drives with a pad of their own instead, with the normal race controls: pad 1 is player 1, pad 2
  is player 2, and so on (the order the pads were connected; `gamepad_debugger = 1` shows the numbers).
  In a share game, players 1 and 2 are the first pair, 3 and 4 the second pair, and so on. A player
  without a pad of their own keeps the shared controls.

- **Saved profiles for pads.** On the main menu, press **Start** on a pad to join with a saved profile
  (a character saved with the game's SAVE CHARACTER). A card for that pad opens on the left of the screen:
  **left/right** goes through the saved profiles, the bottom face button (**A / Cross**) takes the one shown,
  and **B / Circle** closes the card without a change. Choose "NO PROFILE" to drop it again. In a game each pad with a profile then gets its character on the character screen by itself, as the next
  player in turn, so only the players without one pick there. Pads without a profile work as before.
  The card also offers the 8 characters without a profile. When the game starts, player one's card
  (pad 1) opens by itself on the main menu. Not used in player share and network games. `pad_profiles = 0` turns it off (Start then acts as Enter
  on the main menu again).

### Quality of life
- `mmv3.log` is written next to `MICRO.EXE`. It records the settings, any game files that could not be
  opened, video and sound setup, and crash details. Please attach it to bug reports.
- Works with portable copies of the game: if the installer's registry entries are missing, set the
  folders in `mmv3.ini` instead.

---

## Install with the setup

1. Download `MMV3-Setup-<version>.exe` from the [Releases](../../releases/latest) page and run it.
2. **Choose your game disc:** a disc image (`.iso`, `.cue`, `.bin`, `.img` or `.mdf`), or the drive or folder
   with the disc in it. If the disc is in a drive, setup finds it by itself. Setup checks the disc and
   tells you what it found before anything is copied.
3. Choose the install folder (default `C:\Games\MMV3`; not Program Files, because the game saves in its
   own folder).
4. Optional: tick **Make HD textures** and pick 2x, 3x or 4x.
5. Setup copies the game, downloads the newest MMV3 release from GitHub (if there is no internet, it
   installs the copy of MMV3 it carries), and adds Start menu and desktop shortcuts.

**Music:** the game's music is stored as CD audio tracks, which a `.iso` file cannot hold. With a `.cue/.bin`
image or the disc itself, setup saves the tracks to `music\track02.wav`, `track03.wav`, ... and MMV3 plays
them. With a `.iso` the game installs without music; you can add the tracks as 16-bit WAV files later, or
keep the disc in the drive (`cd_music = 1` uses the files when they are there, the disc otherwise).

To uninstall, use **Uninstall MMV3** in the Start menu or Windows Settings > Apps. It asks before
deleting your saved characters and settings.

## Install by hand

1. Copy the game from your disc to a folder: `MICRO.EXE` (on the disc it may be `MICRO.ENG`; keep that file
   too) with `SMACKW32.DLL` and the `LEVELS`, `STREAMS`, `TUNES` and `LOGOS` folders.
2. Unzip `mmv3-<version>-win32.zip` from the [Releases](../../releases) page into that folder, so that
   `ddraw.dll`, `mmv3.ini` and the `shaders` folder sit next to `MICRO.EXE`.
3. Start `MICRO.EXE` with no command-line arguments. Any argument switches the game to its old 8-bit
   software mode, which these features don't apply to.
4. Optional: edit `mmv3.ini` (see below) and put a current `gamecontrollerdb.txt` next to the DLL for
   extra pad mappings.

To remove MMV3, delete `ddraw.dll`, `mmv3.ini` and the `shaders`, `textures` and `luts` folders.
Settings from older versions in `mm3port.ini` are copied to `mmv3.ini` the first time MMV3 starts.

---

## Settings (`mmv3.ini`)

| Setting | Default | What it does |
|---|---|---|
| `fullscreen` | `1` | Borderless fullscreen on the current monitor (Alt+Enter toggles). |
| `window_width`, `window_height` | `1920`, `1080` | Window size when `fullscreen = 0`. |
| `render_width`, `render_height` | `0` | Internal 3D resolution. `0` means the same as the screen. With only `render_height` set, the width follows the screen's shape. |
| `render_scale` | `1.0` | Supersampling. Use `2.0` for 4x SSAA, or `0.5` for slow GPUs. |
| `vsync` | `1` | Sync to the monitor's refresh rate. |
| `widescreen` | `1` | Show more of the track on wide screens. |
| `f1_hint` | `1` | Show "PRESS F1 FOR SETTINGS" at the bottom of the menus. |
| `menu_4_3` | `1` | Keep the front-end menus 4:3. |
| `hud_edges` | `1` | Move the race HUD to the screen edges in widescreen. |
| `max_aspect` | *(empty)* | Limit for ultra-wide monitors, for example `21:9`. |
| `shaders` | `fxaa` | Post-processing chain, applied left to right, for example `fxaa,sharpen` or `crt`. Use `none` to turn it off. |
| `texture_filter` | `0` | `0` = as the game asks, `1` = always smooth, `2` = always pixelated. |
| `mipmaps` | `1` | Mipmapped textures in the 3D view. |
| `anisotropy` | `8` | Anisotropic filtering: `1` (off), `2`, `4`, `8` or `16`. |
| `msaa` | `4` | Multisample anti-aliasing: `0` (off), `2`, `4` or `8`. |
| `smaa` | `0` | Built-in SMAA-style anti-aliasing pass. |
| `hd_textures` | `1` | Use replacement textures from `textures\`. |
| `texture_dump` | `0` | Write every texture to `textures\dump\`. |
| `hd_cache_mb` | `256` | Memory for decoded replacement textures. |
| `upscaled_scale` | `0` | Which `textures\upscaled\<N>x` folder wins when a texture is in several: `0` = the largest, or `2`, `3`, `4`. |
| `soft_shadows` | `0` | Soft shadow edges. |
| `ssao` | `0` | Ambient occlusion: `0` off, `1` normal, `2` strong. |
| `lighting` | `0` | Per-pixel lighting. |
| `bloom` | `0` | `0` off, `1` low, `2` high. |
| `color_grade` | `off` | `off`, `vivid`, `warm`, `cool`, `film`, `sepia`, or a file name (without `.png`) from `luts\`. LUTs are PNG strips (for example 1024x32) or 512x512 images of 8x8 tiles. |
| `tilt_shift` | `0` | `0` off, `1` subtle, `2` strong. |
| `draw_distance` | `0` | `0` normal, `1` far, `2` max. |
| `subpixel` | `1` | Subpixel precision of the 3D models (no vertex wobble). |
| `smooth_shading` | `0` | Smooth shading of 3D models. |
| `smooth_angle` | `50` | Crease angle in degrees for smooth shading and subdivision. |
| `subdivision` | `0` | PN-triangle subdivision: `0` off, `1`, `2`. |
| `frame_smoothing` | `0` | Experimental extra frames between the game's frames. |
| `fix_culling` | `1` | `1` = draw everything visible on a wide screen, `2` = never cull at the sides, `0` = original behaviour. |
| `gamepad` | `1` | Use SDL2 gamepads. |
| `deadzone` | `8000` | Analog stick deadzone (0 to 32767). |
| `eight_gamepads` | `0` | In player share games, give every player their own pad (also in the F1 menu). |
| `pad_buttons` | `1,2,3,4` | Pad buttons for accelerate, brake, action 3 and action 4. 1 = A, 2 = B, 3 = X, 4 = Y, 5 = LB, 6 = RB, 11 = LT, 12 = RT. |
| `back_escape` | `1` | Back on any pad in a race acts as Esc (opens the same menu). |
| `start_pause` | `1` | Start on any pad pauses and resumes a race, like P on the keyboard. |
| `stick_input` | `0` | `1` lets the left stick steer and move in the menus too; by default only the D-pad does. |
| `menu_player1_only` | `1` | In the menus only pad 1 moves and selects; the other pads only join with Start and use their own card. |
| `pad_profiles` | `1` | Start on a pad on the main menu picks a saved profile for that pad (see Gamepads). |
| `gamepad_debugger` | `0` | Show every connected pad as a small icon on the right of the menus, with its player number at the top left. Buttons and sticks light up as you press them. |
| `reduce_cpu` | `1` | Keep the idle loop from using a whole CPU core. |
| `log` | `1` | Write `mmv3.log`. |
| `game_path`, `cd_path` | *(empty)* | Game folder and CD drive for copies without registry entries. |
| `cd_music` | `1` | Play `music\trackNN.wav` (ripped from the disc by the setup) instead of the CD audio tracks. Without the files the music comes from the disc. |

---

## Troubleshooting

- **Black screen or the game doesn't start:** look in `mmv3.log`. It names any file the game could not
  open and the graphics card/driver it found. The renderer needs OpenGL 3.3, which any GPU from the
  last decade supports.
- **Pad buttons do the wrong thing:** change the order in `pad_buttons`, then pick the joystick for your
  player in the game's controls menu. The game looks for pads at startup and when you press F8.
- **Track pieces still missing at the sides:** set `fix_culling = 2`. If they are still missing, send a
  screenshot (F12) and the log.
- **Slow with the new graphics options:** turn off MSAA or set it to 2x first, then ambient occlusion,
  subdivision and Draw distance Max. The log records the MSAA and anisotropic limits of your GPU.
- **A shadow does not get soft edges:** soft shadows recognise the game's shadows as dark, half-transparent
  polygons. The log lists the first few it found ("soft shadows: shadow polygon"). If it lists none, send
  the log and a screenshot.
- **Different `MICRO.EXE`:** the code fixes are checked against the original 1998 executable
  (557,568 bytes, 12 May 1998). With another build, the renderer, widescreen and gamepads still work,
  but the game-code fixes are switched off, and the log says so.

---

## Building

Cross-compile on Linux (or MSYS2 MINGW32 on Windows):

```
sudo apt install g++-mingw-w64-i686-win32 gcc-mingw-w64-i686-win32
# unpack SDL2-devel-2.30.x-mingw.tar.gz to deps/ and link it as deps/SDL2
make          # build/ddraw.dll
make test     # build/d3dtest.exe, a Direct3D smoke test, and build/scenetest.exe, a small 3D
              # scene for the graphics options (flat-shaded sphere and box, shadow, HUD quad)
make dist     # build/mmv3-<version>-win32.zip (with textures\texdump.exe)
make setup    # build/MMV3-Setup-<version>.exe (needs NSIS: sudo apt install nsis)
make upscale-dist ESRGAN_DIR=...   # build/mmv3-texture-upscaler-<version>-win64.zip
```

The setup's source is in `installer/`: `mmv3-setup.nsi` (the wizard) and `helper.cpp`, which reads disc
images (ISO 9660 / Joliet, raw `.bin` tracks and `.cue` sheets) and CD drives, rips the audio tracks, and
downloads releases. It must stay free of game files.

The GitHub Actions workflow in `.github/workflows/build.yml` builds everything on every push. Pushing a tag
such as `v0.9.0` publishes a release with the setup, the MMV3 zip and the texture upscaler; the setup
always installs the newest release.
[docs/TECHNICAL.md](docs/TECHNICAL.md) explains how the port works and lists the game addresses it patches.

## Known limits
- Network/IPX multiplayer goes through DirectPlay and is untouched.
- `texture_format = pal8` is experimental. With it, game textures get no mipmaps (HD replacements do).
- Frame smoothing is experimental (see above).
- The 3D effects work from the game's already projected and lit vertices, so the lighting, ambient
  occlusion and model smoothing rebuild positions from the screen and depth and add to the game's own
  lighting rather than replacing it. Flat sprites (such as the snooker balls) stay flat.

## Legal
MMV3 is an independent, unofficial compatibility layer. It is not affiliated with or endorsed by the
game's developer, publisher or trademark owners, whose names and trademarks belong to them. MMV3 and its
setup contain no game code, art, sound or other data: everything of the game is read from the copy you
own. Textures you dump or upscale are made from that copy and are for your own use.
