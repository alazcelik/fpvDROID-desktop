#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "radio.h"
#include "settings.h"

namespace kp::desktop {

struct AdapterInfo {
  uint16_t vid = 0;
  uint16_t pid = 0;
  std::string name;
  int bus = -1;
  std::string port;
  bool superspeed = false;
  std::string key() const;
};

struct PilotInfo {
  double mhz = 0;
  std::string kind;
  std::string name;
  std::string std_name;
  float snr = 0;
  float evm = 0;
};

struct SpectrumCarrier {
  double mhz = 0;
  double width = 0;
  float snr = 0;
  std::string kind;
};

struct SpectrumSignal {
  double lo_mhz = 0;
  double hi_mhz = 0;
  std::string kind;
  std::string label;
  bool active = false;
};

struct SpectrumData {
  double first_mhz = 0;
  double bin_mhz = 0;
  std::vector<float> db;  // < -500 means unseen
  std::vector<SpectrumCarrier> carriers;
  std::vector<SpectrumSignal> signals;
  double at_mhz = 0;
  double at_width_mhz = 0;
  int sweeps = 0;
};

struct StreamTestStatus {
  bool active = false;
  bool done = false;
  int rate_msps = 0;
  double elapsed_s = 0;
  double total_s = 15.0;
  uint64_t banks = 0;
  uint64_t expected = 0;
  uint64_t lost = 0;
  int bad_seconds = 0;
  uint64_t restarts = 0;
  uint64_t decode_dropped = 0;
  double loss_pct = 0;
  std::string verdict;
  std::string raw_json;
};

struct IqRecordingStatus {
  bool waiting = false;
  bool busy = false;
  bool writing_out = false;
  double done_s = 0;
  double total_s = 0;
  double written = 0;
  std::string last;
  std::string last_end;
};

struct StatusSnapshot {
  bool open = false;
  bool usb3 = false;
  std::string chip;
  std::string rx_state;
  std::string rx_error;
  std::string last_fault;
  std::string mode = "idle";
  std::string kind = "analog";
  double freq_hz = 0;
  double watch_hz = 0;
  double fs = 0;
  int watch_msps = 0;
  bool fallback = false;
  bool dead = false;
  bool wedged = false;
  uint64_t banks = 0;
  uint64_t dropped = 0;
  uint64_t decode_dropped = 0;
  uint64_t stream_dropped = 0;
  uint64_t restarts = 0;
  uint64_t unwedged = 0;
  uint64_t holed = 0;
  double dsp_load = 0;
  double decode_load = 0;
  double demod_load = 0;
  double gain_db = 0;
  bool gain_auto = true;
  bool locked = false;
  bool holding = false;
  float lock_frac = 0;
  std::string video_std = "?";
  double video_rate = 0;
  float fps = 0;
  bool colour = false;
  float snr_db = -1;
  double carrier_mhz = 0;
  std::string diversity_mode = "off";
  int active_ant = 0;
  int ant_switches = 0;
  float snr_a = 0;
  float snr_b = 0;
  float snr_c = 0;
  float b_share = 0;
  float coherence = 0;
  int lag = 0;
  bool lag_measured = false;
  // HDZero
  std::string hdz_mode;
  float hdz_evm_db = 0;
  uint64_t hdz_blocks = 0;
  uint64_t hdz_bad_blocks = 0;
  std::string hdz_fc;
  std::string hdz_aspect;
  int scan_step = 0;
  int scan_steps = 0;
  std::vector<PilotInfo> pilots;
  StreamTestStatus test;
  IqRecordingStatus iq_rec;
};

class DesktopUsbLink {
public:
  enum class State { NoAdapter, Switching, Opening, Reopening, Running, Waiting, Failed };

  DesktopUsbLink(kp::FrameSink frames, kp::PictureKeeper keeper, bool sim_mode,
                 std::function<void()> on_radio_up, std::function<void(int)> on_hold_picture);
  ~DesktopUsbLink();
  DesktopUsbLink(const DesktopUsbLink &) = delete;
  DesktopUsbLink &operator=(const DesktopUsbLink &) = delete;

  void start();
  void stop();
  void shutdown();
  void tick(const DesktopSettings &s);  // Call periodically from UI thread

  void retry_now();
  void reconnect();
  void force_usb3_switch();
  void set_auto_winusb(bool on);
  void pause_auto_winusb(bool paused);
  void switch_driver_to_winusb();
  void restore_wifi_driver();
  void apply_settings(const DesktopSettings &s, bool retune_if_needed);
  void tune(double mhz, bool hdz);
  void scan(double prefer_mhz = 0, bool prefer_hdz = false);
  void sweep(double lo_mhz, double hi_mhz);
  void stop_sweep(double resume_mhz, bool hdz);
  void start_usb_check(int rate_sel, double seconds);
  void start_iq_capture(double seconds, const std::string &prefix);
  bool load_osd_font(const uint32_t *argb, int w, int h);

  State state() const;
  std::string message() const;
  std::string cause() const;
  bool usb2() const;
  bool is_sim() const { return _sim_mode; }
  AdapterInfo adapter() const;
  StatusSnapshot status() const;
  SpectrumData fetch_spectrum(double lo_mhz, double hi_mhz);

  static std::vector<AdapterInfo> enumerate_adapters();
  static std::string friendly_name(uint16_t vid, uint16_t pid);
  static const char *state_name(State st);

private:
  void worker_loop();
  void enqueue(std::function<void()> fn);
  void set_state(State st, const std::string &msg = "", const std::string &why = "");
  void open_adapter(State kind, const std::string &note, bool force_switch);
  void poll_status();

  kp::Radio _radio;
  bool _sim_mode = false;
  std::function<void()> _on_radio_up;
  std::function<void(int)> _on_hold_picture;
  std::atomic<bool> _auto_winusb{true};
  std::atomic<bool> _auto_winusb_paused{false};

  mutable std::mutex _m;
  State _state = State::NoAdapter;
  std::string _message;
  std::string _cause;
  bool _usb2 = false;
  AdapterInfo _adapter;
  StatusSnapshot _status;
  std::string _switched_key;
  int _failures = 0;
  double _next_try_s = 0.0;
  double _switch_deadline_s = 0.0;
  double _last_poll_s = 0.0;
  double _last_scan_s = 0.0;
  double _banks_moved_s = 0.0;
  uint64_t _last_banks = 0;
  uint64_t _gen = 0;
  bool _started = false;
  bool _opening = false;
  bool _holding = false;
  bool _need_reapply = false;

  // Single ordered worker thread for blocking USB / open / close calls
  std::mutex _wm;
  std::condition_variable _wcv;
  std::deque<std::function<void()>> _wjobs;
  bool _wquit = false;
  std::thread _worker;
};

}  // namespace kp::desktop
