// CD music without the disc.
//
// The game plays its race and menu music as CD audio tracks through MCI ("cdaudio" device,
// MCI_PLAY from track N in TMSF format) and sets the music volume with auxSetVolume on the CD
// audio mixer line. A disc image (.iso) has no audio tracks and modern PCs rarely have a CD
// drive, so the MMV3 setup rips the disc's audio tracks to music\trackNN.wav. When that folder
// has at least one track, these hooks answer the game's cdaudio calls and play the files instead.
// Without the files everything goes to the real MCI, so a disc in the drive still works.
#include "common.h"
#include <mmsystem.h>
#include <atomic>
#include <string>

namespace {

const MCIDEVICEID kCdDevice = 0x4D56;   // the device id handed to the game for "cdaudio"

typedef MCIERROR(WINAPI* mciSendCommandA_t)(MCIDEVICEID, UINT, DWORD_PTR, DWORD_PTR);
typedef UINT(WINAPI* auxGetNumDevs_t)();
typedef MMRESULT(WINAPI* auxGetDevCapsA_t)(UINT_PTR, LPAUXCAPSA, UINT);
typedef MMRESULT(WINAPI* auxGetVolume_t)(UINT, LPDWORD);
typedef MMRESULT(WINAPI* auxSetVolume_t)(UINT, DWORD);

mciSendCommandA_t s_mciSendCommandA;
auxGetNumDevs_t s_auxGetNumDevs;
auxGetDevCapsA_t s_auxGetDevCapsA;
auxGetVolume_t s_auxGetVolume;
auxSetVolume_t s_auxSetVolume;

std::string s_dir;                 // ...\music\ (with the trailing backslash)
int s_lastTrack = 0;               // highest trackNN.wav found
std::atomic<int> s_volume(0xFFFF); // 0..0xFFFF, from the game's auxSetVolume
std::atomic<bool> s_stop(false);
std::atomic<int> s_playing(0);     // track playing now, 0 = none
HANDLE s_thread = nullptr;
UINT s_auxId = 0;                  // the fake CD mixer line's aux device id

std::string TrackPath(int track) {
    char name[32];
    snprintf(name, sizeof(name), "track%02d.wav", track);
    return s_dir + name;
}

bool FileExists(const std::string& p) {
    DWORD a = GetFileAttributesA(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

// Finds the "fmt " and "data" chunks of a RIFF/WAVE file. Only 16-bit PCM is supported (what a
// ripped CD track is).
bool OpenWav(HANDLE f, WAVEFORMATEX& fmt, DWORD& dataOffset, DWORD& dataSize) {
    char hdr[12];
    DWORD got = 0;
    if (!ReadFile(f, hdr, 12, &got, nullptr) || got != 12 || memcmp(hdr, "RIFF", 4) || memcmp(hdr + 8, "WAVE", 4))
        return false;
    bool haveFmt = false;
    for (;;) {
        char ck[8];
        if (!ReadFile(f, ck, 8, &got, nullptr) || got != 8) return false;
        DWORD size;
        memcpy(&size, ck + 4, 4);
        DWORD pos = SetFilePointer(f, 0, nullptr, FILE_CURRENT);
        if (!memcmp(ck, "fmt ", 4)) {
            unsigned char b[16];
            if (size < 16 || !ReadFile(f, b, 16, &got, nullptr) || got != 16) return false;
            memset(&fmt, 0, sizeof(fmt));
            fmt.wFormatTag = (WORD)(b[0] | b[1] << 8);
            fmt.nChannels = (WORD)(b[2] | b[3] << 8);
            fmt.nSamplesPerSec = b[4] | b[5] << 8 | b[6] << 16 | (DWORD)b[7] << 24;
            fmt.wBitsPerSample = (WORD)(b[14] | b[15] << 8);
            if (fmt.wFormatTag != WAVE_FORMAT_PCM || fmt.wBitsPerSample != 16 || fmt.nChannels < 1 || fmt.nChannels > 2)
                return false;
            fmt.nBlockAlign = (WORD)(fmt.nChannels * 2);
            fmt.nAvgBytesPerSec = fmt.nSamplesPerSec * fmt.nBlockAlign;
            haveFmt = true;
        } else if (!memcmp(ck, "data", 4)) {
            if (!haveFmt) return false;
            dataOffset = pos;
            dataSize = size;
            return true;
        }
        SetFilePointer(f, pos + size + (size & 1), nullptr, FILE_BEGIN);
    }
}

DWORD WINAPI PlayThread(LPVOID arg) {
    const int track = (int)(INT_PTR)arg;
    std::string path = TrackPath(track);
    HANDLE f = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (f == INVALID_HANDLE_VALUE) { Log("cd music: no %s", path.c_str()); s_playing = 0; return 0; }
    WAVEFORMATEX fmt;
    DWORD off = 0, left = 0;
    if (!OpenWav(f, fmt, off, left)) {
        Log("cd music: %s is not a 16-bit PCM WAV file", path.c_str());
        CloseHandle(f);
        s_playing = 0;
        return 0;
    }
    SetFilePointer(f, off, nullptr, FILE_BEGIN);
    HANDLE ev = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    HWAVEOUT wo = nullptr;
    if (waveOutOpen(&wo, WAVE_MAPPER, &fmt, (DWORD_PTR)ev, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) {
        Log("cd music: could not open the sound device");
        CloseHandle(ev);
        CloseHandle(f);
        s_playing = 0;
        return 0;
    }
    const int kBufs = 4;
    const DWORD kBufSize = (fmt.nAvgBytesPerSec / 8) & ~3u;   // 125 ms each
    WAVEHDR hdr[kBufs] = {};
    char* mem = (char*)malloc((size_t)kBufSize * kBufs);
    for (int i = 0; i < kBufs; i++) {
        hdr[i].lpData = mem + (size_t)i * kBufSize;
        hdr[i].dwFlags = WHDR_DONE;   // free to fill
    }
    bool eof = false;
    while (!s_stop) {
        int queued = 0;
        for (int i = 0; i < kBufs; i++) {
            if (!(hdr[i].dwFlags & WHDR_DONE)) { queued++; continue; }
            if (hdr[i].dwFlags & WHDR_PREPARED) waveOutUnprepareHeader(wo, &hdr[i], sizeof(WAVEHDR));
            if (eof) continue;
            DWORD want = left < kBufSize ? left : kBufSize, got = 0;
            if (!want || !ReadFile(f, hdr[i].lpData, want, &got, nullptr) || !got) { eof = true; continue; }
            left -= got;
            // Music volume in software: waveOutSetVolume would change the whole game's volume.
            const int vol = s_volume;
            if (vol < 0xFFFF) {
                short* s = (short*)hdr[i].lpData;
                for (DWORD k = 0; k < got / 2; k++) s[k] = (short)((s[k] * vol) >> 16);
            }
            hdr[i].dwBufferLength = got;
            hdr[i].dwFlags = 0;
            waveOutPrepareHeader(wo, &hdr[i], sizeof(WAVEHDR));
            waveOutWrite(wo, &hdr[i], sizeof(WAVEHDR));
            queued++;
        }
        if (eof && !queued) break;
        WaitForSingleObject(ev, 100);
    }
    waveOutReset(wo);
    for (int i = 0; i < kBufs; i++)
        if (hdr[i].dwFlags & WHDR_PREPARED) waveOutUnprepareHeader(wo, &hdr[i], sizeof(WAVEHDR));
    waveOutClose(wo);
    free(mem);
    CloseHandle(ev);
    CloseHandle(f);
    int expected = track;
    s_playing.compare_exchange_strong(expected, 0);
    return 0;
}

void StopMusic() {
    if (s_thread) {
        s_stop = true;
        WaitForSingleObject(s_thread, 2000);
        CloseHandle(s_thread);
        s_thread = nullptr;
    }
    s_stop = false;
    s_playing = 0;
}

void PlayTrack(int track) {
    StopMusic();
    if (track < 1 || track > 99) return;
    s_playing = track;
    s_thread = CreateThread(nullptr, 0, PlayThread, (LPVOID)(INT_PTR)track, 0, nullptr);
    LOG_ONCE("cd music: playing tracks from %s", s_dir.c_str());
}

MCIERROR WINAPI Hook_mciSendCommandA(MCIDEVICEID id, UINT msg, DWORD_PTR flags, DWORD_PTR param) {
    if (msg == MCI_OPEN && (flags & MCI_OPEN_TYPE) && !(flags & MCI_OPEN_TYPE_ID) && param) {
        MCI_OPEN_PARMSA* op = (MCI_OPEN_PARMSA*)param;
        if (op->lpstrDeviceType && _stricmp(op->lpstrDeviceType, "cdaudio") == 0) {
            op->wDeviceID = kCdDevice;
            return 0;
        }
    }
    if (id != kCdDevice) return s_mciSendCommandA(id, msg, flags, param);
    switch (msg) {
    case MCI_PLAY: {
        int track = s_playing ? s_playing.load() : 2;
        if ((flags & MCI_FROM) && param) track = MCI_TMSF_TRACK(((MCI_PLAY_PARMS*)param)->dwFrom);
        PlayTrack(track);
        return 0;
    }
    case MCI_STOP:
    case MCI_PAUSE:
    case MCI_CLOSE:
        StopMusic();
        return 0;
    case MCI_STATUS:
        if ((flags & MCI_STATUS_ITEM) && param) {
            MCI_STATUS_PARMS* sp = (MCI_STATUS_PARMS*)param;
            switch (sp->dwItem) {
            case MCI_STATUS_MODE: sp->dwReturn = s_playing ? MCI_MODE_PLAY : MCI_MODE_STOP; break;
            case MCI_STATUS_NUMBER_OF_TRACKS: sp->dwReturn = (DWORD)s_lastTrack; break;
            case MCI_STATUS_MEDIA_PRESENT:
            case MCI_STATUS_READY: sp->dwReturn = TRUE; break;
            case MCI_STATUS_CURRENT_TRACK: sp->dwReturn = (DWORD)(s_playing ? s_playing.load() : 1); break;
            default: sp->dwReturn = 0; break;
            }
        }
        return 0;
    default:
        return 0;   // MCI_SET (time format), MCI_SEEK and anything else: accepted
    }
}

UINT WINAPI Hook_auxGetNumDevs() { return s_auxId + 1; }

MMRESULT WINAPI Hook_auxGetDevCapsA(UINT_PTR id, LPAUXCAPSA caps, UINT size) {
    if (id != s_auxId) return s_auxGetDevCapsA(id, caps, size);
    if (!caps || size < sizeof(AUXCAPSA)) return MMSYSERR_INVALPARAM;
    memset(caps, 0, sizeof(AUXCAPSA));
    caps->wMid = 1;
    caps->vDriverVersion = 0x100;
    strncpy(caps->szPname, "MMV3 CD music", sizeof(caps->szPname) - 1);
    caps->wTechnology = AUXCAPS_CDAUDIO;
    caps->dwSupport = AUXCAPS_VOLUME;
    return MMSYSERR_NOERROR;
}

MMRESULT WINAPI Hook_auxGetVolume(UINT id, LPDWORD vol) {
    if (id != s_auxId) return s_auxGetVolume(id, vol);
    if (vol) *vol = (DWORD)s_volume | (DWORD)s_volume << 16;
    return MMSYSERR_NOERROR;
}

MMRESULT WINAPI Hook_auxSetVolume(UINT id, DWORD vol) {
    if (id != s_auxId) return s_auxSetVolume(id, vol);
    s_volume = (int)LOWORD(vol);
    return MMSYSERR_NOERROR;
}

}   // namespace

// Called from HooksInstallIAT. Returns the number of hooks installed.
int CdMusicInstall(HMODULE exe, bool (*hook)(HMODULE, const char*, const char*, void*, void**)) {
    if (!g_cfg.cd_music) return 0;
    char dir[MAX_PATH];
    GetModuleFileNameA(nullptr, dir, MAX_PATH);
    char* slash = strrchr(dir, '\\');
    if (slash) slash[1] = 0;
    s_dir = std::string(dir) + "music\\";
    for (int t = 1; t <= 99; t++)
        if (FileExists(TrackPath(t))) s_lastTrack = t;
    if (!s_lastTrack) {
        Log("cd music: no music\\trackNN.wav files, using the CD drive for music");
        return 0;
    }
    int n = 0;
    n += hook(exe, "WINMM.dll", "mciSendCommandA", (void*)&Hook_mciSendCommandA, (void**)&s_mciSendCommandA);
    s_auxGetNumDevs = (auxGetNumDevs_t)GetProcAddress(GetModuleHandleA("winmm.dll"), "auxGetNumDevs");
    s_auxId = s_auxGetNumDevs ? s_auxGetNumDevs() : 0;
    n += hook(exe, "WINMM.dll", "auxGetNumDevs", (void*)&Hook_auxGetNumDevs, nullptr);
    n += hook(exe, "WINMM.dll", "auxGetDevCapsA", (void*)&Hook_auxGetDevCapsA, (void**)&s_auxGetDevCapsA);
    n += hook(exe, "WINMM.dll", "auxGetVolume", (void*)&Hook_auxGetVolume, (void**)&s_auxGetVolume);
    n += hook(exe, "WINMM.dll", "auxSetVolume", (void*)&Hook_auxSetVolume, (void**)&s_auxSetVolume);
    Log("cd music: %d tracks in %s (up to track %d)", n ? s_lastTrack : 0, s_dir.c_str(), s_lastTrack);
    return n;
}
