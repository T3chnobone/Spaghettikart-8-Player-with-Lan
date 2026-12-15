// Code patches for MICRO.EXE (SHA-256 2ff81b60...dfaf, 557,568 bytes, 12 May 1998).
//
// The game projects its 3D world into a fixed 640x480 virtual screen and culls against it in
// three places. When the renderer shows extra columns on each side (widescreen), geometry that is
// now visible was still being thrown away; this is the "floor/track polygons disappear at the edges
// in widescreen" bug. The patches widen each test by g_viewExtension pixels per side:
//
//   0x40A340  per-polygon screen reject (FUN_0040a340)      -> reimplemented below
//   0x449410  per-object bounding-sphere frustum test        -> uses g_cullHalfWidth instead of the
//             (FUN_00449410, reads the projection centre X)     projection centre (0x4494A6 operand)
//   0x448F80  SetProjectionCentre (FUN_00448f80)             -> hooked to keep g_cullHalfWidth current
//   0x40D75D  car on-screen test (FUN_0040d670)              -> widened via Stub_VisWiden
//   0x4544E0  same test, second object type (FUN_00454xxx)   -> widened via Stub_VisWiden
//   0x42BC20  ground-plane frustum for the floor tile grid    -> Hook_GroundFrustum widens it
//
// The extension is only applied in the Direct3D path (the software rasteriser clips to 640 pixels)
// and only while the projection centre is the full-screen one (x = 320), so split-screen quadrants
// keep their original bounds.
#include "common.h"
#include <string.h>
#include <math.h>
#include "renderer.h"

bool g_gameKnown = false;

extern "C" {
void Stub_PlayerControls();  // thunks.S
int g_cullHalfWidth = 320;   // read by the patched 0x4494A6 instruction
int g_visExt = 0;            // read by Stub_VisWiden
int g_polyExt = 0;           // read by Hook_ClassifyPoly
int g_floorExt = 0;          // read by Hook_GroundFrustum
void Stub_VisWiden();        // thunks.S
}

// Game globals (absolute addresses in MICRO.EXE's .data)
#define G_INT(addr) (*(volatile int*)(addr))
static const uintptr_t kClipCounter   = 0x7ad8b0;  // next free clip vertex slot
static const uintptr_t kProjVerts     = 0x7ad8c0;  // projected vertices: int16 x, int16 y, int32 z
static const uintptr_t kScreenW       = 0x46cdbc;
static const uintptr_t kScreenH       = 0x46cdc0;
static const uintptr_t kProjCentreX   = 0x471fdc;
static const uintptr_t kProjCentreY   = 0x471fe0;
static const uintptr_t kHardware3D    = 0x4734c8;  // non-zero when the Direct3D path is active
static const uintptr_t kGameMode      = 0x4734f0;  // 1/3 = front end, 4 = race (see FUN_00450d20)
static const uintptr_t kKeyState      = 0x5443f0;  // DirectInput keyboard state, 256 bytes
static const uintptr_t kInputPoll     = 0x440ea0;  // FUN_00440ea0: keyboard + joystick poll
static const uintptr_t kJoyMap        = 0x472c10;  // [pad 0..16][control 0..15] joystick state masks
static const uintptr_t kJoyState      = 0x544530;  // [0] = pads found, [1..16] = state of joystick n-1
static const uintptr_t kPlayerCtl     = 0x5200b4;  // uint16 control word of each of the 8 players
static const uintptr_t kGameSetup     = 0x473580;  // pointer to the game setup: +0x6C game type, +0x6D net
static const uintptr_t kPlayerCtlGet  = 0x451180;  // FUN_00451180: returns kPlayerCtl[ECX]

struct PV { int16_t x, y; int32_t z; };
static inline const PV& Vert(int i) { return ((const PV*)kProjVerts)[i]; }

static void UpdateExtension(int cx) {
    // Only for the full-screen 3D view of the Direct3D path; split-screen views keep their bounds.
    bool active = g_cfg.fix_culling && G_INT(kHardware3D) != 0 && cx == 320 && g_viewExtension > 0;
    int view = active ? g_viewExtension : 0;
    // Draw distance (F1 Graphics): far keeps 256 extra pixels per side, max does no left/right culling.
    int margin = g_cfg.draw_distance == 1 ? (g_cfg.cull_margin > 256 ? g_cfg.cull_margin : 256) : g_cfg.cull_margin;
    bool noCull = g_cfg.fix_culling == 2 || g_cfg.draw_distance >= 2;
    int world = !active ? 0 : noCull ? 4000 : view + margin;
    if (world != g_polyExt || view != g_visExt || cx + world != g_cullHalfWidth)
        Log("culling bounds: centre %d, visible extension %d, culling extension %d per side", cx, view, world);
    g_cullHalfWidth = cx + world;   // object bounding spheres
    g_polyExt = world;              // polygons
    g_visExt = view;                // cars: keep to what is visible (the game may use this for gameplay)
    // Floor tiles: the area is built from a frustum, so a huge value would only cost speed.
    if (noCull && margin < 256) margin = 256;
    if (g_cfg.draw_distance >= 2 && margin < 512) margin = 512;
    g_floorExt = active ? view + margin : 0;
}

