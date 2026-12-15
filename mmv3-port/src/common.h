// MMV3 - modern PC port layer for the 1998 PC racing game MICRO.EXE
// Shared declarations: logging, configuration, global state.
#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <string>

// ---------------------------------------------------------------- logging
void LogInit();
void Log(const char* fmt, ...);
// Logs a message only the first N times it is hit (for per-frame paths).
#define LOG_ONCE(...) do { static int _n = 0; if (_n++ < 4) Log(__VA_ARGS__); } while (0)

// ---------------------------------------------------------------- config
struct Config {
    // [Display]
    bool fullscreen = true;          // borderless fullscreen on the current monitor
    int window_width = 1920;         // client size when windowed
    int window_height = 1080;
    int render_width = 0;            // internal 3D resolution, 0 = window size
    int render_height = 0;
    float render_scale = 1.0f;       // supersampling factor on top of render size
    bool vsync = true;
    bool widescreen = true;          // extend the 3D view to fill wide screens
    bool stretch_2d = false;         // stretch 4:3 HUD/menus instead of centring them
    int max_aspect_x = 0, max_aspect_y = 0; // optional clamp, e.g. 21:9
    bool hud_edges = true;
    bool f1_hint = true;             // "PRESS F1 FOR SETTINGS" at the bottom of the main menu
    bool require_players = true;     // modes that need more players than have joined are not started
    bool gamepad_debugger = false;    // show connected pads and their player numbers in the menus
    bool video_portrait_size = true; // character videos keep the size of the portrait they replace           // widescreen races: move the HUD out to the screen edges
    bool menu_4_3 = true;            // keep the front-end menus 4:3 (pillarboxed) in widescreen
    // 0.8.0: what fills a wide screen, for races and for the menus: 0 none (4:3 with bars), 1 stretched,
    // 2 wide view (the 3D view extended; ini only). Older widescreen/stretch_2d/menu_4_3 keys map onto them.
    int race_screen = 1, menu_screen = 0;
    std::string shaders = "fxaa";    // comma separated post-process chain
    // [Rendering]
    std::string texture_format = "argb1555"; // argb1555 | pal8
    int texture_filter = 1;          // 0 = as game requests, 1 = force bilinear, 2 = force nearest
    bool backface_cull = true;       // emulate D3D5 default CCW culling
    int fix_culling = 1;             // 0 = off, 1 = widen the game's culling to the wide view (+ cull_margin),
                                     // 2 = no left/right culling of the world at all
    int cull_margin = 96;            // extra virtual pixels per side kept beyond the visible edge
    // [Graphics] (0.4.0, all also in the F1 menu's Graphics page)
    bool mipmaps = true;             // mipmapped textures in the 3D view (no shimmering at a distance)
    int anisotropy = 8;              // anisotropic filtering: 1 (off), 2, 4, 8, 16
    int msaa = 4;                    // multisample anti-aliasing samples: 0/1 (off), 2, 4, 8
    bool smaa = false;               // built-in SMAA-style morphological anti-aliasing pass
    bool hd_textures = true;         // replace textures with textures\<hash>.png when present
    bool texture_dump = false;       // write every texture the game uses to textures\dump\<hash>.png
    int hd_cache_mb = 256;           // memory for decoded replacement textures
    bool hd_videos = true;           // AI-upscaled character videos from videos\streams\... when present
    int upscaled_scale = 0;          // textures\upscaled\<N>x folder to prefer; 0 = the largest
    bool soft_shadows = false;       // blur the edges of the game's shadow polygons
    int ssao = 0;                    // ambient occlusion: 0 off, 1 normal, 2 strong
    bool lighting = false;           // per-pixel directional light and highlights from the depth buffer
    int bloom = 0;                   // 0 off, 1 low, 2 high
    std::string color_grade = "off"; // off | vivid | warm | cool | film | <file in luts\>
    int tilt_shift = 0;              // 0 off, 1 subtle, 2 strong
    int draw_distance = 0;           // 0 normal, 1 far, 2 max (wider culling margin, longer floor area)
    bool smooth_shading = false;     // average the lighting of neighbouring faces of 3D models
    int smooth_angle = 50;           // crease angle in degrees: edges sharper than this stay hard
    int subdivision = 0;             // PN-triangle subdivision of 3D models: 0 off, 1, 2 levels
    bool subpixel = true;            // unrounded screen positions for the 3D models (no wobble)
    bool frame_smoothing = false;    // experimental: extra frames between the game's 25 Hz frames
    // [Input]
    bool gamepad = true;             // replace winmm joystick with SDL GameController
    int deadzone = 8000;             // stick deadzone (0..32767)
    bool trigger_accel = true;       // right trigger = button 1, left trigger = button 2
    bool pad_menu_keys = true;       // in menus the pad also acts as arrows / Enter / Esc
    int pad_buttons[4] = { 1, 2, 3, 4 }; // pad buttons for the game's controls 4..7 in races (0 = none):
                                         // 4 = accelerate, 5 = brake; in menus A/B also act as select/back
    bool eight_gamepads = false;     // share games: every player drives with their own pad (pad n = player n)
    bool pad_profiles = true;        // Start on the main menu: pick a saved profile for that pad
    bool menu_player1_only = true;   // in the menus only pad 1 moves and selects
    bool back_escape = true;         // Back on any pad in a race = Esc (the game's race menu)
    bool start_pause = true;         // Start on any pad pauses / resumes a race (like P)
    bool stick_input = false;        // left stick also steers / moves in menus (off: D-pad only)
    // [System]
    bool reduce_cpu = true;          // sleep a little in the idle loop
    bool log = true;
    std::string game_path;           // fallback for registry "Path"
    std::string cd_path;             // fallback for registry "Drive"
    bool cd_music = true;            // play music\trackNN.wav in place of the CD audio tracks
};
extern Config g_cfg;
void ConfigLoad(const char* iniPath);
void ConfigSave();          // writes the settings the F1 menu changes back to mmv3.ini

