// mmv3-setup-helper - the work behind the MMV3 setup.
//
//   probe   <source>                     check that <source> holds the game, print what was found
//   extract <source> <folder>            copy the game's files (and CD music as WAV) into <folder>
//   fetch   <owner/repo> <folder> [zip]  download the newest MMV3 release from GitHub and unpack it,
//                                        or unpack [zip] if the download fails
//   fetch-asset <owner/repo> <part> <folder>  download and unpack the newest release's zip whose
//                                        name contains <part> (e.g. "upscaler")
//
// <source> is a disc image (.iso, .bin, .img, .mdf, or a .cue sheet), a drive letter with the disc
// in it, or a folder holding a copy of the disc. Disc images are read directly (ISO 9660 and
// Joliet), so nothing is mounted. Only the user's own disc is read: setup ships no game files.
//
// Exit codes: 0 ok, 1 bad arguments, 2 source unreadable, 3 not the game, 4 game files missing,
// 5 copy failed, 6 download and fallback both failed.
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include "miniz.h"

#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>
#include <winioctl.h>
#include <shellapi.h>
#endif

namespace fs = std::filesystem;

static std::string Lower(std::string s) {
    for (auto& c : s) c = (char)tolower((unsigned char)c);
    return s;
}
static std::string Upper(std::string s) {
    for (auto& c : s) c = (char)toupper((unsigned char)c);
    return s;
}
static fs::path U8(const std::string& s) { return fs::u8path(s); }
static std::string PathU8(const fs::path& p) { return p.u8string(); }

