# How mmv3 works

## Why a ddraw.dll and not a recompiled decompilation
MICRO.EXE was built with MSVC in 1998 using register calling conventions (ECX/EDX) almost everywhere.
The Ghidra pseudocode in the decompilation output gets most of those conventions wrong, so it does not
recompile into a working game. A proxy `ddraw.dll` lets the original, known-good game code run
unchanged while everything that ties it to 1998 hardware (DirectDraw, Direct3D 5, winmm joysticks,
the 640x480 culling) is replaced or patched at runtime. Individual functions can later be moved into C
one by one behind the same hooks.

## Rendering (src/ddraw_impl.cpp, src/renderer.cpp)
- The game asks for IDirectDraw2, IDirect3D2 (and IDirect3D v1 during enumeration),
  IDirectDrawSurface3, IDirect3DTexture2 and IDirect3DDevice2. These are implemented with hand-written
  `__stdcall` vtables.
- The game always uses a 640x480x16 virtual screen. `SetDisplayMode` is emulated; no mode switch happens.
- All 3D goes through one call site, `DrawPrimitive(D3DPT_TRIANGLEFAN, D3DVT_TLVERTEX)` at 0x443590.
  Pre-transformed vertices are mapped from virtual 640x480 to the render target in the vertex shader,
  with w = 1/rhw for perspective-correct texturing and depth clamping.
- Textures are 256x256. `EnumTextureFormats` offers ARGB1555 (default), ARGB4444, RGB565 and optionally
  PAL8. Surfaces upload lazily to GL on first use after a Lock/Unlock or Blt.
- OpenGL renders into a disabled child window that covers the game window (own pixel format, CS_OWNDC);
  input still goes to the game window.
- Flip draws the scene target through the post-process chain (`shaders/<name>.glsl`, uniforms
  `Source`, `SourceSize`, `OutputSize`, `FrameCount`, input `vTexCoord`, output `FragColor`).
- The 8-bit software path (any command-line argument) is presented through a palette shader.

## Widescreen
With aspect ratio a, the visible virtual width is 480*a, so each side gets
E = (480*a - 640) / 2 extra virtual pixels (about 107 at 16:9). The 3D scene maps x in [-E, 640+E];
2D blits stay in the centred 640x480 area.

## Culling fix (src/patches.cpp, src/thunks.S)
The game culls against the fixed 640x480 screen in several places. Each test is widened by E per side,
only in the Direct3D path (0x4734c8 != 0) and only while the projection centre is 320 (full screen),
so split-screen views keep their original bounds.

| Address | Function | Change |
|---|---|---|
| 0x40A340 | per-polygon screen reject | jump to `Hook_ClassifyPoly` (same logic, wider bounds) |
| 0x448F80 | SetProjectionCentre (ECX=x, EDX=y) | jump to `Hook_SetProjCentre`, updates the extension |
| 0x4494A6 | object bounding-sphere test | operand now reads `g_cullHalfWidth` instead of 0x471fdc |
| 0x40D75D | car on-screen test | 14-byte patch calling `Stub_VisWiden` |
| 0x4544E0 | same test, second object type | 14-byte patch calling `Stub_VisWiden` |
| 0x42BC20 | call to FUN_00449eb0, ground-plane frustum for the floor tile grid | call to `Hook_GroundFrustum`, view width scaled by (320+E)/320 |

The floor/table is not made of ordinary culled polygons. FUN_0042bad0 builds a frustum (FUN_00449eb0,
EDX = view width, stack = height, focal x, focal y, far), intersects it with the ground plane
(FUN_00449f30) and FUN_004566b0 scan-converts the resulting polygon over the tile grid, drawing each
tile as an unculled quad (FUN_00457030). With a 4:3 frustum whole tiles were missing at the sides,
which showed as black saw-tooth edges. For the floor E = visible extension + cull_margin (at least 256
with fix_culling = 2).

Each site is checked against its original bytes first; on mismatch nothing is patched.

Useful globals: projection centre 0x471fdc/0x471fe0, focal length 0x471fe4, viewport width
0x4734d8, screen W/H 0x46cdbc/0x46cdc0, projected vertices 0x7ad8c0 (int16 x, int16 y, int32 z),
clip counter 0x7ad8b0.

