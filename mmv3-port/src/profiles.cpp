// Saved profiles for gamepads.
//
// On the main menu a pad presses Start to join. A small picker opens for that pad: left/right go
// through the game's saved characters ("profiles", the ones LOAD CHARACTER offers) and the bottom face
// button (A / Cross) takes one; B / Circle closes the picker without one. In a multiplayer game the
// character screen then gives each of those pads its profile on its own, so only players without a
// profile pick a character there.
//
// Game side (MICRO.EXE, see docs/TECHNICAL.md "Pad profiles"):
//   savetest.bin (in the game folder) is the PlayStation memory card the PC version kept: "SAVE", then
//   15 directory entries of 0x16 bytes (file name "BESLES-00016" + 8 hex digits, empty = free slot).
//   Slot n has a 0x200 byte header at 0x200 + n*0x800 whose title (+4) is
//   "<game title> (03.<character>.<name>)", and the character data (0x580 bytes, encoded) after it.
//   The game setup (*0x473580) holds the party: setup[0x9C] characters of 0x510 bytes from +0xCC (name at
//   +1, character at +0xA, "saved" flag at +0xB), and their save file ids at +0x294C + n*5.
//   Screen 0 (0x517690) is the character screen: setup[0x9E] is the player choosing, 0x51789D its state
//   (11 = waiting for a choice). Choosing a party character for a player is FUN_00460AE0; this file does
//   the same for a pad with a profile and then lets the game carry on with FUN_00460A40(3).
#include "common.h"
#include <stdio.h>
#include <string.h>

