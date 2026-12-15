// texdump.exe - saves every texture page of the game to textures\dump\ without playing.
//
// Put it in the game folder (next to MICRO.EXE) or in its textures\ folder and double-click it.
// It reads the game's level files directly and writes each texture as textures\dump\<hash>.png,
// with exactly the name and pixels that mmv3's in-game dump (texture_dump = 1) gives it, so
// the files work as an HD texture pack once edited and put in textures\ (or textures\upscaled\).
//
// How the game makes its textures (MICRO.EXE, see docs/TECHNICAL.md "Offline texture dump"):
//   - Level files (LEVELS\<theme>\<theme>N.BIN, LEVELS\FRONT\FRONTEND.BIN and PRERACE.BIN,
//     LEVELS\cached.bin) are chunk files: 4-byte tag, 4-byte size, data. "PALE" is the palette
//     (256 x B,G,R,0) and every "PAGE" is a 256x256 8-bit texture page.
//   - dx_00443170 converts each page to ARGB1555 through a table built by FUN_00443370:
//     index 0 -> 0 (transparent), i -> 0x8000 | (R & 0xf8) << 7 | (G & 0xf8) << 2 | B >> 3,
//     writes it to one system-memory texture and Texture::Load()s it into the page's texture.
//   - mmv3 names a texture by FNV-1a 64 over width, height, bpp, R/G/B/A masks, colour key (-1)
//     and the pixel rows (TexHash in src/ddraw_impl.cpp); this tool repeats that.
// Car textures are not in the level files as the game draws them: before each race the game
// copies 128x128 pictures of the chosen cars from LEVELS\CARS.BIN into three shared pages, so
// their names depend on which cars are in the race. Those still come from the in-game dump.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <string>
#include <vector>
#include <set>
#include <filesystem>
#include <algorithm>
#include <system_error>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "third_party/stb_image_write.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace fs = std::filesystem;

#ifndef TEXDUMP_VERSION
#define TEXDUMP_VERSION "dev"
#endif

static bool ReadFile(const fs::path& p, std::vector<uint8_t>& out) {
    FILE* f = _wfopen(p.wstring().c_str(), L"rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0) { fclose(f); return false; }
    out.resize((size_t)n);
    bool ok = fread(out.data(), 1, (size_t)n, f) == (size_t)n;
    fclose(f);
    return ok;
}

static uint64_t Fnv(const void* p, size_t n, uint64_t h) {
    const uint8_t* b = (const uint8_t*)p;
    for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 0x100000001b3ull; }
    return h;
}

static uint64_t TexHash1555(const uint16_t* px) {
    int hdr[8] = { 256, 256, 16, 0x7c00, 0x03e0, 0x001f, 0x8000, -1 };
    uint64_t h = Fnv(hdr, sizeof(hdr), 0xcbf29ce484222325ull);
    h = Fnv(px, 256 * 256 * 2, h);
    return h ? h : 1;
}

static void WritePngFile(void* ctx, void* data, int size) { fwrite(data, 1, (size_t)size, (FILE*)ctx); }

struct Stats { int pages = 0, written = 0, existed = 0, same = 0, failed = 0; };

static std::set<uint64_t> s_seen;
static FILE* s_list = nullptr;

static void DumpPage(const uint8_t* page, const uint8_t* pal, const fs::path& dumpDir, const std::string& src, int index, Stats& st) {
    static uint16_t px[256 * 256];
    static uint8_t rgba[256 * 256 * 4];
    uint16_t lut[256];
    lut[0] = 0;
    for (int i = 1; i < 256; i++) {
        uint8_t b = pal[i * 4], g = pal[i * 4 + 1], r = pal[i * 4 + 2];
        lut[i] = (uint16_t)(0x8000 | ((r & 0xf8) << 7) | ((g & 0xf8) << 2) | (b >> 3));
    }
    for (int i = 0; i < 256 * 256; i++) px[i] = lut[page[i]];
    uint64_t h = TexHash1555(px);
    st.pages++;
    char name[32];
    snprintf(name, sizeof(name), "%016llx", (unsigned long long)h);
    if (s_list) fprintf(s_list, "%s.png  %s page %d\n", name, src.c_str(), index);
    if (!s_seen.insert(h).second) { st.same++; return; }
    fs::path out = dumpDir / (std::string(name) + ".png");
    std::error_code ec;
    if (fs::exists(out, ec)) { st.existed++; return; }
    // Same conversion as mmv3's SurfaceToRGBA: 5-bit channels rounded to 8 bits, alpha bit.
    for (int i = 0; i < 256 * 256; i++) {
        uint16_t v = px[i];
        uint32_t r = (((v >> 10) & 31) * 255 + 15) / 31, g = (((v >> 5) & 31) * 255 + 15) / 31, b = ((v & 31) * 255 + 15) / 31;
        rgba[i * 4] = (uint8_t)r; rgba[i * 4 + 1] = (uint8_t)g; rgba[i * 4 + 2] = (uint8_t)b;
        rgba[i * 4 + 3] = (v & 0x8000) ? 255 : 0;
    }
    FILE* f = _wfopen(out.wstring().c_str(), L"wb");
    if (!f) { printf("  could not write %s\n", out.string().c_str()); st.failed++; return; }
    stbi_write_png_to_func(WritePngFile, f, 256, 256, 4, rgba, 256 * 4);
    fclose(f);
    st.written++;
}

