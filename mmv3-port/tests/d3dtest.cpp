// Drives ddraw.dll the way MICRO.EXE does (DirectDraw2 + Direct3D2 HAL, 256x256 ARGB1555 textures
// loaded from a system-memory surface, TLVERTEX triangle fans with default culling) and flips a few
// frames. Run with MMV3_SHOT_AT=<frame> to get a BMP of what was presented.
#define INITGUID
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>
#include <stdio.h>

static HRESULT hr;
#define CHECK(x) do { hr = (x); if (FAILED(hr)) { printf("FAIL %s -> %08lx\n", #x, (unsigned long)hr); return 1; } } while (0)

static IDirectDraw2* dd;
static LPDIRECTDRAWSURFACE MakeTex(DDPIXELFORMAT& pf, DWORD caps, int pattern) {
    DDSURFACEDESC d = {}; d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    d.dwWidth = d.dwHeight = 256; d.ddpfPixelFormat = pf; d.ddsCaps.dwCaps = caps;
    LPDIRECTDRAWSURFACE s = nullptr;
    if (FAILED(dd->CreateSurface(&d, &s, nullptr))) return nullptr;
    if (pattern >= 0) {
        DDSURFACEDESC l = {}; l.dwSize = sizeof(l);
        s->Lock(nullptr, &l, DDLOCK_WAIT, nullptr);
        for (int y = 0; y < 256; y++) {
            WORD* row = (WORD*)((BYTE*)l.lpSurface + y * l.lPitch);
            for (int x = 0; x < 256; x++) {
                bool chk = ((x >> 5) ^ (y >> 5)) & 1;
                // ARGB1555: checker of red/yellow; a transparent hole in the middle (alpha 0)
                WORD c = chk ? 0xFC00 : 0xFFE0;
                if (pattern == 1 && x > 96 && x < 160 && y > 96 && y < 160) c = 0x0000;
                row[x] = c;
            }
        }
        s->Unlock(nullptr);
    }
    return s;
}

static HRESULT CALLBACK FmtCb(LPDDSURFACEDESC d, LPVOID ctx) {
    if (d->ddpfPixelFormat.dwRGBBitCount == 16 && (d->ddpfPixelFormat.dwFlags & DDPF_ALPHAPIXELS) &&
        d->ddpfPixelFormat.dwRGBAlphaBitMask == 0x8000) { *(DDPIXELFORMAT*)ctx = d->ddpfPixelFormat; return D3DENUMRET_CANCEL; }
    return D3DENUMRET_OK;
}

static void Quad(IDirect3DDevice2* dev, float x0, float y0, float x1, float y1, float z, D3DCOLOR c, bool ccw) {
    D3DTLVERTEX v[4] = {};
    float xs[4] = { x0, x1, x1, x0 }, ys[4] = { y0, y0, y1, y1 }, us[4] = { 0, 1, 1, 0 }, vs[4] = { 0, 0, 1, 1 };
    for (int i = 0; i < 4; i++) {
        int k = ccw ? 3 - i : i;
        v[i].sx = xs[k]; v[i].sy = ys[k]; v[i].sz = z; v[i].rhw = 1.0f / (1.0f + z * 10);
        v[i].color = c; v[i].specular = 0; v[i].tu = us[k]; v[i].tv = vs[k];
    }
    dev->DrawPrimitive(D3DPT_TRIANGLEFAN, D3DVT_TLVERTEX, v, 4, D3DDP_WAIT);
}

