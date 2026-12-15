// upscale.exe - AI texture upscaler (Real-ESRGAN), made for MMV3 but usable with any game.
//
// Double-click it: a small menu shows the input folder, output folder, scale (2x, 3x, 4x) and model,
// and Enter starts. Every image in the input folder (and its subfolders) that has no copy in the
// output folder yet is upscaled with realesrgan-ncnn-vulkan (any Vulkan GPU, offline) and saved
// under the same relative path and name. A folder can also be dropped onto the exe.
// In an MMV3 textures folder the defaults are dump\ -> upscaled\, which MMV3 0.7.3 loads.
//
// Reads PNG, JPG, TGA, BMP and DDS (BC1/BC2/BC3 and uncompressed). Output keeps the input format,
// except DDS, which is written as PNG.
//
// Real-ESRGAN on its own scales the alpha channel with plain bicubic filtering and lets the colour
// of invisible texels bleed into edges, so each texture is prepared first:
//   - the colour of fully transparent texels is filled in from their visible neighbours,
//   - the image is padded by wrapping around (game textures tile), so edges match when repeated,
//   - the alpha channel is upscaled by the AI as a separate grey image, and cut back to hard
//     0/255 edges when the original only had on/off transparency.
// Models that only do 4x (realesrgan-x4plus and -anime) are run at 4x and scaled down with an
// area filter for 2x and 3x.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <math.h>
#include <string>
#include <vector>
#include <fstream>
#include <filesystem>
#include <algorithm>
#include <chrono>
#include <thread>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <conio.h>
#include <shellapi.h>
#include <shobjidl.h>
#else
#include <unistd.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <signal.h>
#endif

#define STBI_NO_STDIO
#define STBI_NO_PSD
#define STBI_NO_HDR
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STB_IMAGE_IMPLEMENTATION
#include "third_party/stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "third_party/stb_image_write.h"

#ifndef UPSCALE_VERSION
#define UPSCALE_VERSION "dev"
#endif

namespace fs = std::filesystem;

static const int kPad = 8;          // wrap-around border added before upscaling, cropped after
static const int kChunk = 32;       // textures per Real-ESRGAN run (progress is kept between runs)

struct Config {
    std::string input, output;      // UTF-8 paths; empty = choose
    bool outputAuto = true;         // output follows the input folder
    std::string model = "realesrgan-x4plus";
    int scale = 4;                  // what the user gets: 2, 3 or 4
    int aiScale = 4;                // what Real-ESRGAN is asked for
    int gpu = -1;                   // -1 = let Real-ESRGAN pick
    int tile = 0;                   // 0 = auto
    int threads = 0;                // 0 = default
    bool tta = false;
    bool wrap = true;               // wrap-around padding (seamless tiling)
    bool cells = true;              // split texture atlases into their cells before upscaling
    bool redo = false;              // replace outputs that exist (asked each run; --redo on the command line)
    bool pngOnly = false;           // write everything as PNG
    bool pause = true;
    bool menu = true;
};

static FILE* g_log = nullptr;

static void Log(const char* fmt, ...) {
    if (!g_log) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
}

static std::string U8(const fs::path& p) {
    auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

static fs::path FromU8(const std::string& s) {
    return fs::u8path(s);
}

static std::string Lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)tolower(c); });
    return s;
}

// ---------------------------------------------------------------------------------------------- files

static bool ReadFile(const fs::path& p, std::vector<uint8_t>& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    f.seekg(0, std::ios::end);
    std::streamoff n = f.tellg();
    if (n <= 0 || n > 1024ll * 1024 * 1024) return false;
    f.seekg(0, std::ios::beg);
    out.resize((size_t)n);
    return (bool)f.read((char*)out.data(), n);
}

struct Image { int w = 0, h = 0; std::vector<uint32_t> px; };  // RGBA, R in the low byte

// ------------------------------------------------------------------------------------------- DDS

static uint32_t Rd32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static uint32_t Rgb565(uint16_t c) {
    uint32_t r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
    return (r << 3 | r >> 2) | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2) << 16 | 0xff000000u;
}

static uint32_t Mix(uint32_t a, uint32_t b, int wa, int wb) {
    uint32_t o = 0;
    for (int s = 0; s < 24; s += 8)
        o |= ((((a >> s) & 255) * wa + ((b >> s) & 255) * wb) / (wa + wb)) << s;
    return o | 0xff000000u;
}

// fmt 1 = BC1, 2 = BC2, 3 = BC3
static bool DecodeBC(const uint8_t* d, size_t size, int fmt, Image& img) {
    int bw = (img.w + 3) / 4, bh = (img.h + 3) / 4, bs = fmt == 1 ? 8 : 16;
    if (size < (size_t)bw * bh * bs) return false;
    for (int by = 0; by < bh; by++)
        for (int bx = 0; bx < bw; bx++) {
            const uint8_t* b = d + ((size_t)by * bw + bx) * bs;
            uint8_t alpha[16];
            for (int i = 0; i < 16; i++) alpha[i] = 255;
            if (fmt == 2) {
                for (int i = 0; i < 16; i++) { int v = (b[i / 2] >> (4 * (i & 1))) & 15; alpha[i] = (uint8_t)(v * 17); }
                b += 8;
            } else if (fmt == 3) {
                int a0 = b[0], a1 = b[1];
                uint8_t pal[8] = {(uint8_t)a0, (uint8_t)a1};
                if (a0 > a1) for (int i = 1; i < 7; i++) pal[i + 1] = (uint8_t)(((7 - i) * a0 + i * a1) / 7);
                else { for (int i = 1; i < 5; i++) pal[i + 1] = (uint8_t)(((5 - i) * a0 + i * a1) / 5); pal[6] = 0; pal[7] = 255; }
                uint64_t bits = 0;
                for (int i = 0; i < 6; i++) bits |= (uint64_t)b[2 + i] << (8 * i);
                for (int i = 0; i < 16; i++) alpha[i] = pal[(bits >> (3 * i)) & 7];
                b += 8;
            }
            uint16_t c0 = (uint16_t)(b[0] | b[1] << 8), c1 = (uint16_t)(b[2] | b[3] << 8);
            uint32_t col[4] = {Rgb565(c0), Rgb565(c1), 0, 0};
            if (c0 > c1 || fmt != 1) { col[2] = Mix(col[0], col[1], 2, 1); col[3] = Mix(col[0], col[1], 1, 2); }
            else { col[2] = Mix(col[0], col[1], 1, 1); col[3] = 0; }
            uint32_t idx = Rd32(b + 4);
            for (int i = 0; i < 16; i++) {
                int x = bx * 4 + (i & 3), y = by * 4 + (i >> 2);
                if (x >= img.w || y >= img.h) continue;
                uint32_t c = col[(idx >> (2 * i)) & 3];
                if (fmt != 1) c = (c & 0x00ffffffu) | (uint32_t)alpha[i] << 24;
                img.px[(size_t)y * img.w + x] = c;
            }
        }
    return true;
}

