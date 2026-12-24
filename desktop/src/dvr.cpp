#include "dvr.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <sstream>

#include "log.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace kp::desktop {

namespace fs = std::filesystem;

namespace {
double now_s() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string timestamp_name(const std::string &label) {
  std::time_t t = std::time(nullptr);
  std::tm tm{};
#ifdef _WIN32
  localtime_s(&tm, &t);
#else
  localtime_r(&t, &tm);
#endif
  char buf[64];
  std::strftime(buf, sizeof buf, "%Y%m%d_%H%M%S", &tm);
  std::string clean;
  for (char c : label) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')
      clean += c;
  }
  if (clean.empty()) clean = "fpv";
  return std::string("fpvdroid_") + buf + "_" + clean + ".mp4";
}

#ifdef _WIN32
struct FfmpegPipe {
  HANDLE write_h = INVALID_HANDLE_VALUE;
  HANDLE proc_h = nullptr;

  bool open(const std::vector<std::string> &args) {
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof sa;
    sa.bInheritHandle = TRUE;
    HANDLE read_h = INVALID_HANDLE_VALUE;
    if (!CreatePipe(&read_h, &write_h, &sa, 0)) return false;
    SetHandleInformation(write_h, HANDLE_FLAG_INHERIT, 0);

    std::string cmd;
    for (size_t i = 0; i < args.size(); i++) {
      if (i) cmd += ' ';
      const bool q = args[i].find_first_of(" \t\"") != std::string::npos;
      if (q) cmd += '"';
      for (char c : args[i]) {
        if (c == '"') cmd += '\\';
        cmd += c;
      }
      if (q) cmd += '"';
    }
    int wlen = MultiByteToWideChar(CP_UTF8, 0, cmd.c_str(), -1, nullptr, 0);
    std::wstring wcmd(static_cast<size_t>(std::max(wlen, 1)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, cmd.c_str(), -1, wcmd.data(), wlen);

    HANDLE nul_h =
        CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = read_h;
    si.hStdOutput = (nul_h != INVALID_HANDLE_VALUE) ? nul_h : GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = (nul_h != INVALID_HANDLE_VALUE) ? nul_h : GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(nullptr, wcmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr,
                                   &si, &pi);
    CloseHandle(read_h);
    if (nul_h != INVALID_HANDLE_VALUE) CloseHandle(nul_h);
    if (!ok) {
      CloseHandle(write_h);
      write_h = INVALID_HANDLE_VALUE;
      return false;
    }
    CloseHandle(pi.hThread);
    proc_h = pi.hProcess;
    return true;
  }

  bool write_all(const void *data, size_t bytes) {
    const uint8_t *p = static_cast<const uint8_t *>(data);
    while (bytes > 0) {
      DWORD written = 0;
      const DWORD chunk = static_cast<DWORD>(std::min<size_t>(bytes, 1u << 20));
      if (!WriteFile(write_h, p, chunk, &written, nullptr) || written == 0) return false;
      p += written;
      bytes -= written;
    }
    return true;
  }

  int close() {
    if (write_h != INVALID_HANDLE_VALUE) {
      CloseHandle(write_h);
      write_h = INVALID_HANDLE_VALUE;
    }
    int exit_code = -1;
    if (proc_h) {
      WaitForSingleObject(proc_h, 15000);
      DWORD code = 1;
      if (GetExitCodeProcess(proc_h, &code)) exit_code = static_cast<int>(code);
      CloseHandle(proc_h);
      proc_h = nullptr;
    }
    return exit_code;
  }
};
#else
struct FfmpegPipe {
  int fd = -1;
  pid_t pid = -1;

