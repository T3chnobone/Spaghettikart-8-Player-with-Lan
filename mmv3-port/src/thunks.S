/* i686 assembly helpers (GNU as, AT&T syntax). */
    .text

/* Widened on-screen test used by the patched car/object visibility checks.
   In:  edi = bounding radius in screen pixels.
   Out: edx = -(radius + ext), edi = radius + [0x4734d8] (view width) + ext. */
    .globl _Stub_VisWiden
_Stub_VisWiden:
    movl    %edi, %edx
    addl    _g_visExt, %edx
    negl    %edx
    addl    0x4734d8, %edi
    addl    _g_visExt, %edi
    ret

/* Replaces FUN_00451180 (player control word getter, ECX = player, result in AX). The original
   changes only EAX, so ECX and EDX are kept for the callers. */
    .globl _Stub_PlayerControls
_Stub_PlayerControls:
    pushl   %ecx
    pushl   %edx
    pushl   %ecx
    call    _Hook_PlayerControls
    addl    $4, %esp
    popl    %edx
    popl    %ecx
    ret

/* Entry of the game's Direct3D polygon routine (0x443590, ECX = polygon, EDX = projected vertex
   array). Records both for the subpixel fix, runs the 5 bytes the jump replaced and goes on at
   0x443595. */
    .globl _Stub_DxPoly
_Stub_DxPoly:
    movl    %ecx, _g_dxPoly
    movl    %edx, _g_dxVerts
    subl    $8, %esp
    pushl   %ebx
    pushl   %esi
    jmp     *dxPolyResume
    .data
dxPolyResume:
    .long   0x443595
    .text

/* Forwarders for ddraw.dll exports the game does not use. Each one resolves the system
   ddraw.dll entry point on first use and tail-jumps to it, leaving the stack untouched. */
.macro FORWARD name, index
    .globl _Fwd_\name
_Fwd_\name:
    movl    _g_fwd + 4*\index, %eax
    testl   %eax, %eax
    jnz     1f
    pushl   $\index
    call    _ResolveForward@4
1:  jmp     *%eax
.endm

    FORWARD AcquireDDThreadLock, 0
    FORWARD CompleteCreateSysmemSurface, 1
    FORWARD D3DParseUnknownCommand, 2
    FORWARD DDGetAttachedSurfaceLcl, 3
    FORWARD DDInternalLock, 4
    FORWARD DDInternalUnlock, 5
    FORWARD DSoundHelp, 6
    FORWARD DirectDrawCreateEx, 7
    FORWARD DirectDrawEnumerateExA, 8
    FORWARD DirectDrawEnumerateExW, 9
    FORWARD DirectDrawEnumerateW, 10
    FORWARD DllCanUnloadNow, 11
    FORWARD DllGetClassObject, 12
    FORWARD GetDDSurfaceLocal, 13
    FORWARD GetOLEThunkData, 14
    FORWARD GetSurfaceFromDC, 15
    FORWARD RegisterSpecialCase, 16
    FORWARD ReleaseDDThreadLock, 17
    FORWARD SetAppCompatData, 18
