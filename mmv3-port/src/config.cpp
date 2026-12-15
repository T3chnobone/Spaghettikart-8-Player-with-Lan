#include "common.h"
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <vector>

Config g_cfg;
char g_moduleDir[MAX_PATH] = "";
static FILE* s_log = nullptr;

std::string ModulePath(const char* rel) { return std::string(g_moduleDir) + rel; }

static std::string ExeDir() {
    char exe[MAX_PATH];
    DWORD n = GetModuleFileNameA(nullptr, exe, MAX_PATH);
    if (!n || n >= MAX_PATH) return ModulePath("");
    char* slash = strrchr(exe, '\\');
    if (slash) slash[1] = 0;
    return exe;
}

// Last-chance crash report so a crash always leaves something useful in the log.
static LONG WINAPI CrashFilter(EXCEPTION_POINTERS* ep) {
    const EXCEPTION_RECORD* er = ep->ExceptionRecord;
    const CONTEXT* c = ep->ContextRecord;
    Log("CRASH: exception %08lx at %p", (unsigned long)er->ExceptionCode, er->ExceptionAddress);
    if (er->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && er->NumberParameters >= 2)
        Log("  %s of address %08lx", er->ExceptionInformation[0] ? "write" : "read",
            (unsigned long)er->ExceptionInformation[1]);
    Log("  eax=%08lx ebx=%08lx ecx=%08lx edx=%08lx esi=%08lx edi=%08lx ebp=%08lx esp=%08lx",
        c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi, c->Ebp, c->Esp);
    HMODULE mod = nullptr;
    char name[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)er->ExceptionAddress, &mod))
        GetModuleFileNameA(mod, name, MAX_PATH);
    Log("  in module %s (base %p)", name, (void*)mod);
    const DWORD* sp = (const DWORD*)c->Esp;
    if (!IsBadReadPtr(sp, 16 * 4))
        for (int i = 0; i < 16; i += 4) Log("  stack+%02x: %08lx %08lx %08lx %08lx", i * 4, sp[i], sp[i + 1], sp[i + 2], sp[i + 3]);
    // Return addresses further up the stack (values that point into code of a loaded module), so a
    // crash inside Windows or a DLL still says which game function it came from.
    int shown = 0;
    for (int i = 0; i < 1024 && shown < 24; i++) {
        if (IsBadReadPtr(sp + i, 4)) break;
        DWORD v = sp[i];
        if (v < 0x401000) continue;
        HMODULE m = nullptr;
        if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                (LPCSTR)(uintptr_t)v, &m) || !m) continue;
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery((void*)(uintptr_t)v, &mbi, sizeof(mbi)) || !(mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE))) continue;
        char mn[MAX_PATH] = "?";
        GetModuleFileNameA(m, mn, MAX_PATH);
        const char* b = strrchr(mn, '\\');
        Log("  stack+%03x: %08lx = %s+%lx", i * 4, (unsigned long)v, b ? b + 1 : mn, (unsigned long)(v - (DWORD)(uintptr_t)m));
        shown++;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

void LogInit() {
    if (!g_cfg.log || s_log) return;
    // Next to MICRO.EXE; if that folder is read-only (e.g. under Program Files), fall back to %TEMP%.
    std::string path = ExeDir() + "mmv3.log";
    s_log = fopen(path.c_str(), "w");
    if (!s_log) {
        char tmp[MAX_PATH];
        if (GetTempPathA(MAX_PATH, tmp)) {
            path = std::string(tmp) + "mmv3.log";
            s_log = fopen(path.c_str(), "w");
        }
    }
    if (!s_log) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    char exe[MAX_PATH] = "";
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    Log("log started %04d-%02d-%02d %02d:%02d:%02d, file %s", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
        t.wSecond, path.c_str());
    Log("game executable %s", exe);
    SetUnhandledExceptionFilter(CrashFilter);
}

void Log(const char* fmt, ...) {
    if (!s_log) return;
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    fprintf(s_log, "[%8lu] %s\n", (unsigned long)GetTickCount(), buf);
    fflush(s_log);
}