  bool open(const std::vector<std::string> &args) {
    int fds[2];
    if (pipe(fds) != 0) return false;
    pid = fork();
    if (pid == 0) {
      dup2(fds[0], STDIN_FILENO);
      ::close(fds[0]);
      ::close(fds[1]);
      // Suppress noisy ffmpeg stderr unless debugging.
      int devnull = ::open("/dev/null", O_WRONLY);
      if (devnull >= 0) {
        dup2(devnull, STDOUT_FILENO);
        dup2(devnull, STDERR_FILENO);
        ::close(devnull);
      }
      std::vector<char *> argv;
      argv.reserve(args.size() + 1);
      for (const auto &a : args) argv.push_back(const_cast<char *>(a.c_str()));
      argv.push_back(nullptr);
      execvp(argv[0], argv.data());
      _exit(127);
    }
    ::close(fds[0]);
    if (pid < 0) {
      ::close(fds[1]);
      return false;
    }
    fd = fds[1];
    return true;
  }

  bool write_all(const void *data, size_t bytes) {
    const uint8_t *p = static_cast<const uint8_t *>(data);
    while (bytes > 0) {
      const ssize_t w = ::write(fd, p, bytes);
      if (w < 0 && errno == EINTR) continue;
      if (w <= 0) return false;
      p += w;
      bytes -= static_cast<size_t>(w);
    }
    return true;
  }

  int close() {
    if (fd >= 0) {
      ::close(fd);
      fd = -1;
    }
    int status = -1;
    if (pid > 0) {
      if (waitpid(pid, &status, 0) == pid && WIFEXITED(status)) status = WEXITSTATUS(status);
      else status = -1;
      pid = -1;
    }
    return status;
  }
};
#endif

}  // namespace

DvrRecorder::DvrRecorder() = default;
DvrRecorder::~DvrRecorder() { stop(); }

int DvrRecorder::bitrate_kbps(const DesktopSettings &s, int w, int h, int fps) {
  if (s.dvr_quality == 3) return std::clamp(s.dvr_custom_mbps, 1, 100) * 1000;
  const double px_rate = static_cast<double>(std::max(w, 160)) * std::max(h, 120) * std::max(fps, 15);
  const double base_ref = 720.0 * 484.0 * 60.0;
  const double scale = std::clamp(px_rate / base_ref, 0.5, 6.0);
  const double base_kbps = s.dvr_quality == 0 ? 4000.0 : s.dvr_quality == 2 ? 16000.0 : 8000.0;
  return static_cast<int>(base_kbps * scale);
}

bool DvrRecorder::ffmpeg_available() {
  static const bool available = [] {
#ifdef _WIN32
    FfmpegPipe p;
    if (!p.open({"ffmpeg", "-version"})) return false;
    return p.close() == 0;
#else
    return std::system("command -v ffmpeg >/dev/null 2>&1") == 0;
#endif
  }();
  return available;
}

bool DvrRecorder::start(int width, int height, int fps, const std::string &label, const DesktopSettings &s,
                        std::string *err) {
  if (_recording.load()) return true;
  if (width <= 0 || height <= 0) {
    if (err) *err = "No video size yet";
    return false;
  }
  const std::string dir = s.dvr_dir.empty() ? default_dvr_dir() : s.dvr_dir;
  std::error_code ec;
  fs::create_directories(dir, ec);
  if (ec) {
    const std::string msg = "Cannot create DVR folder: " + ec.message();
    {
      std::lock_guard<std::mutex> l(_m);
      _last_error = msg;
    }
    if (err) *err = msg;
    return false;
  }
  // Ensure even dimensions for yuv420p.
  const int ew = width & ~1;
  const int eh = height & ~1;
  const int efps = std::clamp(fps, 24, 120);
  const int kbps = bitrate_kbps(s, ew, eh, efps);
  const std::string path = (fs::path(dir) / timestamp_name(label)).string();

  if (_worker.joinable()) _worker.join();
  {
    std::lock_guard<std::mutex> l(_m);
    _q.clear();
    _stop_req = false;
    _w = ew;
    _h = eh;
    _fps = efps;
    _start_s = now_s();
    _current_path = path;
    _last_error.clear();
  }
  _frames_written = 0;
  _frames_dropped = 0;
  _recording = true;
  _worker = std::thread(&DvrRecorder::writer_loop, this, path, ew, eh, efps, kbps, dir, s.dvr_keep_gb);
  KP_LOGI("dvr: recording started -> %s (%dx%d @ %d fps, %d kbps)", path.c_str(), ew, eh, efps, kbps);
  return true;
}