static uint32_t Channel(uint32_t v, uint32_t mask) {
    if (!mask) return 0;
    int shift = 0;
    while (!((mask >> shift) & 1)) shift++;
    uint32_t m = mask >> shift, x = (v & mask) >> shift;
    return m == 255 ? x : (x * 255 + m / 2) / m;
}

static bool LoadDds(const std::vector<uint8_t>& f, Image& img) {
    if (f.size() < 128 || memcmp(f.data(), "DDS ", 4) != 0) return false;
    const uint8_t* h = f.data() + 4;
    img.h = (int)Rd32(h + 8);
    img.w = (int)Rd32(h + 12);
    if (img.w <= 0 || img.h <= 0 || img.w > 32768 || img.h > 32768) return false;
    uint32_t pfFlags = Rd32(h + 76), fourcc = Rd32(h + 80), bits = Rd32(h + 84);
    uint32_t mr = Rd32(h + 88), mg = Rd32(h + 92), mb = Rd32(h + 96), ma = Rd32(h + 100);
    size_t off = 128;
    img.px.assign((size_t)img.w * img.h, 0xff000000u);
    auto cc = [](const char* s) { return (uint32_t)(uint8_t)s[0] | (uint8_t)s[1] << 8 | (uint8_t)s[2] << 16 | (uint32_t)(uint8_t)s[3] << 24; };
    if (pfFlags & 4) {   // fourCC
        int fmt = 0;
        if (fourcc == cc("DXT1")) fmt = 1;
        else if (fourcc == cc("DXT2") || fourcc == cc("DXT3")) fmt = 2;
        else if (fourcc == cc("DXT4") || fourcc == cc("DXT5")) fmt = 3;
        else if (fourcc == cc("DX10")) {
            if (f.size() < 148) return false;
            uint32_t dxgi = Rd32(f.data() + 128);
            off = 148;
            if (dxgi == 71 || dxgi == 72) fmt = 1;
            else if (dxgi == 74 || dxgi == 75) fmt = 2;
            else if (dxgi == 77 || dxgi == 78) fmt = 3;
            else if (dxgi == 28 || dxgi == 29) { bits = 32; mr = 0xff; mg = 0xff00; mb = 0xff0000; ma = 0xff000000u; }
            else if (dxgi == 87 || dxgi == 91) { bits = 32; mb = 0xff; mg = 0xff00; mr = 0xff0000; ma = 0xff000000u; }
            else if (dxgi == 88 || dxgi == 93) { bits = 32; mb = 0xff; mg = 0xff00; mr = 0xff0000; ma = 0; }
            else return false;
        } else return false;
        if (fmt) return DecodeBC(f.data() + off, f.size() - off, fmt, img);
    } else if (!(pfFlags & 0x40) && !(pfFlags & 0x20000) && !(pfFlags & 2)) {
        return false;   // not RGB, luminance or alpha-only
    }
    if (bits != 8 && bits != 16 && bits != 24 && bits != 32) return false;
    if (!(pfFlags & 1) && !(pfFlags & 2)) ma = 0;     // no alpha flag
    size_t bpp = bits / 8, pitch = (size_t)img.w * bpp;
    if (f.size() < off + pitch * img.h) return false;
    bool lum = (pfFlags & 0x20000) != 0, alphaOnly = (pfFlags & 2) && !(pfFlags & 0x40) && !lum;
    for (int y = 0; y < img.h; y++)
        for (int x = 0; x < img.w; x++) {
            const uint8_t* p = f.data() + off + y * pitch + x * bpp;
            uint32_t v = 0;
            for (size_t i = 0; i < bpp; i++) v |= (uint32_t)p[i] << (8 * i);
            uint32_t r, g, b, a = ma ? Channel(v, ma) : 255;
            if (alphaOnly) { r = g = b = 255; a = Channel(v, ma ? ma : 0xff); }
            else if (lum) r = g = b = Channel(v, mr);
            else { r = Channel(v, mr); g = Channel(v, mg); b = Channel(v, mb); }
            img.px[(size_t)y * img.w + x] = r | g << 8 | b << 16 | a << 24;
        }
    return true;
}

// ----------------------------------------------------------------------------------- load / save

static bool IsImageExt(const std::string& e) {
    return e == ".png" || e == ".jpg" || e == ".jpeg" || e == ".tga" || e == ".bmp" || e == ".dds";
}

static bool LoadImage(const fs::path& p, Image& img) {
    std::vector<uint8_t> file;
    if (!ReadFile(p, file)) return false;
    if (file.size() >= 4 && memcmp(file.data(), "DDS ", 4) == 0) return LoadDds(file, img);
    int w, h, comp;
    uint8_t* d = stbi_load_from_memory(file.data(), (int)file.size(), &w, &h, &comp, 4);
    if (!d) return false;
    img.w = w; img.h = h;
    img.px.resize((size_t)w * h);
    memcpy(img.px.data(), d, img.px.size() * 4);
    stbi_image_free(d);
    return true;
}

static void AppendBytes(void* ctx, void* data, int size) {
    auto* v = (std::vector<uint8_t>*)ctx;
    v->insert(v->end(), (uint8_t*)data, (uint8_t*)data + size);
}

// The format comes from the file extension (.png, .jpg, .tga, .bmp). comp 3 = RGB, 4 = RGBA.
static bool SaveImage(const fs::path& p, const Image& img, int comp) {
    std::string ext = Lower(U8(p.extension()));
    if (ext == ".jpg" || ext == ".jpeg") comp = 3;
    std::vector<uint8_t> bytes, buf;
    const void* src = img.px.data();
    if (comp == 3) {
        buf.resize((size_t)img.w * img.h * 3);
        for (size_t i = 0; i < img.px.size(); i++) {
            buf[i * 3 + 0] = img.px[i] & 255;
            buf[i * 3 + 1] = (img.px[i] >> 8) & 255;
            buf[i * 3 + 2] = (img.px[i] >> 16) & 255;
        }
        src = buf.data();
    }
    int ok;
    if (ext == ".jpg" || ext == ".jpeg") ok = stbi_write_jpg_to_func(AppendBytes, &bytes, img.w, img.h, 3, src, 95);
    else if (ext == ".tga") ok = stbi_write_tga_to_func(AppendBytes, &bytes, img.w, img.h, comp, src);
    else if (ext == ".bmp") ok = stbi_write_bmp_to_func(AppendBytes, &bytes, img.w, img.h, comp, src);
    else ok = stbi_write_png_to_func(AppendBytes, &bytes, img.w, img.h, comp, src, img.w * comp);
    if (!ok) return false;
    fs::path tmp = p;
    tmp += ".part";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write((const char*)bytes.data(), (std::streamsize)bytes.size());
        if (!f) return false;
    }
    std::error_code ec;
    fs::rename(tmp, p, ec);      // a half-written file never looks finished
    if (ec) { fs::remove(tmp, ec); return false; }
    return true;
}

static bool SavePng(const fs::path& p, const Image& img, int comp) { return SaveImage(p, img, comp); }

