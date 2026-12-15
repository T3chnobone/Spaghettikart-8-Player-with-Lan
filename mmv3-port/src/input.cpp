// Modern gamepad support: the game reads joysticks through winmm (joyGetPosEx & co).
// These hooks answer those calls from SDL2's GameController API, which covers XInput pads
// (Xbox 360/One/Series), DualShock 4 / DualSense, Switch Pro and most other USB/Bluetooth pads.
#include "common.h"
#include <mmsystem.h>
#include <SDL.h>
#include <string.h>

namespace {
// Up to 8 pads, so that each of the 8 players in a share game can have their own (eight_gamepads).
const int kSlots = 8;
SDL_GameController* s_pads[kSlots] = {};
SDL_JoystickID s_ids[kSlots] = { -1, -1, -1, -1, -1, -1, -1, -1 };
bool s_init = false, s_ok = false;
const int kButtons = 12;

void OpenPad(int deviceIndex) {
    if (!SDL_IsGameController(deviceIndex)) return;
    SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(deviceIndex);
    for (int i = 0; i < kSlots; i++) if (s_ids[i] == id) return;
    for (int i = 0; i < kSlots; i++) {
        if (s_pads[i]) continue;
        s_pads[i] = SDL_GameControllerOpen(deviceIndex);
        if (!s_pads[i]) return;
        s_ids[i] = id;
        Log("gamepad %d connected: %s", i, SDL_GameControllerName(s_pads[i]));
        return;
    }
}

void ClosePad(SDL_JoystickID id) {
    for (int i = 0; i < kSlots; i++) {
        if (s_ids[i] != id) continue;
        Log("gamepad %d disconnected", i);
        SDL_GameControllerClose(s_pads[i]);
        s_pads[i] = nullptr;
        s_ids[i] = -1;
    }
}

void Pump() {
    if (!s_ok) return;
    SDL_PumpEvents();
    SDL_Event ev;
    while (SDL_PeepEvents(&ev, 1, SDL_GETEVENT, SDL_CONTROLLERDEVICEADDED, SDL_CONTROLLERDEVICEREMAPPED) > 0) {
        if (ev.type == SDL_CONTROLLERDEVICEADDED) OpenPad(ev.cdevice.which);
        else if (ev.type == SDL_CONTROLLERDEVICEREMOVED) ClosePad(ev.cdevice.which);
    }
    SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
}

DWORD Axis(SDL_GameController* c, SDL_GameControllerAxis a, bool neg, bool pos) {
    // stick_input = 0 (default): sticks are ignored, only the D-pad steers and moves in the menus.
    int v = g_cfg.stick_input ? SDL_GameControllerGetAxis(c, a) : 0;
    if (v > -g_cfg.deadzone && v < g_cfg.deadzone) v = 0;
    if (neg) v = -32768;
    if (pos) v = 32767;
    return (DWORD)(v + 32768);   // 0..65535, centre 32768
}
// winmm view of a pad: buttons, axes (0..65535) and POV.
void FillJoyInfo(SDL_GameController* c, LPJOYINFOEX info) {
    auto btn = [&](SDL_GameControllerButton b) { return SDL_GameControllerGetButton(c, b) != 0; };
    bool lt = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 12000;
    bool rt = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 12000;

    // Button numbering follows the usual winmm layout for an Xbox-style pad.
    DWORD b = 0;
    if (btn(SDL_CONTROLLER_BUTTON_A)) b |= 1 << 0;
    if (btn(SDL_CONTROLLER_BUTTON_B)) b |= 1 << 1;
    if (btn(SDL_CONTROLLER_BUTTON_X)) b |= 1 << 2;
    if (btn(SDL_CONTROLLER_BUTTON_Y)) b |= 1 << 3;
    if (btn(SDL_CONTROLLER_BUTTON_LEFTSHOULDER)) b |= 1 << 4;
    if (btn(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) b |= 1 << 5;
    if (btn(SDL_CONTROLLER_BUTTON_BACK)) b |= 1 << 6;
    if (btn(SDL_CONTROLLER_BUTTON_START)) b |= 1 << 7;
    if (btn(SDL_CONTROLLER_BUTTON_LEFTSTICK)) b |= 1 << 8;
    if (btn(SDL_CONTROLLER_BUTTON_RIGHTSTICK)) b |= 1 << 9;
    if (lt) b |= 1 << 10;
    if (rt) b |= 1 << 11;
    if (g_cfg.trigger_accel) {
        if (rt) b |= 1 << 0;   // accelerate on the right trigger
        if (lt) b |= 1 << 1;   // brake/reverse on the left trigger
    }

    bool dl = btn(SDL_CONTROLLER_BUTTON_DPAD_LEFT), dr = btn(SDL_CONTROLLER_BUTTON_DPAD_RIGHT);
    bool du = btn(SDL_CONTROLLER_BUTTON_DPAD_UP), dd = btn(SDL_CONTROLLER_BUTTON_DPAD_DOWN);
    info->dwXpos = Axis(c, SDL_CONTROLLER_AXIS_LEFTX, dl, dr);
    info->dwYpos = Axis(c, SDL_CONTROLLER_AXIS_LEFTY, du, dd);
    info->dwZpos = (DWORD)(SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_TRIGGERLEFT) * 2);
    info->dwRpos = Axis(c, SDL_CONTROLLER_AXIS_RIGHTX, false, false);
    info->dwUpos = Axis(c, SDL_CONTROLLER_AXIS_RIGHTY, false, false);
    info->dwVpos = (DWORD)(SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) * 2);
    info->dwButtons = b;
    DWORD n = 0;
    for (DWORD t = b; t; t &= t - 1) n++;
    info->dwButtonNumber = n;
    info->dwPOV = du ? 0 : dr ? 9000 : dd ? 18000 : dl ? 27000 : JOY_POVCENTERED;
}
} // namespace

