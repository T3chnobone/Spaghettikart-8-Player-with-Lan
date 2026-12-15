// F1 settings menu: display mode, window size, render resolution, the 8 gamepads option and the
// Graphics page (0.4.0).
// The renderer draws it on top of the finished frame (renderer.cpp, DrawSettingsMenu). While it is
// open, the keyboard and pads drive the menu and the game gets no input (patches.cpp, Hook_InputPoll).
// Changes apply at once and are written to mmv3.ini when the menu closes.
#include "common.h"
#include "renderer.h"
#include <stdio.h>
#include <string.h>
#include <string>

namespace {

enum Item { kDisplay, kWindowSize, kRenderRes, kEightPads, kGraphics, kClose, kItems };
// Graphics page (0.4.0)
enum GItem { gWide, gWideMenus, gMipmaps, gAniso, gMsaa, gPostAA, gRetro, gHD, gDump, gShadows, gAO, gLight, gBloom,
             gDistance, gSubpixel, gSmooth, gSubdiv, gFrames, gBack, gItems };

struct Size { int w, h; };
const Size kWindowSizes[] = { {640, 480}, {800, 600}, {1024, 768}, {1280, 720}, {1280, 960}, {1366, 768},
                              {1600, 900}, {1920, 1080}, {2560, 1080}, {2560, 1440}, {3440, 1440}, {3840, 2160} };
const int kNumWindowSizes = sizeof(kWindowSizes) / sizeof(kWindowSizes[0]);
// Render heights; the width follows the screen's aspect ratio. 0 = the screen's own resolution.
const int kRenderHeights[] = { 0, 480, 720, 1080, 1440, 2160 };
const int kNumRenderHeights = sizeof(kRenderHeights) / sizeof(kRenderHeights[0]);

bool s_open = false;
bool s_dirty = false;
int s_page = 0;               // 0 = main, 1 = graphics
bool s_waitRelease = false;   // after closing: keep the game's input blocked until everything is let go
int s_sel = 0;
SettingsView s_view;

// Pad navigation: edge detection with auto-repeat (the game runs at 25 frames per second).
MenuPad s_prevPad = {};
int s_repeat = 0;

bool AnyPad(const MenuPad& p) { return p.up || p.down || p.left || p.right || p.select || p.back; }

bool FitsMonitor(const Size& s) {
    int mw, mh;
    R::MonitorSize(mw, mh);
    return mw <= 0 || (s.w <= mw && s.h <= mh);
}

void StepWindowSize(int dir) {
    // Nearest preset in the requested direction that fits on the monitor.
    int cur = g_cfg.window_width * 10000 + g_cfg.window_height;
    int best = -1;
    for (int i = 0; i < kNumWindowSizes; i++) {
        if (!FitsMonitor(kWindowSizes[i])) continue;
        int k = kWindowSizes[i].w * 10000 + kWindowSizes[i].h;
        if (dir > 0 && k > cur && (best < 0 || k < kWindowSizes[best].w * 10000 + kWindowSizes[best].h)) best = i;
        if (dir < 0 && k < cur && (best < 0 || k > kWindowSizes[best].w * 10000 + kWindowSizes[best].h)) best = i;
    }
    if (best < 0) return;
    g_cfg.window_width = kWindowSizes[best].w;
    g_cfg.window_height = kWindowSizes[best].h;
    s_dirty = true;
    R::ApplyWindowSize();
    Log("settings menu: window size %dx%d", g_cfg.window_width, g_cfg.window_height);
}

void StepRenderRes(int dir) {
    int cur = 0;
    if (g_cfg.render_width <= 0 && g_cfg.render_height > 0) {
        for (int i = 0; i < kNumRenderHeights; i++) if (kRenderHeights[i] == g_cfg.render_height) cur = i;
        if (kRenderHeights[cur] != g_cfg.render_height) cur = -1;
    } else if (g_cfg.render_width > 0 || g_cfg.render_height > 0) {
        cur = -1;   // a custom size from mmv3.ini
    }
    int next;
    if (cur < 0) {
        // Custom size: go to the nearest preset in that direction.
        int h = g_cfg.render_height > 0 ? g_cfg.render_height : 1080;
        next = dir > 0 ? kNumRenderHeights - 1 : 0;
        for (int i = 1; i < kNumRenderHeights; i++) {
            if (dir > 0 && kRenderHeights[i] > h) { next = i; break; }
            if (dir < 0 && kRenderHeights[i] < h) next = i;
        }
    } else {
        next = cur + dir;
        if (next < 0 || next >= kNumRenderHeights) return;
    }
    g_cfg.render_width = 0;
    g_cfg.render_height = kRenderHeights[next];
    s_dirty = true;
    Log("settings menu: render resolution %s", g_cfg.render_height ? "custom height" : "native");
}

int Cycle(int v, int n, int dir) { return ((v + dir) % n + n) % n; }
int StepList(int v, const int* list, int n, int dir) {
    int i = 0;
    while (i < n && list[i] != v) i++;
    if (i == n) i = 0;
    return list[Cycle(i, n, dir)];
}

bool HasToken(const std::string& list, const char* tok) {
    size_t pos = 0;
    while (pos <= list.size()) {
        size_t c = list.find(',', pos);
        std::string t = list.substr(pos, c == std::string::npos ? std::string::npos : c - pos);
        while (!t.empty() && t[0] == ' ') t.erase(0, 1);
        while (!t.empty() && t.back() == ' ') t.pop_back();
        if (_stricmp(t.c_str(), tok) == 0) return true;
        if (c == std::string::npos) break;
        pos = c + 1;
    }
    return false;
}
std::string WithoutToken(const std::string& list, const char* tok) {
    std::string out;
    size_t pos = 0;
    while (pos <= list.size()) {
        size_t c = list.find(',', pos);
        std::string t = list.substr(pos, c == std::string::npos ? std::string::npos : c - pos);
        while (!t.empty() && t[0] == ' ') t.erase(0, 1);
        while (!t.empty() && t.back() == ' ') t.pop_back();
        if (!t.empty() && _stricmp(t.c_str(), tok) != 0 && _stricmp(t.c_str(), "none") != 0) out += (out.empty() ? "" : ",") + t;
        if (c == std::string::npos) break;
        pos = c + 1;
    }
    return out.empty() ? std::string("none") : out;
}
// Post AA: 0 none, 1 FXAA (the fxaa shader in the chain), 2 SMAA (built-in pass).
// Post-process shaders from the shaders folder (0.7.1). The chain is kept in a fixed order: fxaa, sharpen,
// color, then scanlines or crt last; tokens the menu does not know (the player's own shaders) stay after them.
std::string ShaderList(const std::string& list, const char* tok, bool on) {
    static const char* const order[] = { "fxaa", "sharpen", "color", "scanlines", "crt" };
    std::string out;
    for (const char* o : order) {
        bool want = _stricmp(o, tok) == 0 ? on : HasToken(list, o);
        if (want) out += (out.empty() ? "" : ",") + std::string(o);
    }
    std::string rest = list;
    for (const char* o : order) rest = WithoutToken(rest, o);
    if (!rest.empty()) out += (out.empty() ? "" : ",") + rest;
    return out.empty() ? std::string("none") : out;
}
int Retro() { return HasToken(g_cfg.shaders, "crt") ? 2 : HasToken(g_cfg.shaders, "scanlines") ? 1 : 0; }
void SetRetro(int m) {
    std::string s = ShaderList(g_cfg.shaders, "scanlines", m == 1);
    g_cfg.shaders = ShaderList(s, "crt", m == 2);
}

int PostAA() { return g_cfg.smaa ? 2 : HasToken(g_cfg.shaders, "fxaa") ? 1 : 0; }
void SetPostAA(int m) {
    std::string rest = WithoutToken(g_cfg.shaders, "fxaa");
    g_cfg.smaa = m == 2;
    g_cfg.shaders = m == 1 ? (rest == "none" ? std::string("fxaa") : "fxaa," + rest) : rest;
}

void ChangeGraphics(int dir) {
    static const int aniso[] = { 1, 2, 4, 8, 16 };
    static const int msaa[] = { 0, 2, 4, 8 };
    bool invalidate = false;
    switch (s_sel) {
    // Widescreen (races) and widescreen menus: NONE (4:3 with bars), STRETCHED or WIDE (more of the track) (0.8.1).
    case gWide: g_cfg.race_screen = Cycle(g_cfg.race_screen, 3, dir); break;
    case gWideMenus: g_cfg.menu_screen = Cycle(g_cfg.menu_screen, 3, dir); break;
    case gMipmaps: g_cfg.mipmaps = !g_cfg.mipmaps; break;
    case gAniso: g_cfg.anisotropy = StepList(g_cfg.anisotropy, aniso, 5, dir); break;
    case gMsaa: {
        int v = StepList(g_cfg.msaa <= 1 ? 0 : g_cfg.msaa, msaa, 4, dir);
        if (v > R::MaxMsaa()) v = dir > 0 ? 0 : R::MaxMsaa() >= 2 ? R::MaxMsaa() : 0;
        g_cfg.msaa = v;
        break;
    }
    case gPostAA: SetPostAA(Cycle(PostAA(), 3, dir)); g_cfg.shaders = ShaderList(g_cfg.shaders, "fxaa", PostAA() == 1); break;
    case gRetro: SetRetro(Cycle(Retro(), 3, dir)); break;
    case gHD: g_cfg.hd_textures = !g_cfg.hd_textures; invalidate = true; break;
    case gDump: g_cfg.texture_dump = !g_cfg.texture_dump; invalidate = g_cfg.texture_dump; break;
    case gShadows: g_cfg.soft_shadows = !g_cfg.soft_shadows; break;
    case gAO: g_cfg.ssao = Cycle(g_cfg.ssao, 3, dir); break;
    case gLight: g_cfg.lighting = !g_cfg.lighting; break;
    case gBloom: g_cfg.bloom = Cycle(g_cfg.bloom, 3, dir); break;
    case gDistance: g_cfg.draw_distance = Cycle(g_cfg.draw_distance, 3, dir); PatchesRefreshCulling(); break;
    case gSubpixel: g_cfg.subpixel = !g_cfg.subpixel; break;
    case gSmooth: g_cfg.smooth_shading = !g_cfg.smooth_shading; break;
    case gSubdiv: g_cfg.subdivision = Cycle(g_cfg.subdivision, 3, dir); break;
    case gFrames: g_cfg.frame_smoothing = !g_cfg.frame_smoothing; break;
    default: return;
    }
    s_dirty = true;
    if (invalidate) DDrawInvalidateTextures();
    R::GraphicsChanged();
    Log("settings menu: graphics item %d changed", s_sel);
}

bool IsToggle() {
    if (s_page == 0) return s_sel == (int)kDisplay || s_sel == (int)kEightPads;
    return s_sel == gMipmaps || s_sel == gHD || s_sel == gDump || s_sel == gShadows || s_sel == gLight ||
           s_sel == gSubpixel || s_sel == gSmooth || s_sel == gFrames;
}
int ItemCount() { return s_page == 0 ? (int)kItems : (int)gItems; }

void Change(int dir) {
    if (s_page == 1) { ChangeGraphics(dir); return; }
    switch (s_sel) {
    case kDisplay:
        R::SetFullscreen(!R::IsFullscreen());
        g_cfg.fullscreen = R::IsFullscreen();
        s_dirty = true;
        break;
    case kWindowSize: StepWindowSize(dir); break;
    case kRenderRes: StepRenderRes(dir); break;
    case kEightPads:
        g_cfg.eight_gamepads = !g_cfg.eight_gamepads;
        s_dirty = true;
        Log("settings menu: 8 gamepads %s", g_cfg.eight_gamepads ? "on" : "off");
        break;
    default: break;
    }
}

void Close() {
    if (!s_open) return;
    s_open = false;
    s_waitRelease = true;
    if (s_dirty) { ConfigSave(); s_dirty = false; }
    Log("settings menu closed");
}

void Activate() {
    if (s_page == 1) {
        if (s_sel == gBack) { s_page = 0; s_sel = kGraphics; }
        else if (IsToggle()) Change(1);
        return;
    }
    if (s_sel == kClose) Close();
    else if (s_sel == kGraphics) { s_page = 1; s_sel = 0; }
    else if (s_sel == kDisplay || s_sel == kEightPads) Change(1);
}

// Esc / B: back to the main page from the graphics page, otherwise close.
void Back() {
    if (s_page == 1) { s_page = 0; s_sel = kGraphics; }
    else Close();
}

void Move(int d) { s_sel = (s_sel + d + ItemCount()) % ItemCount(); }

} // namespace