// Called by the renderer whenever the visible width changes (window resize, menu <-> race). The game
// sets its projection centre only when a view is set up, so the bounds must follow the renderer too,
// not just SetProjectionCentre.
void PatchesRefreshCulling() {
    if (!g_gameKnown || !g_cfg.fix_culling) return;
    UpdateExtension(G_INT(kProjCentreX));
}

// FUN_00448f80: stores the projection centre (ECX = x, EDX = y).
extern "C" void __attribute__((fastcall)) Hook_SetProjCentre(int cx, int cy) {
    G_INT(kProjCentreX) = cx;
    G_INT(kProjCentreY) = cy;
    UpdateExtension(cx);
}

// FUN_0040a340: classifies a polygon (ECX = polygon record) against the screen.
// Returns 0 to reject, otherwise 0x8000 with bit 0 = needs right clip, bit 1 = needs left clip.
// Same logic as the original, but the reject bounds include the widescreen extension.
extern "C" int __attribute__((fastcall)) Hook_ClassifyPoly(const uint8_t* poly) {
    G_INT(kClipCounter) = 0x200;
    const int n = *(const uint16_t*)(poly + 2);
    if (n != 3 && n != 4) return 0x8000;
    int idx[4];
    for (int i = 0; i < n; i++) idx[i] = *(const int16_t*)(poly + 4 + 12 * i);

    const int W = G_INT(kScreenW), H = G_INT(kScreenH);
    const int ext = g_polyExt;
    int x[4], y[4];
    for (int i = 0; i < n; i++) {
        const PV& v = Vert(idx[i]);
        if (v.z <= 0) return 0;              // any vertex behind the camera rejects (original)
        x[i] = v.x; y[i] = v.y;
    }
    // Back-face test on the first three vertices (screen space, y down).
    if ((y[2] - y[0]) * (x[0] - x[1]) + (y[0] - y[1]) * (x[0] - x[2]) > 0) return 0;

    bool allAbove = true, allBelow = true, allLeft = true, allRight = true, anyRight = false, anyLeft = false;
    for (int i = 0; i < n; i++) {
        allAbove &= y[i] < 0;
        allBelow &= y[i] > H;
        allLeft &= x[i] <= -ext;
        allRight &= x[i] >= W + ext;
        anyRight |= x[i] > W;
        anyLeft |= x[i] < 0;
    }
    if (allAbove || allBelow || allLeft || allRight) return 0;
    int r = anyRight ? 0x8001 : 0x8000;
    if (anyLeft) r |= 2;
    return r;
}

// FUN_00449eb0 (called once, at 0x42BC20, by the track renderer FUN_0042bad0): sets up the view
// frustum used to work out which part of the ground plane is visible. ECX = output buffer,
// EDX = view width, stack = view height, focal x, focal y, far distance. The floor/table is a grid
// of large tiles; FUN_004566b0 scan-converts the ground polygon cut out by this frustum and draws
// only the tiles inside it. With a 640-wide view the frustum is 4:3, so in widescreen whole tiles
// were missing at the sides (the black saw-tooth edges). The width is scaled by the extension.
typedef void(__attribute__((fastcall)) * GroundFrustumFn)(void*, int, int, int, int, int);
extern "C" void __attribute__((fastcall)) Hook_GroundFrustum(void* out, int w, int h, int fx, int fy, int farz) {
    int ext = g_floorExt;
    int cx = G_INT(kProjCentreX);
    int nw = (ext > 0 && cx > 0) ? (int)((long long)w * (cx + ext) / cx) : w;
    static int lastW = -1, lastNW = -1;
    if (w != lastW || nw != lastNW) { Log("floor area: view width %d -> %d", w, nw); lastW = w; lastNW = nw; }
    ((GroundFrustumFn)0x449eb0)(out, nw, h, fx, fy, farz);
}

// FUN_00443cf0 draws one 2D sprite in the Direct3D path (ECX = sprite, EDX = x, stack = y, 2x flag,
// colour, extra; ret 0x10). Its callers are patched to come through here so the renderer knows the
// primitives belong to the HUD and can move them to the screen edges in widescreen.
volatile int g_hud2D = 0;
volatile float g_spriteScaleX = 1, g_spriteScaleY = 1;
typedef void(__attribute__((fastcall)) * Sprite2DFn)(void*, int, int, int, int, int);