namespace {

#define G8(addr) (*(volatile uint8_t*)(addr))
#define G32(addr) (*(volatile int32_t*)(addr))

const uintptr_t kGameSetup   = 0x473580;   // pointer to the game setup
const uintptr_t kScreen      = 0x517690;   // current front-end screen: 0 character select, 6 main menu
const uintptr_t kCharState   = 0x51789d;   // character screen state, 11 = waiting for a choice
const uintptr_t kCharSharedPick = 0x5178a1; // non-zero: any controller chooses for every player
const uintptr_t kCharDevUsed = 0x517894;   // bit per input device that has chosen already
const uintptr_t kCharDevMap  = 0x51787c;   // [device] = player chosen with it (0xFF = none)
const uintptr_t kNetSession  = 0x5191cc;   // non-zero in a network game
const uintptr_t kJoyState    = 0x544530;   // [1..16] = state of joystick n-1
const uintptr_t kCharNames   = 0x47a640;   // char* [8]: SPIDER, ...
const uintptr_t kFnGetPath   = 0x4133f0;   // Registry_GetInstallDrive(ECX = path out, EDX = drive out)
const uintptr_t kFnDecode    = 0x422770;   // FUN_00422770(ECX = key 0, EDX = src, len, dst)
const uintptr_t kFnCharDone  = 0x460a40;   // FUN_00460A40(ECX = next state): character screen moves on
const uintptr_t kFnSound     = 0x41d3b0;   // FUN_0041D3B0(ECX = sound, EDX = 0)
const uintptr_t kFnNewChar   = 0x460d80;   // FUN_00460D80(ECX = character): new party character named after it

typedef int(__attribute__((fastcall)) * GetPathFn)(char*, char*);
typedef void(__attribute__((fastcall)) * DecodeFn)(int, const void*, int, void*);
typedef void(__attribute__((fastcall)) * Fast2Fn)(int, int);

const int kPads = 8, kMaxProfiles = 15;
const int kRecSize = 0x510, kSaveData = 0x580;

struct Profile {
    char name[12];
    int character;      // 0..7
    uint8_t id[4];      // from the save file name; matches setup +0x294D..0x2950 once loaded
    int slot;           // savetest.bin slot
};
Profile s_prof[kMaxProfiles];
int s_profCount = 0;

struct PadState {
    bool joined = false;       // pressed Start on the main menu
    bool picking = false;
    bool chosen = false;       // has a saved profile (prof) or a plain character (plainChar)
    int plainChar = -1;        // 0..7 when a character was chosen without a profile
    int choice = -1;           // index into s_prof while picking, -1 = no profile
    Profile prof;              // the chosen one
    bool waitRelease = false;  // the pad's buttons are kept from the game until let go
    MenuPad prev = {};
    int repeat = 0;
    bool hidden = false;       // chose LEAVE: treated as never seen until it presses Start again
};
PadState s_pads[kPads];
ProfileView s_view;
unsigned s_blocked = 0;
const int kLeaderNone = -1, kLeaderKeyboard = -2;
int s_leader = kLeaderNone;   // player one: a pad slot, the keyboard, or nobody yet

uint8_t* Setup() { return *(uint8_t* const*)kGameSetup; }
int Screen() { return G32(kScreen); }
// 0x471DE4 is 1 while a front-end table screen runs (FUN_00447EF0 -> FUN_0044FED0) and 0 on the PC main
// menu. 0x517690 keeps the last table screen's number after it ends (back on the main menu after a race
// it still says 3), so a screen only counts as showing when this is 1.
bool TableScreenRunning() { return G32(0x471de4) == 1; }
int TableScreen() { return TableScreenRunning() ? Screen() : -1; }

const char* CharName(int c) {
    if (c < 0 || c > 7) return "";
    const char* n = *(const char* const*)(kCharNames + 4 * c);
    return n ? n : "";
}

std::string SavePath() {
    char dir[MAX_PATH] = {};
    if (!((GetPathFn)kFnGetPath)(dir, nullptr) || !dir[0]) return std::string();
    return std::string(dir) + "savetest.bin";
}

int Hex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Reads the list of saved characters from savetest.bin (the same list LOAD CHARACTER shows).
void ReadProfiles() {
    s_profCount = 0;
    std::string path = SavePath();
    FILE* f = path.empty() ? nullptr : fopen(path.c_str(), "rb");
    if (!f) { LOG_ONCE("profiles: no save file (%s)", path.c_str()); return; }
    uint8_t dirBlock[0x200];
    if (fread(dirBlock, 1, sizeof(dirBlock), f) != sizeof(dirBlock) || memcmp(dirBlock, "SAVE", 4) != 0) {
        fclose(f);
        Log("profiles: %s is not a game save file", path.c_str());
        return;
    }
    for (int slot = 0; slot < 15; slot++) {
        const char* file = (const char*)dirBlock + 4 + slot * 0x16;
        if (!file[0]) continue;
        if (strncmp(file, "BESLES-00016", 12) != 0) continue;
        Profile p = {};
        bool ok = true;
        for (int i = 0; i < 4 && ok; i++) {
            int hi = Hex(file[12 + 2 * i]), lo = Hex(file[13 + 2 * i]);
            ok = hi >= 0 && lo >= 0;
            p.id[i] = (uint8_t)(hi * 16 + lo);
        }
        if (!ok) continue;
        uint8_t hdr[0x200];
        if (fseek(f, 0x200 + slot * 0x800, SEEK_SET) != 0 || fread(hdr, 1, sizeof(hdr), f) != sizeof(hdr)) continue;
        // Title "<game title> (03.<c>.<name>)", checked the way the game's load screen does.
        char title[0x41];
        memcpy(title, hdr + 4, 0x40);
        title[0x40] = 0;
        size_t len = strlen(title);
        if (len < 0x19 || len > 0x20 || strncmp(title + 0x12, "03.", 3) != 0 || title[0x15] < '0' || title[0x15] > '7' ||
            title[0x16] != '.')
            continue;
        p.character = title[0x15] - '0';
        size_t n = len - 0x17 - 1;   // name runs to the closing bracket
        if (n >= sizeof(p.name)) n = sizeof(p.name) - 1;
        memcpy(p.name, title + 0x17, n);
        p.name[n] = 0;
        if (n > 8) p.name[8] = 0;   // the game keeps 8 characters
        p.slot = slot;
        s_prof[s_profCount++] = p;
    }
    fclose(f);
    Log("profiles: %d saved profile(s) in %s", s_profCount, path.c_str());
}

bool SameId(const uint8_t* a, const uint8_t* b) { return memcmp(a, b, 4) == 0; }

// Party index of a profile that is loaded already, or -1.
int PartyIndexOf(const Profile& p) {
    uint8_t* s = Setup();
    for (int i = 0; i < s[0x9c] && i < 8; i++) {
        const uint8_t* id = s + 0x294c + i * 5 + 1;
        if (SameId(id, p.id) && s[0xcc + i * kRecSize + 0xb]) return i;
    }
    return -1;
}

// Loads a profile into the party the way the game's load screen does (MemCard load, 0x430800).
int LoadIntoParty(const Profile& p) {
    uint8_t* s = Setup();
    int n = s[0x9c];
    if (n >= 8) { Log("profiles: party is full, %s not loaded", p.name); return -1; }
    std::string path = SavePath();
    FILE* f = path.empty() ? nullptr : fopen(path.c_str(), "rb");
    if (!f) return -1;
    static uint8_t data[kSaveData];
    bool ok = fseek(f, 0x400 + p.slot * 0x800, SEEK_SET) == 0 && fread(data, 1, kSaveData, f) == (size_t)kSaveData;
    fclose(f);
    if (!ok) { Log("profiles: could not read %s from the save file", p.name); return -1; }
    uint8_t* rec = s + 0xcc + n * kRecSize;
    ((DecodeFn)kFnDecode)(0, data, kRecSize, rec);
    uint8_t* id = s + 0x294c + n * 5;
    id[0] = 0;
    memcpy(id + 1, p.id, 4);
    strncpy((char*)rec + 1, p.name, 8);
    rec[9] = 0;
    rec[0xb] = 1;   // saved (no "save character?" question)
    s[0x9c] = (uint8_t)(n + 1);
    // Best lap/race times the profile holds go into the game's record tables, as on the load screen.
    static const int kRecOff[4] = { 0xc, 0xb8, 0x164, 0x210 };
    static const int kTabOff[4] = { 0x2a28, 0x2a38, 0x2a48, 0x2a58 };
    for (int i = 0; i < 43; i++)
        for (int t = 0; t < 4; t++) {
            int v = *(const int32_t*)(rec + kRecOff[t] + i * 4);
            int32_t* cur = (int32_t*)(s + kTabOff[t] + i * 0x40);
            if (v < *cur || *cur == 0x7fffffff) {
                *cur = v;
                strncpy((char*)cur + 4, (const char*)rec + 1, 12);
                ((char*)cur)[4 + 11] = 0;
            }
        }
    Log("profiles: loaded %s (%s) from save slot %d as party character %d", p.name, CharName(rec[0xa] & 7), p.slot, n);
    return n;
}

bool ShareGame() { const uint8_t* s = Setup(); return s && s[0x6c] == 9; }

// Input device the game uses for pad slot n outside share games, or -1 (FUN_00450FD0: devices 0 and 1
// are the two keyboard layouts, 2 to 7 joysticks 0 to 5).
int DeviceOf(int slot) { return slot + 2 < 8 ? slot + 2 : -1; }

// Party character for a plain character choice: an unsaved one of that character no earlier player has,
// or a new one made the way the game does when a character is picked from the list (FUN_00460D80).
int PlainCharacter(int base, int p) {
    uint8_t* s = Setup();
    for (int i = 0; i < s[0x9c] && i < 8; i++) {
        const uint8_t* rec = s + 0xcc + i * kRecSize;
        if ((rec[0xa] & 7) != base || rec[0xb]) continue;
        bool used = false;
        for (int k = 0; k < p; k++) used |= s[0x29b2 + k * 0x10] == i;
        if (!used) return i;
    }
    if (s[0x9c] >= 8) { Log("profiles: party is full, no new %s", CharName(base)); return -1; }
    int n = s[0x9c];
    ((Fast2Fn)kFnNewChar)(base, 0);
    return s[0x9c] == n + 1 ? n : -1;
}

// Character screen: gives the player whose turn it is the profile of the next pad that has one.
void CharacterScreen() {
    uint8_t* s = Setup();
    if (!s || !GameCharacterSelect() || G8(kCharState) != 11 || G32(kNetSession) != 0) return;
    int players = (int8_t)s[0x6a], p = s[0x9e];
    if (players < 1 || p >= players || s[0x6d] == 4) return;   // not network games
    // Share games choose a character per pair of players on one controller; they keep the normal screen.
    if (ShareGame()) return;
    bool shared = G8(kCharSharedPick) != 0;   // one controller chooses for everybody: no device to record
    // The game's player 1 is whoever is player one in the menus (the screens after this one only listen
    // to player 1's controller). If player one has no profile/character chosen (or is the keyboard),
    // player 1 is left to them to pick by hand here.
    if (p == 0 && s_leader != kLeaderNone && (s_leader < 0 || !s_pads[s_leader].chosen)) return;
    int order[kPads], no = 0;
    if (s_leader >= 0) order[no++] = s_leader;
    for (int i = 0; i < kPads; i++) if (i != s_leader) order[no++] = i;
    for (int oi = 0; oi < no; oi++) {
        int slot = order[oi];
        PadState& ps = s_pads[slot];
        if (!ps.chosen) continue;
        if (InputPadState(slot) == 0xFFFFFFFF) continue;
        int dev = DeviceOf(slot);
        if (!shared && dev < 0) continue;
        if (!shared && (G32(kCharDevUsed) & (1 << dev))) continue;   // this pad has chosen already
        int c;
        if (ps.plainChar >= 0) {
            c = PlainCharacter(ps.plainChar, p);
        } else {
            c = PartyIndexOf(ps.prof);
            bool used = false;
            for (int i = 0; i < p && c >= 0; i++) used |= s[0x29b2 + i * 0x10] == c;
            if (used) continue;   // already given to an earlier player
            if (c < 0) c = LoadIntoParty(ps.prof);
        }
        if (c < 0) continue;
        // FUN_00460AE0 for a party character, chosen with this pad.
        s[0x29b2 + p * 0x10] = (uint8_t)c;
        s[0x2988 + p] = (uint8_t)c;
        if (!shared) {
            G8(kCharDevMap + dev) = (uint8_t)p;
            G32(kCharDevUsed) |= 1 << dev;
        }
        Log("profiles: player %d is %s (pad %d), character screen skipped", p + 1,
            ps.plainChar >= 0 ? CharName(ps.plainChar) : ps.prof.name, slot + 1);
        ((Fast2Fn)kFnSound)(6, 0);
        ((Fast2Fn)kFnCharDone)(3, 0);
        return;   // one per frame; the game comes back to state 11 for the next player
    }
}

// Number-of-players screen (front-end screen 2, tick 0x454A70): when pads have joined, the count is
// set to the number of joined pads and the screen is confirmed as if OK was pressed (state 5 = cursor on
// OK, fire: sound 6, slide-out of the player icons, state 3; the game then moves on by itself).
// Not enough players (0.5.3): a mode whose minimum (0x5177CA: 4 for TEAMS, KNOCKOUT and PLAYER SHARE,
// 2 for the rest) is more than the pads that joined is not started. The screen goes back as if B was
// pressed (0x44FFB0 sets the back flag 0x5191CC, state 3 slides the player icons out) and a message
// says how many players the mode needs.
char s_notice[2][64];
DWORD s_noticeUntil = 0;
bool s_promptShown = false;

const char* ModeName(int kind) {
    static const char* const names[] = { "MULTI PLAYER", "TEAMS", "TIME TRIAL SINGLE RACE", "TIME TRIAL TOURNAMENT",
                                         "KEEPSIES", "KNOCKOUT", "PLAYER SHARE" };
    return kind >= 0 && kind < 7 ? names[kind] : "THIS GAME";
}

void PlayersScreen() {
    if (TableScreen() != 2 || GameMode() != 1 || G8(0x5177c8) != 5 || G32(kNetSession) != 0) return;
    int joined = 0;
    for (int i = 0; i < kPads; i++) joined += s_pads[i].joined && InputPadState(i) != 0xFFFFFFFF;
    if (joined < 1) return;
    int8_t* count = *(int8_t* const*)0x5177d8;   // setup +0x6A (or the team count)
    if (!count) return;
    if (G32(0x5177dc) == 1) return;   // TEAMS: this screen sets up the teams, so the players do it themselves
    int lo = G8(0x5177ca), hi = G8(0x5177cb), step = G8(0x5177cc) ? G8(0x5177cc) : 1;
    int kind = G32(0x5177dc);
    int players = kind == 6 ? joined * 2 : joined;   // PLAYER SHARE: two players on each pad
    if (g_cfg.require_players && players < lo) {
        typedef void(__attribute__((fastcall)) * AnimFn)(int, int, int, int, int, int, int);
        G32(kNetSession) = 1;   // FUN_0044FFB0: leave the screen backwards
        G8(0x5177c8) = 3;
        int n = *count;
        for (int i = 0; i < n; i++) ((AnimFn)0x458210)(0x5177cf + i, 3, 0xc, (n - 1 - i) * 4, 0, 0x140, 1);
        ((Fast2Fn)kFnSound)(0xa, 0);
        if (kind == 6)
            snprintf(s_notice[0], sizeof(s_notice[0]), "%s NEEDS %d PADS (%d PLAYERS)", ModeName(kind), lo / 2, lo);
        else
            snprintf(s_notice[0], sizeof(s_notice[0]), "%s NEEDS AT LEAST %d PLAYERS", ModeName(kind), lo);
        snprintf(s_notice[1], sizeof(s_notice[1]), "%d JOINED. ADD PLAYERS WITH START ON THE MAIN MENU", joined);
        s_noticeUntil = GetTickCount() + 6000;
        Log("profiles: %s needs %d players, only %d pad(s) joined: sent back", ModeName(kind), lo, joined);
        return;
    }
    int n = joined;
    if (step > 1) n = (n + step - 1) / step * step;
    if (n < lo) n = lo;
    if (n > hi) n = hi;
    *count = (int8_t)n;
    typedef void(__attribute__((fastcall)) * AnimFn)(int, int, int, int, int, int, int);
    ((Fast2Fn)kFnSound)(6, 0);
    G8(0x5177c8) = 3;
    for (int i = 0; i < n; i++) ((AnimFn)0x458210)(0x5177cf + i, 3, 0xc, i * 4, 0, (int)0xfffffec0, 1);
    ((Fast2Fn)kFnSound)(0xa, 0);
    Log("profiles: number of players set to %d from %d joined pad(s) (allowed %d to %d)", n, joined, lo, hi);
}

// "SELECT CONTROLLER" in a PLAYER SHARE game (front-end screen 3, setup +0x6C == 9). The game asks each
// colour pair in turn to press fire on a controller nobody has used yet (FUN_004336E0, share case at
// 0x4337DD: the device goes in setup +0x2988 + pair). With pads already joined on the main menu this
// screen is answered for the players: pair k gets pad 2k (8 gamepads mode, where every player drives
// with their own pad anyway) or the k-th joined pad, then the screen moves on exactly as after a press
// of fire (0x433508..0x4335BE). Share-mode devices are 0 = keyboard, n = joystick n (pad slot n-1).
int s_teamPad[8] = { -1, -1, -1, -1, -1, -1, -1, -1 };   // share teams: player -> pad slot
int s_teamFirst = -1;                                      // first pad of the team being formed

void ControllerScreen() {
    if (TableScreen() != 3 || GameMode() != 1 || G32(kNetSession) != 0) return;
    uint8_t* su = (uint8_t*)Setup();
    if (!su || su[0x6c] != 9 || su[0x6d] == 4) return;
    static int lastKey = -1;
    int key = G8(0x517786) | (G8(0x517787) << 8) | (su[0x6d] << 16);
    if (key != lastKey) {
        lastKey = key;
        Log("profiles: share controller screen state %d, pair index %d, players %d, +0x6D %d",
            G8(0x517786), G8(0x517787), (int8_t)su[0x6a], su[0x6d]);
    }
    if (G8(0x517786) == 0 && G8(0x517787) == 0) {   // screen (re)started: no teams yet
        for (int i = 0; i < 8; i++) s_teamPad[i] = -1;
        s_teamFirst = -1;
    }
    if (G8(0x517786) != 2) return;
    int count = G8(0x517787), pair = count / 2, players = (int8_t)su[0x6a];
    if (g_cfg.eight_gamepads) {
        // 8 gamepads: every player has a pad, so a colour team is two players. The screen waits for two
        // joined pads (not yet in a team) to press A; the first is the team's controller for the game,
        // and in the race player 2k drives with the first pad, player 2k+1 with the second.
        static bool aPrev[kPads] = {};
        int pressed = -1;
        for (int i = 0; i < kPads; i++) {
            bool a = InputPadState(i) != 0xFFFFFFFF && InputMenuPadSlot(i).a;
            if (a && !aPrev[i] && pressed < 0 && s_pads[i].joined) {
                bool inTeam = i == s_teamFirst;
                for (int t = 0; t < 2 * pair; t++) inTeam |= s_teamPad[t] == i;
                if (!inTeam) pressed = i;
            }
            aPrev[i] = a;
        }
        bool lastSolo = players - count == 1;   // odd player count: the last team is one player
        if (pressed >= 0 && s_teamFirst < 0 && !lastSolo) {
            s_teamFirst = pressed;
            ((Fast2Fn)kFnSound)(9, 0);
            Log("profiles: share team %d: pad %d is in, waiting for a second pad", pair + 1, pressed + 1);
        } else if (pressed >= 0) {
            int first = s_teamFirst >= 0 ? s_teamFirst : pressed, second = s_teamFirst >= 0 ? pressed : -1;
            s_teamFirst = -1;
            s_teamPad[2 * pair] = first;
            if (2 * pair + 1 < 8) s_teamPad[2 * pair + 1] = second;
            int dev = first + 1;
            typedef void(__attribute__((fastcall)) * AnimFn)(int, int, int, int, int, int, int);
            ((Fast2Fn)kFnSound)(6, 0);
            if (su[0x6d] == 2) G8(0x517774 + dev) = (uint8_t)count;
            else su[0x2988 + pair] = (uint8_t)dev;
            bool more = players - 2 > count;
            if (more) G8(0x517786) = 3;
            else { G8(0x517786) = 4; ((Fast2Fn)0x4557c0)(6, 3); }
            ((AnimFn)0x458210)(0x517788, 3, 0xc, 0, 0, 0x140, 1);
            ((Fast2Fn)kFnSound)(0xa, 0);
            ((AnimFn)0x458210)(0x51778a, 2, 0xc, 0, 0x3000, 0, 1);
            Log("profiles: share team %d is pad %d and pad %d%s", pair + 1, first + 1, second + 1,
                more ? "" : ", all teams set");
        }
        if (G8(0x517786) == 2) {
            snprintf(s_notice[0], sizeof(s_notice[0]), "TEAM %d: TWO PLAYERS PRESS A", pair + 1);
            if (s_teamFirst >= 0) snprintf(s_notice[1], sizeof(s_notice[1]), "PAD %d IS IN. ONE MORE PRESS A", s_teamFirst + 1);
            else snprintf(s_notice[1], sizeof(s_notice[1]), "%s", lastSolo ? "LAST PLAYER: PRESS A" : "TO BE ON THE SAME TEAM");
            s_noticeUntil = GetTickCount() + 500;
        } else s_noticeUntil = 0;
        return;
    }
    int joinedSlots[kPads], nj = 0;
    for (int i = 0; i < kPads; i++)
        if (s_pads[i].joined && InputPadState(i) != 0xFFFFFFFF) joinedSlots[nj++] = i;
    if (nj == 0) return;
    auto used = [&](int dev) {
        if (su[0x6d] == 2) return (int8_t)G8(0x517774 + dev) >= 0 && (int8_t)G8(0x517774 + dev) < count;
        for (int i = 0; i < pair; i++) if (su[0x2988 + i] == dev) return true;
        return false;
    };
    int cand[2 + kPads + kPads], nc = 0;
    // Only pads that joined with Start count: a pad that is switched on but nobody joined with must not
    // be asked to press fire for a colour later (the car screens wait for that pad).
    auto isJoined = [&](int slot) { return slot >= 0 && slot < kPads && s_pads[slot].joined; };
    if (g_cfg.eight_gamepads) {
        if (isJoined(2 * pair)) cand[nc++] = 2 * pair;
        if (isJoined(2 * pair + 1)) cand[nc++] = 2 * pair + 1;
    }
    if (pair < nj) cand[nc++] = joinedSlots[pair];
    for (int i = 0; i < nj; i++) cand[nc++] = joinedSlots[i];
    int dev = -1;
    for (int i = 0; i < nc && dev < 0; i++) {
        int d = cand[i] + 1;
        if (cand[i] >= 0 && d <= 7 && InputPadState(cand[i]) != 0xFFFFFFFF && !used(d)) dev = d;
    }
    if (dev < 0) return;   // no free pad: leave the screen to the players
    typedef void(__attribute__((fastcall)) * AnimFn)(int, int, int, int, int, int, int);
    ((Fast2Fn)kFnSound)(6, 0);
    if (su[0x6d] == 2) G8(0x517774 + dev) = (uint8_t)count;
    else su[0x2988 + pair] = (uint8_t)dev;
    bool more = players - 2 > count;
    if (more) G8(0x517786) = 3;
    else { G8(0x517786) = 4; ((Fast2Fn)0x4557c0)(6, 3); }
    ((AnimFn)0x458210)(0x517788, 3, 0xc, 0, 0, 0x140, 1);
    ((Fast2Fn)kFnSound)(0xa, 0);
    ((AnimFn)0x458210)(0x51778a, 2, 0xc, 0, 0x3000, 0, 1);
    Log("profiles: share pair %d given pad %d (device %d)%s", pair + 1, dev, dev, more ? "" : ", all pairs set");
}

void OpenPicker(int slot) {
    ReadProfiles();
    PadState& ps = s_pads[slot];
    ps.joined = true;
    ps.hidden = false;
    ps.picking = true;
    ps.choice = -1;
    if (ps.chosen && ps.plainChar < 0)
        for (int i = 0; i < s_profCount; i++) if (SameId(s_prof[i].id, ps.prof.id)) ps.choice = i;
    // Start on the first profile no other pad has.
    if (ps.choice < 0)
        for (int i = 0; i < s_profCount && ps.choice < 0; i++) {
            bool taken = false;
            for (int o = 0; o < kPads; o++) taken |= o != slot && s_pads[o].chosen && SameId(s_pads[o].prof.id, s_prof[i].id);
            if (!taken) ps.choice = i;
        }
    Log("profiles: pad %d joined, %d profile(s) to pick from", slot + 1, s_profCount);
}

bool Taken(int slot, int i) {
    for (int o = 0; o < kPads; o++)
        if (o != slot && s_pads[o].chosen && SameId(s_pads[o].prof.id, s_prof[i].id)) return true;
    return false;
}

void Step(int slot, int dir) {
    PadState& ps = s_pads[slot];
    // Choices: -2 (leave), -1 (new: no saved profile), then the saved profiles; profiles another pad
    // has are skipped.
    int c = ps.choice, total = s_profCount;
    for (int k = 0; k <= total + 1; k++) {
        c += dir;
        if (c < -2) c = total - 1;
        if (c >= total) c = -2;
        if (c < 0 || c >= s_profCount || !Taken(slot, c)) break;
    }
    ps.choice = c;
}

void PickerInput(int slot, const MenuPad& p) {
    PadState& ps = s_pads[slot];
    bool lr = p.left || p.right, fire = false;
    if (lr != (ps.prev.left || ps.prev.right) || p.left != ps.prev.left) { fire = lr; ps.repeat = 0; }
    else if (lr && ++ps.repeat >= 8 && (ps.repeat - 8) % 3 == 0) fire = true;
    if (fire) Step(slot, p.left ? -1 : 1);
    if (p.a && !ps.prev.a && ps.choice == -2) {
        // LEAVE: the pad drops out as if it had never been seen: no profile, not joined, not in the
        // roster, and no longer player one. Start brings it back like any new pad.
        MenuPad held = p;
        ps = PadState();
        ps.hidden = true;
        ps.waitRelease = true;
        ps.prev = held;
        if (s_leader == slot) s_leader = kLeaderNone;
        Log("profiles: pad %d left (profile removed, controller forgotten)", slot + 1);
        ((Fast2Fn)kFnSound)(0xa, 0);
        return;
    }
    if (p.a && !ps.prev.a) {
        ps.picking = false;
        ps.waitRelease = true;
        if (ps.choice >= 0 && ps.choice < s_profCount) {
            ps.chosen = true;
            ps.plainChar = -1;
            ps.prof = s_prof[ps.choice];
            Log("profiles: pad %d uses %s", slot + 1, ps.prof.name);
        } else if (ps.choice >= s_profCount && ps.choice < s_profCount + 8) {
            ps.chosen = true;
            ps.plainChar = ps.choice - s_profCount;
            Log("profiles: pad %d uses %s (no profile)", slot + 1, CharName(ps.plainChar));
        } else {
            ps.chosen = false;
            Log("profiles: pad %d uses no profile", slot + 1);
        }
        ((Fast2Fn)kFnSound)(6, 0);
    } else if ((p.b && !ps.prev.b) || (p.start && !ps.prev.start)) {
        ps.picking = false;   // B (or Start again) closes without changing anything
        ps.waitRelease = true;
        ((Fast2Fn)kFnSound)(0xa, 0);
    }
}

} // namespace

