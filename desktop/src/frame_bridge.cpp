#include "frame_bridge.h"

#include <algorithm>
#include <chrono>
#include <cstring>

#include "test_card.h"

namespace kp::desktop {

double FrameBridge::now_s() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void FrameBridge::push_frame(const kp::Frame &f) {
  if (!f.data || f.width <= 0 || f.height <= 0) return;
  const double t = now_s();
  const size_t stride = static_cast<size_t>(f.width) * 4;
  std::lock_guard<std::mutex> l(_m);
  if (f.width != _w || f.height != _h || _px.size() != stride * static_cast<size_t>(f.height)) {
    _px.resize(stride * static_cast<size_t>(f.height));
    _w = f.width;
    _h = f.height;
    f.copy_rows(_px.data(), 0, f.height);
    _full_dirty = true;
    _dirty_y0 = 0;
    _dirty_y1 = f.height;
  } else {
    const int y0 = std::clamp(f.y0, 0, f.height);
    const int y1 = std::clamp(f.y1, y0, f.height);
    if (y1 > y0) {
      std::memcpy(_px.data() + static_cast<size_t>(y0) * stride, f.data + static_cast<size_t>(y0) * stride,
                  static_cast<size_t>(y1 - y0) * stride);
      if (_full_dirty) {
        _dirty_y0 = 0;
        _dirty_y1 = _h;
      } else if (_dirty_y1 <= _dirty_y0) {
        _dirty_y0 = y0;
        _dirty_y1 = y1;
      } else {
        _dirty_y0 = std::min(_dirty_y0, y0);
        _dirty_y1 = std::max(_dirty_y1, y1);
      }
    }
  }
  _layer = f.layer;
  _have = true;
  _last_frame_s = t;
  if (_first_posted_s <= 0.0) _first_posted_s = t;
  if (f.times.t_first > 0.0) {
    if (f.y0 <= 0) _pending_lines.top_t = f.times.t_first;
    if (f.y1 >= f.height && f.times.t_last > 0.0) _pending_lines.bottom_t = f.times.t_last;
    kp::NewLines::Part p;
    p.first_t = f.times.t_first;
    if (f.times.t_last > 0.0 && t >= f.times.t_last) p.to_screen_ms = static_cast<float>((t - f.times.t_last) * 1e3);
    _pending_lines.parts.push_back(p);
  }
  if (_hold_until_s > 0.0 && f.finished()) _hold_until_s = 0.0;
}

void FrameBridge::push_test_card(int w, int h, int tick) {
  std::vector<uint8_t> px;
  kp::test_card(px, w, h, tick);
  const double t = now_s();
  std::lock_guard<std::mutex> l(_m);
  _px.swap(px);
  _w = w;
  _h = h;
  _layer.reset();
  _have = true;
  _full_dirty = true;
  _dirty_y0 = 0;
  _dirty_y1 = h;
  _last_frame_s = t;
  _hold_until_s = 0.0;
}

void FrameBridge::hold(int ms) {
  std::lock_guard<std::mutex> l(_m);
  _hold_until_s = ms > 0 ? now_s() + ms * 1e-3 : 0.0;
}

void FrameBridge::clear() {
  std::lock_guard<std::mutex> l(_m);
  _have = false;
  _full_dirty = false;
  _dirty_y0 = _dirty_y1 = 0;
  _layer.reset();
  _hold_until_s = 0.0;
  _pending_lines = {};
  _first_posted_s = 0.0;
}

void FrameBridge::sync_and_draw(kp::VideoRenderer &renderer, int view_w, int view_h, const kp::ViewOpts &view,
                                const kp::Preview &preview, float inset, const std::string &label, float display_hz) {
  const double t = now_s();
  bool have = false;
  bool upload = false;
  int w = 0, h = 0, y0 = 0, y1 = 0;
  double age_s = 1e9;
  bool holding = false;
  std::shared_ptr<const kp::PictureLayer> layer;
  kp::NewLines lines;
  double posted_s = 0.0;
  std::vector<uint8_t> copy;

  {
    std::lock_guard<std::mutex> l(_m);
    have = _have;
    w = _w;
    h = _h;
    layer = _layer;
    holding = _hold_until_s > t;
    if (have) age_s = std::max(0.0, t - _last_frame_s);
    if (have && (_full_dirty || _dirty_y1 > _dirty_y0)) {
      upload = true;
      y0 = _full_dirty ? 0 : _dirty_y0;
      y1 = _full_dirty ? _h : _dirty_y1;
      copy = _px;
      _full_dirty = false;
      _dirty_y0 = _dirty_y1 = 0;
    }
    if (upload) {
      lines = std::move(_pending_lines);
      _pending_lines = {};
      posted_s = _first_posted_s;
      _first_posted_s = 0.0;
    }
  }

  if (upload && !copy.empty()) {
    renderer.upload(copy.data(), w, h, y0, y1);
    renderer.set_layer(layer);
  } else if (!have && renderer.has_picture()) {
    renderer.clear();
  }

  float target_gain = 0.0f;
  float bright = 1.0f;
  if (have) {
    if (holding) {
      target_gain = 1.0f;
      bright = 0.45f;
    } else if (age_s < 1.5) {
      target_gain = 1.0f;
      bright = 1.0f;
    } else {
      target_gain = 0.0f;
    }
  }
  const float alpha = 0.18f;
  _last_gain = _last_gain + (target_gain - _last_gain) * alpha;
  if (std::abs(target_gain - _last_gain) < 0.01f) _last_gain = target_gain;

  kp::Scene scene;
  scene.preview = preview;
  scene.inset = inset;
  scene.gain = have ? _last_gain : 0.0f;
  scene.bright = bright;
  scene.label = label;

  const double swap_t0 = now_s();
  renderer.draw(0, view_w, view_h, view, scene);
  const double swap_t1 = now_s();

  if (upload && (!lines.parts.empty() || lines.top_t > 0.0 || lines.bottom_t > 0.0)) {
    kp::LatencyMeter::Present p;
    p.t = swap_t1;
    p.posted = posted_s;
    p.swap_ms = static_cast<float>((swap_t1 - swap_t0) * 1e3);
    std::lock_guard<std::mutex> l(_m);
    _latency.presented(p, lines);
    if (_lat_window_s <= 0.0) _lat_window_s = swap_t1;
  }

  {
    std::lock_guard<std::mutex> l(_m);
    if (_lat_window_s > 0.0 && swap_t1 - _lat_window_s >= 0.5) {
      _lat_stats = _latency.take(swap_t1, display_hz, false);
      _lat_window_s = swap_t1;
    }
  }
}

bool FrameBridge::has_picture() const {
  std::lock_guard<std::mutex> l(_m);
  return _have;
}

bool FrameBridge::is_holding() const {
  std::lock_guard<std::mutex> l(_m);
  return _hold_until_s > now_s();
}

int FrameBridge::width() const {
  std::lock_guard<std::mutex> l(_m);
  return _w;
}

int FrameBridge::height() const {
  std::lock_guard<std::mutex> l(_m);
  return _h;
}

kp::LatencyStats FrameBridge::latency_stats() const {
  std::lock_guard<std::mutex> l(_m);
  return _lat_stats;
}

double FrameBridge::last_frame_age_s() const {
  std::lock_guard<std::mutex> l(_m);
  return _have ? std::max(0.0, now_s() - _last_frame_s) : 1e9;
}

}  // namespace kp::desktop
