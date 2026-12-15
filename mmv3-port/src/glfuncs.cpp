#include "common.h"
#include "glfuncs.h"

#define MM3_GL_DEFINE(type, name) type mm3_##name = nullptr;
MM3_GL_FUNCS(MM3_GL_DEFINE)
#undef MM3_GL_DEFINE

static void* GetGLProc(const char* name) {
    void* p = (void*)wglGetProcAddress(name);
    if (p == nullptr || p == (void*)1 || p == (void*)2 || p == (void*)3 || p == (void*)-1) {
        static HMODULE gl = LoadLibraryA("opengl32.dll");
        p = (void*)GetProcAddress(gl, name);
    }
    return p;
}

bool GLLoadFunctions() {
    bool ok = true;
#define MM3_GL_LOAD(type, name) \
    mm3_##name = (type)GetGLProc(#name); \
    if (!mm3_##name) { Log("GL: missing %s", #name); ok = false; }
    MM3_GL_FUNCS(MM3_GL_LOAD)
#undef MM3_GL_LOAD
    return ok;
}
