// OpenGL 3.3 renderer emulating the subset of Direct3D 5 (DrawPrimitive with D3DTLVERTEX)
// that MICRO.EXE uses, with widescreen view extension and a post-processing shader chain.
#include "renderer.h"
#include "glfuncs.h"
#include "texpack.h"
#include <d3dtypes.h>
#include <vector>
#include <algorithm>
#include <string>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef GL_BGR
#define GL_BGR 0x80E0
#endif

volatile int g_viewExtension = 0;

namespace {

// The game's virtual screen in hardware mode is always 640x480.
const float kVirtW = 640.0f, kVirtH = 480.0f;

HWND s_hwnd = nullptr;
HDC s_hdc = nullptr;
HWND s_glWnd = nullptr;   // child window that owns the GL pixel format
HGLRC s_ctx = nullptr;
bool s_ready = false;
WNDPROC s_gameWndProc = nullptr;
bool s_fullscreen = true;

// Scene render target. Draws go to s_sceneFbo: colour (0), and when graphics effects need them,
// linear depth per pixel (1, R32F, 0 = 2D/HUD or background) and the shadow mask (2, R8). With MSAA
// these are multisampled renderbuffers resolved into the textures of s_resolveFbo at present.
unsigned s_sceneFbo = 0, s_sceneColor = 0, s_sceneDepth = 0;
unsigned s_resolveFbo = 0, s_infoTex = 0, s_shadowTex = 0;
unsigned s_msColor = 0, s_msInfo = 0, s_msShadow = 0;
int s_sceneW = 0, s_sceneH = 0;
int s_samples = 1;               // MSAA samples of the scene target
bool s_hasInfo = false, s_hasShadow = false;
int s_targetSig = -1;            // options the scene target was built for
float s_maxAniso = 1.0f;
int s_maxSamples = 1;
// Content rectangle inside the window (after optional aspect clamp)
int s_winW = 0, s_winH = 0;
RECT s_content = {0, 0, 0, 0};
// Virtual-space mapping
static float RosterPx(int winH) { float px = floorf(winH / 540.0f); return px < 1 ? 1 : px; }
static const float kRosterCols = 62;   // "<" + 8 letters + ">" = 10 characters of 6, plus a little room
// Width the main-menu roster needs at the right edge (and, for symmetry, the left): the widescreen
// front end is narrowed by this much on each side so the roster never sits over the menu.
static float RosterMargin(int winH) { return (kRosterCols + 6) * RosterPx(winH); }
static bool RosterWanted() { return g_cfg.gamepad && g_cfg.pad_profiles && GameInMenus(); }
float s_extX = 0, s_extY = 0;   // virtual pixels shown beyond 640x480 on each side
bool s_pillarbox = false;       // widescreen disabled: restrict 3D to 4:3
RECT s_pillarRect;              // in scene pixels

// Programs
unsigned s_sceneProg = 0, s_indexedProg = 0, s_blitProg = 0;
struct ScenePU { int alphaKill, map, texMode, tex, pal, linear, colorKey, keyIndex, keyInAlpha, texAlpha, spec, alphaTest, alphaRef, is2D, shadow, clampUV; } su;
unsigned s_vao = 0, s_vbo = 0, s_fsVao = 0;

struct PostPass {
    std::string name;
    unsigned prog = 0;
    int uSource = -1, uSourceSize = -1, uOutputSize = -1, uFrame = -1;
    unsigned fbo = 0, color = 0; int w = 0, h = 0;
};
std::vector<PostPass> s_post;
unsigned s_frame = 0;

// Software (8-bit) present resources
unsigned s_swTex = 0, s_swPal = 0; int s_swW = 0, s_swH = 0;

// D3D render state (indexed by D3DRENDERSTATETYPE up to 64)
DWORD s_rs[64];

struct DrawState {
    const void* texId = nullptr;
    unsigned tex = 0, pal = 0;
    int texMode = 0;
    bool texAlpha = false, keyInAlpha = false;
    int keyIndex = -1;
    bool linear = false;
    bool blend = false; GLenum src = GL_ONE, dst = GL_ZERO;
    bool ztest = true, zwrite = true; GLenum zfunc = GL_LEQUAL;
    bool colorKey = false;
    int cull = 0;           // 0 none, 1 cull GL back, 2 cull GL front
    bool spec = false;
    bool alphaTest = false; float alphaRef = 0;
    float alphaKill = -1;   // discard texels with alpha below this (so see-through texels write no depth)
    bool is2D = false;      // HUD / menu sprite (no 3D effects, no smoothing)
    bool shadow = false;    // shadow polygon drawn into the shadow mask (soft shadows)
    bool mips = false;      // sample the texture's mipmaps (3D view, mipmaps on)
    bool clampUV = false;   // 2D quad whose UVs stay inside the texture: filter without wrapping
    bool operator==(const DrawState& o) const {
        return texId == o.texId && tex == o.tex && pal == o.pal && texMode == o.texMode &&
               texAlpha == o.texAlpha && keyInAlpha == o.keyInAlpha && keyIndex == o.keyIndex &&
               linear == o.linear && blend == o.blend && src == o.src && dst == o.dst &&
               ztest == o.ztest && zwrite == o.zwrite && zfunc == o.zfunc && colorKey == o.colorKey &&
               cull == o.cull && spec == o.spec && alphaTest == o.alphaTest && alphaRef == o.alphaRef && alphaKill == o.alphaKill &&
               is2D == o.is2D && shadow == o.shadow && mips == o.mips && clampUV == o.clampUV;
    }
};
DrawState s_pending;     // state the game has set
// Draws are collected in a segment (a run of batches, one per draw state) and drawn together at the
// next texture upload, clear or present, so smooth shading and subdivision can see whole models.
struct Batch { DrawState st; uint32_t first, count; };
std::vector<Batch> s_seg;
std::vector<TLVertex> s_segVerts;
const GLTexture* s_boundTex = nullptr;
unsigned s_boundPal = 0;
const void* s_boundId = nullptr;

// ------------------------------------------------------------------ shaders
const char* kSceneVS = R"(#version 330 core
layout(location=0) in vec4 aPos;
layout(location=1) in vec4 aCol;
layout(location=2) in vec4 aSpec;
layout(location=3) in vec2 aUV;
uniform vec4 uMap;
out vec4 vCol; out vec4 vSpec; centroid out vec2 vUV;
void main() {
    float w = aPos.w > 0.0 ? 1.0 / aPos.w : 1.0;
    vec2 ndc = vec2((aPos.x + 0.5) * uMap.x + uMap.y, (aPos.y + 0.5) * uMap.z + uMap.w);
    float z = clamp(aPos.z, 0.0, 1.0) * 2.0 - 1.0;
    gl_Position = vec4(ndc * w, z * w, w);
    vCol = aCol; vSpec = aSpec; vUV = aUV;
}
)";

const char* kSceneFS = R"(#version 330 core
in vec4 vCol; in vec4 vSpec; centroid in vec2 vUV;
layout(location=0) out vec4 oColor;
layout(location=1) out vec4 oInfo;
layout(location=2) out vec4 oShadow;
uniform int uTexMode;
uniform bool uIs2D, uShadow, uClampUV;
uniform sampler2D uTex;
uniform sampler2D uPal;
uniform bool uLinear, uColorKey, uKeyInAlpha, uTexAlpha, uSpecular, uAlphaTest;
uniform int uKeyIndex;
uniform float uAlphaRef;
uniform float uAlphaKill;

vec4 palFetch(ivec2 p, ivec2 sz, out float keep) {
    p = uClampUV ? clamp(p, ivec2(0), sz - 1) : ((p % sz) + sz) % sz;
    int idx = int(texelFetch(uTex, p, 0).r * 255.0 + 0.5);
    keep = (uColorKey && idx == uKeyIndex) ? 0.0 : 1.0;
    return texelFetch(uPal, ivec2(idx, 0), 0);
}

vec4 sampleTex(out float coverage) {
    if (uTexMode == 2) {
        ivec2 sz = textureSize(uTex, 0);
        if (!uLinear) {
            float k;
            vec4 c = palFetch(ivec2(floor(vUV * vec2(sz))), sz, k);
            coverage = k;
            return c;
        }
        vec2 t = vUV * vec2(sz) - 0.5;
        ivec2 p = ivec2(floor(t));
        vec2 f = fract(t);
        float k00, k10, k01, k11;
        vec4 c00 = palFetch(p, sz, k00);
        vec4 c10 = palFetch(p + ivec2(1, 0), sz, k10);
        vec4 c01 = palFetch(p + ivec2(0, 1), sz, k01);
        vec4 c11 = palFetch(p + ivec2(1, 1), sz, k11);
        float w00 = (1.0 - f.x) * (1.0 - f.y) * k00;
        float w10 = f.x * (1.0 - f.y) * k10;
        float w01 = (1.0 - f.x) * f.y * k01;
        float w11 = f.x * f.y * k11;
        coverage = w00 + w10 + w01 + w11;
        if (coverage <= 0.0) return vec4(0.0);
        return (c00 * w00 + c10 * w10 + c01 * w01 + c11 * w11) / coverage;
    }
    vec4 c = texture(uTex, vUV);
    coverage = (uColorKey && uKeyInAlpha) ? c.a : 1.0;
    return c;
}

void main() {
    vec4 col = vCol;
    if (uTexMode != 0) {
        float cov;
        vec4 t = sampleTex(cov);
        if (cov < 0.5) discard;
        col.rgb = t.rgb * vCol.rgb;
        if (uTexAlpha) col.a = t.a;
        if (uTexAlpha && t.a < uAlphaKill) discard;
    }
    if (uSpecular) col.rgb = min(col.rgb + vSpec.rgb, vec3(1.0));
    if (uAlphaTest && col.a <= uAlphaRef) discard;
    oColor = col;
    // Linear view depth (the game's z: rhw = 1/z) for the screen-space effects; 0 marks 2D.
    oInfo = vec4(uIs2D ? 0.0 : 1.0 / gl_FragCoord.w, 0.0, 0.0, 1.0);
    // Shadow polygons only darken the shadow mask; everything else covers it like it covers colour.
    oShadow = uShadow ? vec4(col.a * (1.0 - dot(col.rgb, vec3(0.3, 0.59, 0.11))), 0.0, 0.0, 1.0)
                      : vec4(0.0, 0.0, 0.0, col.a);
}
)";

const char* kFullscreenVS = R"(#version 330 core
out vec2 vTexCoord;
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    vTexCoord = p;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

// Draws an 8-bit image through a palette (software rendering path, 4:3 region).
const char* kIndexedFS = R"(#version 330 core
in vec2 vTexCoord; out vec4 oColor;
uniform sampler2D uTex; uniform sampler2D uPal;
void main() {
    ivec2 sz = textureSize(uTex, 0);
    ivec2 p = clamp(ivec2(vec2(vTexCoord.x, 1.0 - vTexCoord.y) * vec2(sz)), ivec2(0), sz - 1);
    int idx = int(texelFetch(uTex, p, 0).r * 255.0 + 0.5);
    oColor = vec4(texelFetch(uPal, ivec2(idx, 0), 0).rgb, 1.0);
}
)";

const char* kBlitFS = R"(#version 330 core
in vec2 vTexCoord; out vec4 FragColor;
uniform sampler2D Source;
void main() { FragColor = vec4(texture(Source, vTexCoord).rgb, 1.0); }
)";

const char* kPostHeader = R"(#version 330 core
uniform sampler2D Source;
uniform vec2 SourceSize;
uniform vec2 OutputSize;
uniform int FrameCount;
in vec2 vTexCoord;
out vec4 FragColor;
#line 1
)";

unsigned Compile(GLenum type, const char* src, const char* name) {
    unsigned s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    int ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048]; log[0] = 0;
        glGetShaderInfoLog(s, sizeof(log), nullptr, log);
        Log("shader %s failed to compile:\n%s", name, log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

unsigned Link(const char* vs, const char* fs, const char* name) {
    unsigned v = Compile(GL_VERTEX_SHADER, vs, name);
    unsigned f = Compile(GL_FRAGMENT_SHADER, fs, name);
    if (!v || !f) return 0;
    unsigned p = glCreateProgram();
    glAttachShader(p, v);
    glAttachShader(p, f);
    glLinkProgram(p);
    glDeleteShader(v);
    glDeleteShader(f);
    int ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048]; log[0] = 0;
        glGetProgramInfoLog(p, sizeof(log), nullptr, log);
        Log("program %s failed to link:\n%s", name, log);
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

std::string ReadFile(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return std::string();
    std::string s;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) s.append(buf, n);
    fclose(f);
    return s;
}

void LoadPostChain() {
    s_post.clear();
    std::string list = g_cfg.shaders;
    size_t pos = 0;
    while (pos <= list.size()) {
        size_t c = list.find(',', pos);
        std::string name = list.substr(pos, c == std::string::npos ? std::string::npos : c - pos);
        pos = (c == std::string::npos) ? list.size() + 1 : c + 1;
        while (!name.empty() && name[0] == ' ') name.erase(0, 1);
        while (!name.empty() && name.back() == ' ') name.pop_back();
        if (name.empty() || name == "none") continue;
        std::string file = name;
        if (file.find(".glsl") == std::string::npos) file += ".glsl";
        std::string src = ReadFile(ModulePath(("shaders\\" + file).c_str()));
        if (src.empty()) { Log("post shader %s not found", file.c_str()); continue; }
        std::string full = std::string(kPostHeader) + src;
        PostPass p;
        p.name = name;
        p.prog = Link(kFullscreenVS, full.c_str(), file.c_str());
        if (!p.prog) continue;
        p.uSource = glGetUniformLocation(p.prog, "Source");
        p.uSourceSize = glGetUniformLocation(p.prog, "SourceSize");
        p.uOutputSize = glGetUniformLocation(p.prog, "OutputSize");
        p.uFrame = glGetUniformLocation(p.prog, "FrameCount");
        s_post.push_back(p);
        Log("post shader loaded: %s", file.c_str());
    }
}

void MakeTarget(unsigned& fbo, unsigned& color, unsigned* depth, int w, int h) {
    if (!fbo) glGenFramebuffers(1, &fbo);
    if (!color) glGenTextures(1, &color);
    glBindTexture(GL_TEXTURE_2D, color);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
    if (depth) {
        if (!*depth) glGenRenderbuffers(1, depth);
        glBindRenderbuffer(GL_RENDERBUFFER, *depth);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, *depth);
    }
    GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (st != GL_FRAMEBUFFER_COMPLETE) Log("framebuffer incomplete: 0x%x (%dx%d)", st, w, h);
}

bool NeedInfo() {
    return g_cfg.ssao || g_cfg.lighting || g_cfg.soft_shadows || g_cfg.bloom || g_cfg.tilt_shift;
}
int WantSamples() {
    int n = g_cfg.msaa <= 1 ? 1 : g_cfg.msaa;
    if (n > s_maxSamples) n = s_maxSamples;
    return n < 1 ? 1 : n;
}
int TargetSig() { return WantSamples() * 4 + (NeedInfo() ? 2 : 0) + (g_cfg.soft_shadows ? 1 : 0); }

void Tex2D(unsigned& tex, GLint ifmt, GLenum fmt, GLenum type, int w, int h, GLint filter) {
    if (!tex) glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, ifmt, w, h, 0, fmt, type, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}
void MsBuffer(unsigned& rb, int samples, GLenum ifmt, int w, int h) {
    if (!rb) glGenRenderbuffers(1, &rb);
    glBindRenderbuffer(GL_RENDERBUFFER, rb);
    if (samples > 1) glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, ifmt, w, h);
    else glRenderbufferStorage(GL_RENDERBUFFER, ifmt, w, h);
}

void DeleteSceneTarget() {
    unsigned fb[2] = { s_sceneFbo, s_resolveFbo };
    glDeleteFramebuffers(2, fb);
    unsigned tx[3] = { s_sceneColor, s_infoTex, s_shadowTex };
    glDeleteTextures(3, tx);
    unsigned rb[4] = { s_msColor, s_msInfo, s_msShadow, s_sceneDepth };
    glDeleteRenderbuffers(4, rb);
    s_sceneFbo = s_resolveFbo = s_sceneColor = s_infoTex = s_shadowTex = 0;
    s_msColor = s_msInfo = s_msShadow = s_sceneDepth = 0;
}

