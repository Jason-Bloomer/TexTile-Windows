// Tiling Seam Inspector - minimal OpenGL 3.3 function loader (Windows/WGL) and helpers.
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <GL/gl.h>
#include <cstddef>

typedef char GLchar;
typedef ptrdiff_t GLsizeiptr;
typedef ptrdiff_t GLintptr;

#define GL_ARRAY_BUFFER 0x8892
#define GL_ELEMENT_ARRAY_BUFFER 0x8893
#define GL_STATIC_DRAW 0x88E4
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_VERTEX_SHADER 0x8B31
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_INFO_LOG_LENGTH 0x8B84
#define GL_TEXTURE0 0x84C0
#define GL_TEXTURE1 0x84C1
#define GL_TEXTURE2 0x84C2
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_MIRRORED_REPEAT 0x8370
#define GL_RGBA16F 0x881A
#define GL_RGBA32F 0x8814
#define GL_R16F 0x822D
#define GL_RED 0x1903
#define GL_SRGB8_ALPHA8 0x8C43
#define GL_TEXTURE_MAX_ANISOTROPY 0x84FE
#define GL_MAX_TEXTURE_MAX_ANISOTROPY 0x84FF
#define GL_FRAMEBUFFER 0x8D40
#define GL_READ_FRAMEBUFFER 0x8CA8
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#define GL_RENDERBUFFER 0x8D41
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_DEPTH_ATTACHMENT 0x8D00
#define GL_DEPTH_STENCIL_ATTACHMENT 0x821A
#define GL_DEPTH24_STENCIL8 0x88F0
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_MAX_SAMPLES 0x8D57
#define GL_RGBA8 0x8058
#define GL_TEXTURE_BASE_LEVEL 0x813C
#define GL_TEXTURE_MAX_LEVEL 0x813D
#define GL_MULTISAMPLE 0x809D
#define GL_FRAMEBUFFER_SRGB 0x8DB9
#define GL_MAX_TEXTURE_SIZE_ 0x0D33
#define GL_UNPACK_ROW_LENGTH_ 0x0CF2
#define GL_HALF_FLOAT 0x140B

#define TSI_GL_FUNCS(X) \
    X(GLuint, glCreateShader, (GLenum t)) \
    X(void, glShaderSource, (GLuint s, GLsizei n, const GLchar *const *str, const GLint *len)) \
    X(void, glCompileShader, (GLuint s)) \
    X(void, glGetShaderiv, (GLuint s, GLenum p, GLint *v)) \
    X(void, glGetShaderInfoLog, (GLuint s, GLsizei n, GLsizei *len, GLchar *log)) \
    X(GLuint, glCreateProgram, (void)) \
    X(void, glAttachShader, (GLuint p, GLuint s)) \
    X(void, glBindAttribLocation, (GLuint p, GLuint i, const GLchar *name)) \
    X(void, glLinkProgram, (GLuint p)) \
    X(void, glGetProgramiv, (GLuint p, GLenum e, GLint *v)) \
    X(void, glGetProgramInfoLog, (GLuint p, GLsizei n, GLsizei *len, GLchar *log)) \
    X(void, glDeleteShader, (GLuint s)) \
    X(void, glDeleteProgram, (GLuint p)) \
    X(void, glUseProgram, (GLuint p)) \
    X(GLint, glGetUniformLocation, (GLuint p, const GLchar *name)) \
    X(void, glUniform1i, (GLint l, GLint v)) \
    X(void, glUniform1f, (GLint l, GLfloat v)) \
    X(void, glUniform2f, (GLint l, GLfloat a, GLfloat b)) \
    X(void, glUniform3f, (GLint l, GLfloat a, GLfloat b, GLfloat c)) \
    X(void, glUniform4f, (GLint l, GLfloat a, GLfloat b, GLfloat c, GLfloat d)) \
    X(void, glUniformMatrix4fv, (GLint l, GLsizei n, GLboolean t, const GLfloat *m)) \
    X(void, glGenVertexArrays, (GLsizei n, GLuint *a)) \
    X(void, glBindVertexArray, (GLuint a)) \
    X(void, glDeleteVertexArrays, (GLsizei n, const GLuint *a)) \
    X(void, glGenBuffers, (GLsizei n, GLuint *b)) \
    X(void, glBindBuffer, (GLenum t, GLuint b)) \
    X(void, glBufferData, (GLenum t, GLsizeiptr n, const void *d, GLenum u)) \
    X(void, glDeleteBuffers, (GLsizei n, const GLuint *b)) \
    X(void, glVertexAttribPointer, (GLuint i, GLint n, GLenum t, GLboolean norm, GLsizei stride, const void *off)) \
    X(void, glEnableVertexAttribArray, (GLuint i)) \
    X(void, glActiveTexture, (GLenum t)) \
    X(void, glGenerateMipmap, (GLenum t)) \
    X(void, glGenFramebuffers, (GLsizei n, GLuint *f)) \
    X(void, glBindFramebuffer, (GLenum t, GLuint f)) \
    X(void, glDeleteFramebuffers, (GLsizei n, const GLuint *f)) \
    X(void, glFramebufferTexture2D, (GLenum t, GLenum a, GLenum tt, GLuint tex, GLint lvl)) \
    X(void, glFramebufferRenderbuffer, (GLenum t, GLenum a, GLenum rt, GLuint rb)) \
    X(GLenum, glCheckFramebufferStatus, (GLenum t)) \
    X(void, glGenRenderbuffers, (GLsizei n, GLuint *r)) \
    X(void, glBindRenderbuffer, (GLenum t, GLuint r)) \
    X(void, glDeleteRenderbuffers, (GLsizei n, const GLuint *r)) \
    X(void, glRenderbufferStorageMultisample, (GLenum t, GLsizei s, GLenum f, GLsizei w, GLsizei h)) \
    X(void, glBlitFramebuffer, (GLint a, GLint b, GLint c, GLint d, GLint e, GLint f, GLint g, GLint h, GLbitfield m, GLenum fl))