// Area (box) resampling, for 4x -> 2x/3x. Each output pixel averages the input pixels it covers.
static Image Downscale(const Image& s, int w, int h) {
    Image o;
    o.w = w; o.h = h;
    o.px.resize((size_t)w * h);
    double fx = (double)s.w / w, fy = (double)s.h / h;
    for (int y = 0; y < h; y++) {
        double y0 = y * fy, y1 = y0 + fy;
        for (int x = 0; x < w; x++) {
            double x0 = x * fx, x1 = x0 + fx;
            double acc[4] = {0, 0, 0, 0}, tot = 0;
            for (int sy = (int)y0; sy < (int)ceil(y1) && sy < s.h; sy++) {
                double wy = std::min(y1, sy + 1.0) - std::max(y0, (double)sy);
                for (int sx = (int)x0; sx < (int)ceil(x1) && sx < s.w; sx++) {
                    double wgt = wy * (std::min(x1, sx + 1.0) - std::max(x0, (double)sx));
                    uint32_t p = s.px[(size_t)sy * s.w + sx];
                    for (int c = 0; c < 4; c++) acc[c] += wgt * ((p >> (8 * c)) & 255);
                    tot += wgt;
                }
            }
            uint32_t v = 0;
            for (int c = 0; c < 4; c++) v |= (uint32_t)std::min(255.0, acc[c] / tot + 0.5) << (8 * c);
            o.px[(size_t)y * w + x] = v;
        }
    }
    return o;
}

// ------------------------------------------------------------------------------------- image prep


// Give fully transparent texels the colour of the nearest visible ones, so the AI does not pull a
// dark fringe into the edges of sprites.
static void BleedTransparent(Image& img) {
    int w = img.w, h = img.h;
    size_t n = img.px.size();
    std::vector<uint8_t> done(n);
    bool anyHidden = false, anyVisible = false;
    for (size_t i = 0; i < n; i++) {
        done[i] = (img.px[i] >> 24) != 0;
        if (done[i]) anyVisible = true; else anyHidden = true;
    }
    if (!anyHidden || !anyVisible) return;
    std::vector<uint32_t> next;
    std::vector<uint8_t> nd;
    for (int pass = 0; pass < 48; pass++) {
        bool changed = false, left = false;
        next = img.px;
        nd = done;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                size_t i = (size_t)y * w + x;
                if (done[i]) continue;
                unsigned r = 0, g = 0, b = 0, c = 0;
                for (int dy = -1; dy <= 1; dy++)
                    for (int dx = -1; dx <= 1; dx++) {
                        size_t j = (size_t)((y + dy + h) % h) * w + (x + dx + w) % w;
                        if (!done[j]) continue;
                        uint32_t p = img.px[j];
                        r += p & 255; g += (p >> 8) & 255; b += (p >> 16) & 255; c++;
                    }
                if (!c) { left = true; continue; }
                next[i] = (img.px[i] & 0xff000000u) | (r / c) | ((g / c) << 8) | ((b / c) << 16);
                nd[i] = 1;
                changed = true;
            }
        img.px.swap(next);
        done.swap(nd);
        if (!changed || !left) return;
    }
    // Large empty areas: the average visible colour is good enough far from any edge.
    uint64_t r = 0, g = 0, b = 0, c = 0;
    for (size_t i = 0; i < n; i++)
        if (done[i]) { r += img.px[i] & 255; g += (img.px[i] >> 8) & 255; b += (img.px[i] >> 16) & 255; c++; }
    uint32_t avg = (uint32_t)(r / c) | (uint32_t)(g / c) << 8 | (uint32_t)(b / c) << 16;
    for (size_t i = 0; i < n; i++)
        if (!done[i]) img.px[i] = (img.px[i] & 0xff000000u) | avg;
}

// ------------------------------------------------------------------------------------ atlas cells
//
// Game textures are often atlases: one 256x256 page holds several unrelated pictures side by side
// (MM3's track pages hold 80x80 floor tiles). Upscaled as one image, the AI lets each picture's
// neighbour in the atlas leak into its edges, and the wrap-around padding pulls in the far side of
// the page; in the game that shows as faint lines between tiles. So the page is cut along lines
// where the picture jumps all the way across (the boundaries between cells), each cell is upscaled
// on its own with mirrored padding, and the results are put back together.

struct Cell { int x, y, w, h; };

// Lines inside the region (between pixel i-1 and i, in image coordinates) where the picture
// changes sharply along most of the region's height (vertical) or width.
static std::vector<int> FindSplits(const Image& img, const Cell& r, bool vertical) {
    int n = vertical ? r.w : r.h, len = vertical ? r.h : r.w;
    std::vector<int> out;
    if (n < 16 || len < 8) return out;
    std::vector<double> p(n, 0), frac(n, 0);   // p[i]: boundary between i-1 and i
    for (int i = 1; i < n; i++) {
        double sum = 0;
        int big = 0;
        for (int j = 0; j < len; j++) {
            int x0 = vertical ? r.x + i - 1 : r.x + j, y0 = vertical ? r.y + j : r.y + i - 1;
            int x1 = vertical ? x0 + 1 : x0, y1 = vertical ? y0 : y0 + 1;
            uint32_t a = img.px[(size_t)y0 * img.w + x0], b = img.px[(size_t)y1 * img.w + x1];
            int d = 0;
            for (int c = 0; c < 32; c += 8) d += abs((int)((a >> c) & 255) - (int)((b >> c) & 255));
            sum += d;
            if (d > 40) big++;
        }
        p[i] = sum / len;
        frac[i] = (double)big / len;
    }
    std::vector<double> sorted(p.begin() + 1, p.end());
    std::sort(sorted.begin(), sorted.end());
    double med = sorted[sorted.size() / 2] + 1;
    for (int i = 2; i < n - 1; i++) {
        double local = 0;
        for (int k = i - 2; k <= i + 2; k++)
            if (k != i && k >= 1 && k < n) local = std::max(local, p[k]);
        if (p[i] > 3 * med && p[i] > 1.5 * local && frac[i] > 0.4) out.push_back(i);
    }
    // Atlases are usually a regular grid (MM3's track pages: 80x80 tiles). Where one cut is found,
    // its multiples are cut too when there is a weaker boundary there, since two tiles that happen
    // to look alike at their edge still do not belong together.
    std::vector<int> found = out;
    for (int o : found)
        for (int k = 2; k * o < n; k++) {
            int i = k * o;
            if (std::find(out.begin(), out.end(), i) == out.end() && p[i] > 2 * med && frac[i] > 0.15) out.push_back(i);
        }
    std::sort(out.begin(), out.end());
    if (out.size() > 12) out.clear();   // a font or noise, not an atlas of a few pictures
    for (int& i : out) i += vertical ? r.x : r.y;
    return out;
}

// Guillotine cuts: split the region along full-length boundary lines, then look inside each
// piece again, so a line that only runs through one column of pictures cuts only that column.
static void SplitRegion(const Image& img, const Cell& r, int depth, std::vector<Cell>& cells) {
    if (depth < 4) {
        for (int v = 1; v >= 0; v--) {
            std::vector<int> cuts = FindSplits(img, r, v == 1);
            if (cuts.empty()) continue;
            int start = v ? r.x : r.y, end = v ? r.x + r.w : r.y + r.h;
            cuts.push_back(end);
            for (int c : cuts) {
                Cell piece = v ? Cell{start, r.y, c - start, r.h} : Cell{r.x, start, r.w, c - start};
                SplitRegion(img, piece, depth + 1, cells);
                start = c;
            }
            return;
        }
    }
    cells.push_back(r);
}