// Character videos: on the character screens the game swaps a character's portrait sprite for the
// video sprite (0x437B91), whose size FUN_0045ce60 sets to the video's size (bytes 6/7). With the
// streams videos (96x128) and the sprite drawn at 2x that came out much bigger than the portrait it
// replaces. The size of the sprite last drawn at the same place is remembered and the video is
// scaled to it.
struct SpriteSpot { int16_t x, y; uint16_t w, h; };   // w/h in screen units (after any 2x)
static SpriteSpot s_spots[64];
static int s_spotNext = 0;
static bool IsVideoSprite(const uint8_t* spr) {
    const uint8_t* table = *(const uint8_t* const*)0x5934e4;
    const uint8_t* info = *(const uint8_t* const*)0x5940fc;
    if (!table || !info) return false;
    return spr == table + *(const int32_t*)(info + 0x5c) * 8 || spr == table + *(const int32_t*)(info + 0x2c) * 8 + 8;
}
extern "C" void __attribute__((fastcall)) Hook_Sprite2D(void* sprv, int x, int y, int dbl, int a, int b) {
    const uint8_t* spr = (const uint8_t*)sprv;
    int k = dbl ? 2 : 1;
    int16_t sx = (int16_t)x, sy = (int16_t)y;
    if (spr && GameInMenus() && g_cfg.video_portrait_size) {
        if (IsVideoSprite(spr)) {
            bool found = false;
            for (int i = 0; i < 64 && !found; i++) found = s_spots[i].w && s_spots[i].x == sx && s_spots[i].y == sy;
            static int missLogged = 0;
            if (!found && missLogged < 3) {
                missLogged++;
                Log("video portrait at %d,%d (%dx%d%s): no portrait drawn there to size it to", sx, sy, spr[6], spr[7],
                    dbl ? ", 2x" : "");
            }
            for (int i = 0; i < 64; i++) {
                const SpriteSpot& s = s_spots[i];
                if (s.w && s.x == sx && s.y == sy) {
                    g_spriteScaleX = (float)s.w / (spr[6] * k);
                    g_spriteScaleY = (float)s.h / (spr[7] * k);
                    static const void* logged = nullptr;
                    if (logged != spr) {
                        Log("video portrait at %d,%d: video %dx%d%s, portrait %dx%d, scaled %.2f x %.2f", sx, sy,
                            spr[6], spr[7], dbl ? " (2x)" : "", s.w, s.h, g_spriteScaleX, g_spriteScaleY);
                        logged = spr;
                    }
                    break;
                }
            }
        } else {
            int i = 0;
            while (i < 64 && !(s_spots[i].w && s_spots[i].x == sx && s_spots[i].y == sy)) i++;
            if (i == 64) { i = s_spotNext; s_spotNext = (s_spotNext + 1) % 64; }
            s_spots[i] = { sx, sy, (uint16_t)(spr[6] * k), (uint16_t)(spr[7] * k) };
        }
    }
    g_hud2D = 1;
    ((Sprite2DFn)0x443cf0)(sprv, x, y, dbl, a, b);
    g_hud2D = 0;
    g_spriteScaleX = g_spriteScaleY = 1;
}

// FUN_0040b140 draws a character card's portrait on the character screens (called at 0x43690D with
// ECX = sprite, EDX = x, stack = y, scale; ret 8). The card entries are 0x88 bytes from 0x519F24 with
// the sprite at +0x10. When a character's video starts, the game puts the video sprite (sized to the
// video, 96x128) in place of the portrait sprite, so the card grew. The portrait each card showed
// before is remembered and the video is scaled to its size.
typedef void(__attribute__((fastcall)) * Sprite3DFn)(void*, int, int, int);
static const uint8_t* s_cardPortrait[16];
extern "C" void __attribute__((fastcall)) Hook_CardSprite(void* sprv, int x, int y, int scale) {
    const uint8_t* spr = (const uint8_t*)sprv;
    if (spr && g_cfg.video_portrait_size) {
        int card = -1;
        for (int i = 0; i < 16; i++)
            if (*(const uint8_t* const*)(0x519f24 + i * 0x88 + 0x10) == spr) { card = i; break; }
        if (card >= 0) {
            if (!IsVideoSprite(spr)) s_cardPortrait[card] = spr;
            else if (const uint8_t* p = s_cardPortrait[card]) {
                if (spr[6] && spr[7] && p[6] && p[7] && (p[6] != spr[6] || p[7] != spr[7])) {
                    g_spriteScaleX = (float)p[6] / spr[6];
                    g_spriteScaleY = (float)p[7] / spr[7];
                    static const void* logged = nullptr;
                    if (logged != p) {
                        Log("video portrait on card %d: video %dx%d, portrait %dx%d, scaled %.2f x %.2f", card, spr[6], spr[7],
                            p[6], p[7], g_spriteScaleX, g_spriteScaleY);
                        logged = p;
                    }
                }
            } else {
                static int missLogged = 0;
                if (missLogged++ < 3) Log("video portrait on card %d: no earlier portrait seen to size it to", card);
            }
        }
    }
    g_hud2D = 1;
    ((Sprite3DFn)0x40b140)(sprv, x, y, scale);
    g_hud2D = 0;
    g_spriteScaleX = g_spriteScaleY = 1;
}

int GameMode() { return g_gameKnown ? G_INT(kGameMode) : -1; }
bool GameInRace() { return GameMode() == 4; }
float GameFocalLength() {
    // 0x471FE4 holds the focal length in 16.16 fixed point (FUN_00449250: x = cx + X * (f / z) >> 16).
    if (!g_gameKnown) return 400.0f;
    int f = G_INT(0x471fe4) >> 16;
    return (f >= 50 && f <= 4000) ? (float)f : 400.0f;
}
// 0x46CD74 is the depth bias the game adds to every vertex before 1/z: 0 for the 3D world, 1000 and up
// while it draws the HUD and other 2D layers (FUN_0040b0a0, FUN_0040b140, the race frame at 0x448770).
bool GameHudLayer() { return g_gameKnown && G_INT(0x46cd74) >= 1000; }
bool GameInMenus() { int m = GameMode(); return m == 1 || m == 3; }

