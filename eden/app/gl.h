// Minimal OpenGL 3.3+ loader over SDL_GL_GetProcAddress (GL 1.1 entry points are linked directly).
#pragma once
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif
#include <SDL.h>
#include <SDL_opengl.h>

#define EDEN_GL_FUNCS(X)                                                   \
    X(PFNGLGENBUFFERSPROC, glGenBuffers)                                   \
    X(PFNGLDELETEBUFFERSPROC, glDeleteBuffers)                             \
    X(PFNGLBINDBUFFERPROC, glBindBuffer)                                   \
    X(PFNGLBUFFERDATAPROC, glBufferData)                                   \
    X(PFNGLBUFFERSUBDATAPROC, glBufferSubData)                             \
    X(PFNGLGENVERTEXARRAYSPROC, glGenVertexArrays)                         \
    X(PFNGLDELETEVERTEXARRAYSPROC, glDeleteVertexArrays)                   \
    X(PFNGLBINDVERTEXARRAYPROC, glBindVertexArray)                         \
    X(PFNGLENABLEVERTEXATTRIBARRAYPROC, glEnableVertexAttribArray)         \
    X(PFNGLVERTEXATTRIBPOINTERPROC, glVertexAttribPointer)                 \
    X(PFNGLVERTEXATTRIBIPOINTERPROC, glVertexAttribIPointer)               \
    X(PFNGLVERTEXATTRIBDIVISORPROC, glVertexAttribDivisor)                 \
    X(PFNGLCREATESHADERPROC, glCreateShader)                               \
    X(PFNGLSHADERSOURCEPROC, glShaderSource)                               \
    X(PFNGLCOMPILESHADERPROC, glCompileShader)                             \
    X(PFNGLGETSHADERIVPROC, glGetShaderiv)                                 \
    X(PFNGLGETSHADERINFOLOGPROC, glGetShaderInfoLog)                       \
    X(PFNGLCREATEPROGRAMPROC, glCreateProgram)                             \
    X(PFNGLATTACHSHADERPROC, glAttachShader)                               \
    X(PFNGLLINKPROGRAMPROC, glLinkProgram)                                 \
    X(PFNGLGETPROGRAMIVPROC, glGetProgramiv)                               \
    X(PFNGLGETPROGRAMINFOLOGPROC, glGetProgramInfoLog)                     \
    X(PFNGLUSEPROGRAMPROC, glUseProgram)                                   \
    X(PFNGLDELETESHADERPROC, glDeleteShader)                               \
    X(PFNGLDELETEPROGRAMPROC, glDeleteProgram)                             \
    X(PFNGLGETUNIFORMLOCATIONPROC, glGetUniformLocation)                   \
    X(PFNGLBINDATTRIBLOCATIONPROC, glBindAttribLocation)                   \
    X(PFNGLUNIFORM1IPROC, glUniform1i)                                     \
    X(PFNGLUNIFORM1FPROC, glUniform1f)                                     \
    X(PFNGLUNIFORM2FPROC, glUniform2f)                                     \
    X(PFNGLUNIFORM3FPROC, glUniform3f)                                     \
    X(PFNGLUNIFORM4FPROC, glUniform4f)                                     \
    X(PFNGLUNIFORM1UIPROC, glUniform1ui)                                   \
    X(PFNGLUNIFORM3FVPROC, glUniform3fv)                                   \
    X(PFNGLUNIFORM4FVPROC, glUniform4fv)                                   \
    X(PFNGLUNIFORMMATRIX4FVPROC, glUniformMatrix4fv)                       \
    X(PFNGLACTIVETEXTUREPROC, glActiveTexture)                             \
    X(PFNGLGENERATEMIPMAPPROC, glGenerateMipmap)                           \
    X(PFNGLGENFRAMEBUFFERSPROC, glGenFramebuffers)                         \
    X(PFNGLDELETEFRAMEBUFFERSPROC, glDeleteFramebuffers)                   \
    X(PFNGLBINDFRAMEBUFFERPROC, glBindFramebuffer)                         \
    X(PFNGLFRAMEBUFFERTEXTURE2DPROC, glFramebufferTexture2D)               \
    X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, glCheckFramebufferStatus)           \
    X(PFNGLBLITFRAMEBUFFERPROC, glBlitFramebuffer)                         \
    X(PFNGLGENQUERIESPROC, glGenQueries)                                   \
    X(PFNGLDELETEQUERIESPROC, glDeleteQueries)                             \
    X(PFNGLBEGINQUERYPROC, glBeginQuery)                                   \
    X(PFNGLENDQUERYPROC, glEndQuery)                                       \
    X(PFNGLGETQUERYOBJECTIVPROC, glGetQueryObjectiv)                       \
    X(PFNGLGETQUERYOBJECTUI64VPROC, glGetQueryObjectui64v)                 \
    X(PFNGLDRAWELEMENTSINSTANCEDPROC, glDrawElementsInstanced)             \
    X(PFNGLDRAWARRAYSINSTANCEDPROC, glDrawArraysInstanced)                 \
    X(PFNGLGETSTRINGIPROC, glGetStringi)                                   \
    X(PFNGLBLENDFUNCSEPARATEPROC, glBlendFuncSeparate)

