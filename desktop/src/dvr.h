#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "picture_layer.h"
#include "settings.h"
#include "video.h"

namespace kp::desktop {

struct DvrFolderStats {
  int clip_count = 0;
  uint64_t total_bytes = 0;
  uint64_t free_bytes = 0;
};

class DvrRecorder {
public:
  DvrRecorder();
  ~DvrRecorder();
  DvrRecorder(const DvrRecorder &) = delete;
  DvrRecorder &operator=(const DvrRecorder &) = delete;

  bool start(int width, int height, int fps, const std::string &label, const DesktopSettings &s, std::string *err = nullptr);
  void stop();
  void on_retune();

  // Called from Radio PictureKeeper (non-blocking: drops frames if encoder queue is full).
  void keep_frame(const kp::Frame &f, kp::PictureBuffer &picture, bool record_osd);
  // Direct push for test card frames.
  void push_rgbx(const uint8_t *rgbx, int w, int h, const std::shared_ptr<const kp::PictureLayer> &layer, bool record_osd);

  // Drives Auto-record state machine (call periodically from UI thread).
  void tick_auto(bool enabled, bool locked, int width, int height, int fps, const std::string &label,
                 const DesktopSettings &s);

  bool is_recording() const { return _recording.load(); }
  double elapsed_s() const;
  uint64_t frames_written() const { return _frames_written.load(); }
  uint64_t frames_dropped() const { return _frames_dropped.load(); }
  std::string current_path() const;
  std::string last_error() const;
  std::string last_saved() const;

  static int bitrate_kbps(const DesktopSettings &s, int w, int h, int fps);
  static bool ffmpeg_available();
  static DvrFolderStats folder_stats(const std::string &dir);
  static int prune_folder(const std::string &dir, int keep_gb);

private:
  struct QueuedFrame {
    std::vector<uint8_t> rgbx;
    int w = 0, h = 0;
    std::shared_ptr<const kp::PictureLayer> layer;
    bool record_osd = true;
  };

  void writer_loop(std::string path, int w, int h, int fps, int kbps, std::string dir, int keep_gb);
  static void composite_layer(uint8_t *rgbx, int w, int h, const kp::PictureLayer &layer);

  mutable std::mutex _m;
  std::condition_variable _cv;
  std::deque<QueuedFrame> _q;
  static constexpr size_t kMaxQueue = 45;

  std::atomic<bool> _recording{false};
  bool _stop_req = false;
  std::atomic<uint64_t> _frames_written{0};
  std::atomic<uint64_t> _frames_dropped{0};
  std::thread _worker;

  int _w = 0, _h = 0, _fps = 60;
  double _start_s = 0.0;
  std::string _current_path;
  std::string _last_saved;
  std::string _last_error;

  // Auto-record state
  double _locked_since_s = 0.0;
  double _lost_since_s = 0.0;
  bool _auto_started = false;
  bool _manual_inhibited = false;
};

}  // namespace kp::desktop