void ProfilesTick() {
    s_blocked = 0;
    bool active = g_cfg.pad_profiles && g_cfg.gamepad && g_gameKnown && Setup();
    // Joining works on the front-end menus before the character screen (the PC main menu is not one of
    // the table screens, so it is "menus, but not the character screen").
    bool mainMenu = active && GameMainMenu() && !SettingsOpen();   // joining: main menu only
    // Diagnostics: front-end screen, character screen state, players and party size whenever one changes.
    static int lastKey = -1;
    if (active && GameInMenus()) {
        const uint8_t* su = Setup();
        int key = Screen() | (GameCharacterSelect() << 7) | (G8(kCharState) << 8) | (su[0x6a] << 16) | (su[0x9c] << 24);
        if (key != lastKey) {
            lastKey = key;
            Log("profiles: front-end screen %d%s, character state %d, players %d, party %d, choosing %d, type %d",
                Screen(), GameCharacterSelect() ? " (character select)" : "", G8(kCharState),
                (int8_t)su[0x6a], su[0x9c], su[0x9e], su[0x6c]);
        }
    }
    // Player one. Nobody controls the menus when the game starts: the first pad to press Start (which
    // also opens its card) or the keyboard's Enter takes player one, and then only that controller moves
    // and selects in the menus. If player one's pad goes away, the next Start / Enter takes over.
    volatile uint8_t* keys = (volatile uint8_t*)0x5443f0;   // DirectInput keyboard state, this poll
    if (active && g_cfg.menu_player1_only) {
        if (s_leader >= 0 && InputPadState(s_leader) == 0xFFFFFFFF) {
            Log("profiles: player one's pad %d went away, waiting for Start or Enter", s_leader + 1);
            s_leader = kLeaderNone;
        }
        static bool enterPrev = true;
        bool enter = (keys[0x1c] & 0x80) != 0;
        if (s_leader == kLeaderNone && enter && !enterPrev && GameInMenus() && !SettingsOpen()) {
            s_leader = kLeaderKeyboard;
            Log("profiles: keyboard pressed Enter and is player one");
        }
        enterPrev = enter;
        // Only player one's controller drives the menus: the keyboard is shut out unless it is player
        // one (F1 still opens the settings).
        if (s_leader != kLeaderKeyboard && GameInMenus()) {
            uint8_t f1 = keys[0x3b];
            memset((void*)keys, 0, 256);
            keys[0x3b] = f1;
        }
    }
    for (int slot = 0; slot < kPads; slot++) {
        PadState& ps = s_pads[slot];
        if (InputPadState(slot) == 0xFFFFFFFF) {   // pad gone: forget it
            if (ps.joined) Log("profiles: pad %d disconnected, left the game", slot + 1);
            ps = PadState();
            continue;
        }
        MenuPad p = InputMenuPadSlot(slot);
        if (!mainMenu) ps.picking = false;
        if (mainMenu) {
            if (ps.picking) PickerInput(slot, p);
            else if (!ps.waitRelease && p.start && !ps.prev.start) {
                if (s_leader == kLeaderNone && g_cfg.menu_player1_only) {
                    s_leader = slot;
                    Log("profiles: pad %d pressed Start and is player one", slot + 1);
                }
                OpenPicker(slot);
            }
        }
        if (ps.picking) s_blocked |= 1u << slot;
        if (ps.waitRelease) {
            if (p.up || p.down || p.left || p.right || p.select || p.back) s_blocked |= 1u << slot;
            else ps.waitRelease = false;
        }
        ps.prev = p;
    }
    // Nobody in charge of the menus (at start, after player one left or unplugged): ask for someone.
    if (active && g_cfg.menu_player1_only && s_leader == kLeaderNone && GameMainMenu() && !SettingsOpen()) {
        snprintf(s_notice[0], sizeof(s_notice[0]), "NOBODY IS CONTROLLING THE MENU");
        snprintf(s_notice[1], sizeof(s_notice[1]), "PRESS START ON A PAD OR ENTER TO TAKE CONTROL");
        s_noticeUntil = GetTickCount() + 300;
        s_promptShown = true;
    } else if (s_promptShown) {
        s_promptShown = false;
        s_noticeUntil = 0;
    }
    // Only player one (pad 1) drives the menus; the other pads join with Start and use their own card.
    // On the character screen every pad picks for itself (the game records which controller chose).
    // The same goes for the "SELECT CONTROLLER / PRESS FIRE" screen (front-end screen 3).
    // The screens between races (game mode 3: level select, "press fire" to start) are player one's too.
    if (g_cfg.gamepad && g_gameKnown && GameInMenus() && !GameCharacterSelect() && !GameControllerScreen() &&
        g_cfg.menu_player1_only)
    {
        unsigned allow = s_leader >= 0 ? 1u << s_leader : 0;
        // After the character screen the game's player 1 is the pad that chose for player 1 (device map
        // 0x51787C[device] == 0); the screens that follow read only that pad, so it is let through too.
        if (GamePadFireScreen() || GameMode() == 3)
            for (int i = 0; i < kPads; i++) {
                int dev = DeviceOf(i);
                if (dev >= 0 && dev < 24 && (G32(kCharDevUsed) & (1 << dev)) && G8(kCharDevMap + dev) == 0)
                    allow |= 1u << i;
            }
        // PLAYER SHARE: between races each colour pair answers on its own pad ("REDS PRESS FIRE" on the
        // car screens), so the pads given to the pairs (setup +0x2988, share devices n = pad n) stay live.
        const uint8_t* su = Setup();
        if (GameMode() == 3 && su && su[0x6c] == 9 && su[0x6d] != 4)
            for (int k = 0; k < 4; k++) {   // up to 4 pairs (+0x6A is not the player count here)
                int dev = su[0x2988 + k];
                if (dev >= 1 && dev <= kPads && s_pads[dev - 1].joined) allow |= 1u << (dev - 1);
            }
        s_blocked |= ~allow & 0xFFu;
    }
    InputSetMenuFilter(s_blocked, mainMenu);
    if (active && GameInMenus()) { CharacterScreen(); PlayersScreen(); ControllerScreen(); }
}

