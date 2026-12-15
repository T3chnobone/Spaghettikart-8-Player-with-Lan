// DLL entry point, import-table hooks (registry fallback, idle CPU reduction) and the
// lazy forwarders for ddraw.dll exports that the game does not use.
#include "common.h"
#include "renderer.h"
#include "videohd.h"
#include <mmsystem.h>
#include <string.h>
#include <ctype.h>

// ------------------------------------------------------------------ forwarders
extern "C" {
void* g_fwd[19];
void* __stdcall ResolveForward(int index);
}
static const char* kFwdNames[19] = {
    "AcquireDDThreadLock", "CompleteCreateSysmemSurface", "D3DParseUnknownCommand", "DDGetAttachedSurfaceLcl",
    "DDInternalLock", "DDInternalUnlock", "DSoundHelp", "DirectDrawCreateEx", "DirectDrawEnumerateExA",
    "DirectDrawEnumerateExW", "DirectDrawEnumerateW", "DllCanUnloadNow", "DllGetClassObject", "GetDDSurfaceLocal",
    "GetOLEThunkData", "GetSurfaceFromDC", "RegisterSpecialCase", "ReleaseDDThreadLock", "SetAppCompatData",
};

static HRESULT WINAPI FwdFail() { return E_NOTIMPL; }

void* __stdcall ResolveForward(int index) {
    static HMODULE sys = nullptr;
    if (!sys) {
        char path[MAX_PATH];
        GetSystemDirectoryA(path, MAX_PATH);
        strcat(path, "\\ddraw.dll");
        sys = LoadLibraryA(path);
    }
    void* p = sys ? (void*)GetProcAddress(sys, kFwdNames[index]) : nullptr;
    Log("forwarding %s to system ddraw.dll (%p)", kFwdNames[index], p);
    // FwdFail is only safe for no-argument functions; log loudly if it is used.
    if (!p) { Log("forward %s unavailable", kFwdNames[index]); p = (void*)&FwdFail; }
    g_fwd[index] = p;
    return p;
}

// ------------------------------------------------------------------ IAT hooking
static bool HookImport(HMODULE mod, const char* dll, const char* func, void* hook, void** orig) {
    auto base = (uint8_t*)mod;
    auto dos = (IMAGE_DOS_HEADER*)base;
    auto nt = (IMAGE_NT_HEADERS*)(base + dos->e_lfanew);
    auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return false;
    for (auto imp = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); imp->Name; imp++) {
        if (_stricmp((const char*)(base + imp->Name), dll) != 0) continue;
        auto thunk = (IMAGE_THUNK_DATA*)(base + imp->FirstThunk);
        auto names = (IMAGE_THUNK_DATA*)(base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        for (; thunk->u1.Function; thunk++, names++) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            auto ibn = (IMAGE_IMPORT_BY_NAME*)(base + names->u1.AddressOfData);
            if (strcmp((const char*)ibn->Name, func) != 0) continue;
            DWORD old;
            VirtualProtect(&thunk->u1.Function, sizeof(void*), PAGE_READWRITE, &old);
            if (orig) *orig = (void*)thunk->u1.Function;
            thunk->u1.Function = (uintptr_t)hook;
            VirtualProtect(&thunk->u1.Function, sizeof(void*), old, &old);
            return true;
        }
    }
    return false;
}

// Same as HookImport, for a function imported by ordinal (smackw32.dll exports by ordinal).
static bool HookImportOrdinal(HMODULE mod, const char* dll, WORD ordinal, void* hook, void** orig) {
    auto base = (uint8_t*)mod;
    auto nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return false;
    for (auto imp = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); imp->Name; imp++) {
        if (_stricmp((const char*)(base + imp->Name), dll) != 0) continue;
        auto thunk = (IMAGE_THUNK_DATA*)(base + imp->FirstThunk);
        auto names = (IMAGE_THUNK_DATA*)(base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        for (; thunk->u1.Function; thunk++, names++) {
            if (!IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal) || IMAGE_ORDINAL(names->u1.Ordinal) != ordinal) continue;
            DWORD old;
            VirtualProtect(&thunk->u1.Function, sizeof(void*), PAGE_READWRITE, &old);
            if (orig) *orig = (void*)thunk->u1.Function;
            thunk->u1.Function = (uintptr_t)hook;
            VirtualProtect(&thunk->u1.Function, sizeof(void*), old, &old);
            return true;
        }
    }
    return false;
}