// One level file: the PALE chunk is the palette of every PAGE chunk in it.
static bool DumpLevelFile(const fs::path& file, const std::string& rel, const fs::path& dumpDir, Stats& st) {
    std::vector<uint8_t> d;
    if (!ReadFile(file, d)) { printf("  %-28s could not read\n", rel.c_str()); return false; }
    const uint8_t* pal = nullptr;
    std::vector<const uint8_t*> pages;
    size_t o = 0;
    while (o + 8 <= d.size()) {
        uint32_t tag; int32_t len;
        memcpy(&tag, &d[o], 4);
        memcpy(&len, &d[o + 4], 4);
        if (len < 0 || o + 8 + (size_t)len > d.size()) break;
        if (tag == 0x454c4150 && len >= 1024 && !pal) pal = &d[o + 8];     // "PALE"
        if (tag == 0x45474150 && len == 65536) pages.push_back(&d[o + 8]);  // "PAGE"
        o += 8 + (size_t)len;
    }
    if (pages.empty()) return true;
    if (!pal) { printf("  %-28s %d pages but no palette, skipped\n", rel.c_str(), (int)pages.size()); return false; }
    int before = st.written;
    for (size_t i = 0; i < pages.size(); i++) DumpPage(pages[i], pal, dumpDir, rel, (int)i, st);
    printf("  %-28s %2d pages, %2d new files\n", rel.c_str(), (int)pages.size(), st.written - before);
    return true;
}

static fs::path ExeDir() {
#ifdef _WIN32
    wchar_t buf[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (n && n < MAX_PATH) return fs::path(buf).parent_path();
#endif
    return fs::current_path();
}

static fs::path FindChild(const fs::path& dir, const char* name) {
    std::error_code ec;
    for (auto& e : fs::directory_iterator(dir, ec)) {
        if (_stricmp(e.path().filename().string().c_str(), name) == 0) return e.path();
    }
    return {};
}

static void Pause(bool pause) {
    if (!pause) return;
    printf("\nPress Enter to close.");
    fflush(stdout);
    getchar();
}

int main(int argc, char** argv) {
    bool pause = true;
    fs::path game;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--no-pause")) pause = false;
        else game = fs::u8path(argv[i]);
    }
    printf("MMV3 texture dump %s - saves every level texture to textures\\dump\\\n\n", TEXDUMP_VERSION);
    // The game folder is the one with LEVELS in it: given on the command line, or the exe's
    // folder, or its parent (when the exe is in textures\), or the current folder.
    std::vector<fs::path> tries;
    if (!game.empty()) tries.push_back(game);
    fs::path exe = ExeDir();
    tries.push_back(exe);
    tries.push_back(exe.parent_path());
    tries.push_back(fs::current_path());
    fs::path levels;
    for (auto& t : tries) {
        levels = FindChild(t, "LEVELS");
        if (!levels.empty()) { game = t; break; }
    }
    if (levels.empty()) {
        printf("Could not find the game's LEVELS folder. Put texdump.exe in the MMV3 game folder\n"
               "(next to MICRO.EXE) or in its textures folder, or drop the game folder onto it.\n");
        Pause(pause);
        return 1;
    }
    fs::path dumpDir = game / "textures" / "dump";
    std::error_code ec;
    fs::create_directories(dumpDir, ec);
    printf("Game:   %s\nOutput: %s\n\n", game.string().c_str(), dumpDir.string().c_str());

    // Every *.BIN under LEVELS except CARS.BIN (car pictures, see above). The game only opens
    // FRONTEND.BIN, not the FRONTEND.ENG/.FRA/... language copies, so those are not read.
    std::vector<std::pair<std::string, fs::path>> files;
    for (auto it = fs::recursive_directory_iterator(levels, ec); it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (ec) break;
        if (!it->is_regular_file(ec)) continue;
        std::string name = it->path().filename().string();
        std::string ext = it->path().extension().string();
        if (_stricmp(ext.c_str(), ".bin") != 0) continue;
        if (_stricmp(name.c_str(), "cars.bin") == 0) continue;
        std::string rel = fs::relative(it->path(), levels, ec).string();
        files.push_back({ rel, it->path() });
    }
    std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return _stricmp(a.first.c_str(), b.first.c_str()) < 0; });
    if (files.empty()) {
        printf("No level files (*.BIN) found in %s.\n", levels.string().c_str());
        Pause(pause);
        return 1;
    }

    fs::path listPath = game / "textures" / "dump-sources.txt";
    s_list = _wfopen(listPath.wstring().c_str(), L"w");
    if (s_list) fprintf(s_list, "Texture file -> level file and page it comes from (texdump %s)\n\n", TEXDUMP_VERSION);

    Stats st;
    for (auto& f : files) DumpLevelFile(f.second, f.first, dumpDir, st);
    if (s_list) fclose(s_list);

    printf("\n%d pages read: %d new textures written, %d were already in dump\\, %d repeats.\n",
           st.pages, st.written, st.existed, st.same);
    if (st.failed) printf("%d files could not be written.\n", st.failed);
    printf("The list of which level each texture comes from is in textures\\dump-sources.txt.\n"
           "Car textures are put together per race, so they still come from the in-game dump\n"
           "(F1 > Graphics > Dump textures).\n");
    Pause(pause);
    return st.failed ? 2 : 0;
}
