// Minimal OpenGL 3.3 function loader (no external dependency).
#pragma once
#include <windows.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <GL/wglext.h>

#define MM3_GL_FUNCS(X) \
    X(PFNGLGENBUFFERSPROC, glGenBuffers) \
    X(PFNGLBINDBUFFERPROC, glBindBuffer) \
    X(PFNGLBUFFERDATAPROC, glBufferData) \
    X(PFNGLBUFFERSUBDATAPROC, glBufferSubData) \
    X(PFNGLDELETEBUFFERSPROC, glDeleteBuffers) \
    X(PFNGLGENVERTEXARRAYSPROC, glGenVertexArrays) \
    X(PFNGLBINDVERTEXARRAYPROC, glBindVertexArray) \
    X(PFNGLDELETEVERTEXARRAYSPROC, glDeleteVertexArrays) \
    X(PFNGLVERTEXATTRIBPOINTERPROC, glVertexAttribPointer) \
    X(PFNGLENABLEVERTEXATTRIBARRAYPROC, glEnableVertexAttribArray) \
    X(PFNGLCREATESHADERPROC, glCreateShader) \
    X(PFNGLSHADERSOURCEPROC, glShaderSource) \
    X(PFNGLCOMPILESHADERPROC, glCompileShader) \
    X(PFNGLGETSHADERIVPROC, glGetShaderiv) \
    X(PFNGLGETSHADERINFOLOGPROC, glGetShaderInfoLog) \
    X(PFNGLDELETESHADERPROC, glDeleteShader) \
    X(PFNGLCREATEPROGRAMPROC, glCreateProgram) \
    X(PFNGLATTACHSHADERPROC, glAttachShader) \
    X(PFNGLLINKPROGRAMPROC, glLinkProgram) \
    X(PFNGLGETPROGRAMIVPROC, glGetProgramiv) \
    X(PFNGLGETPROGRAMINFOLOGPROC, glGetProgramInfoLog) \
    X(PFNGLDELETEPROGRAMPROC, glDeleteProgram) \
    X(PFNGLUSEPROGRAMPROC, glUseProgram) \
    X(PFNGLBINDATTRIBLOCATIONPROC, glBindAttribLocation) \
    X(PFNGLGETUNIFORMLOCATIONPROC, glGetUniformLocation) \
    X(PFNGLUNIFORM1IPROC, glUniform1i) \
    X(PFNGLUNIFORM1FPROC, glUniform1f) \
    X(PFNGLUNIFORM2FPROC, glUniform2f) \
    X(PFNGLUNIFORM3FPROC, glUniform3f) \
    X(PFNGLUNIFORM4FPROC, glUniform4f) \
    X(PFNGLACTIVETEXTUREPROC, glActiveTexture) \
    X(PFNGLGENFRAMEBUFFERSPROC, glGenFramebuffers) \
    X(PFNGLBINDFRAMEBUFFERPROC, glBindFramebuffer) \
    X(PFNGLDELETEFRAMEBUFFERSPROC, glDeleteFramebuffers) \
    X(PFNGLFRAMEBUFFERTEXTURE2DPROC, glFramebufferTexture2D) \
    X(PFNGLFRAMEBUFFERRENDERBUFFERPROC, glFramebufferRenderbuffer) \
    X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, glCheckFramebufferStatus) \
    X(PFNGLGENRENDERBUFFERSPROC, glGenRenderbuffers) \
    X(PFNGLBINDRENDERBUFFERPROC, glBindRenderbuffer) \
    X(PFNGLDELETERENDERBUFFERSPROC, glDeleteRenderbuffers) \
    X(PFNGLRENDERBUFFERSTORAGEPROC, glRenderbufferStorage) \
    X(PFNGLBLITFRAMEBUFFERPROC, glBlitFramebuffer) \
    X(PFNGLBLENDFUNCSEPARATEPROC, glBlendFuncSeparate) \
    X(PFNGLGENERATEMIPMAPPROC, glGenerateMipmap) \
    X(PFNGLRENDERBUFFERSTORAGEMULTISAMPLEPROC, glRenderbufferStorageMultisample) \
    X(PFNGLDRAWBUFFERSPROC, glDrawBuffers) \
    X(PFNGLCOLORMASKIPROC, glColorMaski) \
    X(PFNGLENABLEIPROC, glEnablei) \
    X(PFNGLDISABLEIPROC, glDisablei) \
    X(PFNGLTEXIMAGE3DPROC, glTexImage3D) \
    X(PFNGLBLENDEQUATIONPROC, glBlendEquation) \
    X(PFNGLCLEARBUFFERFVPROC, glClearBufferfv) \
    X(PFNGLUNIFORM2FVPROC, glUniform2fv) \
    X(PFNGLUNIFORM3FVPROC, glUniform3fv)

