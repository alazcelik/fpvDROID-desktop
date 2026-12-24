// Minimal OpenGL 3.3 Core loader for fpvDROID desktop (Linux & Windows).
// Keeps native/render/ free of GLEW/GLAD/GLX/WGL dependencies; resolves every
// entry point via SDL_GL_GetProcAddress (with opengl32.dll fallback on Windows).
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#ifndef APIENTRY
#ifdef _WIN32
#define APIENTRY __stdcall
#else
#define APIENTRY
#endif
#endif

typedef unsigned int GLenum;
typedef unsigned char GLboolean;
typedef unsigned int GLbitfield;
typedef void GLvoid;
typedef signed char GLbyte;
typedef short GLshort;
typedef int GLint;
typedef unsigned char GLubyte;
typedef unsigned short GLushort;
typedef unsigned int GLuint;
typedef int GLsizei;
typedef float GLfloat;
typedef char GLchar;
typedef std::ptrdiff_t GLsizeiptr;
typedef std::ptrdiff_t GLintptr;

#define GL_FALSE                          0
#define GL_TRUE                           1
#define GL_NO_ERROR                       0
#define GL_COLOR_BUFFER_BIT               0x00004000
#define GL_DEPTH_TEST                     0x0B71
#define GL_BLEND                          0x0BE2
#define GL_SCISSOR_TEST                   0x0C11
#define GL_ONE                            1
#define GL_SRC_ALPHA                      0x0302
#define GL_ONE_MINUS_SRC_ALPHA            0x0303
#define GL_TEXTURE_2D                     0x0DE1
#define GL_TEXTURE0                       0x84C0
#define GL_TEXTURE_MIN_FILTER             0x2801
#define GL_TEXTURE_MAG_FILTER             0x2800
#define GL_TEXTURE_WRAP_S                 0x2802
#define GL_TEXTURE_WRAP_T                 0x2803
#define GL_LINEAR                         0x2601
#define GL_LINEAR_MIPMAP_LINEAR           0x2703
#define GL_CLAMP_TO_EDGE                  0x812F
#define GL_UNPACK_ALIGNMENT               0x0CF5
#define GL_PACK_ALIGNMENT                 0x0D05
#define GL_RGBA8                          0x8058
#define GL_RGBA                           0x1908
#define GL_RGB                            0x1907
#define GL_UNSIGNED_BYTE                  0x1401
#define GL_ARRAY_BUFFER                   0x8892
#define GL_STATIC_DRAW                    0x88E4
#define GL_FLOAT                          0x1406
#define GL_TRIANGLE_STRIP                 0x0005
#define GL_VERTEX_SHADER                  0x8B31
#define GL_FRAGMENT_SHADER                0x8B30
#define GL_COMPILE_STATUS                 0x8B81
#define GL_LINK_STATUS                    0x8B82
#define GL_FRAMEBUFFER                    0x8D40
#define GL_READ_FRAMEBUFFER               0x8CA8
#define GL_COLOR_ATTACHMENT0              0x8CE0
#define GL_VERSION                        0x1F02
#define GL_RENDERER                       0x1F01

