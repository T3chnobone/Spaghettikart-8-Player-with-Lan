// A small game-like 3D scene for the graphics options: a textured floor seen at an angle, a flat
// shaded sphere and box drawn one polygon at a time (like MICRO.EXE), a dark translucent shadow
// polygon, a bright patch and a 2D HUD quad. Projection as the game does it: x = 320 + X * f / Z,
// rhw = 1 / Z, with f = 400 (mmv3's fallback focal length when MICRO.EXE is not running).
// Run next to ddraw.dll with MMV3_SHOT_AT=<frame> to get a BMP.
#define INITGUID
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>
#include <stdio.h>
#include <math.h>

static HRESULT hr;
#define CHECK(x) do { hr = (x); if (FAILED(hr)) { printf("FAIL %s -> %08lx\n", #x, (unsigned long)hr); return 1; } } while (0)
static IDirectDraw2* dd;
static IDirect3DDevice2* dev;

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
                bool chk = ((x >> 4) ^ (y >> 4)) & 1;
                WORD c = pattern == 0 ? (chk ? 0x8000 | (4 << 10) | (18 << 5) | 6 : 0x8000 | (8 << 10) | (24 << 5) | 10)
                                      : (chk ? 0xFFFF : 0x8000 | (20 << 10) | (8 << 5) | 4);
                if (pattern == 0 && (x % 64 == 0 || y % 64 == 0)) c = 0xFFFF;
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

struct P3 { float x, y, z; };
static D3DTLVERTEX Proj(P3 p, D3DCOLOR c, float u, float v) {
    D3DTLVERTEX o = {};
    o.sx = 320 + p.x * 400 / p.z; o.sy = 240 + p.y * 400 / p.z; o.sz = p.z / 4096; o.rhw = 1 / p.z;
    o.color = c; o.tu = u; o.tv = v;
    return o;
}
static D3DCOLOR Shade(P3 a, P3 b, P3 c, int r, int g, int bl) {
    P3 u = { b.x - a.x, b.y - a.y, b.z - a.z }, v = { c.x - a.x, c.y - a.y, c.z - a.z };
    P3 n = { u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x };
    float l = sqrtf(n.x * n.x + n.y * n.y + n.z * n.z);
    float d = -(n.x * -0.4f + n.y * -0.7f + n.z * -0.6f) / l;
    if (d < 0) d = -d;
    float k = 0.3f + 0.7f * d;
    return 0xff000000 | ((int)(r * k) << 16) | ((int)(g * k) << 8) | (int)(bl * k);
}
static void Poly(const P3* p, int n, D3DCOLOR c, const float* uv = nullptr) {
    D3DTLVERTEX v[8];
    for (int i = 0; i < n; i++) v[i] = Proj(p[i], c, uv ? uv[i * 2] : 0, uv ? uv[i * 2 + 1] : 0);
    dev->DrawPrimitive(D3DPT_TRIANGLEFAN, D3DVT_TLVERTEX, v, n, D3DDP_WAIT);
}