#define TSI_GL_DECLARE(ret, name, args) typedef ret(APIENTRY *PFN_##name) args; extern PFN_##name name##_;
TSI_GL_FUNCS(TSI_GL_DECLARE)
#undef TSI_GL_DECLARE

#ifndef TSI_GL_NO_MACROS
#define glCreateShader glCreateShader_
#define glShaderSource glShaderSource_
#define glCompileShader glCompileShader_
#define glGetShaderiv glGetShaderiv_
#define glGetShaderInfoLog glGetShaderInfoLog_
#define glCreateProgram glCreateProgram_
#define glAttachShader glAttachShader_
#define glBindAttribLocation glBindAttribLocation_
#define glLinkProgram glLinkProgram_
#define glGetProgramiv glGetProgramiv_
#define glGetProgramInfoLog glGetProgramInfoLog_
#define glDeleteShader glDeleteShader_
#define glDeleteProgram glDeleteProgram_
#define glUseProgram glUseProgram_
#define glGetUniformLocation glGetUniformLocation_
#define glUniform1i glUniform1i_
#define glUniform1f glUniform1f_
#define glUniform2f glUniform2f_
#define glUniform3f glUniform3f_
#define glUniform4f glUniform4f_
#define glUniformMatrix4fv glUniformMatrix4fv_
#define glGenVertexArrays glGenVertexArrays_
#define glBindVertexArray glBindVertexArray_
#define glDeleteVertexArrays glDeleteVertexArrays_
#define glGenBuffers glGenBuffers_
#define glBindBuffer glBindBuffer_
#define glBufferData glBufferData_
#define glDeleteBuffers glDeleteBuffers_
#define glVertexAttribPointer glVertexAttribPointer_
#define glEnableVertexAttribArray glEnableVertexAttribArray_
#define glActiveTexture glActiveTexture_
#define glGenerateMipmap glGenerateMipmap_
#define glGenFramebuffers glGenFramebuffers_
#define glBindFramebuffer glBindFramebuffer_
#define glDeleteFramebuffers glDeleteFramebuffers_
#define glFramebufferTexture2D glFramebufferTexture2D_
#define glFramebufferRenderbuffer glFramebufferRenderbuffer_
#define glCheckFramebufferStatus glCheckFramebufferStatus_
#define glGenRenderbuffers glGenRenderbuffers_
#define glBindRenderbuffer glBindRenderbuffer_
#define glDeleteRenderbuffers glDeleteRenderbuffers_
#define glRenderbufferStorageMultisample glRenderbufferStorageMultisample_
#define glBlitFramebuffer glBlitFramebuffer_
#endif

// Loads every function above; returns the name of the first one missing, or nullptr on success.
const char *gl_load();
// Compiles and links a program; attribute locations: 0 = aPos, 1 = aNormal, 2 = aUV.
GLuint gl_program(const char *vs, const char *fs, char *log, int log_size);