void DvrRecorder::stop() {
  if (!_worker.joinable() && !_recording.load()) return;
  const bool was_auto = _auto_started;
  {
    std::lock_guard<std::mutex> l(_m);
    _stop_req = true;
  }
  _cv.notify_all();
  if (_worker.joinable()) _worker.join();
  _recording = false;
  if (!was_auto) _manual_inhibited = true;
  _auto_started = false;
}

void DvrRecorder::on_retune() {
  _manual_inhibited = false;
  _locked_since_s = 0.0;
  _lost_since_s = 0.0;
  if (_recording.load()) {
    // Save current clip when changing channel, matching Android DVR behavior.
    const bool prev = _manual_inhibited;
    stop();
    _manual_inhibited = prev;
  }
}

void DvrRecorder::keep_frame(const kp::Frame &f, kp::PictureBuffer &picture, bool record_osd) {
  if (!_recording.load() || !f.finished() || !picture || f.width <= 0 || f.height <= 0) return;
  QueuedFrame qf;
  qf.w = f.width & ~1;
  qf.h = f.height & ~1;
  qf.layer = record_osd ? f.layer : nullptr;
  qf.record_osd = record_osd;
  const size_t src_stride = static_cast<size_t>(f.width) * 4;
  const size_t dst_stride = static_cast<size_t>(qf.w) * 4;
  qf.rgbx.resize(dst_stride * static_cast<size_t>(qf.h));
  if (f.width == qf.w && f.height == qf.h && !f.rest && picture->size() >= qf.rgbx.size()) {
    std::memcpy(qf.rgbx.data(), picture->data(), qf.rgbx.size());
  } else {
    for (int y = 0; y < qf.h; y++) {
      std::memcpy(qf.rgbx.data() + static_cast<size_t>(y) * dst_stride,
                  f.data + static_cast<size_t>(y) * src_stride, dst_stride);
    }
  }
  std::lock_guard<std::mutex> l(_m);
  if (!_recording.load() || _stop_req) return;
  if (_q.size() >= kMaxQueue) {
    _frames_dropped++;
    return;
  }
  _q.push_back(std::move(qf));
  _cv.notify_one();
}

void DvrRecorder::push_rgbx(const uint8_t *rgbx, int w, int h, const std::shared_ptr<const kp::PictureLayer> &layer,
                            bool record_osd) {
  if (!_recording.load() || !rgbx || w <= 0 || h <= 0) return;
  QueuedFrame qf;
  qf.w = w & ~1;
  qf.h = h & ~1;
  qf.layer = record_osd ? layer : nullptr;
  qf.record_osd = record_osd;
  const size_t src_stride = static_cast<size_t>(w) * 4;
  const size_t dst_stride = static_cast<size_t>(qf.w) * 4;
  qf.rgbx.resize(dst_stride * static_cast<size_t>(qf.h));
  for (int y = 0; y < qf.h; y++) {
    std::memcpy(qf.rgbx.data() + static_cast<size_t>(y) * dst_stride,
                rgbx + static_cast<size_t>(y) * src_stride, dst_stride);
  }
  std::lock_guard<std::mutex> l(_m);
  if (!_recording.load() || _stop_req) return;
  if (_q.size() >= kMaxQueue) {
    _frames_dropped++;
    return;
  }
  _q.push_back(std::move(qf));
  _cv.notify_one();
}