## Input (src/input.cpp)
The game reads the keyboard with DirectInput (left alone) and joysticks with winmm
`joyGetNumDevs` / `joyGetDevCapsA` / `joyGetPosEx`. Those imports are hooked and answered from SDL2.

## Other hooks (src/dllmain.cpp)
- `RegOpenKeyExA` / `RegQueryValueExA`: if the game's key under `HKLM\Software\Toolbox Design` is missing,
  `Path` and `Drive` come from the ini (or the exe folder).
- `PeekMessageA`: sleeps 1 ms when the queue is empty (the game runs its logic at 25 Hz and otherwise
  spins a core). It also catches F1 for the settings menu before the game's accelerator table sees it.
- The 19 ddraw exports the game never calls are forwarded lazily to the system ddraw.dll.

## HUD at the screen edges (0.1.6)
FUN_00443cf0 draws one 2D sprite in the Direct3D path (ECX = sprite, EDX = x, stack = y, 2x flag,
colour, extra; ret 0x10). Its five call sites (0x40C166, 0x40C186, 0x40C50E, 0x40C52B, 0x43C812) go
through `Hook_Sprite2D`, which sets `g_hud2D` while it runs. In a race (mode 4) with a wide view, the
renderer moves each such primitive whose centre is in the left or right third of the 640-wide screen
by the view extension, so the HUD sits at the edges and centred messages stay centred (`hud_edges`).

## Sprite transparency and depth (0.1.6)
Sprites such as the snooker balls use ARGB1555 textures with alpha 0 outside the shape and are drawn
with alpha blending. Those texels still wrote depth, so shadows drawn afterwards were cut out in the
sprite's square. Textured draws with texture alpha and SRCALPHA blending (or colour keying) now
discard texels below alpha 0.5 (1-bit alpha) or 1/64.

## Smacker videos (0.1.6)
FUN_0045cd10 plays one frame when SmackWait (smackw32 ordinal 32) returns 0. Videos with sound are
timed from the sound buffer; if it never plays, the video froze on its first frame. `Hook_SmackWait`
switches a video to a timer (MSPerFrame at +0x10) once a frame is more than 4 frame times + 250 ms late.
The character introductions (FUN_0045ce60, index >= 0x6e) are only played when
SmackSoundUseDirectSound (ordinal 38) succeeded; both that and DirectSoundCreate are logged.

## Character video size (0.1.8)
On the character screens the game swaps a character's portrait sprite for the video sprite
(0x437B91). FUN_0045ce60 sets that sprite's size to the video's own size (bytes 6/7), and it is drawn
2x, so the 96x128 videos came out much bigger than the portrait. `Hook_Sprite2D` remembers the size of
each sprite drawn per screen position and scales the video sprite to the portrait last drawn at the
same place (`video_portrait_size`). The log records the sizes, and texture Load / GL upload counts per video.

The character cards are not drawn through FUN_00443cf0 but through FUN_0040b140 (called at 0x43690D,
ECX = sprite, EDX = x, stack = y, scale; width = w * scale >> 11). Card entries are 0x88 bytes from
0x519F24 with the sprite at +0x10. 0.1.9 hooks that call (`Hook_CardSprite`), remembers each card's
portrait sprite and scales the video sprite to it when the game swaps the video in.

## HD character videos (0.9.4)
FUN_0045ce60 opens a character video and, for index < 0x6E, has Smacker decode it straight into one of the
game's 256x256 8-bit texture pages: SmackToBuffer (ordinal 23) at the portrait sprite's place
(sprite bytes 4/5), pitch 0x100, height 0x100, buffer = the page. Each frame Stream_FinishedPaletteChange
calls SmackDoFrame (FrameNum at +0x374 = the frame decoded) and dx_00443170 copies the page into its
Direct3D texture, as 8-bit indices or through the index -> 16-bit texel table at 0x4C9F80.