// Replaces the per-frame input poll call in the main loop (0x43E9E9). After the game has read the
// keyboard, the pad is added as arrow keys, Enter and Esc while the front end is showing, so the
// menus work with a pad exactly as they do with the keyboard.
// Character screen: its tick (screen table entry 0, 0x45FBC0, a jump to 0x45FBD0) comes through here
// so we know when it is showing. 0x517690 alone is not enough: the PC front end's main menu is not in
// that screen table and leaves it at 0.
static volatile unsigned s_pollFrame = 0, s_charTickFrame = 0x80000000u;
extern "C" int Hook_CharSelectTick() {
    s_charTickFrame = s_pollFrame;
    return ((int (*)())0x45fbd0)();
}
bool GameCharacterSelect() { return g_gameKnown && GameInMenus() && s_pollFrame - s_charTickFrame <= 2; }

// Start pauses a race (0.7.2). The game's own pause is the P key, read inside its input poll
// (FUN_00440EA0): in a race (mode 4) that is running (0x592E00 == 2), with the 10-poll repeat guard
// at 0x470B14 at 0, it sets the pause request 0x4734D4 to "not paused now" (FUN_00448C30 returns
// 0x50D2E0, the paused flag) and reloads the guard. The race loop then shows the PAUSED screen
// (Game_DrawPausedScreen) until the request goes back to 0. A pad's Start does the same here, right
// after that poll, so P on the keyboard and Start on any pad toggle the same pause.
static void RacePauseTick() {
    static unsigned prevStart = 0;   // Start held last poll, bit n = pad slot n
    unsigned start = 0;
    for (int i = 0; i < 8; i++) if (InputMenuPadSlot(i).start) start |= 1u << i;
    unsigned pressed = start & ~prevStart;
    prevStart = start;
    if (!g_cfg.start_pause || !pressed || GameMode() != 4) return;
    if (G_INT(0x592e00) != 2 || G_INT(0x470b14) != 0) return;
    int paused = G_INT(0x50d2e0) != 0;
    G_INT(0x4734d4) = !paused;
    G_INT(0x470b14) = 10;
    Log("race %s with Start on pad %d", paused ? "resumed" : "paused", __builtin_ctz(pressed) + 1);
}

