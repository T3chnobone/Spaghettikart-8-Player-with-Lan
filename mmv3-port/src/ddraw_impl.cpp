// DirectDraw (IDirectDraw/2, IDirectDrawSurface/2/3, IDirectDrawPalette, IDirectDrawClipper) and
// Direct3D 5 (IDirect3D2, IDirect3DDevice2, IDirect3DViewport2, IDirect3DMaterial2,
// IDirect3DTexture/2) implemented on top of the OpenGL renderer.
//
// Every interface is a hand-written vtable of __stdcall functions so that each slot has exactly
// the argument count the 1998 SDK headers define (the callee pops the stack, so arity matters).
#define INITGUID
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>
#include "common.h"
#include "renderer.h"
#include "texpack.h"
#include "videohd.h"
#include <vector>
#include <string.h>

#define STD __stdcall
typedef void* (*Fn)();
#define V(f) (Fn)(f)

// ------------------------------------------------------------------ object layouts
struct Palette;
struct Surface;
struct Device;
struct Viewport;
struct Material;

struct DDraw {
    void* vt1;      // IDirectDraw
    void* vt2;      // IDirectDraw2
    void* vt3d;     // IDirect3D2
    void* vt3d1;    // IDirect3D (v1, used by the game's device enumeration)
    LONG ref;
    HWND hwnd;
    DWORD coop;
    int modeW, modeH, modeBpp;
};

struct Palette {
    void* vt;
    LONG ref;
    PALETTEENTRY e[256];
    uint32_t version;
    unsigned gltex;
    uint32_t uploaded;
};

struct Clipper {
    void* vt;
    LONG ref;
    HWND hwnd;
};

struct Surface {
    void* vt;       // IDirectDrawSurface/2/3 (shared layout)
    void* vtTex2;   // IDirect3DTexture2
    void* vtTex1;   // IDirect3DTexture
    LONG ref;
    DDraw* dd;
    DDSCAPS caps;
    int w, h, bpp, pitch;
    DDPIXELFORMAT pf;
    std::vector<uint8_t> mem;
    Surface* back;      // flip chain back buffer (primary only)
    Surface* zbuf;      // attached z-buffer
    Surface* owner;     // primary that owns this back buffer
    Palette* pal;
    Clipper* clip;
    bool hasSrcKey;
    DDCOLORKEY srcKey;
    GLTexture gl;
    bool dirty;
    uint32_t palVersion;
    DWORD handle;       // D3D texture handle
    int lockCount;
    int writes;         // CPU writes (Unlock/Blt/Texture::Load)
    int uploadedWrites; // writes at the last GL upload
    int changes;        // uploads with new contents in quick succession; many = a video
    DWORD changeTick;   // time of the last such upload
    DWORD loadTick;     // time of the last Texture::Load into this surface
    uint64_t hash;      // texture pack hash of the uploaded contents (0 = none)
};

struct Viewport {
    void* vt;
    LONG ref;
    D3DVIEWPORT2 vp;
    D3DMATERIALHANDLE bg;
    Surface* bgDepth;
};

struct Material {
    void* vt;
    LONG ref;
    D3DMATERIAL m;
    D3DMATERIALHANDLE handle;
};

struct Light {
    void* vt;
    LONG ref;
    D3DLIGHT l;
};

struct Device {
    void* vt;       // IDirect3DDevice2
    LONG ref;
    DDraw* dd;
    Surface* target;
    Viewport* cur;
    std::vector<Viewport*> vps;
    DWORD lightState[16];
    D3DMATRIX xf[4];
    // Begin/Vertex/End emulation
    D3DPRIMITIVETYPE bPrim;
    std::vector<D3DTLVERTEX> bVerts;
};

// Handles
static std::vector<Surface*> s_texHandles(1, nullptr);
static std::vector<Material*> s_matHandles(1, nullptr);
static Device* s_device = nullptr;
static Surface* s_primary = nullptr;

template <class T> static T* From(void* iface, size_t offset) { return (T*)((char*)iface - offset); }
#define DD_FROM(p, member) From<DDraw>(p, offsetof(DDraw, member))
#define SURF(p) ((Surface*)(p))
#define SURF_TEX2(p) From<Surface>(p, offsetof(Surface, vtTex2))
#define SURF_TEX1(p) From<Surface>(p, offsetof(Surface, vtTex1))

static bool IsGuid(REFIID a, const GUID& b) { return memcmp(&a, &b, sizeof(GUID)) == 0; }

static void LogGuid(const char* what, REFIID r) {
    Log("%s: unsupported interface {%08lx-%04x-%04x-%02x%02x-...}", what, r.Data1, r.Data2, r.Data3,
        r.Data4[0], r.Data4[1]);
}

// ------------------------------------------------------------------ pixel formats
static DDPIXELFORMAT PF_Pal8() {
    DDPIXELFORMAT p = {}; p.dwSize = sizeof(p);
    p.dwFlags = DDPF_PALETTEINDEXED8 | DDPF_RGB; p.dwRGBBitCount = 8;
    return p;
}
static DDPIXELFORMAT PF_16(DWORD r, DWORD g, DWORD b, DWORD a) {
    DDPIXELFORMAT p = {}; p.dwSize = sizeof(p);
    p.dwFlags = DDPF_RGB | (a ? DDPF_ALPHAPIXELS : 0); p.dwRGBBitCount = 16;
    p.dwRBitMask = r; p.dwGBitMask = g; p.dwBBitMask = b; p.dwRGBAlphaBitMask = a;
    return p;
}
static DDPIXELFORMAT PF_565() { return PF_16(0xf800, 0x07e0, 0x001f, 0); }
static DDPIXELFORMAT PF_1555() { return PF_16(0x7c00, 0x03e0, 0x001f, 0x8000); }
static DDPIXELFORMAT PF_4444() { return PF_16(0x0f00, 0x00f0, 0x000f, 0xf000); }

static int MaskShift(DWORD m) { int s = 0; if (!m) return 0; while (!(m & 1)) { m >>= 1; s++; } return s; }
static int MaskBits(DWORD m) { int b = 0; while (m) { b += m & 1; m >>= 1; } return b; }
static uint32_t Expand(uint32_t v, DWORD mask) {
    if (!mask) return 255;
    int bits = MaskBits(mask);
    v = (v & mask) >> MaskShift(mask);
    uint32_t maxv = (1u << bits) - 1;
    return (v * 255 + maxv / 2) / maxv;
}

// ------------------------------------------------------------------ surfaces
static void SurfaceUpload(Surface* s);

static Surface* NewSurface(DDraw* dd);
static void SurfaceFree(Surface* s) {
    if (s->back) { Surface* b = s->back; s->back = nullptr; b->owner = nullptr; SurfaceFree(b); }
    if (s->zbuf) { ((IUnknown*)s->zbuf)->Release(); s->zbuf = nullptr; }
    if (s->pal) { ((IUnknown*)s->pal)->Release(); s->pal = nullptr; }
    if (s->handle && s->handle < s_texHandles.size()) s_texHandles[s->handle] = nullptr;
    R::DeleteTexture(s->gl);
    if (s == s_primary) s_primary = nullptr;
    delete s;
}

static HRESULT STD S_QueryInterface(void* This, REFIID riid, void** out) {
    Surface* s = SURF(This);
    if (IsGuid(riid, IID_IUnknown) || IsGuid(riid, IID_IDirectDrawSurface) ||
        IsGuid(riid, IID_IDirectDrawSurface2) || IsGuid(riid, IID_IDirectDrawSurface3)) {
        *out = &s->vt;
    } else if (IsGuid(riid, IID_IDirect3DTexture2)) {
        *out = &s->vtTex2;
    } else if (IsGuid(riid, IID_IDirect3DTexture)) {
        *out = &s->vtTex1;
    } else {
        LogGuid("Surface::QueryInterface", riid);
        *out = nullptr;
        return E_NOINTERFACE;
    }
    InterlockedIncrement(&s->ref);
    return S_OK;
}
static ULONG STD S_AddRef(void* This) { return InterlockedIncrement(&SURF(This)->ref); }
static ULONG STD S_Release(void* This) {
    Surface* s = SURF(This);
    LONG r = InterlockedDecrement(&s->ref);
    if (r == 0) {
        if (s->owner) return 0;   // back buffers live as long as their primary
        SurfaceFree(s);
    }
    return r < 0 ? 0 : r;
}
static HRESULT STD S_AddAttachedSurface(void* This, void* att) {
    Surface* s = SURF(This);
    Surface* a = SURF(att);
    if (a && (a->caps.dwCaps & DDSCAPS_ZBUFFER)) {
        if (s->zbuf) ((IUnknown*)s->zbuf)->Release();
        s->zbuf = a;
        InterlockedIncrement(&a->ref);
        return DD_OK;
    }
    LOG_ONCE("AddAttachedSurface: non z-buffer attach ignored");
    return DD_OK;
}
static HRESULT STD S_AddOverlayDirtyRect(void*, LPRECT) { return DD_OK; }

static void FillSurfaceDesc(Surface* s, DDSURFACEDESC* d) {
    DWORD size = d->dwSize ? d->dwSize : sizeof(DDSURFACEDESC);
    memset(d, 0, size < sizeof(DDSURFACEDESC) ? size : sizeof(DDSURFACEDESC));
    d->dwSize = size;
    d->dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT;
    d->dwWidth = s->w;
    d->dwHeight = s->h;
    d->lPitch = s->pitch;
    d->ddpfPixelFormat = s->pf;
    d->ddsCaps = s->caps;
    if (s->caps.dwCaps & DDSCAPS_ZBUFFER) { d->dwFlags |= DDSD_ZBUFFERBITDEPTH; d->dwZBufferBitDepth = s->bpp; }
    if (s->back) { d->dwFlags |= DDSD_BACKBUFFERCOUNT; d->dwBackBufferCount = 1; }
    if (s->hasSrcKey) { d->dwFlags |= DDSD_CKSRCBLT; d->ddckCKSrcBlt = s->srcKey; }
}

static void EnsureMem(Surface* s) {
    size_t need = (size_t)s->pitch * s->h;
    if (s->mem.size() < need) s->mem.assign(need, 0);
}

static uint32_t SurfaceFillValue(Surface* s, DWORD color) {
    (void)s;
    return color;
}

static void FillRectMem(Surface* s, const RECT* r, DWORD value) {
    EnsureMem(s);
    RECT rc = r ? *r : RECT{0, 0, s->w, s->h};
    if (rc.left < 0) rc.left = 0;
    if (rc.top < 0) rc.top = 0;
    if (rc.right > s->w) rc.right = s->w;
    if (rc.bottom > s->h) rc.bottom = s->h;
    int bpp = s->bpp / 8;
    for (int y = rc.top; y < rc.bottom; y++) {
        uint8_t* row = s->mem.data() + (size_t)y * s->pitch + rc.left * bpp;
        for (int x = rc.left; x < rc.right; x++, row += bpp) {
            if (bpp == 1) row[0] = (uint8_t)value;
            else if (bpp == 2) *(uint16_t*)row = (uint16_t)value;
            else *(uint32_t*)row = value;
        }
    }
    s->dirty = true;
}