bool SettingsOpen() { return s_open; }

void SettingsToggle() {
    if (s_open) { Close(); return; }
    s_open = true;
    s_sel = 0;
    s_page = 0;
    s_prevPad = InputMenuPad();   // a button already held does not count as a press
    s_repeat = 0;
    Log("settings menu opened");
}

void SettingsKey(WPARAM vk, bool repeat) {
    if (!s_open) return;
    // Held keys repeat for moving and stepping sizes, but not for on/off items or closing.
    if (repeat && (vk == VK_LEFT || vk == VK_RIGHT) && IsToggle()) return;
    if (repeat && vk != VK_UP && vk != VK_DOWN && vk != VK_LEFT && vk != VK_RIGHT) return;
    switch (vk) {
    case VK_UP: Move(-1); break;
    case VK_DOWN: Move(1); break;
    case VK_LEFT: Change(-1); break;
    case VK_RIGHT: Change(1); break;
    case VK_F1: Close(); break;
    case VK_RETURN: case VK_SPACE: Activate(); break;
    case VK_ESCAPE: case VK_BACK: Back(); break;
    default: break;
    }
}

void SettingsTick() {
    MenuPad p = InputMenuPad();
    if (!s_open) {
        s_prevPad = p;
        return;
    }
    bool same = p.up == s_prevPad.up && p.down == s_prevPad.down && p.left == s_prevPad.left &&
                p.right == s_prevPad.right;
    bool fire = false, repeat = false;
    if (!same) { fire = true; s_repeat = 0; }
    else if (p.up || p.down || p.left || p.right) {
        if (++s_repeat >= 8 && (s_repeat - 8) % 3 == 0) fire = repeat = true;
    }
    // On/off items only change once per press, so holding the stick does not keep flipping them.
    bool toggleItem = IsToggle();
    if (fire) {
        if (p.up) Move(-1);
        else if (p.down) Move(1);
        else if (p.left && !(repeat && toggleItem)) Change(-1);
        else if (p.right && !(repeat && toggleItem)) Change(1);
    }
    if (p.select && !s_prevPad.select) Activate();
    else if (p.back && !s_prevPad.back) Back();
    s_prevPad = p;
}