`tools/videos/upscale-videos.cpp` (32-bit, because SMACKW32.DLL is) opens every streams video of at most
256x256 with the game's DLL (flags 0, no sound), decodes each frame into its own buffer, converts it with
the palette at +0x6C, adds an 8-pixel mirrored border, runs realesrgan-ncnn-vulkan on ~600 frames at a time,
crops, scales down for 2x/3x (box filter) and writes `videos\streams\<char>\<video>\NNNNN.jpg` and frames.txt.

`src/videohd.cpp`: `Hook_SmackOpen` looks for that folder (from "streams\" in the opened name),
`Hook_SmackToBuffer` records the rectangle and buffer, `Hook_SmackDoFrame` the frame number. A worker
thread decodes frames up to 12 ahead into a ring of 16. In `SurfaceUpload`, while such a video plays, a
texture whose rectangle matches the buffer (8-bit: same bytes; 16-bit: same as the table at 0x4C9F80) is
uploaded k times larger (k = HD width / video width, at most 4096 texels): the page enlarged without
filtering, the HD frame pasted into the rectangle, with the original texels' transparency. A texture that
does not match (for example a page copied before the next frame was decoded) is uploaded as usual.

## Gamepad debugger (0.2.0)

With `gamepad_debugger = 1`, `RunPostAndSwap` draws an overlay into the default framebuffer after the
post-processing chain, so shaders and the 4:3 menu box do not affect it. It is shown only while the game
is in its front end (`GameInMenus()`). Each of the 4 SDL slots that holds an open game controller gets
an icon on the right edge, stacked top to bottom; slot n is the game's joystick n+1, so the badge shows
n+1. The icon is built from flat rectangles and discs in a small shader, shows pressed buttons,
triggers and stick positions live, and the player number uses a 3x5 pixel font.
`MMV3_PADDEBUG_TEST=N` (environment) shows N fake pads for testing without hardware.

## Menu buttons (0.2.1)

In the front end the bottom face button (SDL A) and Start are written into the game's keyboard state as
Enter, and the right face button (SDL B) and Back as Esc, every frame after the game polls its input. The
game's own joystick button controls (4 to 15 in the map at 0x472c10) are cleared while the menus show
and restored for races, so a press is never seen twice. `SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS` is
0, so A is the bottom button and B the right one on Nintendo pads as well.

## F1 settings menu (0.3.0)

`Hook_PeekMessageA` sees every message before the game's `TranslateAcceleratorA` and window procedure.
F1 opens the menu (src/settings.cpp); while it is open, key messages go to the menu and are turned into
`WM_NULL`. `Hook_InputPoll` calls `SettingsTick` once per game frame for pad navigation (all pads
together, D-pad/stick, A, B). While the menu is open, and afterwards until every key and pad input is
released, the DirectInput key state (0x5443F0) and the joystick states (0x544530 + 4 * (n + 1)) are
cleared after the game's poll, so nothing reaches the game.

The renderer draws the menu into the default framebuffer after post-processing, like the gamepad
debugger, with a 5x7 pixel font made of rectangles. Changes apply at once: Display toggles borderless
fullscreen/windowed, Window size steps through presets that fit the monitor, Render resolution sets
`render_height` with `render_width = 0`, which `UpdateGeometry` now reads as "width follows the content
aspect ratio". On close, `ConfigSave` rewrites only the lines for `fullscreen`, `window_width`,
`window_height`, `render_width`, `render_height` and `eight_gamepads` in mmv3.ini (missing keys are
added to their section). `MMV3_SETTINGS_TEST=N` opens the menu at start with item N selected.

## 8 gamepads in share games (0.3.0)

The setup block is at `*(BYTE**)0x473580`: +0x6A number of players, +0x6C game type, +0x6D 4 for a
network game. Game type 9 is the "%d PLAYER SHARE" game, where two players share one controller
(FUN_00409b40 asks for players / 2 controllers). Per frame:

- FUN_00450fd0 (ECX = share flag) polls 8 input devices. Normally devices 0 and 1 are the two keyboard
  layouts (FUN_00450d20) and 2 to 7 are joysticks 0 to 5 (FUN_00450e60, ECX = joystick + 1, control
  word from the state at 0x544530 and the control masks at 0x472c10 + 0x40 * (joystick + 1)). In a share
  game device 0 is the keyboard and 1 to 7 are joysticks 0 to 6.
- FUN_00451060 (ECX = share flag, EDX = device) looks up the device's slot in setup +0x8A + device. In a
  normal game the word goes to player slot. In a share game it is split for players 2 * slot and
  2 * slot + 1: the first gets controls 0 to 3 turned sideways (up/down steer, right brakes, otherwise it
  accelerates by itself), the second controls 9 to 12. The 8 player words are stored at 0x5200B4.
- The share setup (FUN_00437xxx, game type 9 branch) runs the character selection once per pair and
  stores the pair's device at setup +0x2988 + pair, then writes setup +0x8A + device = pair.
- Races read a player's word through FUN_00451180 (`mov ax, [ecx*2 + 0x5200B4]; ret`, 9 bytes).

With `eight_gamepads = 1` that getter jumps to `Stub_PlayerControls` (thunks.S, keeps ECX/EDX), which
calls `Hook_PlayerControls`. In a share race (mode 4, type 9, not network) player n gets the control
word of SDL pad slot n, built exactly like FUN_00450e60 does for a pad in a normal race: the pad state in
the game's format (buttons << 4, 1 right, 2 left, 4 down, 8 up past 10% of the range) masked with the
pad's row of the control table. So every player has the full race controls on their own pad: steer with
the stick or D-pad, `pad_buttons` to accelerate and brake. A player whose pad slot is empty keeps the
word the game computed (keyboard or shared pad). Everywhere else the getter returns the stored word
unchanged. Up to 8 SDL pads are opened (previously 4) and `joyGetNumDevs` reports 8.

While the front end shows (`GameInMenus()`) and the menu is closed, `DrawF1Hint` writes "PRESS F1 FOR
SETTINGS" centred at the bottom of the window in the same font (`f1_hint`).

## Graphics options (0.4.0)

All of these are on the F1 menu's Graphics page (src/settings.cpp, `ChangeGraphics`) and in `[Graphics]`.
`R::GraphicsChanged` rebuilds what a change needs; `ConfigSave` writes the keys back.

### Scene target
The scene framebuffer has up to three colour attachments: 0 colour (RGBA8), 1 linear view depth (R32F),
2 shadow mask (R8). 1 and 2 exist only when an effect needs them (`NeedInfo`, `soft_shadows`). With
`msaa` they are multisampled renderbuffers (depth too) resolved by `glBlitFramebuffer` into the textures
at present (`ResolveScene`). Clears use `glClearBufferfv` per attachment, so the game's clear colour only
goes to attachment 0.

The game's vertices are already projected: FUN_00449250 computes x = cx + X * (f / Z) >> 16 with the
focal length f in 16.16 at 0x471FE4, and dx_00443590 (0x443590) writes rhw = 1 / (Z + bias) and
sz = (Z + bias) / 65536, where bias is 0x46CD74: 0 for the 3D world and 1000 or more for the HUD and the
2D sprite layers (FUN_0040b0a0, FUN_0040b140, the race frame at 0x448770). The scene shader writes
1 / gl_FragCoord.w (= Z) to attachment 1, or 0 for 2D. A draw is 2D when `g_hud2D` is set, the bias is
>= 1000 (`GameHudLayer`), or it uses ZFUNC ALWAYS (FUN_004429f0 sets that for the last 2D pass) or has
the z-buffer off entirely. View-space positions are rebuilt as ((x - 320) Z / f, (y - 240) Z / f, Z).

### Textures
RGBA textures get a mipmap chain (`glGenerateMipmap`) unless they change often (more than 3 CPU writes:
videos). Before upload, texels with alpha 0 take the colour of their visible neighbours
(`TexBleedTransparent`) so filtering and mipmaps do not darken sprite edges. 3D draws sample with
LINEAR_MIPMAP_LINEAR and `GL_TEXTURE_MAX_ANISOTROPY`; 2D draws use level 0. 8-bit (pal8) game textures are
filtered in the shader and have no mipmaps.

### Texture packs (src/texpack.cpp)
The hash is FNV-1a 64 over: width, height, bits per pixel, the R/G/B/A masks, the colour key (or -1), the
visible bytes of each row, and for 8-bit textures the 256 RGB palette entries (`TexHash` in ddraw_impl.cpp).
It is taken at upload, after `Texture::Load` copied the system-memory texture into the one the game draws
with, so the same picture always has the same name. Dumps go through a writer thread
(stb_image_write). Replacements are found by scanning `textures\upscaled\` first and then the rest of `textures\` (not `dump\`), so hand-made files override upscaled ones, for `<16 hex digits>.png`
(also `<hash>_anything.png`), decoded with stb_image, bled and cached (LRU, `hd_cache_mb`), and uploaded in
place of the game's pixels at their own size.

Video detection (0.6.9): a surface is dynamic once its pixels changed between GL uploads 3 times in a row,
each within 2 s of the last (`changes`, `changeTick`). Writes before the first upload do not count, and
`Texture::Load` adds one write to the destination instead of copying the source's write count. (Until 0.6.8
the destination took the source's count; the game loads every texture through a few reused system-memory
surfaces, so all but the first three textures were treated as videos and never dumped or replaced.)
Dumps are also queued from `Texture::Load` (not for 8-bit textures, or a load into the same texture within 2 s
of the previous one), so textures loaded for a race but not drawn are saved too.

### Effects (renderer.cpp, `RunEffects`)
Order: SMAA (edges, blend weights, blending; the coverage of each pixel along an edge comes from the end
shapes of the edge with the line construction of SMAA's area texture, evaluated at the pixel centre, no
diagonal or corner detection) -> ambient occlusion (12-tap scalable ambient obscurance with a cosine
falloff, radius 15 or 22 virtual pixels) and the shadow mask, blurred together with a depth-aware 9-tap
separable blur -> compose (AO, shadow darkening, per-pixel light from normals rebuilt from depth) -> bloom
(bright pass at half resolution, blurred at 1/2 and 1/4) -> tilt-shift (separable blur growing towards the
top and bottom) -> grading (bloom added, 3D LUT) -> the user's shader chain.

**Soft shadows:** a draw is treated as a shadow when it is 3D, blended SRCALPHA/INVSRCALPHA and every
vertex colour is dark (RGB <= 80) and partly transparent (alpha 8..247). Such draws write only the shadow
mask (MAX blending) instead of darkening the colour; other draws cover the mask the way they cover the
colour. The compose pass darkens by the blurred mask. The first matches are logged.

### Smooth shading and subdivision
Draws are collected per segment (state batches between texture uploads, clears and presents) and drawn
together in `FlushBatch`. Corners of 3D triangles at exactly the same projected position (x, y, rhw bits)
are one model vertex. Per corner, the normals of the faces within `smooth_angle` of its own face are
averaged (weighted by corner angle). Smooth shading also averages the vertex colours and specular of those
faces when they are the same material (same hue, same alpha). Subdivision builds a PN triangle (Vlachos et
al. 2001) per triangle from the corner normals; an edge touching a crease vertex (any two faces there more
than `smooth_angle` apart) stays straight, so hard edges keep their shape and neighbouring patches share
identical edges (no cracks). Patches are evaluated at (level + 1)^2 triangles and projected back with the
same f; texture coordinates, colours and sz are interpolated linearly in view space.

### Frame smoothing (experimental)
In races the drawn triangles and clears of each frame are recorded (`FrameRec`). At present, triangles are
matched to the previous frame by draw state, texture coordinates and colour; triangles unique in both
frames give the median screen motion, and among equal triangles each takes the one nearest to where that
motion predicts. `R::IdleTick`, called from the `PeekMessageA` idle path, redraws the last frame with each
vertex moved by its motion times the fraction of the measured game frame time that has passed, at most
once per display refresh and only while less than 95 % of a game frame has passed. A frame in which a
texture used earlier in it is uploaded again is not replayed.

### Draw distance
`draw_distance` 1 keeps at least 256 virtual pixels per side for polygon and object culling and the floor
area; 2 turns off side culling of polygons and objects (like `fix_culling = 2`) and uses 512 for the floor.

## Pad profiles (0.4.1)

`src/profiles.cpp`, run from `Hook_InputPoll` once per frame (`ProfilesTick`).

- **Saved characters.** The PC version kept the PlayStation memory card format in `savetest.bin` in the
  game folder (`Registry_GetInstallDrive` 0x4133F0, ECX = path out): "SAVE", then 15 directory entries of
  0x16 bytes with the file name `BESLES-00016` + 8 hex digits (empty = free). Slot n has a 0x200 byte header
  at 0x200 + n * 0x800 (title at +4: `<game title> (03.<character 0-7>.<name>)`) followed by 0x580 bytes
  of encoded character data. The load screen (FUN_00430520) lists them from the titles.
- **Party.** The setup block holds the party: setup[0x9C] characters of 0x510 bytes from +0xCC (name at
  +1, character at +0xA, "saved" flag at +0xB, best times at +0xC / +0xB8 / +0x164 / +0x210) and their
  file ids at +0x294C + 5 * n (byte 0, then the 4 bytes of the file name's hex digits). Loading
  (0x430800) decodes the data with FUN_00422770 (ECX = 0, EDX = source, length 0x510, destination), sets
  the id, the name from the title and the saved flag, increments setup[0x9C] and merges the character's
  best times into the record tables at +0x2A28 + 0x40 * track. `LoadIntoParty` does the same without the
  load screen.
- **Main menu** is front-end screen 6 (0x517690; screen table at 0x4722B8, 3 dwords per screen: init, 0,
  tick). There Start on a pad opens that pad's picker. While a pad is in it (and until its buttons are
  let go), its joystick state is zeroed after the poll and `InputMenuPad` leaves it out, so the menu does
  not move; on the main menu Start no longer counts as Enter for any pad.
- **Character screen** is screen 0 (init 0x45F700, tick 0x45FBC0). setup[0x9E] is the player choosing,
  setup[0x6A] the number of players, 0x51789D the screen state (11 = waiting; 0x460080 reads the
  unassigned devices with FUN_00450FA0 and fire calls FUN_00460AE0). For a party character, FUN_00460AE0
  stores it in setup[0x29B2 + 0x10 * player] and setup[0x2988 + player], records 0x51787C[device] = player
  (copied to setup +0x8A when everybody has chosen) and the device bit in 0x517894 (unless 0x5178A1, where
  one controller chooses for all), then calls FUN_00460A40(ECX = 3), which goes to state 3: next player,
  list rebuilt (FUN_0045F920 leaves out characters taken already), or the next screen after the last one.
  `CharacterScreen` does exactly this in state 11 for the next pad with a profile, with the pad's own
  device (joystick slot + 2), loading the profile into the party first if it is not there yet. Only in
  multiplayer (setup[0x6A] >= 2), not in network games and not in share games (type 9), where the screen
  chooses per pair of players.
- `DrawProfiles` (renderer.cpp) draws the cards in the bar left of the 4:3 menu.

## Subpixel precision (0.5.1)
FUN_00449250 projects a model vertex (ECX = int16 x,y,z; EDX = 3x3 int16 rotation in 4.12 fixed point at
+0x00, int32 translation at +0x14; stack = output xy, output z; ret 8):
x = (focal / z) * X >> 16 + centre, with focal at 0x471FE4 (16.16) and z clamped to focal >> 18. The
result is stored as int16 x, int16 y, so every vertex of the 3D world is rounded down to a whole pixel of
the 640x480 virtual screen. dx_00443590 converts those integers to the D3DTLVERTEX buffer at 0x4CC7B8,
which is why models wobble as they move, more visibly the higher the render resolution.

`Hook_Project` replaces FUN_00449250. It computes the same integers bit for bit (32-bit wrap-around
included; checked against the original code in an emulator over 200,000 random inputs), so culling,
clipping and game logic are unchanged. For outputs inside the projected vertex array at 0x7AD8C0
(4096 slots) it also keeps the position without the >> 12 and >> 16 truncations as floats, together
with the packed integers it wrote. `Stub_DxPoly` (5-byte jump at 0x443590) records ECX (polygon,
vertex indices at +4 + 12 * i) and EDX (vertex array). `DV_DrawPrimitive` passes the vertices through
`PatchesSubpixel`, which puts the float position back for each vertex when the call comes from that
routine with the 0x4CC7B8 buffer, the slot still holds the integers that were projected (some effects
write the array directly) and the float is within 3 pixels of the integer. Vertices shared by
neighbouring polygons come from the same slot, so edges stay closed. `subpixel = 0` (or the F1 menu)
switches the use off at once; the replacement itself stays installed.

## Offline texture dump (tools/texdump, texdump.exe)
Level files (`LEVELS\<theme>\<theme>N.BIN`, `FRONT\FRONTEND.BIN`, `FRONT\PRERACE.BIN`, `cached.bin`) are
chunk files: 4-byte tag, 4-byte little-endian size, data. `PALE` (1024 bytes) is the palette as B,G,R,0 per
entry and each `PAGE` (65536 bytes) is a 256x256 8-bit page; the loader (around 0x413A00) puts page pointers
in 0x5930E4[] and the palette pointer in 0x5940E8. `.TBS` files hold only sound samples (`SAMP`).
In ARGB1555 mode FUN_00443370 builds the table index 0 -> 0, i -> 0x8000 | (R&0xF8)<<7 | (G&0xF8)<<2 | B>>3
and dx_00443170 writes each page through it into one system-memory texture, then `Texture::Load`s it into
the page's own texture (slots 0..25, plus 0x80..0x82). texdump.exe repeats that conversion and `TexHash`, so
its PNGs have the in-game dump's names and pixels (checked against the in-game dump: all 11 POOL1 pages,
cached.bin and PRERACE pages match).
Slots 0x80..0x82 are the car pages: FUN_00414420 reads one car's entry from `CARS.BIN` ("CARS", directory of
offset/size pairs, each entry a chunk file with 3 PAGEs) and copies a 128x128 picture of it into a quadrant
of those pages per race slot, so their contents depend on the cars in the race and are not dumped offline.

## CD music from files (0.9.0)

The game plays its music as CD audio: `Music_InitMCI` opens the `cdaudio` MCI device (time format TMSF),
and each music cue is an `MCI_PLAY` with `MCI_FROM`/`MCI_TO` around one track (tracks 2 to 8); a timer in the
game stops it. The volume is set with `auxSetVolume` on the first aux device whose caps say
`AUXCAPS_CDAUDIO`. When `music\trackNN.wav` files exist (the setup rips them from a `.cue/.bin` image or the
disc), `src/cdmusic.cpp` hooks `mciSendCommandA` and the `aux*` functions in the game's import table:
opening `cdaudio` returns a fake device, `MCI_PLAY` streams `trackNN.wav` (16-bit PCM) through `waveOut` on
its own thread, `MCI_STOP`/`MCI_CLOSE` stop it, and a fake CD aux device takes the music volume, which is
applied to the samples so the rest of the game's sound is not affected. Without the files nothing is
hooked and the real CD drive is used.

## Setup (installer/)

`installer/helper.cpp` reads the player's disc: ISO 9660 with Joliet names, in 2048-byte images or raw
2352/2336/2448-byte sector images (`.bin`, `.img`, `.mdf`), `.cue` sheets (data track plus `AUDIO`
tracks, little- or big-endian), or a drive/folder (audio via `IOCTL_CDROM_READ_TOC` and
`IOCTL_CDROM_RAW_READ`). The game folder is the one whose `LEVELS` holds `CARS.BIN`; it also needs the
program (`MICRO.EXE` or the disc's `MICRO.ENG`/`.FRA`/...), `SMACKW32.DLL`, the front-end level files and
`STREAMS`. The program is SHA-256 checked against the known 1998 build (others install with a warning).
`LEVELS`, `STREAMS`, `TUNES`, `LOGOS` and the top-level program, video and help files are copied; the disc's
own installer and DirectX are not. Releases are fetched with WinHTTP from the GitHub API
(`releases/latest`) and unpacked with miniz.