static void CopyRectMem(Surface* d, const RECT* dr, Surface* s, const RECT* sr, bool useKey) {
    EnsureMem(d);
    EnsureMem(s);
    RECT a = dr ? *dr : RECT{0, 0, d->w, d->h};
    RECT b = sr ? *sr : RECT{0, 0, s->w, s->h};
    int w = a.right - a.left, h = a.bottom - a.top;
    int sw = b.right - b.left, sh = b.bottom - b.top;
    if (w <= 0 || h <= 0 || sw <= 0 || sh <= 0) return;
    int bpp = d->bpp / 8;
    if (bpp != s->bpp / 8) { LOG_ONCE("Blt between different depths ignored"); return; }
    DWORD key = s->srcKey.dwColorSpaceLowValue;
    for (int y = 0; y < h; y++) {
        int dy = a.top + y, sy = b.top + y * sh / h;
        if (dy < 0 || dy >= d->h || sy < 0 || sy >= s->h) continue;
        for (int x = 0; x < w; x++) {
            int dx = a.left + x, sx = b.left + x * sw / w;
            if (dx < 0 || dx >= d->w || sx < 0 || sx >= s->w) continue;
            const uint8_t* sp = s->mem.data() + (size_t)sy * s->pitch + sx * bpp;
            uint8_t* dp = d->mem.data() + (size_t)dy * d->pitch + dx * bpp;
            DWORD v = bpp == 1 ? sp[0] : bpp == 2 ? *(const uint16_t*)sp : *(const uint32_t*)sp;
            if (useKey && v == key) continue;
            memcpy(dp, sp, bpp);
        }
    }
    d->dirty = true;
    d->writes++;
}

static bool IsFlipTarget(Surface* s) { return s == s_primary || (s_primary && s == s_primary->back); }

static HRESULT STD S_Blt(void* This, LPRECT dr, void* src, LPRECT sr, DWORD flags, LPDDBLTFX fx) {
    Surface* d = SURF(This);
    if (flags & DDBLT_DEPTHFILL) {
        DWORD maxv = d->bpp >= 32 ? 0xffffffffu : ((1u << d->bpp) - 1);
        float z = fx ? (float)((double)fx->dwFillDepth / (double)maxv) : 1.0f;
        if (z > 1.0f) z = 1.0f;
        R::ClearDepth(z);
        return DD_OK;
    }
    if (flags & DDBLT_COLORFILL) {
        if (IsFlipTarget(d) && s_device) {
            DWORD c = fx ? fx->dwFillColor : 0;
            uint32_t argb = (Expand(c, d->pf.dwRBitMask) << 16) | (Expand(c, d->pf.dwGBitMask) << 8) |
                            Expand(c, d->pf.dwBBitMask);
            R::Clear(true, argb, false, 1.0f, dr, dr ? 1 : 0);
        } else {
            FillRectMem(d, dr, fx ? SurfaceFillValue(d, fx->dwFillColor) : 0);
        }
        return DD_OK;
    }
    Surface* s = SURF(src);
    if (!s) return DD_OK;
    if (d == s_primary && s_primary && s == s_primary->back) {
        // Windowed presentation path (back buffer -> primary).
        if (s_device) R::Present();
        else if (s_primary->pal) R::PresentIndexed(s->mem.data(), s->w, s->h, s->pitch, s_primary->pal->e);
        return DD_OK;
    }
    CopyRectMem(d, dr, s, sr, (flags & DDBLT_KEYSRC) != 0 && s->hasSrcKey);
    return DD_OK;
}
static HRESULT STD S_BltBatch(void*, LPDDBLTBATCH, DWORD, DWORD) { return DDERR_UNSUPPORTED; }
static HRESULT STD S_BltFast(void* This, DWORD x, DWORD y, void* src, LPRECT sr, DWORD flags) {
    Surface* d = SURF(This);
    Surface* s = SURF(src);
    if (!s) return DDERR_INVALIDPARAMS;
    RECT b = sr ? *sr : RECT{0, 0, s->w, s->h};
    RECT a = { (LONG)x, (LONG)y, (LONG)x + (b.right - b.left), (LONG)y + (b.bottom - b.top) };
    CopyRectMem(d, &a, s, &b, (flags & DDBLTFAST_SRCCOLORKEY) != 0 && s->hasSrcKey);
    return DD_OK;
}
static HRESULT STD S_DeleteAttachedSurface(void* This, DWORD, void* att) {
    Surface* s = SURF(This);
    if (att && SURF(att) == s->zbuf) { ((IUnknown*)s->zbuf)->Release(); s->zbuf = nullptr; }
    return DD_OK;
}
static HRESULT STD S_EnumAttachedSurfaces(void* This, LPVOID ctx, LPDDENUMSURFACESCALLBACK cb) {
    Surface* s = SURF(This);
    if (!cb) return DDERR_INVALIDPARAMS;
    Surface* list[2] = { s->back, s->zbuf };
    for (Surface* a : list) {
        if (!a) continue;
        InterlockedIncrement(&a->ref);
        DDSURFACEDESC d = {}; d.dwSize = sizeof(d);
        FillSurfaceDesc(a, &d);
        if (cb((LPDIRECTDRAWSURFACE)&a->vt, &d, ctx) == DDENUMRET_CANCEL) break;
    }
    return DD_OK;
}
static HRESULT STD S_EnumOverlayZOrders(void*, DWORD, LPVOID, LPDDENUMSURFACESCALLBACK) { return DD_OK; }
static HRESULT STD S_Flip(void* This, void*, DWORD) {
    Surface* s = SURF(This);
    if (s != s_primary) return DD_OK;
    if (s_device) R::Present();
    else if (s->back && s->pal) R::PresentIndexed(s->back->mem.data(), s->back->w, s->back->h, s->back->pitch, s->pal->e);
    else if (s->back) {
        static PALETTEENTRY gray[256];
        for (int i = 0; i < 256; i++) gray[i].peRed = gray[i].peGreen = gray[i].peBlue = (BYTE)i;
        R::PresentIndexed(s->back->mem.data(), s->back->w, s->back->h, s->back->pitch, gray);
    }
    return DD_OK;
}
static HRESULT STD S_GetAttachedSurface(void* This, LPDDSCAPS caps, void** out) {
    Surface* s = SURF(This);
    Surface* r = nullptr;
    if (caps && (caps->dwCaps & DDSCAPS_ZBUFFER)) r = s->zbuf;
    else if (caps && (caps->dwCaps & (DDSCAPS_BACKBUFFER | DDSCAPS_FLIP))) r = s->back;
    if (!r) { *out = nullptr; return DDERR_NOTFOUND; }
    InterlockedIncrement(&r->ref);
    *out = &r->vt;
    return DD_OK;
}
static HRESULT STD S_GetBltStatus(void*, DWORD) { return DD_OK; }
static HRESULT STD S_GetCaps(void* This, LPDDSCAPS caps) { if (caps) *caps = SURF(This)->caps; return DD_OK; }
static HRESULT STD S_GetClipper(void* This, void** out) {
    Surface* s = SURF(This);
    if (!s->clip) { *out = nullptr; return DDERR_NOCLIPPERATTACHED; }
    InterlockedIncrement(&s->clip->ref);
    *out = s->clip;
    return DD_OK;
}
static HRESULT STD S_GetColorKey(void* This, DWORD, LPDDCOLORKEY k) {
    Surface* s = SURF(This);
    if (!s->hasSrcKey) return DDERR_NOCOLORKEY;
    if (k) *k = s->srcKey;
    return DD_OK;
}
static HRESULT STD S_GetDC(void*, HDC* dc) { LOG_ONCE("Surface::GetDC not supported"); if (dc) *dc = nullptr; return DDERR_UNSUPPORTED; }
static HRESULT STD S_GetFlipStatus(void*, DWORD) { return DD_OK; }
static HRESULT STD S_GetOverlayPosition(void*, LPLONG, LPLONG) { return DDERR_NOTAOVERLAYSURFACE; }
static HRESULT STD S_GetPalette(void* This, void** out) {
    Surface* s = SURF(This);
    if (!s->pal) { *out = nullptr; return DDERR_NOPALETTEATTACHED; }
    InterlockedIncrement(&s->pal->ref);
    *out = s->pal;
    return DD_OK;
}
static HRESULT STD S_GetPixelFormat(void* This, LPDDPIXELFORMAT pf) { if (pf) *pf = SURF(This)->pf; return DD_OK; }
static HRESULT STD S_GetSurfaceDesc(void* This, LPDDSURFACEDESC d) { if (!d) return DDERR_INVALIDPARAMS; FillSurfaceDesc(SURF(This), d); return DD_OK; }
static HRESULT STD S_Initialize(void*, void*, LPDDSURFACEDESC) { return DDERR_ALREADYINITIALIZED; }
static HRESULT STD S_IsLost(void*) { return DD_OK; }
static HRESULT STD S_Lock(void* This, LPRECT r, LPDDSURFACEDESC d, DWORD, HANDLE) {
    Surface* s = SURF(This);
    EnsureMem(s);
    if (d) {
        FillSurfaceDesc(s, d);
        d->dwFlags |= DDSD_LPSURFACE;
        uint8_t* p = s->mem.data();
        if (r) p += (size_t)r->top * s->pitch + r->left * (s->bpp / 8);
        d->lpSurface = p;
    }
    if (IsFlipTarget(s) && s_device) LOG_ONCE("Lock on the 3D back buffer: CPU writes are not shown");
    s->lockCount++;
    return DD_OK;
}
static HRESULT STD S_ReleaseDC(void*, HDC) { return DD_OK; }
static HRESULT STD S_Restore(void*) { return DD_OK; }
static HRESULT STD S_SetClipper(void* This, void* c) {
    Surface* s = SURF(This);
    if (s->clip) ((IUnknown*)s->clip)->Release();
    s->clip = (Clipper*)c;
    if (s->clip) InterlockedIncrement(&s->clip->ref);
    return DD_OK;
}
static HRESULT STD S_SetColorKey(void* This, DWORD flags, LPDDCOLORKEY k) {
    Surface* s = SURF(This);
    if (flags & DDCKEY_SRCBLT) {
        s->hasSrcKey = k != nullptr;
        if (k) s->srcKey = *k;
        s->dirty = true;
    }
    return DD_OK;
}
static HRESULT STD S_SetOverlayPosition(void*, LONG, LONG) { return DDERR_NOTAOVERLAYSURFACE; }
static HRESULT STD S_SetPalette(void* This, void* p) {
    Surface* s = SURF(This);
    if (s->pal) ((IUnknown*)s->pal)->Release();
    s->pal = (Palette*)p;
    if (s->pal) InterlockedIncrement(&s->pal->ref);
    s->dirty = true;
    return DD_OK;
}
static HRESULT STD S_Unlock(void* This, LPVOID) {
    Surface* s = SURF(This);
    if (s->lockCount > 0) s->lockCount--;
    s->dirty = true;
    s->writes++;
    return DD_OK;
}
static HRESULT STD S_UpdateOverlay(void*, LPRECT, void*, LPRECT, DWORD, LPDDOVERLAYFX) { return DDERR_NOTAOVERLAYSURFACE; }
static HRESULT STD S_UpdateOverlayDisplay(void*, DWORD) { return DDERR_NOTAOVERLAYSURFACE; }
static HRESULT STD S_UpdateOverlayZOrder(void*, DWORD, void*) { return DDERR_NOTAOVERLAYSURFACE; }
static HRESULT STD S_GetDDInterface(void* This, LPVOID* out) {
    Surface* s = SURF(This);
    InterlockedIncrement(&s->dd->ref);
    *out = &s->dd->vt1;
    return DD_OK;
}
static HRESULT STD S_PageLock(void*, DWORD) { return DD_OK; }
static HRESULT STD S_PageUnlock(void*, DWORD) { return DD_OK; }
static HRESULT STD S_SetSurfaceDesc(void*, LPDDSURFACEDESC, DWORD) { return DDERR_UNSUPPORTED; }