bool SettingsInputBlocked() {
    if (s_open) return true;
    if (!s_waitRelease) return false;
    // Still blocked while the key or button that closed the menu is held, so it does not reach the game.
    // Windows also reports pads as "keys" (VK_GAMEPAD_*, 0xC3-0xDA), and a stick resting a little off
    // centre can read as held forever, so those are skipped; after 1.5 s the game gets its input back anyway.
    static DWORD since = 0;
    if (!since) since = GetTickCount();
    bool held = AnyPad(InputMenuPad());
    for (int vk = 8; vk < 256 && !held; vk++) {
        if (vk >= 0xC3 && vk <= 0xDA) continue;
        held = (GetAsyncKeyState(vk) & 0x8000) != 0;
    }
    if (held && GetTickCount() - since > 1500) {
        Log("settings menu: input still held 1.5 s after closing, giving it back to the game");
        held = false;
    }
    if (!held) { s_waitRelease = false; since = 0; }
    return held;
}

static const char* OnOff(bool b) { return b ? "ON" : "OFF"; }

static void GraphicsView(SettingsView& v) {
    static const char* const levels[] = { "OFF", "LOW", "HIGH" };
    static const char* const ao[] = { "OFF", "NORMAL", "STRONG" };
    static const char* const dist[] = { "NORMAL", "FAR", "MAX" };
    static const char* const sub[] = { "OFF", "1 (4X)", "2 (9X)" };
    static const char* const post[] = { "OFF", "FXAA", "SMAA" };
    v.title = "GRAPHICS";
    v.count = gItems;
    v.labels[gWide] = "WIDESCREEN";
    v.labels[gWideMenus] = "WIDESCREEN MENUS";
    v.labels[gMipmaps] = "MIPMAPS";
    v.labels[gAniso] = "ANISOTROPIC FILTER";
    v.labels[gMsaa] = "MSAA";
    v.labels[gPostAA] = "POST ANTI-ALIASING";
    v.labels[gRetro] = "SCREEN EFFECT";
    v.labels[gHD] = "HD TEXTURE PACKS";
    v.labels[gDump] = "DUMP TEXTURES";
    v.labels[gShadows] = "SOFT SHADOWS";
    v.labels[gAO] = "AMBIENT OCCLUSION";
    v.labels[gLight] = "PER-PIXEL LIGHTING";
    v.labels[gBloom] = "BLOOM";
    v.labels[gDistance] = "DRAW DISTANCE";
    v.labels[gSubpixel] = "SUBPIXEL PRECISION";
    v.labels[gSmooth] = "SMOOTH SHADING";
    v.labels[gSubdiv] = "SUBDIVISION";
    v.labels[gFrames] = "FRAME SMOOTHING";
    v.labels[gBack] = "BACK";
    { static const char* const modes[] = { "NONE", "STRETCHED", "WIDE" };
      snprintf(v.values[gWide], 40, "%s", modes[g_cfg.race_screen < 0 || g_cfg.race_screen > 2 ? 0 : g_cfg.race_screen]);
      snprintf(v.values[gWideMenus], 40, "%s", modes[g_cfg.menu_screen < 0 || g_cfg.menu_screen > 2 ? 0 : g_cfg.menu_screen]); }
    snprintf(v.values[gMipmaps], 40, "%s", OnOff(g_cfg.mipmaps));
    if (g_cfg.anisotropy <= 1) snprintf(v.values[gAniso], 40, "OFF"); else snprintf(v.values[gAniso], 40, "%dX", g_cfg.anisotropy);
    if (g_cfg.msaa <= 1) snprintf(v.values[gMsaa], 40, "OFF"); else snprintf(v.values[gMsaa], 40, "%dX", g_cfg.msaa);
    snprintf(v.values[gPostAA], 40, "%s", post[PostAA()]);
    { static const char* const retro[] = { "OFF", "SCANLINES", "CRT" }; snprintf(v.values[gRetro], 40, "%s", retro[Retro()]); }
    snprintf(v.values[gHD], 40, "%s", OnOff(g_cfg.hd_textures));
    snprintf(v.values[gDump], 40, "%s", OnOff(g_cfg.texture_dump));
    snprintf(v.values[gShadows], 40, "%s", OnOff(g_cfg.soft_shadows));
    snprintf(v.values[gAO], 40, "%s", ao[g_cfg.ssao]);
    snprintf(v.values[gLight], 40, "%s", OnOff(g_cfg.lighting));
    snprintf(v.values[gBloom], 40, "%s", levels[g_cfg.bloom]);
    snprintf(v.values[gDistance], 40, "%s", dist[g_cfg.draw_distance]);
    snprintf(v.values[gSubpixel], 40, "%s", OnOff(g_cfg.subpixel));
    snprintf(v.values[gSmooth], 40, "%s", OnOff(g_cfg.smooth_shading));
    snprintf(v.values[gSubdiv], 40, "%s", sub[g_cfg.subdivision]);
    snprintf(v.values[gFrames], 40, "%s", OnOff(g_cfg.frame_smoothing));
    for (int i = 0; i < gBack; i++) v.arrows[i] = true;
    switch (s_sel) {
    case gWide: v.help[0] = "NONE = 4:3 WITH BARS. STRETCHED ="; v.help[1] = "STRETCH IT. WIDE = SEE MORE TRACK."; break;
    case gWideMenus: v.help[0] = "NONE = 4:3 WITH BARS. STRETCHED ="; v.help[1] = "STRETCH IT. WIDE = SEE MORE MENU."; break;
    case gMipmaps: v.help[0] = "STOPS FLOORS AND TABLES SHIMMERING"; v.help[1] = "IN THE DISTANCE."; break;
    case gAniso: v.help[0] = "KEEPS TEXTURES SHARP AT LOW ANGLES."; v.help[1] = "NEEDS MIPMAPS."; break;
    case gMsaa: v.help[0] = "SMOOTHS POLYGON EDGES. CHEAPER THAN"; v.help[1] = "A HIGHER RENDER RESOLUTION."; break;
    case gPostAA: v.help[0] = "FXAA OR SMAA EDGE SMOOTHING AFTER"; v.help[1] = "THE PICTURE IS DRAWN."; break;
    case gRetro: v.help[0] = "SCANLINES, OR A CRT TV LOOK WITH"; v.help[1] = "SCANLINES, MASK AND VIGNETTE."; break;
    case gHD: v.help[0] = "USE TEXTURES\\<HASH>.PNG FILES"; v.help[1] = "IN PLACE OF THE GAME'S TEXTURES."; break;
    case gDump: v.help[0] = "SAVE EVERY TEXTURE TO TEXTURES\\DUMP"; v.help[1] = "TO EDIT FOR AN HD TEXTURE PACK."; break;
    case gShadows: v.help[0] = "SOFT EDGES ON THE SHADOWS UNDER"; v.help[1] = "BALLS, CARS AND SCENERY."; break;
    case gAO: v.help[0] = "CONTACT SHADING IN CORNERS AND"; v.help[1] = "WHERE OBJECTS MEET THE TABLE."; break;
    case gLight: v.help[0] = "LIGHT AND HIGHLIGHTS PER PIXEL"; v.help[1] = "FROM THE UPPER LEFT."; break;
    case gBloom: v.help[0] = "A GLOW AROUND BRIGHT AND SHINY"; v.help[1] = "SURFACES."; break;
    case gDistance: v.help[0] = "DRAWS MORE BEYOND THE SCREEN EDGES"; v.help[1] = "SO NOTHING POPS IN. MAX IS SLOWER."; break;
    case gSubpixel: v.help[0] = "STOPS 3D MODELS WOBBLING: CORNERS"; v.help[1] = "ARE NO LONGER SNAPPED TO PIXELS."; break;
    case gSmooth: v.help[0] = "ROUNDS THE SHADING OF CURVED"; v.help[1] = "MODELS. SHARP EDGES STAY SHARP."; break;
    case gSubdiv: v.help[0] = "SPLITS MODELS INTO MORE POLYGONS"; v.help[1] = "TO ROUND OFF BLOCKY OUTLINES."; break;
    case gFrames: v.help[0] = "EXPERIMENTAL: EXTRA FRAMES BETWEEN"; v.help[1] = "THE GAME'S 25 PER SECOND IN RACES."; break;
    default: v.help[0] = "BACK TO THE MAIN SETTINGS."; v.help[1] = "ESC OR B ALSO GO BACK."; break;
    }
}