static std::vector<Cell> FindCells(const Image& img, bool enabled) {
    std::vector<Cell> cells;
    Cell all = {0, 0, img.w, img.h};
    if (enabled) SplitRegion(img, all, 0, cells);
    else cells.push_back(all);
    if (cells.size() > 64) { cells.clear(); cells.push_back(all); }   // too busy to be a tile atlas
    return cells;
}

static int Reflect(int i, int n) {   // mirror index into [0, n), edge pixel repeated
    int m = 2 * n;
    i = ((i % m) + m) % m;
    return i >= n ? m - 1 - i : i;
}

// The cell plus `pad` pixels on each side: wrapped around the whole image along an axis with no
// splits (a tiling texture), mirrored inside the cell otherwise.
static Image PadCell(const Image& src, const Cell& c, int pad, bool wrapX, bool wrapY) {
    Image out;
    out.w = c.w + 2 * pad;
    out.h = c.h + 2 * pad;
    out.px.resize((size_t)out.w * out.h);
    for (int y = 0; y < out.h; y++) {
        int ry = y - pad;
        int sy = ry >= 0 && ry < c.h ? c.y + ry : wrapY ? ((c.y + ry) % src.h + src.h) % src.h : c.y + Reflect(ry, c.h);
        for (int x = 0; x < out.w; x++) {
            int rx = x - pad;
            int sx = rx >= 0 && rx < c.w ? c.x + rx : wrapX ? ((c.x + rx) % src.w + src.w) % src.w : c.x + Reflect(rx, c.w);
            out.px[(size_t)y * out.w + x] = src.px[(size_t)sy * src.w + sx];
        }
    }
    return out;
}

enum AlphaMode { kAlphaConst, kAlphaBinary, kAlphaSmooth };

static AlphaMode Analyse(const Image& img, uint8_t& constAlpha) {
    uint8_t first = img.px.empty() ? 255 : (uint8_t)(img.px[0] >> 24);
    bool same = true, binary = true;
    for (uint32_t p : img.px) {
        uint8_t a = (uint8_t)(p >> 24);
        if (a != first) same = false;
        if (a != 0 && a != 255) binary = false;
    }
    constAlpha = first;
    return same ? kAlphaConst : binary ? kAlphaBinary : kAlphaSmooth;
}

// ------------------------------------------------------------------------------------- the AI run

struct Job {
    fs::path src, dst;          // input\x.png -> output\x.png
    std::string rel;            // for messages
    int w = 0, h = 0;
    AlphaMode alpha = kAlphaConst;
    uint8_t constAlpha = 255;
    std::string id;             // work file name stem
    bool prepared = false;
    std::vector<Cell> cells;    // pieces upscaled separately (one cell = the whole image)
};

#ifdef _WIN32
static std::wstring Quote(const fs::path& p) { return L"\"" + p.wstring() + L"\""; }
#endif

// Runs Real-ESRGAN on every PNG in `in`, writing to `out`. `tick` is called about twice a second
// while it runs. Returns the exit code (or -1 if it could not start).
template <class Tick>
static int RunEsrgan(const fs::path& exe, const fs::path& in, const fs::path& out, const Config& cfg,
                     const fs::path& logPath, Tick tick) {
    std::vector<std::string> args = {"-i", "", "-o", "", "-n", cfg.model, "-s", std::to_string(cfg.aiScale), "-f", "png"};
    if (cfg.gpu >= 0) { args.push_back("-g"); args.push_back(std::to_string(cfg.gpu)); }
    if (cfg.tile > 0) { args.push_back("-t"); args.push_back(std::to_string(cfg.tile)); }
    if (cfg.threads > 0) { std::string t = std::to_string(cfg.threads); args.push_back("-j"); args.push_back(t + ":" + t + ":" + t); }
    if (cfg.tta) args.push_back("-x");
#ifdef _WIN32
    std::wstring cmd = Quote(exe);
    for (size_t i = 0; i < args.size(); i++) {
        cmd += L" ";
        if (i == 1) cmd += Quote(in);
        else if (i == 3) cmd += Quote(out);
        else cmd += fs::path(args[i]).wstring();
    }
    SECURITY_ATTRIBUTES sa = {sizeof(sa), nullptr, TRUE};
    HANDLE logh = CreateFileW(logPath.wstring().c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (logh == INVALID_HANDLE_VALUE)   // never hand the child a dead handle: its first printf would crash it
        logh = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = logh;
    si.hStdError = logh;
    PROCESS_INFORMATION pi = {};
    std::wstring dir = exe.parent_path().wstring();   // it finds models\ relative to here
    BOOL ok = CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi);
    DWORD startErr = GetLastError();
    if (logh != INVALID_HANDLE_VALUE) CloseHandle(logh);
    if (!ok) { Log("could not start %s (error %lu)", U8(exe).c_str(), startErr); return -1; }
    while (WaitForSingleObject(pi.hProcess, 500) == WAIT_TIMEOUT) tick();
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (int)code;
#else
    args[1] = in.string();
    args[3] = out.string();
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        int fd = open(logPath.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd >= 0) { dup2(fd, 1); dup2(fd, 2); close(fd); }
        if (chdir(exe.parent_path().c_str()) != 0) _exit(126);
        std::vector<char*> av;
        std::string e = exe.string();
        av.push_back((char*)e.c_str());
        for (auto& a : args) av.push_back((char*)a.c_str());
        av.push_back(nullptr);
        execv(e.c_str(), av.data());
        _exit(127);
    }
    int status = 0;
    for (;;) {
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid) break;
        if (r < 0) return -1;
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        tick();
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
}

static size_t CountPng(const fs::path& dir) {
    size_t n = 0;
    std::error_code ec;
    for (auto it = fs::directory_iterator(dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
        if (it->path().extension() == ".png") n++;
    return n;
}

// ----------------------------------------------------------------------------------------- console

static std::string FormatTime(double s) {
    char b[32];
    int t = (int)(s + 0.5);
    if (t >= 3600) snprintf(b, sizeof(b), "%dh %02dm", t / 3600, t / 60 % 60);
    else if (t >= 60) snprintf(b, sizeof(b), "%dm %02ds", t / 60, t % 60);
    else snprintf(b, sizeof(b), "%ds", t);
    return b;
}

static void Progress(double done, size_t total, double elapsed, double rateDone) {
    const int width = 30;
    double f = total ? done / (double)total : 1.0;
    if (f > 1) f = 1;
    if (done > (double)total) done = (double)total;
    int fill = (int)(f * width + 0.5);
    char bar[width + 1];
    for (int i = 0; i < width; i++) bar[i] = i < fill ? '#' : '.';
    bar[width] = 0;
    std::string eta = "";
    if (rateDone >= 1 && elapsed > 3) eta = "  about " + FormatTime(elapsed / rateDone * (total - done)) + " left";
    printf("\r  [%s] %3d%%  %zu / %zu%-24s", bar, (int)(f * 100), (size_t)(done + 0.0001), total, eta.c_str());
    fflush(stdout);
#ifdef _WIN32
    char title[96];
    snprintf(title, sizeof(title), "Texture Upscaler - %d%%", (int)(f * 100));
    SetConsoleTitleA(title);
#endif
}


static bool g_noPause = false;   // --no-pause (run from the MMV3 setup): never wait for a key

static void Pause(const Config& cfg) {
    if (!cfg.pause || g_noPause) return;
#ifdef _WIN32
    printf("\nPress any key to close this window.\n");
    _getch();
#endif
}

// ---------------------------------------------------------------------------------------- settings

static std::string Trim(std::string s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) s.pop_back();
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) i++;
    return s.substr(i);
}