static Fn s_surfVt[] = {
    V(S_QueryInterface), V(S_AddRef), V(S_Release),
    V(S_AddAttachedSurface), V(S_AddOverlayDirtyRect), V(S_Blt), V(S_BltBatch), V(S_BltFast),
    V(S_DeleteAttachedSurface), V(S_EnumAttachedSurfaces), V(S_EnumOverlayZOrders), V(S_Flip),
    V(S_GetAttachedSurface), V(S_GetBltStatus), V(S_GetCaps), V(S_GetClipper), V(S_GetColorKey),
    V(S_GetDC), V(S_GetFlipStatus), V(S_GetOverlayPosition), V(S_GetPalette), V(S_GetPixelFormat),
    V(S_GetSurfaceDesc), V(S_Initialize), V(S_IsLost), V(S_Lock), V(S_ReleaseDC), V(S_Restore),
    V(S_SetClipper), V(S_SetColorKey), V(S_SetOverlayPosition), V(S_SetPalette), V(S_Unlock),
    V(S_UpdateOverlay), V(S_UpdateOverlayDisplay), V(S_UpdateOverlayZOrder),
    V(S_GetDDInterface), V(S_PageLock), V(S_PageUnlock), V(S_SetSurfaceDesc),
};

// ---- IDirect3DTexture2 / IDirect3DTexture (secondary vtables of Surface)
static DWORD TextureHandle(Surface* s) {
    if (!s->handle) {
        s->handle = (DWORD)s_texHandles.size();
        s_texHandles.push_back(s);
    }
    return s->handle;
}
static HRESULT STD T2_QueryInterface(void* This, REFIID r, void** o) { return S_QueryInterface(SURF_TEX2(This), r, o); }
static ULONG STD T2_AddRef(void* This) { return S_AddRef(SURF_TEX2(This)); }
static ULONG STD T2_Release(void* This) { return S_Release(SURF_TEX2(This)); }
static HRESULT STD T2_GetHandle(void* This, void*, D3DTEXTUREHANDLE* h) { if (h) *h = TextureHandle(SURF_TEX2(This)); return D3D_OK; }
static HRESULT STD T2_PaletteChanged(void* This, DWORD, DWORD) { SURF_TEX2(This)->dirty = true; return D3D_OK; }
volatile long g_dbgTexLoads = 0, g_dbgTexUploads = 0;
static void TextureDumpNow(Surface* s);
static void TextureLoad(Surface* d, Surface* s) {
    if (!d || !s) return;
    g_dbgTexLoads++;
    if (d->w != s->w || d->h != s->h || d->bpp != s->bpp) {
        Log("Texture::Load size mismatch %dx%dx%d <- %dx%dx%d", d->w, d->h, d->bpp, s->w, s->h, s->bpp);
        return;
    }
    EnsureMem(d);
    EnsureMem(s);
    for (int y = 0; y < d->h; y++)
        memcpy(d->mem.data() + (size_t)y * d->pitch, s->mem.data() + (size_t)y * s->pitch, (size_t)d->w * d->bpp / 8);
    if (!d->hasSrcKey && s->hasSrcKey) { d->hasSrcKey = true; d->srcKey = s->srcKey; }
    d->dirty = true;
    // One write to the texture the game draws with. (It used to inherit the write count of the
    // system-memory source, but the game loads every texture through the same few source surfaces,
    // so everything after the first three loads looked like a video and was never dumped or replaced.)
    d->writes++;
    // Dump at load time too, so textures that are loaded but not drawn this session are saved.
    // Not for repeated loads (videos load a frame into the same texture many times a second) or
    // 8-bit textures (their hash includes the palette at draw time).
    DWORD now = GetTickCount();
    bool repeat = d->loadTick && now - d->loadTick < 2000;
    d->loadTick = now ? now : 1;
    if (g_cfg.texture_dump && !repeat && d->changes < 3 && d->bpp != 8 && d->w >= 8 && d->h >= 8) TextureDumpNow(d);
}
static HRESULT STD T2_Load(void* This, void* src) {
    TextureLoad(SURF_TEX2(This), src ? SURF_TEX2(src) : nullptr);
    return D3D_OK;
}
static Fn s_tex2Vt[] = { V(T2_QueryInterface), V(T2_AddRef), V(T2_Release), V(T2_GetHandle), V(T2_PaletteChanged), V(T2_Load) };

static HRESULT STD T1_QueryInterface(void* This, REFIID r, void** o) { return S_QueryInterface(SURF_TEX1(This), r, o); }
static ULONG STD T1_AddRef(void* This) { return S_AddRef(SURF_TEX1(This)); }
static ULONG STD T1_Release(void* This) { return S_Release(SURF_TEX1(This)); }
static HRESULT STD T1_Initialize(void*, void*, void*) { return D3D_OK; }
static HRESULT STD T1_GetHandle(void* This, void*, D3DTEXTUREHANDLE* h) { if (h) *h = TextureHandle(SURF_TEX1(This)); return D3D_OK; }
static HRESULT STD T1_PaletteChanged(void* This, DWORD, DWORD) { SURF_TEX1(This)->dirty = true; return D3D_OK; }
static HRESULT STD T1_Load(void* This, void* src) { TextureLoad(SURF_TEX1(This), src ? SURF_TEX1(src) : nullptr); return D3D_OK; }
static HRESULT STD T1_Unload(void*) { return D3D_OK; }
static Fn s_tex1Vt[] = { V(T1_QueryInterface), V(T1_AddRef), V(T1_Release), V(T1_Initialize), V(T1_GetHandle),
                         V(T1_PaletteChanged), V(T1_Load), V(T1_Unload) };

static Surface* NewSurface(DDraw* dd) {
    Surface* s = new Surface();
    s->vt = s_surfVt;
    s->vtTex2 = s_tex2Vt;
    s->vtTex1 = s_tex1Vt;
    s->ref = 1;
    s->dd = dd;
    s->dirty = true;
    return s;
}

// Texture pack hash: FNV-1a 64 over the size, pixel format, colour key, the visible bytes of every
// row and (8-bit textures) the 256 palette entries. textures\<hash>.png replaces the texture.
static uint64_t TexHash(Surface* s, const Palette* pal) {
    uint64_t h = 0xcbf29ce484222325ull;
    auto add = [&h](const void* p, size_t n) {
        const uint8_t* b = (const uint8_t*)p;
        for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 0x100000001b3ull; }
    };
    int hdr[8] = { s->w, s->h, s->bpp, (int)s->pf.dwRBitMask, (int)s->pf.dwGBitMask, (int)s->pf.dwBBitMask,
                   (int)((s->pf.dwFlags & DDPF_ALPHAPIXELS) ? s->pf.dwRGBAlphaBitMask : 0),
                   s->hasSrcKey ? (int)s->srcKey.dwColorSpaceLowValue : -1 };
    add(hdr, sizeof(hdr));
    size_t row = (size_t)s->w * s->bpp / 8;
    for (int y = 0; y < s->h; y++) add(s->mem.data() + (size_t)y * s->pitch, row);
    if (s->bpp == 8 && pal)
        for (int i = 0; i < 256; i++) { uint8_t c[3] = { pal->e[i].peRed, pal->e[i].peGreen, pal->e[i].peBlue }; add(c, 3); }
    return h ? h : 1;
}

static Palette* TexPalette(Surface* s) { return s->pal ? s->pal : (s_primary ? s_primary->pal : nullptr); }

// The surface in 32-bit RGBA, with colour-keyed texels at alpha 0.
static void SurfaceToRGBA(Surface* s, std::vector<uint32_t>& rgba) {
    rgba.resize((size_t)s->w * s->h);
    if (s->bpp == 8) {
        const Palette* p = TexPalette(s);
        int key = s->hasSrcKey ? (int)(s->srcKey.dwColorSpaceLowValue & 0xff) : -1;
        for (int y = 0; y < s->h; y++) {
            const uint8_t* row = s->mem.data() + (size_t)y * s->pitch;
            for (int x = 0; x < s->w; x++) {
                int i = row[x];
                uint32_t c = p ? (p->e[i].peRed | (p->e[i].peGreen << 8) | (p->e[i].peBlue << 16)) : (uint32_t)(i * 0x010101);
                rgba[(size_t)y * s->w + x] = c | (i == key ? 0u : 0xff000000u);
            }
        }
        return;
    }
    const DDPIXELFORMAT& pf = s->pf;
    bool key = s->hasSrcKey && !(pf.dwFlags & DDPF_ALPHAPIXELS);
    DWORD kv = s->srcKey.dwColorSpaceLowValue;
    int bpp = s->bpp / 8;
    for (int y = 0; y < s->h; y++) {
        const uint8_t* row = s->mem.data() + (size_t)y * s->pitch;
        for (int x = 0; x < s->w; x++) {
            DWORD v = bpp == 2 ? ((const uint16_t*)row)[x] : bpp == 4 ? ((const uint32_t*)row)[x]
                                                                 : (row[x * 3] | (row[x * 3 + 1] << 8) | (row[x * 3 + 2] << 16));
            uint32_t r = Expand(v, pf.dwRBitMask), g = Expand(v, pf.dwGBitMask), b = Expand(v, pf.dwBBitMask);
            uint32_t a = (pf.dwFlags & DDPF_ALPHAPIXELS) ? Expand(v, pf.dwRGBAlphaBitMask) : 255;
            if (key && v == kv) a = 0;
            rgba[(size_t)y * s->w + x] = r | (g << 8) | (b << 16) | (a << 24);
        }
    }
}

static void TextureDumpNow(Surface* s) {
    Palette* p = TexPalette(s);
    uint64_t h = TexHash(s, s->bpp == 8 ? p : nullptr);
    std::vector<uint32_t> rgba;
    SurfaceToRGBA(s, rgba);
    TexPackDump(h, rgba.data(), s->w, s->h);
}