static std::string Trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && isspace((unsigned char)s[a])) a++;
    while (b > a && isspace((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}

static bool ParseBool(const std::string& v) {
    return v == "1" || v == "true" || v == "yes" || v == "on";
}

static std::string s_iniPath;

void ConfigLoad(const char* iniPath) {
    s_iniPath = iniPath;
    FILE* f = fopen(iniPath, "r");
    if (!f) return;
    int raceScreen = -1, menuScreen = -1;
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        std::string l = Trim(line);
        if (l.empty() || l[0] == ';' || l[0] == '#' || l[0] == '[') continue;
        size_t eq = l.find('=');
        if (eq == std::string::npos) continue;
        std::string k = Trim(l.substr(0, eq));
        std::string v = Trim(l.substr(eq + 1));
        size_t c = v.find(';');
        if (c != std::string::npos) v = Trim(v.substr(0, c));
        for (auto& ch : k) ch = (char)tolower((unsigned char)ch);
        int i = atoi(v.c_str());
        if (k == "fullscreen") g_cfg.fullscreen = ParseBool(v);
        else if (k == "window_width") g_cfg.window_width = i;
        else if (k == "window_height") g_cfg.window_height = i;
        else if (k == "render_width") g_cfg.render_width = i;
        else if (k == "render_height") g_cfg.render_height = i;
        else if (k == "render_scale") g_cfg.render_scale = (float)atof(v.c_str());
        else if (k == "vsync") g_cfg.vsync = ParseBool(v);
        else if (k == "widescreen") g_cfg.widescreen = ParseBool(v);
        else if (k == "race_screen" || k == "menu_screen") {
            int m = _stricmp(v.c_str(), "stretched") == 0 ? 1 : (_stricmp(v.c_str(), "wide") == 0 ? 2 : 0);
            (k == "race_screen" ? raceScreen : menuScreen) = m;
        }
        else if (k == "stretch_2d") g_cfg.stretch_2d = ParseBool(v);
        else if (k == "max_aspect") sscanf(v.c_str(), "%d:%d", &g_cfg.max_aspect_x, &g_cfg.max_aspect_y);
        else if (k == "shaders") g_cfg.shaders = v;
        else if (k == "texture_format") g_cfg.texture_format = v;
        else if (k == "texture_filter") g_cfg.texture_filter = i;
        else if (k == "backface_cull") g_cfg.backface_cull = ParseBool(v);
        else if (k == "fix_culling") g_cfg.fix_culling = (v == "2") ? 2 : ParseBool(v) ? 1 : 0;
        else if (k == "cull_margin") g_cfg.cull_margin = atoi(v.c_str()) < 0 ? 0 : atoi(v.c_str());
        else if (k == "gamepad") g_cfg.gamepad = ParseBool(v);
        else if (k == "deadzone") g_cfg.deadzone = i;
        else if (k == "trigger_accel") g_cfg.trigger_accel = ParseBool(v);
        else if (k == "pad_menu_keys") g_cfg.pad_menu_keys = ParseBool(v);
        else if (k == "menu_4_3") g_cfg.menu_4_3 = ParseBool(v);
        else if (k == "hud_edges") g_cfg.hud_edges = ParseBool(v);
        else if (k == "f1_hint") g_cfg.f1_hint = ParseBool(v);
        else if (k == "require_players") g_cfg.require_players = ParseBool(v);
        else if (k == "eight_gamepads") g_cfg.eight_gamepads = ParseBool(v);
        else if (k == "pad_profiles") g_cfg.pad_profiles = ParseBool(v);
        else if (k == "menu_player1_only") g_cfg.menu_player1_only = ParseBool(v);
        else if (k == "back_escape") g_cfg.back_escape = ParseBool(v);
        else if (k == "start_pause") g_cfg.start_pause = ParseBool(v);
        else if (k == "stick_input") g_cfg.stick_input = ParseBool(v);
        else if (k == "gamepad_debugger") g_cfg.gamepad_debugger = ParseBool(v);
        else if (k == "video_portrait_size") g_cfg.video_portrait_size = ParseBool(v);
        else if (k == "pad_buttons") {
            int b[4] = { 0, 0, 0, 0 };
            int n = sscanf(v.c_str(), "%d , %d , %d , %d", &b[0], &b[1], &b[2], &b[3]);
            for (int i = 0; i < 4; i++) g_cfg.pad_buttons[i] = (i < n && b[i] >= 0 && b[i] <= 12) ? b[i] : 0;
        }
        else if (k == "mipmaps") g_cfg.mipmaps = ParseBool(v);
        else if (k == "anisotropy") g_cfg.anisotropy = i < 1 ? 1 : i > 16 ? 16 : i;
        else if (k == "msaa") g_cfg.msaa = i <= 1 ? 0 : i > 8 ? 8 : i;
        else if (k == "smaa") g_cfg.smaa = ParseBool(v);
        else if (k == "hd_textures") g_cfg.hd_textures = ParseBool(v);
        else if (k == "hd_videos") g_cfg.hd_videos = ParseBool(v);
        else if (k == "texture_dump") g_cfg.texture_dump = ParseBool(v);
        else if (k == "upscaled_scale") g_cfg.upscaled_scale = i < 0 ? 0 : i > 16 ? 16 : i;
        else if (k == "hd_cache_mb") g_cfg.hd_cache_mb = i < 16 ? 16 : i > 1024 ? 1024 : i;
        else if (k == "soft_shadows") g_cfg.soft_shadows = ParseBool(v);
        else if (k == "ssao") g_cfg.ssao = i < 0 ? 0 : i > 2 ? 2 : i;
        else if (k == "lighting") g_cfg.lighting = ParseBool(v);
        else if (k == "bloom") g_cfg.bloom = i < 0 ? 0 : i > 2 ? 2 : i;
        else if (k == "color_grade") g_cfg.color_grade = v.empty() ? std::string("off") : v;
        else if (k == "tilt_shift") g_cfg.tilt_shift = i < 0 ? 0 : i > 2 ? 2 : i;
        else if (k == "draw_distance") g_cfg.draw_distance = i < 0 ? 0 : i > 2 ? 2 : i;
        else if (k == "smooth_shading") g_cfg.smooth_shading = ParseBool(v);
        else if (k == "smooth_angle") g_cfg.smooth_angle = i < 5 ? 5 : i > 90 ? 90 : i;
        else if (k == "subdivision") g_cfg.subdivision = i < 0 ? 0 : i > 2 ? 2 : i;
        else if (k == "subpixel") g_cfg.subpixel = ParseBool(v);
        else if (k == "frame_smoothing") g_cfg.frame_smoothing = ParseBool(v);
        else if (k == "reduce_cpu") g_cfg.reduce_cpu = ParseBool(v);
        else if (k == "log") g_cfg.log = ParseBool(v);
        else if (k == "game_path") g_cfg.game_path = v;
        else if (k == "cd_path") g_cfg.cd_path = v;
        else if (k == "cd_music") g_cfg.cd_music = ParseBool(v);
    }
    fclose(f);
    // 0.8.0: the older widescreen keys map onto race_screen / menu_screen when those are not set.
    g_cfg.race_screen = raceScreen >= 0 ? raceScreen : (g_cfg.widescreen || g_cfg.stretch_2d) ? 1 : 0;
    g_cfg.menu_screen = menuScreen >= 0 ? menuScreen : (g_cfg.widescreen && !g_cfg.menu_4_3) ? 1 : 0;
    // Options taken out of the F1 menu in 0.8.0 go back to their defaults, so none is left stuck on.
    g_cfg.color_grade = "off";
    g_cfg.tilt_shift = 0;
    {
        std::string out, list = g_cfg.shaders;
        size_t pos = 0;
        while (pos <= list.size()) {
            size_t c = list.find(',', pos);
            std::string t = Trim(list.substr(pos, c == std::string::npos ? std::string::npos : c - pos).c_str());
            if (!t.empty() && _stricmp(t.c_str(), "sharpen") != 0 && _stricmp(t.c_str(), "color") != 0)
                out += (out.empty() ? "" : ",") + t;
            if (c == std::string::npos) break;
            pos = c + 1;
        }
        g_cfg.shaders = out.empty() ? std::string("none") : out;
    }
    if (g_cfg.render_scale < 0.25f) g_cfg.render_scale = 0.25f;
    if (g_cfg.render_scale > 4.0f) g_cfg.render_scale = 4.0f;
}

// Writes the settings the F1 menu can change back into mmv3.ini. Existing lines are replaced
// in place so comments and the rest of the file stay as they are; missing keys are added to the
// end of their section (or the section is added).
void ConfigSave() {
    if (s_iniPath.empty()) return;
    struct Entry { const char* key; const char* section; std::string value; bool done; };
    auto num = [](int v) { char b[16]; snprintf(b, sizeof(b), "%d", v); return std::string(b); };
    Entry e[] = {
        { "fullscreen", "Display", g_cfg.fullscreen ? "1" : "0", false },
        { "window_width", "Display", num(g_cfg.window_width), false },
        { "window_height", "Display", num(g_cfg.window_height), false },
        { "render_width", "Display", num(g_cfg.render_width), false },
        { "render_height", "Display", num(g_cfg.render_height), false },
        { "eight_gamepads", "Input", g_cfg.eight_gamepads ? "1" : "0", false },
        { "shaders", "Display", g_cfg.shaders, false },
        { "race_screen", "Display", g_cfg.race_screen == 2 ? "wide" : g_cfg.race_screen == 1 ? "stretched" : "none", false },
        { "menu_screen", "Display", g_cfg.menu_screen == 2 ? "wide" : g_cfg.menu_screen == 1 ? "stretched" : "none", false },
        { "texture_filter", "Rendering", num(g_cfg.texture_filter), false },
        { "mipmaps", "Graphics", g_cfg.mipmaps ? "1" : "0", false },
        { "anisotropy", "Graphics", num(g_cfg.anisotropy), false },
        { "msaa", "Graphics", num(g_cfg.msaa), false },
        { "smaa", "Graphics", g_cfg.smaa ? "1" : "0", false },
        { "hd_textures", "Graphics", g_cfg.hd_textures ? "1" : "0", false },
        { "texture_dump", "Graphics", g_cfg.texture_dump ? "1" : "0", false },
        { "soft_shadows", "Graphics", g_cfg.soft_shadows ? "1" : "0", false },
        { "ssao", "Graphics", num(g_cfg.ssao), false },
        { "lighting", "Graphics", g_cfg.lighting ? "1" : "0", false },
        { "bloom", "Graphics", num(g_cfg.bloom), false },
        { "color_grade", "Graphics", g_cfg.color_grade, false },
        { "tilt_shift", "Graphics", num(g_cfg.tilt_shift), false },
        { "draw_distance", "Graphics", num(g_cfg.draw_distance), false },
        { "smooth_shading", "Graphics", g_cfg.smooth_shading ? "1" : "0", false },
        { "subdivision", "Graphics", num(g_cfg.subdivision), false },
        { "subpixel", "Graphics", g_cfg.subpixel ? "1" : "0", false },
        { "frame_smoothing", "Graphics", g_cfg.frame_smoothing ? "1" : "0", false },
    };
    const int n = sizeof(e) / sizeof(e[0]);

    std::vector<std::string> lines;
    if (FILE* f = fopen(s_iniPath.c_str(), "r")) {
        char line[1024];
        while (fgets(line, sizeof(line), f)) {
            std::string l = line;
            while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
            lines.push_back(l);
        }
        fclose(f);
    }
    auto sectionOf = [](const std::string& t) -> std::string {
        size_t close = t.find(']');
        return close == std::string::npos ? std::string() : Trim(t.substr(1, close - 1));
    };
    for (auto& l : lines) {
        std::string t = Trim(l);
        if (t.empty() || t[0] == ';' || t[0] == '#' || t[0] == '[') continue;
        size_t eq = t.find('=');
        if (eq == std::string::npos) continue;
        std::string k = Trim(t.substr(0, eq));
        for (auto& ch : k) ch = (char)tolower((unsigned char)ch);
        for (int i = 0; i < n; i++)
            if (k == e[i].key) { l = std::string(e[i].key) + " = " + e[i].value; e[i].done = true; }
    }
    for (int i = 0; i < n; i++) {
        if (e[i].done) continue;
        // End of the key's section: the line before the next section header (skipping blank lines).
        int start = -1;
        for (int j = 0; j < (int)lines.size(); j++) {
            std::string t = Trim(lines[j]);
            if (!t.empty() && t[0] == '[' && _stricmp(sectionOf(t).c_str(), e[i].section) == 0) { start = j; break; }
        }
        std::string kv = std::string(e[i].key) + " = " + e[i].value;
        if (start < 0) {
            if (!lines.empty() && !Trim(lines.back()).empty()) lines.push_back("");
            lines.push_back(std::string("[") + e[i].section + "]");
            lines.push_back(kv);
            continue;
        }
        int end = (int)lines.size();
        for (int j = start + 1; j < (int)lines.size(); j++) {
            std::string t = Trim(lines[j]);
            if (!t.empty() && t[0] == '[') { end = j; break; }
        }
        while (end > start + 1 && Trim(lines[end - 1]).empty()) end--;
        lines.insert(lines.begin() + end, kv);
    }
    FILE* f = fopen(s_iniPath.c_str(), "w");
    if (!f) { Log("settings: could not write %s", s_iniPath.c_str()); return; }
    for (auto& l : lines) fprintf(f, "%s\n", l.c_str());
    fclose(f);
    Log("settings saved to %s", s_iniPath.c_str());
}