static void LoadConfig(const fs::path& ini, Config& cfg) {
    std::ifstream f(ini);
    std::string line;
    while (f && std::getline(f, line)) {
        line = Trim(line);
        if (line.size() >= 3 && (uint8_t)line[0] == 0xef) line = line.substr(3);   // UTF-8 BOM
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = Lower(Trim(line.substr(0, eq))), v = Trim(line.substr(eq + 1));
        if (k == "input") cfg.input = v;
        else if (k == "output") { cfg.output = v; cfg.outputAuto = v.empty(); }
        else if (k == "model" && !v.empty()) cfg.model = v;
        else if (k == "scale") cfg.scale = atoi(v.c_str());
        else if (k == "gpu") cfg.gpu = atoi(v.c_str());
        else if (k == "tile") cfg.tile = atoi(v.c_str());
        else if (k == "threads") cfg.threads = atoi(v.c_str());
        else if (k == "tta") cfg.tta = atoi(v.c_str()) != 0;
        else if (k == "wrap") cfg.wrap = atoi(v.c_str()) != 0;
        else if (k == "cells") cfg.cells = atoi(v.c_str()) != 0;
        else if (k == "format") cfg.pngOnly = Lower(v) == "png";
        else if (k == "pause") cfg.pause = atoi(v.c_str()) != 0;
        else if (k == "menu") cfg.menu = atoi(v.c_str()) != 0;
    }
}

static void SaveConfig(const fs::path& ini, const Config& cfg) {
    std::ofstream o(ini, std::ios::binary | std::ios::trunc);
    if (!o) return;
    auto L = [&](const std::string& s) { o << s << "\r\n"; };
    L("; Settings for upscale.exe (Texture Upscaler). The menu saves them here; you can also edit them.");
    L("; Delete this file to get the defaults back.");
    L(";");
    L("; input: folder with the images to upscale (subfolders too). Empty = the dump folder next to upscale.exe.");
    L("input = " + cfg.input);
    L("; output: where the upscaled images go, in a subfolder per scale (2x, 3x, 4x), with the same names.");
    L(";   Empty = automatic: ...\\dump -> ...\\upscaled (MMV3), any other folder X -> X_upscaled next to it.");
    L("output = " + (cfg.outputAuto ? std::string() : cfg.output));
    L("; scale: 2, 3 or 4");
    L("scale = " + std::to_string(cfg.scale));
    L("; model: which Real-ESRGAN model to use (files in realesrgan\\models\\)");
    L(";   realesrgan-x4plus       best all-round for photo-like textures (wood, cloth, stone, food).");
    L(";   realesrgan-x4plus-anime flat, clean colours and sharp lines (menus, text, cartoon art).");
    L(";   realesr-animevideov3    much faster, a little softer.");
    L("model = " + cfg.model);
    L("; format: same = keep each image's format (DDS is written as PNG), png = always PNG");
    L(std::string("format = ") + (cfg.pngOnly ? "png" : "same"));
    L("; wrap: 1 = treat images as tiling (seamless edges when repeated). Harmless for other images.");
    L(std::string("wrap = ") + (cfg.wrap ? "1" : "0"));
    L("; cells: 1 = find the separate pictures in texture atlases (e.g. track tiles) and upscale each one on");
    L(";   its own, so neighbours in the atlas do not bleed into its edges (that shows as lines between tiles).");
    L(std::string("cells = ") + (cfg.cells ? "1" : "0"));
    L("; gpu: -1 = automatic, 0 = first GPU, 1 = second GPU ... (useful on laptops with two GPUs)");
    L("gpu = " + std::to_string(cfg.gpu));
    L("; tile: 0 = automatic. Lower it (e.g. 200, 100, 32) if the GPU runs out of memory.");
    L("tile = " + std::to_string(cfg.tile));
    L("; tta: 1 = slightly better quality, 8 times slower.");
    L(std::string("tta = ") + (cfg.tta ? "1" : "0"));
    L("; menu: 1 = show the menu before starting, 0 = start straight away with these settings.");
    L(std::string("menu = ") + (cfg.menu ? "1" : "0"));
    L("; pause: 1 = wait for a key press when finished, so the window stays open.");
    L(std::string("pause = ") + (cfg.pause ? "1" : "0"));
}

static fs::path ExeDir(const char* argv0) {
#ifdef _WIN32
    (void)argv0;
    wchar_t buf[32768];
    DWORD n = GetModuleFileNameW(nullptr, buf, 32768);
    return fs::path(std::wstring(buf, n)).parent_path();
#else
    std::error_code ec;
    fs::path p = fs::read_symlink("/proc/self/exe", ec);
    if (ec) p = fs::absolute(argv0);
    return p.parent_path();
#endif
}

static fs::path AutoOutput(const fs::path& in) {
    fs::path p = in.lexically_normal();
    if (!p.has_filename()) p = p.parent_path();
    std::string name = U8(p.filename());
    if (name.empty()) return p / "upscaled";
    if (Lower(name) == "dump") return p.parent_path() / "upscaled";
    return p.parent_path() / FromU8(name + "_upscaled");
}

static std::string Key(const fs::path& p) {
    std::error_code ec;
    fs::path a = fs::weakly_canonical(p, ec);
    if (ec) a = fs::absolute(p, ec);
    std::string s = U8(a.lexically_normal());
    while (s.size() > 1 && (s.back() == '/' || s.back() == '\\')) s.pop_back();
#ifdef _WIN32
    s = Lower(s);
#endif
    return s;
}