// HD character videos (videohd.cpp). While a video with upscaled frames plays into a texture page,
// the page that holds the frame now in Smacker's buffer is uploaded k times larger (the rest of the
// page enlarged without filtering, which looks the same once drawn) with the HD frame pasted into the
// video's place. The page is recognised by its pixels: the video's rectangle must match the buffer,
// either as the same 8-bit indices or, with 16-bit textures, as the game's index -> texel table at
// 0x4C9F80 that dx_00443170 copies the page through. Transparency comes from the original texels.
static bool VideoPageMatches(Surface* s, const VideoHDInfo& v) {
    if (v.left + v.w > s->w || v.top + v.h > s->h) return false;
    if (s->bpp == 8) {
        for (int y = 0; y < v.h; y++)
            if (memcmp(s->mem.data() + (size_t)(v.top + y) * s->pitch + v.left, v.buf + (size_t)(v.top + y) * v.pitch + v.left, v.w))
                return false;
        return true;
    }
    if (s->bpp != 16) return false;
    const uint32_t* lut = (const uint32_t*)0x4c9f80;
    for (int y = 0; y < v.h; y++) {
        const uint16_t* row = (const uint16_t*)(s->mem.data() + (size_t)(v.top + y) * s->pitch) + v.left;
        const uint8_t* src = v.buf + (size_t)(v.top + y) * v.pitch + v.left;
        for (int x = 0; x < v.w; x++)
            if (row[x] != (uint16_t)lut[src[x]]) return false;
    }
    return true;
}

static bool UploadVideoHD(Surface* s, uint32_t pv) {
    VideoHDInfo v;
    if (!VideoHDGet(v) || s->w > 1024 || s->h > 1024 || !VideoPageMatches(s, v)) return false;
    int fw = 0, fh = 0;
    const uint32_t* hd = VideoHDFrame(v.frame, fw, fh);
    if (!hd || fw <= v.w || fh <= v.h) return false;
    int k = (fw + v.w / 2) / v.w;
    if (k > 8) k = 8;
    while (k > 1 && (s->w * k > 4096 || s->h * k > 4096)) k--;
    if (k < 2) return false;
    std::vector<uint32_t> page;
    SurfaceToRGBA(s, page);
    const bool alphaFmt = s->bpp != 8 && (s->pf.dwFlags & DDPF_ALPHAPIXELS);
    const bool keyed = s->hasSrcKey && !alphaFmt;
    if ((keyed || alphaFmt) && g_cfg.texture_filter != 2) TexBleedTransparent(page.data(), s->w, s->h);
    const int W = s->w * k, H = s->h * k;
    static std::vector<uint32_t> big;
    big.resize((size_t)W * H);
    for (int y = 0; y < H; y++) {
        const uint32_t* src = page.data() + (size_t)(y / k) * s->w;
        uint32_t* dst = big.data() + (size_t)y * W;
        for (int x = 0; x < W; x++) dst[x] = src[x / k];
    }
    const int rw = v.w * k, rh = v.h * k;
    for (int y = 0; y < rh; y++) {
        const uint32_t* src = hd + (size_t)(fh == rh ? y : (int)((int64_t)y * fh / rh)) * fw;
        uint32_t* dst = big.data() + (size_t)(v.top * k + y) * W + v.left * k;
        for (int x = 0; x < rw; x++) {
            uint32_t a = dst[x] & 0xff000000u;   // the original texel's transparency
            dst[x] = (src[fw == rw ? x : (int)((int64_t)x * fw / rw)] & 0x00ffffffu) | a;
        }
    }
    R::UploadRGBA(s->gl, W, H, big.data(), false);
    s->gl.hasAlpha = alphaFmt;
    s->gl.alpha1 = s->gl.hasAlpha && __builtin_popcount(s->pf.dwRGBAlphaBitMask) == 1;
    s->gl.keyInAlpha = keyed;
    s->gl.keyIndex = -1;
    s->gl.replaced = true;
    s->dirty = false;
    s->palVersion = pv;
    LOG_ONCE("video: HD frame %d (%dx%d) shown in a %dx%d page at %d,%d, page uploaded at %dx%d", v.frame, fw, fh, s->w,
             s->h, v.left, v.top, W, H);
    return true;
}

// Converts the surface pixels to the GPU representation (lazy, at draw time). Textures with a
// replacement in the texture pack are uploaded from that file instead, and with texture_dump on
// every texture is written to textures\dump once.
static void SurfaceUpload(Surface* s) {
    if (!R::Ready()) return;
    uint32_t pv = s->pal ? s->pal->version : 0;
    if (!s->dirty && s->gl.tex && s->palVersion == pv) return;
    EnsureMem(s);
    g_dbgTexUploads++;
    // A texture whose pixels change between uploads several times in a row (each within 2 s of
    // the last) is a video or other animated surface: not dumped or replaced. Textures written
    // many times before they are first drawn, or reloaded now and then (new race), are not.
    if (s->gl.tex && s->writes != s->uploadedWrites) {
        DWORD now = GetTickCount();
        s->changes = (s->changeTick && now - s->changeTick < 2000) ? s->changes + 1 : 1;
        s->changeTick = now ? now : 1;
    }
    s->uploadedWrites = s->writes;
    const bool dynamic = s->changes >= 3;  // video frames and the like: not dumped or replaced
    if (UploadVideoHD(s, pv)) return;
    const bool pack = !dynamic && (g_cfg.hd_textures || g_cfg.texture_dump) && s->w >= 8 && s->h >= 8;
    const bool alphaFmt = s->bpp != 8 && (s->pf.dwFlags & DDPF_ALPHAPIXELS);
    const bool keyed = s->hasSrcKey && !alphaFmt;
    s->hash = 0;
    if (pack) {
        Palette* p = TexPalette(s);
        s->hash = TexHash(s, s->bpp == 8 ? p : nullptr);
        std::vector<uint32_t> rgba;
        if (g_cfg.texture_dump) {
            SurfaceToRGBA(s, rgba);
            TexPackDump(s->hash, rgba.data(), s->w, s->h);
        }
        int rw = 0, rh = 0;
        const uint32_t* rep = g_cfg.hd_textures ? TexPackGet(s->hash, rw, rh) : nullptr;
        if (rep) {
            R::UploadRGBA(s->gl, rw, rh, rep);
            s->gl.hasAlpha = alphaFmt;
            s->gl.alpha1 = false;
            s->gl.keyInAlpha = keyed;
            s->gl.keyIndex = -1;
            s->gl.replaced = true;
            s->dirty = false;
            s->palVersion = pv;
            return;
        }
    }
    s->gl.replaced = false;
    if (s->bpp == 8) {
        if (s->dirty || !s->gl.tex || s->gl.kind != 2) R::UploadIndexed(s->gl, s->w, s->h, s->mem.data(), s->pitch);
        s->gl.keyIndex = s->hasSrcKey ? (int)(s->srcKey.dwColorSpaceLowValue & 0xff) : -1;
        s->gl.hasAlpha = false;
        s->gl.alpha1 = false;
        s->gl.keyInAlpha = false;
    } else {
        std::vector<uint32_t> rgba;
        SurfaceToRGBA(s, rgba);
        // Mipmaps and smooth filtering mix the colour of invisible texels into the edges.
        if (!dynamic && (keyed || alphaFmt) && (g_cfg.mipmaps || g_cfg.texture_filter != 2))
            TexBleedTransparent(rgba.data(), s->w, s->h);
        R::UploadRGBA(s->gl, s->w, s->h, rgba.data(), !dynamic);
        s->gl.hasAlpha = alphaFmt;
        s->gl.alpha1 = s->gl.hasAlpha && __builtin_popcount(s->pf.dwRGBAlphaBitMask) == 1;
        s->gl.keyInAlpha = keyed;
        s->gl.keyIndex = -1;
    }
    s->dirty = false;
    s->palVersion = pv;
}

// F1 menu: HD textures or texture dump switched, so every texture is uploaded again at its next use.
void DDrawInvalidateTextures() {
    for (Surface* s : s_texHandles) if (s) s->dirty = true;
    if (g_cfg.hd_textures) TexPackScan();
}

// ------------------------------------------------------------------ palette
#define PAL(p) ((Palette*)(p))
static HRESULT STD P_QueryInterface(void* This, REFIID r, void** o) {
    if (IsGuid(r, IID_IUnknown) || IsGuid(r, IID_IDirectDrawPalette)) {
        InterlockedIncrement(&PAL(This)->ref);
        *o = This;
        return S_OK;
    }
    *o = nullptr;
    return E_NOINTERFACE;
}
static ULONG STD P_AddRef(void* This) { return InterlockedIncrement(&PAL(This)->ref); }
static ULONG STD P_Release(void* This) {
    LONG r = InterlockedDecrement(&PAL(This)->ref);
    if (r == 0) delete PAL(This);
    return r < 0 ? 0 : r;
}
static HRESULT STD P_GetCaps(void*, LPDWORD c) { if (c) *c = DDPCAPS_8BIT | DDPCAPS_ALLOW256; return DD_OK; }
static HRESULT STD P_GetEntries(void* This, DWORD, DWORD start, DWORD n, LPPALETTEENTRY e) {
    if (start + n > 256 || !e) return DDERR_INVALIDPARAMS;
    memcpy(e, PAL(This)->e + start, n * sizeof(PALETTEENTRY));
    return DD_OK;
}
static HRESULT STD P_Initialize(void*, void*, DWORD, LPPALETTEENTRY) { return DDERR_ALREADYINITIALIZED; }
static HRESULT STD P_SetEntries(void* This, DWORD, DWORD start, DWORD n, LPPALETTEENTRY e) {
    if (start + n > 256 || !e) return DDERR_INVALIDPARAMS;
    memcpy(PAL(This)->e + start, e, n * sizeof(PALETTEENTRY));
    PAL(This)->version++;
    return DD_OK;
}
static Fn s_palVt[] = { V(P_QueryInterface), V(P_AddRef), V(P_Release), V(P_GetCaps), V(P_GetEntries), V(P_Initialize), V(P_SetEntries) };

// ------------------------------------------------------------------ clipper
#define CLIP(p) ((Clipper*)(p))
static HRESULT STD C_QueryInterface(void* This, REFIID r, void** o) {
    if (IsGuid(r, IID_IUnknown) || IsGuid(r, IID_IDirectDrawClipper)) { InterlockedIncrement(&CLIP(This)->ref); *o = This; return S_OK; }
    *o = nullptr;
    return E_NOINTERFACE;
}
static ULONG STD C_AddRef(void* This) { return InterlockedIncrement(&CLIP(This)->ref); }
static ULONG STD C_Release(void* This) { LONG r = InterlockedDecrement(&CLIP(This)->ref); if (r == 0) delete CLIP(This); return r < 0 ? 0 : r; }
static HRESULT STD C_GetClipList(void*, LPRECT, LPRGNDATA, LPDWORD sz) { if (sz) *sz = 0; return DDERR_NOCLIPLIST; }
static HRESULT STD C_GetHWnd(void* This, HWND* h) { if (h) *h = CLIP(This)->hwnd; return DD_OK; }
static HRESULT STD C_Initialize(void*, void*, DWORD) { return DD_OK; }
static HRESULT STD C_IsClipListChanged(void*, BOOL* b) { if (b) *b = FALSE; return DD_OK; }
static HRESULT STD C_SetClipList(void*, LPRGNDATA, DWORD) { return DD_OK; }
static HRESULT STD C_SetHWnd(void* This, DWORD, HWND h) { CLIP(This)->hwnd = h; return DD_OK; }
static Fn s_clipVt[] = { V(C_QueryInterface), V(C_AddRef), V(C_Release), V(C_GetClipList), V(C_GetHWnd), V(C_Initialize),
                         V(C_IsClipListChanged), V(C_SetClipList), V(C_SetHWnd) };