void InputInit() {
    if (s_init) return;
    s_init = true;
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    // Let SDL handle device notifications on its own thread; the game's thread only pumps
    // when it polls the joystick.
    SDL_SetHint(SDL_HINT_JOYSTICK_THREAD, "1");
    SDL_SetHint(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS, "0");   // A = bottom, B = right on every pad, Nintendo too
    if (SDL_Init(SDL_INIT_GAMECONTROLLER) != 0) {
        Log("SDL_Init(GAMECONTROLLER) failed: %s", SDL_GetError());
        return;
    }
    std::string db = ModulePath("gamecontrollerdb.txt");
    int added = SDL_GameControllerAddMappingsFromFile(db.c_str());
    if (added > 0) Log("loaded %d controller mappings from gamecontrollerdb.txt", added);
    s_ok = true;
    // Some backends (RawInput, Windows.Gaming.Input) report pads a moment after SDL_Init. The game
    // only enumerates joysticks once at startup, so give them up to 1.5 s to show up.
    DWORD start = GetTickCount();
    do {
        SDL_PumpEvents();
        for (int i = 0; i < SDL_NumJoysticks(); i++) OpenPad(i);
        if (s_pads[0]) break;
        Sleep(20);
    } while (GetTickCount() - start < 1500);
    SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
    Log("SDL %d joystick(s) found, %s", SDL_NumJoysticks(), s_pads[0] ? "pad 0 ready" : "no game controller yet");
    for (int i = 0; i < SDL_NumJoysticks(); i++)
        if (!SDL_IsGameController(i)) Log("joystick %d (%s) has no controller mapping; add it to gamecontrollerdb.txt", i, SDL_JoystickNameForIndex(i));
}

// Menu view of one pad. select = A or Start, back = B or Back; a/b/start are the buttons on their own.
MenuPad InputMenuPadSlot(int slot) {
    MenuPad m = {};
    if (!s_ok || slot < 0 || slot >= kSlots || !s_pads[slot]) return m;
    SDL_GameController* c = s_pads[slot];
    auto btn = [&](SDL_GameControllerButton b) { return SDL_GameControllerGetButton(c, b) != 0; };
    int x = g_cfg.stick_input ? SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTX) : 0;
    int y = g_cfg.stick_input ? SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTY) : 0;
    const int t = 16000;
    m.up = btn(SDL_CONTROLLER_BUTTON_DPAD_UP) || y < -t;
    m.down = btn(SDL_CONTROLLER_BUTTON_DPAD_DOWN) || y > t;
    m.left = btn(SDL_CONTROLLER_BUTTON_DPAD_LEFT) || x < -t;
    m.right = btn(SDL_CONTROLLER_BUTTON_DPAD_RIGHT) || x > t;
    m.a = btn(SDL_CONTROLLER_BUTTON_A);
    m.b = btn(SDL_CONTROLLER_BUTTON_B);
    m.start = btn(SDL_CONTROLLER_BUTTON_START);
    // Bottom face button (A / Cross) and Start select; right face button (B / Circle) and Back go back.
    m.select = m.a || m.start;
    m.back = m.b || btn(SDL_CONTROLLER_BUTTON_BACK);
    return m;
}