// ---------------------------------------------------------------- paths
extern char g_moduleDir[MAX_PATH];   // directory containing ddraw.dll (with trailing slash)
std::string ModulePath(const char* rel);

// ---------------------------------------------------------------- game
// True when MICRO.EXE matches the build we have reverse engineered.
extern bool g_gameKnown;
void VideoTick();   // dllmain.cpp: times driving school phrases when the lesson video is a stand-in
void PatchesInstall();      // code patches (called from DllMain)
void HooksInstallIAT();     // import table hooks (called from DllMain)
void InputInit();           // lazy, first joystick call

// Horizontal extension (in 640x480 virtual pixels on each side) the renderer shows
// beyond the original 4:3 screen. Written by the renderer, read by the patches.
extern volatile int g_viewExtension;

// Game state (only meaningful when g_gameKnown).
int GameMode();             // MICRO.EXE's mode variable: 1 and 3 are the front end, 4 is racing
bool GameInMenus();
extern volatile int g_hud2D;
extern volatile float g_spriteScaleX, g_spriteScaleY;  // scale for the 2D sprite being drawn
extern volatile long g_dbgTexLoads, g_dbgTexUploads;    // texture Load / GL upload counters (video log)      // non-zero while the game draws a 2D sprite (HUD, menus)
void PatchesRefreshCulling();  // re-apply the culling extension after g_viewExtension changes
// Pad state for menu navigation (input.cpp).
struct MenuPad { bool up, down, left, right, select, back, a, b, start; };
MenuPad InputMenuPad();              // all pads together, minus those the profile picker owns
MenuPad InputMenuPadSlot(int slot);  // one pad (0-based slot)
bool InputBackPressed(int slot);     // Back on one pad (0-based slot)
void InputSetMenuFilter(unsigned excludeSlots, bool startNotSelect);
// Gamepad debugger overlay: state of the pad in a player slot (0-based, slot n = the game's joystick n+1).
struct PadDebug {
    bool connected;
    bool a, b, x, y, lb, rb, back, start, ls, rs, up, down, left, right;
    float lx, ly, rx, ry, lt, rt;   // -1..1 sticks, 0..1 triggers
    int type;                       // 0 generic/Xbox, 1 PlayStation, 2 Nintendo
};
int InputDebugSlots();
bool InputDebugPad(int slot, PadDebug* out);

// Raw state of the pad in a slot (0-based) in the game's joystick format: buttons << 4 | 1 right,
// 2 left, 4 down, 8 up. 0xFFFFFFFF when no pad is connected there.
DWORD InputPadState(int slot);
int InputPadCount();

// F1 settings menu (settings.cpp), drawn by the renderer.
struct SettingsView {
    const char* title;
    int count, selected;
    const char* labels[32];
    char values[32][40];
    bool arrows[32];                 // value can be changed with left/right
    const char* help[2];            // two lines about the selected item
    char status[48];
};
bool SettingsOpen();
void SettingsToggle();
void SettingsKey(WPARAM vk, bool repeat); // keyboard navigation while open
void SettingsTick();                // once per game frame: pad navigation
bool SettingsInputBlocked();        // open, or keys/pads still held after closing it
const SettingsView& SettingsGetView();
// Game state the graphics options use.
bool GameInRace();                  // racing (mode 4), not the front end
float GameFocalLength();            // projection focal length in 640x480 pixels (fallback 400)
bool GameHudLayer();                // the game is drawing its 2D/HUD layer (depth bias >= 1000)
void DDrawInvalidateTextures();     // re-upload every texture (HD textures / dump toggled)
bool GameShareRace();               // racing in a share game (2 players per pad)
bool GameCharacterSelect();         // the character screen is showing

// Saved profiles for pads (profiles.cpp): on the main menu a pad presses Start, picks one of the
// game's saved characters, and skips the character screen with it in multiplayer games.
void ProfilesTick();                // once per game frame, from Hook_InputPoll
unsigned ProfilesBlockedSlots();    // pads whose input the game must not see this frame
bool ProfilesPadJoined(int slot);    // pad pressed Start on the main menu (helmet drawn solid)
struct ProfileView {
    int count;                      // connected pads shown
    struct Pad {
        int pad;                    // 1-based pad number (= player number)
        bool joined;                // pressed Start: helmet solid
        bool picking;               // choosing a profile: arrows shown
        char name[24];              // profile or character name ("" = none)
        uint32_t color;             // picker text colour (RGBA), 0 = default
    } pads[8];
};
const ProfileView& ProfilesGetView();
void ProfilesHoldAttract();         // no demo race once anyone is signed in
int ProfilesSharePad(int player);   // share teams: pad slot for a player, -1 = pad n
bool ProfilesShareTeamPick();       // share SELECT CONTROLLER with 8 gamepads: teams form with A
bool GamePadFireScreen();           // screens 4, 7, 12: player one's pad fire/back
bool GameControllerScreen();        // "SELECT CONTROLLER / PRESS FIRE" (screen 3)
bool GameMainMenu();                // the front end's main menu (screen 6)
// Message shown when a game mode needs more players than have joined (empty = none).
const char* ProfilesNotice(int line);