static Clipper* NewClipper() { Clipper* c = new Clipper(); c->vt = s_clipVt; c->ref = 1; return c; }

// ------------------------------------------------------------------ IDirectDraw / IDirectDraw2
static HRESULT DD_QI(DDraw* dd, REFIID r, void** o) {
    if (IsGuid(r, IID_IUnknown) || IsGuid(r, IID_IDirectDraw)) *o = &dd->vt1;
    else if (IsGuid(r, IID_IDirectDraw2)) *o = &dd->vt2;
    else if (IsGuid(r, IID_IDirect3D2)) *o = &dd->vt3d;
    else if (IsGuid(r, IID_IDirect3D)) *o = &dd->vt3d1;
    else { LogGuid("DirectDraw::QueryInterface", r); *o = nullptr; return E_NOINTERFACE; }
    InterlockedIncrement(&dd->ref);
    return S_OK;
}
static ULONG DD_Release(DDraw* dd) {
    LONG r = InterlockedDecrement(&dd->ref);
    if (r == 0) delete dd;
    return r < 0 ? 0 : r;
}

static HRESULT DD_CreateSurface(DDraw* dd, LPDDSURFACEDESC d, void** out) {
    if (!d || !out) return DDERR_INVALIDPARAMS;
    Surface* s = NewSurface(dd);
    s->caps = (d->dwFlags & DDSD_CAPS) ? d->ddsCaps : DDSCAPS{DDSCAPS_OFFSCREENPLAIN};
    DWORD caps = s->caps.dwCaps;
    if (caps & DDSCAPS_PRIMARYSURFACE) {
        s->w = dd->modeW; s->h = dd->modeH; s->bpp = dd->modeBpp;
        s->pf = s->bpp == 8 ? PF_Pal8() : PF_565();
        s->pitch = s->w * s->bpp / 8;
        if (s_primary) Log("CreateSurface: second primary surface");
        s_primary = s;
        if ((d->dwFlags & DDSD_BACKBUFFERCOUNT) && d->dwBackBufferCount > 0) {
            Surface* b = NewSurface(dd);
            *b = *s;
            b->vt = s_surfVt; b->vtTex2 = s_tex2Vt; b->vtTex1 = s_tex1Vt;
            b->ref = 0; b->back = nullptr; b->zbuf = nullptr; b->pal = nullptr; b->clip = nullptr;
            b->caps.dwCaps = (caps & ~(DDSCAPS_PRIMARYSURFACE | DDSCAPS_FRONTBUFFER)) | DDSCAPS_BACKBUFFER;
            b->owner = s;
            s->back = b;
            s->caps.dwCaps |= DDSCAPS_FRONTBUFFER;
        }
        // The game window is ready now: switch it to the configured mode and start GL.
        R::SetupWindow(dd->hwnd);
        if (!R::Init(dd->hwnd)) Log("renderer init failed");
    } else if (caps & DDSCAPS_ZBUFFER) {
        s->w = d->dwWidth; s->h = d->dwHeight;
        s->bpp = (d->dwFlags & DDSD_ZBUFFERBITDEPTH) ? d->dwZBufferBitDepth : 16;
        if (d->dwFlags & DDSD_PIXELFORMAT) {
            if (d->ddpfPixelFormat.dwFlags & DDPF_ZBUFFER) s->bpp = d->ddpfPixelFormat.dwZBufferBitDepth;
        }
        s->pf = DDPIXELFORMAT{}; s->pf.dwSize = sizeof(DDPIXELFORMAT);
        s->pf.dwFlags = DDPF_ZBUFFER; s->pf.dwZBufferBitDepth = s->bpp;
        s->pitch = s->w * ((s->bpp + 7) / 8);
    } else {
        s->w = (d->dwFlags & DDSD_WIDTH) ? d->dwWidth : dd->modeW;
        s->h = (d->dwFlags & DDSD_HEIGHT) ? d->dwHeight : dd->modeH;
        if (d->dwFlags & DDSD_PIXELFORMAT) s->pf = d->ddpfPixelFormat;
        else s->pf = dd->modeBpp == 8 ? PF_Pal8() : PF_565();
        s->bpp = s->pf.dwRGBBitCount ? s->pf.dwRGBBitCount : 16;
        s->pitch = ((s->w * s->bpp / 8) + 3) & ~3;
    }
    if (d->dwFlags & DDSD_CKSRCBLT) { s->hasSrcKey = true; s->srcKey = d->ddckCKSrcBlt; }
    if (s->w <= 0 || s->h <= 0) { Log("CreateSurface: bad size %dx%d caps %08lx", s->w, s->h, caps); delete s; return DDERR_INVALIDPARAMS; }
    EnsureMem(s);
    if (s->back) EnsureMem(s->back);
    InterlockedIncrement(&dd->ref);
    *out = &s->vt;
    Log("CreateSurface %dx%d %dbpp caps=%08lx%s", s->w, s->h, s->bpp, caps, s->back ? " (+back buffer)" : "");
    return DD_OK;
}

static HRESULT DD_CreatePalette(DDraw*, DWORD, LPPALETTEENTRY e, void** out) {
    Palette* p = new Palette();
    p->vt = s_palVt;
    p->ref = 1;
    if (e) memcpy(p->e, e, sizeof(p->e));
    p->version = 1;
    *out = p;
    return DD_OK;
}

static HRESULT DD_EnumDisplayModes(DDraw*, DWORD, LPDDSURFACEDESC, LPVOID ctx, LPDDENUMMODESCALLBACK cb) {
    if (!cb) return DDERR_INVALIDPARAMS;
    struct { int w, h, bpp; } modes[] = { {320, 240, 8}, {640, 480, 8}, {640, 480, 16}, {320, 240, 16} };
    for (auto& m : modes) {
        DDSURFACEDESC d = {};
        d.dwSize = sizeof(d);
        d.dwFlags = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT | DDSD_REFRESHRATE;
        d.dwWidth = m.w; d.dwHeight = m.h; d.lPitch = m.w * m.bpp / 8; d.dwRefreshRate = 60;
        d.ddpfPixelFormat = m.bpp == 8 ? PF_Pal8() : PF_565();
        if (cb(&d, ctx) == DDENUMRET_CANCEL) break;
    }
    return DD_OK;
}

static void FillDDCaps(LPDDCAPS c) {
    if (!c) return;
    DWORD size = c->dwSize ? c->dwSize : sizeof(DDCAPS);
    DDCAPS caps = {};
    caps.dwSize = size;
    caps.dwCaps = DDCAPS_3D | DDCAPS_BLT | DDCAPS_BLTCOLORFILL | DDCAPS_BLTDEPTHFILL | DDCAPS_BLTSTRETCH |
                  DDCAPS_COLORKEY | DDCAPS_PALETTE | DDCAPS_CANBLTSYSMEM;
    caps.dwCaps2 = DDCAPS2_WIDESURFACES;
    caps.dwCKeyCaps = DDCKEYCAPS_SRCBLT;
    caps.dwPalCaps = DDPCAPS_8BIT | DDPCAPS_ALLOW256 | DDPCAPS_PRIMARYSURFACE;
    caps.dwVidMemTotal = 64 << 20;
    caps.dwVidMemFree = 60 << 20;
    caps.ddsCaps.dwCaps = DDSCAPS_3DDEVICE | DDSCAPS_BACKBUFFER | DDSCAPS_COMPLEX | DDSCAPS_FLIP |
                          DDSCAPS_FRONTBUFFER | DDSCAPS_OFFSCREENPLAIN | DDSCAPS_PALETTE | DDSCAPS_PRIMARYSURFACE |
                          DDSCAPS_SYSTEMMEMORY | DDSCAPS_TEXTURE | DDSCAPS_VIDEOMEMORY | DDSCAPS_ZBUFFER;
    caps.dwZBufferBitDepths = DDBD_16 | DDBD_24 | DDBD_32;
    memcpy(c, &caps, size < sizeof(DDCAPS) ? size : sizeof(DDCAPS));
}

static HRESULT DD_SetCooperativeLevel(DDraw* dd, HWND h, DWORD flags) {
    if (h) dd->hwnd = h;
    dd->coop = flags;
    Log("SetCooperativeLevel(%p, %08lx)", (void*)h, flags);
    return DD_OK;
}
static HRESULT DD_SetDisplayMode(DDraw* dd, DWORD w, DWORD h, DWORD bpp) {
    Log("SetDisplayMode(%lu, %lu, %lu) -> emulated", w, h, bpp);
    dd->modeW = (int)w; dd->modeH = (int)h; dd->modeBpp = (int)bpp;
    return DD_OK;
}

// IDirectDraw (v1)
#define DD1(p) DD_FROM(p, vt1)
static HRESULT STD D1_QueryInterface(void* T, REFIID r, void** o) { return DD_QI(DD1(T), r, o); }
static ULONG STD D1_AddRef(void* T) { return InterlockedIncrement(&DD1(T)->ref); }
static ULONG STD D1_Release(void* T) { return DD_Release(DD1(T)); }
static HRESULT STD D1_Compact(void*) { return DD_OK; }
static HRESULT STD D1_CreateClipper(void*, DWORD, void** o, IUnknown*) { *o = NewClipper(); return DD_OK; }
static HRESULT STD D1_CreatePalette(void* T, DWORD f, LPPALETTEENTRY e, void** o, IUnknown*) { return DD_CreatePalette(DD1(T), f, e, o); }
static HRESULT STD D1_CreateSurface(void* T, LPDDSURFACEDESC d, void** o, IUnknown*) { return DD_CreateSurface(DD1(T), d, o); }
static HRESULT STD D1_DuplicateSurface(void*, void*, void**) { return DDERR_UNSUPPORTED; }
static HRESULT STD D1_EnumDisplayModes(void* T, DWORD f, LPDDSURFACEDESC d, LPVOID c, LPDDENUMMODESCALLBACK cb) { return DD_EnumDisplayModes(DD1(T), f, d, c, cb); }
static HRESULT STD D1_EnumSurfaces(void*, DWORD, LPDDSURFACEDESC, LPVOID, LPDDENUMSURFACESCALLBACK) { return DD_OK; }
static HRESULT STD D1_FlipToGDISurface(void*) { return DD_OK; }
static HRESULT STD D1_GetCaps(void*, LPDDCAPS a, LPDDCAPS b) { FillDDCaps(a); FillDDCaps(b); return DD_OK; }
static HRESULT STD D1_GetDisplayMode(void* T, LPDDSURFACEDESC d) {
    DDraw* dd = DD1(T);
    if (!d) return DDERR_INVALIDPARAMS;
    DWORD size = d->dwSize ? d->dwSize : sizeof(DDSURFACEDESC);
    memset(d, 0, size);
    d->dwSize = size;
    d->dwFlags = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT | DDSD_REFRESHRATE;
    d->dwWidth = dd->modeW; d->dwHeight = dd->modeH; d->lPitch = dd->modeW * dd->modeBpp / 8; d->dwRefreshRate = 60;
    d->ddpfPixelFormat = dd->modeBpp == 8 ? PF_Pal8() : PF_565();
    return DD_OK;
}
static HRESULT STD D1_GetFourCCCodes(void*, LPDWORD n, LPDWORD) { if (n) *n = 0; return DD_OK; }
static HRESULT STD D1_GetGDISurface(void*, void** o) { *o = nullptr; return DDERR_NOTFOUND; }
static HRESULT STD D1_GetMonitorFrequency(void*, LPDWORD f) { if (f) *f = 60; return DD_OK; }
static HRESULT STD D1_GetScanLine(void*, LPDWORD l) { if (l) *l = 0; return DD_OK; }
static HRESULT STD D1_GetVerticalBlankStatus(void*, LPBOOL b) { if (b) *b = TRUE; return DD_OK; }
static HRESULT STD D1_Initialize(void*, GUID*) { return DDERR_ALREADYINITIALIZED; }
static HRESULT STD D1_RestoreDisplayMode(void*) { return DD_OK; }
static HRESULT STD D1_SetCooperativeLevel(void* T, HWND h, DWORD f) { return DD_SetCooperativeLevel(DD1(T), h, f); }
static HRESULT STD D1_SetDisplayMode(void* T, DWORD w, DWORD h, DWORD b) { return DD_SetDisplayMode(DD1(T), w, h, b); }
static HRESULT STD D1_WaitForVerticalBlank(void*, DWORD, HANDLE) { return DD_OK; }
static Fn s_dd1Vt[] = {
    V(D1_QueryInterface), V(D1_AddRef), V(D1_Release), V(D1_Compact), V(D1_CreateClipper), V(D1_CreatePalette),
    V(D1_CreateSurface), V(D1_DuplicateSurface), V(D1_EnumDisplayModes), V(D1_EnumSurfaces), V(D1_FlipToGDISurface),
    V(D1_GetCaps), V(D1_GetDisplayMode), V(D1_GetFourCCCodes), V(D1_GetGDISurface), V(D1_GetMonitorFrequency),
    V(D1_GetScanLine), V(D1_GetVerticalBlankStatus), V(D1_Initialize), V(D1_RestoreDisplayMode),
    V(D1_SetCooperativeLevel), V(D1_SetDisplayMode), V(D1_WaitForVerticalBlank),
};