const SettingsView& SettingsGetView() {
    SettingsView& v = s_view;
    memset(&v, 0, sizeof(v));
    v.selected = s_sel;
    int pads = InputPadCount();
    snprintf(v.status, sizeof(v.status), "%d GAMEPAD%s CONNECTED", pads, pads == 1 ? "" : "S");
    if (s_page == 1) { GraphicsView(v); return v; }
    v.title = "MMV3 SETTINGS";
    v.count = kItems;
    v.selected = s_sel;
    v.labels[kDisplay] = "DISPLAY";
    v.labels[kWindowSize] = "WINDOW SIZE";
    v.labels[kRenderRes] = "RENDER RESOLUTION";
    v.labels[kEightPads] = "8 GAMEPADS";
    v.labels[kGraphics] = "GRAPHICS >";
    v.labels[kClose] = "SAVE AND CLOSE";
    snprintf(v.values[kDisplay], 40, "%s", R::IsFullscreen() ? "FULLSCREEN" : "WINDOWED");
    snprintf(v.values[kWindowSize], 40, "%dx%d", g_cfg.window_width, g_cfg.window_height);
    if (g_cfg.render_width > 0 && g_cfg.render_height > 0)
        snprintf(v.values[kRenderRes], 40, "%dx%d", g_cfg.render_width, g_cfg.render_height);
    else if (g_cfg.render_height > 0)
        snprintf(v.values[kRenderRes], 40, g_cfg.render_height == 2160 ? "4K (2160P)" : "%dP", g_cfg.render_height);
    else if (g_cfg.render_width > 0)
        snprintf(v.values[kRenderRes], 40, "%d WIDE", g_cfg.render_width);
    else
        snprintf(v.values[kRenderRes], 40, "NATIVE");
    snprintf(v.values[kEightPads], 40, "%s", g_cfg.eight_gamepads ? "ON" : "OFF");
    v.arrows[kDisplay] = v.arrows[kWindowSize] = v.arrows[kRenderRes] = v.arrows[kEightPads] = true;
    switch (s_sel) {
    case kDisplay:
        v.help[0] = "BORDERLESS FULLSCREEN OR A WINDOW.";
        v.help[1] = "ALT+ENTER ALSO SWITCHES.";
        break;
    case kWindowSize:
        v.help[0] = "SIZE OF THE GAME WINDOW.";
        v.help[1] = R::IsFullscreen() ? "USED WHEN DISPLAY IS WINDOWED." : "";
        break;
    case kRenderRes:
        v.help[0] = "RESOLUTION THE GAME IS DRAWN AT,";
        v.help[1] = "SCALED TO FIT. NATIVE = THE SCREEN'S.";
        break;
    case kEightPads:
        v.help[0] = "PLAYER SHARE GAMES: EVERY PLAYER USES";
        v.help[1] = "THEIR OWN PAD. PAD 1 = PLAYER 1, ...";
        break;
    case kGraphics:
        v.help[0] = "TEXTURES, ANTI-ALIASING, SHADOWS,";
        v.help[1] = "LIGHTING, EFFECTS AND MODELS.";
        break;
    default:
        v.help[0] = "SAVES TO MMV3.INI.";
        v.help[1] = "F1, ESC OR B ALSO CLOSE.";
        break;
    }
    return v;
}
