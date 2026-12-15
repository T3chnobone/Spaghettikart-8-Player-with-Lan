// HD texture packs and texture dumping.
//
// Every texture the game uploads is identified by a 64-bit hash of its pixels (see TexHash in
// ddraw_impl.cpp). With texture_dump = 1 each texture is written once as textures\dump\<hash>.png.
// With hd_textures = 1 a file textures\<hash>.png (in any subfolder of textures\ except dump\, any
// size, RGBA) replaces the texture with that hash. The same names are used for both, so a dumped
// file can be edited or upscaled and copied into textures\ as it is.
// textures\upscaled\ is where upscale.exe (tools/upscale) writes its AI-upscaled copies of dump\,
// one subfolder per scale (upscaled\2x, 3x, 4x; 1.0 of the tool wrote straight into upscaled\).
// When a texture is in several scale folders the largest scale wins, or the one chosen with
// upscaled_scale. upscaled\ is read first, so a hand-made file elsewhere in textures\ wins over it.
#include "common.h"
#include "texpack.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <vector>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <list>
#include <algorithm>

#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_THREAD_LOCALS
#define STB_IMAGE_IMPLEMENTATION
#define STBI_FAILURE_USERMSG
#include "third_party/stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "third_party/stb_image_write.h"

namespace {

bool s_scanned = false;
std::unordered_map<uint64_t, std::string> s_files;   // hash -> replacement file
unsigned s_upscaledCount = 0;                         // how many of them came from textures\upscaled

struct Decoded { uint64_t hash; int w, h; std::vector<uint32_t> px; };
std::list<Decoded> s_cache;                           // most recently used first
size_t s_cacheBytes = 0;
std::unordered_set<uint64_t> s_failed;               // files that could not be decoded

// Dump worker: PNG encoding runs on its own thread so the game does not stall while loading.
struct DumpJob { uint64_t hash; int w, h; std::vector<uint32_t> px; };
CRITICAL_SECTION s_lock;
HANDLE s_event = nullptr, s_thread = nullptr;
std::vector<DumpJob> s_jobs;
std::unordered_set<uint64_t> s_dumped;
long s_dumpCount = 0;

bool ParseHash(const char* name, uint64_t& h) {
    h = 0;
    for (int i = 0; i < 16; i++) {
        char c = name[i];
        int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (v < 0) return false;
        h = (h << 4) | (uint64_t)v;
    }
    char c = name[16];
    return c == '.' || c == '_' || c == '-' || c == ' ';
}

// "2x", "3x", "4x", "8x"...: a scale folder written by upscale.exe. Returns the scale, or 0.
int ScaleFolder(const char* name) {
    int n = 0, i = 0;
    while (name[i] >= '0' && name[i] <= '9' && i < 3) n = n * 10 + (name[i++] - '0');
    return i > 0 && (name[i] == 'x' || name[i] == 'X') && name[i + 1] == 0 ? n : 0;
}

// skipTop: 0 = textures\ (leave out dump\ and upscaled\), 1 = upscaled\ (leave out the scale
// folders, which are scanned on their own), -1 = nothing to leave out.
void Scan(const std::string& dir, int depth, int skipTop = -1) {
    WIN32_FIND_DATAA fd;
    HANDLE f = FindFirstFileA((dir + "*").c_str(), &fd);
    if (f == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.cFileName[0] == '.') continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            // dump\ holds the originals; upscaled\ is scanned on its own first (see TexPackScan).
            if (skipTop == 0 && (_stricmp(fd.cFileName, "dump") == 0 || _stricmp(fd.cFileName, "upscaled") == 0)) continue;
            if (skipTop == 1 && ScaleFolder(fd.cFileName)) continue;
            if (depth < 6) Scan(dir + fd.cFileName + "\\", depth + 1);
            continue;
        }
        size_t n = strlen(fd.cFileName);
        if (n < 20 || _stricmp(fd.cFileName + n - 4, ".png") != 0) continue;
        uint64_t h;
        if (ParseHash(fd.cFileName, h)) s_files[h] = dir + fd.cFileName;
    } while (FindNextFileA(f, &fd));
    FindClose(f);
}

void WritePngFile(void* ctx, void* data, int size) { fwrite(data, 1, (size_t)size, (FILE*)ctx); }

