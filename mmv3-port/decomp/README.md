# MICRO.EXE (Micro Machines V3, Windows) — static decompilation

Static analysis only; the binary was never executed.
SHA-256: `2ff81b6022d8c904c249a1d1c6ba155e28724a2ced5bb9d150b018506e93dfaf` (557,568 bytes)

## Format
- PE32, i386, Windows GUI subsystem, image base 0x400000, entry 0x463E50.
- Link timestamp 12 May 1998. Built with Microsoft Visual C++ (MSVC CRT strings, `__cinit`, `__setargv`, linker 3.10).
- **Not packed**: normal section layout, sane entropy (.text 6.6), full import table, relocations present. No DOS extender.
- `.data` is 0xF600 bytes on disk but 0x455C04 (~4.3 MB) in memory: large zero-initialised game buffers.
- Developer source paths left in: `D:\prog\micro_sdk\comm.c` (DirectPlay networking) and `D:\prog\micro_sdk\directx.cpp` (DirectDraw/Sound/Input).

## Sections
| Section | VA | Virtual size | Raw size |
|---|---|---|---|
| .text | 0x401000 | 0x69CE6 | 0x69E00 |
| .rdata | 0x46B000 | 0xB8F | 0xC00 |
| .data | 0x46C000 | 0x455C04 | 0xF600 |
| .idata | 0x8C2000 | 0xCB0 | 0xE00 |
| .rsrc | 0x8C3000 | 0x514 | 0x600 (icon, APPMENU, APPACCEL) |
| .reloc | 0x8C4000 | 0xCA00 | 0xCA00 |

## Imports (11 DLLs)
- DirectX 5-era: DDRAW (DirectDrawCreate, DirectDrawEnumerateA), DSOUND (DirectSoundCreate), DINPUT (DirectInputCreateA), DPLAYX (ordinal 4), ole32 (CoCreateInstance for DirectPlay).
- **smackw32.dll** by ordinal (RAD Smacker video for `.smk` cutscenes). Ordinals 14/18/19/21/23/32/38 were named SmackOpen/Close/DoFrame/NextFrame/ToBuffer/Wait/SoundUseDirectSound from the standard Smacker export table, *not verified against the DLL*; 27 and 31 left as ordinals.
- WINMM (joystick, MCI CD audio, wave/aux volume), USER32 window/message loop, ADVAPI32 registry, KERNEL32 (mostly CRT).
- Full list: `structure.txt`.

## Program flow
- `entry` (0x463E50): MSVC CRT startup, calls `WinMain` (0x43E7F0).
- `WinMain`: `InitApplication`, then a PeekMessage loop that calls `OnIdle` -> the game frame when nothing is queued; on exit shuts down sound/DirectX/networking and calls CoUninitialize.
- `InitApplication` (0x43E650): registers window class "Micro Machines V3" with `MainWndProc` (0x43EC90), creates a 320x240 window, then `DirectDraw_Init`, `DirectX_InitFromRegistry`, input, `Music_InitMCI` (cdaudio/sequencer), `Comm_Init`.
- Registry key: `HKLM\Software\Toolbox Design\Micro Machines V3` (value `Drive` = CD/install drive).

## Game content referenced
- Levels: `levels\<theme>\<theme>N.bin` + `.tbs` for breaky, garden, pool, lab, cherry, beach, rest, school, front(end); `levels\cars.bin`, `levels\cached.bin`.
- Smacker videos: `streams\...` (character intros, driving-school lessons, credits, `win.smk`, `cdscache.smk`).
- Modes in strings: single race, tournament, knockout, head-to-head, time trial, driving school, battle/sprint, network (TCP/IP via DirectPlay), demo mode.
- **Name-entry cheat codes** (table at 0x470420, checked by `CheckNameCheatCodes` 0x432020), on/off pairs: `TANKS4ME`/`NOTANKS`, `GIMMEALL`, `WINTERY`/`CONFETTI`, `CATLIVES`/`3LIVES`.
- PlayStation port leftovers: memory-card code and `BESLES-00016` (the PAL PS1 product code), "NO DONGLE DETECTED".

## Files
- `MICRO_decompiled.c` — Ghidra 11.4.2 pseudocode for all 1,464 functions (0 failures). Not recompilable as-is.
- `functions.tsv` — every function: address, name, size, caller/callee counts, strings it references. Best index into the C file.
- `structure.txt` — sections with entropy, full import list, resources.
- `strings.txt` — all printable strings (>= 6 chars) with file offsets.

## Naming
About 60 functions were named by hand from their strings and API calls (e.g. `WinMain`, `MainWndProc`, `DDErrorToString`, `Cars_LoadCarsBin`, `Frontend_SelectCourse`). Functions that reference `comm.c` or `directx.cpp` got `comm_`/`dx_` prefixes. MSVC library functions Ghidra recognised keep their CRT names. Everything else is still `FUN_<address>`. Names are informed guesses from context.