extern "C" void Hook_InputPoll() {
    ((void (*)())kInputPoll)();
    s_pollFrame++;
    {   // Diagnostics: front-end screen (0x517690) and the number-of-players screen's tick
        static int lastScreen = -1;
        int sc = G_INT(0x517690);
        if (sc != lastScreen) { Log("front-end screen %d (game mode %d)", sc, GameMode()); lastScreen = sc; }
    }
    static int lastMode = -2;
    int mode = GameMode();
    if (mode != lastMode) { Log("game mode %d (%s)", mode, GameInMenus() ? "menus" : "not menus"); lastMode = mode; }
    ProfilesHoldAttract();   // before anything below can return early (e.g. with the F1 menu open)
    if (!g_cfg.gamepad) {
        SettingsTick();
        if (SettingsInputBlocked()) memset((void*)kKeyState, 0, 256);
        return;
    }

    // Joystick control masks. In races they follow pad_buttons (control 4 = accelerate, 5 = brake).
    static DWORD raceMap[17 * 16];
    static bool saved = false;
    static int applied = -1;
    volatile DWORD* map = (volatile DWORD*)kJoyMap;
    if (!saved) { for (int i = 0; i < 17 * 16; i++) raceMap[i] = map[i]; saved = true; }
    // The controller screen ("SELECT CONTROLLER / PRESS FIRE") reads the pads the same way as the
    // character screen, so it gets the same A = fire, B = back mapping.
    bool charSel = GameCharacterSelect() || GameControllerScreen() || GamePadFireScreen();
    // Mode 3 is the screens just before and between races ("press fire" to start): they read each
    // player's own controller, so the pads keep their race controls there, with A (and RT) as fire too.
    bool preRace = GameMode() == 3;
    // 4: share teams form with A on SELECT CONTROLLER (profiles.cpp reads A itself), so the pads give
    // the game only B (back) there; A or a direction would otherwise count as the game's own fire.
    int want = !GameInMenus() ? 0 : ProfilesShareTeamPick() ? 4 : preRace ? 3 : charSel ? 2 : 1;
    if (want != applied) {
        for (int pad = 1; pad <= 16; pad++) {
            for (int c = 0; c < 16; c++) map[pad * 16 + c] = raceMap[pad * 16 + c];
            // In the menus the pad's buttons come in as Enter/Esc below, so the game's own joystick
            // button controls are cleared there; otherwise one press could act twice.
            if ((want == 1 || want == 2) && g_cfg.pad_menu_keys) for (int c = 4; c < 16; c++) map[pad * 16 + c] = 0;
            if (want == 3) map[pad * 16 + 6] |= 0x10;   // fire (control 6) on A as well
            // ...and back (control 7, what Esc gives the keyboard device in modes 1 and 3, FUN_00450D20) on
            // B, so the right face button goes back a step on these screens too (0.7.7).
            if (want == 3) map[pad * 16 + 7] |= 0x20;
            // The character screen only listens to the controllers themselves (fire = control 6,
            // back = control 7, FUN_0045FBD0 state 11), not to Enter/Esc, and records which controller
            // chose, so there A is fire and B is back on each pad's own joystick.
            if (want == 4) {
                for (int c = 0; c < 16; c++) map[pad * 16 + c] = 0;
                map[pad * 16 + 7] = 0x20;   // B (button 2 << 4) = back
            }
            if (want == 2 && g_cfg.pad_menu_keys) {
                map[pad * 16 + 6] = 0x10;   // A (button 1 << 4)
                map[pad * 16 + 7] = 0x20;   // B (button 2 << 4)
            }
        }
        applied = want;
        if (want == 2) Log("character/controller screen: pad A (or RT) = fire, B = back");
        if (want == 3) Log("pre-race screens: pads use their own controls, A = fire, B = back");
    }

    // F1 settings menu: it takes the pads while open, and the game sees no keys or buttons until
    // everything used to close it has been let go.
    SettingsTick();
    if (SettingsInputBlocked()) {
        memset((void*)kKeyState, 0, 256);
        volatile DWORD* js = (volatile DWORD*)kJoyState;
        for (int i = 1; i <= 16; i++) if (js[i] != 0xFFFFFFFF) js[i] = 0;
        return;
    }

    // Pad profiles (profiles.cpp): Start on the main menu opens a picker for that pad, and the
    // character screen gives pads with a profile their character. A pad in the picker (or still
    // holding the button that closed it) is kept away from the game.
    ProfilesTick();
    if (unsigned blocked = ProfilesBlockedSlots()) {
        volatile DWORD* js = (volatile DWORD*)kJoyState;
        for (int i = 0; i < 16; i++)
            if ((blocked & (1u << i)) && js[i + 1] != 0xFFFFFFFF) js[i + 1] = 0;
    }

    VideoTick();
    RacePauseTick();
    // Back (Select / Share / -) in a race is Esc (0.7.6): the race reads Esc from the keyboard state
    // after this poll (FUN_00450D20, mode 4 -> FUN_00404D40), so it opens the same menu as the key.
    // Not when Back is one of the race buttons in pad_buttons (7).
    if (g_cfg.back_escape && GameMode() == 4) {
        bool raceButton = false;
        for (int i = 0; i < 4; i++) raceButton |= g_cfg.pad_buttons[i] == 7;
        static bool prevBack = false;
        bool back = false;
        if (!raceButton) for (int i = 0; i < 8; i++) back |= InputBackPressed(i);
        if (back) ((volatile uint8_t*)kKeyState)[0x01] |= 0x80;   // DIK_ESCAPE
        if (back && !prevBack) Log("race: Back on a pad = Esc");
        prevBack = back;
    }
    if (!g_cfg.pad_menu_keys || !GameInMenus()) return;
    // PLAYER SHARE between races: the game reads the keyboard as a share device whose arrow keys mean
    // other controls (Right comes in as a second direction), so a pad's D-pad copied onto the arrow keys
    // fought with the pad's own directions (course select flicked between two choices). The pads' own
    // controls already drive these screens, so nothing is copied to the keyboard there.
    {
        const uint8_t* su = *(const uint8_t* const*)kGameSetup;
        if (preRace && su && su[0x6c] == 9) return;
    }
    MenuPad p = InputMenuPad();
    volatile uint8_t* k = (volatile uint8_t*)kKeyState;
    if (p.up) k[0xc8] |= 0x80;      // DIK_UP
    if (p.down) k[0xd0] |= 0x80;    // DIK_DOWN
    if (p.left) k[0xcb] |= 0x80;    // DIK_LEFT
    if (p.right) k[0xcd] |= 0x80;   // DIK_RIGHT
    if (charSel || preRace) return; // A/B arrive as the pad's own fire/back there (above)
    if (p.select) k[0x1c] |= 0x80;  // DIK_RETURN
    if (p.back) k[0x01] |= 0x80;    // DIK_ESCAPE
}

// ------------------------------------------------------------------ 8 gamepads (share games)
// In a "PLAYER SHARE" game (setup +0x6C == 9) two players share one controller: FUN_00450FD0 polls up
// to 8 devices (0 = keyboard, 1..7 = joysticks 0..6) and FUN_00451060 splits each one into two
// control words, the left half (stick/d-pad, held sideways, accelerating by itself) for player 2k
// and the buttons for player 2k+1, where k is the pair that picked that device. The race reads a
// player's word through FUN_00451180 (ECX = player 0..7, returns AX). With eight_gamepads on, that
// getter is redirected here: player n drives with pad n on its own, with the normal race controls
// (stick/d-pad steer, pad_buttons to accelerate/brake). Players without a pad keep the game's word.
bool GameShareRace() {
    if (!g_gameKnown || GameMode() != 4) return false;
    const uint8_t* setup = *(const uint8_t* const*)kGameSetup;
    return setup && setup[0x6c] == 9 && setup[0x6d] != 4;   // 0x6D == 4 is a network game
}