// Pads the profile picker owns (bit n = slot n) and whether Start is kept out of "select" (on the
// main menu Start opens the picker). Set by profiles.cpp once per frame.
static unsigned s_menuExclude = 0;
static bool s_startNotSelect = false;
void InputSetMenuFilter(unsigned excludeSlots, bool startNotSelect) {
    s_menuExclude = excludeSlots;
    s_startNotSelect = startNotSelect;
}

MenuPad InputMenuPad() {
    MenuPad m = {};
    if (!s_ok) return m;
    for (int i = 0; i < kSlots; i++) {
        if (!s_pads[i] || (s_menuExclude & (1u << i))) continue;
        MenuPad p = InputMenuPadSlot(i);
        m.up |= p.up; m.down |= p.down; m.left |= p.left; m.right |= p.right;
        m.select |= s_startNotSelect ? p.a : p.select;
        m.back |= p.back;
        m.a |= p.a; m.b |= p.b; m.start |= p.start;
    }
    return m;
}

UINT WINAPI Hook_joyGetNumDevs() {
    InputInit();
    return kSlots;
}

MMRESULT WINAPI Hook_joyGetDevCapsA(UINT_PTR id, LPJOYCAPSA caps, UINT size) {
    InputInit();
    Pump();
    // Slot 0 always reports a pad: the game only looks for joysticks at startup (and on F8), so a
    // pad that is switched on later would otherwise be ignored until F8 is pressed.
    if (id >= (UINT_PTR)kSlots || (!s_pads[id] && id != 0)) return JOYERR_UNPLUGGED;
    if (!caps || size < sizeof(JOYCAPSA)) return MMSYSERR_INVALPARAM;
    memset(caps, 0, size);
    caps->wMid = 1;
    caps->wPid = 1;
    strncpy(caps->szPname, s_pads[id] && SDL_GameControllerName(s_pads[id]) ? SDL_GameControllerName(s_pads[id]) : "Gamepad",
            sizeof(caps->szPname) - 1);
    caps->wXmin = 0; caps->wXmax = 65535;
    caps->wYmin = 0; caps->wYmax = 65535;
    caps->wZmin = 0; caps->wZmax = 65535;
    caps->wNumButtons = kButtons;
    caps->wPeriodMin = 10; caps->wPeriodMax = 1000;
    caps->wRmin = 0; caps->wRmax = 65535;
    caps->wUmin = 0; caps->wUmax = 65535;
    caps->wVmin = 0; caps->wVmax = 65535;
    caps->wCaps = JOYCAPS_HASZ | JOYCAPS_HASR | JOYCAPS_HASU | JOYCAPS_HASPOV | JOYCAPS_POV4DIR;
    caps->wMaxAxes = 6;
    caps->wNumAxes = 6;
    caps->wMaxButtons = 32;
    strncpy(caps->szRegKey, "mmv3", sizeof(caps->szRegKey) - 1);
    return JOYERR_NOERROR;
}

MMRESULT WINAPI Hook_joyGetPosEx(UINT id, LPJOYINFOEX info) {
    InputInit();
    Pump();
    if (id >= (UINT)kSlots || (!s_pads[id] && id != 0)) return JOYERR_UNPLUGGED;
    if (!info) return MMSYSERR_INVALPARAM;
    SDL_GameController* c = s_pads[id];
    if (!c) {   // slot 0 with nothing connected yet: centred, no buttons
        info->dwXpos = info->dwYpos = info->dwRpos = info->dwUpos = 32768;
        info->dwZpos = info->dwVpos = 0;
        info->dwButtons = 0; info->dwButtonNumber = 0; info->dwPOV = JOY_POVCENTERED;
        return JOYERR_NOERROR;
    }
    FillJoyInfo(c, info);
    return JOYERR_NOERROR;
}