void MakeSceneTarget(int w, int h, int samples) {
    DeleteSceneTarget();
    s_samples = samples;
    s_hasInfo = NeedInfo();
    s_hasShadow = g_cfg.soft_shadows;
    Tex2D(s_sceneColor, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, w, h, GL_LINEAR);
    if (s_hasInfo) Tex2D(s_infoTex, GL_R32F, GL_RED, GL_FLOAT, w, h, GL_NEAREST);
    if (s_hasShadow) Tex2D(s_shadowTex, GL_R8, GL_RED, GL_UNSIGNED_BYTE, w, h, GL_LINEAR);
    const GLenum bufs[3] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2 };
    int nbuf = s_hasShadow ? 3 : s_hasInfo ? 2 : 1;
    glGenFramebuffers(1, &s_sceneFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, s_sceneFbo);
    if (samples > 1) {
        MsBuffer(s_msColor, samples, GL_RGBA8, w, h);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, s_msColor);
        if (s_hasInfo) {
            MsBuffer(s_msInfo, samples, GL_R32F, w, h);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_RENDERBUFFER, s_msInfo);
        }
        if (s_hasShadow) {
            MsBuffer(s_msShadow, samples, GL_R8, w, h);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT2, GL_RENDERBUFFER, s_msShadow);
        }
    } else {
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s_sceneColor, 0);
        if (s_hasInfo) glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, s_infoTex, 0);
        if (s_hasShadow) glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT2, GL_TEXTURE_2D, s_shadowTex, 0);
    }
    MsBuffer(s_sceneDepth, samples, GL_DEPTH_COMPONENT24, w, h);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, s_sceneDepth);
    glDrawBuffers(nbuf, bufs);
    GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (st != GL_FRAMEBUFFER_COMPLETE) {
        Log("scene framebuffer incomplete: 0x%x (%dx%d, %d samples, %d buffers)", st, w, h, samples, nbuf);
        if (samples > 1) { s_maxSamples = 1; MakeSceneTarget(w, h, 1); return; }
    }
    if (samples > 1) {
        glGenFramebuffers(1, &s_resolveFbo);
        glBindFramebuffer(GL_FRAMEBUFFER, s_resolveFbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s_sceneColor, 0);
        if (s_hasInfo) glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, s_infoTex, 0);
        if (s_hasShadow) glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT2, GL_TEXTURE_2D, s_shadowTex, 0);
        glDrawBuffers(nbuf, bufs);
    }
    s_targetSig = TargetSig();
    Log("scene target %dx%d, %d sample%s, depth buffer %s, shadow mask %s", w, h, samples, samples == 1 ? "" : "s",
        s_hasInfo ? "on" : "off", s_hasShadow ? "on" : "off");
}

// Clears the scene target: colour to argb (the depth and shadow attachments to 0) and/or depth.
void ClearScene(bool color, uint32_t argb, bool depth, float z) {
    glColorMaski(0, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glColorMaski(1, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glColorMaski(2, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    if (color) {
        float c[4] = { ((argb >> 16) & 255) / 255.0f, ((argb >> 8) & 255) / 255.0f, (argb & 255) / 255.0f, 1.0f };
        static const float zero[4] = { 0, 0, 0, 0 };
        glClearBufferfv(GL_COLOR, 0, c);
        if (s_hasInfo) glClearBufferfv(GL_COLOR, 1, zero);
        if (s_hasShadow) glClearBufferfv(GL_COLOR, 2, zero);
    }
    if (depth) {
        glDepthMask(GL_TRUE);
        glClearBufferfv(GL_DEPTH, 0, &z);
    }
}

// Copies the multisampled scene into the textures the post-processing reads.
void ResolveScene() {
    if (s_samples <= 1) return;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, s_sceneFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s_resolveFbo);
    glDisable(GL_SCISSOR_TEST);
    int n = s_hasShadow ? 3 : s_hasInfo ? 2 : 1;
    for (int i = 0; i < n; i++) {
        glReadBuffer(GL_COLOR_ATTACHMENT0 + i);
        GLenum one = GL_COLOR_ATTACHMENT0 + i;
        glDrawBuffers(1, &one);
        glBlitFramebuffer(0, 0, s_sceneW, s_sceneH, 0, 0, s_sceneW, s_sceneH, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    }
    const GLenum bufs[3] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2 };
    glDrawBuffers(n, bufs);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

// Recomputes the window/content/scene geometry. Returns true if the scene target changed.
int ScreenMode() {
    int m = GameInMenus() ? g_cfg.menu_screen : g_cfg.race_screen;
    return m < 0 || m > 2 ? 0 : m;
}

bool UpdateGeometry() {
    RECT rc;
    GetClientRect(s_hwnd, &rc);
    int ww = rc.right - rc.left, wh = rc.bottom - rc.top;
    if (s_glWnd) {
        RECT cr;
        GetClientRect(s_glWnd, &cr);
        if (cr.right != ww || cr.bottom != wh)
            SetWindowPos(s_glWnd, HWND_TOP, 0, 0, ww, wh, SWP_NOACTIVATE | SWP_NOZORDER);
    }
    if (ww < 16) ww = 16;
    if (wh < 16) wh = 16;

    // Content area: the whole window unless an aspect clamp applies.
    int cw = ww, ch = wh;
    if (g_cfg.max_aspect_x > 0 && g_cfg.max_aspect_y > 0) {
        double maxA = (double)g_cfg.max_aspect_x / g_cfg.max_aspect_y;
        if ((double)ww / wh > maxA) cw = (int)(wh * maxA + 0.5);
    }
    // 0.8.0: races and menus each have none (4:3 with bars), stretched, or the extended wide view (ini only).
    const int mode = ScreenMode();
    const bool wide = mode == 2;
    if (mode == 0) {
        // Classic 4:3 presentation inside the window.
        if (cw * 3 > ch * 4) cw = ch * 4 / 3; else ch = cw * 3 / 4;
    }
    // Widescreen menus leave room at the sides for the pads' roster: only as wide as fits beside it.
    if (wide && RosterWanted()) {
        int room = ww - 2 * (int)RosterMargin(wh);
        int min43 = ch * 4 / 3;
        if (cw > room) cw = room > min43 ? room : min43;
    }
    RECT content = { (ww - cw) / 2, (wh - ch) / 2, (ww - cw) / 2 + cw, (wh - ch) / 2 + ch };

    int sw = g_cfg.render_width > 0 ? g_cfg.render_width : cw;
    int sh = g_cfg.render_height > 0 ? g_cfg.render_height : ch;
    // Only a height given (the F1 menu's presets): the width follows the content's aspect ratio.
    if (g_cfg.render_width <= 0 && g_cfg.render_height > 0) sw = (int)((long long)g_cfg.render_height * cw / ch);
    sw = (int)(sw * g_cfg.render_scale + 0.5f);
    sh = (int)(sh * g_cfg.render_scale + 0.5f);
    if (sw > 8192) sw = 8192;
    if (sh > 8192) sh = 8192;

    // Map the 640x480 virtual screen into the content aspect ratio.
    double a = (double)cw / ch;
    s_extX = s_extY = 0;
    s_pillarbox = false;
    if (wide) {
        if (a >= 4.0 / 3.0) s_extX = (float)((480.0 * a - 640.0) / 2.0);
        else s_extY = (float)((640.0 / a - 480.0) / 2.0);
    }
    int ext = (wide && g_cfg.fix_culling) ? (int)ceilf(s_extX) : 0;
    if (ext != g_viewExtension) { g_viewExtension = ext; PatchesRefreshCulling(); }

    bool changed = (sw != s_sceneW || sh != s_sceneH || s_targetSig != TargetSig());
    s_winW = ww; s_winH = wh; s_content = content;
    if (changed) {
        s_sceneW = sw; s_sceneH = sh;
        MakeSceneTarget(sw, sh, WantSamples());
        Log("scene target %dx%d, window %dx%d, content %dx%d, extension %.1f/%.1f",
            sw, sh, ww, wh, cw, ch, s_extX, s_extY);
    }
    return changed;
}

void BindScene() {
    glBindFramebuffer(GL_FRAMEBUFFER, s_sceneFbo);
    glViewport(0, 0, s_sceneW, s_sceneH);
}

void ApplyState(const DrawState& st) {
    glUseProgram(s_sceneProg);
    float vw = kVirtW + 2 * s_extX, vh = kVirtH + 2 * s_extY;
    glUniform4f(su.map, 2.0f / vw, 2.0f * s_extX / vw - 1.0f, -2.0f / vh, 1.0f - 2.0f * s_extY / vh);
    glUniform1i(su.texMode, st.texMode);
    glUniform1i(su.linear, st.linear ? 1 : 0);
    glUniform1i(su.colorKey, st.colorKey ? 1 : 0);
    glUniform1i(su.keyIndex, st.keyIndex);
    glUniform1i(su.keyInAlpha, st.keyInAlpha ? 1 : 0);
    glUniform1i(su.texAlpha, st.texAlpha ? 1 : 0);
    glUniform1i(su.spec, st.spec ? 1 : 0);
    glUniform1i(su.alphaTest, st.alphaTest ? 1 : 0);
    glUniform1f(su.alphaRef, st.alphaRef);
    glUniform1f(su.alphaKill, st.alphaKill);
    glUniform1i(su.is2D, st.is2D ? 1 : 0);
    glUniform1i(su.shadow, st.shadow ? 1 : 0);
    glUniform1i(su.clampUV, st.clampUV ? 1 : 0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, st.pal);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, st.tex);
    if (st.texMode == 1) {
        GLint f = st.linear ? GL_LINEAR : GL_NEAREST;
        GLint minf = !st.mips ? f : st.linear ? GL_LINEAR_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_LINEAR;
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, minf);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, f);
        GLint wrap = st.clampUV ? GL_CLAMP_TO_EDGE : GL_REPEAT;
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
        if (s_maxAniso > 1.0f) {
            float a = st.mips && st.linear ? (float)g_cfg.anisotropy : 1.0f;
            glTexParameterf(GL_TEXTURE_2D, 0x84FE /* GL_TEXTURE_MAX_ANISOTROPY */, a < s_maxAniso ? a : s_maxAniso);
        }
    }
    // Colour, depth info and shadow mask: shadow polygons write only the mask (with MAX, so
    // overlapping shadows do not get darker), and the depth info is never blended.
    glColorMaski(0, !st.shadow, !st.shadow, !st.shadow, !st.shadow);
    if (s_hasInfo) {
        bool info = !st.shadow && (st.is2D || st.zwrite);
        glColorMaski(1, info, info, info, info);
        glDisablei(GL_BLEND, 1);
    }
    if (s_hasShadow) {
        bool sh = st.shadow || st.is2D || st.zwrite || st.blend;
        glColorMaski(2, sh, sh, sh, sh);
    }
    if (st.shadow) {
        glEnable(GL_BLEND);
        glBlendEquation(GL_MAX);
        glBlendFunc(GL_ONE, GL_ONE);
    } else {
        glBlendEquation(GL_FUNC_ADD);
        if (st.blend) { glEnable(GL_BLEND); glBlendFunc(st.src, st.dst); } else glDisable(GL_BLEND);
    }
    if (s_hasInfo) glDisablei(GL_BLEND, 1);
    if (st.ztest) { glEnable(GL_DEPTH_TEST); glDepthFunc(st.zfunc); } else glDisable(GL_DEPTH_TEST);
    glDepthMask(st.zwrite ? GL_TRUE : GL_FALSE);
    if (st.cull == 0) glDisable(GL_CULL_FACE);
    else {
        // D3D winding is what you see on screen; the y flip in the vertex shader keeps that, so a
        // triangle D3D calls counter-clockwise is a GL front face (glFrontFace(GL_CCW)).
        glEnable(GL_CULL_FACE);
        glCullFace(st.cull == 1 ? GL_FRONT : GL_BACK);
    }
    if (s_pillarbox) {
        glEnable(GL_SCISSOR_TEST);
        glScissor(s_pillarRect.left, s_pillarRect.top, s_pillarRect.right - s_pillarRect.left,
                  s_pillarRect.bottom - s_pillarRect.top);
    } else glDisable(GL_SCISSOR_TEST);
}

GLenum BlendFactor(DWORD d) {
    switch (d) {
    case D3DBLEND_ZERO: return GL_ZERO;
    case D3DBLEND_ONE: return GL_ONE;
    case D3DBLEND_SRCCOLOR: return GL_SRC_COLOR;
    case D3DBLEND_INVSRCCOLOR: return GL_ONE_MINUS_SRC_COLOR;
    case D3DBLEND_SRCALPHA: return GL_SRC_ALPHA;
    case D3DBLEND_INVSRCALPHA: return GL_ONE_MINUS_SRC_ALPHA;
    case D3DBLEND_DESTALPHA: return GL_DST_ALPHA;
    case D3DBLEND_INVDESTALPHA: return GL_ONE_MINUS_DST_ALPHA;
    case D3DBLEND_DESTCOLOR: return GL_DST_COLOR;
    case D3DBLEND_INVDESTCOLOR: return GL_ONE_MINUS_DST_COLOR;
    case D3DBLEND_SRCALPHASAT: return GL_SRC_ALPHA_SATURATE;
    default: return GL_ONE;
    }
}

GLenum CmpFunc(DWORD d) {
    switch (d) {
    case D3DCMP_NEVER: return GL_NEVER;
    case D3DCMP_LESS: return GL_LESS;
    case D3DCMP_EQUAL: return GL_EQUAL;
    case D3DCMP_LESSEQUAL: return GL_LEQUAL;
    case D3DCMP_GREATER: return GL_GREATER;
    case D3DCMP_NOTEQUAL: return GL_NOTEQUAL;
    case D3DCMP_GREATEREQUAL: return GL_GEQUAL;
    default: return GL_ALWAYS;
    }
}

// Rebuilds the pending draw state from the D3D render states and bound texture.
void BuildPending() {
    DrawState& s = s_pending;
    const GLTexture* t = (s_rs[D3DRENDERSTATE_TEXTUREHANDLE] != 0) ? s_boundTex : nullptr;
    if (t && t->tex) {
        s.texId = s_boundId;
        s.tex = t->tex;
        s.pal = s_boundPal;
        s.texMode = t->kind;
        s.texAlpha = t->hasAlpha;
        s.keyInAlpha = t->keyInAlpha;
        s.keyIndex = t->keyIndex;
    } else {
        s.texId = nullptr; s.tex = 0; s.pal = 0; s.texMode = 0;
        s.texAlpha = false; s.keyInAlpha = false; s.keyIndex = -1;
    }
    bool gameLinear = s_rs[D3DRENDERSTATE_TEXTUREMAG] == D3DFILTER_LINEAR ||
                      s_rs[D3DRENDERSTATE_TEXTUREMAG] >= D3DFILTER_MIPLINEAR;
    s.linear = g_cfg.texture_filter == 1 ? true : g_cfg.texture_filter == 2 ? false : gameLinear;
    s.blend = s_rs[D3DRENDERSTATE_ALPHABLENDENABLE] != 0;
    s.src = BlendFactor(s_rs[D3DRENDERSTATE_SRCBLEND]);
    s.dst = BlendFactor(s_rs[D3DRENDERSTATE_DESTBLEND]);
    s.ztest = s_rs[D3DRENDERSTATE_ZENABLE] != 0;
    s.zwrite = s_rs[D3DRENDERSTATE_ZWRITEENABLE] != 0;
    s.zfunc = CmpFunc(s_rs[D3DRENDERSTATE_ZFUNC]);
    s.colorKey = s_rs[D3DRENDERSTATE_COLORKEYENABLE] != 0 && t &&
                 ((t->kind == 2 && t->keyIndex >= 0) || t->keyInAlpha);
    DWORD cm = s_rs[D3DRENDERSTATE_CULLMODE];
    s.cull = !g_cfg.backface_cull ? 0 : cm == D3DCULL_CCW ? 1 : cm == D3DCULL_CW ? 2 : 0;
    s.spec = s_rs[D3DRENDERSTATE_SPECULARENABLE] != 0;
    s.alphaTest = s_rs[D3DRENDERSTATE_ALPHATESTENABLE] != 0;
    s.alphaRef = (float)(s_rs[D3DRENDERSTATE_ALPHAREF] & 0xff) / 255.0f;
    // Sprites (balls, trees, ...) use textures whose see-through texels have alpha 0 and are drawn
    // with alpha blending. Blending hides those texels, but they still wrote depth, so shadows and
    // anything drawn later behind them were cut out in the shape of the sprite's square. The 1998
    // cards treated these texels as colour-keyed (no depth write); do the same by discarding them.
    s.alphaKill = -1;
    if (t && t->hasAlpha && ((s.blend && s.src == GL_SRC_ALPHA) || s_rs[D3DRENDERSTATE_COLORKEYENABLE]))
        s.alphaKill = t->alpha1 ? 0.5f : 1.0f / 64.0f;
    // 2D: HUD sprites, the game's 2D layer (depth bias >= 1000) and anything drawn with ZFUNC ALWAYS.
    s.is2D = g_hud2D || GameHudLayer() || (s.ztest && s.zfunc == GL_ALWAYS) || (!s.ztest && !s.zwrite);
    s.mips = g_cfg.mipmaps && !s.is2D && t && t->mips && t->kind == 1;
    s.shadow = false;
}