void DvrRecorder::tick_auto(bool enabled, bool locked, int width, int height, int fps, const std::string &label,
                            const DesktopSettings &s) {
  if (!enabled) {
    _locked_since_s = 0.0;
    _lost_since_s = 0.0;
    return;
  }
  const double t = now_s();
  if (locked) {
    _lost_since_s = 0.0;
    if (_locked_since_s <= 0.0) _locked_since_s = t;
    if (!_recording.load() && !_manual_inhibited && (t - _locked_since_s >= 1.0) && width > 0 && height > 0) {
      _auto_started = true;
      start(width, height, fps, label, s);
    }
  } else {
    _locked_since_s = 0.0;
    if (_lost_since_s <= 0.0) _lost_since_s = t;
    if (t - _lost_since_s >= 10.0) {
      _manual_inhibited = false;
      if (_recording.load() && _auto_started) stop();
    }
  }
}

double DvrRecorder::elapsed_s() const {
  if (!_recording.load()) return 0.0;
  std::lock_guard<std::mutex> l(_m);
  return std::max(0.0, now_s() - _start_s);
}

std::string DvrRecorder::current_path() const {
  std::lock_guard<std::mutex> l(_m);
  return _current_path;
}

std::string DvrRecorder::last_error() const {
  std::lock_guard<std::mutex> l(_m);
  return _last_error;
}

std::string DvrRecorder::last_saved() const {
  std::lock_guard<std::mutex> l(_m);
  return _last_saved;
}

void DvrRecorder::composite_layer(uint8_t *rgbx, int w, int h, const kp::PictureLayer &layer) {
  const int lw = layer.width, lh = layer.height;
  if (lw <= 0 || lh <= 0) return;
  std::vector<uint8_t> overlay(static_cast<size_t>(lw) * lh * 4, 0);
  uint64_t seen = 0;
  layer.changes(seen, [&](int lo, int hi, const uint8_t *px) {
    std::memcpy(overlay.data() + static_cast<size_t>(lo) * lw * 4, px, static_cast<size_t>(hi - lo) * lw * 4);
  });
  for (int y = 0; y < h; y++) {
    const int sy = std::clamp(y * lh / h, 0, lh - 1);
    for (int x = 0; x < w; x++) {
      const int sx = std::clamp(x * lw / w, 0, lw - 1);
      const uint8_t *sp = overlay.data() + (static_cast<size_t>(sy) * lw + sx) * 4;
      if (sp[3] == 0) continue;
      uint8_t *dp = rgbx + (static_cast<size_t>(y) * w + x) * 4;
      const float a = sp[3] / 255.0f;
      const float inv = 1.0f - a;
      dp[0] = static_cast<uint8_t>(dp[0] * inv + sp[0] * a + 0.5f);
      dp[1] = static_cast<uint8_t>(dp[1] * inv + sp[1] * a + 0.5f);
      dp[2] = static_cast<uint8_t>(dp[2] * inv + sp[2] * a + 0.5f);
    }
  }
}