int InputDebugSlots() { return kSlots; }

// The Back button (Select / Share / -) of one pad, on its own.
bool InputBackPressed(int slot) {
    if (!s_ok || slot < 0 || slot >= kSlots || !s_pads[slot]) return false;
    return SDL_GameControllerGetButton(s_pads[slot], SDL_CONTROLLER_BUTTON_BACK) != 0;
}

int InputPadCount() {
    int n = 0;
    for (int i = 0; i < kSlots; i++) n += s_pads[i] != nullptr;
    return n;
}

// Same format and thresholds as the game's own poll (FUN_00440EA0): buttons << 4, then the stick
// directions past 10% of the range from the centre (1 right, 2 left, 4 down, 8 up).
DWORD InputPadState(int slot) {
    if (!s_ok || slot < 0 || slot >= kSlots || !s_pads[slot]) return 0xFFFFFFFF;
    JOYINFOEX info = {};
    info.dwSize = sizeof(info);
    FillJoyInfo(s_pads[slot], &info);
    DWORD st = (info.dwButtons & ((1u << kButtons) - 1)) << 4;
    const int t = 6553;
    if ((int)info.dwXpos > 32768 + t) st |= 1;
    if ((int)info.dwXpos < 32768 - t) st |= 2;
    if ((int)info.dwYpos > 32768 + t) st |= 4;
    if ((int)info.dwYpos < 32768 - t) st |= 8;
    return st;
}

bool InputDebugPad(int slot, PadDebug* o) {
    memset(o, 0, sizeof(*o));
    if (slot < 0 || slot >= kSlots) return false;
    Pump();
    SDL_GameController* c = s_pads[slot];
    if (!c) return false;
    o->connected = true;
    auto btn = [&](SDL_GameControllerButton b) { return SDL_GameControllerGetButton(c, b) != 0; };
    auto ax = [&](SDL_GameControllerAxis a) { return SDL_GameControllerGetAxis(c, a) / 32767.0f; };
    o->a = btn(SDL_CONTROLLER_BUTTON_A); o->b = btn(SDL_CONTROLLER_BUTTON_B);
    o->x = btn(SDL_CONTROLLER_BUTTON_X); o->y = btn(SDL_CONTROLLER_BUTTON_Y);
    o->lb = btn(SDL_CONTROLLER_BUTTON_LEFTSHOULDER); o->rb = btn(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER);
    o->back = btn(SDL_CONTROLLER_BUTTON_BACK); o->start = btn(SDL_CONTROLLER_BUTTON_START);
    o->ls = btn(SDL_CONTROLLER_BUTTON_LEFTSTICK); o->rs = btn(SDL_CONTROLLER_BUTTON_RIGHTSTICK);
    o->up = btn(SDL_CONTROLLER_BUTTON_DPAD_UP); o->down = btn(SDL_CONTROLLER_BUTTON_DPAD_DOWN);
    o->left = btn(SDL_CONTROLLER_BUTTON_DPAD_LEFT); o->right = btn(SDL_CONTROLLER_BUTTON_DPAD_RIGHT);
    o->lx = ax(SDL_CONTROLLER_AXIS_LEFTX); o->ly = ax(SDL_CONTROLLER_AXIS_LEFTY);
    o->rx = ax(SDL_CONTROLLER_AXIS_RIGHTX); o->ry = ax(SDL_CONTROLLER_AXIS_RIGHTY);
    o->lt = ax(SDL_CONTROLLER_AXIS_TRIGGERLEFT); o->rt = ax(SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
    switch (SDL_GameControllerGetType(c)) {
    case SDL_CONTROLLER_TYPE_PS3: case SDL_CONTROLLER_TYPE_PS4: case SDL_CONTROLLER_TYPE_PS5: o->type = 1; break;
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO: o->type = 2; break;
    default: o->type = 0;
    }
    return true;
}