// ---- Smacker: the character animations and other videos are .smk files under streams\.
// SmackOpen (ordinal 14) opens them itself, so log what it was asked for and whether it worked.
// Videos the game has open. The game keeps using its stream handle after the stream has finished
// and closed itself: the driving school opens the lesson video (copied to cdscache.smk) and then
// seeks to each spoken phrase in it (Speech_PlayPhrase -> SmackGoto). With the real CD lesson
// videos the stream never reaches its last frame during the lesson, but the 1-frame stand-in
// videos of some installs finish at once, and the next seek on the freed handle crashed inside
// smackw32.dll. Calls on a closed handle are now ignored; the lesson goes on without the voice.
static void* s_liveSmk[8];
static void SmkAdd(void* smk) {
    for (void*& h : s_liveSmk) if (!h) { h = smk; return; }
}
static void SmkRemove(void* smk) {
    for (void*& h : s_liveSmk) if (h == smk) h = nullptr;
}
static bool SmkLive(void* smk, const char* what) {
    if (smk) for (void* h : s_liveSmk) if (h == smk) return true;
    static int logged = 0;
    if (logged < 5) {
        logged++;
        Log("video: %s on a video that is already closed (%p), ignored (a stand-in video that is too short?)", what, smk);
    }
    return false;
}