// ------------------------------------------------------------------ model smoothing
// The game sends every polygon already projected (screen x/y, z, 1/z) and lit (vertex colours), one
// fan per polygon. The view-space position is rebuilt from that: Z = 1/rhw, X = (x - 320) * Z / f,
// Y = (y - 240) * Z / f, with f the game's focal length. Corners of different polygons at exactly
// the same projected position are the same model vertex.
struct V3 { float x, y, z; };
inline V3 operator+(V3 a, V3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
inline V3 operator-(V3 a, V3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
inline V3 operator*(V3 a, float k) { return { a.x * k, a.y * k, a.z * k }; }
inline float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 Cross(V3 a, V3 b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
inline V3 Norm(V3 a) { float l = sqrtf(Dot(a, a)); return l > 1e-20f ? a * (1.0f / l) : V3{ 0, 0, 0 }; }

float s_focal = 400.0f;
inline V3 ViewPos(const TLVertex& v) {
    float z = v.rhw > 0 ? 1.0f / v.rhw : 1.0f;
    return { (v.sx - 320.0f) * z / s_focal, (v.sy - 240.0f) * z / s_focal, z };
}
inline TLVertex Project(const TLVertex& lin, V3 p, float zLin) {
    TLVertex o = lin;
    if (p.z < 1e-3f) p.z = 1e-3f;
    o.sx = 320.0f + p.x * s_focal / p.z;
    o.sy = 240.0f + p.y * s_focal / p.z;
    o.rhw = 1.0f / p.z;
    o.sz = zLin > 0 ? lin.sz * (p.z / zLin) : lin.sz;
    return o;
}
inline uint32_t LerpColor3(uint32_t a, uint32_t b, uint32_t c, float u, float v, float w) {
    uint32_t r = 0;
    for (int s = 0; s < 32; s += 8) {
        float x = ((a >> s) & 255) * u + ((b >> s) & 255) * v + ((c >> s) & 255) * w + 0.5f;
        r |= (uint32_t)(x < 0 ? 0 : x > 255 ? 255 : x) << s;
    }
    return r;
}
inline float Chroma(uint32_t c, int ch) {
    float r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255, m = fmaxf(fmaxf(r, g), fmaxf(b, 1.0f));
    return (ch == 0 ? r : ch == 1 ? g : b) / m;
}

// Per corner of every 3D triangle in the segment: smoothed normal and whether the vertex is a crease.
struct Corner { V3 n; bool crease; };
std::vector<Corner> s_corners;
std::vector<V3> s_faceN;
struct Key { uint32_t x, y, w; uint32_t idx; };

void SmoothSegment(bool colors) {
    const size_t nv = s_segVerts.size();
    s_corners.assign(nv, Corner{ { 0, 0, 0 }, false });
    s_faceN.assign(nv / 3, V3{ 0, 0, 0 });
    std::vector<uint8_t> use(nv / 3, 0);
    std::vector<Key> keys;
    keys.reserve(nv);
    for (const Batch& b : s_seg) {
        if (b.st.is2D || b.st.shadow || !b.st.ztest) continue;
        for (uint32_t t = b.first / 3; t < (b.first + b.count) / 3; t++) {
            const TLVertex* v = &s_segVerts[t * 3];
            if (v[0].rhw <= 0 || v[1].rhw <= 0 || v[2].rhw <= 0) continue;
            V3 a = ViewPos(v[0]), bb = ViewPos(v[1]), c = ViewPos(v[2]);
            V3 n = Cross(bb - a, c - a);
            if (Dot(n, n) < 1e-12f) continue;
            s_faceN[t] = Norm(n);
            use[t] = 1;
            for (int k = 0; k < 3; k++) {
                uint32_t bx, by, bw;
                memcpy(&bx, &v[k].sx, 4); memcpy(&by, &v[k].sy, 4); memcpy(&bw, &v[k].rhw, 4);
                keys.push_back({ bx, by, bw, t * 3 + k });
            }
        }
    }
    std::sort(keys.begin(), keys.end(), [](const Key& a, const Key& b) {
        return a.x != b.x ? a.x < b.x : a.y != b.y ? a.y < b.y : a.w != b.w ? a.w < b.w : a.idx < b.idx;
    });
    const float cosCrease = cosf(g_cfg.smooth_angle * 3.14159265f / 180.0f);
    std::vector<uint32_t> newColor;
    if (colors) { newColor.resize(nv); for (size_t i = 0; i < nv; i++) newColor[i] = s_segVerts[i].color; }
    size_t i = 0;
    while (i < keys.size()) {
        size_t j = i + 1;
        while (j < keys.size() && keys[j].x == keys[i].x && keys[j].y == keys[i].y && keys[j].w == keys[i].w) j++;
        // Corner angle weights and the crease test for this shared vertex.
        bool crease = false;
        for (size_t a = i; a < j && !crease; a++)
            for (size_t b = a + 1; b < j; b++)
                if (Dot(s_faceN[keys[a].idx / 3], s_faceN[keys[b].idx / 3]) < cosCrease) { crease = true; break; }
        for (size_t a = i; a < j; a++) {
            uint32_t ca = keys[a].idx;
            V3 na = s_faceN[ca / 3];
            V3 sum = { 0, 0, 0 };
            float cr = 0, cg = 0, cb = 0, sr = 0, sg = 0, sb = 0, wsum = 0;
            uint32_t colA = s_segVerts[ca].color;
            for (size_t b = i; b < j; b++) {
                uint32_t cbi = keys[b].idx;
                V3 nb = s_faceN[cbi / 3];
                if (Dot(na, nb) < cosCrease) continue;
                const TLVertex* t = &s_segVerts[cbi / 3 * 3];
                int k = cbi % 3;
                V3 p = ViewPos(t[k]), e1 = Norm(ViewPos(t[(k + 1) % 3]) - p), e2 = Norm(ViewPos(t[(k + 2) % 3]) - p);
                float ang = acosf(fmaxf(-1.0f, fminf(1.0f, Dot(e1, e2))));
                sum = sum + nb * ang;
                if (!colors) continue;
                // Only polygons of the same material (same hue) share their lighting.
                uint32_t colB = t[k].color;
                if (fabsf(Chroma(colA, 0) - Chroma(colB, 0)) + fabsf(Chroma(colA, 1) - Chroma(colB, 1)) +
                        fabsf(Chroma(colA, 2) - Chroma(colB, 2)) > 0.25f || ((colA ^ colB) >> 24) != 0)
                    continue;
                cr += ((colB >> 16) & 255) * ang; cg += ((colB >> 8) & 255) * ang; cb += (colB & 255) * ang;
                uint32_t sp = t[k].specular;
                sr += ((sp >> 16) & 255) * ang; sg += ((sp >> 8) & 255) * ang; sb += (sp & 255) * ang;
                wsum += ang;
            }
            s_corners[ca].n = Norm(sum);
            s_corners[ca].crease = crease;
            if (colors && wsum > 0) {
                auto c8 = [](float v) { return (uint32_t)(v < 0 ? 0 : v > 255 ? 255 : v + 0.5f); };
                newColor[ca] = (colA & 0xff000000u) | (c8(cr / wsum) << 16) | (c8(cg / wsum) << 8) | c8(cb / wsum);
                uint32_t spA = s_segVerts[ca].specular;
                s_segVerts[ca].specular = (spA & 0xff000000u) | (c8(sr / wsum) << 16) | (c8(sg / wsum) << 8) | c8(sb / wsum);
            }
        }
        i = j;
    }
    if (colors) for (size_t k = 0; k < nv; k++) s_segVerts[k].color = newColor[k];
    // Triangles that were not part of a model keep their face normal and stay flat.
    for (size_t t = 0; t < nv / 3; t++)
        for (int k = 0; k < 3; k++)
            if (Dot(s_corners[t * 3 + k].n, s_corners[t * 3 + k].n) < 0.5f) { s_corners[t * 3 + k].n = s_faceN[t]; s_corners[t * 3 + k].crease = true; }
}

// PN triangles (Vlachos et al. 2001): each 3D triangle becomes a cubic patch through its corners
// with their smoothed normals, split into (level + 1)^2 triangles. Edges that touch a crease vertex
// stay straight, so hard edges and boxes keep their shape and neighbouring patches never crack.
void SubdivideSegment(int level) {
    const int n = level + 1;
    std::vector<TLVertex> out;
    std::vector<Batch> segOut;
    out.reserve(s_segVerts.size() * n * n);
    std::vector<TLVertex> grid((n + 1) * (n + 2) / 2);
    for (const Batch& b : s_seg) {
        Batch nb = b;
        nb.first = (uint32_t)out.size();
        bool sub = !b.st.is2D && !b.st.shadow && b.st.ztest;
        for (uint32_t t = b.first / 3; t < (b.first + b.count) / 3; t++) {
            const TLVertex* v = &s_segVerts[t * 3];
            const Corner* c = &s_corners[t * 3];
            float area = fabsf((v[1].sx - v[0].sx) * (v[2].sy - v[0].sy) - (v[2].sx - v[0].sx) * (v[1].sy - v[0].sy));
            bool flat = c[0].crease && c[1].crease && c[2].crease;
            if (!sub || flat || area < 24.0f || v[0].rhw <= 0 || v[1].rhw <= 0 || v[2].rhw <= 0) {
                out.insert(out.end(), v, v + 3);
                continue;
            }
            V3 P[3] = { ViewPos(v[0]), ViewPos(v[1]), ViewPos(v[2]) };
            V3 N[3] = { c[0].n, c[1].n, c[2].n };
            // Edge control points: b[i][j] near corner i on the edge to corner j.
            V3 e[3][3];
            for (int a = 0; a < 3; a++)
                for (int bj = 0; bj < 3; bj++) {
                    if (a == bj) continue;
                    bool straight = c[a].crease || c[bj].crease;
                    float w = straight ? 0.0f : Dot(P[bj] - P[a], N[a]);
                    e[a][bj] = (P[a] * 2.0f + P[bj] - N[a] * w) * (1.0f / 3.0f);
                }
            V3 E = (e[0][1] + e[1][0] + e[1][2] + e[2][1] + e[2][0] + e[0][2]) * (1.0f / 6.0f);
            V3 Vc = (P[0] + P[1] + P[2]) * (1.0f / 3.0f);
            V3 b111 = E + (E - Vc) * 0.5f;
            // Evaluate the patch on a grid: barycentric (u, v, w) = (i/n, j/n, (n-i-j)/n).
            int gi = 0;
            for (int i = 0; i <= n; i++)
                for (int j = 0; j <= n - i; j++, gi++) {
                    float u = (float)i / n, vv = (float)j / n, w = 1.0f - u - vv;
                    V3 pos = P[0] * (u * u * u) + P[1] * (vv * vv * vv) + P[2] * (w * w * w) +
                             e[0][1] * (3 * u * u * vv) + e[1][0] * (3 * u * vv * vv) + e[1][2] * (3 * vv * vv * w) +
                             e[2][1] * (3 * vv * w * w) + e[2][0] * (3 * u * w * w) + e[0][2] * (3 * u * u * w) +
                             b111 * (6 * u * vv * w);
                    TLVertex lin;
                    // Attributes are linear in view space (what a perspective-correct rasteriser does).
                    float zLin = P[0].z * u + P[1].z * vv + P[2].z * w;
                    lin.sx = 0; lin.sy = 0;
                    lin.sz = v[0].sz * u + v[1].sz * vv + v[2].sz * w;
                    lin.rhw = 1.0f / zLin;
                    lin.tu = v[0].tu * u + v[1].tu * vv + v[2].tu * w;
                    lin.tv = v[0].tv * u + v[1].tv * vv + v[2].tv * w;
                    lin.color = LerpColor3(v[0].color, v[1].color, v[2].color, u, vv, w);
                    lin.specular = LerpColor3(v[0].specular, v[1].specular, v[2].specular, u, vv, w);
                    grid[gi] = Project(lin, pos, zLin);
                    if (i == n) grid[gi] = v[0];
                    else if (j == n) grid[gi] = v[1];
                    else if (i == 0 && j == 0) grid[gi] = v[2];
                }
            auto at = [&](int i, int j) -> const TLVertex& {
                int idx = 0;
                for (int k = 0; k < i; k++) idx += n + 1 - k;
                return grid[idx + j];
            };
            // Same winding as the original (v0, v1, v2).
            for (int i = 0; i < n; i++)
                for (int j = 0; j < n - i; j++) {
                    out.push_back(at(i + 1, j)); out.push_back(at(i, j + 1)); out.push_back(at(i, j));
                    if (j < n - i - 1) { out.push_back(at(i + 1, j)); out.push_back(at(i + 1, j + 1)); out.push_back(at(i, j + 1)); }
                }
        }
        nb.count = (uint32_t)out.size() - nb.first;
        if (nb.count) segOut.push_back(nb);
    }
    s_segVerts.swap(out);
    s_seg.swap(segOut);
}

// ------------------------------------------------------------------ frame recording (frame smoothing)
struct RecOp { int type; DrawState st; uint32_t first, count; bool clrColor, clrDepth; uint32_t argb; float z; float cx, cy; };
struct FrameRec { std::vector<RecOp> ops; std::vector<TLVertex> verts; bool ok = true; DWORD time = 0; };
FrameRec s_rec[2];        // [0] = frame being drawn / last presented, [1] = the one before
std::vector<float> s_vel; // per vertex of s_rec[0]: dx, dy per game frame (2 floats per vertex)
bool s_recording = false;
std::vector<unsigned> s_frameTex;   // textures drawn in the current frame
void RecordTexUpload(unsigned tex) {
    if (!s_recording || !tex) return;
    for (unsigned t : s_frameTex) if (t == tex) { s_rec[0].ok = false; return; }
}

// ------------------------------------------------------------------ frame smoothing (experimental)
// The game draws and presents 25 frames per second. With frame_smoothing on, every frame of a race
// is recorded (after smoothing/subdivision) and matched triangle by triangle against the frame
// before; between the game's frames the last frame is drawn again with each triangle moved on by its
// screen motion per frame times the time since (extrapolation: no added input lag). Triangles are
// matched by draw state, texture coordinates and colour, choosing among equal ones the one nearest
// to where the overall screen motion predicts it. HUD and unmatched triangles stay put.
static bool s_newFrame = false;      // presented; next draw starts a new recording
static bool s_haveVel = false;
static double s_lastGameFrame = 0, s_frameDt = 40.0, s_lastSwap = 0;
static double s_refresh = 60.0;
static double NowMs() {
    static LARGE_INTEGER f = {};
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
}
static void RecBegin() {
    if (!s_newFrame) return;
    s_newFrame = false;
    s_haveVel = false;
    std::swap(s_rec[0], s_rec[1]);
    s_rec[0].ops.clear();
    s_rec[0].verts.clear();
    s_rec[0].ok = true;
    s_frameTex.clear();
}
struct TriKey { uint64_t k; uint32_t tri; float cx, cy; };
static uint64_t StateKey(const DrawState& st) {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&h](uint64_t v) { h ^= v; h *= 1099511628211ull; };
    mix((uintptr_t)st.texId); mix(st.tex); mix(st.texMode); mix(st.blend * 2 + st.shadow); mix(st.src); mix(st.dst); mix(st.ztest);
    return h;
}
static void ComputeVelocities() {
    FrameRec& cur = s_rec[0];
    FrameRec& prev = s_rec[1];
    s_vel.assign(cur.verts.size() * 2, 0.0f);
    s_haveVel = false;
    if (!cur.ok || !prev.ok || prev.verts.empty() || cur.verts.empty()) return;
    auto collect = [](const FrameRec& r, std::vector<TriKey>& out) {
        out.clear();
        for (const RecOp& op : r.ops) {
            if (op.type != 0 || op.st.is2D) continue;
            uint64_t sk = StateKey(op.st);
            for (uint32_t t = op.first; t + 2 < op.first + op.count; t += 3) {
                const TLVertex* v = &r.verts[t];
                uint64_t h = sk;
                for (int k = 0; k < 3; k++) {
                    uint32_t a, b;
                    memcpy(&a, &v[k].tu, 4); memcpy(&b, &v[k].tv, 4);
                    h = (h ^ a) * 1099511628211ull; h = (h ^ b) * 1099511628211ull;
                    h = (h ^ (v[k].color & 0xffffff)) * 1099511628211ull;
                }
                out.push_back({ h, t, (v[0].sx + v[1].sx + v[2].sx) / 3, (v[0].sy + v[1].sy + v[2].sy) / 3 });
            }
        }
        std::sort(out.begin(), out.end(), [](const TriKey& a, const TriKey& b) { return a.k < b.k || (a.k == b.k && a.tri < b.tri); });
    };
    static std::vector<TriKey> pk, ck;
    collect(prev, pk);
    collect(cur, ck);
    // Pass 1: triangles that are unique in both frames give the overall motion (median).
    std::vector<float> mx, my;
    size_t i = 0, j = 0;
    while (i < ck.size() && j < pk.size()) {
        if (ck[i].k < pk[j].k) { i++; continue; }
        if (pk[j].k < ck[i].k) { j++; continue; }
        size_t i2 = i, j2 = j;
        while (i2 < ck.size() && ck[i2].k == ck[i].k) i2++;
        while (j2 < pk.size() && pk[j2].k == pk[j].k) j2++;
        if (i2 - i == 1 && j2 - j == 1) { mx.push_back(ck[i].cx - pk[j].cx); my.push_back(ck[i].cy - pk[j].cy); }
        i = i2; j = j2;
    }
    float medX = 0, medY = 0;
    if (!mx.empty()) {
        std::nth_element(mx.begin(), mx.begin() + mx.size() / 2, mx.end());
        std::nth_element(my.begin(), my.begin() + my.size() / 2, my.end());
        medX = mx[mx.size() / 2]; medY = my[my.size() / 2];
    }
    // Pass 2: every triangle takes the equal one nearest to where the overall motion puts it.
    int matched = 0;
    i = j = 0;
    std::vector<uint8_t> used;
    while (i < ck.size() && j < pk.size()) {
        if (ck[i].k < pk[j].k) { i++; continue; }
        if (pk[j].k < ck[i].k) { j++; continue; }
        size_t i2 = i, j2 = j;
        while (i2 < ck.size() && ck[i2].k == ck[i].k) i2++;
        while (j2 < pk.size() && pk[j2].k == pk[j].k) j2++;
        used.assign(j2 - j, 0);
        size_t cands = j2 - j;
        for (size_t a = i; a < i2; a++) {
            float ex = ck[a].cx - medX, ey = ck[a].cy - medY;
            float best = 48.0f * 48.0f;
            size_t bi = (size_t)-1;
            for (size_t b = 0; b < cands; b++) {
                if (used[b]) continue;
                float dx = pk[j + b].cx - ex, dy = pk[j + b].cy - ey, d = dx * dx + dy * dy;
                if (d < best) { best = d; bi = b; }
            }
            if (bi == (size_t)-1) continue;
            used[bi] = 1;
            const TLVertex* cv = &cur.verts[ck[a].tri];
            const TLVertex* pv = &prev.verts[pk[j + bi].tri];
            for (int k = 0; k < 3; k++) {
                float vx = cv[k].sx - pv[k].sx, vy = cv[k].sy - pv[k].sy;
                if (fabsf(vx) > 80 || fabsf(vy) > 80) { vx = medX; vy = medY; }
                s_vel[(ck[a].tri + k) * 2] = vx;
                s_vel[(ck[a].tri + k) * 2 + 1] = vy;
            }
            matched++;
        }
        i = i2; j = j2;
    }
    s_haveVel = matched > 0;
    static int logged = 0;
    if (logged < 3 && matched) {
        logged++;
        Log("frame smoothing: %d of %u triangles matched, screen motion %.1f,%.1f per frame, game frame %.1f ms, display %.0f Hz",
            matched, (unsigned)ck.size(), (double)medX, (double)medY, s_frameDt, s_refresh);
    }
}
void DrawBatchList(const std::vector<Batch>& seg, const std::vector<TLVertex>& verts) {
    if (seg.empty()) return;
    BindScene();
    glBindVertexArray(s_vao);
    glBindBuffer(GL_ARRAY_BUFFER, s_vbo);
    glBufferData(GL_ARRAY_BUFFER, verts.size() * sizeof(TLVertex), verts.data(), GL_STREAM_DRAW);
    for (const Batch& b : seg) {
        ApplyState(b.st);
        glDrawArrays(GL_TRIANGLES, (GLint)b.first, (GLsizei)b.count);
    }
}

void FlushBatch() {
    if (s_seg.empty()) return;
    if (g_cfg.smooth_shading || g_cfg.subdivision) {
        s_focal = GameFocalLength();
        SmoothSegment(g_cfg.smooth_shading);
        if (g_cfg.subdivision) SubdivideSegment(g_cfg.subdivision);
    }
    DrawBatchList(s_seg, s_segVerts);
    if (s_recording) {
        RecBegin();
        FrameRec& r = s_rec[0];
        uint32_t base = (uint32_t)r.verts.size();
        r.verts.insert(r.verts.end(), s_segVerts.begin(), s_segVerts.end());
        for (const Batch& b : s_seg) {
            RecOp op = {};
            op.type = 0; op.st = b.st; op.first = base + b.first; op.count = b.count;
            r.ops.push_back(op);
            if (b.st.tex) s_frameTex.push_back(b.st.tex);
        }
    }
    s_seg.clear();
    s_segVerts.clear();
}

void PushTri(const TLVertex& a, const TLVertex& b, const TLVertex& c) {
    s_segVerts.push_back(a);
    s_segVerts.push_back(b);
    s_segVerts.push_back(c);
    s_seg.back().count += 3;
}

// Soft shadows: the game's shadows are flat polygons blended dark over the floor. A draw counts as
// a shadow when it is 3D, alpha blended (SRCALPHA, INVSRCALPHA), and every vertex is dark and partly
// transparent. Logged so a shadow the test misses can be found in mmv3.log.
bool IsShadowDraw(const DrawState& st, const TLVertex* v, DWORD n) {
    if (!s_hasShadow || st.is2D || !st.blend || st.src != GL_SRC_ALPHA || st.dst != GL_ONE_MINUS_SRC_ALPHA) return false;
    // Textured shadows (a dark blob texture) count too, as long as the vertex colour is dark.
    for (DWORD i = 0; i < n; i++) {
        uint32_t c = v[i].color;
        uint32_t a = c >> 24, r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
        if (a < 8 || a > 247 || r > 80 || g > 80 || b > 80) return false;
    }
    static int logged = 0;
    if (logged < 6) {
        logged++;
        Log("soft shadows: shadow polygon (%lu vertices, colour %08lx, %s)", n, (unsigned long)v[0].color,
            st.texMode ? "textured" : "untextured");
    }
    return true;
}

bool s_shotPending = false;

// Saves the presented frame as mmv3_NNN.bmp next to MICRO.EXE (F12).
void SaveScreenshot() {
    int w = s_winW, h = s_winH;
    std::vector<uint8_t> px((size_t)w * h * 3);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glReadBuffer(GL_BACK);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_BGR, GL_UNSIGNED_BYTE, px.data());
    char exe[MAX_PATH];
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    char* slash = strrchr(exe, '\\');
    if (slash) slash[1] = 0;
    char path[MAX_PATH + 32];
    FILE* f = nullptr;
    for (int i = 0; i < 1000 && !f; i++) {
        snprintf(path, sizeof(path), "%smmv3_%03d.bmp", exe, i);
        if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) f = fopen(path, "wb");
    }
    if (!f) { Log("screenshot: could not create a file"); return; }
    int rowBytes = (w * 3 + 3) & ~3;
    BITMAPFILEHEADER fh = {};
    BITMAPINFOHEADER ih = {};
    fh.bfType = 0x4d42;
    fh.bfOffBits = sizeof(fh) + sizeof(ih);
    fh.bfSize = fh.bfOffBits + rowBytes * h;
    ih.biSize = sizeof(ih); ih.biWidth = w; ih.biHeight = h; ih.biPlanes = 1; ih.biBitCount = 24;
    ih.biCompression = BI_RGB;
    fwrite(&fh, sizeof(fh), 1, f);
    fwrite(&ih, sizeof(ih), 1, f);
    static const uint8_t pad[3] = {};
    for (int y = 0; y < h; y++) {
        fwrite(px.data() + (size_t)y * w * 3, 1, (size_t)w * 3, f);
        fwrite(pad, 1, rowBytes - w * 3, f);
    }
    fclose(f);
    Log("screenshot saved: %s", path);
}