// ------------------------------------------------------------------ SHA-256 (for the exe check)
struct Sha256 {
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    uint8_t buf[64];
    uint64_t len = 0;
    size_t n = 0;
    static uint32_t R(uint32_t x, int k) { return (x >> k) | (x << (32 - k)); }
    void Block(const uint8_t* p) {
        static const uint32_t K[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98,
            0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
            0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8,
            0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
            0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819,
            0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
            0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
            0xc67178f2};
        uint32_t w[64];
        for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[i * 4] << 24 | p[i * 4 + 1] << 16 | p[i * 4 + 2] << 8 | p[i * 4 + 3];
        for (int i = 16; i < 64; i++) {
            uint32_t s0 = R(w[i - 15], 7) ^ R(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = R(w[i - 2], 17) ^ R(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; i++) {
            uint32_t t1 = hh + (R(e, 6) ^ R(e, 11) ^ R(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
            uint32_t t2 = (R(a, 2) ^ R(a, 13) ^ R(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    void Add(const void* data, size_t size) {
        const uint8_t* p = (const uint8_t*)data;
        len += size;
        while (size) {
            size_t k = std::min(size, 64 - n);
            memcpy(buf + n, p, k);
            n += k; p += k; size -= k;
            if (n == 64) { Block(buf); n = 0; }
        }
    }
    std::string Hex() {
        uint64_t bits = len * 8;
        uint8_t pad = 0x80;
        Add(&pad, 1);
        uint8_t z = 0;
        while (n != 56) Add(&z, 1);
        uint8_t l[8];
        for (int i = 0; i < 8; i++) l[i] = (uint8_t)(bits >> (56 - 8 * i));
        Add(l, 8);
        char out[65];
        for (int i = 0; i < 8; i++) snprintf(out + i * 8, 9, "%08x", h[i]);
        return out;
    }
};

// Known good game executables (SHA-256). Others are accepted with a warning.
static const char* const kKnownExe[] = {
    "60e701cf0886d5a976510784b84c2617d88f6e815b0920adbe057f37c7fe2c4d",   // English retail (MICRO.ENG)
    "2ff81b6022d8c904c249a1d1c6ba155e28724a2ced5bb9d150b018506e93dfaf",   // same, self-check renamed to micro.exe
};

// ------------------------------------------------------------------ sources
struct Entry {
    std::string path;   // relative, '/' separated, as on the disc
    bool dir = false;
    uint64_t size = 0;
    uint32_t lba = 0;   // disc images
};

struct AudioTrack {
    int number = 0;
    uint64_t sectors = 0;
    // image tracks
    std::string file;
    uint64_t offset = 0;   // byte offset of the first sector in file
    bool bigEndian = false;
    // drive tracks
    uint32_t lba = 0;
};

using Sink = std::function<bool(const void*, size_t)>;

struct Source {
    virtual ~Source() {}
    virtual bool List(std::vector<Entry>& out, std::string& err) = 0;
    virtual bool Read(const Entry& e, const Sink& sink) = 0;
    virtual std::vector<AudioTrack> Audio() { return {}; }
    virtual bool ReadAudio(const AudioTrack&, const Sink&) { return false; }
};

// One data track inside an image file.
struct DataTrack {
    std::string file;
    uint64_t base = 0;   // byte offset of sector 0 of the track
    int secSize = 2048;
    int dataOff = 0;
};

static bool ReadAt(std::ifstream& f, uint64_t off, void* buf, size_t n) {
    f.clear();
    f.seekg((std::streamoff)off);
    f.read((char*)buf, (std::streamsize)n);
    return (size_t)f.gcount() == n;
}

// Tries the usual sector layouts until the ISO 9660 signature turns up.
static bool DetectLayout(DataTrack& t) {
    std::ifstream f(U8(t.file), std::ios::binary);
    if (!f) return false;
    static const int layouts[][2] = {{2048, 0}, {2352, 16}, {2352, 24}, {2336, 8}, {2448, 16}, {2448, 24}};
    for (auto& l : layouts) {
        char sig[6];
        if (ReadAt(f, t.base + 16ull * l[0] + l[1], sig, 6) && !memcmp(sig + 1, "CD001", 5)) {
            t.secSize = l[0];
            t.dataOff = l[1];
            return true;
        }
    }
    return false;
}

static std::string Ucs2BeToUtf8(const uint8_t* p, size_t n) {
    std::string s;
    for (size_t i = 0; i + 1 < n; i += 2) {
        unsigned c = p[i] << 8 | p[i + 1];
        if (c < 0x80) s += (char)c;
        else if (c < 0x800) { s += (char)(0xC0 | c >> 6); s += (char)(0x80 | (c & 63)); }
        else { s += (char)(0xE0 | c >> 12); s += (char)(0x80 | (c >> 6 & 63)); s += (char)(0x80 | (c & 63)); }
    }
    return s;
}

struct ImageSource : Source {
    DataTrack track;
    std::vector<AudioTrack> audio;
    std::ifstream f;

    bool Sector(uint32_t lba, uint8_t* out) { return ReadAt(f, track.base + (uint64_t)lba * track.secSize + track.dataOff, out, 2048); }

    bool List(std::vector<Entry>& out, std::string& err) override {
        f.open(U8(track.file), std::ios::binary);
        if (!f) { err = "could not open " + track.file; return false; }
        uint8_t vd[2048];
        uint32_t rootLba = 0, rootSize = 0;
        bool joliet = false;
        for (uint32_t s = 16; s < 64; s++) {
            if (!Sector(s, vd) || memcmp(vd + 1, "CD001", 5)) break;
            if (vd[0] == 255) break;
            bool isJoliet = vd[0] == 2 && vd[88] == '%' && vd[89] == '/' && (vd[90] == '@' || vd[90] == 'C' || vd[90] == 'E');
            if ((vd[0] == 1 && !joliet) || isJoliet) {
                const uint8_t* r = vd + 156;
                memcpy(&rootLba, r + 2, 4);
                memcpy(&rootSize, r + 10, 4);
                joliet = isJoliet;
            }
        }
        if (!rootLba) { err = "no ISO 9660 file system found in the image"; return false; }
        std::vector<std::pair<std::string, std::pair<uint32_t, uint32_t>>> stack{{"", {rootLba, rootSize}}};
        int guard = 0;
        while (!stack.empty()) {
            auto cur = stack.back();
            stack.pop_back();
            if (++guard > 20000) { err = "directory tree too large"; return false; }
            uint32_t lba = cur.second.first, size = cur.second.second;
            std::vector<uint8_t> dir(((size + 2047) / 2048) * 2048);
            for (uint32_t i = 0; i < dir.size() / 2048; i++)
                if (!Sector(lba + i, dir.data() + i * 2048)) { err = "read error in a directory"; return false; }
            size_t pos = 0;
            while (pos < size) {
                uint8_t len = dir[pos];
                if (len == 0) { pos = (pos / 2048 + 1) * 2048; continue; }
                if (pos + len > dir.size() || len < 34) break;
                const uint8_t* r = &dir[pos];
                uint8_t nl = r[32];
                pos += len;
                if (nl == 1 && (r[33] == 0 || r[33] == 1)) continue;
                std::string name = joliet ? Ucs2BeToUtf8(r + 33, nl) : std::string((const char*)r + 33, nl);
                size_t semi = name.find(';');
                if (semi != std::string::npos) name.resize(semi);
                if (!name.empty() && name.back() == '.') name.pop_back();
                if (name.empty() || name == "." || name == ".." || name.find('/') != std::string::npos ||
                    name.find('\\') != std::string::npos)
                    continue;
                Entry e;
                e.path = cur.first.empty() ? name : cur.first + "/" + name;
                e.dir = (r[25] & 2) != 0;
                memcpy(&e.lba, r + 2, 4);
                uint32_t sz;
                memcpy(&sz, r + 10, 4);
                e.size = sz;
                out.push_back(e);
                if (e.dir) stack.push_back({e.path, {e.lba, sz}});
            }
        }
        return true;
    }

    bool Read(const Entry& e, const Sink& sink) override {
        uint8_t buf[2048];
        uint64_t left = e.size;
        for (uint32_t s = e.lba; left; s++) {
            if (!Sector(s, buf)) return false;
            size_t n = (size_t)std::min<uint64_t>(left, 2048);
            if (!sink(buf, n)) return false;
            left -= n;
        }
        return true;
    }

    std::vector<AudioTrack> Audio() override { return audio; }

    bool ReadAudio(const AudioTrack& t, const Sink& sink) override {
        std::ifstream a(U8(t.file), std::ios::binary);
        if (!a) return false;
        std::vector<char> buf(2352 * 64);
        uint64_t left = t.sectors * 2352;
        a.seekg((std::streamoff)t.offset);
        while (left) {
            size_t n = (size_t)std::min<uint64_t>(left, buf.size());
            a.read(buf.data(), (std::streamsize)n);
            if ((size_t)a.gcount() != n) return false;
            if (t.bigEndian)
                for (size_t i = 0; i + 1 < n; i += 2) std::swap(buf[i], buf[i + 1]);
            if (!sink(buf.data(), n)) return false;
            left -= n;
        }
        return true;
    }
};

// A .cue sheet: the first data track holds the files, AUDIO tracks hold the music.
static std::unique_ptr<ImageSource> OpenCue(const std::string& cuePath, std::string& err) {
    std::ifstream c(U8(cuePath));
    if (!c) { err = "could not open " + cuePath; return nullptr; }
    fs::path dir = U8(cuePath).parent_path();
    struct T { int num; std::string type, file; bool be; int64_t idx0 = -1, idx1 = -1; };
    std::vector<T> tracks;
    std::string line, file;
    bool be = false;
    auto msf = [](const std::string& s) -> int64_t {
        int m, sec, fr;
        if (sscanf(s.c_str(), "%d:%d:%d", &m, &sec, &fr) != 3) return -1;
        return ((int64_t)m * 60 + sec) * 75 + fr;
    };
    while (std::getline(c, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t a = line.find_first_not_of(" \t");
        if (a == std::string::npos) continue;
        std::string l = line.substr(a), key = Upper(l.substr(0, l.find(' ')));
        if (key == "FILE") {
            size_t q1 = l.find('"'), q2 = l.rfind('"');
            std::string name;
            std::string rest;
            if (q1 != std::string::npos && q2 > q1) { name = l.substr(q1 + 1, q2 - q1 - 1); rest = l.substr(q2 + 1); }
            else { std::string t = l.substr(5); name = t.substr(0, t.rfind(' ')); rest = t.substr(t.rfind(' ')); }
            be = Upper(rest).find("MOTOROLA") != std::string::npos;
            fs::path p = U8(name);
            if (!fs::exists(p)) p = dir / p.filename();
            file = PathU8(p);
        } else if (key == "TRACK") {
            T t;
            char type[32] = "";
            if (sscanf(l.c_str() + 5, "%d %31s", &t.num, type) < 2) continue;
            t.type = Upper(type);
            t.file = file;
            t.be = be;
            tracks.push_back(t);
        } else if (key == "INDEX" && !tracks.empty()) {
            int n;
            char pos[32];
            if (sscanf(l.c_str() + 5, "%d %31s", &n, pos) == 2) {
                if (n == 0) tracks.back().idx0 = msf(pos);
                if (n == 1) tracks.back().idx1 = msf(pos);
            }
        }
    }
    if (tracks.empty()) { err = "the .cue sheet lists no tracks"; return nullptr; }
    auto src = std::make_unique<ImageSource>();
    bool haveData = false;
    for (size_t i = 0; i < tracks.size(); i++) {
        T& t = tracks[i];
        if (t.idx1 < 0) continue;
        int secSize = t.type == "AUDIO" ? 2352 : t.type.find("/2048") != std::string::npos ? 2048
                    : t.type.find("/2336") != std::string::npos ? 2336 : 2352;
        uint64_t start = (uint64_t)t.idx1 * secSize;   // assumes one sector size per file, as rippers write it
        if (t.type != "AUDIO") {
            if (haveData) continue;
            src->track.file = t.file;
            src->track.base = start;
            if (!DetectLayout(src->track)) { err = "the data track in " + t.file + " is not an ISO 9660 disc"; return nullptr; }
            haveData = true;
            continue;
        }
        uint64_t endSector;
        std::error_code ec;
        if (i + 1 < tracks.size() && tracks[i + 1].file == t.file)
            endSector = (uint64_t)(tracks[i + 1].idx0 >= 0 ? tracks[i + 1].idx0 : tracks[i + 1].idx1);
        else
            endSector = (uint64_t)fs::file_size(U8(t.file), ec) / 2352;
        if (ec || endSector <= (uint64_t)t.idx1) continue;
        AudioTrack a;
        a.number = t.num;
        a.file = t.file;
        a.offset = start;
        a.sectors = endSector - (uint64_t)t.idx1;
        a.bigEndian = t.be;
        src->audio.push_back(a);
    }
    if (!haveData) { err = "the .cue sheet has no data track"; return nullptr; }
    return src;
}

struct DirSource : Source {
    fs::path root;
    std::string drive;   // "D:" when root is a CD drive (for the audio tracks)

    bool List(std::vector<Entry>& out, std::string& err) override {
        std::error_code ec;
        fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
        if (ec) { err = "could not read " + PathU8(root) + " (is the disc in the drive?)"; return false; }
        int n = 0;
        for (; it != end; it.increment(ec)) {
            if (ec) break;
            if (++n > 50000) break;
            Entry e;
            e.path = PathU8(fs::relative(it->path(), root, ec));
            std::replace(e.path.begin(), e.path.end(), '\\', '/');
            e.dir = it->is_directory(ec);
            e.size = e.dir ? 0 : it->file_size(ec);
            out.push_back(e);
        }
        if (out.empty()) { err = PathU8(root) + " is empty (is the disc in the drive?)"; return false; }
        return true;
    }

    bool Read(const Entry& e, const Sink& sink) override {
        std::ifstream f(root / U8(e.path), std::ios::binary);
        if (!f) return false;
        std::vector<char> buf(1 << 16);
        uint64_t total = 0;
        while (f) {
            f.read(buf.data(), (std::streamsize)buf.size());
            std::streamsize n = f.gcount();
            if (n <= 0) break;
            if (!sink(buf.data(), (size_t)n)) return false;
            total += (uint64_t)n;
        }
        return total == e.size;
    }

#ifdef _WIN32
    // Audio CD tracks straight from the drive (IOCTL_CDROM_READ_TOC / IOCTL_CDROM_RAW_READ).
    struct TocTrack { UCHAR Reserved, Control_Adr, TrackNumber, Reserved1, Address[4]; };
    struct Toc { UCHAR Length[2], FirstTrack, LastTrack; TocTrack Tracks[100]; };
    struct RawReadInfo { LARGE_INTEGER DiskOffset; ULONG SectorCount; ULONG TrackMode; };
    static const DWORD kReadToc = 0x00024000, kRawRead = 0x0002403E;   // CTL_CODE(FILE_DEVICE_CD_ROM, ...)

    HANDLE OpenDrive() {
        std::string dev = "\\\\.\\" + drive;
        return CreateFileA(dev.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    }

    std::vector<AudioTrack> Audio() override {
        std::vector<AudioTrack> out;
        if (drive.empty()) return out;
        HANDLE h = OpenDrive();
        if (h == INVALID_HANDLE_VALUE) return out;
        Toc toc = {};
        DWORD got = 0;
        if (DeviceIoControl(h, kReadToc, nullptr, 0, &toc, sizeof(toc), &got, nullptr)) {
            auto lba = [](const TocTrack& t) {
                return (uint32_t)(((t.Address[1] * 60 + t.Address[2]) * 75 + t.Address[3]) - 150);
            };
            int count = toc.LastTrack - toc.FirstTrack + 1;
            for (int i = 0; i < count && i < 99; i++) {
                const TocTrack& t = toc.Tracks[i];
                if (t.Control_Adr & 0x40) continue;   // data track
                AudioTrack a;
                a.number = t.TrackNumber;
                a.lba = lba(t);
                uint32_t next = lba(toc.Tracks[i + 1]);   // the lead-out follows the last track
                if (next <= a.lba) continue;
                a.sectors = next - a.lba;
                out.push_back(a);
            }
        }
        CloseHandle(h);
        return out;
    }

    bool ReadAudio(const AudioTrack& t, const Sink& sink) override {
        HANDLE h = OpenDrive();
        if (h == INVALID_HANDLE_VALUE) return false;
        const ULONG kChunk = 20;
        std::vector<char> buf(2352 * kChunk);
        bool ok = true;
        for (uint64_t s = 0; s < t.sectors && ok;) {
            RawReadInfo info = {};
            info.DiskOffset.QuadPart = (LONGLONG)(t.lba + s) * 2048;
            info.SectorCount = (ULONG)std::min<uint64_t>(kChunk, t.sectors - s);
            info.TrackMode = 2;   // CDDA
            DWORD got = 0;
            bool read = false;
            for (int retry = 0; retry < 3 && !read; retry++)
                read = DeviceIoControl(h, kRawRead, &info, sizeof(info), buf.data(), info.SectorCount * 2352, &got, nullptr);
            if (!read) { ok = false; break; }
            ok = sink(buf.data(), (size_t)info.SectorCount * 2352);
            s += info.SectorCount;
        }
        CloseHandle(h);
        return ok;
    }
#endif
};

static std::unique_ptr<Source> OpenSource(const std::string& arg, std::string& err) {
    std::string a = arg;
    while (a.size() > 3 && (a.back() == '\\' || a.back() == '/')) a.pop_back();
    if (a.size() == 2 && a[1] == ':') a += "\\";
    std::error_code ec;
    fs::path p = U8(a);
    if (fs::is_directory(p, ec)) {
        auto d = std::make_unique<DirSource>();
        d->root = p;
#ifdef _WIN32
        if (a.size() == 3 && a[1] == ':') {
            std::string r = a.substr(0, 2) + "\\";
            if (GetDriveTypeA(r.c_str()) == DRIVE_CDROM) d->drive = a.substr(0, 2);
        }
#endif
        return d;
    }
    if (!fs::is_regular_file(p, ec)) { err = "could not find " + arg; return nullptr; }
    std::string ext = Lower(p.extension().u8string());
    if (ext == ".cue") return OpenCue(a, err);
    // A .bin with a .cue next to it: use the sheet, so the music tracks are found too.
    fs::path cue = p;
    cue.replace_extension(".cue");
    if (ext != ".iso" && fs::is_regular_file(cue, ec)) {
        auto s = OpenCue(PathU8(cue), err);
        if (s) return s;
    }
    auto s = std::make_unique<ImageSource>();
    s->track.file = a;
    if (!DetectLayout(s->track)) {
        err = PathU8(p.filename()) + " is not a CD image this setup can read (expected an ISO 9660 .iso, .bin/.cue, .img or .mdf)";
        return nullptr;
    }
    return s;
}

// ------------------------------------------------------------------ finding the game on the disc
struct Game {
    std::string root;                  // prefix of the game folder inside the source ("" = top)
    std::vector<const Entry*> files;   // what will be copied (relative to root)
    const Entry* exe = nullptr;        // the executable to install as MICRO.EXE
    std::string exeHash;
    uint64_t bytes = 0;
    std::vector<std::string> missing;
};

static const char* const kDataDirs[] = {"LEVELS", "STREAMS", "TUNES", "LOGOS"};
static const char* const kExeNames[] = {"MICRO.EXE", "MICRO.ENG", "MICRO.FRA", "MICRO.GER", "MICRO.ITA", "MICRO.SPA"};

static std::string RelTo(const std::string& root, const std::string& path) {
    return root.empty() ? path : path.substr(root.size() + 1);
}

static bool FindGame(const std::vector<Entry>& all, Game& g) {
    // The game folder is the one whose LEVELS folder holds CARS.BIN.
    bool found = false;
    for (auto& e : all) {
        std::string up = Upper(e.path);
        if (e.dir || !(up == "LEVELS/CARS.BIN" || (up.size() > 16 && up.compare(up.size() - 16, 16, "/LEVELS/CARS.BIN") == 0)))
            continue;
        g.root = e.path.substr(0, e.path.size() - 15);
        if (!g.root.empty()) g.root.pop_back();
        found = true;
        break;
    }
    if (!found) return false;
    std::map<std::string, const Entry*> top;
    for (auto& e : all) {
        if (!g.root.empty() && Upper(e.path).rfind(Upper(g.root) + "/", 0) != 0) continue;
        std::string rel = RelTo(g.root, e.path), up = Upper(rel);
        if (e.dir) continue;
        size_t slash = up.find('/');
        bool take = false;
        if (slash != std::string::npos) {
            for (auto d : kDataDirs) if (up.compare(0, slash, d) == 0 && strlen(d) == slash) take = true;
        } else {
            std::string ext = up.size() > 4 ? up.substr(up.size() - 4) : "";
            take = up.rfind("MICRO.", 0) == 0 || up == "SMACKW32.DLL" || ext == ".SMK" || ext == ".AVI" || up == "HELP.TXT";
            top[up] = &e;
        }
        if (take) { g.files.push_back(&e); g.bytes += e.size; }
    }
    for (auto n : kExeNames) {
        auto it = top.find(n);
        if (it != top.end() && it->second->size > 100000) { g.exe = it->second; break; }
    }
    auto have = [&](const char* rel) {
        for (auto f : g.files) if (Upper(RelTo(g.root, f->path)) == rel) return true;
        return false;
    };
    if (!g.exe) g.missing.push_back("MICRO.EXE (the game program)");
    if (!have("SMACKW32.DLL")) g.missing.push_back("SMACKW32.DLL (video player)");
    for (auto r : {"LEVELS/CARS.BIN", "LEVELS/FRONT/FRONTEND.BIN", "LEVELS/FRONT/FRONTEND.TBS"})
        if (!have(r)) g.missing.push_back(r);
    bool streams = false;
    for (auto f : g.files) if (Upper(RelTo(g.root, f->path)).rfind("STREAMS/", 0) == 0) streams = true;
    if (!streams) g.missing.push_back("STREAMS (videos)");
    return true;
}

// ------------------------------------------------------------------ WAV output
static void Put32(std::vector<uint8_t>& v, uint32_t x) { for (int i = 0; i < 4; i++) v.push_back((uint8_t)(x >> (8 * i))); }
static void Put16(std::vector<uint8_t>& v, uint16_t x) { v.push_back((uint8_t)x); v.push_back((uint8_t)(x >> 8)); }

static std::vector<uint8_t> WavHeader(uint32_t dataBytes) {
    std::vector<uint8_t> h;
    h.insert(h.end(), {'R', 'I', 'F', 'F'});
    Put32(h, 36 + dataBytes);
    h.insert(h.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '});
    Put32(h, 16);
    Put16(h, 1);          // PCM
    Put16(h, 2);          // stereo
    Put32(h, 44100);
    Put32(h, 44100 * 4);
    Put16(h, 4);
    Put16(h, 16);
    h.insert(h.end(), {'d', 'a', 't', 'a'});
    Put32(h, dataBytes);
    return h;
}

// ------------------------------------------------------------------ commands
static int Probe(const std::string& arg, std::unique_ptr<Source>& src, std::vector<Entry>& all, Game& g, bool quiet) {
    std::string err;
    src = OpenSource(arg, err);
    if (!src || !src->List(all, err)) {
        printf("ERROR: %s\n", err.c_str());
        return 2;
    }
    if (!FindGame(all, g)) {
        printf("ERROR: This disc does not contain the game (no LEVELS\\CARS.BIN was found).\n");
        return 3;
    }
    if (!g.missing.empty()) {
        printf("ERROR: The game's files on this disc are incomplete. Missing:\n");
        for (auto& m : g.missing) printf("  %s\n", m.c_str());
        return 4;
    }
    Sha256 sha;
    src->Read(*g.exe, [&](const void* p, size_t n) { sha.Add(p, n); return true; });
    g.exeHash = sha.Hex();
    bool known = false;
    for (auto k : kKnownExe) if (g.exeHash == k) known = true;
    if (!quiet) {
        auto audio = src->Audio();
        printf("OK: Found the game%s%s: %zu files, %.0f MB.\n", g.root.empty() ? "" : " in ", g.root.c_str(),
               g.files.size(), g.bytes / 1048576.0);
        printf("Program: %s (%s)\n", RelTo(g.root, g.exe->path).c_str(), known ? "known version" : "unknown version, may not work with MMV3");
        if (audio.empty())
            printf("Music: no CD audio tracks in this source. The game's music is on the disc's audio tracks, which a .iso "
                   "cannot hold; use a .cue/.bin image or the disc itself to get it.\n");
        else
            printf("Music: %zu CD audio tracks.\n", audio.size());
    }
    return 0;
}

static int Extract(const std::string& arg, const std::string& destArg) {
    std::unique_ptr<Source> src;
    std::vector<Entry> all;
    Game g;
    int r = Probe(arg, src, all, g, false);
    if (r) return r;
    fs::path dest = U8(destArg);
    std::error_code ec;
    fs::create_directories(dest, ec);
    uint64_t done = 0;
    int lastPct = -1;
    size_t n = 0;
    for (auto e : g.files) {
        std::string rel = RelTo(g.root, e->path);
        fs::path out = dest / U8(rel);
        fs::create_directories(out.parent_path(), ec);
        std::ofstream o(out, std::ios::binary | std::ios::trunc);
        bool ok = o && src->Read(*e, [&](const void* p, size_t k) { o.write((const char*)p, (std::streamsize)k); return (bool)o; });
        o.close();
        if (!ok || !o) {
            printf("ERROR: could not copy %s\n", rel.c_str());
            return 5;
        }
        // The game's files come off the disc read-only; the game writes some of them.
        fs::permissions(out, fs::perms::owner_write, fs::perm_options::add, ec);
        done += e->size;
        n++;
        int pct = g.bytes ? (int)(done * 100 / g.bytes) : 100;
        if (pct / 5 != lastPct / 5 || n == g.files.size()) {
            printf("Copying game files... %d%% (%zu of %zu)\n", pct, n, g.files.size());
            fflush(stdout);
            lastPct = pct;
        }
    }
    // The program is installed as MICRO.EXE. The original checks for its language file (MICRO.ENG
    // and so on) on the game drive, so that copy stays next to it.
    std::string exeRel = RelTo(g.root, g.exe->path);
    if (Upper(exeRel) != "MICRO.EXE") {
        fs::copy_file(dest / U8(exeRel), dest / "MICRO.EXE", fs::copy_options::overwrite_existing, ec);
        if (ec) { printf("ERROR: could not create MICRO.EXE: %s\n", ec.message().c_str()); return 5; }
        printf("Installed %s as MICRO.EXE\n", exeRel.c_str());
    }
    auto audio = src->Audio();
    if (!audio.empty()) {
        fs::create_directories(dest / "music", ec);
        size_t k = 0;
        for (auto& t : audio) {
            k++;
            char name[32];
            snprintf(name, sizeof(name), "track%02d.wav", t.number);
            printf("Saving music: CD track %d (%zu of %zu)...\n", t.number, k, audio.size());
            fflush(stdout);
            uint64_t bytes = t.sectors * 2352;
            if (bytes > 0xFFFFFFF0ull) continue;
            fs::path out = dest / "music" / name;
            std::ofstream o(out, std::ios::binary | std::ios::trunc);
            auto h = WavHeader((uint32_t)bytes);
            o.write((const char*)h.data(), (std::streamsize)h.size());
            bool ok = src->ReadAudio(t, [&](const void* p, size_t k) { o.write((const char*)p, (std::streamsize)k); return (bool)o; });
            o.close();
            if (!ok || !o) {
                printf("WARNING: could not read music track %d; the game will play without it.\n", t.number);
                fs::remove(out, ec);
            }
        }
    }
    printf("Game files installed.\n");
    return 0;
}

// ------------------------------------------------------------------ release download
static bool UnpackZip(const std::vector<uint8_t>& zip, const fs::path& dest) {
    mz_zip_archive za;
    memset(&za, 0, sizeof(za));
    if (!mz_zip_reader_init_mem(&za, zip.data(), zip.size(), 0)) { printf("ERROR: the release is not a valid zip file\n"); return false; }
    std::error_code ec;
    bool ok = true;
    int files = 0;
    for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&za) && ok; i++) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&za, i, &st)) { ok = false; break; }
        std::string name = st.m_filename;
        std::replace(name.begin(), name.end(), '\\', '/');
        if (name.empty() || name[0] == '/' || name.find(':') != std::string::npos || name.find("..") != std::string::npos) continue;
        fs::path out = dest / U8(name);
        if (mz_zip_reader_is_file_a_directory(&za, i)) { fs::create_directories(out, ec); continue; }
        fs::create_directories(out.parent_path(), ec);
        // Keep the player's own settings on a reinstall or update.
        if (Lower(name) == "mmv3.ini" && fs::exists(out, ec)) out = dest / "mmv3.ini.new";
        size_t size = 0;
        void* p = mz_zip_reader_extract_to_heap(&za, i, &size, 0);
        if (!p) { ok = false; break; }
        std::ofstream o(out, std::ios::binary | std::ios::trunc);
        o.write((const char*)p, (std::streamsize)size);
        mz_free(p);
        if (!o) { printf("ERROR: could not write %s\n", name.c_str()); ok = false; }
        files++;
    }
    mz_zip_reader_end(&za);
    if (ok) printf("Unpacked %d files.\n", files);
    return ok;
}

#ifdef _WIN32
static std::wstring W(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(n ? n - 1 : 0, L'\0');
    if (n) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
    return w;
}

static bool HttpGet(const std::string& url, const char* accept, std::vector<uint8_t>& body, std::string& err) {
    URL_COMPONENTS uc = {};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256], path[2048];
    uc.lpszHostName = host; uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path; uc.dwUrlPathLength = 2048;
    wchar_t extra[2048];
    uc.lpszExtraInfo = extra; uc.dwExtraInfoLength = 2048;
    std::wstring wurl = W(url);
    if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc)) { err = "bad URL"; return false; }
    std::wstring fullPath = std::wstring(path) + extra;
    HINTERNET s = WinHttpOpen(L"MMV3-Setup/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) { err = "WinHTTP unavailable"; return false; }
    // TLS 1.2 on older Windows where it is not on by default.
    DWORD protocols = 0x00000800 | 0x00002000;   // TLS1_2 | TLS1_3
    if (!WinHttpSetOption(s, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) {
        protocols = 0x00000800;
        WinHttpSetOption(s, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
    }
    HINTERNET c = WinHttpConnect(s, host, uc.nPort, 0);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", fullPath.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                               uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
          : nullptr;
    bool ok = false;
    if (r) {
        std::wstring hdr = L"Accept: " + W(accept) + L"\r\n";
        if (WinHttpSendRequest(r, hdr.c_str(), (DWORD)-1, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(r, nullptr)) {
            DWORD status = 0, sz = sizeof(status);
            WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &sz, nullptr);
            DWORD avail = 0;
            while (WinHttpQueryDataAvailable(r, &avail) && avail) {
                size_t old = body.size();
                body.resize(old + avail);
                DWORD got = 0;
                if (!WinHttpReadData(r, body.data() + old, avail, &got)) break;
                body.resize(old + got);
            }
            ok = status == 200;
            if (!ok) err = "HTTP " + std::to_string(status);
        } else {
            err = "no connection (error " + std::to_string(GetLastError()) + ")";
        }
        WinHttpCloseHandle(r);
    } else {
        err = "no connection";
    }
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return ok;
}
#else
static bool HttpGet(const std::string&, const char*, std::vector<uint8_t>&, std::string& err) {
    err = "downloads are only built into the Windows version";
    return false;
}
#endif

// Pulls "key": "value" pairs out of the GitHub release JSON (no JSON library needed for this).
static std::vector<std::string> JsonStrings(const std::string& json, const std::string& key) {
    std::vector<std::string> out;
    std::string pat = "\"" + key + "\"";
    for (size_t p = json.find(pat); p != std::string::npos; p = json.find(pat, p + 1)) {
        size_t q = json.find('"', json.find(':', p + pat.size()) + 1);
        if (q == std::string::npos) break;
        std::string v;
        for (size_t i = q + 1; i < json.size() && json[i] != '"'; i++) {
            if (json[i] == '\\' && i + 1 < json.size()) i++;
            v += json[i];
        }
        out.push_back(v);
    }
    return out;
}

static int Fetch(const std::string& repo, const std::string& destArg, const std::string& fallback, const std::string& pattern) {
    fs::path dest = U8(destArg);
    std::error_code ec;
    fs::create_directories(dest, ec);
    std::vector<uint8_t> body;
    std::string err;
    printf("Asking GitHub for the newest release of %s...\n", repo.c_str());
    fflush(stdout);
    if (HttpGet("https://api.github.com/repos/" + repo + "/releases/latest", "application/vnd.github+json", body, err)) {
        std::string json(body.begin(), body.end());
        auto tags = JsonStrings(json, "tag_name");
        auto urls = JsonStrings(json, "browser_download_url");
        std::string pick;
        for (auto& u : urls) {
            std::string l = Lower(u.substr(u.rfind('/') + 1));
            bool zip = l.size() > 4 && l.substr(l.size() - 4) == ".zip";
            bool tool = l.find("upscaler") != std::string::npos || l.find("texdump") != std::string::npos;
            if (zip && l.find(pattern) != std::string::npos && (pattern != "win32" || !tool)) { pick = u; break; }
        }
        if (!pick.empty()) {
            printf("Downloading %s %s...\n", tags.empty() ? "" : tags[0].c_str(), pick.substr(pick.rfind('/') + 1).c_str());
            fflush(stdout);
            std::vector<uint8_t> zip;
            if (HttpGet(pick, "application/octet-stream", zip, err) && UnpackZip(zip, dest)) {
                printf("Installed %s from GitHub.\n", pick.substr(pick.rfind('/') + 1).c_str());
                return 0;
            }
            printf("Download failed: %s\n", err.c_str());
        } else {
            printf("The newest release has no %s download.\n", pattern == "win32" ? "MMV3" : pattern.c_str());
        }
    } else {
        printf("Could not reach GitHub: %s\n", err.c_str());
    }
    if (!fallback.empty()) {
        std::ifstream f(U8(fallback), std::ios::binary);
        std::vector<uint8_t> zip((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        if (!zip.empty() && UnpackZip(zip, dest)) {
            printf("Installed the copy of MMV3 included with this setup instead.\n");
            return 0;
        }
    }
    printf("ERROR: the download did not work.\n");
    return 6;
}

// ------------------------------------------------------------------ main
int main(int argc, char** argv) {
    std::vector<std::string> args(argv, argv + argc);
#ifdef _WIN32
    // UTF-8 arguments, so folders with any characters in their names work.
    int wn = 0;
    LPWSTR* wa = CommandLineToArgvW(GetCommandLineW(), &wn);
    if (wa) {
        args.clear();
        for (int i = 0; i < wn; i++) {
            int n = WideCharToMultiByte(CP_UTF8, 0, wa[i], -1, nullptr, 0, nullptr, nullptr);
            std::string s(n ? n - 1 : 0, '\0');
            if (n) WideCharToMultiByte(CP_UTF8, 0, wa[i], -1, &s[0], n, nullptr, nullptr);
            args.push_back(s);
        }
        LocalFree(wa);
    }
    SetConsoleOutputCP(CP_UTF8);
#endif
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (args.size() >= 3 && args[1] == "probe") {
        std::unique_ptr<Source> src;
        std::vector<Entry> all;
        Game g;
        return Probe(args[2], src, all, g, false);
    }
    if (args.size() >= 4 && args[1] == "extract") return Extract(args[2], args[3]);
    if (args.size() >= 4 && args[1] == "fetch") return Fetch(args[2], args[3], args.size() >= 5 ? args[4] : "", "win32");
    if (args.size() >= 5 && args[1] == "fetch-asset") return Fetch(args[2], args[4], "", Lower(args[3]));
    printf("usage: mmv3-setup-helper probe <image|drive|folder>\n"
           "       mmv3-setup-helper extract <image|drive|folder> <install folder>\n"
           "       mmv3-setup-helper fetch <owner/repo> <install folder> [fallback.zip]\n"
           "       mmv3-setup-helper fetch-asset <owner/repo> <name part> <folder>\n");
    return 1;
}
