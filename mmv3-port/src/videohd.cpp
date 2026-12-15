// HD character videos.
//
// The character portraits are Smacker videos (streams\<character>\*.smk, 96x128). FUN_0045ce60 opens
// one and has Smacker decode it straight into one of the game's 256x256 8-bit texture pages
// (SmackToBuffer, ordinal 23, at the portrait sprite's place in the page); each frame,
// Stream_FinishedPaletteChange calls SmackDoFrame and copies the page into its Direct3D texture
// (dx_00443170). The video is drawn as a sprite about 2x its size, so it looks soft and blocky.
//
// upscale-videos.exe (tools/videos) decodes every video with the game's own SMACKW32.DLL, upscales
// each frame with Real-ESRGAN and saves videos\streams\<character>\<video>\00000.jpg (.png also
// works), 00001.jpg, ... next to the game, plus frames.txt. While a video with such a folder plays,
// SurfaceUpload (ddraw_impl.cpp) finds the texture page that holds the frame now in the buffer and
// uploads the page enlarged, with the HD frame in the video's place. Sound, timing and the game's
// own code are unchanged; without the folder nothing is different.
//
// Frames are decoded from disk on a worker thread a few frames ahead of the video.
#include "common.h"
#include "videohd.h"
#include "texpack.h"
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