LRESULT CALLBACK PortWndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_KEYDOWN:
        if (wp == VK_F12) s_shotPending = true;
        break;
    case WM_SYSKEYDOWN:
        if (wp == VK_RETURN && (lp & (1 << 29))) { R::ToggleFullscreen(); return 0; }
        break;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) { SetCursor(nullptr); return TRUE; }
        break;
    case WM_ERASEBKGND:
        return 1;
    }
    return CallWindowProcA(s_gameWndProc, h, msg, wp, lp);
}

void ApplyWindowMode(HWND h) {
    if (s_fullscreen) {
        HMONITOR mon = MonitorFromWindow(h, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO mi = { sizeof(mi) };
        GetMonitorInfoA(mon, &mi);
        SetWindowLongA(h, GWL_STYLE, WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN);
        SetWindowLongA(h, GWL_EXSTYLE, WS_EX_APPWINDOW);
        SetWindowPos(h, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top,
                     mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    } else {
        DWORD style = WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN;
        RECT r = { 0, 0, g_cfg.window_width, g_cfg.window_height };
        AdjustWindowRectEx(&r, style, FALSE, WS_EX_APPWINDOW);
        int w = r.right - r.left, hh = r.bottom - r.top;
        int x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2, y = (GetSystemMetrics(SM_CYSCREEN) - hh) / 2;
        if (x < 0) x = 0;
        if (y < 0) y = 0;
        SetWindowLongA(h, GWL_STYLE, style);
        SetWindowLongA(h, GWL_EXSTYLE, WS_EX_APPWINDOW);
        SetWindowPos(h, HWND_NOTOPMOST, x, y, w, hh, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    }
}

} // namespace

// ====================================================================== public
namespace R {

HWND Window() { return s_hwnd; }
bool Ready() { return s_ready; }

void SetupWindow(HWND hwnd) {
    if (!hwnd) return;
    static bool first = true;
    if (first) { s_fullscreen = g_cfg.fullscreen; first = false; }
    if (!s_gameWndProc) {
        s_gameWndProc = (WNDPROC)GetWindowLongA(hwnd, GWL_WNDPROC);
        SetWindowLongA(hwnd, GWL_WNDPROC, (LONG)PortWndProc);
    }
    ApplyWindowMode(hwnd);
}

void ToggleFullscreen() {
    s_fullscreen = !s_fullscreen;
    if (s_hwnd) ApplyWindowMode(s_hwnd);
}

bool IsFullscreen() { return s_fullscreen; }

void SetFullscreen(bool on) {
    if (on != s_fullscreen) ToggleFullscreen();
}

void ApplyWindowSize() {
    if (s_hwnd && !s_fullscreen) ApplyWindowMode(s_hwnd);
}

void MonitorSize(int& w, int& h) {
    w = h = 0;
    HMONITOR mon = s_hwnd ? MonitorFromWindow(s_hwnd, MONITOR_DEFAULTTOPRIMARY) : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi = { sizeof(mi) };
    if (!GetMonitorInfoA(mon, &mi)) return;
    w = mi.rcMonitor.right - mi.rcMonitor.left;
    h = mi.rcMonitor.bottom - mi.rcMonitor.top;
}

bool Init(HWND hwnd) {
    if (s_ready) return true;
    if (!hwnd) return false;
    s_hwnd = hwnd;
    // Window and taskbar icon: the MMV3 icon built into ddraw.dll (resource 101, res/mmv3.ico).
    {
        HMODULE self = nullptr;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)&Init, &self);
        HICON big = (HICON)LoadImageA(self, MAKEINTRESOURCEA(101), IMAGE_ICON, GetSystemMetrics(SM_CXICON),
                                      GetSystemMetrics(SM_CYICON), 0);
        HICON small = (HICON)LoadImageA(self, MAKEINTRESOURCEA(101), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                        GetSystemMetrics(SM_CYSMICON), 0);
        if (big) { SendMessageA(hwnd, WM_SETICON, ICON_BIG, (LPARAM)big); SetClassLongPtrA(hwnd, GCLP_HICON, (LONG_PTR)big); }
        if (small) { SendMessageA(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)small); SetClassLongPtrA(hwnd, GCLP_HICONSM, (LONG_PTR)small); }
        Log("window icon: %s", big && small ? "V3 logo set" : "could not load the icon resource");
    }
    // Render into our own child window: the game window's pixel format may already be set (or not
    // settable) and its class lacks CS_OWNDC. The child is disabled so input still goes to the game.
    static bool registered = false;
    HINSTANCE inst = GetModuleHandleA(nullptr);
    if (!registered) {
        WNDCLASSA wc = {};
        wc.style = CS_OWNDC | CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = DefWindowProcA;
        wc.hInstance = inst;
        wc.lpszClassName = "mmv3GL";
        wc.hCursor = nullptr;
        RegisterClassA(&wc);
        registered = true;
    }
    RECT crc;
    GetClientRect(hwnd, &crc);
    s_glWnd = CreateWindowExA(0, "mmv3GL", "", WS_CHILD | WS_VISIBLE | WS_DISABLED | WS_CLIPSIBLINGS,
                              0, 0, crc.right - crc.left, crc.bottom - crc.top, hwnd, nullptr, inst, nullptr);
    if (!s_glWnd) { Log("CreateWindow(GL child) failed (%lu)", GetLastError()); return false; }
    s_hdc = GetDC(s_glWnd);
    PIXELFORMATDESCRIPTOR pfd = {};
    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;
    pfd.iLayerType = PFD_MAIN_PLANE;
    int fmt = ChoosePixelFormat(s_hdc, &pfd);
    if (!fmt || !SetPixelFormat(s_hdc, fmt, &pfd)) {
        Log("SetPixelFormat failed (%lu)", GetLastError());
        return false;
    }
    HGLRC legacy = wglCreateContext(s_hdc);
    if (!legacy || !wglMakeCurrent(s_hdc, legacy)) {
        Log("wglCreateContext failed (%lu)", GetLastError());
        return false;
    }
    auto createAttribs = (PFNWGLCREATECONTEXTATTRIBSARBPROC)wglGetProcAddress("wglCreateContextAttribsARB");
    if (createAttribs) {
        const int attribs[] = { WGL_CONTEXT_MAJOR_VERSION_ARB, 3, WGL_CONTEXT_MINOR_VERSION_ARB, 3,
                                WGL_CONTEXT_PROFILE_MASK_ARB, WGL_CONTEXT_CORE_PROFILE_BIT_ARB, 0 };
        HGLRC core = createAttribs(s_hdc, nullptr, attribs);
        if (core) {
            wglMakeCurrent(nullptr, nullptr);
            wglDeleteContext(legacy);
            wglMakeCurrent(s_hdc, core);
            s_ctx = core;
        }
    }
    if (!s_ctx) { s_ctx = legacy; Log("using legacy GL context"); }
    Log("GL_VENDOR=%s GL_RENDERER=%s GL_VERSION=%s", (const char*)glGetString(GL_VENDOR),
        (const char*)glGetString(GL_RENDERER), (const char*)glGetString(GL_VERSION));
    if (!GLLoadFunctions()) {
        MessageBoxA(hwnd, "OpenGL 3.3 is required by MMV3.", "MMV3", MB_ICONERROR);
        return false;
    }
    auto swapInterval = (PFNWGLSWAPINTERVALEXTPROC)wglGetProcAddress("wglSwapIntervalEXT");
    if (swapInterval) swapInterval(g_cfg.vsync ? 1 : 0);

    s_sceneProg = Link(kSceneVS, kSceneFS, "scene");
    s_indexedProg = Link(kFullscreenVS, kIndexedFS, "indexed");
    s_blitProg = Link(kFullscreenVS, kBlitFS, "blit");
    if (!s_sceneProg || !s_indexedProg || !s_blitProg) return false;
    su.map = glGetUniformLocation(s_sceneProg, "uMap");
    su.texMode = glGetUniformLocation(s_sceneProg, "uTexMode");
    su.tex = glGetUniformLocation(s_sceneProg, "uTex");
    su.pal = glGetUniformLocation(s_sceneProg, "uPal");
    su.linear = glGetUniformLocation(s_sceneProg, "uLinear");
    su.colorKey = glGetUniformLocation(s_sceneProg, "uColorKey");
    su.keyIndex = glGetUniformLocation(s_sceneProg, "uKeyIndex");
    su.keyInAlpha = glGetUniformLocation(s_sceneProg, "uKeyInAlpha");
    su.texAlpha = glGetUniformLocation(s_sceneProg, "uTexAlpha");
    su.spec = glGetUniformLocation(s_sceneProg, "uSpecular");
    su.alphaTest = glGetUniformLocation(s_sceneProg, "uAlphaTest");
    su.alphaRef = glGetUniformLocation(s_sceneProg, "uAlphaRef");
    su.alphaKill = glGetUniformLocation(s_sceneProg, "uAlphaKill");
    su.is2D = glGetUniformLocation(s_sceneProg, "uIs2D");
    su.clampUV = glGetUniformLocation(s_sceneProg, "uClampUV");
    su.shadow = glGetUniformLocation(s_sceneProg, "uShadow");
    {
        float a = 1.0f;
        while (glGetError() != GL_NO_ERROR) {}
        glGetFloatv(0x84FF /* GL_MAX_TEXTURE_MAX_ANISOTROPY */, &a);
        s_maxAniso = (glGetError() == GL_NO_ERROR && a >= 1.0f) ? a : 1.0f;
        int ms = 1;
        glGetIntegerv(GL_MAX_SAMPLES, &ms);
        s_maxSamples = ms < 1 ? 1 : ms > 8 ? 8 : ms;
        Log("GPU limits: anisotropic filtering %.0fx, MSAA %dx", (double)s_maxAniso, s_maxSamples);
    }
    glUseProgram(s_sceneProg);
    glUniform1i(su.tex, 0);
    glUniform1i(su.pal, 1);
    glUseProgram(s_indexedProg);
    glUniform1i(glGetUniformLocation(s_indexedProg, "uTex"), 0);
    glUniform1i(glGetUniformLocation(s_indexedProg, "uPal"), 1);

    glGenVertexArrays(1, &s_vao);
    glGenBuffers(1, &s_vbo);
    glBindVertexArray(s_vao);
    glBindBuffer(GL_ARRAY_BUFFER, s_vbo);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(TLVertex), (void*)0);
    glEnableVertexAttribArray(1);   // D3DCOLOR is BGRA in memory
    glVertexAttribPointer(1, GL_BGRA, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(TLVertex), (void*)16);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, GL_BGRA, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(TLVertex), (void*)20);
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(TLVertex), (void*)24);
    glGenVertexArrays(1, &s_fsVao);
    glEnable(GL_DEPTH_CLAMP);
    glFrontFace(GL_CCW);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

    // Direct3D 5 default render states
    memset(s_rs, 0, sizeof(s_rs));
    s_rs[D3DRENDERSTATE_TEXTUREPERSPECTIVE] = 1;
    s_rs[D3DRENDERSTATE_ZENABLE] = 1;
    s_rs[D3DRENDERSTATE_FILLMODE] = D3DFILL_SOLID;
    s_rs[D3DRENDERSTATE_SHADEMODE] = D3DSHADE_GOURAUD;
    s_rs[D3DRENDERSTATE_ZWRITEENABLE] = 1;
    s_rs[D3DRENDERSTATE_TEXTUREMAG] = D3DFILTER_NEAREST;
    s_rs[D3DRENDERSTATE_TEXTUREMIN] = D3DFILTER_NEAREST;
    s_rs[D3DRENDERSTATE_SRCBLEND] = D3DBLEND_ONE;
    s_rs[D3DRENDERSTATE_DESTBLEND] = D3DBLEND_ZERO;
    s_rs[D3DRENDERSTATE_TEXTUREMAPBLEND] = D3DTBLEND_MODULATE;
    s_rs[D3DRENDERSTATE_CULLMODE] = D3DCULL_CCW;
    s_rs[D3DRENDERSTATE_ZFUNC] = D3DCMP_LESSEQUAL;
    s_rs[D3DRENDERSTATE_ALPHAFUNC] = D3DCMP_ALWAYS;

    LoadPostChain();
    {
        DEVMODEA dm = {};
        dm.dmSize = sizeof(dm);
        if (EnumDisplaySettingsA(nullptr, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency >= 30 && dm.dmDisplayFrequency <= 500)
            s_refresh = dm.dmDisplayFrequency;
    }
    s_ready = true;
    UpdateGeometry();
    BindScene();
    ClearScene(true, 0, true, 1.0f);
    Log("renderer ready");
    return true;
}

