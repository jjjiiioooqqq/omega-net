#include "gl.h"

#include <cstring>

#define EDEN_GL_DEFINE(type, name) type eden_##name = nullptr;
EDEN_GL_FUNCS(EDEN_GL_DEFINE)
#undef EDEN_GL_DEFINE
PFNGLCLIPCONTROLPROC eden_glClipControl = nullptr;

namespace eden::gl {

bool load(const char** missing) {
#define EDEN_GL_LOAD(type, name)                                            \
    eden_##name = reinterpret_cast<type>(SDL_GL_GetProcAddress(#name));     \
    if (!eden_##name) {                                                     \
        if (missing) *missing = #name;                                      \
        return false;                                                       \
    }
    EDEN_GL_FUNCS(EDEN_GL_LOAD)
#undef EDEN_GL_LOAD
    eden_glClipControl = reinterpret_cast<PFNGLCLIPCONTROLPROC>(SDL_GL_GetProcAddress("glClipControl"));
    return true;
}

bool hasExtension(const char* name) {
    GLint n = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &n);
    for (GLint i = 0; i < n; ++i) {
        const char* e = reinterpret_cast<const char*>(glGetStringi(GL_EXTENSIONS, GLuint(i)));
        if (e && std::strcmp(e, name) == 0) return true;
    }
    return false;
}

}  // namespace eden::gl
