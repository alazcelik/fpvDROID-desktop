#define FPV_GL_NO_MACROS
#include "desktop_gl.h"

#include <SDL.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace kp::desktop_gl {

#define FPV_GL_DEF(ret, name, args) ret(APIENTRY *p_##name) args = nullptr;
FPV_GL_FUNCS(FPV_GL_DEF)
#undef FPV_GL_DEF

namespace {
void *get_proc(const char *name) {
  void *p = SDL_GL_GetProcAddress(name);
#ifdef _WIN32
  if (!p) {
    static HMODULE gl_mod = GetModuleHandleA("opengl32.dll");
    if (!gl_mod) gl_mod = LoadLibraryA("opengl32.dll");
    if (gl_mod) p = reinterpret_cast<void *>(GetProcAddress(gl_mod, name));
  }
#endif
  return p;
}
}  // namespace

bool load() {
  bool ok = true;
#define FPV_GL_LOAD(ret, name, args)                                             \
  do {                                                                           \
    p_##name = reinterpret_cast<ret(APIENTRY *) args>(get_proc(#name));          \
    if (!p_##name) {                                                             \
      std::fprintf(stderr, "desktop_gl: missing GL symbol %s\n", #name);         \
      ok = false;                                                                \
    }                                                                            \
  } while (0);
  FPV_GL_FUNCS(FPV_GL_LOAD)
#undef FPV_GL_LOAD
  return ok;
}

const char *version_string() {
  return p_glGetString ? reinterpret_cast<const char *>(p_glGetString(GL_VERSION)) : "";
}

const char *renderer_string() {
  return p_glGetString ? reinterpret_cast<const char *>(p_glGetString(GL_RENDERER)) : "";
}

void read_framebuffer_rgb(int w, int h, std::vector<uint8_t> &rgb_top_down) {
  if (!p_glReadPixels || !p_glPixelStorei || w <= 0 || h <= 0) return;
  const size_t row_bytes = static_cast<size_t>(w) * 3;
  std::vector<uint8_t> flipped(row_bytes * static_cast<size_t>(h));
  p_glPixelStorei(GL_PACK_ALIGNMENT, 1);
  p_glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, flipped.data());
  rgb_top_down.resize(flipped.size());
  for (int y = 0; y < h; y++) {
    std::memcpy(rgb_top_down.data() + static_cast<size_t>(y) * row_bytes,
                flipped.data() + static_cast<size_t>(h - 1 - y) * row_bytes, row_bytes);
  }
}

}  // namespace kp::desktop_gl
