#pragma once
#include <cstdint>
#include <vector>

namespace kp::desktop {

// Decodes the embedded Betaflight HDZero OSD font (BTFL_000.bmp) into top-row-first
// 0xAARRGGBB pixels, matching the format expected by kp::Radio::set_osd_font().
bool load_embedded_osd_font(std::vector<uint32_t> &argb, int &w, int &h);

}  // namespace kp::desktop