extern "C" unsigned Hook_PlayerControls(int player) {
    if (player < 0 || player >= 8) player &= 7;
    unsigned word = ((volatile uint16_t*)kPlayerCtl)[player];
    // Races, and the share screens between races (car pick "REDS PRESS FIRE" reads each team's players
    // through this getter too: with 8 gamepads they answer on their own pads, A = fire there).
    const uint8_t* su = *(const uint8_t* const*)kGameSetup;
    bool sharePreRace = g_gameKnown && GameMode() == 3 && su && su[0x6c] == 9 && su[0x6d] != 4;
    if (!g_cfg.eight_gamepads || !(GameShareRace() || sharePreRace)) return word;
    if (SettingsInputBlocked()) return 0;
    int slot = ProfilesSharePad(player);   // the pad this player was teamed up with, else pad n
    if (slot < 0) slot = player;
    DWORD st = InputPadState(slot);
    if (st == 0xFFFFFFFF) return word;
    // The pad's own row of the game's control table (the same as the game does for a pad in a
    // normal race, FUN_00450E60): control c is on when any of its masked state bits is set.
    const volatile DWORD* row = (const volatile DWORD*)kJoyMap + (slot + 1) * 16;
    unsigned w = 0;
    for (int c = 0; c < 14; c++) if (row[c] & st) w |= 1u << c;
    static uint8_t logged = 0;
    if (!(logged & (1 << player))) {
        logged |= 1 << player;
        Log("8 gamepads: player %d drives with pad %d", player + 1, slot + 1);
    }
    return w;
}


// ------------------------------------------------------------------ subpixel precision (0.5.1)
// FUN_00449250 projects one model vertex (ECX = int16 x,y,z, EDX = 3x3 int16 rotation in 4.12 fixed
// point + int32 translation) to the screen and stores it as int16 x, int16 y (whole pixels, rounded
// down) and int32 z; ret 8. Direct3D then gets those whole-pixel positions, so at high resolutions
// every vertex jumps from pixel to pixel of the 640x480 virtual screen on its own and the models
// wobble. The replacement below computes the same integers bit for bit (overflow included), so the
// game's culling and logic see no change, and also keeps an unrounded float position for each slot
// of the projected vertex array at 0x7ad8c0. The Direct3D polygon routine (0x443590, ECX = polygon,
// EDX = vertex array) is entered through Stub_DxPoly, which records ECX/EDX; when its DrawPrimitive
// arrives, each vertex whose slot still holds the integers we produced gets its float position back.
struct SubpixelSlot { uint32_t xy; float fx, fy; };
static const int kSubpixelSlots = 4096;                    // 0x7ad8c0 .. +32 KB (clip slots start at 0x200)
static SubpixelSlot s_subpixel[kSubpixelSlots];
extern "C" {
const uint8_t* g_dxPoly = nullptr;                         // written by Stub_DxPoly (thunks.S)
uintptr_t g_dxVerts = 0;
void Stub_DxPoly();
}

extern "C" int __attribute__((fastcall)) Hook_Project(const int16_t* v, const uint8_t* m, uint32_t* outXY, int32_t* outZ) {
    const int16_t* r = (const int16_t*)m;
    const int32_t* t = (const int32_t*)(m + 0x14);
    const int32_t x = v[0], y = v[1], z = v[2];
    // Same integer arithmetic as the original (32-bit wrap-around, arithmetic shifts).
    auto wrap = [](int64_t a) { return (int32_t)(uint32_t)(uint64_t)a; };
    int32_t sx = wrap((int64_t)r[0] * x + (int64_t)r[1] * y + (int64_t)r[2] * z);
    int32_t sy = wrap((int64_t)r[3] * x + (int64_t)r[4] * y + (int64_t)r[5] * z);
    int32_t sz = wrap((int64_t)r[6] * x + (int64_t)r[7] * y + (int64_t)r[8] * z);
    int32_t cx = wrap((int64_t)(sx >> 12) + t[0]);
    int32_t cy = wrap((int64_t)(sy >> 12) + t[1]);
    int32_t cz = wrap((int64_t)(sz >> 12) + t[2]);
    *outZ = cz;
    const int32_t focal = G_INT(0x471fe4);
    const int32_t minZ = focal >> 18;
    int32_t zc = cz < minZ ? minZ : cz;
    int32_t k = zc != 0 ? focal / zc : 0;
    int32_t px = wrap((int64_t)k * cx), py = wrap((int64_t)k * cy);
    uint32_t xy = ((uint32_t)((px >> 16) + G_INT(kProjCentreX)) & 0xffffu) |
                  (((uint32_t)py & 0xffff0000u) + ((uint32_t)G_INT(kProjCentreY) << 16));
    *outXY = xy;
    uintptr_t off = (uintptr_t)outXY - kProjVerts;
    if (off < kSubpixelSlots * 8u && !(off & 7) && zc > 0) {
        SubpixelSlot& s = s_subpixel[off >> 3];
        // Unrounded: (focal / z) * camera / 65536 + centre, without the >> 12 and >> 16 truncations.
        double kf = (double)focal / zc / 65536.0;
        double fcx = (double)sx / 4096.0 + t[0], fcy = (double)sy / 4096.0 + t[1];
        s.xy = xy;
        s.fx = (float)(kf * fcx + G_INT(kProjCentreX));
        s.fy = (float)(kf * fcy + G_INT(kProjCentreY));
    }
    return zc > 0 ? zc >> 2 : 0;
}