void UploadRGBA(GLTexture& t, int w, int h, const uint32_t* rgba, bool mips) {
    if (!s_ready) return;
    FlushBatch();   // drawn segments may still use the old contents
    RecordTexUpload(t.tex);
    if (!t.tex) glGenTextures(1, &t.tex);
    glBindTexture(GL_TEXTURE_2D, t.tex);
    if (t.w != w || t.h != h || t.kind != 1) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    }
    if (mips) glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, mips ? 1000 : 0);
    t.w = w; t.h = h; t.kind = 1; t.mips = mips;
}

void UploadIndexed(GLTexture& t, int w, int h, const uint8_t* idx, int pitch) {
    if (!s_ready) return;
    FlushBatch();
    RecordTexUpload(t.tex);
    t.mips = false;
    if (!t.tex) glGenTextures(1, &t.tex);
    glBindTexture(GL_TEXTURE_2D, t.tex);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, pitch);
    if (t.w != w || t.h != h || t.kind != 2) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, w, h, 0, GL_RED, GL_UNSIGNED_BYTE, idx);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RED, GL_UNSIGNED_BYTE, idx);
    }
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    t.w = w; t.h = h; t.kind = 2;
}

unsigned PaletteTexture(const PALETTEENTRY* pal, unsigned& tex, uint32_t& uploaded, uint32_t version) {
    if (!s_ready) return 0;
    if (tex && uploaded == version) return tex;
    FlushBatch();
    RecordTexUpload(tex);
    uint32_t rgba[256];
    for (int i = 0; i < 256; i++)
        rgba[i] = pal[i].peRed | (pal[i].peGreen << 8) | (pal[i].peBlue << 16) | 0xff000000u;
    if (!tex) {
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 256, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    } else {
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    }
    uploaded = version;
    return tex;
}

void DeleteTexture(GLTexture& t) {
    if (t.tex && s_ready) {
        if (s_boundTex == &t) { s_boundTex = nullptr; s_boundId = nullptr; }
        FlushBatch();
        glDeleteTextures(1, &t.tex);
    }
    t = GLTexture();
}

void SetRenderState(DWORD st, DWORD v) {
    if (st < 64) s_rs[st] = v;
    if (st == D3DRENDERSTATE_SHADEMODE && v == D3DSHADE_FLAT) LOG_ONCE("flat shading requested (rendered gouraud)");
}

DWORD GetRenderState(DWORD st) { return st < 64 ? s_rs[st] : 0; }

void BindTexture(const GLTexture* t, unsigned pal, const void* id) {
    s_boundTex = t;
    s_boundPal = pal;
    s_boundId = id;
}

void DrawPrimitive(DWORD prim, const TLVertex* v, DWORD n) {
    if (!s_ready || !v) return;
    // Widescreen races: HUD sprites in the left/right third of the 4:3 screen move to the edges.
    TLVertex moved[16];
    if (g_hud2D && (g_spriteScaleX != 1 || g_spriteScaleY != 1) && n > 0 && n <= 16) {
        float x0 = v[0].sx, y0 = v[0].sy;
        for (DWORD i = 1; i < n; i++) { if (v[i].sx < x0) x0 = v[i].sx; if (v[i].sy < y0) y0 = v[i].sy; }
        for (DWORD i = 0; i < n; i++) {
            moved[i] = v[i];
            moved[i].sx = x0 + (v[i].sx - x0) * g_spriteScaleX;
            moved[i].sy = y0 + (v[i].sy - y0) * g_spriteScaleY;
        }
        v = moved;
    }
    if (g_hud2D && s_extX > 0 && n > 0 && n <= 16 && GameMode() == 4) {
        float cx = 0;
        for (DWORD i = 0; i < n; i++) cx += v[i].sx;
        cx /= n;
        float dx = cx < kVirtW / 3 ? -s_extX : cx > kVirtW * 2 / 3 ? s_extX : 0.0f;
        if (dx != 0) {
            if (v != moved) for (DWORD i = 0; i < n; i++) moved[i] = v[i];
            for (DWORD i = 0; i < n; i++) moved[i].sx += dx;
            v = moved;
        }
    }
    BuildPending();
    s_pending.shadow = IsShadowDraw(s_pending, v, n);
    // Tiled 2D backgrounds are drawn as one quad per tile with UVs 0..1. Filtering with wrap blends
    // each tile's edge with the opposite edge of the texture, which shows as a grid of thin lines
    // once the screen is scaled up. Such quads are filtered with the edge clamped instead.
    s_pending.clampUV = false;
    if (s_pending.is2D && s_pending.texMode != 0 && n > 0) {
        bool inside = true;
        for (DWORD i = 0; i < n && inside; i++)
            inside = v[i].tu >= -0.002f && v[i].tu <= 1.002f && v[i].tv >= -0.002f && v[i].tv <= 1.002f;
        s_pending.clampUV = inside;
    }
    if (s_seg.empty() || !(s_pending == s_seg.back().st)) {
        if (!s_seg.empty() && s_seg.back().count == 0) s_seg.back().st = s_pending;
        else s_seg.push_back({ s_pending, (uint32_t)s_segVerts.size(), 0 });
    }
    switch (prim) {
    case D3DPT_TRIANGLELIST:
        for (DWORD i = 0; i + 2 < n; i += 3) PushTri(v[i], v[i + 1], v[i + 2]);
        break;
    case D3DPT_TRIANGLESTRIP:
        for (DWORD i = 0; i + 2 < n; i++) {
            if (i & 1) PushTri(v[i + 1], v[i], v[i + 2]);
            else PushTri(v[i], v[i + 1], v[i + 2]);
        }
        break;
    case D3DPT_TRIANGLEFAN:
        for (DWORD i = 1; i + 1 < n; i++) PushTri(v[0], v[i], v[i + 1]);
        break;
    default:
        LOG_ONCE("unsupported primitive type %lu", prim);
        break;
    }
}

void DrawIndexed(DWORD prim, const TLVertex* v, const WORD* idx, DWORD n) {
    if (!s_ready || !v || !idx) return;
    std::vector<TLVertex> tmp(n);
    for (DWORD i = 0; i < n; i++) tmp[i] = v[idx[i]];
    DrawPrimitive(prim, tmp.data(), n);
}

void Clear(bool color, uint32_t argb, bool depth, float z, const RECT* rects, DWORD nrects) {
    if (!s_ready) return;
    FlushBatch();
    BindScene();
    glDisable(GL_SCISSOR_TEST);
    // A rectangle covering the whole 640x480 screen clears the extended view as well.
    bool full = true;
    if (rects && nrects == 1) {
        const RECT& r = rects[0];
        full = r.left <= 0 && r.top <= 0 && r.right >= 640 && r.bottom >= 480;
    }
    if (!full && rects) {
        float vw = kVirtW + 2 * s_extX, vh = kVirtH + 2 * s_extY;
        for (DWORD i = 0; i < nrects; i++) {
            const RECT& r = rects[i];
            int x0 = (int)((r.left + s_extX) / vw * s_sceneW), x1 = (int)((r.right + s_extX) / vw * s_sceneW);
            int y0 = (int)((r.top + s_extY) / vh * s_sceneH), y1 = (int)((r.bottom + s_extY) / vh * s_sceneH);
            glEnable(GL_SCISSOR_TEST);
            glScissor(x0, s_sceneH - y1, x1 - x0, y1 - y0);
            ClearScene(color, argb, depth, z);
            if (s_recording) {
                RecBegin();
                RecOp op = {};
                op.type = 2; op.clrColor = color; op.clrDepth = depth; op.argb = argb; op.z = z;
                op.first = (uint32_t)x0; op.count = (uint32_t)y0; op.cx = (float)(x1 - x0); op.cy = (float)(y1 - y0);
                s_rec[0].ops.push_back(op);
            }
        }
        glDisable(GL_SCISSOR_TEST);
        return;
    }
    ClearScene(color, argb, depth, z);
    if (s_recording) {
        RecBegin();
        RecOp op = {};
        op.type = 1; op.clrColor = color; op.clrDepth = depth; op.argb = argb; op.z = z;
        s_rec[0].ops.push_back(op);
    }
}

void ClearDepth(float z) { Clear(false, 0, true, z, nullptr, 0); }

void Flush() { if (s_ready) FlushBatch(); }

// ------------------------------------------------------------------ gamepad debugger overlay
// Drawn on top of the finished frame, in window pixels, from plain coloured rectangles.
const char* kRectVS = R"(#version 330 core
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec4 aCol;
uniform vec2 uWin;
out vec4 vCol;
void main() { gl_Position = vec4(aPos.x / uWin.x * 2.0 - 1.0, 1.0 - aPos.y / uWin.y * 2.0, 0.0, 1.0); vCol = aCol; }
)";
const char* kRectFS = R"(#version 330 core
in vec4 vCol; out vec4 oColor;
void main() { oColor = vCol; }
)";
struct RectVert { float x, y; float r, g, b, a; };
static unsigned s_rectProg = 0, s_rectVao = 0, s_rectVbo = 0;
static int s_rectWin = -1;
static std::vector<RectVert> s_rects;

static void Rect(float x, float y, float w, float h, uint32_t rgba) {
    float r = ((rgba >> 24) & 255) / 255.0f, g = ((rgba >> 16) & 255) / 255.0f, b = ((rgba >> 8) & 255) / 255.0f,
          a = (rgba & 255) / 255.0f;
    RectVert v[6] = { {x, y, r, g, b, a}, {x + w, y, r, g, b, a}, {x + w, y + h, r, g, b, a},
                      {x, y, r, g, b, a}, {x + w, y + h, r, g, b, a}, {x, y + h, r, g, b, a} };
    s_rects.insert(s_rects.end(), v, v + 6);
}
// Filled disc made of horizontal strips.
static void Disc(float cx, float cy, float rad, uint32_t rgba) {
    int n = rad < 3 ? 3 : (int)(rad * 0.8f);
    if (n > 24) n = 24;
    for (int i = 0; i < n; i++) {
        float y0 = -rad + 2 * rad * i / n, y1 = -rad + 2 * rad * (i + 1) / n, ym = (y0 + y1) / 2;
        float hw = sqrtf(fmaxf(rad * rad - ym * ym, 0));
        Rect(cx - hw, cy + y0, 2 * hw, y1 - y0, rgba);
    }
}
// 3x5 digits.
static void Digit(float x, float y, float px, int d, uint32_t rgba) {
    static const uint16_t font[10] = { 0x7B6F, 0x2C97, 0x73E7, 0x73CF, 0x5BC9, 0x79CF, 0x79EF, 0x7249, 0x7BEF, 0x7BCF };
    uint16_t f = font[d % 10];
    for (int r = 0; r < 5; r++)
        for (int c = 0; c < 3; c++)
            if (f & (1 << (14 - (r * 3 + c)))) Rect(x + c * px, y + r * px, px, px, rgba);
}

static bool RectInit() {
    if (s_rectProg) return true;
    static bool failed = false;
    if (failed) return false;
    s_rectProg = Link(kRectVS, kRectFS, "overlay");
    if (!s_rectProg) { failed = true; return false; }
    glGenVertexArrays(1, &s_rectVao);
    glGenBuffers(1, &s_rectVbo);
    glBindVertexArray(s_rectVao);
    glBindBuffer(GL_ARRAY_BUFFER, s_rectVbo);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(RectVert), (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(RectVert), (void*)8);
    return true;
}

// Draws the queued rectangles over the whole window.
static void RectFlush() {
    if (s_rects.empty()) return;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, s_winW, s_winH);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(s_rectProg);
    glUniform2f(glGetUniformLocation(s_rectProg, "uWin"), (float)s_winW, (float)s_winH);
    glBindVertexArray(s_rectVao);
    glBindBuffer(GL_ARRAY_BUFFER, s_rectVbo);
    glBufferData(GL_ARRAY_BUFFER, s_rects.size() * sizeof(RectVert), s_rects.data(), GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)s_rects.size());
    glDisable(GL_BLEND);
    s_rects.clear();
}