#define FPV_GL_FUNCS(X) \
  X(void, glActiveTexture, (GLenum texture)) \
  X(void, glAttachShader, (GLuint program, GLuint shader)) \
  X(void, glBindBuffer, (GLenum target, GLuint buffer)) \
  X(void, glBindFramebuffer, (GLenum target, GLuint framebuffer)) \
  X(void, glBindTexture, (GLenum target, GLuint texture)) \
  X(void, glBindVertexArray, (GLuint array)) \
  X(void, glBlendFunc, (GLenum sfactor, GLenum dfactor)) \
  X(void, glBufferData, (GLenum target, GLsizeiptr size, const void *data, GLenum usage)) \
  X(void, glClear, (GLbitfield mask)) \
  X(void, glClearColor, (GLfloat red, GLfloat green, GLfloat blue, GLfloat alpha)) \
  X(void, glCompileShader, (GLuint shader)) \
  X(void, glCopyTexSubImage2D, (GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint x, GLint y, GLsizei width, GLsizei height)) \
  X(GLuint, glCreateProgram, (void)) \
  X(GLuint, glCreateShader, (GLenum type)) \
  X(void, glDeleteBuffers, (GLsizei n, const GLuint *buffers)) \
  X(void, glDeleteFramebuffers, (GLsizei n, const GLuint *framebuffers)) \
  X(void, glDeleteProgram, (GLuint program)) \
  X(void, glDeleteShader, (GLuint shader)) \
  X(void, glDeleteTextures, (GLsizei n, const GLuint *textures)) \
  X(void, glDeleteVertexArrays, (GLsizei n, const GLuint *arrays)) \
  X(void, glDisable, (GLenum cap)) \
  X(void, glDrawArrays, (GLenum mode, GLint first, GLsizei count)) \
  X(void, glEnable, (GLenum cap)) \
  X(void, glEnableVertexAttribArray, (GLuint index)) \
  X(void, glFramebufferTexture2D, (GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level)) \
  X(void, glGenBuffers, (GLsizei n, GLuint *buffers)) \
  X(void, glGenerateMipmap, (GLenum target)) \
  X(void, glGenFramebuffers, (GLsizei n, GLuint *framebuffers)) \
  X(void, glGenTextures, (GLsizei n, GLuint *textures)) \
  X(void, glGenVertexArrays, (GLsizei n, GLuint *arrays)) \
  X(GLenum, glGetError, (void)) \
  X(void, glGetProgramInfoLog, (GLuint program, GLsizei bufSize, GLsizei *length, GLchar *infoLog)) \
  X(void, glGetProgramiv, (GLuint program, GLenum pname, GLint *params)) \
  X(void, glGetShaderInfoLog, (GLuint shader, GLsizei bufSize, GLsizei *length, GLchar *infoLog)) \
  X(void, glGetShaderiv, (GLuint shader, GLenum pname, GLint *params)) \
  X(const GLubyte *, glGetString, (GLenum name)) \
  X(GLint, glGetUniformLocation, (GLuint program, const GLchar *name)) \
  X(void, glLinkProgram, (GLuint program)) \
  X(void, glPixelStorei, (GLenum pname, GLint param)) \
  X(void, glReadPixels, (GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, void *pixels)) \
  X(void, glScissor, (GLint x, GLint y, GLsizei width, GLsizei height)) \
  X(void, glShaderSource, (GLuint shader, GLsizei count, const GLchar *const *string, const GLint *length)) \
  X(void, glTexImage2D, (GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height, GLint border, GLenum format, GLenum type, const void *pixels)) \
  X(void, glTexParameteri, (GLenum target, GLenum pname, GLint param)) \
  X(void, glTexSubImage2D, (GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLenum type, const void *pixels)) \
  X(void, glUniform1f, (GLint location, GLfloat v0)) \
  X(void, glUniform1i, (GLint location, GLint v0)) \
  X(void, glUniform2f, (GLint location, GLfloat v0, GLfloat v1)) \
  X(void, glUniform4fv, (GLint location, GLsizei count, const GLfloat *value)) \
  X(void, glUseProgram, (GLuint program)) \
  X(void, glVertexAttribPointer, (GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride, const void *pointer)) \
  X(void, glViewport, (GLint x, GLint y, GLsizei width, GLsizei height))

namespace kp::desktop_gl {
#define FPV_GL_DECL(ret, name, args) extern ret(APIENTRY *p_##name) args;
FPV_GL_FUNCS(FPV_GL_DECL)
#undef FPV_GL_DECL

bool load();
const char *version_string();
const char *renderer_string();
void read_framebuffer_rgb(int w, int h, std::vector<uint8_t> &rgb_top_down);
}  // namespace kp::desktop_gl