typedef void*(WINAPI* SmackOpen_t)(const char*, DWORD, DWORD);
static SmackOpen_t s_SmackOpen;
// Per-video counters, logged when the video is closed, to see where playback stops.
static struct { void* smk; DWORD opened, doFrame, nextFrame, waitBusy, waitReady, gotoCalls; long loads0, uploads0; } s_vid;
static void LogVideoHeader(const char* name) {
    HANDLE f = CreateFileA(name, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD h[26] = {}, got = 0;
    ReadFile(f, h, sizeof(h), &got, nullptr);
    DWORD size = GetFileSize(f, nullptr);
    CloseHandle(f);
    if (got < sizeof(h)) { Log("video:   file is only %lu bytes", (unsigned long)size); return; }
    LONG rate = (LONG)h[4];
    double ms = rate > 0 ? rate : rate < 0 ? -rate / 100.0 : 100.0;
    char tracks[200] = ""; int len = 0;
    for (int i = 0; i < 7; i++) {
        DWORD a = h[18 + i];
        if (!(a & 0x40000000) && !h[6 + i]) continue;
        len += snprintf(tracks + len, sizeof(tracks) - len, " [track %d: %lu Hz %s %s, %lu bytes max]", i,
                        (unsigned long)(a & 0xffffff), (a & 0x20000000) ? "16-bit" : "8-bit",
                        (a & 0x10000000) ? "stereo" : "mono", (unsigned long)h[6 + i]);
    }
    Log("video:   %.4s %lux%lu, %lu frames, %.1f ms/frame, %lu bytes, audio:%s", (const char*)h,
        (unsigned long)h[1], (unsigned long)h[2], (unsigned long)h[3], ms, (unsigned long)size, len ? tracks : " none");
}

// The driving school copies the lesson video (streams\driv\<language>\lessonN.smk) to cdscache.smk
// and uses it only for the instructor's voice: it seeks to each phrase and waits until the video
// reaches the phrase's last frame (0x4CD878 = phrase done, 0x4CD87C = its last frame). Some
// installs have 1-frame, 1284-byte stand-ins instead of the real videos. Opening one of those
// played its single 640x480 frame and closed it at once; the game then kept using the freed handle.
// A stand-in lesson video is not opened at all now (the game copes with a lesson video that cannot
// be opened), and each phrase is timed instead so the lesson still moves on (VideoTick).
static struct { bool on; DWORD start, frame; } s_phrase;   // see VideoTick
static bool IsStandInLessonVideo(const char* name) {
    if (!name) return false;
    const char* base = strrchr(name, '\\');
    base = base ? base + 1 : name;
    if (_stricmp(base, "cdscache.smk") != 0) return false;
    HANDLE f = CreateFileA(name, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD h[4] = {}, got = 0;
    ReadFile(f, h, sizeof(h), &got, nullptr);
    CloseHandle(f);
    return got == sizeof(h) && h[3] <= 1;   // frame count
}

static void* WINAPI Hook_SmackOpen(const char* name, DWORD flags, DWORD extra) {
    if (IsStandInLessonVideo(name)) {
        LOG_ONCE("video: the driving school lesson video is a 1-frame stand-in (streams\\driv\\...\\lesson*.smk "
                 "from the CD are missing): the lessons run without the instructor's voice, each phrase timed instead");
        return nullptr;
    }
    void* r = s_SmackOpen(name, flags, extra);
    if (r) {
        SmkAdd(r);
        s_phrase.on = false;
        Log("video: opened %s (flags %08lx)", name ? name : "(null)", (unsigned long)flags);
        if (name && g_cfg.log) LogVideoHeader(name);
        memset(&s_vid, 0, sizeof(s_vid));
        s_vid.smk = r;
        s_vid.opened = timeGetTime();
        s_vid.loads0 = g_dbgTexLoads; s_vid.uploads0 = g_dbgTexUploads;
        VideoHDOpen(r, name);
    } else Log("video: could not open %s (file missing? the videos are in the streams folder of the CD)", name ? name : "(null)");
    return r;
}

typedef DWORD(WINAPI* Smack1_t)(void*);
typedef DWORD(WINAPI* Smack2_t)(void*, DWORD);
static Smack1_t s_SmackDoFrame, s_SmackNextFrame, s_SmackClose;
static Smack2_t s_SmackGoto;
static DWORD WINAPI Hook_SmackDoFrame(void* smk) {
    if (!SmkLive(smk, "SmackDoFrame")) return 0;
    if (smk == s_vid.smk) s_vid.doFrame++;
    int frame = smk ? (int)*(DWORD*)((uint8_t*)smk + 0x374) : -1;   // FrameNum: the frame this decodes
    DWORD r = s_SmackDoFrame(smk);
    VideoHDDoFrame(smk, frame);
    return r;
}
static DWORD WINAPI Hook_SmackNextFrame(void* smk) {
    if (!SmkLive(smk, "SmackNextFrame")) return 0;
    if (smk == s_vid.smk) s_vid.nextFrame++;
    return s_SmackNextFrame(smk);
}
// A phrase of a lesson video that is not open: the game seeks to its first frame and then sets the
// phrase's last frame in 0x4CD87C; VideoTick reports the phrase as done once it would have played.
static const DWORD kLessonMsPerFrame = 67;   // the lesson videos play at 15 frames a second
void VideoTick() {
    if (!s_phrase.on || !g_gameKnown) return;
    if (GameMode() != 4) { s_phrase.on = false; return; }
    volatile int* done = (volatile int*)0x4cd878;
    int last = *(volatile int*)0x4cd87c;
    DWORD frames = last > (int)s_phrase.frame ? (DWORD)(last - (int)s_phrase.frame) : 1;
    if (frames > 300) frames = 300;   // at most 20 seconds
    if (timeGetTime() - s_phrase.start >= frames * kLessonMsPerFrame) {
        *done = 1;
        s_phrase.on = false;
    }
}
static DWORD WINAPI Hook_SmackGoto(void* smk, DWORD frame) {
    if (!smk || !SmkLive(smk, "SmackGoto")) {
        s_phrase.on = true;
        s_phrase.start = timeGetTime();
        s_phrase.frame = frame;
        return 0;
    }
    s_phrase.on = false;
    if (smk == s_vid.smk) s_vid.gotoCalls++;
    Log("video: ordinal 27 (%p, %lu)", smk, (unsigned long)frame);
    return s_SmackGoto(smk, frame);
}
static DWORD WINAPI Hook_SmackClose(void* smk) {
    if (!SmkLive(smk, "SmackClose")) return 0;
    SmkRemove(smk);
    VideoHDClose(smk);
    if (smk && smk == s_vid.smk) {
        Log("video: closed after %lu ms: %lu frames decoded, %lu advanced, waits %lu busy / %lu ready, %lu seeks, "
            "frame number %lu, game flags %d/%d, texture loads %ld, GL uploads %ld",
            (unsigned long)(timeGetTime() - s_vid.opened), (unsigned long)s_vid.doFrame, (unsigned long)s_vid.nextFrame,
            (unsigned long)s_vid.waitBusy, (unsigned long)s_vid.waitReady, (unsigned long)s_vid.gotoCalls,
            (unsigned long)*(DWORD*)((uint8_t*)smk + 0x374), *(volatile int*)0x4cd878, *(volatile int*)0x4cd87c,
            g_dbgTexLoads - s_vid.loads0, g_dbgTexUploads - s_vid.uploads0);
        s_vid.smk = nullptr;
    }
    return s_SmackClose(smk);
}

// SmackToBuffer (ordinal 23): where Smacker decodes the frames. For the character portraits that is
// the portrait sprite's place in a 256x256 texture page (FUN_0045ce60); HD frames need it (videohd.cpp).
typedef void(WINAPI* SmackToBuffer_t)(void*, DWORD, DWORD, DWORD, DWORD, void*, DWORD);
static SmackToBuffer_t s_SmackToBuffer;
static void WINAPI Hook_SmackToBuffer(void* smk, DWORD left, DWORD top, DWORD pitch, DWORD height, void* buf, DWORD flags) {
    s_SmackToBuffer(smk, left, top, pitch, height, buf, flags);
    Log("video: frames go to %p at %lu,%lu (pitch %lu, height %lu, flags %08lx)", buf, (unsigned long)left,
        (unsigned long)top, (unsigned long)pitch, (unsigned long)height, (unsigned long)flags);
    VideoHDToBuffer(smk, (int)left, (int)top, (int)pitch, (int)height, (const uint8_t*)buf);
}

// SmackSoundUseDirectSound (ordinal 38): the game hands Smacker its DirectSound object. The character
// introductions are only played when this succeeds (FUN_0045ce60), so log it.
typedef BYTE(WINAPI* SmackSoundUseDS_t)(void*);
static SmackSoundUseDS_t s_SmackSoundUseDS;
static BYTE WINAPI Hook_SmackSoundUseDS(void* ds) {
    BYTE r = s_SmackSoundUseDS(ds);
    Log("video: Smacker sound via DirectSound %p: %s", ds, r ? "ok" : "FAILED (character introductions will be skipped)");
    return r;
}

// DirectSoundCreate (DSOUND ordinal 1).
typedef HRESULT(WINAPI* DirectSoundCreate_t)(const GUID*, void**, void*);
static DirectSoundCreate_t s_DirectSoundCreate;
static HRESULT WINAPI Hook_DirectSoundCreate(const GUID* g, void** ds, void* outer) {
    HRESULT hr = s_DirectSoundCreate(g, ds, outer);
    Log("sound: DirectSoundCreate %s (0x%08lx)", SUCCEEDED(hr) ? "ok" : "FAILED", (unsigned long)hr);
    return hr;
}

// SmackWait (ordinal 32) returns non-zero while the next video frame is not due yet. Smacker times
// videos that have sound from the sound buffer's play position; when that never moves (a sound
// buffer that does not play on this system), it waits forever and the video freezes on its first
// frame. If a video waits for much longer than one frame, it is switched to a timer instead.
struct SmackHead { DWORD version, width, height, frames; LONG msPerFrame; };
typedef DWORD(WINAPI* SmackWait_t)(void*);
static SmackWait_t s_SmackWait;
static DWORD WINAPI Hook_SmackWait(void* smk) {
    static void* cur = nullptr;
    static DWORD last = 0, period = 66;
    static bool timer = false;
    DWORD now = timeGetTime();
    if (smk != cur) {
        cur = smk; last = now; timer = false;
        LONG r = smk ? ((SmackHead*)smk)->msPerFrame : 0;
        period = r > 0 ? (DWORD)r : r < 0 ? (DWORD)(-r / 100) : 100;
        if (period < 10) period = 10;
        if (period > 250) period = 250;
    }
    if (!timer) {
        DWORD w = s_SmackWait(smk);
        if (smk == s_vid.smk) { if (w) s_vid.waitBusy++; else s_vid.waitReady++; }
        if (!w) { last = now; return 0; }
        if (now - last < period * 4 + 250) return w;
        timer = true;
        Log("video: frame %lu is %lu ms late, playing the rest of this video from a timer (%lu ms per frame)",
            (unsigned long)(smk ? *(DWORD*)((uint8_t*)smk + 0x374) : 0), (unsigned long)(now - last), (unsigned long)period);
    }
    if (now - last < period) return 1;
    last = now;
    return 0;
}

// ---- registry fallback (portable installs without the installer's registry keys)
static const HKEY kFakeKey = (HKEY)(uintptr_t)0x4D4D3301;
typedef LONG(WINAPI* RegOpenKeyExA_t)(HKEY, LPCSTR, DWORD, REGSAM, PHKEY);
typedef LONG(WINAPI* RegQueryValueExA_t)(HKEY, LPCSTR, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
static RegOpenKeyExA_t s_RegOpenKeyExA;
static RegQueryValueExA_t s_RegQueryValueExA;

static bool IsGameKey(LPCSTR sub) {
    // The game's own key under HKLM\Software\Toolbox Design (the developer), one subkey deep.
    static const char kPrefix[] = "Software\\Toolbox Design\\";
    const size_t n = sizeof(kPrefix) - 1;
    return sub && _strnicmp(sub, kPrefix, n) == 0 && sub[n] && !strchr(sub + n, '\\');
}

static LONG WINAPI Hook_RegOpenKeyExA(HKEY root, LPCSTR sub, DWORD opt, REGSAM sam, PHKEY out) {
    LONG r = s_RegOpenKeyExA(root, sub, opt, sam, out);
    if (r != ERROR_SUCCESS && IsGameKey(sub)) {
        // The installer may have run without admin rights; try read-only access before faking.
        r = s_RegOpenKeyExA(root, sub, opt, KEY_READ, out);
        if (r != ERROR_SUCCESS) {
            LOG_ONCE("registry key missing, using mmv3.ini paths");
            if (out) *out = kFakeKey;
            return ERROR_SUCCESS;
        }
    }
    return r;
}

static std::string FallbackValue(LPCSTR name) {
    char exe[MAX_PATH];
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    char* slash = strrchr(exe, '\\');
    if (slash) slash[1] = 0;
    if (name && _stricmp(name, "Path") == 0) return g_cfg.game_path.empty() ? std::string(exe) : g_cfg.game_path;
    if (name && _stricmp(name, "Drive") == 0) return g_cfg.cd_path.empty() ? std::string(exe) : g_cfg.cd_path;
    return std::string();
}

// The game reads its joystick button assignments from the binary value "Config": 16 pads x 16
// DWORDs, where DWORD k (0..11) is the 1-based button for game control k+4 (controls 0..3 are the
// stick directions). Only the CD's separate setup program writes it, so on most installs it is
// missing and no pad button does anything. Supply mmv3.ini's pad_buttons instead.
static const DWORD kJoyConfigSize = 0x400;
static void DefaultJoyConfig(DWORD* blob) {
    memset(blob, 0, kJoyConfigSize);
    for (int pad = 0; pad < 16; pad++)
        for (int k = 0; k < 4; k++) blob[pad * 16 + k] = (DWORD)g_cfg.pad_buttons[k];
}
static bool JoyConfigEmpty(const DWORD* blob) {
    for (int pad = 0; pad < 16; pad++)
        for (int k = 0; k < 12; k++) if (blob[pad * 16 + k]) return false;
    return true;
}

static LONG WINAPI Hook_RegQueryValueExA(HKEY key, LPCSTR name, LPDWORD res, LPDWORD type, LPBYTE data, LPDWORD size) {
    LONG r = (key == kFakeKey) ? ERROR_FILE_NOT_FOUND : s_RegQueryValueExA(key, name, res, type, data, size);
    if (name && _stricmp(name, "Config") == 0 && g_cfg.gamepad) {
        bool use = r != ERROR_SUCCESS;
        if (!use && data && size && *size == kJoyConfigSize && JoyConfigEmpty((const DWORD*)data)) use = true;
        if (use) {
            if (type) *type = REG_BINARY;
            if (data) {
                if (!size || *size < kJoyConfigSize) { if (size) *size = kJoyConfigSize; return ERROR_MORE_DATA; }
                DefaultJoyConfig((DWORD*)data);
                Log("joystick buttons: registry Config missing or empty, using pad_buttons = %d,%d,%d,%d",
                    g_cfg.pad_buttons[0], g_cfg.pad_buttons[1], g_cfg.pad_buttons[2], g_cfg.pad_buttons[3]);
            }
            if (size) *size = kJoyConfigSize;
            return ERROR_SUCCESS;
        }
        if (data) Log("joystick buttons: using the Config value from the registry");
        return r;
    }
    if (r == ERROR_FILE_NOT_FOUND) {
        std::string v = FallbackValue(name);
        if (!v.empty()) {
            DWORD need = (DWORD)v.size() + 1;
            if (type) *type = REG_SZ;
            if (data) {
                if (!size || *size < need) { if (size) *size = need; return ERROR_MORE_DATA; }
                memcpy(data, v.c_str(), need);
            }
            if (size) *size = need;
            Log("registry value %s -> %s (fallback)", name, v.c_str());
            return ERROR_SUCCESS;
        }
    }
    return r;
}

// ---- idle loop: the game spins PeekMessage/OnIdle between its 25 Hz frames.
typedef BOOL(WINAPI* PeekMessageA_t)(LPMSG, HWND, UINT, UINT, UINT);
static PeekMessageA_t s_PeekMessageA;
// Every message the game handles comes through here first, before its accelerator table and
// window procedure: F1 opens the settings menu, and while it is open the keyboard drives the menu.
// Handled messages become WM_NULL so the game ignores them.
static BOOL WINAPI Hook_PeekMessageA(LPMSG m, HWND h, UINT a, UINT b, UINT rm) {
    BOOL r = s_PeekMessageA(m, h, a, b, rm);
    if (!r) {
        R::IdleTick();                    // frame smoothing: extra frames between the game's frames
        if (g_cfg.reduce_cpu) Sleep(1);   // timeBeginPeriod(1) is active, so this is ~1 ms
        return r;
    }
    if (m && (rm & PM_REMOVE)) {
        bool repeat = (m->lParam & (1 << 30)) != 0;
        if (m->message == WM_KEYDOWN && m->wParam == VK_F1 && !repeat && !SettingsOpen()) {
            SettingsToggle();
            m->message = WM_NULL;
        } else if (SettingsOpen()) {
            if (m->message == WM_KEYDOWN && m->wParam != VK_F12) { SettingsKey(m->wParam, repeat); m->message = WM_NULL; }
            else if (m->message == WM_KEYUP || m->message == WM_CHAR) m->message = WM_NULL;
        }
    }
    return r;
}

// ---- file opens: log the game data files that could not be opened (missing or unreadable data).
typedef HANDLE(WINAPI* CreateFileA_t)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
static CreateFileA_t s_CreateFileA;
static HANDLE WINAPI Hook_CreateFileA(LPCSTR name, DWORD acc, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp,
                                      DWORD flags, HANDLE tmpl) {
    HANDLE h = s_CreateFileA(name, acc, share, sa, disp, flags, tmpl);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        static int count = 0;
        if (count++ < 200) Log("could not open %s (error %lu)", name ? name : "(null)", err);
        SetLastError(err);
    }
    return h;
}

typedef HANDLE(WINAPI* FindFirstFileA_t)(LPCSTR, LPWIN32_FIND_DATAA);
static FindFirstFileA_t s_FindFirstFileA;
static HANDLE WINAPI Hook_FindFirstFileA(LPCSTR name, LPWIN32_FIND_DATAA fd) {
    HANDLE h = s_FindFirstFileA(name, fd);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        static int count = 0;
        if (count++ < 200) Log("file not found: %s (error %lu)", name ? name : "(null)", err);
        SetLastError(err);
    }
    return h;
}

// Input hooks live in input.cpp
extern MMRESULT WINAPI Hook_joyGetPosEx(UINT id, LPJOYINFOEX info);
extern MMRESULT WINAPI Hook_joyGetDevCapsA(UINT_PTR id, LPJOYCAPSA caps, UINT size);
extern UINT WINAPI Hook_joyGetNumDevs();

int CdMusicInstall(HMODULE exe, bool (*hook)(HMODULE, const char*, const char*, void*, void**));

void HooksInstallIAT() {
    HMODULE exe = GetModuleHandleA(nullptr);
    int n = 0;
    n += HookImport(exe, "ADVAPI32.dll", "RegOpenKeyExA", (void*)&Hook_RegOpenKeyExA, (void**)&s_RegOpenKeyExA);
    n += HookImport(exe, "ADVAPI32.dll", "RegQueryValueExA", (void*)&Hook_RegQueryValueExA, (void**)&s_RegQueryValueExA);
    if (g_cfg.log)
        n += HookImport(exe, "KERNEL32.dll", "CreateFileA", (void*)&Hook_CreateFileA, (void**)&s_CreateFileA);
    if (g_cfg.log)
        n += HookImport(exe, "KERNEL32.dll", "FindFirstFileA", (void*)&Hook_FindFirstFileA, (void**)&s_FindFirstFileA);
    n += CdMusicInstall(exe, &HookImport);
    n += HookImport(exe, "USER32.dll", "PeekMessageA", (void*)&Hook_PeekMessageA, (void**)&s_PeekMessageA);
    if (g_cfg.reduce_cpu) timeBeginPeriod(1);
    if (g_cfg.gamepad) {
        n += HookImport(exe, "WINMM.dll", "joyGetPosEx", (void*)&Hook_joyGetPosEx, nullptr);
        n += HookImport(exe, "WINMM.dll", "joyGetDevCapsA", (void*)&Hook_joyGetDevCapsA, nullptr);
        n += HookImport(exe, "WINMM.dll", "joyGetNumDevs", (void*)&Hook_joyGetNumDevs, nullptr);
    }
    // Always on (not only with logging): the open/close hooks track which videos are open so that
    // the game's calls on a closed video can be ignored (driving school crash, see SmkLive).
    if (HookImportOrdinal(exe, "smackw32.DLL", 14, (void*)&Hook_SmackOpen, (void**)&s_SmackOpen)) {
        n++;
        n += HookImportOrdinal(exe, "smackw32.DLL", 19, (void*)&Hook_SmackDoFrame, (void**)&s_SmackDoFrame);
        n += HookImportOrdinal(exe, "smackw32.DLL", 21, (void*)&Hook_SmackNextFrame, (void**)&s_SmackNextFrame);
        n += HookImportOrdinal(exe, "smackw32.DLL", 18, (void*)&Hook_SmackClose, (void**)&s_SmackClose);
        n += HookImportOrdinal(exe, "smackw32.DLL", 27, (void*)&Hook_SmackGoto, (void**)&s_SmackGoto);
        n += HookImportOrdinal(exe, "smackw32.DLL", 23, (void*)&Hook_SmackToBuffer, (void**)&s_SmackToBuffer);
    }
    if (g_cfg.log) n += HookImportOrdinal(exe, "smackw32.DLL", 38, (void*)&Hook_SmackSoundUseDS, (void**)&s_SmackSoundUseDS);
    if (g_cfg.log) n += HookImportOrdinal(exe, "DSOUND.dll", 1, (void*)&Hook_DirectSoundCreate, (void**)&s_DirectSoundCreate);
    if (g_cfg.log) {
        char path[MAX_PATH] = "";
        HMODULE sm = GetModuleHandleA("smackw32.dll");
        if (sm && GetModuleFileNameA(sm, path, sizeof(path))) {
            HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
            DWORD size = f != INVALID_HANDLE_VALUE ? GetFileSize(f, nullptr) : 0;
            if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
            Log("video: Smacker library %s (%lu bytes)", path, (unsigned long)size);
        }
    }
    n += HookImportOrdinal(exe, "smackw32.DLL", 32, (void*)&Hook_SmackWait, (void**)&s_SmackWait);
    Log("import hooks installed: %d", n);
}

// ------------------------------------------------------------------ entry
BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        GetModuleFileNameA(inst, g_moduleDir, MAX_PATH);
        char* slash = strrchr(g_moduleDir, '\\');
        if (slash) slash[1] = 0;
        // Settings from before the rename (mm3port.ini) carry over the first time.
        if (GetFileAttributesA(ModulePath("mmv3.ini").c_str()) == INVALID_FILE_ATTRIBUTES)
            CopyFileA(ModulePath("mm3port.ini").c_str(), ModulePath("mmv3.ini").c_str(), TRUE);
        ConfigLoad(ModulePath("mmv3.ini").c_str());
        // Opt out of Windows display scaling so "fullscreen" really is the monitor's resolution
        // (otherwise a 150% scaled 1080p desktop gives a 1280x720 window that Windows stretches).
        {
            HMODULE u32 = GetModuleHandleA("user32.dll");
            typedef BOOL(WINAPI * Ctx_t)(HANDLE);
            typedef BOOL(WINAPI * Old_t)();
            auto ctx = u32 ? (Ctx_t)GetProcAddress(u32, "SetProcessDpiAwarenessContext") : nullptr;
            auto old = u32 ? (Old_t)GetProcAddress(u32, "SetProcessDPIAware") : nullptr;
            if (!(ctx && ctx((HANDLE)-4)) && old) old();   // -4 = per-monitor aware v2
        }
        LogInit();
        Log("MMV3 %s loaded from %s", MMV3_VERSION, g_moduleDir);
        Log("settings: fullscreen=%d window=%dx%d render=%dx%d scale=%.2f vsync=%d widescreen=%d shaders=%s "
            "texture_format=%s filter=%d fix_culling=%d gamepad=%d eight_gamepads=%d", g_cfg.fullscreen, g_cfg.window_width,
            g_cfg.window_height, g_cfg.render_width, g_cfg.render_height, (double)g_cfg.render_scale, g_cfg.vsync,
            g_cfg.widescreen, g_cfg.shaders.c_str(), g_cfg.texture_format.c_str(), g_cfg.texture_filter,
            g_cfg.fix_culling, g_cfg.gamepad, g_cfg.eight_gamepads);
        PatchesInstall();
        HooksInstallIAT();
    }
    return TRUE;
}