// Player helmets, as the race position list shows them (14 x 12 game pixels, facing left).
// K outline, V visor, W visor glint, S shell, L shell highlight, D lower band, A stripe.
static const char* const kHelmet[12] = {
    ".....KKKKK....",
    "...KKSSLLLKK..",
    "..KSSSSSLLLLK.",
    ".KKKKKKKSSLLK.",
    "KVVVVVVWAAAAK.",
    "KVVVVVVWAAAAK.",
    "KVVVVVVWAAAAK.",
    "KVVVVVVWSSSSK.",
    "KKSSSSSSSSSSK.",
    "KDDDDDDDDDDK..",
    "KKDDDDDDDDKK..",
    ".KKKKKKKKKK...",
};
struct HelmetColours { uint32_t shell, light, dark, accent; };
// Players 1-5 in the game's own helmet colours, then three more.
static const HelmetColours kHelmetCol[8] = {
    { 0xF060A8FF, 0xFFA8E8FF, 0xE04890FF, 0xFFE000FF },   // pink
    { 0x1838F0FF, 0x88C8FFFF, 0x0020D0FF, 0xF060A8FF },   // blue
    { 0x80C800FF, 0xB0F060FF, 0x68A800FF, 0xA8C0C8FF },   // lime
    { 0xA8C0C8FF, 0xD8F8FFFF, 0x90A8B0FF, 0xFF3000FF },   // silver
    { 0xB000E8FF, 0xE888FFFF, 0x9000C8FF, 0x68B000FF },   // purple
    { 0xFF8C10FF, 0xFFC878FF, 0xE07000FF, 0x1838F0FF },   // orange
    { 0x10C8C8FF, 0x90F8F8FF, 0x00A0A8FF, 0xFFE000FF },   // cyan
    { 0xE02020FF, 0xFF8080FF, 0xB81010FF, 0xF0F0F0FF },   // red
};
// Draws player n's helmet (1-based) with its top left at x,y, px screen pixels per game pixel.
// Faded (alpha 0x50) when the pad has not joined.
static void Helmet(float x, float y, float px, int player, bool solid) {
    const HelmetColours& c = kHelmetCol[(player - 1) & 7];
    for (int r = 0; r < 12; r++)
        for (int k = 0; k < 14; k++) {
            uint32_t col;
            switch (kHelmet[r][k]) {
            case 'K': case 'V': col = 0x191919FF; break;
            case 'W': col = 0x949494FF; break;
            case 'S': col = c.shell; break;
            case 'L': col = c.light; break;
            case 'D': col = c.dark; break;
            case 'A': col = c.accent; break;
            default: continue;
            }
            if (!solid) col = (col & 0xFFFFFF00) | 0x50;
            Rect(x + k * px, y + r * px, px, px, col);
        }
    // Player number in the visor.
    Digit(x + 2 * px, y + 4 * px, px * 0.8f, player, solid ? 0xFFFFFFFF : 0xFFFFFF60);
}

// Pads in the bar right of the 4:3 menus: per connected pad its helmet (solid once it joined with Start,
// faded before), player number and the profile or character it plays as; "<" ">" while choosing.
static void TextLine(float x, float y, float px, const char* s, uint32_t rgba);
// Roster on the main menu: one column at the right, each pad's helmet (number in the visor) with its
// name underneath ("<NAME>" while choosing). Only on the main menu; gone once the game moves on.
static void DrawGamepadDebugger() {
    if (!GameMainMenu() || SettingsOpen()) return;
    const ProfileView& v = ProfilesGetView();
    if (!v.count || !RectInit()) return;
    s_rects.clear();
    float px = RosterPx(s_winH);
    const float colW = kRosterCols * px, rowH = 27 * px;
    float right = (float)s_content.right, space = s_winW - right;
    float x = space >= colW ? floorf(right + (space - colW) / 2) : s_winW - colW - px;
    float y = floorf(s_winH * 0.06f);
    for (int i = 0; i < v.count; i++) {
        const ProfileView::Pad& p = v.pads[i];
        uint32_t text = p.joined ? 0xFFFFFFFF : 0xFFFFFF60, accent = 0xFFD23CFF;
        if (p.picking) Rect(x - px, y - px, colW + 2 * px, rowH - 2 * px, 0xFFD23C30);
        Helmet(floorf(x + (colW - 14 * px) / 2), y, px, p.pad, p.joined);
        char label[16];
        if (p.picking) snprintf(label, sizeof(label), "<%s>", p.name);
        else snprintf(label, sizeof(label), "%s", p.name);
        if (label[0]) {
            float tw = strlen(label) * 6 * px - px;
            TextLine(floorf(x + (colW - tw) / 2), y + 14 * px, px, label, p.picking ? (p.color ? p.color : accent) : text);
        }
        y += rowH;
    }
    RectFlush();
    (void)s_rectWin;
}

// ------------------------------------------------------------------ F1 settings menu
// 5x7 pixel font: 7 rows of 5 bits (bit 4 = left column).
struct Glyph { char c; uint8_t rows[7]; };
static const Glyph kFont[] = {
    {'A', {14, 17, 17, 31, 17, 17, 17}}, {'B', {30, 17, 17, 30, 17, 17, 30}}, {'C', {14, 17, 16, 16, 16, 17, 14}},
    {'D', {30, 17, 17, 17, 17, 17, 30}}, {'E', {31, 16, 16, 30, 16, 16, 31}}, {'F', {31, 16, 16, 30, 16, 16, 16}},
    {'G', {14, 17, 16, 23, 17, 17, 15}}, {'H', {17, 17, 17, 31, 17, 17, 17}}, {'I', {14, 4, 4, 4, 4, 4, 14}},
    {'J', {7, 2, 2, 2, 2, 18, 12}},      {'K', {17, 18, 20, 24, 20, 18, 17}}, {'L', {16, 16, 16, 16, 16, 16, 31}},
    {'M', {17, 27, 21, 21, 17, 17, 17}}, {'N', {17, 17, 25, 21, 19, 17, 17}}, {'O', {14, 17, 17, 17, 17, 17, 14}},
    {'P', {30, 17, 17, 30, 16, 16, 16}}, {'Q', {14, 17, 17, 17, 21, 18, 13}}, {'R', {30, 17, 17, 30, 20, 18, 17}},
    {'S', {15, 16, 16, 14, 1, 1, 30}},   {'T', {31, 4, 4, 4, 4, 4, 4}},       {'U', {17, 17, 17, 17, 17, 17, 14}},
    {'V', {17, 17, 17, 17, 17, 10, 4}},  {'W', {17, 17, 17, 21, 21, 21, 10}}, {'X', {17, 17, 10, 4, 10, 17, 17}},
    {'Y', {17, 17, 17, 10, 4, 4, 4}},    {'Z', {31, 1, 2, 4, 8, 16, 31}},
    {'0', {14, 17, 19, 21, 25, 17, 14}}, {'1', {4, 12, 4, 4, 4, 4, 14}},      {'2', {14, 17, 1, 2, 4, 8, 31}},
    {'3', {31, 2, 4, 2, 1, 17, 14}},     {'4', {2, 6, 10, 18, 31, 2, 2}},     {'5', {31, 16, 30, 1, 1, 17, 14}},
    {'6', {6, 8, 16, 30, 17, 17, 14}},   {'7', {31, 1, 2, 4, 8, 8, 8}},       {'8', {14, 17, 17, 14, 17, 17, 14}},
    {'9', {14, 17, 17, 15, 1, 2, 12}},
    {':', {0, 12, 12, 0, 12, 12, 0}},    {'.', {0, 0, 0, 0, 0, 12, 12}},      {',', {0, 0, 0, 0, 12, 4, 8}},
    {'-', {0, 0, 0, 31, 0, 0, 0}},       {'/', {0, 1, 2, 4, 8, 16, 0}},       {'(', {2, 4, 8, 8, 8, 4, 2}},
    {')', {8, 4, 2, 2, 2, 4, 8}},        {'<', {2, 4, 8, 16, 8, 4, 2}},       {'>', {8, 4, 2, 1, 2, 4, 8}},
    {'+', {0, 4, 4, 31, 4, 4, 0}},       {'=', {0, 0, 31, 0, 31, 0, 0}},      {'!', {4, 4, 4, 4, 4, 0, 4}},
    {'\'', {4, 4, 8, 0, 0, 0, 0}},       {'?', {14, 17, 1, 2, 4, 0, 4}},      {'x', {0, 0, 17, 10, 4, 10, 17}},
    {'\\', {16, 16, 8, 4, 2, 1, 1}},     {'_', {0, 0, 0, 0, 0, 0, 31}},
};

static const Glyph* FindGlyph(char c) {
    if (c >= 'a' && c <= 'z' && c != 'x') c = (char)(c - 32);
    for (const Glyph& g : kFont) if (g.c == c) return &g;
    return nullptr;
}

static float TextWidth(const char* s, float px) { return strlen(s) * 6 * px - px; }

static void Text(float x, float y, float px, const char* s, uint32_t rgba, bool shadow = true) {
    for (; *s; s++, x += 6 * px) {
        const Glyph* g = FindGlyph(*s);
        if (!g) continue;
        for (int r = 0; r < 7; r++)
            for (int c = 0; c < 5; c++)
                if (g->rows[r] & (16 >> c)) {
                    if (shadow) Rect(x + c * px + px * 0.5f, y + r * px + px * 0.5f, px, px, 0x00000090);
                    Rect(x + c * px, y + r * px, px, px, rgba);
                }
    }
}

static void TextLine(float x, float y, float px, const char* s, uint32_t rgba) { Text(x, y, px, s, rgba); }

// Small note at the bottom of the front-end menus so players know the F1 menu exists.
static void DrawPlayersNotice() {
    const char* l0 = ProfilesNotice(0);
    if (!l0[0] || SettingsOpen() || !RectInit()) return;
    const char* l1 = ProfilesNotice(1);
    float px = floorf(s_winH / 300.0f);
    if (px < 1) px = 1;
    float w = fmaxf(TextWidth(l0, px), TextWidth(l1, px)), pad = 5 * px, lh = 11 * px;
    float x = floorf((s_winW - w) / 2), y = floorf(s_winH * 0.5f - lh);
    s_rects.clear();
    Rect(x - 2 * pad, y - pad, w + 4 * pad, lh + 7 * px + 2 * pad, 0x000000D0);
    Text(floorf((s_winW - TextWidth(l0, px)) / 2), y, px, l0, 0xFFD040FF);
    Text(floorf((s_winW - TextWidth(l1, px)) / 2), y + lh, px, l1, 0xE8ECF2FF);
    RectFlush();
}

static void DrawF1Hint() {
    // Only on the main menu, not in races or the other front-end screens.
    if (!g_cfg.f1_hint || SettingsOpen() || !GameMainMenu() || !RectInit()) return;
    const char* msg = "PRESS F1 FOR SETTINGS";
    float px = floorf(s_winH / 360.0f);
    if (px < 1) px = 1;
    float tw = TextWidth(msg, px), pad = 3 * px;
    float x = floorf((s_winW - tw) / 2), y = floorf(s_winH - 7 * px - 2 * pad - s_winH * 0.015f);
    s_rects.clear();
    Rect(x - 2 * pad, y - pad, tw + 4 * pad, 7 * px + 2 * pad, 0x000000A0);
    Text(x, y, px, msg, 0xE8ECF2E0);
    RectFlush();
}

static void DrawSettingsMenu() {
    static int test = -1;   // MMV3_SETTINGS_TEST=N opens the menu at start with item N selected (screenshots)
    if (test == -1) {
        const char* e = getenv("MMV3_SETTINGS_TEST");
        test = e ? atoi(e) : 0;
        // N > 100: the Graphics page with item N - 100 selected.
        if (test > 0) {
            SettingsToggle();
            if (test > 100) { for (int i = 0; i < 4; i++) SettingsKey(VK_DOWN, false); SettingsKey(VK_RETURN, false); test -= 100; }
            for (int i = 1; i < test; i++) SettingsKey(VK_DOWN, false);
        }
    }
    if (!SettingsOpen() || !RectInit()) return;
    const SettingsView& v = SettingsGetView();
    s_rects.clear();
    const uint32_t kBack = 0x0E1218E8, kEdge = 0xFFD23CFF, kText = 0xE8ECF2FF, kDim = 0x9AA3B2FF,
                   kValue = 0xFFD23CFF, kSelBar = 0xFFD23C38;
    // Pixel size so the 46-column panel and all its rows fit the window.
    const float rows = 1 + 2.5f + v.count * 1.2f + 0.4f + 1.4f + 2 + 0.5f + 2 + 0.6f;
    float px = floorf(fminf(s_winH / (rows * 11.0f + 16.0f), s_winW / 290.0f));
    if (px < 1) px = 1;
    const float colW = 6 * px, lineH = 11 * px;
    const float pw = 46 * colW, ph = lineH * rows;
    float x0 = floorf((s_winW - pw) / 2), y0 = floorf((s_winH - ph) / 2);
    Rect(0, 0, (float)s_winW, (float)s_winH, 0x00000070);   // dim the game
    Rect(x0 - px, y0 - px, pw + 2 * px, ph + 2 * px, kEdge);
    Rect(x0, y0, pw, ph, kBack);
    float y = y0 + lineH;
    Text(x0 + (pw - TextWidth(v.title, px * 2)) / 2, y, px * 2, v.title, kEdge);
    y += lineH * 2.5f;
    const float labelX = x0 + 2 * colW, valueX = x0 + 24 * colW, valueW = 20 * colW;
    for (int i = 0; i < v.count; i++) {
        bool sel = i == v.selected;
        if (sel) Rect(x0 + colW, y - 2 * px, pw - 2 * colW, lineH, kSelBar);
        Text(labelX, y, px, v.labels[i], sel ? 0xFFFFFFFF : kText);
        if (v.values[i][0]) {
            float tw = TextWidth(v.values[i], px);
            float tx = valueX + (valueW - tw) / 2;
            Text(tx, y, px, v.values[i], kValue);
            if (v.arrows[i] && sel) {
                Text(valueX, y, px, "<", kValue);
                Text(valueX + valueW - 5 * px, y, px, ">", kValue);
            }
        }
        y += lineH * (i == v.count - 2 ? 1.6f : 1.2f);
    }
    y += lineH * 0.6f;
    Rect(x0 + colW, y, pw - 2 * colW, px, 0x3A4252FF);
    y += lineH * 0.8f;
    for (int i = 0; i < 2; i++) {
        if (v.help[i] && v.help[i][0]) Text(labelX, y, px, v.help[i], kText);
        y += lineH;
    }
    y += lineH * 0.5f;
    Text(labelX, y, px, "UP/DOWN: SELECT   LEFT/RIGHT: CHANGE", kDim);
    y += lineH;
    Text(labelX, y, px, v.count > 8 ? "ESC OR B: BACK" : "F1, ESC OR B: CLOSE", kDim);
    Text(x0 + pw - 2 * colW - TextWidth(v.status, px), y, px, v.status, kDim);
    RectFlush();
}

// ------------------------------------------------------------------ graphics effects (0.4.0)
// Screen-space passes between the scene and the user's shader chain. They read the scene colour, the
// linear depth the scene shader writes (0 = HUD/2D, which every effect leaves alone) and the shadow mask.
static const char* kFxCommon = R"(#version 330 core
in vec2 vTexCoord;
out vec4 oColor;
uniform sampler2D uInfo;
uniform vec4 uView;     // visible virtual width, height, extension x, extension y
uniform float uFocal;   // focal length in virtual pixels
uniform vec2 uTexel;    // 1 / scene size
vec3 viewPos(vec2 uv, float z) {
    vec2 v = vec2(uv.x * uView.x - uView.z, (1.0 - uv.y) * uView.y - uView.w);
    return vec3((v.x - 320.0) * z / uFocal, (v.y - 240.0) * z / uFocal, z);
}
float depthAt(vec2 uv) { return texture(uInfo, uv).r; }
vec3 normalAt(vec2 uv, vec3 P) {
    vec2 ox = vec2(uTexel.x, 0.0), oy = vec2(0.0, uTexel.y);
    float zr = depthAt(uv + ox), zl = depthAt(uv - ox), zu = depthAt(uv + oy), zd = depthAt(uv - oy);
    vec3 dx = (zr <= 0.0 || (zl > 0.0 && abs(zl - P.z) < abs(zr - P.z))) ? P - viewPos(uv - ox, zl) : viewPos(uv + ox, zr) - P;
    vec3 dy = (zu <= 0.0 || (zd > 0.0 && abs(zd - P.z) < abs(zu - P.z))) ? P - viewPos(uv - oy, zd) : viewPos(uv + oy, zu) - P;
    vec3 n = normalize(cross(dx, dy));
    return dot(n, P) > 0.0 ? -n : n;
}
#line 1
)";

// Ambient occlusion (scalable ambient obscurance, McGuire et al. 2012, with a cosine falloff so it
// does not depend on the game's world units) and the raw shadow mask -> R = AO, G = shadow.
static const char* kAoFS = R"(
uniform sampler2D uShadowMask;
uniform bool uHasShadow;
uniform int uAo;
uniform float uRadius, uIntensity;
void main() {
    vec2 uv = vTexCoord;
    float z = depthAt(uv);
    float sh = uHasShadow ? texture(uShadowMask, uv).r : 0.0;
    float ao = 1.0;
    if (uAo > 0 && z > 0.0) {
        vec3 P = viewPos(uv, z);
        vec3 N = normalAt(uv, P);
        float R = uRadius * z / uFocal, R2 = R * R;
        vec2 rUV = vec2(uRadius / uView.x, uRadius / uView.y);
        float noise = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
        float sum = 0.0;
        const int NS = 12;
        for (int i = 0; i < NS; i++) {
            float a = (float(i) + 0.5) / float(NS);
            float ang = a * 7.0 * 6.2831853 + noise * 6.2831853;
            vec2 suv = uv + vec2(cos(ang), sin(ang)) * rUV * a;
            float sz = depthAt(suv);
            if (sz <= 0.0) continue;
            vec3 v = viewPos(suv, sz) - P;
            float vv = dot(v, v);
            float f = max(R2 - vv, 0.0) / R2;
            sum += f * f * f * max(dot(v, N) / (sqrt(vv) + 0.01 * R) - 0.1, 0.0);
        }
        ao = clamp(1.0 - uIntensity * sum * 2.0 / float(NS), 0.0, 1.0);
    }
    oColor = vec4(ao, sh, 0.0, 1.0);
}
)";