DWORD WINAPI DumpThread(LPVOID) {
    std::string dir = ModulePath("textures\\dump\\");
    for (;;) {
        WaitForSingleObject(s_event, INFINITE);
        for (;;) {
            DumpJob job;
            EnterCriticalSection(&s_lock);
            bool have = !s_jobs.empty();
            if (have) { job = std::move(s_jobs.back()); s_jobs.pop_back(); }
            LeaveCriticalSection(&s_lock);
            if (!have) break;
            char name[32];
            snprintf(name, sizeof(name), "%016llx.png", (unsigned long long)job.hash);
            std::string path = dir + name;
            if (GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES) continue;
            FILE* f = fopen(path.c_str(), "wb");
            if (!f) { LOG_ONCE("texture dump: could not write %s", path.c_str()); continue; }
            stbi_write_png_to_func(WritePngFile, f, job.w, job.h, 4, job.px.data(), job.w * 4);
            fclose(f);
            long n = InterlockedIncrement(&s_dumpCount);
            if (n <= 3 || n % 25 == 0) Log("texture dump: %ld textures written to %s", n, dir.c_str());
        }
    }
    return 0;
}

} // namespace

void TexPackScan() {
    s_files.clear();
    s_failed.clear();
    s_cache.clear();
    s_cacheBytes = 0;
    // AI-upscaled copies of the dump (upscale.exe). Later scans replace earlier ones, so the order is
    // lowest priority first: loose files in upscaled\ (tool 1.0), then the scale folders from small
    // to large, and the folder picked with upscaled_scale last.
    std::string up = ModulePath("textures\\upscaled\\");
    Scan(up, 1, 1);
    std::vector<std::pair<int, std::string>> scales;
    WIN32_FIND_DATAA fd;
    HANDLE f = FindFirstFileA((up + "*").c_str(), &fd);
    if (f != INVALID_HANDLE_VALUE) {
        do {
            int s = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? ScaleFolder(fd.cFileName) : 0;
            if (s) scales.push_back({s == g_cfg.upscaled_scale ? 1000 : s, fd.cFileName});
        } while (FindNextFileA(f, &fd));
        FindClose(f);
    }
    std::sort(scales.begin(), scales.end());
    std::string used;
    for (auto& s : scales) {
        Scan(up + s.second + "\\", 2);
        used += (used.empty() ? "" : ", ") + s.second;
    }
    s_upscaledCount = (unsigned)s_files.size();
    Scan(ModulePath("textures\\"), 0, 0);            // hand-made files override them
    s_scanned = true;
    Log("hd textures: %u replacement files in %s (%u from upscaled\\%s%s%s)", (unsigned)s_files.size(),
        ModulePath("textures\\").c_str(), s_upscaledCount, used.empty() ? "" : ", scale folders ", used.c_str(),
        scales.empty() ? "" : scales.back().first == 1000 ? " - upscaled_scale wins" : " - largest wins");
}

bool TexPackHas(uint64_t hash) {
    if (!s_scanned) TexPackScan();
    return s_files.count(hash) != 0 && !s_failed.count(hash);
}

const uint32_t* TexPackGet(uint64_t hash, int& w, int& h) {
    if (!TexPackHas(hash)) return nullptr;
    for (auto it = s_cache.begin(); it != s_cache.end(); ++it) {
        if (it->hash != hash) continue;
        if (it != s_cache.begin()) s_cache.splice(s_cache.begin(), s_cache, it);
        w = s_cache.front().w; h = s_cache.front().h;
        return s_cache.front().px.data();
    }
    const std::string& path = s_files[hash];
    FILE* f = fopen(path.c_str(), "rb");
    std::vector<uint8_t> file;
    if (f) {
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (n > 0 && n < 256 * 1024 * 1024) { file.resize((size_t)n); if (fread(file.data(), 1, (size_t)n, f) != (size_t)n) file.clear(); }
        fclose(f);
    }
    int iw = 0, ih = 0, comp = 0;
    uint8_t* px = file.empty() ? nullptr : stbi_load_from_memory(file.data(), (int)file.size(), &iw, &ih, &comp, 4);
    if (!px || iw <= 0 || ih <= 0 || iw > 8192 || ih > 8192) {
        Log("hd textures: could not load %s (%s)", path.c_str(), px ? "too large" : stbi_failure_reason());
        if (px) stbi_image_free(px);
        s_failed.insert(hash);
        return nullptr;
    }
    Decoded d;
    d.hash = hash; d.w = iw; d.h = ih;
    d.px.resize((size_t)iw * ih);
    memcpy(d.px.data(), px, d.px.size() * 4);
    stbi_image_free(px);
    TexBleedTransparent(d.px.data(), iw, ih);
    size_t bytes = d.px.size() * 4;
    size_t budget = (size_t)g_cfg.hd_cache_mb * 1024 * 1024;
    while (!s_cache.empty() && s_cacheBytes + bytes > budget) {
        s_cacheBytes -= s_cache.back().px.size() * 4;
        s_cache.pop_back();
    }
    s_cache.push_front(std::move(d));
    s_cacheBytes += bytes;
    static int logged = 0;
    if (logged++ < 20) Log("hd textures: %016llx -> %s (%dx%d)", (unsigned long long)hash, path.c_str(), iw, ih);
    w = iw; h = ih;
    return s_cache.front().px.data();
}