// No attract mode (demo race) once anyone is signed in (a pad joined with Start, or anyone took player
// one), or while the F1 settings menu is open: FUN_0043AE00 starts the demo when the front end has had
// no input until the deadline 0x58F884 (set to 0x58F864 + 30000 at each input), so the deadline is
// pushed forward every poll. Called first thing in the input poll, so nothing can skip it.
void ProfilesHoldAttract() {
    if (!g_gameKnown || GameMode() != 1) return;
    bool signedIn = s_leader != kLeaderNone || SettingsOpen();
    for (int i = 0; i < kPads && !signedIn; i++) signedIn = s_pads[i].joined;
    if (signedIn) G32(0x58f884) = G32(0x58f864) + 0x7530;
}

unsigned ProfilesBlockedSlots() { return s_blocked; }

// The main menu is table screen 6 when the game comes back to it, but when the game first starts the PC
// main menu runs outside the screen table and 0x517690 is still 0 (the character screen's number), so
// screen 0 counts too while the character screen's tick is not running.
bool GameMainMenu() {
    return g_gameKnown && GameMode() == 1 && (!TableScreenRunning() || Screen() == 6) && !GameCharacterSelect();
}

// "SELECT CONTROLLER / PRESS FIRE" (front-end screen 3, tick 0x4333F0): like the character screen it
// reads fire (control 6) and back (control 7) from the controllers themselves (FUN_004336E0 ->
// FUN_00409BB0 / FUN_00450F80), not Enter/Esc, and each player presses fire on their own pad.
// Front-end screens that read player one's own control word (FUN_00451180(0): fire 0x40, back 0x80),
// not Enter/Esc: 4, 7 (head to head / league difficulty) and 12. They get A = fire, B = back like the
// character screen.
bool GamePadFireScreen() {
    if (!g_gameKnown || GameMode() != 1 || GameCharacterSelect()) return false;
    int sc = TableScreen();
    return sc == 4 || sc == 7 || sc == 12;
}