#define MM3_GL_DECLARE(type, name) extern type mm3_##name;
MM3_GL_FUNCS(MM3_GL_DECLARE)
#undef MM3_GL_DECLARE

// Redirect the names to our pointers.
#define glGenBuffers mm3_glGenBuffers
#define glBindBuffer mm3_glBindBuffer
#define glBufferData mm3_glBufferData
#define glBufferSubData mm3_glBufferSubData
#define glDeleteBuffers mm3_glDeleteBuffers
#define glGenVertexArrays mm3_glGenVertexArrays
#define glBindVertexArray mm3_glBindVertexArray
#define glDeleteVertexArrays mm3_glDeleteVertexArrays
#define glVertexAttribPointer mm3_glVertexAttribPointer
#define glEnableVertexAttribArray mm3_glEnableVertexAttribArray
#define glCreateShader mm3_glCreateShader
#define glShaderSource mm3_glShaderSource
#define glCompileShader mm3_glCompileShader
#define glGetShaderiv mm3_glGetShaderiv
#define glGetShaderInfoLog mm3_glGetShaderInfoLog
#define glDeleteShader mm3_glDeleteShader
#define glCreateProgram mm3_glCreateProgram
#define glAttachShader mm3_glAttachShader
#define glLinkProgram mm3_glLinkProgram
#define glGetProgramiv mm3_glGetProgramiv
#define glGetProgramInfoLog mm3_glGetProgramInfoLog
#define glDeleteProgram mm3_glDeleteProgram
#define glUseProgram mm3_glUseProgram
#define glBindAttribLocation mm3_glBindAttribLocation
#define glGetUniformLocation mm3_glGetUniformLocation
#define glUniform1i mm3_glUniform1i
#define glUniform1f mm3_glUniform1f
#define glUniform2f mm3_glUniform2f
#define glUniform3f mm3_glUniform3f
#define glUniform4f mm3_glUniform4f
#define glActiveTexture mm3_glActiveTexture
#define glGenFramebuffers mm3_glGenFramebuffers
#define glBindFramebuffer mm3_glBindFramebuffer
#define glDeleteFramebuffers mm3_glDeleteFramebuffers
#define glFramebufferTexture2D mm3_glFramebufferTexture2D
#define glFramebufferRenderbuffer mm3_glFramebufferRenderbuffer
#define glCheckFramebufferStatus mm3_glCheckFramebufferStatus
#define glGenRenderbuffers mm3_glGenRenderbuffers
#define glBindRenderbuffer mm3_glBindRenderbuffer
#define glDeleteRenderbuffers mm3_glDeleteRenderbuffers
#define glRenderbufferStorage mm3_glRenderbufferStorage
#define glBlitFramebuffer mm3_glBlitFramebuffer
#define glBlendFuncSeparate mm3_glBlendFuncSeparate
#define glGenerateMipmap mm3_glGenerateMipmap
#define glRenderbufferStorageMultisample mm3_glRenderbufferStorageMultisample
#define glDrawBuffers mm3_glDrawBuffers
#define glColorMaski mm3_glColorMaski
#define glEnablei mm3_glEnablei
#define glDisablei mm3_glDisablei
#define glTexImage3D mm3_glTexImage3D
#define glBlendEquation mm3_glBlendEquation
#define glClearBufferfv mm3_glClearBufferfv
#define glUniform2fv mm3_glUniform2fv
#define glUniform3fv mm3_glUniform3fv

bool GLLoadFunctions();   // returns false if any function is missing