// Called for each DrawPrimitive. Returns the vertices to draw: the game's own, or a copy in tmp with
// the subpixel positions put back.
const TLVertex* PatchesSubpixel(const void* verts, DWORD n, TLVertex* tmp) {
    const uint8_t* poly = g_dxPoly;
    g_dxPoly = nullptr;
    const TLVertex* v = (const TLVertex*)verts;
    if (!poly || !g_cfg.subpixel || verts != (const void*)0x4cc7b8 || g_dxVerts != kProjVerts || (n != 3 && n != 4))
        return v;
    if (*(const uint16_t*)(poly + 2) != n) return v;
    bool any = false;
    for (DWORD i = 0; i < n; i++) {
        tmp[i] = v[i];
        unsigned idx = *(const uint16_t*)(poly + 4 + 12 * i);
        if (idx >= (unsigned)kSubpixelSlots) continue;
        const SubpixelSlot& s = s_subpixel[idx];
        // Only when the slot still holds what we projected (some effects write the array directly)
        // and the game drew it at that pixel.
        uint32_t cur = *(const volatile uint32_t*)(kProjVerts + idx * 8);
        if (cur != s.xy) continue;
        if (fabsf(s.fx - v[i].sx) > 3.0f || fabsf(s.fy - v[i].sy) > 3.0f) continue;
        tmp[i].sx = s.fx;
        tmp[i].sy = s.fy;
        any = true;
    }
    return any ? tmp : v;
}

// ------------------------------------------------------------------ patch helpers
static bool Match(uintptr_t addr, const uint8_t* bytes, size_t n) {
    return memcmp((const void*)addr, bytes, n) == 0;
}

static void Write(uintptr_t addr, const void* data, size_t n) {
    DWORD old;
    VirtualProtect((void*)addr, n, PAGE_EXECUTE_READWRITE, &old);
    memcpy((void*)addr, data, n);
    VirtualProtect((void*)addr, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)addr, n);
}

static void WriteJump(uintptr_t at, const void* target, uint8_t opcode = 0xE9) {
    uint8_t b[5];
    b[0] = opcode;
    int32_t rel = (int32_t)((uintptr_t)target - (at + 5));
    memcpy(b + 1, &rel, 4);
    Write(at, b, 5);
}

static const uint8_t kSig40A340[] = { 0xc7, 0x05, 0xb0, 0xd8, 0x7a, 0x00, 0x00, 0x02, 0x00, 0x00 };
static const uint8_t kSig448F80[] = { 0x89, 0x0d, 0xdc, 0x1f, 0x47, 0x00, 0x89, 0x15, 0xe0, 0x1f, 0x47, 0x00, 0xc3 };
static const uint8_t kSig4494A6[] = { 0x8b, 0x1d, 0xdc, 0x1f, 0x47, 0x00 };
static const uint8_t kSig40D75D[] = { 0x8b, 0xd7, 0xf7, 0xda, 0x3b, 0xd0, 0x7f, 0x6b, 0x03, 0x3d, 0xd8, 0x34, 0x47, 0x00 };
static const uint8_t kSig43E9E9[] = { 0xe8, 0xb2, 0x24, 0x00, 0x00 };
static const uint8_t kSig42BC20[] = { 0xe8, 0x8b, 0xe2, 0x01, 0x00 };
static const uint8_t kSig451180[] = { 0x66, 0x8b, 0x04, 0x4d, 0xb4, 0x00, 0x52, 0x00, 0xc3 };   // mov ax,[ecx*2+5200B4h]; ret
static const uint8_t kSig4544E0[] = { 0x8b, 0xd7, 0xf7, 0xda, 0x3b, 0xc2, 0x7c, 0x43, 0x03, 0x3d, 0xd8, 0x34, 0x47, 0x00 };

// Replaces "mov edx,edi; neg edx; cmp ..; jcc fail; add edi,[0x4734d8]" with
// "call Stub_VisWiden; cmp ..; jcc fail; nop*5" (same length, 14 bytes).
static void PatchVisTest(uintptr_t at, uint8_t cmpModrm, uint8_t jcc, uintptr_t failTarget) {
    uint8_t b[14];
    b[0] = 0xE8;
    int32_t rel = (int32_t)((uintptr_t)&Stub_VisWiden - (at + 5));
    memcpy(b + 1, &rel, 4);
    b[5] = 0x3b; b[6] = cmpModrm;                      // cmp
    b[7] = jcc; b[8] = (uint8_t)(failTarget - (at + 9)); // jcc rel8
    memset(b + 9, 0x90, 5);
    Write(at, b, sizeof(b));
}