// IDirectDraw2: same slots, SetDisplayMode takes refresh+flags, plus GetAvailableVidMem.
#define DD2(p) DD_FROM(p, vt2)
static HRESULT STD D2_QueryInterface(void* T, REFIID r, void** o) { return DD_QI(DD2(T), r, o); }
static ULONG STD D2_AddRef(void* T) { return InterlockedIncrement(&DD2(T)->ref); }
static ULONG STD D2_Release(void* T) { return DD_Release(DD2(T)); }
static HRESULT STD D2_CreatePalette(void* T, DWORD f, LPPALETTEENTRY e, void** o, IUnknown*) { return DD_CreatePalette(DD2(T), f, e, o); }
static HRESULT STD D2_CreateSurface(void* T, LPDDSURFACEDESC d, void** o, IUnknown*) { return DD_CreateSurface(DD2(T), d, o); }
static HRESULT STD D2_EnumDisplayModes(void* T, DWORD f, LPDDSURFACEDESC d, LPVOID c, LPDDENUMMODESCALLBACK cb) { return DD_EnumDisplayModes(DD2(T), f, d, c, cb); }
static HRESULT STD D2_GetDisplayMode(void* T, LPDDSURFACEDESC d) { return D1_GetDisplayMode(&DD2(T)->vt1, d); }
static HRESULT STD D2_SetCooperativeLevel(void* T, HWND h, DWORD f) { return DD_SetCooperativeLevel(DD2(T), h, f); }
static HRESULT STD D2_SetDisplayMode(void* T, DWORD w, DWORD h, DWORD b, DWORD, DWORD) { return DD_SetDisplayMode(DD2(T), w, h, b); }
static HRESULT STD D2_GetAvailableVidMem(void*, LPDDSCAPS, LPDWORD total, LPDWORD freev) {
    if (total) *total = 64 << 20;
    if (freev) *freev = 60 << 20;
    return DD_OK;
}
static Fn s_dd2Vt[] = {
    V(D2_QueryInterface), V(D2_AddRef), V(D2_Release), V(D1_Compact), V(D1_CreateClipper), V(D2_CreatePalette),
    V(D2_CreateSurface), V(D1_DuplicateSurface), V(D2_EnumDisplayModes), V(D1_EnumSurfaces), V(D1_FlipToGDISurface),
    V(D1_GetCaps), V(D2_GetDisplayMode), V(D1_GetFourCCCodes), V(D1_GetGDISurface), V(D1_GetMonitorFrequency),
    V(D1_GetScanLine), V(D1_GetVerticalBlankStatus), V(D1_Initialize), V(D1_RestoreDisplayMode),
    V(D2_SetCooperativeLevel), V(D2_SetDisplayMode), V(D1_WaitForVerticalBlank), V(D2_GetAvailableVidMem),
};

// ------------------------------------------------------------------ material / light / viewport
#define MAT(p) ((Material*)(p))
static HRESULT STD M_QueryInterface(void* T, REFIID r, void** o) {
    if (IsGuid(r, IID_IUnknown) || IsGuid(r, IID_IDirect3DMaterial2) || IsGuid(r, IID_IDirect3DMaterial)) {
        InterlockedIncrement(&MAT(T)->ref); *o = T; return S_OK;
    }
    *o = nullptr; return E_NOINTERFACE;
}
static ULONG STD M_AddRef(void* T) { return InterlockedIncrement(&MAT(T)->ref); }
static ULONG STD M_Release(void* T) {
    Material* m = MAT(T);
    LONG r = InterlockedDecrement(&m->ref);
    if (r == 0) { if (m->handle < s_matHandles.size()) s_matHandles[m->handle] = nullptr; delete m; }
    return r < 0 ? 0 : r;
}
static HRESULT STD M_SetMaterial(void* T, LPD3DMATERIAL m) { if (m) MAT(T)->m = *m; return D3D_OK; }
static HRESULT STD M_GetMaterial(void* T, LPD3DMATERIAL m) {
    if (!m) return DDERR_INVALIDPARAMS;
    DWORD sz = m->dwSize ? m->dwSize : sizeof(D3DMATERIAL);
    *m = MAT(T)->m;
    m->dwSize = sz;
    return D3D_OK;
}
static HRESULT STD M_GetHandle(void* T, void*, D3DMATERIALHANDLE* h) {
    Material* m = MAT(T);
    if (!m->handle) { m->handle = (D3DMATERIALHANDLE)s_matHandles.size(); s_matHandles.push_back(m); }
    if (h) *h = m->handle;
    return D3D_OK;
}
static Fn s_matVt[] = { V(M_QueryInterface), V(M_AddRef), V(M_Release), V(M_SetMaterial), V(M_GetMaterial), V(M_GetHandle) };

#define LGT(p) ((Light*)(p))
static HRESULT STD L_QueryInterface(void* T, REFIID, void** o) { InterlockedIncrement(&LGT(T)->ref); *o = T; return S_OK; }
static ULONG STD L_AddRef(void* T) { return InterlockedIncrement(&LGT(T)->ref); }
static ULONG STD L_Release(void* T) { LONG r = InterlockedDecrement(&LGT(T)->ref); if (r == 0) delete LGT(T); return r < 0 ? 0 : r; }
static HRESULT STD L_Initialize(void*, void*) { return D3D_OK; }
static HRESULT STD L_SetLight(void* T, LPD3DLIGHT l) { if (l) LGT(T)->l = *l; return D3D_OK; }
static HRESULT STD L_GetLight(void* T, LPD3DLIGHT l) { if (l) *l = LGT(T)->l; return D3D_OK; }
static Fn s_lightVt[] = { V(L_QueryInterface), V(L_AddRef), V(L_Release), V(L_Initialize), V(L_SetLight), V(L_GetLight) };

#define VP(p) ((Viewport*)(p))
static HRESULT STD VP_QueryInterface(void* T, REFIID r, void** o) {
    if (IsGuid(r, IID_IUnknown) || IsGuid(r, IID_IDirect3DViewport2) || IsGuid(r, IID_IDirect3DViewport)) {
        InterlockedIncrement(&VP(T)->ref); *o = T; return S_OK;
    }
    *o = nullptr; return E_NOINTERFACE;
}
static ULONG STD VP_AddRef(void* T) { return InterlockedIncrement(&VP(T)->ref); }
static ULONG STD VP_Release(void* T) { LONG r = InterlockedDecrement(&VP(T)->ref); if (r == 0) delete VP(T); return r < 0 ? 0 : r; }
static HRESULT STD VP_Initialize(void*, void*) { return DDERR_ALREADYINITIALIZED; }
static HRESULT STD VP_GetViewport(void* T, LPD3DVIEWPORT v) {
    if (!v) return DDERR_INVALIDPARAMS;
    D3DVIEWPORT2& s = VP(T)->vp;
    v->dwX = s.dwX; v->dwY = s.dwY; v->dwWidth = s.dwWidth; v->dwHeight = s.dwHeight;
    v->dvScaleX = s.dwWidth / 2.0f; v->dvScaleY = s.dwHeight / 2.0f;
    v->dvMaxX = 1; v->dvMaxY = 1; v->dvMinZ = s.dvMinZ; v->dvMaxZ = s.dvMaxZ;
    return D3D_OK;
}
static HRESULT STD VP_SetViewport(void* T, LPD3DVIEWPORT v) {
    if (!v) return DDERR_INVALIDPARAMS;
    D3DVIEWPORT2& s = VP(T)->vp;
    s.dwX = v->dwX; s.dwY = v->dwY; s.dwWidth = v->dwWidth; s.dwHeight = v->dwHeight;
    s.dvMinZ = v->dvMinZ; s.dvMaxZ = v->dvMaxZ;
    return D3D_OK;
}
static HRESULT STD VP_TransformVertices(void*, DWORD, LPD3DTRANSFORMDATA, DWORD, LPDWORD) { LOG_ONCE("TransformVertices unsupported"); return DDERR_UNSUPPORTED; }
static HRESULT STD VP_LightElements(void*, DWORD, LPD3DLIGHTDATA) { return DDERR_UNSUPPORTED; }
static HRESULT STD VP_SetBackground(void* T, D3DMATERIALHANDLE h) { VP(T)->bg = h; return D3D_OK; }
static HRESULT STD VP_GetBackground(void* T, LPD3DMATERIALHANDLE h, LPBOOL valid) { if (h) *h = VP(T)->bg; if (valid) *valid = VP(T)->bg != 0; return D3D_OK; }
static HRESULT STD VP_SetBackgroundDepth(void* T, void* s) { VP(T)->bgDepth = SURF(s); return D3D_OK; }
static HRESULT STD VP_GetBackgroundDepth(void* T, void** s, LPBOOL valid) {
    Viewport* v = VP(T);
    if (s) *s = v->bgDepth ? &v->bgDepth->vt : nullptr;
    if (valid) *valid = v->bgDepth != nullptr;
    return D3D_OK;
}
static HRESULT STD VP_Clear(void* T, DWORD n, LPD3DRECT rects, DWORD flags) {
    Viewport* v = VP(T);
    uint32_t argb = 0;
    if (v->bg && v->bg < s_matHandles.size() && s_matHandles[v->bg]) {
        const D3DCOLORVALUE& c = s_matHandles[v->bg]->m.diffuse;
        auto cl = [](float f) { int i = (int)(f * 255.0f + 0.5f); return i < 0 ? 0 : i > 255 ? 255 : i; };
        argb = (cl(c.r) << 16) | (cl(c.g) << 8) | cl(c.b);
    }
    std::vector<RECT> rc(n);
    for (DWORD i = 0; i < n; i++) rc[i] = RECT{ rects[i].x1, rects[i].y1, rects[i].x2, rects[i].y2 };
    R::Clear((flags & D3DCLEAR_TARGET) != 0, argb, (flags & D3DCLEAR_ZBUFFER) != 0, 1.0f, n ? rc.data() : nullptr, n);
    return D3D_OK;
}
static HRESULT STD VP_AddLight(void*, void*) { return D3D_OK; }
static HRESULT STD VP_DeleteLight(void*, void*) { return D3D_OK; }
static HRESULT STD VP_NextLight(void*, void*, void** o, DWORD) { if (o) *o = nullptr; return DDERR_INVALIDPARAMS; }
static HRESULT STD VP_GetViewport2(void* T, LPD3DVIEWPORT2 v) { if (!v) return DDERR_INVALIDPARAMS; *v = VP(T)->vp; return D3D_OK; }
static HRESULT STD VP_SetViewport2(void* T, LPD3DVIEWPORT2 v) { if (!v) return DDERR_INVALIDPARAMS; VP(T)->vp = *v; return D3D_OK; }
static Fn s_vpVt[] = {
    V(VP_QueryInterface), V(VP_AddRef), V(VP_Release), V(VP_Initialize), V(VP_GetViewport), V(VP_SetViewport),
    V(VP_TransformVertices), V(VP_LightElements), V(VP_SetBackground), V(VP_GetBackground), V(VP_SetBackgroundDepth),
    V(VP_GetBackgroundDepth), V(VP_Clear), V(VP_AddLight), V(VP_DeleteLight), V(VP_NextLight), V(VP_GetViewport2),
    V(VP_SetViewport2),
};