#define EDEN_GL_DECLARE(type, name) extern type eden_##name;
EDEN_GL_FUNCS(EDEN_GL_DECLARE)
#undef EDEN_GL_DECLARE
extern PFNGLCLIPCONTROLPROC eden_glClipControl;  // optional (GL 4.5 / ARB_clip_control)

#define glGenBuffers eden_glGenBuffers
#define glDeleteBuffers eden_glDeleteBuffers
#define glBindBuffer eden_glBindBuffer
#define glBufferData eden_glBufferData
#define glBufferSubData eden_glBufferSubData
#define glGenVertexArrays eden_glGenVertexArrays
#define glDeleteVertexArrays eden_glDeleteVertexArrays
#define glBindVertexArray eden_glBindVertexArray
#define glEnableVertexAttribArray eden_glEnableVertexAttribArray
#define glVertexAttribPointer eden_glVertexAttribPointer
#define glVertexAttribIPointer eden_glVertexAttribIPointer
#define glVertexAttribDivisor eden_glVertexAttribDivisor
#define glCreateShader eden_glCreateShader
#define glShaderSource eden_glShaderSource
#define glCompileShader eden_glCompileShader
#define glGetShaderiv eden_glGetShaderiv
#define glGetShaderInfoLog eden_glGetShaderInfoLog
#define glCreateProgram eden_glCreateProgram
#define glAttachShader eden_glAttachShader
#define glLinkProgram eden_glLinkProgram
#define glGetProgramiv eden_glGetProgramiv
#define glGetProgramInfoLog eden_glGetProgramInfoLog
#define glUseProgram eden_glUseProgram
#define glDeleteShader eden_glDeleteShader
#define glDeleteProgram eden_glDeleteProgram
#define glGetUniformLocation eden_glGetUniformLocation
#define glBindAttribLocation eden_glBindAttribLocation
#define glUniform1i eden_glUniform1i
#define glUniform1f eden_glUniform1f
#define glUniform2f eden_glUniform2f
#define glUniform3f eden_glUniform3f
#define glUniform4f eden_glUniform4f
#define glUniform1ui eden_glUniform1ui
#define glUniform3fv eden_glUniform3fv
#define glUniform4fv eden_glUniform4fv
#define glUniformMatrix4fv eden_glUniformMatrix4fv
#define glActiveTexture eden_glActiveTexture
#define glGenerateMipmap eden_glGenerateMipmap
#define glGenFramebuffers eden_glGenFramebuffers
#define glDeleteFramebuffers eden_glDeleteFramebuffers
#define glBindFramebuffer eden_glBindFramebuffer
#define glFramebufferTexture2D eden_glFramebufferTexture2D
#define glCheckFramebufferStatus eden_glCheckFramebufferStatus
#define glBlitFramebuffer eden_glBlitFramebuffer
#define glGenQueries eden_glGenQueries
#define glDeleteQueries eden_glDeleteQueries
#define glBeginQuery eden_glBeginQuery
#define glEndQuery eden_glEndQuery
#define glGetQueryObjectiv eden_glGetQueryObjectiv
#define glGetQueryObjectui64v eden_glGetQueryObjectui64v
#define glDrawElementsInstanced eden_glDrawElementsInstanced
#define glDrawArraysInstanced eden_glDrawArraysInstanced
#define glGetStringi eden_glGetStringi
#define glBlendFuncSeparate eden_glBlendFuncSeparate

namespace eden::gl {
// Loads all entry points; returns false (with the missing name) if a required one is absent.
bool load(const char** missing);
bool hasExtension(const char* name);
}  // namespace eden::gl