static std::vector<std::string> ListModels(const fs::path& modelsDir) {
    std::vector<std::string> v;
    std::error_code ec;
    for (auto it = fs::directory_iterator(modelsDir, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        if (Lower(U8(it->path().extension())) != ".param") continue;
        std::string stem = U8(it->path().stem());
        if (stem.size() > 3 && stem[stem.size() - 3] == '-' && stem[stem.size() - 2] == 'x') stem = stem.substr(0, stem.size() - 3);
        if (std::find(v.begin(), v.end(), stem) == v.end()) v.push_back(stem);
    }
    std::sort(v.begin(), v.end(), [](const std::string& a, const std::string& b) {
        auto rank = [](const std::string& s) { return s == "realesrgan-x4plus" ? 0 : s == "realesrgan-x4plus-anime" ? 1 : 2; };
        return rank(a) != rank(b) ? rank(a) < rank(b) : a < b;
    });
    return v;
}

static const char* ModelNote(const std::string& m) {
    if (m == "realesrgan-x4plus") return "best all-round, photo-like textures";
    if (m == "realesrgan-x4plus-anime") return "clean flat colours, sharp lines";
    if (m == "realesr-animevideov3") return "fastest, a little softer";
    return "";
}

static bool IsAnimeV3(const std::string& m) { return m == "realesr-animevideov3"; }

// Model files Real-ESRGAN will load for this model and scale.
static std::string ModelStem(const Config& cfg) {
    return IsAnimeV3(cfg.model) ? cfg.model + "-x" + std::to_string(cfg.aiScale) : cfg.model;
}

struct Found { fs::path src; fs::path rel; };

// Upscaled images go into a subfolder per scale: <output>\2x, \3x, \4x.
static fs::path ScaleDir(const Config& cfg) { return FromU8(cfg.output) / (std::to_string(cfg.scale) + "x"); }

static void FindImages(const fs::path& in, const fs::path& out, std::vector<Found>& list) {
    std::error_code ec;
    std::string outKey = Key(out);
    auto it = fs::recursive_directory_iterator(in, fs::directory_options::skip_permission_denied, ec);
    for (; !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        std::error_code e2;
        if (it->is_directory(e2)) {
            if (Key(it->path()) == outKey) it.disable_recursion_pending();   // output inside input
            continue;
        }
        if (!it->is_regular_file(e2)) continue;
        if (!IsImageExt(Lower(U8(it->path().extension())))) continue;
        fs::path rel = fs::relative(it->path(), in, e2);
        if (e2) rel = it->path().filename();
        list.push_back({it->path(), rel});
    }
}

static fs::path OutputPath(const Config& cfg, const fs::path& outDir, const fs::path& rel) {
    fs::path dst = outDir / rel;
    std::string ext = Lower(U8(rel.extension()));
    if (cfg.pngOnly || ext == ".dds") dst.replace_extension(".png");
    return dst;
}

// ------------------------------------------------------------------------------------------- menu

#ifdef _WIN32
static bool PickFolder(const wchar_t* title, const fs::path& start, fs::path& out) {
    IFileOpenDialog* d = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_IFileOpenDialog, (void**)&d)))
        return false;
    DWORD o = 0;
    d->GetOptions(&o);
    d->SetOptions(o | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    d->SetTitle(title);
    fs::path s = start;
    std::error_code ec;
    while (!s.empty() && !fs::is_directory(s, ec) && s.has_parent_path() && s.parent_path() != s) s = s.parent_path();
    if (!s.empty() && fs::is_directory(s, ec)) {
        IShellItem* si = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(s.wstring().c_str(), nullptr, IID_IShellItem, (void**)&si))) {
            d->SetFolder(si);
            si->Release();
        }
    }
    bool ok = false;
    if (SUCCEEDED(d->Show(GetConsoleWindow()))) {
        IShellItem* r = nullptr;
        if (SUCCEEDED(d->GetResult(&r))) {
            PWSTR p = nullptr;
            if (SUCCEEDED(r->GetDisplayName(SIGDN_FILESYSPATH, &p))) { out = p; CoTaskMemFree(p); ok = true; }
            r->Release();
        }
    }
    d->Release();
    return ok;
}

// Returns false if the user quit.
static bool Menu(Config& cfg, const std::vector<std::string>& models) {
    size_t count = 0, done = 0;
    bool recount = true;
    for (;;) {
        fs::path in = FromU8(cfg.input), out = FromU8(cfg.output), outScaled = ScaleDir(cfg);
        std::error_code ec;
        bool inOk = !cfg.input.empty() && fs::is_directory(in, ec);
        if (recount) {
            count = done = 0;
            if (inOk) {
                std::vector<Found> list;
                FindImages(in, out, list);
                count = list.size();
                for (auto& f : list) if (fs::exists(OutputPath(cfg, outScaled, f.rel), ec)) done++;
            }
            recount = false;
        }
        system("cls");
        printf("Texture Upscaler %s  -  AI upscaling with Real-ESRGAN\n", UPSCALE_VERSION);
        printf("=============================================================\n\n");
        printf("  I  Input folder   %s\n", inOk ? cfg.input.c_str() : "(not chosen - press I)");
        if (inOk) printf("                    %zu images, %zu already upscaled at %dx\n", count, done, cfg.scale);
        printf("  O  Output folder  %s%s\n", cfg.output.c_str(), cfg.outputAuto ? "   (automatic)" : "");
        printf("                    saves into %s\n", U8(outScaled).c_str());
        printf("  S  Scale          %dx\n", cfg.scale);
        printf("  M  Model          %s   (%s)\n", cfg.model.c_str(), ModelNote(cfg.model));
        printf("  F  Format         %s\n", cfg.pngOnly ? "always PNG" : "same as the input (DDS becomes PNG)");
        printf("\n  Enter = start     Esc = quit\n\n");
        printf("  Reads PNG, JPG, TGA, BMP and DDS. Tip: drop a folder onto upscale.exe to use it as input.\n");
        int k = _getch();
        if (k == 0 || k == 0xe0) { _getch(); continue; }
        k = toupper(k);
        if (k == 27) return false;
        if (k == '\r' || k == '\n') {
            if (!inOk) continue;
            return true;
        }
        if (k == 'I') {
            fs::path p;
            if (PickFolder(L"Choose the folder with the textures to upscale", in, p)) {
                cfg.input = U8(p);
                if (cfg.outputAuto) cfg.output = U8(AutoOutput(p));
                recount = true;
            }
        } else if (k == 'O') {
            fs::path p;
            if (PickFolder(L"Choose where to save the upscaled textures", out, p)) {
                cfg.output = U8(p);
                cfg.outputAuto = false;
                recount = true;
            } 
        } else if (k == 'A') {   // back to automatic output
            cfg.outputAuto = true;
            if (inOk) cfg.output = U8(AutoOutput(in));
            recount = true;
        } else if (k == 'S') {
            cfg.scale = cfg.scale >= 4 ? 2 : cfg.scale + 1;
            recount = true;
        } else if (k == '2' || k == '3' || k == '4') {
            cfg.scale = k - '0';
            recount = true;
        } else if (k == 'M' && !models.empty()) {
            auto it = std::find(models.begin(), models.end(), cfg.model);
            cfg.model = it == models.end() || it + 1 == models.end() ? models[0] : *(it + 1);
        } else if (k == 'F') {
            cfg.pngOnly = !cfg.pngOnly;
            recount = true;
        }
    }
}
#endif

// -------------------------------------------------------------------------------------------- main