// Depth-aware blur of the AO/shadow texture (soft shadow edges without bleeding onto the cars).
static const char* kAoBlurFS = R"(
uniform sampler2D uSrc;
uniform vec2 uDir;
void main() {
    vec2 uv = vTexCoord;
    float z = depthAt(uv);
    vec4 c = texture(uSrc, uv);
    if (z <= 0.0) { oColor = c; return; }
    vec2 acc = vec2(0.0);
    float ws = 0.0;
    for (int k = -4; k <= 4; k++) {
        vec2 suv = uv + uDir * float(k);
        float zs = depthAt(suv);
        if (zs <= 0.0) continue;
        float w = exp(-float(k * k) / 8.0) * max(0.0, 1.0 - abs(zs - z) / (0.03 * z));
        acc += texture(uSrc, suv).rg * w;
        ws += w;
    }
    oColor = vec4(ws > 0.0 ? acc / ws : c.rg, 0.0, 1.0);
}
)";

// Applies AO, the soft shadows and the per-pixel light to the scene colour.
static const char* kComposeFS = R"(
uniform sampler2D uColor, uAoTex;
uniform bool uUseAo;
uniform int uLight;
void main() {
    vec2 uv = vTexCoord;
    vec4 c = texture(uColor, uv);
    float z = depthAt(uv);
    if (z > 0.0) {
        vec2 as = uUseAo ? texture(uAoTex, uv).rg : vec2(1.0, 0.0);
        c.rgb *= as.r * (1.0 - as.g);
        if (uLight > 0) {
            vec3 P = viewPos(uv, z);
            vec3 N = normalAt(uv, P);
            vec3 L = normalize(vec3(-0.35, -0.55, -0.75));   // from the upper left, behind the camera
            vec3 V = normalize(-P);
            float d = max(dot(N, L), 0.0) / 0.75;            // a surface facing the camera keeps its brightness
            c.rgb *= 0.72 + 0.28 * d;
            vec3 H = normalize(L + V);
            float spec = pow(max(dot(N, H), 0.0), 48.0) * 0.22 * (1.0 - as.g);
            c.rgb += spec * (0.6 + 0.4 * c.rgb);
        }
    }
    oColor = vec4(c.rgb, 1.0);
}
)";

// Bloom: bright parts of the 3D view, blurred at half and quarter resolution.
static const char* kBrightFS = R"(
uniform sampler2D uSrc;
uniform float uThreshold;
void main() {
    vec2 uv = vTexCoord;
    vec3 c = vec3(0.0);
    c += texture(uSrc, uv + uTexel * vec2(-0.5, -0.5)).rgb;
    c += texture(uSrc, uv + uTexel * vec2(0.5, -0.5)).rgb;
    c += texture(uSrc, uv + uTexel * vec2(-0.5, 0.5)).rgb;
    c += texture(uSrc, uv + uTexel * vec2(0.5, 0.5)).rgb;
    c *= 0.25;
    if (depthAt(uv) <= 0.0) c = vec3(0.0);
    float l = max(c.r, max(c.g, c.b));
    oColor = vec4(c * max(l - uThreshold, 0.0) / max(l, 1e-4) / (1.0 - uThreshold), 1.0);
}
)";
static const char* kBlurFS = R"(
uniform sampler2D uSrc;
uniform vec2 uDir;
void main() {
    vec3 acc = vec3(0.0);
    float ws = 0.0;
    for (int k = -6; k <= 6; k++) {
        float w = exp(-float(k * k) / 18.0);
        acc += texture(uSrc, vTexCoord + uDir * float(k)).rgb * w;
        ws += w;
    }
    oColor = vec4(acc / ws, 1.0);
}
)";
static const char* kCopyFS = R"(
uniform sampler2D uSrc;
void main() { oColor = vec4(texture(uSrc, vTexCoord).rgb, 1.0); }
)";

// Tilt-shift: the top and bottom of the 3D view are blurred, like a photo of a miniature.
static const char* kTiltFS = R"(
uniform sampler2D uSrc;
uniform vec2 uDir;
uniform float uMaxR;
void main() {
    vec2 uv = vTexCoord;
    vec4 c = texture(uSrc, uv);
    if (depthAt(uv) <= 0.0) { oColor = c; return; }
    float r = clamp((abs(uv.y - 0.5) - 0.12) / 0.3, 0.0, 1.0) * uMaxR;
    if (r < 0.3) { oColor = c; return; }
    vec4 acc = vec4(0.0);
    float ws = 0.0;
    for (int k = -6; k <= 6; k++) {
        vec2 suv = uv + uDir * (float(k) / 6.0) * r;
        if (depthAt(suv) <= 0.0) continue;
        float w = exp(-float(k * k) / 18.0);
        acc += texture(uSrc, suv) * w;
        ws += w;
    }
    oColor = ws > 0.0 ? acc / ws : c;
}
)";

// Bloom added back, then the colour grading LUT.
static const char* kGradeFS = R"(
uniform sampler2D uSrc, uBloom1, uBloom2;
uniform float uBloomK;
uniform sampler3D uLut;
uniform bool uUseLut;
uniform float uLutSize;
void main() {
    vec3 c = texture(uSrc, vTexCoord).rgb;
    if (uBloomK > 0.0) c += uBloomK * (texture(uBloom1, vTexCoord).rgb + texture(uBloom2, vTexCoord).rgb);
    c = clamp(c, 0.0, 1.0);
    if (uUseLut) c = texture(uLut, c * ((uLutSize - 1.0) / uLutSize) + 0.5 / uLutSize).rgb;
    oColor = vec4(c, 1.0);
}
)";

// SMAA-style morphological anti-aliasing in three passes (edges, blend weights, blending). The
// coverage of each pixel along an edge is worked out from the shape of the edge's ends (L, Z and U
// shapes) with the same line construction as SMAA's area texture, computed instead of looked up.
// Edges: R = edge with the pixel to the left, G = edge with the pixel above (GL y up).
static const char* kSmaaEdgeFS = R"(#version 330 core
out vec4 oColor;
uniform sampler2D uSrc;
uniform float uThreshold;
float lum(ivec2 p) {
    p = clamp(p, ivec2(0), textureSize(uSrc, 0) - 1);
    return dot(texelFetch(uSrc, p, 0).rgb, vec3(0.299, 0.587, 0.114));
}
void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    float L = lum(p);
    vec2 d = abs(vec2(L - lum(p + ivec2(-1, 0)), L - lum(p + ivec2(0, 1))));
    vec2 e = step(vec2(uThreshold), d);
    // Local contrast adaptation: drop an edge much weaker than a neighbouring one.
    float m = max(max(abs(L - lum(p + ivec2(1, 0))), abs(L - lum(p + ivec2(0, -1)))), max(d.x, d.y));
    e *= step(0.5 * m, d);
    oColor = vec4(e, 0.0, 1.0);
}
)";
static const char* kSmaaWeightFS = R"(#version 330 core
out vec4 oColor;
uniform sampler2D uEdges;
const int MAXS = 32;
ivec2 sz;
vec2 E(ivec2 q) { return texelFetch(uEdges, clamp(q, ivec2(0), sz - 1), 0).rg; }
float area(float x, float L, float e1, float e2) {
    float m = 0.5 * L;
    return x < m ? 0.5 * e1 * (1.0 - x / m) : 0.5 * e2 * ((x - m) / m);
}
void main() {
    sz = textureSize(uEdges, 0);
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec2 e = E(p);
    vec4 w = vec4(0.0);
    if (e.g > 0.5) {   // horizontal edge between p and the pixel above
        int dl = 0, dr = 0;
        while (dl < MAXS && E(p + ivec2(-dl - 1, 0)).g > 0.5) dl++;
        while (dr < MAXS && E(p + ivec2(dr + 1, 0)).g > 0.5) dr++;
        int xl = p.x - dl, xr = p.x + dr + 1;
        float e1 = dl < MAXS ? E(ivec2(xl, p.y + 1)).r - E(ivec2(xl, p.y)).r : 0.0;
        float e2 = dr < MAXS ? E(ivec2(xr, p.y + 1)).r - E(ivec2(xr, p.y)).r : 0.0;
        float a = area(float(dl) + 0.5, float(dl + dr + 1), e1, e2);
        w.r = max(-a, 0.0);   // this pixel takes from the one above
        w.g = max(a, 0.0);    // the pixel above takes from this one
    }
    if (e.r > 0.5) {   // vertical edge between the pixel to the left and p
        int dd = 0, du = 0;
        while (dd < MAXS && E(p + ivec2(0, -dd - 1)).r > 0.5) dd++;
        while (du < MAXS && E(p + ivec2(0, du + 1)).r > 0.5) du++;
        int yb = p.y - dd, yt = p.y + du + 1;
        float e1 = dd < MAXS ? E(ivec2(p.x, yb - 1)).g - E(ivec2(p.x - 1, yb - 1)).g : 0.0;
        float e2 = du < MAXS ? E(ivec2(p.x, yt - 1)).g - E(ivec2(p.x - 1, yt - 1)).g : 0.0;
        float a = area(float(dd) + 0.5, float(dd + du + 1), e1, e2);
        w.b = max(a, 0.0);    // this pixel takes from the one to the left
        w.a = max(-a, 0.0);   // the pixel to the left takes from this one
    }
    oColor = w;
}
)";
static const char* kSmaaBlendFS = R"(#version 330 core
out vec4 oColor;
uniform sampler2D uSrc, uWeights;
ivec2 sz;
vec4 C(ivec2 q) { return texelFetch(uSrc, clamp(q, ivec2(0), sz - 1), 0); }
vec4 W(ivec2 q) { return texelFetch(uWeights, clamp(q, ivec2(0), sz - 1), 0); }
void main() {
    sz = textureSize(uSrc, 0);
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec4 own = W(p);
    float up = own.r, left = own.b, down = W(p + ivec2(0, -1)).g, right = W(p + ivec2(1, 0)).a;
    float sum = up + left + down + right;
    vec4 c = C(p);
    if (sum <= 0.0) { oColor = c; return; }
    float k = sum > 1.0 ? 1.0 / sum : 1.0;
    vec4 mixc = C(p + ivec2(0, 1)) * up + C(p + ivec2(-1, 0)) * left + C(p + ivec2(0, -1)) * down + C(p + ivec2(1, 0)) * right;
    oColor = c * (1.0 - sum * k) + mixc * k;
}
)";

struct FxTarget { unsigned fbo = 0, tex = 0; int w = 0, h = 0; GLint fmt = 0; };
static FxTarget s_fxA, s_fxB, s_fxAo, s_fxAo2, s_fxB1, s_fxB1b, s_fxB2, s_fxB2b, s_fxEdges, s_fxWeights, s_fxSmaa;
struct FxProg { unsigned id = 0; bool failed = false; };
static FxProg s_pAo, s_pAoBlur, s_pCompose, s_pBright, s_pBlur, s_pCopy, s_pTilt, s_pGrade, s_pEdge, s_pWeight, s_pBlend;
static unsigned s_lutTex = 0;
static int s_lutSize = 0;
static std::string s_lutLoaded = "";
static unsigned s_blackTex = 0;

static void FxEnsure(FxTarget& t, int w, int h, GLint fmt) {
    if (t.fbo && t.w == w && t.h == h && t.fmt == fmt) return;
    GLenum ext = fmt == GL_RG8 ? GL_RG : fmt == GL_R8 ? GL_RED : GL_RGBA;
    Tex2D(t.tex, fmt, ext, GL_UNSIGNED_BYTE, w, h, GL_LINEAR);
    if (!t.fbo) glGenFramebuffers(1, &t.fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.tex, 0);
    t.w = w; t.h = h; t.fmt = fmt;
}
static bool FxUse(FxProg& p, const char* fs, const char* name, bool common = true) {
    if (!p.id && !p.failed) {
        std::string src = common ? std::string(kFxCommon) + fs : std::string(fs);
        p.id = Link(kFullscreenVS, src.c_str(), name);
        if (!p.id) { p.failed = true; Log("graphics effect %s unavailable", name); }
    }
    if (!p.id) return false;
    glUseProgram(p.id);
    return true;
}
static int UL(const char* n) { int prog = 0; glGetIntegerv(GL_CURRENT_PROGRAM, &prog); return glGetUniformLocation((unsigned)prog, n); }
static void Tex(int unit, const char* name, unsigned tex, GLenum target = GL_TEXTURE_2D) {
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(target, tex);
    glUniform1i(UL(name), unit);
}
static void FxDraw(FxTarget& t) {
    glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
    glViewport(0, 0, t.w, t.h);
    glBindVertexArray(s_fsVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}
static void FxView() {
    glUniform4f(UL("uView"), kVirtW + 2 * s_extX, kVirtH + 2 * s_extY, s_extX, s_extY);
    glUniform1f(UL("uFocal"), GameFocalLength());
    glUniform2f(UL("uTexel"), 1.0f / s_sceneW, 1.0f / s_sceneH);
    Tex(7, "uInfo", s_hasInfo ? s_infoTex : s_blackTex);
}

// ---- colour grading presets and LUT files
static const char* const kGradePresets[] = { "off", "vivid", "warm", "cool", "film", "sepia" };
static const int kNumPresets = 6;
static std::vector<std::string> s_lutFiles;
static bool s_lutScanned = false;
static void ScanLuts() {
    s_lutFiles.clear();
    WIN32_FIND_DATAA fd;
    HANDLE f = FindFirstFileA(ModulePath("luts\\*.png").c_str(), &fd);
    if (f != INVALID_HANDLE_VALUE) {
        do {
            std::string n = fd.cFileName;
            if (n.size() > 4) s_lutFiles.push_back(n.substr(0, n.size() - 4));
        } while (FindNextFileA(f, &fd) && s_lutFiles.size() < 32);
        FindClose(f);
    }
    s_lutScanned = true;
}
static void GradePixel(int preset, float& r, float& g, float& b) {
    auto lum = [&]() { return 0.299f * r + 0.587f * g + 0.114f * b; };
    auto sat = [&](float k) { float l = lum(); r = l + (r - l) * k; g = l + (g - l) * k; b = l + (b - l) * k; };
    auto con = [&](float k) { r = 0.5f + (r - 0.5f) * k; g = 0.5f + (g - 0.5f) * k; b = 0.5f + (b - 0.5f) * k; };
    switch (preset) {
    case 1: sat(1.3f); con(1.08f); break;                                    // vivid
    case 2: r = r * 1.06f + 0.01f; g = g * 1.01f; b = b * 0.88f; sat(1.05f); break;   // warm
    case 3: r = r * 0.92f; g = g * 1.0f; b = b * 1.08f + 0.01f; break;       // cool
    case 4: {                                                                // film: soft S-curve, teal/orange
        float* c[3] = { &r, &g, &b };
        for (float* x : c) { float v = fminf(fmaxf(*x, 0.0f), 1.0f); *x = v + (v * v * (3 - 2 * v) - v) * 0.6f; }
        float l = lum();
        r += (l - 0.5f) * 0.08f; b -= (l - 0.5f) * 0.08f;
        sat(0.95f);
        break;
    }
    case 5: { float l = lum(); r = l * 1.07f + 0.03f; g = l * 0.95f + 0.02f; b = l * 0.78f; break; }   // sepia
    default: break;
    }
}
static bool LoadLut(const std::string& name) {
    int preset = -1;
    for (int i = 0; i < kNumPresets; i++) if (_stricmp(name.c_str(), kGradePresets[i]) == 0) preset = i;
    if (preset == 0) return false;
    std::vector<uint8_t> data;
    int n = 0;
    if (preset > 0) {
        n = 32;
        data.resize((size_t)n * n * n * 4);
        for (int bi = 0; bi < n; bi++)
            for (int gi = 0; gi < n; gi++)
                for (int ri = 0; ri < n; ri++) {
                    float r = ri / (n - 1.0f), g = gi / (n - 1.0f), b = bi / (n - 1.0f);
                    GradePixel(preset, r, g, b);
                    uint8_t* o = &data[(((size_t)bi * n + gi) * n + ri) * 4];
                    auto q = [](float v) { return (uint8_t)(fminf(fmaxf(v, 0.0f), 1.0f) * 255.0f + 0.5f); };
                    o[0] = q(r); o[1] = q(g); o[2] = q(b); o[3] = 255;
                }
    } else {
        std::vector<uint32_t> px;
        int w = 0, h = 0;
        std::string path = ModulePath(("luts\\" + name + ".png").c_str());
        if (!TexLoadPng(path.c_str(), px, w, h)) { Log("colour grading: could not load %s", path.c_str()); return false; }
        bool strip = h >= 2 && w == h * h;
        bool square = w == 512 && h == 512;
        if (!strip && !square) { Log("colour grading: %s is %dx%d; use a strip (e.g. 1024x32) or 512x512", path.c_str(), w, h); return false; }
        n = strip ? h : 64;
        data.resize((size_t)n * n * n * 4);
        for (int bi = 0; bi < n; bi++)
            for (int gi = 0; gi < n; gi++)
                for (int ri = 0; ri < n; ri++) {
                    int x = strip ? bi * n + ri : (bi % 8) * 64 + ri, y = strip ? gi : (bi / 8) * 64 + gi;
                    memcpy(&data[(((size_t)bi * n + gi) * n + ri) * 4], &px[(size_t)y * w + x], 4);
                }
    }
    if (!s_lutTex) glGenTextures(1, &s_lutTex);
    glBindTexture(GL_TEXTURE_3D, s_lutTex);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA8, n, n, n, 0, GL_RGBA, GL_UNSIGNED_BYTE, data.data());
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_3D, 0x8072 /* GL_TEXTURE_WRAP_R */, GL_CLAMP_TO_EDGE);
    s_lutSize = n;
    Log("colour grading: %s (%d^3 LUT)", name.c_str(), n);
    return true;
}