void DvrRecorder::writer_loop(std::string path, int w, int h, int fps, int kbps, std::string dir, int keep_gb) {
  FfmpegPipe pipe;
  const std::vector<std::string> args = {
      "ffmpeg", "-y", "-loglevel", "error",
      "-f", "rawvideo", "-pixel_format", "rgb0",
      "-video_size", std::to_string(w) + "x" + std::to_string(h),
      "-framerate", std::to_string(fps),
      "-i", "-",
      "-c:v", "libx264", "-preset", "veryfast", "-pix_fmt", "yuv420p",
      "-b:v", std::to_string(kbps) + "k",
      "-maxrate", std::to_string(kbps * 3 / 2) + "k",
      "-bufsize", std::to_string(kbps * 2) + "k",
      "-movflags", "+faststart",
      path,
  };
  if (!pipe.open(args)) {
    std::lock_guard<std::mutex> l(_m);
    _last_error = "Failed to start ffmpeg (is ffmpeg installed and on PATH?)";
    _recording = false;
    KP_LOGE("dvr: %s", _last_error.c_str());
    return;
  }

  for (;;) {
    QueuedFrame qf;
    {
      std::unique_lock<std::mutex> l(_m);
      _cv.wait(l, [&] { return !_q.empty() || _stop_req; });
      if (_q.empty() && _stop_req) break;
      qf = std::move(_q.front());
      _q.pop_front();
    }
    if (qf.w != w || qf.h != h) continue;
    if (qf.record_osd && qf.layer) composite_layer(qf.rgbx.data(), w, h, *qf.layer);
    if (!pipe.write_all(qf.rgbx.data(), qf.rgbx.size())) {
      std::lock_guard<std::mutex> l(_m);
      _last_error = "ffmpeg pipe closed unexpectedly";
      break;
    }
    _frames_written++;
  }

  const int rc = pipe.close();
  _recording = false;
  {
    std::lock_guard<std::mutex> l(_m);
    if (rc == 0 && _frames_written.load() > 0) {
      _last_saved = path;
      KP_LOGI("dvr: saved %s (%llu frames, %llu dropped)", path.c_str(),
              static_cast<unsigned long long>(_frames_written.load()),
              static_cast<unsigned long long>(_frames_dropped.load()));
    } else if (_last_error.empty()) {
      _last_error = "ffmpeg exited with code " + std::to_string(rc);
      KP_LOGE("dvr: %s", _last_error.c_str());
    }
  }
  if (keep_gb > 0) prune_folder(dir, keep_gb);
}

DvrFolderStats DvrRecorder::folder_stats(const std::string &dir) {
  DvrFolderStats st;
  std::error_code ec;
  if (!fs::exists(dir, ec)) {
    fs::path p = dir;
    while (!p.empty() && !fs::exists(p, ec)) p = p.parent_path();
    if (!p.empty()) {
      auto sp = fs::space(p, ec);
      if (!ec) st.free_bytes = sp.available;
    }
    return st;
  }
  for (const auto &entry : fs::directory_iterator(dir, ec)) {
    if (!entry.is_regular_file(ec)) continue;
    const std::string name = entry.path().filename().string();
    if (name.rfind("fpvdroid_", 0) == 0 && entry.path().extension() == ".mp4") {
      st.clip_count++;
      st.total_bytes += entry.file_size(ec);
    }
  }
  auto sp = fs::space(dir, ec);
  if (!ec) st.free_bytes = sp.available;
  return st;
}

int DvrRecorder::prune_folder(const std::string &dir, int keep_gb) {
  if (keep_gb <= 0) return 0;
  std::error_code ec;
  if (!fs::exists(dir, ec)) return 0;
  struct Clip {
    fs::path path;
    uint64_t size = 0;
    fs::file_time_type mtime;
  };
  std::vector<Clip> clips;
  uint64_t total = 0;
  for (const auto &entry : fs::directory_iterator(dir, ec)) {
    if (!entry.is_regular_file(ec)) continue;
    const std::string name = entry.path().filename().string();
    if (name.rfind("fpvdroid_", 0) == 0 && entry.path().extension() == ".mp4") {
      uint64_t sz = entry.file_size(ec);
      clips.push_back({entry.path(), sz, entry.last_write_time(ec)});
      total += sz;
    }
  }
  std::sort(clips.begin(), clips.end(), [](const Clip &a, const Clip &b) { return a.mtime < b.mtime; });
  const uint64_t limit = static_cast<uint64_t>(keep_gb) * 1024ull * 1024ull * 1024ull;
  int removed = 0;
  // Always keep the newest clip (clips.size() > 1).
  for (size_t i = 0; i + 1 < clips.size() && total > limit; i++) {
    if (fs::remove(clips[i].path, ec)) {
      total -= clips[i].size;
      removed++;
    }
  }
  return removed;
}

}  // namespace kp::desktop
