#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "latency.h"
#include "picture_layer.h"
#include "video.h"
#include "video_renderer.h"

namespace kp::desktop {

class FrameBridge {
public:
  // Called from the decoder thread (FrameSink).
  void push_frame(const kp::Frame &f);
  // Generates and pushes the built-in test card (when --test-card or Test Card toggle is on).
  void push_test_card(int w, int h, int tick);
  // Keeps the last picture on screen (dimmed) for `ms` milliseconds during adapter reopen.
  void hold(int ms);
  // Clears the picture back to NO SIGNAL.
  void clear();

  // Render thread: uploads dirty rows, draws via VideoRenderer, and tracks latency.
  void sync_and_draw(kp::VideoRenderer &renderer, int view_w, int view_h, const kp::ViewOpts &view,
                     const kp::Preview &preview, float inset, const std::string &label, float display_hz);

  bool has_picture() const;
  bool is_holding() const;
  int width() const;
  int height() const;
  kp::LatencyStats latency_stats() const;
  double last_frame_age_s() const;

private:
  static double now_s();

  mutable std::mutex _m;
  std::vector<uint8_t> _px;
  int _w = 0, _h = 0;
  bool _have = false;
  bool _full_dirty = false;
  int _dirty_y0 = 0, _dirty_y1 = 0;
  std::shared_ptr<const kp::PictureLayer> _layer;
  kp::NewLines _pending_lines;
  double _last_frame_s = 0.0;
  double _first_posted_s = 0.0;
  double _hold_until_s = 0.0;
  double _lat_window_s = 0.0;
  kp::LatencyMeter _latency;
  kp::LatencyStats _lat_stats;
  float _last_gain = 0.0f;
};

}  // namespace kp::desktop
