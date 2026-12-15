// upscale-videos.exe - AI-upscaled character videos for MMV3.
//
// The character portraits in Micro Machines V3 are Smacker videos (streams\<character>\*.smk), 96x128
// pixels, drawn about twice that size. This tool decodes every video that the game plays into a
// texture page (at most 256x256) with the game's own SMACKW32.DLL, frame by frame, upscales each
// frame with Real-ESRGAN (realesrgan-ncnn-vulkan, any Vulkan GPU, offline) and saves
//     <game>\videos\streams\<character>\<video>\00000.jpg, 00001.jpg, ...  and frames.txt
// MMV3 0.9.4 and later show those frames in place of the video's own while it plays (hd_videos = 1).
//
// It is a 32-bit program because SMACKW32.DLL is. Put it in the game folder or in its textures
// folder next to upscale.exe and the realesrgan folder (the texture upscaler download), and run it.
//
// upscale-videos.exe [streams folder] [--scale 2|3|4] [--model NAME] [--quality 1-100] [--gpu N]
//                    [--tile N] [--redo] [--yes]
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <conio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <math.h>
#include <string>
#include <vector>
#include <filesystem>
#include <algorithm>

#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#define STB_IMAGE_IMPLEMENTATION
#include "third_party/stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "third_party/stb_image_write.h"

#ifndef VIDEOS_VERSION
#define VIDEOS_VERSION "dev"
#endif

namespace fs = std::filesystem;

static const int kPad = 8;          // mirrored border added before upscaling, cropped after
static const int kGroupFrames = 600; // frames per Real-ESRGAN run

struct Options {
    fs::path streams;               // empty = <game>\streams
    int scale = 4;
    std::string model = "realesrgan-x4plus";
    int quality = 92;
    int gpu = -1, tile = 0;
    bool redo = false, yes = false;
};

static FILE* g_log = nullptr;
static void Log(const char* fmt, ...) {
    char b[2048];
    va_list a;
    va_start(a, fmt);
    vsnprintf(b, sizeof(b), fmt, a);
    va_end(a);
    if (g_log) { fprintf(g_log, "%s\n", b); fflush(g_log); }
}
static void Say(const char* fmt, ...) {
    char b[2048];
    va_list a;
    va_start(a, fmt);
    vsnprintf(b, sizeof(b), fmt, a);
    va_end(a);
    printf("%s\n", b);
    fflush(stdout);
    Log("%s", b);
}
static std::string U8(const fs::path& p) {
    return p.u8string();   // std::string in C++17
}
static void Pause(const Options& o) {
    if (o.yes) return;
    printf("\nPress any key to close.");
    fflush(stdout);
    _getch();
}

// ---------------------------------------------------------------------------------------- Smacker
// smackw32.dll exports by ordinal; the game uses the same ones (see the decompilation, FUN_0045ce60).
typedef void*(WINAPI* SmackOpen_t)(const char*, DWORD, DWORD);
typedef void(WINAPI* SmackToBuffer_t)(void*, DWORD, DWORD, DWORD, DWORD, void*, DWORD);
typedef DWORD(WINAPI* Smack1_t)(void*);
static SmackOpen_t SmackOpen;
static SmackToBuffer_t SmackToBuffer;
static Smack1_t SmackDoFrame, SmackNextFrame, SmackClose;
// The Smack structure: Version, Width, Height, Frames at 0..0xC, NewPalette at 0x68, Palette (256 x
// RGB, 0-255) at 0x6C, FrameNum at 0x374.
static int SmkW(void* s) { return (int)((DWORD*)s)[1]; }
static int SmkH(void* s) { return (int)((DWORD*)s)[2]; }
static int SmkFrames(void* s) { return (int)((DWORD*)s)[3]; }
static const uint8_t* SmkPalette(void* s) { return (const uint8_t*)s + 0x6c; }
static int SmkFrameNum(void* s) { return (int)*(DWORD*)((uint8_t*)s + 0x374); }

