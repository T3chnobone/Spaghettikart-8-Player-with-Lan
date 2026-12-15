// OpenGL backend that replaces the DirectDraw/Direct3D 5 hardware the game expects.
#pragma once
#include "common.h"
#include <ddraw.h>

struct TLVertex {           // D3DTLVERTEX, 32 bytes
    float sx, sy, sz, rhw;
    uint32_t color, specular;
    float tu, tv;
};

// GPU-side image of a DirectDraw texture surface.
struct GLTexture {
    unsigned tex = 0;       // GL texture name
    int w = 0, h = 0;
    int kind = 0;           // 1 = RGBA8, 2 = 8-bit indices (palette lookup in shader)
    bool hasAlpha = false;  // texture supplies alpha (ARGB formats)
    bool alpha1 = false;    // 1-bit alpha (ARGB1555): alpha 0 means transparent, like a colour key
    bool keyInAlpha = false;// colour-keyed texels have alpha 0 (non-alpha RGB formats)
    int keyIndex = -1;      // colour key palette index for kind 2, -1 = none
    bool mips = false;      // has a mipmap chain
    bool replaced = false;  // contents come from the HD texture pack
};

namespace R {
    bool Init(HWND hwnd);           // creates the GL context on the game window
    bool Ready();
    HWND Window();
    void SetupWindow(HWND hwnd);    // apply fullscreen/windowed config to the game window
    void ToggleFullscreen();
    bool IsFullscreen();
    void SetFullscreen(bool on);
    void ApplyWindowSize();         // re-applies window_width/height in windowed mode
    void MonitorSize(int& w, int& h);

    // Textures
    void UploadRGBA(GLTexture& t, int w, int h, const uint32_t* rgba, bool mips = true);
    void UploadIndexed(GLTexture& t, int w, int h, const uint8_t* idx, int pitch);
    unsigned PaletteTexture(const PALETTEENTRY* pal, unsigned& tex, uint32_t& uploadedVersion, uint32_t version);
    void DeleteTexture(GLTexture& t);

    // Direct3D state
    void SetRenderState(DWORD state, DWORD value);
    DWORD GetRenderState(DWORD state);
    void BindTexture(const GLTexture* t, unsigned paletteTex, const void* identity);

    // Drawing (pre-transformed vertices in the game's 640x480 space)
    void DrawPrimitive(DWORD primType, const TLVertex* v, DWORD count);
    void DrawIndexed(DWORD primType, const TLVertex* v, const WORD* idx, DWORD count);
    void Clear(bool color, uint32_t argb, bool depth, float z, const RECT* rects, DWORD nrects);
    void ClearDepth(float z);

    // Presentation
    void Present();                 // hardware path: post-process the scene and swap
    void PresentIndexed(const uint8_t* pix, int w, int h, int pitch, const PALETTEENTRY* pal); // 8-bit software path
    void Flush();

    // Graphics options (F1 menu): re-reads the settings that need GPU resources rebuilt.
    void GraphicsChanged();
    void IdleTick();                // between game frames: extra frames for frame smoothing
    int ColorGradeCount();          // built-in presets + LUT files in luts\ (index 0 = off)
    const char* ColorGradeName(int i);
    int MaxMsaa();
}

// patches.cpp: puts the unrounded (subpixel) screen positions back into the game's 3D polygons.
// Returns v itself or tmp (room for 4 vertices) with the positions changed.
const TLVertex* PatchesSubpixel(const void* v, DWORD n, TLVertex* tmp);