void TexPackDump(uint64_t hash, const uint32_t* rgba, int w, int h) {
    if (s_dumped.count(hash)) return;
    s_dumped.insert(hash);
    if (!s_thread) {
        CreateDirectoryA(ModulePath("textures\\").c_str(), nullptr);
        CreateDirectoryA(ModulePath("textures\\dump\\").c_str(), nullptr);
        InitializeCriticalSection(&s_lock);
        s_event = CreateEventA(nullptr, FALSE, FALSE, nullptr);
        s_thread = CreateThread(nullptr, 0, DumpThread, nullptr, 0, nullptr);
        if (!s_thread) { Log("texture dump: could not start the writer thread"); return; }
        Log("texture dump: writing textures to %s", ModulePath("textures\\dump\\").c_str());
    }
    DumpJob job;
    job.hash = hash; job.w = w; job.h = h;
    job.px.assign(rgba, rgba + (size_t)w * h);
    EnterCriticalSection(&s_lock);
    s_jobs.push_back(std::move(job));
    LeaveCriticalSection(&s_lock);
    SetEvent(s_event);
}

// Texels with alpha 0 are invisible, but bilinear filtering and mipmaps still mix their colour
// into the visible edge (usually a dark fringe). Give them the colour of their visible neighbours.
void TexBleedTransparent(uint32_t* px, int w, int h) {
    size_t n = (size_t)w * h;
    bool any = false, anyOpaque = false;
    for (size_t i = 0; i < n; i++) { if ((px[i] >> 24) == 0) any = true; else anyOpaque = true; }
    if (!any || !anyOpaque) return;
    std::vector<uint8_t> done(n);
    for (size_t i = 0; i < n; i++) done[i] = (px[i] >> 24) != 0;
    std::vector<uint32_t> next;
    int passes = (w > h ? w : h) / 64 + 2;   // enough for the first mip levels
    if (passes > 24) passes = 24;
    for (int pass = 0; pass < passes; pass++) {
        bool changed = false;
        next.assign(px, px + n);
        std::vector<uint8_t> nd = done;
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                size_t i = (size_t)y * w + x;
                if (done[i]) continue;
                unsigned r = 0, g = 0, b = 0, c = 0;
                for (int dy = -1; dy <= 1; dy++)
                    for (int dx = -1; dx <= 1; dx++) {
                        int xx = (x + dx + w) % w, yy = (y + dy + h) % h;   // textures repeat
                        size_t j = (size_t)yy * w + xx;
                        if (!done[j]) continue;
                        r += px[j] & 255; g += (px[j] >> 8) & 255; b += (px[j] >> 16) & 255; c++;
                    }
                if (!c) continue;
                next[i] = (r / c) | ((g / c) << 8) | ((b / c) << 16);   // alpha stays 0
                nd[i] = 1;
                changed = true;
            }
        }
        memcpy(px, next.data(), n * 4);
        done.swap(nd);
        if (!changed) break;
    }
}

bool TexLoadPng(const char* path, std::vector<uint32_t>& px, int& w, int& h) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    std::vector<uint8_t> file;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n > 0 && n < 64 * 1024 * 1024) { file.resize((size_t)n); if (fread(file.data(), 1, (size_t)n, f) != (size_t)n) file.clear(); }
    fclose(f);
    int comp = 0;
    uint8_t* p = file.empty() ? nullptr : stbi_load_from_memory(file.data(), (int)file.size(), &w, &h, &comp, 4);
    if (!p) return false;
    px.resize((size_t)w * h);
    memcpy(px.data(), p, px.size() * 4);
    stbi_image_free(p);
    return true;
}