// ------------------------------------------------------------------ IDirect3DDevice2
#define DEV(p) ((Device*)(p))
static void FillDeviceDesc(D3DDEVICEDESC* d, bool hal) {
    memset(d, 0, sizeof(*d));
    d->dwSize = sizeof(*d);
    d->dwFlags = D3DDD_COLORMODEL | D3DDD_DEVCAPS | D3DDD_TRANSFORMCAPS | D3DDD_LIGHTINGCAPS | D3DDD_BCLIPPING |
                 D3DDD_LINECAPS | D3DDD_TRICAPS | D3DDD_DEVICERENDERBITDEPTH | D3DDD_DEVICEZBUFFERBITDEPTH |
                 D3DDD_MAXBUFFERSIZE | D3DDD_MAXVERTEXCOUNT;
    if (!hal) return;
    d->dcmColorModel = D3DCOLOR_RGB;
    d->dwDevCaps = D3DDEVCAPS_FLOATTLVERTEX | D3DDEVCAPS_EXECUTESYSTEMMEMORY | D3DDEVCAPS_TLVERTEXSYSTEMMEMORY |
                   D3DDEVCAPS_TEXTURESYSTEMMEMORY | D3DDEVCAPS_TEXTUREVIDEOMEMORY | D3DDEVCAPS_DRAWPRIMTLVERTEX |
                   D3DDEVCAPS_CANRENDERAFTERFLIP;
    d->dtcTransformCaps.dwSize = sizeof(D3DTRANSFORMCAPS);
    d->bClipping = TRUE;
    d->dlcLightingCaps.dwSize = sizeof(D3DLIGHTINGCAPS);
    D3DPRIMCAPS pc = {};
    pc.dwSize = sizeof(pc);
    pc.dwMiscCaps = D3DPMISCCAPS_CULLNONE | D3DPMISCCAPS_CULLCW | D3DPMISCCAPS_CULLCCW | D3DPMISCCAPS_MASKZ;
    pc.dwRasterCaps = D3DPRASTERCAPS_DITHER | D3DPRASTERCAPS_SUBPIXEL | D3DPRASTERCAPS_ZTEST | D3DPRASTERCAPS_FOGVERTEX;
    pc.dwZCmpCaps = 0xff;
    pc.dwSrcBlendCaps = 0x1fff;
    pc.dwDestBlendCaps = 0x1fff;
    pc.dwAlphaCmpCaps = 0xff;
    pc.dwShadeCaps = D3DPSHADECAPS_COLORGOURAUDRGB | D3DPSHADECAPS_SPECULARGOURAUDRGB | D3DPSHADECAPS_ALPHAGOURAUDBLEND |
                     D3DPSHADECAPS_ALPHAFLATBLEND | D3DPSHADECAPS_FOGGOURAUD;
    pc.dwTextureCaps = D3DPTEXTURECAPS_PERSPECTIVE | D3DPTEXTURECAPS_POW2 | D3DPTEXTURECAPS_ALPHA |
                       D3DPTEXTURECAPS_TRANSPARENCY;
    pc.dwTextureFilterCaps = D3DPTFILTERCAPS_NEAREST | D3DPTFILTERCAPS_LINEAR;
    pc.dwTextureBlendCaps = D3DPTBLENDCAPS_MODULATE | D3DPTBLENDCAPS_MODULATEALPHA | D3DPTBLENDCAPS_DECAL |
                            D3DPTBLENDCAPS_DECALALPHA | D3DPTBLENDCAPS_COPY;
    pc.dwTextureAddressCaps = D3DPTADDRESSCAPS_WRAP | D3DPTADDRESSCAPS_CLAMP;
    d->dpcLineCaps = pc;
    d->dpcTriCaps = pc;
    d->dwDeviceRenderBitDepth = DDBD_16 | DDBD_32;
    d->dwDeviceZBufferBitDepth = DDBD_16;
    d->dwMaxBufferSize = 0;
    d->dwMaxVertexCount = 65535;
    d->dwMinTextureWidth = 1; d->dwMinTextureHeight = 1;
    d->dwMaxTextureWidth = 2048; d->dwMaxTextureHeight = 2048;
}

static HRESULT STD DV_QueryInterface(void* T, REFIID r, void** o) {
    if (IsGuid(r, IID_IUnknown) || IsGuid(r, IID_IDirect3DDevice2)) { InterlockedIncrement(&DEV(T)->ref); *o = T; return S_OK; }
    LogGuid("Device::QueryInterface", r);
    *o = nullptr;
    return E_NOINTERFACE;
}
static ULONG STD DV_AddRef(void* T) { return InterlockedIncrement(&DEV(T)->ref); }
static ULONG STD DV_Release(void* T) {
    Device* d = DEV(T);
    LONG r = InterlockedDecrement(&d->ref);
    if (r == 0) { if (s_device == d) s_device = nullptr; delete d; }
    return r < 0 ? 0 : r;
}
static HRESULT STD DV_GetCaps(void*, LPD3DDEVICEDESC hal, LPD3DDEVICEDESC hel) {
    if (hal) { DWORD sz = hal->dwSize; D3DDEVICEDESC d; FillDeviceDesc(&d, true); memcpy(hal, &d, sz && sz < sizeof(d) ? sz : sizeof(d)); if (sz) hal->dwSize = sz; }
    if (hel) { DWORD sz = hel->dwSize; D3DDEVICEDESC d; FillDeviceDesc(&d, false); memcpy(hel, &d, sz && sz < sizeof(d) ? sz : sizeof(d)); if (sz) hel->dwSize = sz; }
    return D3D_OK;
}
static HRESULT STD DV_SwapTextureHandles(void*, void*, void*) { return D3D_OK; }
static HRESULT STD DV_GetStats(void*, LPD3DSTATS s) { if (s) { DWORD sz = s->dwSize; memset(s, 0, sz); s->dwSize = sz; } return D3D_OK; }
static HRESULT STD DV_AddViewport(void* T, void* v) { DEV(T)->vps.push_back(VP(v)); InterlockedIncrement(&VP(v)->ref); return D3D_OK; }
static HRESULT STD DV_DeleteViewport(void* T, void* v) {
    Device* d = DEV(T);
    for (size_t i = 0; i < d->vps.size(); i++)
        if (d->vps[i] == VP(v)) { d->vps.erase(d->vps.begin() + i); VP_Release(v); break; }
    if (d->cur == VP(v)) d->cur = nullptr;
    return D3D_OK;
}
static HRESULT STD DV_NextViewport(void*, void*, void** o, DWORD) { if (o) *o = nullptr; return DDERR_INVALIDPARAMS; }
static HRESULT STD DV_EnumTextureFormats(void*, LPD3DENUMTEXTUREFORMATSCALLBACK cb, LPVOID ctx) {
    if (!cb) return DDERR_INVALIDPARAMS;
    std::vector<DDPIXELFORMAT> fmts;
    if (g_cfg.texture_format == "pal8") fmts.push_back(PF_Pal8());
    fmts.push_back(PF_1555());
    fmts.push_back(PF_4444());
    fmts.push_back(PF_565());
    for (auto& pf : fmts) {
        DDSURFACEDESC d = {};
        d.dwSize = sizeof(d);
        d.dwFlags = DDSD_CAPS | DDSD_PIXELFORMAT;
        d.ddsCaps.dwCaps = DDSCAPS_TEXTURE;
        d.ddpfPixelFormat = pf;
        if (cb(&d, ctx) == DDENUMRET_CANCEL) break;
    }
    return D3D_OK;
}
static HRESULT STD DV_BeginScene(void*) { return D3D_OK; }
static HRESULT STD DV_EndScene(void*) { R::Flush(); return D3D_OK; }
static HRESULT STD DV_GetDirect3D(void* T, void** o) { DDraw* dd = DEV(T)->dd; InterlockedIncrement(&dd->ref); *o = &dd->vt3d; return D3D_OK; }
static HRESULT STD DV_SetCurrentViewport(void* T, void* v) { DEV(T)->cur = VP(v); return D3D_OK; }
static HRESULT STD DV_GetCurrentViewport(void* T, void** o) {
    Device* d = DEV(T);
    if (!d->cur) { *o = nullptr; return D3DERR_NOCURRENTVIEWPORT; }
    InterlockedIncrement(&d->cur->ref);
    *o = d->cur;
    return D3D_OK;
}
static HRESULT STD DV_SetRenderTarget(void* T, void* s, DWORD) { DEV(T)->target = SURF(s); return D3D_OK; }
static HRESULT STD DV_GetRenderTarget(void* T, void** o) {
    Device* d = DEV(T);
    if (!d->target) { *o = nullptr; return DDERR_INVALIDPARAMS; }
    InterlockedIncrement(&d->target->ref);
    *o = &d->target->vt;
    return D3D_OK;
}