#ifndef FPV_GL_NO_MACROS
#define FPV_GL_MACRO(ret, name, args) inline constexpr auto &name = kp::desktop_gl::p_##name;
// Use preprocessor macros only for unqualified C calls inside native/render/.
#undef FPV_GL_MACRO
#define glActiveTexture kp::desktop_gl::p_glActiveTexture
#define glAttachShader kp::desktop_gl::p_glAttachShader
#define glBindBuffer kp::desktop_gl::p_glBindBuffer
#define glBindFramebuffer kp::desktop_gl::p_glBindFramebuffer
#define glBindTexture kp::desktop_gl::p_glBindTexture
#define glBindVertexArray kp::desktop_gl::p_glBindVertexArray
#define glBlendFunc kp::desktop_gl::p_glBlendFunc
#define glBufferData kp::desktop_gl::p_glBufferData
#define glClear kp::desktop_gl::p_glClear
#define glClearColor kp::desktop_gl::p_glClearColor
#define glCompileShader kp::desktop_gl::p_glCompileShader
#define glCopyTexSubImage2D kp::desktop_gl::p_glCopyTexSubImage2D
#define glCreateProgram kp::desktop_gl::p_glCreateProgram
#define glCreateShader kp::desktop_gl::p_glCreateShader
#define glDeleteBuffers kp::desktop_gl::p_glDeleteBuffers
#define glDeleteFramebuffers kp::desktop_gl::p_glDeleteFramebuffers
#define glDeleteProgram kp::desktop_gl::p_glDeleteProgram
#define glDeleteShader kp::desktop_gl::p_glDeleteShader
#define glDeleteTextures kp::desktop_gl::p_glDeleteTextures
#define glDeleteVertexArrays kp::desktop_gl::p_glDeleteVertexArrays
#define glDisable kp::desktop_gl::p_glDisable
#define glDrawArrays kp::desktop_gl::p_glDrawArrays
#define glEnable kp::desktop_gl::p_glEnable
#define glEnableVertexAttribArray kp::desktop_gl::p_glEnableVertexAttribArray
#define glFramebufferTexture2D kp::desktop_gl::p_glFramebufferTexture2D
#define glGenBuffers kp::desktop_gl::p_glGenBuffers
#define glGenerateMipmap kp::desktop_gl::p_glGenerateMipmap
#define glGenFramebuffers kp::desktop_gl::p_glGenFramebuffers
#define glGenTextures kp::desktop_gl::p_glGenTextures
#define glGenVertexArrays kp::desktop_gl::p_glGenVertexArrays
#define glGetError kp::desktop_gl::p_glGetError
#define glGetProgramInfoLog kp::desktop_gl::p_glGetProgramInfoLog
#define glGetProgramiv kp::desktop_gl::p_glGetProgramiv
#define glGetShaderInfoLog kp::desktop_gl::p_glGetShaderInfoLog
#define glGetShaderiv kp::desktop_gl::p_glGetShaderiv
#define glGetString kp::desktop_gl::p_glGetString
#define glGetUniformLocation kp::desktop_gl::p_glGetUniformLocation
#define glLinkProgram kp::desktop_gl::p_glLinkProgram
#define glPixelStorei kp::desktop_gl::p_glPixelStorei
#define glReadPixels kp::desktop_gl::p_glReadPixels
#define glScissor kp::desktop_gl::p_glScissor
#define glShaderSource kp::desktop_gl::p_glShaderSource
#define glTexImage2D kp::desktop_gl::p_glTexImage2D
#define glTexParameteri kp::desktop_gl::p_glTexParameteri
#define glTexSubImage2D kp::desktop_gl::p_glTexSubImage2D
#define glUniform1f kp::desktop_gl::p_glUniform1f
#define glUniform1i kp::desktop_gl::p_glUniform1i
#define glUniform2f kp::desktop_gl::p_glUniform2f
#define glUniform4fv kp::desktop_gl::p_glUniform4fv
#define glUseProgram kp::desktop_gl::p_glUseProgram
#define glVertexAttribPointer kp::desktop_gl::p_glVertexAttribPointer
#define glViewport kp::desktop_gl::p_glViewport
#endif