static int Run(int argc, char** argv, Config& cfg) {
    fs::path exeDir = ExeDir(argv[0]);
    fs::path ini = exeDir / "upscale.ini";
    LoadConfig(ini, cfg);

    // Command line: upscale.exe [input] [output] [--scale N] [--model NAME] [--redo] [--png] [--yes] [--no-pause]
    std::vector<fs::path> pos;
    bool yes = false;
#ifdef _WIN32
    int wc = 0;   // the wide command line keeps non-English folder names intact
    LPWSTR* wv = CommandLineToArgvW(GetCommandLineW(), &wc);
    std::vector<fs::path> args;
    for (int i = 1; i < wc; i++) args.push_back(fs::path(wv[i]));
    if (wv) LocalFree(wv);
#else
    std::vector<fs::path> args;
    for (int i = 1; i < argc; i++) args.push_back(fs::path(argv[i]));
#endif
    for (size_t i = 0; i < args.size(); i++) {
        std::string a = U8(args[i]);
        if ((a == "--scale" || a == "-s") && i + 1 < args.size()) cfg.scale = atoi(U8(args[++i]).c_str());
        else if ((a == "--model" || a == "-n") && i + 1 < args.size()) cfg.model = U8(args[++i]);
        else if (a == "--redo") cfg.redo = true;
        else if (a == "--png") cfg.pngOnly = true;
        else if (a == "--yes" || a == "-y") yes = true;
        else if (a == "--no-pause") g_noPause = true;
        else pos.push_back(args[i]);
    }
    std::error_code ec;
    if (pos.size() >= 1) {
        fs::path p = fs::absolute(pos[0], ec);
        if (fs::is_regular_file(p, ec)) p = p.parent_path();   // a file was dropped: use its folder
        if (fs::is_directory(p / "dump", ec) && !fs::is_directory(p, ec)) p = p / "dump";
        cfg.input = U8(p);
        cfg.outputAuto = true;
    }
    if (pos.size() >= 2) { cfg.output = U8(fs::absolute(pos[1], ec)); cfg.outputAuto = false; }
    if (cfg.input.empty() || !fs::is_directory(FromU8(cfg.input), ec)) {
        if (fs::is_directory(exeDir / "dump", ec)) cfg.input = U8(exeDir / "dump");   // MMV3 textures folder
        else if (pos.empty()) cfg.input.clear();
    }
    if (cfg.outputAuto && !cfg.input.empty()) cfg.output = U8(AutoOutput(FromU8(cfg.input)));
    if (cfg.scale < 2 || cfg.scale > 4) cfg.scale = 4;

    fs::path esrgan;
    for (fs::path p : {exeDir / "realesrgan" / "realesrgan-ncnn-vulkan", exeDir / "realesrgan-ncnn-vulkan"}) {
#ifdef _WIN32
        p += ".exe";
#endif
        if (fs::exists(p, ec)) { esrgan = p; break; }
    }
    if (esrgan.empty()) {
        printf("The realesrgan folder is missing. It must sit next to upscale.exe:\n  %s\n"
               "Copy it from the zip file again.\n", U8(exeDir / "realesrgan").c_str());
        return 1;
    }
    std::vector<std::string> models = ListModels(esrgan.parent_path() / "models");
    if (!models.empty() && std::find(models.begin(), models.end(), cfg.model) == models.end()) cfg.model = models[0];

#ifdef _WIN32
    if (cfg.menu && !yes) {
        if (!Menu(cfg, models)) { SaveConfig(ini, cfg); cfg.pause = false; return 0; }
        system("cls");
    }
#else
    (void)yes;
#endif
    SaveConfig(ini, cfg);

    fs::path inDirUser = FromU8(cfg.input), outRoot = FromU8(cfg.output), outDirUser = ScaleDir(cfg);
    if (cfg.input.empty() || !fs::is_directory(inDirUser, ec)) {
        printf("No input folder. Double-click upscale.exe and press I to choose one, drop a folder onto\n"
               "upscale.exe, or put upscale.exe in MMV3's textures folder next to dump.\n");
        return 1;
    }
    cfg.aiScale = IsAnimeV3(cfg.model) ? cfg.scale : 4;

    for (const char* ext : {".param", ".bin"}) {
        fs::path m = esrgan.parent_path() / "models" / (ModelStem(cfg) + ext);
        if (!fs::exists(m, ec) || fs::file_size(m, ec) < 1000) {
            printf("Model file missing or incomplete:\n  %s\n\n"
                   "Copy the realesrgan folder from the zip again, or pick another model.\n", U8(m).c_str());
            return 1;
        }
    }

    fs::path logPath = exeDir / "upscale-log.txt";
#ifdef _WIN32
    g_log = _wfopen(logPath.wstring().c_str(), L"w");
#else
    g_log = fopen(logPath.c_str(), "w");
#endif

    printf("Texture Upscaler %s  (Real-ESRGAN, model %s, %dx)\n\n", UPSCALE_VERSION, cfg.model.c_str(), cfg.scale);
    Log("upscale %s: %s -> %s, model %s, scale %d (AI %dx)", UPSCALE_VERSION, cfg.input.c_str(), cfg.output.c_str(),
        cfg.model.c_str(), cfg.scale, cfg.aiScale);

    std::vector<Found> found;
    FindImages(inDirUser, outRoot, found);
    size_t already = 0;
    for (auto& f : found) {
        fs::path dst = OutputPath(cfg, outDirUser, f.rel);
        if (fs::exists(dst, ec) && fs::file_size(dst, ec) > 0) already++;
    }
#ifdef _WIN32
    if (already && !cfg.redo && cfg.menu && !yes) {
        printf("%zu of the %zu images are already upscaled in\n  %s\n\n"
               "  R = Replace them      S = Skip them (only do the new ones)\n\n", already, found.size(), U8(outDirUser).c_str());
        for (;;) {
            int k = toupper(_getch());
            if (k == 'R') { cfg.redo = true; break; }
            if (k == 'S' || k == 27) break;
        }
        system("cls");
        printf("Texture Upscaler %s  (Real-ESRGAN, model %s, %dx)\n\n", UPSCALE_VERSION, cfg.model.c_str(), cfg.scale);
    }
#endif
    std::vector<Job> jobs;
    for (auto& f : found) {
        fs::path dst = OutputPath(cfg, outDirUser, f.rel);
        if (!cfg.redo && fs::exists(dst, ec) && fs::file_size(dst, ec) > 0) continue;
        Job j;
        j.src = f.src; j.dst = dst; j.rel = U8(f.rel);
        jobs.push_back(j);
    }
    std::sort(jobs.begin(), jobs.end(), [](const Job& a, const Job& b) { return a.rel < b.rel; });

    printf("Input:           %s\n", cfg.input.c_str());
    printf("Output:          %s\n", U8(outDirUser).c_str());
    printf("Already done:    %zu%s\n", already, already && cfg.redo ? " (replacing them)" : "");
    printf("To upscale now:  %zu\n\n", jobs.size());
    if (jobs.empty()) {
        printf(found.empty() ? "No PNG, JPG, TGA, BMP or DDS images in the input folder.\n"
                             : "Nothing to do: every image has been upscaled already.\n"
                               );
        return 0;
    }
    fs::create_directories(outDirUser, ec);

    fs::path work = fs::temp_directory_path(ec) / "texture-upscaler";
    if (ec) work = exeDir / "upscale-work";
    fs::remove_all(work, ec);
    fs::path inDir = work / "in", outDir = work / "out";

    size_t done = 0, failed = 0, finishedNow = 0;
    auto t0 = std::chrono::steady_clock::now();
    auto elapsed = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
    bool gpuError = false;

    for (size_t c0 = 0; c0 < jobs.size(); c0 += kChunk) {
        size_t c1 = std::min(jobs.size(), c0 + kChunk);
        fs::remove_all(work, ec);
        fs::create_directories(inDir, ec);
        fs::create_directories(outDir, ec);

        // Prepare.
        size_t images = 0, before = done + failed;
        for (size_t i = c0; i < c1; i++) {
            Job& j = jobs[i];
            Image img;
            if (!LoadImage(j.src, img) || img.w <= 0 || img.h <= 0) {
                Log("could not read %s (unsupported format?)", j.rel.c_str());
                failed++;
                continue;
            }
            j.w = img.w; j.h = img.h;
            j.alpha = Analyse(img, j.constAlpha);
            char id[24];
            snprintf(id, sizeof(id), "%05zu", i);
            j.id = id;
            BleedTransparent(img);
            j.cells = FindCells(img, cfg.cells);
            bool wrap = cfg.wrap && j.cells.size() == 1;   // a single picture: treat it as tiling
            if (j.cells.size() > 1) Log("%s: atlas, upscaling %zu cells separately", j.rel.c_str(), j.cells.size());
            bool ok = true;
            for (size_t ci = 0; ok && ci < j.cells.size(); ci++) {
                Image padded = PadCell(img, j.cells[ci], kPad, wrap, wrap);
                std::string stem = j.id + "_" + std::to_string(ci);
                ok = SavePng(inDir / (stem + ".png"), padded, 3);
                images++;
                if (ok && j.alpha != kAlphaConst) {
                    Image a = padded;
                    for (auto& p : a.px) { uint32_t v = p >> 24; p = 0xff000000u | v | v << 8 | v << 16; }
                    ok = SavePng(inDir / (stem + "a.png"), a, 3);
                    images++;
                }
            }
            if (!ok) { Log("could not write work files for %s", j.rel.c_str()); failed++; continue; }
            j.prepared = true;
        }

        // Upscale.
        size_t chunkJobs = c1 - c0;
        auto tick = [&] {
            double part = images ? (double)CountPng(outDir) / (double)images : 0;
            double d = (double)before + part * (double)chunkJobs;
            Progress(d, jobs.size(), elapsed(), (double)finishedNow + part * (double)chunkJobs);
        };
        tick();
        if (g_log) { fclose(g_log); g_log = nullptr; }   // Real-ESRGAN appends its own output to the log
        int rc = images ? RunEsrgan(esrgan, inDir, outDir, cfg, logPath, tick) : 0;
#ifdef _WIN32
        g_log = _wfopen(logPath.wstring().c_str(), L"a");
#else
        g_log = fopen(logPath.c_str(), "a");
#endif
        if (rc != 0) Log("realesrgan-ncnn-vulkan exited with code %d (0x%08x)", rc, (unsigned)rc);

        // Collect.
        size_t okHere = 0;
        for (size_t i = c0; i < c1; i++) {
            Job& j = jobs[i];
            if (!j.prepared) continue;
            Image o;
            int f = 0;
            bool bad = false;
            for (size_t ci = 0; !bad && ci < j.cells.size(); ci++) {
                const Cell& c = j.cells[ci];
                std::string stem = j.id + "_" + std::to_string(ci);
                Image rgb, a;
                if (!LoadImage(outDir / (stem + ".png"), rgb)) { Log("no AI output for %s", j.rel.c_str()); bad = true; break; }
                int pw = c.w + 2 * kPad, ph = c.h + 2 * kPad;
                int cf = rgb.w / pw;
                if (cf < 1 || rgb.w != pw * cf || rgb.h != ph * cf || (f && cf != f)) {
                    Log("unexpected output size for %s", j.rel.c_str());
                    bad = true;
                    break;
                }
                if (j.alpha != kAlphaConst && (!LoadImage(outDir / (stem + "a.png"), a) || a.w != rgb.w || a.h != rgb.h)) {
                    Log("no AI output for the alpha of %s", j.rel.c_str());
                    bad = true;
                    break;
                }
                if (!f) {
                    f = cf;
                    o.w = j.w * f; o.h = j.h * f;
                    o.px.assign((size_t)o.w * o.h, 0);
                }
                int off = kPad * f;
                for (int y = 0; y < c.h * f; y++)
                    for (int x = 0; x < c.w * f; x++) {
                        size_t s = (size_t)(y + off) * rgb.w + (x + off);
                        uint32_t alpha = j.constAlpha;
                        if (j.alpha != kAlphaConst) alpha = a.px[s] & 255;
                        o.px[(size_t)(c.y * f + y) * o.w + (c.x * f + x)] = (rgb.px[s] & 0x00ffffffu) | alpha << 24;
                    }
            }
            if (bad) { failed++; continue; }
            if (f != cfg.scale) o = Downscale(o, j.w * cfg.scale, j.h * cfg.scale);
            if (j.alpha == kAlphaBinary)
                for (auto& p : o.px) p = (p & 0x00ffffffu) | ((p >> 24) >= 128 ? 0xff000000u : 0);
            fs::create_directories(j.dst.parent_path(), ec);
            if (!SaveImage(j.dst, o, j.alpha == kAlphaConst && j.constAlpha == 255 ? 3 : 4)) {
                Log("could not write %s", U8(j.dst).c_str());
                failed++;
                continue;
            }
            Log("%s  %dx%d -> %dx%d", j.rel.c_str(), j.w, j.h, o.w, o.h);
            done++;
            okHere++;
            finishedNow++;
        }
        Progress((double)(done + failed), jobs.size(), elapsed(), (double)finishedNow);
        if (images && okHere == 0) { gpuError = true; break; }   // nothing came out: no point going on
    }
    fs::remove_all(work, ec);
    printf("\n\n");

    if (gpuError) {
        printf("Real-ESRGAN did not produce any images, so the upscaler stopped.\n"
               "Usually this means the graphics driver has no Vulkan support or is too old:\n"
               "update the GPU driver (NVIDIA, AMD or Intel) and try again. If the GPU runs out of\n"
               "memory, set tile = 100 in upscale.ini. Details are in\n  %s\n", U8(logPath).c_str());
        return 1;
    }
    printf("Finished in %s: %zu image(s) upscaled", FormatTime(elapsed()).c_str(), done);
    if (failed) printf(", %zu could not be done (see upscale-log.txt)", failed);
    printf(".\nThey are in %s\n\n", U8(outDirUser).c_str());
    printf("Run it again after adding more images: it asks whether to replace or skip the ones already done.\n");
    return failed ? 2 : 0;
}

int main(int argc, char** argv) {
#ifdef _WIN32
    SetConsoleTitleA("Texture Upscaler");
    SetConsoleOutputCP(CP_UTF8);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
#endif
    Config cfg;
    int rc = Run(argc, argv, cfg);
    if (g_log) fclose(g_log);
    Pause(cfg);
    return rc;
}
