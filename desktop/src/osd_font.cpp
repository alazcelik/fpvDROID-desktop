#include "osd_font.h"

#include <cstddef>

#include "btfl_000_bmp.h"

namespace kp::desktop {

bool load_embedded_osd_font(std::vector<uint32_t> &argb, int &w, int &h) {
  const unsigned char *d = BTFL_000_bmp;
  const size_t n = BTFL_000_bmp_len;
  if (n < 54 || d[0] != 'B' || d[1] != 'M') return false;
  const auto u32 = [&](size_t at) {
    return uint32_t(d[at]) | uint32_t(d[at + 1]) << 8 | uint32_t(d[at + 2]) << 16 | uint32_t(d[at + 3]) << 24;
  };
  const uint32_t off = u32(10);
  const int bpp = d[28] | (d[29] << 8);
  const int signed_h = static_cast<int>(static_cast<int32_t>(u32(22)));
  w = static_cast<int>(u32(18));
  h = signed_h < 0 ? -signed_h : signed_h;
  if (w <= 0 || h <= 0 || (bpp != 24 && bpp != 32)) return false;
  const size_t stride = (static_cast<size_t>(w) * (bpp / 8) + 3) & ~size_t(3);
  if (off + stride * static_cast<size_t>(h) > n) return false;
  argb.resize(static_cast<size_t>(w) * static_cast<size_t>(h));
  for (int y = 0; y < h; y++) {
    // Positive BMP height means bottom row first (matching native/tools/hdz_replay.cpp load_bmp).
    const unsigned char *row = d + off + stride * static_cast<size_t>(signed_h < 0 ? y : h - 1 - y);
    for (int x = 0; x < w; x++) {
      const unsigned char *p = row + x * (bpp / 8);
      argb[static_cast<size_t>(y) * w + x] =
          0xff000000u | uint32_t(p[2]) << 16 | uint32_t(p[1]) << 8 | uint32_t(p[0]);
    }
  }
  return true;
}

}  // namespace kp::desktop
