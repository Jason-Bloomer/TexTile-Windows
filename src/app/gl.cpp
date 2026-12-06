// Tiling Seam Inspector - OpenGL loader. See gl.h.
#define TSI_GL_NO_MACROS
#include "gl.h"
#include <cstdio>

#define TSI_GL_DEFINE(ret, name, args) PFN_##name name##_ = nullptr;
TSI_GL_FUNCS(TSI_GL_DEFINE)
#undef TSI_GL_DEFINE

static void *get_proc(const char *name)
{
    void *p = (void *)wglGetProcAddress(name);
    if (p == nullptr || p == (void *)0x1 || p == (void *)0x2 || p == (void *)0x3 || p == (void *)-1) {
        static HMODULE gl = LoadLibraryA("opengl32.dll");
        p = gl ? (void *)GetProcAddress(gl, name) : nullptr;
    }
    return p;
}

const char *gl_load()
{
#define TSI_GL_LOAD(ret, name, args) \
    name##_ = (PFN_##name)get_proc(#name); \
    if (!name##_) return #name;
    TSI_GL_FUNCS(TSI_GL_LOAD)
#undef TSI_GL_LOAD
    return nullptr;
}

static bool check(GLuint obj, bool program, char *log, int log_size)
{
    GLint ok = 0;
    if (program) glGetProgramiv_(obj, GL_LINK_STATUS, &ok);
    else glGetShaderiv_(obj, GL_COMPILE_STATUS, &ok);
    if (!ok && log && log_size > 0) {
        GLsizei n = 0;
        if (program) glGetProgramInfoLog_(obj, log_size - 1, &n, log);
        else glGetShaderInfoLog_(obj, log_size - 1, &n, log);
        log[n] = 0;
    }
    return ok != 0;
}

GLuint gl_program(const char *vs, const char *fs, char *log, int log_size)
{
    GLuint v = glCreateShader_(GL_VERTEX_SHADER), f = glCreateShader_(GL_FRAGMENT_SHADER);
    glShaderSource_(v, 1, &vs, nullptr);
    glCompileShader_(v);
    glShaderSource_(f, 1, &fs, nullptr);
    glCompileShader_(f);
    if (!check(v, false, log, log_size) || !check(f, false, log, log_size)) {
        glDeleteShader_(v);
        glDeleteShader_(f);
        return 0;
    }
    GLuint p = glCreateProgram_();
    glAttachShader_(p, v);
    glAttachShader_(p, f);
    glBindAttribLocation_(p, 0, "aPos");
    glBindAttribLocation_(p, 1, "aNormal");
    glBindAttribLocation_(p, 2, "aUV");
    glLinkProgram_(p);
    glDeleteShader_(v);
    glDeleteShader_(f);
    if (!check(p, true, log, log_size)) {
        glDeleteProgram_(p);
        return 0;
    }
    return p;
}