// Keeps the GL texture for the current D3D texture handle in sync (contents + palette).
static void SyncTexture() {
    DWORD h = R::GetRenderState(D3DRENDERSTATE_TEXTUREHANDLE);
    Surface* s = (h && h < s_texHandles.size()) ? s_texHandles[h] : nullptr;
    if (!s) { R::BindTexture(nullptr, 0, nullptr); return; }
    SurfaceUpload(s);
    unsigned pal = 0;
    if (s->bpp == 8) {
        Palette* p = s->pal ? s->pal : (s_primary ? s_primary->pal : nullptr);
        if (p) pal = R::PaletteTexture(p->e, p->gltex, p->uploaded, p->version);
    }
    R::BindTexture(&s->gl, pal, s);
}

static HRESULT STD DV_Begin(void* T, D3DPRIMITIVETYPE p, D3DVERTEXTYPE vt, DWORD) {
    Device* d = DEV(T);
    if (vt != D3DVT_TLVERTEX) LOG_ONCE("Begin with vertex type %d unsupported", vt);
    d->bPrim = p;
    d->bVerts.clear();
    return D3D_OK;
}
static HRESULT STD DV_BeginIndexed(void*, D3DPRIMITIVETYPE, D3DVERTEXTYPE, LPVOID, DWORD, DWORD) { LOG_ONCE("BeginIndexed unsupported"); return DDERR_UNSUPPORTED; }
static HRESULT STD DV_Vertex(void* T, LPVOID v) { if (v) DEV(T)->bVerts.push_back(*(D3DTLVERTEX*)v); return D3D_OK; }
static HRESULT STD DV_Index(void*, WORD) { return DDERR_UNSUPPORTED; }
static HRESULT STD DV_End(void* T, DWORD) {
    Device* d = DEV(T);
    SyncTexture();
    R::DrawPrimitive(d->bPrim, (const TLVertex*)d->bVerts.data(), (DWORD)d->bVerts.size());
    d->bVerts.clear();
    return D3D_OK;
}
static HRESULT STD DV_GetRenderState(void*, D3DRENDERSTATETYPE s, LPDWORD v) { if (v) *v = R::GetRenderState(s); return D3D_OK; }
static HRESULT STD DV_SetRenderState(void*, D3DRENDERSTATETYPE s, DWORD v) { R::SetRenderState(s, v); return D3D_OK; }
static HRESULT STD DV_GetLightState(void* T, D3DLIGHTSTATETYPE s, LPDWORD v) { if (v) *v = (s < 16) ? DEV(T)->lightState[s] : 0; return D3D_OK; }
static HRESULT STD DV_SetLightState(void* T, D3DLIGHTSTATETYPE s, DWORD v) { if (s < 16) DEV(T)->lightState[s] = v; return D3D_OK; }
static HRESULT STD DV_SetTransform(void* T, D3DTRANSFORMSTATETYPE s, LPD3DMATRIX m) { if (m && s >= 1 && s <= 3) DEV(T)->xf[s] = *m; return D3D_OK; }
static HRESULT STD DV_GetTransform(void* T, D3DTRANSFORMSTATETYPE s, LPD3DMATRIX m) { if (m && s >= 1 && s <= 3) *m = DEV(T)->xf[s]; return D3D_OK; }
static HRESULT STD DV_MultiplyTransform(void*, D3DTRANSFORMSTATETYPE, LPD3DMATRIX) { return D3D_OK; }
static HRESULT STD DV_DrawPrimitive(void*, D3DPRIMITIVETYPE p, D3DVERTEXTYPE vt, LPVOID v, DWORD n, DWORD) {
    if (vt != D3DVT_TLVERTEX) { LOG_ONCE("DrawPrimitive vertex type %d unsupported", vt); return D3D_OK; }
    SyncTexture();
    TLVertex sub[4];
    R::DrawPrimitive(p, PatchesSubpixel(v, n, sub), n);
    return D3D_OK;
}
static HRESULT STD DV_DrawIndexedPrimitive(void*, D3DPRIMITIVETYPE p, D3DVERTEXTYPE vt, LPVOID v, DWORD, LPWORD idx, DWORD n, DWORD) {
    if (vt != D3DVT_TLVERTEX) { LOG_ONCE("DrawIndexedPrimitive vertex type %d unsupported", vt); return D3D_OK; }
    SyncTexture();
    R::DrawIndexed(p, (const TLVertex*)v, idx, n);
    return D3D_OK;
}
static HRESULT STD DV_SetClipStatus(void*, LPD3DCLIPSTATUS) { return D3D_OK; }
static HRESULT STD DV_GetClipStatus(void*, LPD3DCLIPSTATUS s) { if (s) memset(s, 0, sizeof(*s)); return D3D_OK; }
static Fn s_devVt[] = {
    V(DV_QueryInterface), V(DV_AddRef), V(DV_Release), V(DV_GetCaps), V(DV_SwapTextureHandles), V(DV_GetStats),
    V(DV_AddViewport), V(DV_DeleteViewport), V(DV_NextViewport), V(DV_EnumTextureFormats), V(DV_BeginScene),
    V(DV_EndScene), V(DV_GetDirect3D), V(DV_SetCurrentViewport), V(DV_GetCurrentViewport), V(DV_SetRenderTarget),
    V(DV_GetRenderTarget), V(DV_Begin), V(DV_BeginIndexed), V(DV_Vertex), V(DV_Index), V(DV_End),
    V(DV_GetRenderState), V(DV_SetRenderState), V(DV_GetLightState), V(DV_SetLightState), V(DV_SetTransform),
    V(DV_GetTransform), V(DV_MultiplyTransform), V(DV_DrawPrimitive), V(DV_DrawIndexedPrimitive),
    V(DV_SetClipStatus), V(DV_GetClipStatus),
};

// ------------------------------------------------------------------ IDirect3D2 (inside DDraw)
#define D3(p) DD_FROM(p, vt3d)
static HRESULT STD I3_QueryInterface(void* T, REFIID r, void** o) { return DD_QI(D3(T), r, o); }
static ULONG STD I3_AddRef(void* T) { return InterlockedIncrement(&D3(T)->ref); }
static ULONG STD I3_Release(void* T) { return DD_Release(D3(T)); }
static HRESULT STD I3_EnumDevices(void*, LPD3DENUMDEVICESCALLBACK cb, LPVOID ctx) {
    if (!cb) return DDERR_INVALIDPARAMS;
    D3DDEVICEDESC hal, hel;
    FillDeviceDesc(&hal, true);
    FillDeviceDesc(&hel, false);
    GUID g = IID_IDirect3DHALDevice;
    char desc[] = "MMV3 OpenGL Hardware acceleration through Direct3D HAL";
    char name[] = "Direct3D HAL";
    cb(&g, desc, name, &hal, &hel, ctx);
    return D3D_OK;
}
static HRESULT STD I3_CreateLight(void*, void** o, IUnknown*) {
    Light* l = new Light(); l->vt = s_lightVt; l->ref = 1; *o = l; return D3D_OK;
}
static HRESULT STD I3_CreateMaterial(void*, void** o, IUnknown*) {
    Material* m = new Material(); m->vt = s_matVt; m->ref = 1; m->m.dwSize = sizeof(D3DMATERIAL); *o = m; return D3D_OK;
}
static HRESULT STD I3_CreateViewport(void*, void** o, IUnknown*) {
    Viewport* v = new Viewport(); v->vt = s_vpVt; v->ref = 1; v->vp.dwSize = sizeof(D3DVIEWPORT2);
    v->vp.dwWidth = 640; v->vp.dwHeight = 480; v->vp.dvMaxZ = 1.0f;
    *o = v; return D3D_OK;
}
static HRESULT STD I3_FindDevice(void*, LPD3DFINDDEVICESEARCH, LPD3DFINDDEVICERESULT r) {
    if (r) { DWORD sz = r->dwSize; memset(r, 0, sz); r->dwSize = sz; r->guid = IID_IDirect3DHALDevice; FillDeviceDesc(&r->ddHwDesc, true); }
    return D3D_OK;
}
static HRESULT STD I3_CreateDevice(void* T, REFCLSID, void* surf, void** o) {
    Device* d = new Device();
    d->vt = s_devVt;
    d->ref = 1;
    d->dd = D3(T);
    d->target = SURF(surf);
    s_device = d;
    Log("CreateDevice on %dx%d target", d->target ? d->target->w : 0, d->target ? d->target->h : 0);
    if (d->target && d->target->owner) R::Init(d->dd->hwnd);
    *o = d;
    return D3D_OK;
}
static Fn s_d3dVt[] = { V(I3_QueryInterface), V(I3_AddRef), V(I3_Release), V(I3_EnumDevices), V(I3_CreateLight),
                        V(I3_CreateMaterial), V(I3_CreateViewport), V(I3_FindDevice), V(I3_CreateDevice) };

// IDirect3D (v1): Initialize, EnumDevices, CreateLight, CreateMaterial, CreateViewport, FindDevice
#define D31(p) DD_FROM(p, vt3d1)
static HRESULT STD J3_QueryInterface(void* T, REFIID r, void** o) { return DD_QI(D31(T), r, o); }
static ULONG STD J3_AddRef(void* T) { return InterlockedIncrement(&D31(T)->ref); }
static ULONG STD J3_Release(void* T) { return DD_Release(D31(T)); }
static HRESULT STD J3_Initialize(void*, REFCLSID) { return DDERR_ALREADYINITIALIZED; }
static Fn s_d3d1Vt[] = { V(J3_QueryInterface), V(J3_AddRef), V(J3_Release), V(J3_Initialize), V(I3_EnumDevices),
                         V(I3_CreateLight), V(I3_CreateMaterial), V(I3_CreateViewport), V(I3_FindDevice) };

// ------------------------------------------------------------------ exports
extern "C" HRESULT WINAPI DirectDrawCreate(GUID*, LPDIRECTDRAW* out, IUnknown*) {
    if (!out) return DDERR_INVALIDPARAMS;
    DDraw* dd = new DDraw();
    dd->vt1 = s_dd1Vt;
    dd->vt2 = s_dd2Vt;
    dd->vt3d = s_d3dVt;
    dd->vt3d1 = s_d3d1Vt;
    dd->ref = 1;
    dd->modeW = 640; dd->modeH = 480; dd->modeBpp = 16;
    *out = (LPDIRECTDRAW)&dd->vt1;
    Log("DirectDrawCreate -> %p", (void*)dd);
    return DD_OK;
}

extern "C" HRESULT WINAPI DirectDrawEnumerateA(LPDDENUMCALLBACKA cb, LPVOID ctx) {
    if (!cb) return DDERR_INVALIDPARAMS;
    char desc[] = "Primary Display Driver";
    char name[] = "display";
    cb(nullptr, desc, name, ctx);
    return DD_OK;
}

extern "C" HRESULT WINAPI DirectDrawCreateClipper(DWORD, LPDIRECTDRAWCLIPPER* out, IUnknown*) {
    if (!out) return DDERR_INVALIDPARAMS;
    *out = (LPDIRECTDRAWCLIPPER)NewClipper();
    return DD_OK;
}