static bool LoadSmacker(const fs::path& gameDir) {
    SetDllDirectoryW(gameDir.wstring().c_str());
    HMODULE m = LoadLibraryW((gameDir / L"SMACKW32.DLL").wstring().c_str());
    if (!m) { Log("LoadLibrary SMACKW32.DLL failed (error %lu)", GetLastError()); return false; }
    SmackOpen = (SmackOpen_t)GetProcAddress(m, MAKEINTRESOURCEA(14));
    SmackClose = (Smack1_t)GetProcAddress(m, MAKEINTRESOURCEA(18));
    SmackDoFrame = (Smack1_t)GetProcAddress(m, MAKEINTRESOURCEA(19));
    SmackNextFrame = (Smack1_t)GetProcAddress(m, MAKEINTRESOURCEA(21));
    SmackToBuffer = (SmackToBuffer_t)GetProcAddress(m, MAKEINTRESOURCEA(23));
    return SmackOpen && SmackClose && SmackDoFrame && SmackNextFrame && SmackToBuffer;
}

// Windows paths for Smacker (ANSI): the short name when the path has characters outside the code page.
static std::string AnsiPath(const fs::path& p) {
    std::wstring w = p.wstring();
    BOOL bad = FALSE;
    char b[MAX_PATH * 2];
    int n = WideCharToMultiByte(CP_ACP, 0, w.c_str(), -1, b, sizeof(b), nullptr, &bad);
    if (n > 0 && !bad) return b;
    wchar_t s[MAX_PATH * 2];
    if (GetShortPathNameW(w.c_str(), s, MAX_PATH * 2)) {
        n = WideCharToMultiByte(CP_ACP, 0, s, -1, b, sizeof(b), nullptr, nullptr);
        if (n > 0) return b;
    }
    return std::string();
}