void PatchesInstall() {
    HMODULE exe = GetModuleHandleA(nullptr);
    if ((uintptr_t)exe != 0x400000) { Log("patches: unexpected image base %p, skipped", (void*)exe); return; }
    if (!Match(0x40a340, kSig40A340, sizeof(kSig40A340)) || !Match(0x448f80, kSig448F80, sizeof(kSig448F80)) ||
        !Match(0x4494a6, kSig4494A6, sizeof(kSig4494A6)) || !Match(0x40d75d, kSig40D75D, sizeof(kSig40D75D)) ||
        !Match(0x4544e0, kSig4544E0, sizeof(kSig4544E0)) || !Match(0x43e9e9, kSig43E9E9, sizeof(kSig43E9E9))) {
        Log("patches: MICRO.EXE does not match the supported build; culling fix, 4:3 menus and pad menu keys disabled");
        return;
    }
    g_gameKnown = true;
    WriteJump(0x43e9e9, (const void*)&Hook_InputPoll, 0xE8);   // input poll wrapper (always)
    {
        static const uint8_t kSig45FBC0[] = { 0xeb, 0x0e };   // jmp short 0x45FBD0
        if (Match(0x45fbc0, kSig45FBC0, 2) || (*(const uint8_t*)0x45fbc0 == 0xE9 && 0x45fbc5 + *(const int32_t*)0x45fbc1 == 0x45fbd0))
            WriteJump(0x45fbc0, (const void*)&Hook_CharSelectTick);
        else
            Log("patches: character screen tick at 0x45FBC0 not found");
    }
    if (Match(kPlayerCtlGet, kSig451180, sizeof(kSig451180)))
        WriteJump(kPlayerCtlGet, (const void*)&Stub_PlayerControls);   // 8 gamepads in share games
    else
        Log("patches: player control getter at 0x451180 not found, 8 gamepads mode unavailable");
    {
        static const uintptr_t sites[] = { 0x40c166, 0x40c186, 0x40c50e, 0x40c52b, 0x43c812 };
        int hooked = 0;
        for (uintptr_t a : sites) {
            if (*(const uint8_t*)a != 0xE8 || a + 5 + *(const int32_t*)(a + 1) != 0x443cf0) continue;
            WriteJump(a, (const void*)&Hook_Sprite2D, 0xE8);
            hooked++;
        }
        Log("patches: %d of 5 HUD sprite calls hooked", hooked);
        if (*(const uint8_t*)0x43690d == 0xE8 && 0x43690d + 5 + *(const int32_t*)(0x43690e) == 0x40b140)
            WriteJump(0x43690d, (const void*)&Hook_CardSprite, 0xE8);
        else
            Log("patches: character card call at 0x43690D not found, video size fix off");
    }
    {   // Subpixel precision: always installed (the integers stay the same); g_cfg.subpixel picks the use.
        static const uint8_t kSig449250[] = { 0x53, 0x56, 0x0f, 0xbf, 0x41, 0x04, 0x0f, 0xbf, 0x59, 0x02 };
        static const uint8_t kSig44931B[] = { 0xc2, 0x08, 0x00 };
        static const uint8_t kSig443590[] = { 0x83, 0xec, 0x08, 0x53, 0x56, 0x57, 0x8b, 0xf1 };
        if (Match(0x449250, kSig449250, sizeof(kSig449250)) && Match(0x44931b, kSig44931B, 3) &&
            Match(0x443590, kSig443590, sizeof(kSig443590))) {
            WriteJump(0x449250, (const void*)&Hook_Project);
            WriteJump(0x443590, (const void*)&Stub_DxPoly);
            Log("patches: subpixel vertex precision installed (%s)", g_cfg.subpixel ? "on" : "off");
        } else {
            Log("patches: projection at 0x449250 or polygon routine at 0x443590 not found, subpixel precision unavailable");
        }
    }
    if (!g_cfg.fix_culling) { Log("patches: fix_culling=0, game code left unmodified"); return; }

    WriteJump(0x40a340, (const void*)&Hook_ClassifyPoly);
    WriteJump(0x448f80, (const void*)&Hook_SetProjCentre);
    uint32_t addr = (uint32_t)(uintptr_t)&g_cullHalfWidth;
    Write(0x4494a6 + 2, &addr, 4);
    if (Match(0x42bc20, kSig42BC20, sizeof(kSig42BC20)))
        WriteJump(0x42bc20, (const void*)&Hook_GroundFrustum, 0xE8);   // floor tile area
    else
        Log("patches: floor tile call at 0x42BC20 not found, floor not widened");
    PatchVisTest(0x40d75d, 0xd0, 0x7f, 0x40d7d0);   // cmp edx,eax ; jg
    PatchVisTest(0x4544e0, 0xc2, 0x7c, 0x45452b);   // cmp eax,edx ; jl
    Log("patches: widescreen culling fix installed");
}