int main() {
    WNDCLASSA wc = {}; wc.lpfnWndProc = DefWindowProcA; wc.hInstance = GetModuleHandleA(nullptr); wc.lpszClassName = "d3dtest";
    RegisterClassA(&wc);
    HWND w = CreateWindowA("d3dtest", "d3dtest", WS_POPUP | WS_VISIBLE, 0, 0, 640, 480, nullptr, nullptr, wc.hInstance, nullptr);
    if (!w) { printf("FAIL CreateWindow %lu\n", GetLastError()); return 1; }
    HMODULE m = LoadLibraryA("ddraw.dll");
    auto create = (HRESULT(WINAPI*)(GUID*, LPDIRECTDRAW*, IUnknown*))GetProcAddress(m, "DirectDrawCreate");
    LPDIRECTDRAW dd1;
    CHECK(create(nullptr, &dd1, nullptr));
    CHECK(dd1->QueryInterface(IID_IDirectDraw2, (void**)&dd));
    CHECK(dd->SetCooperativeLevel(w, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN | DDSCL_ALLOWMODEX));
    CHECK(dd->SetDisplayMode(640, 480, 16, 0, 0));
    DDSURFACEDESC d = {}; d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT; d.dwBackBufferCount = 1;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX | DDSCAPS_3DDEVICE;
    LPDIRECTDRAWSURFACE prim, back, zb;
    CHECK(dd->CreateSurface(&d, &prim, nullptr));
    DDSCAPS bc = { DDSCAPS_BACKBUFFER };
    CHECK(prim->GetAttachedSurface(&bc, &back));
    DDSURFACEDESC z = {}; z.dwSize = sizeof(z);
    z.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_ZBUFFERBITDEPTH;
    z.dwWidth = 640; z.dwHeight = 480; z.dwZBufferBitDepth = 16; z.ddsCaps.dwCaps = DDSCAPS_ZBUFFER | DDSCAPS_VIDEOMEMORY;
    CHECK(dd->CreateSurface(&z, &zb, nullptr));
    CHECK(back->AddAttachedSurface(zb));
    IDirect3D2* d3d;
    CHECK(dd->QueryInterface(IID_IDirect3D2, (void**)&d3d));
    IDirect3DDevice2* dev;
    CHECK(d3d->CreateDevice(IID_IDirect3DHALDevice, back, &dev));
    IDirect3DViewport2* vp;
    CHECK(d3d->CreateViewport(&vp, nullptr));
    CHECK(dev->AddViewport(vp));
    D3DVIEWPORT2 v = {}; v.dwSize = sizeof(v); v.dwWidth = 640; v.dwHeight = 480;
    v.dvClipX = -1; v.dvClipY = 1; v.dvClipWidth = 2; v.dvClipHeight = 2; v.dvMaxZ = 1;
    CHECK(vp->SetViewport2(&v));
    CHECK(dev->SetCurrentViewport(vp));

    DDPIXELFORMAT pf = {};
    CHECK(dev->EnumTextureFormats(FmtCb, &pf));
    LPDIRECTDRAWSURFACE sys0 = MakeTex(pf, DDSCAPS_TEXTURE | DDSCAPS_SYSTEMMEMORY, 0);
    LPDIRECTDRAWSURFACE sys1 = MakeTex(pf, DDSCAPS_TEXTURE | DDSCAPS_SYSTEMMEMORY, 1);
    LPDIRECTDRAWSURFACE vid0 = MakeTex(pf, DDSCAPS_TEXTURE | DDSCAPS_ALLOCONLOAD, -1);
    LPDIRECTDRAWSURFACE vid1 = MakeTex(pf, DDSCAPS_TEXTURE | DDSCAPS_ALLOCONLOAD, -1);
    IDirect3DTexture2 *ts0, *ts1, *tv0, *tv1;
    sys0->QueryInterface(IID_IDirect3DTexture2, (void**)&ts0);
    sys1->QueryInterface(IID_IDirect3DTexture2, (void**)&ts1);
    vid0->QueryInterface(IID_IDirect3DTexture2, (void**)&tv0);
    vid1->QueryInterface(IID_IDirect3DTexture2, (void**)&tv1);
    CHECK(tv0->Load(ts0));
    CHECK(tv1->Load(ts1));
    D3DTEXTUREHANDLE h0, h1;
    CHECK(tv0->GetHandle(dev, &h0));
    CHECK(tv1->GetHandle(dev, &h1));

    for (int frame = 0; frame < 4; frame++) {
        D3DRECT r = { 0, 0, 640, 480 };
        DDBLTFX fx = {}; fx.dwSize = sizeof(fx); fx.dwFillDepth = 0xffff;
        zb->Blt(nullptr, nullptr, nullptr, DDBLT_DEPTHFILL | DDBLT_WAIT, &fx);
        vp->Clear(1, &r, D3DCLEAR_TARGET);
        dev->BeginScene();
        // Screen-clockwise quad (what the game draws): must be visible with default culling.
        dev->SetRenderState(D3DRENDERSTATE_TEXTUREHANDLE, h0);
        Quad(dev, 40, 40, 300, 300, 0.5f, 0xffffffff, false);
        // Screen-counter-clockwise quad: culled by D3D's default CULL_CCW, must NOT appear.
        Quad(dev, 340, 40, 600, 300, 0.5f, 0xffffffff, true);
        // Untextured, vertex-coloured quad partly behind the first one (z test).
        dev->SetRenderState(D3DRENDERSTATE_TEXTUREHANDLE, 0);
        Quad(dev, 200, 200, 460, 440, 0.8f, 0xff2040ff, false);
        // Alpha-tested texture with a transparent hole, drawn in front.
        dev->SetRenderState(D3DRENDERSTATE_TEXTUREHANDLE, h1);
        dev->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, TRUE);
        dev->SetRenderState(D3DRENDERSTATE_ALPHAFUNC, D3DCMP_GREATER);
        dev->SetRenderState(D3DRENDERSTATE_ALPHAREF, 0);
        Quad(dev, 420, 300, 620, 470, 0.1f, 0xffffffff, false);
        dev->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, FALSE);
        dev->EndScene();
        prim->Flip(nullptr, DDFLIP_WAIT);
    }
    printf("OK\n");
    return 0;
}
