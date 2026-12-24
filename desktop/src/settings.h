#pragma once

#include <string>

#include "video.h"
#include "video_renderer.h"

namespace kp::desktop {

struct DesktopSettings {
  // Channel / System
  bool hdz = false;
  char band = 'R';
  double channel_mhz = 5769.0;  // R4

  // Spectrum
  int spectrum_system = 0;  // 0=Analog, 1=DJI, 2=HDZero
  int dji_model = 0;        // 0=V1/V2, 1=O3, 2=O4

  // Picture (Analog)
  bool weak_signal = true;
  bool hold_torn = true;
  bool noise_filter = true;
  bool comb = true;
  bool smooth_lines = true;
  bool auto_levels = true;

  // Picture (HDZero)
  bool hdz_show_osd = true;
  bool hdz_hide_bad_blocks = true;

  // View
  int aspect_mode = 0;  // 0=4:3, 1=16:9
  int fit_mode = 0;     // 0=Fit, 1=Stretch, 2=Crop
  float scale = 1.0f;
  bool stereo = false;  // Goggles mode
  float goggles_scale = 0.85f;
  float eye_shift = 0.0f;
  float offset_x = 0.0f;
  float offset_y = 0.0f;
  bool vsync = true;
  bool show_hud = true;

  // Signal
  int diversity = 1;       // 0=Off, 1=Combine, 2=Best
  int rate_mode = 0;       // 0=Auto (40 w/ fallback), 1=40 MS/s, 2=20 MS/s
  bool offset_tuning = true;
  bool blind_spot_repair = true;
  bool gain_auto = true;
  float gain_db = 30.0f;
  bool auto_winusb = true;

  // DVR
  bool auto_record = false;
  bool record_osd = true;
  int dvr_quality = 1;  // 0=Low, 1=Balanced, 2=Best, 3=Custom
  int dvr_custom_mbps = 12;
  int dvr_keep_gb = 0;  // 0=All, else 1/5/20
  std::string dvr_dir;

  // Window
  int win_w = 1280;
  int win_h = 720;

  PictureOpts picture_opts() const {
    PictureOpts p;
    p.comb = comb;
    p.smooth_lines = smooth_lines;
    p.hold_torn = hold_torn;
    p.noise_filter = noise_filter;
    p.follow_carrier = weak_signal;
    p.auto_levels = auto_levels;
    p.strips = !vsync;
    return p;
  }

  ViewOpts view_opts() const {
    ViewOpts v;
    v.aspect = aspect_mode == 1 ? (16.f / 9.f) : (4.f / 3.f);
    v.fit = fit_mode == 1 ? Fit::Stretch : fit_mode == 2 ? Fit::Crop : Fit::Fit;
    v.scale = stereo ? goggles_scale : scale;
    v.stereo = stereo;
    v.eye_shift = eye_shift;
    v.offset_x = offset_x;
    v.offset_y = offset_y;
    return v;
  }
};

std::string settings_path();
std::string default_dvr_dir();
std::string default_capture_dir();
DesktopSettings settings_load();
bool settings_save(const DesktopSettings &s);
bool open_folder_in_os(const std::string &path);

}  // namespace kp::desktop