// ------------------------------------------------------------------------------------- image files
static void AppendBytes(void* ctx, void* data, int size) {
    auto* v = (std::vector<uint8_t>*)ctx;
    v->insert(v->end(), (uint8_t*)data, (uint8_t*)data + size);
}
static bool WriteAll(const fs::path& p, const std::vector<uint8_t>& d) {
    FILE* f = _wfopen(p.wstring().c_str(), L"wb");
    if (!f) return false;
    bool ok = fwrite(d.data(), 1, d.size(), f) == d.size();
    return fclose(f) == 0 && ok;
}
static bool ReadAll(const fs::path& p, std::vector<uint8_t>& d) {
    FILE* f = _wfopen(p.wstring().c_str(), L"rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    d.resize(n > 0 ? (size_t)n : 0);
    bool ok = n > 0 && fread(d.data(), 1, d.size(), f) == d.size();
    fclose(f);
    return ok;
}
static bool SavePngRGB(const fs::path& p, const uint8_t* rgb, int w, int h) {
    std::vector<uint8_t> d;
    return stbi_write_png_to_func(AppendBytes, &d, w, h, 3, rgb, w * 3) && WriteAll(p, d);
}
static bool SaveJpgRGB(const fs::path& p, const uint8_t* rgb, int w, int h, int q) {
    std::vector<uint8_t> d;
    return stbi_write_jpg_to_func(AppendBytes, &d, w, h, 3, rgb, q) && WriteAll(p, d);
}

// Area (box) resampling for 4x -> 2x/3x: each output pixel averages the input pixels it covers.
static std::vector<uint8_t> Downscale(const uint8_t* s, int sw, int sh, int w, int h) {
    std::vector<uint8_t> o((size_t)w * h * 3);
    for (int y = 0; y < h; y++) {
        double y0 = (double)y * sh / h, y1 = (double)(y + 1) * sh / h;
        for (int x = 0; x < w; x++) {
            double x0 = (double)x * sw / w, x1 = (double)(x + 1) * sw / w;
            double acc[3] = {0, 0, 0}, wt = 0;
            for (int yy = (int)y0; yy < (int)ceil(y1) && yy < sh; yy++) {
                double fy = std::min(y1, yy + 1.0) - std::max(y0, (double)yy);
                for (int xx = (int)x0; xx < (int)ceil(x1) && xx < sw; xx++) {
                    double f = fy * (std::min(x1, xx + 1.0) - std::max(x0, (double)xx));
                    const uint8_t* p = s + ((size_t)yy * sw + xx) * 3;
                    for (int c = 0; c < 3; c++) acc[c] += p[c] * f;
                    wt += f;
                }
            }
            for (int c = 0; c < 3; c++) o[((size_t)y * w + x) * 3 + c] = (uint8_t)std::min(255.0, acc[c] / wt + 0.5);
        }
    }
    return o;
}

// --------------------------------------------------------------------------------- Real-ESRGAN run
static std::wstring Quote(const fs::path& p) { return L"\"" + p.wstring() + L"\""; }

static int RunEsrgan(const fs::path& exe, const fs::path& in, const fs::path& out, const Options& o, int aiScale,
                     const fs::path& logPath) {
    std::wstring cmd = Quote(exe) + L" -i " + Quote(in) + L" -o " + Quote(out) + L" -n " +
                       fs::path(o.model).wstring() + L" -s " + std::to_wstring(aiScale) + L" -f png";
    if (o.gpu >= 0) cmd += L" -g " + std::to_wstring(o.gpu);
    if (o.tile > 0) cmd += L" -t " + std::to_wstring(o.tile);
    SECURITY_ATTRIBUTES sa = {sizeof(sa), nullptr, TRUE};
    HANDLE logh = CreateFileW(logPath.wstring().c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (logh == INVALID_HANDLE_VALUE)
        logh = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = logh;
    si.hStdError = logh;
    PROCESS_INFORMATION pi = {};
    std::wstring dir = exe.parent_path().wstring();   // it finds models\ relative to here
    if (g_log) fflush(g_log);
    BOOL ok = CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi);
    DWORD err = GetLastError();
    if (logh != INVALID_HANDLE_VALUE) CloseHandle(logh);
    if (!ok) { Log("could not start Real-ESRGAN (error %lu)", err); return -1; }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (int)code;
}

// ---------------------------------------------------------------------------------------- the work
struct Video {
    fs::path file, outDir;
    std::string rel;        // streams\spi\3a1
    int w = 0, h = 0, frames = 0;
};

static int ReadDoneFrames(const fs::path& dir, int scale) {
    std::vector<uint8_t> d;
    if (!ReadAll(dir / L"frames.txt", d)) return -1;
    d.push_back(0);
    int frames = -1, sc = 0;
    for (char* line = strtok((char*)d.data(), "\r\n"); line; line = strtok(nullptr, "\r\n")) {
        sscanf(line, "frames = %d", &frames);
        sscanf(line, "scale = %d", &sc);
    }
    return sc == scale ? frames : -1;
}

// Decodes every frame of v into work\in\<id>_<frame>.png (with a mirrored border). Returns frames written.
static int Extract(const Video& v, int id, const fs::path& inDir) {
    std::string path = AnsiPath(v.file);
    void* smk = path.empty() ? nullptr : SmackOpen(path.c_str(), 0, 0);
    if (!smk) { Say("  could not open %s", v.rel.c_str()); return 0; }
    const int w = SmkW(smk), h = SmkH(smk), n = SmkFrames(smk);
    std::vector<uint8_t> buf((size_t)w * h), rgb((size_t)(w + 2 * kPad) * (h + 2 * kPad) * 3);
    SmackToBuffer(smk, 0, 0, w, h, buf.data(), 0);
    auto refl = [](int i, int m) { if (i < 0) i = -i - 1; if (i >= m) i = 2 * m - i - 1; return std::max(0, std::min(m - 1, i)); };
    int done = 0;
    for (int f = 0; f < n; f++) {
        SmackDoFrame(smk);
        if (SmkFrameNum(smk) != f) Log("  %s: frame number %d where %d was expected", v.rel.c_str(), SmkFrameNum(smk), f);
        const uint8_t* pal = SmkPalette(smk);
        const int pw = w + 2 * kPad, ph = h + 2 * kPad;
        for (int y = 0; y < ph; y++) {
            const uint8_t* row = buf.data() + (size_t)refl(y - kPad, h) * w;
            for (int x = 0; x < pw; x++) {
                const uint8_t* c = pal + row[refl(x - kPad, w)] * 3;
                uint8_t* o = rgb.data() + ((size_t)y * pw + x) * 3;
                o[0] = c[0]; o[1] = c[1]; o[2] = c[2];
            }
        }
        wchar_t name[64];
        swprintf(name, 64, L"%04d_%05d.png", id, f);
        if (!SavePngRGB(inDir / name, rgb.data(), pw, ph)) { Say("  could not write %s", U8(inDir / name).c_str()); break; }
        done++;
        if (f + 1 < n) SmackNextFrame(smk);
    }
    SmackClose(smk);
    return done;
}

// Crops, scales and saves the upscaled frames of v. Returns frames saved.
static int Finish(const Video& v, int id, int count, const fs::path& outWork, const Options& o, int aiScale) {
    std::error_code ec;
    fs::create_directories(v.outDir, ec);
    int saved = 0;
    for (int f = 0; f < count; f++) {
        wchar_t name[64];
        swprintf(name, 64, L"%04d_%05d.png", id, f);
        std::vector<uint8_t> file;
        int iw = 0, ih = 0, comp = 0;
        uint8_t* px = ReadAll(outWork / name, file) ? stbi_load_from_memory(file.data(), (int)file.size(), &iw, &ih, &comp, 3) : nullptr;
        if (!px) { Log("  %s: frame %d missing from the Real-ESRGAN output", v.rel.c_str(), f); break; }
        const int cw = v.w * aiScale, ch = v.h * aiScale, off = kPad * aiScale;
        if (iw < cw + 2 * off || ih < ch + 2 * off) { stbi_image_free(px); Log("  %s: frame %d has the wrong size", v.rel.c_str(), f); break; }
        std::vector<uint8_t> crop((size_t)cw * ch * 3);
        for (int y = 0; y < ch; y++) memcpy(&crop[(size_t)y * cw * 3], px + ((size_t)(y + off) * iw + off) * 3, (size_t)cw * 3);
        stbi_image_free(px);
        int ow = v.w * o.scale, oh = v.h * o.scale;
        if (ow != cw) crop = Downscale(crop.data(), cw, ch, ow, oh);
        wchar_t out[32];
        swprintf(out, 32, L"%05d.jpg", f);
        if (!SaveJpgRGB(v.outDir / out, crop.data(), ow, oh, o.quality)) { Say("  could not write %s", U8(v.outDir / out).c_str()); break; }
        saved++;
    }
    if (saved > 0) {
        char t[256];
        int n = snprintf(t, sizeof(t), "; made by upscale-videos.exe %s\nframes = %d\nwidth = %d\nheight = %d\nscale = %d\nmodel = %s\n",
                         VIDEOS_VERSION, saved, v.w * o.scale, v.h * o.scale, o.scale, o.model.c_str());
        WriteAll(v.outDir / L"frames.txt", std::vector<uint8_t>(t, t + n));
    }
    return saved;
}

static bool IsDir(const fs::path& p) { std::error_code ec; return fs::is_directory(p, ec); }
static bool IsFile(const fs::path& p) { std::error_code ec; return fs::is_regular_file(p, ec); }

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    Options o;
    for (int i = 1; i < argc; i++) {
        std::wstring a = argv[i];
        auto next = [&](int& v) { if (i + 1 < argc) v = _wtoi(argv[++i]); };
        if (a == L"--scale") next(o.scale);
        else if (a == L"--quality") next(o.quality);
        else if (a == L"--gpu") next(o.gpu);
        else if (a == L"--tile") next(o.tile);
        else if (a == L"--model" && i + 1 < argc) o.model = U8(fs::path(argv[++i]));
        else if (a == L"--redo") o.redo = true;
        else if (a == L"--yes") o.yes = true;
        else o.streams = a;
    }
    if (o.scale < 2 || o.scale > 4) o.scale = 4;
    o.quality = std::max(50, std::min(100, o.quality));

    wchar_t exeBuf[MAX_PATH * 2];
    GetModuleFileNameW(nullptr, exeBuf, MAX_PATH * 2);
    fs::path exeDir = fs::path(exeBuf).parent_path();
    g_log = _wfopen((exeDir / L"upscale-videos-log.txt").wstring().c_str(), L"w");
    Say("MMV3 video upscaler %s", VIDEOS_VERSION);
    Say("Upscales the character videos with AI, for MMV3 0.9.4 or later.\n");

    // The game folder: this folder or the one above it (from textures\), with SMACKW32.DLL in it.
    fs::path gameDir;
    for (fs::path d : {exeDir, exeDir.parent_path()})
        if (IsFile(d / L"SMACKW32.DLL")) { gameDir = d; break; }
    if (gameDir.empty()) {
        Say("SMACKW32.DLL was not found here or in the folder above.");
        Say("Put upscale-videos.exe in the game folder (or its textures folder) and run it again.");
        Pause(o);
        return 1;
    }
    if (!LoadSmacker(gameDir)) {
        Say("Could not load %s (see upscale-videos-log.txt).", U8(gameDir / L"SMACKW32.DLL").c_str());
        Pause(o);
        return 1;
    }
    fs::path streams = o.streams.empty() ? gameDir / L"streams" : o.streams;
    if (!IsDir(streams)) {
        Say("No streams folder at %s.", U8(streams).c_str());
        Say("Copy the STREAMS folder from the game CD into the game folder, or give its path:");
        Say("  upscale-videos.exe D:\\STREAMS");
        Pause(o);
        return 1;
    }
    fs::path esrgan;
    for (fs::path d : {exeDir, gameDir / L"textures", gameDir})
        if (IsFile(d / L"realesrgan" / L"realesrgan-ncnn-vulkan.exe")) { esrgan = d / L"realesrgan" / L"realesrgan-ncnn-vulkan.exe"; break; }
    if (esrgan.empty()) {
        Say("The realesrgan folder was not found. Unzip the whole texture upscaler download into the");
        Say("game's textures folder, with upscale-videos.exe next to the realesrgan folder.");
        Pause(o);
        return 1;
    }
    // The x4plus models only do 4x; their result is scaled down for 2x and 3x.
    const bool anyScale = o.model.rfind("realesr-animevideov3", 0) == 0;
    const std::string modelFile = anyScale ? o.model + "-x" + std::to_string(o.scale) : o.model;
    if (!IsFile(esrgan.parent_path() / L"models" / (fs::path(modelFile).wstring() + L".bin"))) {
        Say("Model file missing: realesrgan\\models\\%s.bin", modelFile.c_str());
        Pause(o);
        return 1;
    }
    const int aiScale = anyScale ? o.scale : 4;

    // Every video the game can play into a texture page (at most 256x256, more than one frame).
    std::vector<Video> todo;
    int skipped = 0, total = 0;
    long long frames = 0;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(streams, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file()) continue;
        std::wstring ext = it->path().extension().wstring();
        std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
        if (ext != L".smk") continue;
        std::string path = AnsiPath(it->path());
        void* smk = path.empty() ? nullptr : SmackOpen(path.c_str(), 0, 0);
        if (!smk) { Log("could not open %s", U8(it->path()).c_str()); continue; }
        Video v;
        v.file = it->path();
        v.w = SmkW(smk); v.h = SmkH(smk); v.frames = SmkFrames(smk);
        SmackClose(smk);
        fs::path rel = fs::path(L"streams") / fs::relative(it->path(), streams, ec);
        rel.replace_extension();
        v.rel = U8(rel);
        v.outDir = gameDir / L"videos" / rel;
        if (v.w > 256 || v.h > 256 || v.frames < 2) { Log("not a portrait video: %s (%dx%d, %d frames)", v.rel.c_str(), v.w, v.h, v.frames); continue; }
        total++;
        if (!o.redo && ReadDoneFrames(v.outDir, o.scale) == v.frames) { skipped++; continue; }
        frames += v.frames;
        todo.push_back(v);
    }
    std::sort(todo.begin(), todo.end(), [](const Video& a, const Video& b) { return a.rel < b.rel; });
    Say("Game folder:  %s", U8(gameDir).c_str());
    Say("Videos:       %s", U8(streams).c_str());
    Say("Saving to:    %s", U8(gameDir / L"videos").c_str());
    Say("Scale %dx, model %s, JPEG quality %d", o.scale, o.model.c_str(), o.quality);
    Say("%d character videos, %d done already, %d to do (%lld frames).", total, skipped, (int)todo.size(), frames);
    if (todo.empty()) {
        Say(total ? "Nothing to do. (--redo makes them again.)" : "No character videos found in that folder.");
        Pause(o);
        return 0;
    }
    if (!o.yes) {
        printf("\nPress Enter to start, Esc to quit. ");
        fflush(stdout);
        for (;;) { int c = _getch(); if (c == 27) return 0; if (c == 13) break; }
        printf("\n\n");
    }

    fs::path work = exeDir / L"upscale-videos-work", inDir = work / L"in", outWork = work / L"out";
    const fs::path esrganLog = exeDir / L"upscale-videos-log.txt";
    DWORD start = GetTickCount();
    long long doneFrames = 0;
    int doneVideos = 0, failed = 0;
    for (size_t g = 0; g < todo.size();) {
        // A group of videos with about kGroupFrames frames, for one Real-ESRGAN run.
        size_t end = g;
        int groupFrames = 0;
        while (end < todo.size() && (end == g || groupFrames + todo[end].frames <= kGroupFrames)) groupFrames += todo[end++].frames;
        fs::remove_all(work, ec);
        fs::create_directories(inDir, ec);
        fs::create_directories(outWork, ec);
        std::vector<int> got(end - g);
        for (size_t i = g; i < end; i++) got[i - g] = Extract(todo[i], (int)i, inDir);
        int code = RunEsrgan(esrgan, inDir, outWork, o, aiScale, esrganLog);
        if (code != 0) Log("Real-ESRGAN exit code %d", code);
        for (size_t i = g; i < end; i++) {
            int saved = got[i - g] ? Finish(todo[i], (int)i, got[i - g], outWork, o, aiScale) : 0;
            if (saved == todo[i].frames) doneVideos++;
            else { failed++; Say("  %s: %d of %d frames", todo[i].rel.c_str(), saved, todo[i].frames); }
            doneFrames += todo[i].frames;
        }
        if (doneVideos == 0 && g == 0 && failed > 0) {
            Say("\nReal-ESRGAN did not produce any images. Update the graphics driver (Vulkan support comes");
            Say("with it); details are in upscale-videos-log.txt. If the GPU ran out of memory, try --tile 100.");
            fs::remove_all(work, ec);
            Pause(o);
            return 1;
        }
        g = end;
        double secs = (GetTickCount() - start) / 1000.0;
        double left = secs / doneFrames * (frames - doneFrames);
        Say("%d / %d videos, %lld / %lld frames, about %d min left", doneVideos + failed, (int)todo.size(), doneFrames,
            frames, (int)(left / 60 + 0.5));
    }
    fs::remove_all(work, ec);
    Say("\nDone: %d videos upscaled%s in %d min.", doneVideos, failed ? ", some failed (see above)" : "",
        (int)((GetTickCount() - start) / 60000.0 + 0.5));
    Say("Start the game with HD TEXTURE PACKS on (F1 > GRAPHICS) and hd_videos = 1 in mmv3.ini.");
    Pause(o);
    return failed ? 2 : 0;
}