// The pad a PLAYER SHARE player drives with (8 gamepads mode), as the teams were formed on the
// SELECT CONTROLLER screen; -1 when no team was formed (then player n uses pad n).
int ProfilesSharePad(int player) {
    if (player < 0 || player >= 8) return -1;
    int s = s_teamPad[player];
    return s >= 0 && InputPadState(s) != 0xFFFFFFFF ? s : -1;
}

// The SELECT CONTROLLER screen of a PLAYER SHARE game in 8 gamepads mode, where teams form with A.
bool ProfilesShareTeamPick() {
    if (!g_gameKnown || !g_cfg.eight_gamepads || GameMode() != 1 || TableScreen() != 3 || GameCharacterSelect()) return false;
    const uint8_t* su = Setup();
    return su && su[0x6c] == 9 && su[0x6d] != 4;
}

bool GameControllerScreen() { return g_gameKnown && GameMode() == 1 && TableScreen() == 3 && !GameCharacterSelect(); }

const char* ProfilesNotice(int line) {
    if (!s_noticeUntil || (int)(GetTickCount() - s_noticeUntil) > 0 || !GameInMenus()) { s_noticeUntil = 0; return ""; }
    return s_notice[line & 1];
}

bool ProfilesPadJoined(int slot) { return slot >= 0 && slot < kPads && s_pads[slot].joined; }

const ProfileView& ProfilesGetView() {
    ProfileView& v = s_view;
    memset(&v, 0, sizeof(v));
    if (!g_cfg.gamepad || !g_gameKnown || !Setup() || !GameInMenus()) return v;
    for (int slot = 0; slot < kPads; slot++) {
        if (InputPadState(slot) == 0xFFFFFFFF || s_pads[slot].hidden) continue;
        const PadState& ps = s_pads[slot];
        ProfileView::Pad& o = v.pads[v.count++];
        o.pad = slot + 1;
        o.joined = ps.joined;
        o.picking = ps.picking;
        int c = ps.picking ? ps.choice : -2;
        if (ps.picking) {
            if (c >= 0 && c < s_profCount) snprintf(o.name, sizeof(o.name), "%s", s_prof[c].name);
            else if (c == -2) { snprintf(o.name, sizeof(o.name), "LEAVE"); o.color = 0xFF4040FF; }
            else { snprintf(o.name, sizeof(o.name), "NEW"); o.color = 0x40A0FFFF; }
        } else if (ps.chosen) {
            snprintf(o.name, sizeof(o.name), "%s", ps.plainChar >= 0 ? CharName(ps.plainChar) : ps.prof.name);
        }
    }
    return v;
}