int main() {
    WNDCLASSA wc = {}; wc.lpfnWndProc = DefWindowProcA; wc.hInstance = GetModuleHandleA(nullptr); wc.lpszClassName = "scenetest";
    RegisterClassA(&wc);
    HWND w = CreateWindowA("scenetest", "scenetest", WS_POPUP | WS_VISIBLE, 0, 0, 640, 480, nullptr, nullptr, wc.hInstance, nullptr);
    HMODULE m = LoadLibraryA("ddraw.dll");
    auto create = (HRESULT(WINAPI*)(GUID*, LPDIRECTDRAW*, IUnknown*))GetProcAddress(m, "DirectDrawCreate");
    LPDIRECTDRAW dd1;
    CHECK(create(nullptr, &dd1, nullptr));
    CHECK(dd1->QueryInterface(IID_IDirectDraw2, (void**)&dd));
    CHECK(dd->SetCooperativeLevel(w, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN));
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

    const int frames = 6;
    for (int frame = 0; frame < frames; frame++) {
        D3DRECT r = { 0, 0, 640, 480 };
        DDBLTFX fx = {}; fx.dwSize = sizeof(fx); fx.dwFillDepth = 0xffff;
        zb->Blt(nullptr, nullptr, nullptr, DDBLT_DEPTHFILL | DDBLT_WAIT, &fx);
        vp->Clear(1, &r, D3DCLEAR_TARGET);
        dev->BeginScene();
        dev->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
        dev->SetRenderState(D3DRENDERSTATE_TEXTUREMAG, D3DFILTER_LINEAR);
        dev->SetRenderState(D3DRENDERSTATE_TEXTUREMIN, D3DFILTER_LINEAR);
        // Floor: tiles from near to far (one textured polygon each, like the game's tile grid).
        dev->SetRenderState(D3DRENDERSTATE_TEXTUREHANDLE, h0);
        for (int zi = 0; zi < 24; zi++)
            for (int xi = -10; xi < 10; xi++) {
                float z0 = 260 + zi * 120.0f, x0 = xi * 120.0f;
                P3 q[4] = { { x0, 150, z0 }, { x0 + 120, 150, z0 }, { x0 + 120, 150, z0 + 120 }, { x0, 150, z0 + 120 } };
                float uv[8] = { 0, 0, 1, 0, 1, 1, 0, 1 };
                Poly(q, 4, 0xffffffff, uv);
            }
        // Shadow under the sphere: dark, half transparent, no depth write.
        dev->SetRenderState(D3DRENDERSTATE_TEXTUREHANDLE, 0);
        dev->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, TRUE);
        dev->SetRenderState(D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA);
        dev->SetRenderState(D3DRENDERSTATE_DESTBLEND, D3DBLEND_INVSRCALPHA);
        dev->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, FALSE);
        {
            P3 s[8];
            for (int i = 0; i < 8; i++) { float a = i * 6.2831853f / 8; s[i] = { 40 + cosf(a) * 110, 149, 700 + sinf(a) * 90 }; }
            Poly(s, 8, 0x80000000);
        }
        dev->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, TRUE);
        dev->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
        // Flat-shaded sphere (latitude/longitude, 12 x 8), moving a little each frame.
        float cx = -20 + frame * 8.0f;
        const int SL = 12, ST = 8;
        for (int i = 0; i < ST; i++)
            for (int j = 0; j < SL; j++) {
                auto pt = [&](int a, int b) {
                    float th = 3.14159265f * a / ST, ph = 6.2831853f * b / SL;
                    return P3{ cx + 90 * sinf(th) * cosf(ph), 60 - 90 * cosf(th), 700 + 90 * sinf(th) * sinf(ph) };
                };
                P3 q[4] = { pt(i, j), pt(i, j + 1), pt(i + 1, j + 1), pt(i + 1, j) };
                if (i == 0) { P3 t[3] = { q[0], q[2], q[3] }; Poly(t, 3, Shade(t[0], t[1], t[2], 230, 30, 30)); }
                else if (i == ST - 1) { P3 t[3] = { q[0], q[1], q[2] }; Poly(t, 3, Shade(t[0], t[1], t[2], 230, 30, 30)); }
                else Poly(q, 4, Shade(q[0], q[1], q[2], 230, 30, 30));
            }
        // Box: hard edges must stay hard.
        {
            float bx = -330, by = 30, bz = 900, s = 120;
            P3 c[8] = { { bx, by, bz }, { bx + s, by, bz }, { bx + s, by + s, bz }, { bx, by + s, bz },
                        { bx, by, bz + s }, { bx + s, by, bz + s }, { bx + s, by + s, bz + s }, { bx, by + s, bz + s } };
            int f[6][4] = { { 0, 1, 2, 3 }, { 4, 5, 1, 0 }, { 1, 5, 6, 2 }, { 4, 0, 3, 7 }, { 5, 4, 7, 6 }, { 3, 2, 6, 7 } };
            for (auto& fi : f) { P3 q[4] = { c[fi[0]], c[fi[1]], c[fi[2]], c[fi[3]] }; Poly(q, 4, Shade(q[0], q[1], q[2], 60, 120, 230)); }
        }
        // Bright patch (bloom)
        dev->SetRenderState(D3DRENDERSTATE_TEXTUREHANDLE, h1);
        { P3 q[4] = { { 250, 40, 800 }, { 400, 40, 800 }, { 400, 150, 800 }, { 250, 150, 800 } }; float uv[8] = { 0, 0, 1, 0, 1, 1, 0, 1 }; Poly(q, 4, 0xffffffff, uv); }
        // HUD quad: drawn with ZFUNC ALWAYS like the game's 2D layer.
        dev->SetRenderState(D3DRENDERSTATE_TEXTUREHANDLE, 0);
        dev->SetRenderState(D3DRENDERSTATE_ZFUNC, D3DCMP_ALWAYS);
        {
            D3DTLVERTEX q[4] = {};
            float xs[4] = { 20, 140, 140, 20 }, ys[4] = { 20, 20, 60, 60 };
            for (int i = 0; i < 4; i++) { q[i].sx = xs[i]; q[i].sy = ys[i]; q[i].sz = 0.01f; q[i].rhw = 1; q[i].color = 0xffffd23c; }
            dev->DrawPrimitive(D3DPT_TRIANGLEFAN, D3DVT_TLVERTEX, q, 4, D3DDP_WAIT);
        }
        dev->SetRenderState(D3DRENDERSTATE_ZFUNC, D3DCMP_LESSEQUAL);
        dev->EndScene();
        prim->Flip(nullptr, DDFLIP_WAIT);
    }
    printf("OK\n");
    return 0;
}