namespace {

const int kAhead = 12;          // frames decoded ahead of the one playing
const int kSlots = kAhead + 4;  // frames kept (a ring: frame n is in slot n % kSlots)

struct Slot {
    int frame = -1;             // which frame is in px (-1 = none)
    int w = 0, h = 0;
    std::vector<uint32_t> px;
};

struct Clip {
    void* smk = nullptr;        // the open video (nullptr = none)
    std::string dir;            // ...\videos\streams\spi\3a1\ (with trailing slash)
    std::string ext;            // ".jpg" or ".png"
    int frames = 0;             // HD frames on disk
    int vw = 0, vh = 0;         // the video's own size
    bool target = false;        // SmackToBuffer seen (the video plays into a texture page)
    int left = 0, top = 0, pitch = 0;
    const uint8_t* buf = nullptr;
    int frame = -1;             // last frame decoded into the buffer
    uint32_t gen = 0;           // bumped per clip, so the worker drops work for an old one
};

CRITICAL_SECTION s_lock;        // guards s_clip.dir/ext/frames/gen, s_slots and s_want
bool s_lockInit = false;
Clip s_clip;
Slot s_slots[kSlots];
int s_want = 0;                 // the worker decodes frames s_want .. s_want + kAhead
HANDLE s_wake = nullptr;
HANDLE s_thread = nullptr;
Slot s_out;                     // what VideoHDFrame handed out (kept valid until the next call)
int s_outFrame = -1;            // s_out.frame, read by the worker under s_lock

void InitOnce() {
    if (s_lockInit) return;
    InitializeCriticalSection(&s_lock);
    s_lockInit = true;
}

std::string FramePath(const std::string& dir, const std::string& ext, int n) {
    char name[32];
    snprintf(name, sizeof(name), "%05d", n);
    return dir + name + ext;
}

DWORD WINAPI Worker(LPVOID) {
    for (;;) {
        WaitForSingleObject(s_wake, 200);
        for (;;) {
            // Find the first frame in the window that is not loaded yet.
            std::string path;
            uint32_t gen;
            int n = -1;
            EnterCriticalSection(&s_lock);
            gen = s_clip.gen;
            if (s_clip.smk && s_clip.frames > 0) {
                for (int i = s_want; i <= s_want + kAhead && i < s_clip.frames; i++)
                    if (s_slots[i % kSlots].frame != i && i != s_outFrame) { n = i; break; }
                if (n >= 0) path = FramePath(s_clip.dir, s_clip.ext, n);
            }
            LeaveCriticalSection(&s_lock);
            if (n < 0) break;
            Slot tmp;
            if (!TexLoadPng(path.c_str(), tmp.px, tmp.w, tmp.h)) { tmp.px.clear(); tmp.w = tmp.h = 0; }
            tmp.frame = n;
            EnterCriticalSection(&s_lock);
            if (gen == s_clip.gen) {
                Slot& s = s_slots[n % kSlots];
                // Do not throw away a frame still wanted for one further ahead.
                if (s.frame < s_want || s.frame > s_want + kAhead || s.frame == n) { s.px.swap(tmp.px); s.w = tmp.w; s.h = tmp.h; s.frame = n; }
                else n = -1;
            }
            LeaveCriticalSection(&s_lock);
            if (n < 0) break;   // window moved or clip changed: look again
        }
    }
    return 0;
}

void StartWorker() {
    if (s_thread) return;
    s_wake = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    s_thread = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
    if (s_thread) SetThreadPriority(s_thread, THREAD_PRIORITY_BELOW_NORMAL);
}

// The HD folder for a video name such as "D:\streams\spi\3a1.smk": <game>\videos\streams\spi\3a1\.
std::string HdDir(const char* name) {
    std::string n = name;
    for (char& c : n) if (c == '/') c = '\\';
    std::string low = n;
    for (char& c : low) c = (char)tolower((unsigned char)c);
    size_t at = low.rfind("streams\\");
    if (at == std::string::npos) return std::string();
    std::string rel = n.substr(at);
    size_t dot = rel.rfind('.');
    if (dot != std::string::npos && rel.find('\\', dot) == std::string::npos) rel.resize(dot);
    return ModulePath("videos\\") + rel + "\\";
}

bool Exists(const std::string& p) { return GetFileAttributesA(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

}  // namespace

void VideoHDOpen(void* smk, const char* name) {
    InitOnce();
    EnterCriticalSection(&s_lock);
    s_clip.smk = nullptr;
    s_clip.gen++;
    for (Slot& s : s_slots) s.frame = -1;
    s_out.frame = -1; s_outFrame = -1;
    LeaveCriticalSection(&s_lock);
    if (!g_cfg.hd_videos || !smk || !name) return;
    std::string dir = HdDir(name);
    if (dir.empty()) return;
    std::string ext = Exists(FramePath(dir, ".jpg", 0)) ? ".jpg" : Exists(FramePath(dir, ".png", 0)) ? ".png" : "";
    if (ext.empty()) {
        LOG_ONCE("video: no HD frames for %s (looked for %s00000.jpg; upscale-videos.exe makes them)", name, dir.c_str());
        return;
    }
    const DWORD* h = (const DWORD*)smk;   // Smacker header: version, width, height, frames
    int vw = (int)h[1], vh = (int)h[2], total = (int)h[3];
    int frames = 0;
    if (FILE* f = fopen((dir + "frames.txt").c_str(), "r")) {
        char line[128];
        while (fgets(line, sizeof(line), f)) sscanf(line, "frames = %d", &frames);
        fclose(f);
    }
    if (frames <= 0 || frames > total || !Exists(FramePath(dir, ext, frames - 1))) {
        frames = 0;   // no (usable) frames.txt: count the files
        while (frames < total && Exists(FramePath(dir, ext, frames))) frames++;
    }
    if (frames < total)
        Log("video: %s has %d of %d HD frames; the rest play as before", dir.c_str(), frames, total);
    StartWorker();
    EnterCriticalSection(&s_lock);
    s_clip.smk = smk;
    s_clip.dir = dir;
    s_clip.ext = ext;
    s_clip.frames = frames;
    s_clip.vw = vw; s_clip.vh = vh;
    s_clip.target = false;
    s_clip.frame = -1;
    s_want = 0;
    LeaveCriticalSection(&s_lock);
    if (s_wake) SetEvent(s_wake);
    Log("video: HD frames from %s (%d frames, video %dx%d)", dir.c_str(), frames, vw, vh);
}

void VideoHDToBuffer(void* smk, int left, int top, int pitch, int height, const uint8_t* buf) {
    if (!s_lockInit || smk != s_clip.smk || !smk) return;
    // Only a video decoded into an 8-bit page buffer that it fits in.
    if (!buf || pitch <= 0 || left < 0 || top < 0 || left + s_clip.vw > pitch || top + s_clip.vh > height) {
        Log("video: HD frames not used, SmackToBuffer(%d, %d, %d, %d) does not hold the %dx%d video", left, top, pitch,
            height, s_clip.vw, s_clip.vh);
        return;
    }
    s_clip.left = left; s_clip.top = top; s_clip.pitch = pitch; s_clip.buf = buf;
    s_clip.target = true;
}

void VideoHDDoFrame(void* smk, int frame) {
    if (!s_lockInit || smk != s_clip.smk || !smk) return;
    s_clip.frame = frame;
    EnterCriticalSection(&s_lock);
    s_want = frame < 0 ? 0 : frame;
    LeaveCriticalSection(&s_lock);
    if (s_wake) SetEvent(s_wake);
}

void VideoHDClose(void* smk) {
    if (!s_lockInit || smk != s_clip.smk || !smk) return;
    EnterCriticalSection(&s_lock);
    s_clip.smk = nullptr;
    s_clip.gen++;
    for (Slot& s : s_slots) { s.frame = -1; std::vector<uint32_t>().swap(s.px); }
    s_out.frame = -1; s_outFrame = -1;
    std::vector<uint32_t>().swap(s_out.px);
    LeaveCriticalSection(&s_lock);
}

bool VideoHDGet(VideoHDInfo& v) {
    if (!s_lockInit || !g_cfg.hd_videos || !g_cfg.hd_textures || !s_clip.smk || !s_clip.target || s_clip.frame < 0 ||
        s_clip.frame >= s_clip.frames)
        return false;
    v.left = s_clip.left; v.top = s_clip.top; v.w = s_clip.vw; v.h = s_clip.vh;
    v.pitch = s_clip.pitch; v.buf = s_clip.buf; v.frame = s_clip.frame;
    return true;
}

const uint32_t* VideoHDFrame(int n, int& w, int& h) {
    if (!s_lockInit || !s_clip.smk || n < 0 || n >= s_clip.frames) return nullptr;
    bool have = false;
    std::string path;
    EnterCriticalSection(&s_lock);
    Slot& s = s_slots[n % kSlots];
    if (s_out.frame == n && !s_out.px.empty()) {
        have = true;           // asked again for the frame handed out last time
    } else if (s.frame == n && !s.px.empty()) {
        s_out.px.swap(s.px);   // hand it out; the slot is free for the worker again
        s_out.w = s.w; s_out.h = s.h; s_out.frame = n;
        s.frame = -1;
        have = true;
    } else {
        path = FramePath(s_clip.dir, s_clip.ext, n);
    }
    s_outFrame = have ? n : -1;
    LeaveCriticalSection(&s_lock);
    if (!have) {   // not decoded ahead in time: load it now
        LOG_ONCE("video: HD frame %d was not ready, loaded it at once (slow disk?)", n);
        if (!TexLoadPng(path.c_str(), s_out.px, s_out.w, s_out.h)) {
            s_out.frame = -1;
            LOG_ONCE("video: could not read %s", path.c_str());
            return nullptr;
        }
        s_out.frame = n;
        EnterCriticalSection(&s_lock);
        s_outFrame = n;
        LeaveCriticalSection(&s_lock);
    }
    w = s_out.w; h = s_out.h;
    return s_out.px.data();
}