// Runs the enabled effects on the resolved scene and returns the texture to present.
static unsigned RunEffects() {
    unsigned src = s_sceneColor;
    const int W = s_sceneW, H = s_sceneH;
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    if (!s_blackTex) {
        uint32_t zero = 0;
        glGenTextures(1, &s_blackTex);
        glBindTexture(GL_TEXTURE_2D, s_blackTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &zero);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    FxTarget* ping = &s_fxA;
    FxTarget* pong = &s_fxB;
    auto next = [&]() { FxTarget* t = ping; std::swap(ping, pong); return t; };

    // SMAA first, on the plain scene.
    if (g_cfg.smaa && FxUse(s_pEdge, kSmaaEdgeFS, "smaa edges", false)) {
        FxEnsure(s_fxEdges, W, H, GL_RG8);
        FxEnsure(s_fxWeights, W, H, GL_RGBA8);
        FxEnsure(s_fxSmaa, W, H, GL_RGBA8);
        glBindTexture(GL_TEXTURE_2D, s_fxEdges.tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glUseProgram(s_pEdge.id);
        Tex(0, "uSrc", src);
        glUniform1f(UL("uThreshold"), 0.08f);
        FxDraw(s_fxEdges);
        if (FxUse(s_pWeight, kSmaaWeightFS, "smaa weights", false)) {
            Tex(0, "uEdges", s_fxEdges.tex);
            FxDraw(s_fxWeights);
            if (FxUse(s_pBlend, kSmaaBlendFS, "smaa blend", false)) {
                Tex(0, "uSrc", src);
                Tex(1, "uWeights", s_fxWeights.tex);
                FxDraw(s_fxSmaa);
                src = s_fxSmaa.tex;
            }
        }
    }

    const bool shadows = s_hasShadow && g_cfg.soft_shadows;
    const bool ao = s_hasInfo && g_cfg.ssao > 0;
    const bool light = s_hasInfo && g_cfg.lighting;
    // AO and soft shadows
    if (shadows || ao || light) {
        bool useAo = false;
        if ((shadows || ao) && FxUse(s_pAo, kAoFS, "ambient occlusion")) {
            FxEnsure(s_fxAo, W, H, GL_RG8);
            FxEnsure(s_fxAo2, W, H, GL_RG8);
            FxView();
            Tex(1, "uShadowMask", shadows ? s_shadowTex : s_blackTex);
            glUniform1i(UL("uHasShadow"), shadows ? 1 : 0);
            glUniform1i(UL("uAo"), ao ? 1 : 0);
            glUniform1f(UL("uRadius"), g_cfg.ssao >= 2 ? 22.0f : 15.0f);
            glUniform1f(UL("uIntensity"), g_cfg.ssao >= 2 ? 1.6f : 1.0f);
            FxDraw(s_fxAo);
            if (FxUse(s_pAoBlur, kAoBlurFS, "ao blur")) {
                // Soft shadow width: about 1/180 of the screen height per tap.
                float step = fmaxf(1.0f, H / 360.0f) * (shadows ? 1.5f : 1.0f);
                FxView();
                Tex(0, "uSrc", s_fxAo.tex);
                glUniform2f(UL("uDir"), step / W, 0);
                FxDraw(s_fxAo2);
                Tex(0, "uSrc", s_fxAo2.tex);
                glUniform2f(UL("uDir"), 0, step / H);
                FxDraw(s_fxAo);
            }
            useAo = true;
        }
        if (FxUse(s_pCompose, kComposeFS, "compose")) {
            FxTarget* out = next();
            FxEnsure(*out, W, H, GL_RGBA8);
            FxView();
            Tex(0, "uColor", src);
            Tex(1, "uAoTex", useAo ? s_fxAo.tex : s_blackTex);
            glUniform1i(UL("uUseAo"), useAo ? 1 : 0);
            glUniform1i(UL("uLight"), light ? 1 : 0);
            FxDraw(*out);
            src = out->tex;
        }
    }

    // Bloom (bright parts of the 3D view)
    float bloomK = 0;
    if (g_cfg.bloom > 0 && s_hasInfo && FxUse(s_pBright, kBrightFS, "bloom")) {
        int w1 = (W + 1) / 2, h1 = (H + 1) / 2, w2 = (w1 + 1) / 2, h2 = (h1 + 1) / 2;
        FxEnsure(s_fxB1, w1, h1, GL_RGBA8); FxEnsure(s_fxB1b, w1, h1, GL_RGBA8);
        FxEnsure(s_fxB2, w2, h2, GL_RGBA8); FxEnsure(s_fxB2b, w2, h2, GL_RGBA8);
        FxView();
        Tex(0, "uSrc", src);
        glUniform1f(UL("uThreshold"), g_cfg.bloom >= 2 ? 0.62f : 0.72f);
        FxDraw(s_fxB1);
        if (FxUse(s_pBlur, kBlurFS, "blur") && FxUse(s_pCopy, kCopyFS, "copy")) {
            glUseProgram(s_pBlur.id);
            Tex(0, "uSrc", s_fxB1.tex); glUniform2f(UL("uDir"), 1.5f / w1, 0); FxDraw(s_fxB1b);
            Tex(0, "uSrc", s_fxB1b.tex); glUniform2f(UL("uDir"), 0, 1.5f / h1); FxDraw(s_fxB1);
            glUseProgram(s_pCopy.id);
            Tex(0, "uSrc", s_fxB1.tex); FxDraw(s_fxB2);
            glUseProgram(s_pBlur.id);
            Tex(0, "uSrc", s_fxB2.tex); glUniform2f(UL("uDir"), 2.0f / w2, 0); FxDraw(s_fxB2b);
            Tex(0, "uSrc", s_fxB2b.tex); glUniform2f(UL("uDir"), 0, 2.0f / h2); FxDraw(s_fxB2);
            bloomK = g_cfg.bloom >= 2 ? 0.75f : 0.4f;
        }
    }

    // Tilt-shift
    if (g_cfg.tilt_shift > 0 && s_hasInfo && FxUse(s_pTilt, kTiltFS, "tilt-shift")) {
        float maxR = H / (g_cfg.tilt_shift >= 2 ? 70.0f : 140.0f);
        FxTarget* a = next();
        FxEnsure(*a, W, H, GL_RGBA8);
        FxView();
        Tex(0, "uSrc", src);
        glUniform2f(UL("uDir"), 1.0f / W, 0);
        glUniform1f(UL("uMaxR"), maxR);
        FxDraw(*a);
        FxTarget* b = next();
        FxEnsure(*b, W, H, GL_RGBA8);
        Tex(0, "uSrc", a->tex);
        glUniform2f(UL("uDir"), 0, 1.0f / H);
        FxDraw(*b);
        src = b->tex;
    }

    // Bloom + colour grading
    if (s_lutLoaded != g_cfg.color_grade) {
        s_lutLoaded = g_cfg.color_grade;
        if (!LoadLut(g_cfg.color_grade)) s_lutSize = 0;
    }
    bool lut = s_lutSize > 0 && _stricmp(g_cfg.color_grade.c_str(), "off") != 0;
    if ((bloomK > 0 || lut) && FxUse(s_pGrade, kGradeFS, "colour grading")) {
        FxTarget* out = next();
        FxEnsure(*out, W, H, GL_RGBA8);
        Tex(0, "uSrc", src);
        Tex(1, "uBloom1", bloomK > 0 ? s_fxB1.tex : s_blackTex);
        Tex(2, "uBloom2", bloomK > 0 ? s_fxB2.tex : s_blackTex);
        glUniform1f(UL("uBloomK"), bloomK);
        Tex(3, "uLut", lut ? s_lutTex : 0, GL_TEXTURE_3D);
        glUniform1i(UL("uUseLut"), lut ? 1 : 0);
        glUniform1f(UL("uLutSize"), (float)(s_lutSize > 0 ? s_lutSize : 1));
        FxDraw(*out);
        src = out->tex;
        glActiveTexture(GL_TEXTURE3);
        glBindTexture(GL_TEXTURE_3D, 0);
    }
    glActiveTexture(GL_TEXTURE0);
    return src;
}

static void RunPostAndSwap();
static void ReplayFrame(float t) {
    const FrameRec& r = s_rec[0];
    static std::vector<TLVertex> moved;
    moved = r.verts;
    for (size_t k = 0; k < moved.size(); k++) { moved[k].sx += s_vel[k * 2] * t; moved[k].sy += s_vel[k * 2 + 1] * t; }
    BindScene();
    glBindVertexArray(s_vao);
    glBindBuffer(GL_ARRAY_BUFFER, s_vbo);
    glBufferData(GL_ARRAY_BUFFER, moved.size() * sizeof(TLVertex), moved.data(), GL_STREAM_DRAW);
    for (const RecOp& op : r.ops) {
        if (op.type == 0) {
            ApplyState(op.st);
            glDrawArrays(GL_TRIANGLES, (GLint)op.first, (GLsizei)op.count);
        } else {
            glDisable(GL_SCISSOR_TEST);
            if (op.type == 2) { glEnable(GL_SCISSOR_TEST); glScissor((int)op.first, s_sceneH - (int)op.count - (int)op.cy, (int)op.cx, (int)op.cy); }
            ClearScene(op.clrColor, op.argb, op.clrDepth, op.z);
            glDisable(GL_SCISSOR_TEST);
        }
    }
    RunPostAndSwap();
}

static void RunPostAndSwap() {
    // Output geometry
    int cw = s_content.right - s_content.left, ch = s_content.bottom - s_content.top;
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glDepthMask(GL_TRUE);
    glColorMaski(0, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glColorMaski(1, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glColorMaski(2, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glBlendEquation(GL_FUNC_ADD);
    ResolveScene();
    unsigned src = RunEffects();
    glBindVertexArray(s_fsVao);
    int srcW = s_sceneW, srcH = s_sceneH;
    for (size_t i = 0; i < s_post.size(); i++) {
        PostPass& p = s_post[i];
        bool last = (i + 1 == s_post.size());
        if (last) {
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            glViewport(0, 0, s_winW, s_winH);
            glClearColor(0, 0, 0, 1);
            glClear(GL_COLOR_BUFFER_BIT);
            glViewport(s_content.left, s_winH - s_content.bottom, cw, ch);
        } else {
            if (p.w != cw || p.h != ch) { MakeTarget(p.fbo, p.color, nullptr, cw, ch); p.w = cw; p.h = ch; }
            glBindFramebuffer(GL_FRAMEBUFFER, p.fbo);
            glViewport(0, 0, cw, ch);
        }
        glUseProgram(p.prog);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, src);
        glUniform1i(p.uSource, 0);
        glUniform2f(p.uSourceSize, (float)srcW, (float)srcH);
        glUniform2f(p.uOutputSize, (float)cw, (float)ch);
        glUniform1i(p.uFrame, (int)s_frame);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        src = p.color; srcW = cw; srcH = ch;
    }
    if (s_post.empty()) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, s_winW, s_winH);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glViewport(s_content.left, s_winH - s_content.bottom, cw, ch);
        glUseProgram(s_blitProg);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, src);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    DrawGamepadDebugger();
    DrawF1Hint();
    DrawPlayersNotice();
    DrawSettingsMenu();
    static int autoShot = -1;
    if (autoShot == -1) { const char* e = getenv("MMV3_SHOT_AT"); autoShot = e ? atoi(e) : 0; }
    if (s_shotPending || (autoShot > 0 && (int)s_frame + 1 == autoShot)) { s_shotPending = false; SaveScreenshot(); }
    SwapBuffers(s_hdc);
    s_lastSwap = NowMs();
    s_frame++;
    UpdateGeometry();
}

void Present() {
    if (!s_ready) return;
    FlushBatch();
    double now = NowMs();
    if (s_lastGameFrame > 0) {
        double dt = now - s_lastGameFrame;
        if (dt > 15 && dt < 120) s_frameDt = s_frameDt * 0.9 + dt * 0.1;
    }
    s_lastGameFrame = now;
    if (s_recording) { s_rec[0].time = 0; ComputeVelocities(); }
    RunPostAndSwap();
    // The next frame is recorded when smoothing is on and a race is running.
    s_recording = g_cfg.frame_smoothing && GameInRace() && !SettingsOpen();
    if (s_recording) s_newFrame = true;
    else { s_haveVel = false; s_rec[0].ops.clear(); s_rec[0].verts.clear(); s_rec[1].ops.clear(); s_rec[1].verts.clear(); }
}

void IdleTick() {
    if (!s_ready || !g_cfg.frame_smoothing || !s_haveVel || !s_newFrame || !s_rec[0].ok) return;
    if (!GameInRace() || SettingsOpen()) return;
    double now = NowMs();
    double interval = 1000.0 / s_refresh;
    if (now - s_lastSwap < interval * (g_cfg.vsync ? 0.5 : 0.95)) return;
    double t = (now - s_lastGameFrame) / s_frameDt;
    if (t <= 0.05 || t >= 0.95) return;   // the game's next frame is due
    ReplayFrame((float)t);
}

void GraphicsChanged() {
    if (!s_ready) return;
    FlushBatch();
    UpdateGeometry();
    static std::string shaders = g_cfg.shaders;
    if (shaders != g_cfg.shaders) { shaders = g_cfg.shaders; LoadPostChain(); }
    if (!g_cfg.frame_smoothing) { s_recording = false; s_haveVel = false; }
}

int ColorGradeCount() {
    if (!s_lutScanned) ScanLuts();
    return kNumPresets + (int)s_lutFiles.size();
}
const char* ColorGradeName(int i) {
    if (!s_lutScanned) ScanLuts();
    if (i < kNumPresets) return kGradePresets[i < 0 ? 0 : i];
    i -= kNumPresets;
    return i < (int)s_lutFiles.size() ? s_lutFiles[i].c_str() : "off";
}
int MaxMsaa() { return s_maxSamples; }

void PresentIndexed(const uint8_t* pix, int w, int h, int pitch, const PALETTEENTRY* pal) {
    if (!s_ready || !pix || !pal) return;
    FlushBatch();
    if (!s_swTex) glGenTextures(1, &s_swTex);
    glBindTexture(GL_TEXTURE_2D, s_swTex);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, pitch);
    if (w != s_swW || h != s_swH) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, w, h, 0, GL_RED, GL_UNSIGNED_BYTE, pix);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        s_swW = w; s_swH = h;
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RED, GL_UNSIGNED_BYTE, pix);
    }
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    static uint32_t palVer = 0, palUp = ~0u;
    palVer++;
    PaletteTexture(pal, s_swPal, palUp, palVer);

    // Draw into the 4:3 part of the scene (or stretched when configured).
    BindScene();
    glDisable(GL_SCISSOR_TEST);
    ClearScene(true, 0, false, 1.0f);
    glColorMaski(1, GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glColorMaski(2, GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glBlendEquation(GL_FUNC_ADD);
    int vw = s_sceneW, vh = s_sceneH;
    int x = 0, y = 0;
    if (ScreenMode() != 1) {
        if (vw * 3 > vh * 4) { int nw = vh * 4 / 3; x = (vw - nw) / 2; vw = nw; }
        else { int nh = vw * 3 / 4; y = (vh - nh) / 2; vh = nh; }
    }
    glViewport(x, y, vw, vh);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glUseProgram(s_indexedProg);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, s_swPal);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, s_swTex);
    glBindVertexArray(s_fsVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    RunPostAndSwap();
}

} // namespace R
