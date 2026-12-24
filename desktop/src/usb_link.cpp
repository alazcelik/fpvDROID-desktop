#include "usb_link.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <nlohmann/json.hpp>

#ifdef _WIN32
#include <winsock2.h>
#endif
#include <libusb.h>

#include "log.h"
#include "session.h"
#include "usbmode.h"
#include "win_driver.h"

namespace kp::desktop {

using nlohmann::json;

namespace {
double now_s() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string port_path(libusb_device *d) {
  uint8_t ports[8];
  const int n = libusb_get_port_numbers(d, ports, sizeof ports);
  std::string s;
  for (int i = 0; i < n; i++) s += (i ? "." : "") + std::to_string(ports[i]);
  return s;
}

std::string os_permission_hint() {
#ifdef _WIN32
  if (!win_driver::is_elevated()) {
    return "Windows: restart as Admin for auto-WinUSB, or install WinUSB via Zadig.";
  }
  return "Windows: auto-WinUSB could not bind the adapter (see Signal -> Setup Guide / Zadig).";
#else
  return "Linux: unload rtw88_8822bu and install the udev rule (scripts/linux-setup-adapter.sh).";
#endif
}

std::string os_busy_hint() {
#ifdef _WIN32
  return "Adapter in use. Close other apps or click Switch to WinUSB in the Signal tab.";
#else
  return "Adapter in use (likely rtw88_8822bu kernel driver). Run scripts/linux-setup-adapter.sh.";
#endif
}

template <typename T>
T jget(const json &j, const char *k, T def) {
  if (auto it = j.find(k); it != j.end() && !it->is_null()) {
    try {
      return it->get<T>();
    } catch (...) {
    }
  }
  return def;
}

}  // namespace

std::string AdapterInfo::key() const {
  char b[64];
  std::snprintf(b, sizeof b, "%04x:%04x@%d:%s", vid, pid, bus, port.c_str());
  return b;
}

std::string DesktopUsbLink::friendly_name(uint16_t vid, uint16_t pid) {
  if (vid == 0x2357 && pid == 0x0115) return "TP-Link Archer T4U v3";
  if (vid == 0x2357 && pid == 0x0116) return "TP-Link Archer T5U Plus";
  if (vid == 0x2357 && pid == 0x012d) return "TP-Link Archer T3U";
  if (vid == 0x2357 && pid == 0x0138) return "TP-Link Archer T3U Plus";
  if (vid == 0x0bda && pid == 0xb812) return "Realtek RTL8812BU";
  char buf[32];
  std::snprintf(buf, sizeof buf, "%04x:%04x", vid, pid);
  return buf;
}

const char *DesktopUsbLink::state_name(State st) {
  switch (st) {
    case State::NoAdapter: return "No adapter";
    case State::Switching: return "Switching to USB 3...";
    case State::Opening: return "Opening adapter...";
    case State::Reopening: return "Reopening adapter...";
    case State::Running: return "Connected";
    case State::Waiting: return "Waiting to retry";
    case State::Failed: return "Failed";
  }
  return "?";
}

std::vector<AdapterInfo> DesktopUsbLink::enumerate_adapters() {
  std::vector<AdapterInfo> out;
  libusb_context *ctx = nullptr;
  if (libusb_init(&ctx) != 0) return out;
  libusb_device **list = nullptr;
  const ssize_t n = libusb_get_device_list(ctx, &list);
  for (ssize_t i = 0; i < n; i++) {
    libusb_device_descriptor dd{};
    if (libusb_get_device_descriptor(list[i], &dd) != 0) continue;
    if (!wsdr::usb_id_matches(wsdr::kRealtekVid, wsdr::kPid8812bu, dd.idVendor, dd.idProduct)) continue;
    AdapterInfo info;
    info.vid = dd.idVendor;
    info.pid = dd.idProduct;
    info.name = friendly_name(dd.idVendor, dd.idProduct);
    info.bus = libusb_get_bus_number(list[i]);
    info.port = port_path(list[i]);
    info.superspeed = libusb_get_device_speed(list[i]) >= LIBUSB_SPEED_SUPER;
    out.push_back(std::move(info));
  }
  if (list) libusb_free_device_list(list, 1);
  libusb_exit(ctx);
  return out;
}

DesktopUsbLink::DesktopUsbLink(kp::FrameSink frames, kp::PictureKeeper keeper, bool sim_mode,
                               std::function<void()> on_radio_up, std::function<void(int)> on_hold_picture)
    : _radio(std::move(frames), std::move(keeper)),
      _sim_mode(sim_mode),
      _on_radio_up(std::move(on_radio_up)),
      _on_hold_picture(std::move(on_hold_picture)) {
  _worker = std::thread(&DesktopUsbLink::worker_loop, this);
}

DesktopUsbLink::~DesktopUsbLink() { shutdown(); }

void DesktopUsbLink::shutdown() {
  stop();
  {
    std::lock_guard<std::mutex> l(_wm);
    _wquit = true;
    // Drop queued open/switch jobs so shutdown finishes promptly and never reopens USB.
    _wjobs.clear();
  }
  _wcv.notify_all();
  if (_worker.joinable()) _worker.join();
  _radio.close();
}

void DesktopUsbLink::worker_loop() {
  for (;;) {
    std::function<void()> job;
    {
      std::unique_lock<std::mutex> l(_wm);
      _wcv.wait(l, [&] { return !_wjobs.empty() || _wquit; });
      if (_wjobs.empty() && _wquit) return;
      job = std::move(_wjobs.front());
      _wjobs.pop_front();
    }
    job();
  }
}

void DesktopUsbLink::enqueue(std::function<void()> fn) {
  {
    std::lock_guard<std::mutex> l(_wm);
    _wjobs.push_back(std::move(fn));
  }
  _wcv.notify_one();
}

void DesktopUsbLink::start() {
  {
    std::lock_guard<std::mutex> l(_m);
    if (_started) return;
    _started = true;
    _last_scan_s = 0.0;
    _last_poll_s = 0.0;
    _next_try_s = 0.0;
  }
  if (_sim_mode) {
    open_adapter(State::Opening, "Opening simulated receiver...", false);
  }
}

void DesktopUsbLink::stop() {
  {
    std::lock_guard<std::mutex> l(_m);
    if (!_started) return;
    _started = false;
    _gen++;
    _opening = false;
    _holding = false;
    _state = State::NoAdapter;
  }
  if (_on_hold_picture) _on_hold_picture(0);
  _radio.close();
}

void DesktopUsbLink::set_state(State st, const std::string &msg, const std::string &why) {
  bool clear_hold = false;
  {
    std::lock_guard<std::mutex> l(_m);
    if (_holding && st != State::Reopening) {
      _holding = false;
      if (st != State::Running) clear_hold = true;
    }
    _state = st;
    _message = msg;
    _cause = why;
  }
  if (clear_hold && _on_hold_picture) _on_hold_picture(0);
}

void DesktopUsbLink::retry_now() {
  _auto_winusb_paused.store(false, std::memory_order_relaxed);
  {
    std::lock_guard<std::mutex> l(_m);
    _failures = 0;
    _next_try_s = 0.0;
    _switched_key.clear();
    _switch_deadline_s = 0.0;
    _last_scan_s = 0.0;
  }
  if (_sim_mode) open_adapter(State::Opening, "Opening simulated receiver...", false);
}

void DesktopUsbLink::reconnect() {
  _auto_winusb_paused.store(false, std::memory_order_relaxed);
  {
    std::lock_guard<std::mutex> l(_m);
    _gen++;
    _opening = false;
    _failures = 0;
    _next_try_s = 0.0;
    _last_scan_s = 0.0;
  }
  set_state(State::Reopening, "Reconnecting adapter...");
  enqueue([this] { _radio.close(); });
  if (_sim_mode) open_adapter(State::Reopening, "Reopening simulated receiver...", false);
}

void DesktopUsbLink::set_auto_winusb(bool on) { _auto_winusb.store(on, std::memory_order_relaxed); }

void DesktopUsbLink::pause_auto_winusb(bool paused) { _auto_winusb_paused.store(paused, std::memory_order_relaxed); }

void DesktopUsbLink::switch_driver_to_winusb() {
#ifdef _WIN32
  if (_sim_mode) return;
  _auto_winusb_paused.store(false, std::memory_order_relaxed);
  uint64_t gen;
  {
    std::lock_guard<std::mutex> l(_m);
    gen = ++_gen;
    _opening = true;
    _failures = 0;
    _next_try_s = 0.0;
    _switched_key.clear();
  }
  set_state(State::Switching, "Switching adapter to WinUSB driver...");
  enqueue([this, gen] {
    _radio.close();
    auto list = enumerate_adapters();
    if (list.empty()) {
      std::lock_guard<std::mutex> l(_m);
      if (gen != _gen) return;
      _opening = false;
      _state = State::NoAdapter;
      _message = "Plug in an RTL8812BU USB Wi-Fi adapter.";
      _cause.clear();
      return;
    }
    bool any_switched = false;
    bool ok_all = true;
    std::string last_detail;
    for (const auto &a : list) {
      bool sw = false;
      std::string det;
      if (!win_driver::ensure_winusb_bound(a.vid, a.pid, a.name, &sw, &det)) {
        ok_all = false;
      }
      if (sw) any_switched = true;
      last_detail = det;
    }
    if (any_switched) {
      std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
    std::lock_guard<std::mutex> l(_m);
    if (gen != _gen) return;
    _opening = false;
    _last_scan_s = 0.0;
    if (ok_all) {
      _next_try_s = 0.0;
      _state = State::Opening;
      _message = "WinUSB ready, opening adapter...";
      _cause.clear();
    } else {
      _next_try_s = now_s() + 5.0;
      _state = State::Waiting;
      _message = !win_driver::is_elevated()
                     ? "Administrator privileges needed for auto-WinUSB (click Restart as Admin in Signal tab)."
                     : ("WinUSB driver switch failed: " + last_detail);
      _cause = last_detail;
    }
  });
#else
  reconnect();
#endif
}

void DesktopUsbLink::restore_wifi_driver() {
#ifdef _WIN32
  if (_sim_mode) return;
  _auto_winusb_paused.store(true, std::memory_order_relaxed);
  uint64_t gen;
  {
    std::lock_guard<std::mutex> l(_m);
    gen = ++_gen;
    _opening = true;
    _holding = false;
  }
  set_state(State::Waiting, "Restoring Windows Wi-Fi driver...");
  enqueue([this, gen] {
    _radio.close();
    std::string detail;
    const int rc = win_driver::restore_all_drivers(&detail);
    KP_LOGI("usb_link: manual Wi-Fi restore -> %d (%s)", rc, detail.c_str());
    std::lock_guard<std::mutex> l(_m);
    if (gen != _gen) return;
    _opening = false;
    _state = State::Waiting;
    if (rc >= 0) {
      _message = "Wi-Fi driver restored. Click Switch to WinUSB or Reconnect to resume FPV.";
      _cause = detail;
    } else {
      _message = "Failed to restore Wi-Fi driver.";
      _cause = detail;
    }
  });
#endif
}

void DesktopUsbLink::force_usb3_switch() {
  if (_sim_mode) return;
  AdapterInfo ad;
  {
    std::lock_guard<std::mutex> l(_m);
    ad = _adapter;
    if (ad.vid == 0) return;
    _gen++;
    _opening = true;
    _switch_deadline_s = now_s() + 8.0;
    _switched_key = ad.key();
  }
  set_state(State::Switching, "Requesting USB 3 mode...");
  enqueue([this, ad] {
    _radio.close();
    std::string detail;
    wsdr::Usb3Switch rc = wsdr::request_usb3(wsdr::kPid8812bu, ad.bus, ad.port, &detail, true);
    KP_LOGI("usb_link: forced USB 3 switch -> %s (%s)", wsdr::usb3_switch_name(rc), detail.c_str());
    std::lock_guard<std::mutex> l(_m);
    _opening = false;
    if (rc == wsdr::Usb3Switch::Requested) {
      _switch_deadline_s = now_s() + 8.0;
      _state = State::Switching;
      _message = "Re-enumerating adapter at USB 3...";
    } else if (rc == wsdr::Usb3Switch::Failed) {
      _switch_deadline_s = 0.0;
      _state = State::Waiting;
      _message = os_permission_hint();
      _cause = detail;
      _next_try_s = now_s() + 3.0;
    } else {
      _switch_deadline_s = 0.0;
    }
  });
}

void DesktopUsbLink::open_adapter(State kind, const std::string &note, bool force_switch) {
  uint64_t gen;
  AdapterInfo ad;
  bool do_switch = false;
  {
    std::lock_guard<std::mutex> l(_m);
    if (_opening) return;
    _opening = true;
    gen = ++_gen;
    ad = _adapter;
    if (!_sim_mode && !ad.superspeed && (_switched_key != ad.key() || force_switch)) {
      do_switch = true;
      _switched_key = ad.key();
    }
  }
  set_state(do_switch ? State::Switching : kind, do_switch ? "Switching adapter to USB 3..." : note);

  enqueue([this, gen, ad, kind, do_switch, force_switch] {
#ifdef _WIN32
    if (!_sim_mode && _auto_winusb.load(std::memory_order_relaxed) &&
        !_auto_winusb_paused.load(std::memory_order_relaxed)) {
      bool need_bind = false;
      for (const auto &info : win_driver::list_adapters()) {
        if (info.vid == ad.vid && info.pid == ad.pid && !info.is_winusb) {
          need_bind = true;
          break;
        }
      }
      if (need_bind) {
        {
          std::lock_guard<std::mutex> l(_m);
          if (gen != _gen) return;
          _state = State::Switching;
          _message = "Switching adapter to WinUSB driver...";
          _cause.clear();
        }
        bool switched = false;
        std::string driver_detail;
        if (!win_driver::ensure_winusb_bound(ad.vid, ad.pid, ad.name, &switched, &driver_detail)) {
          KP_LOGE("usb_link: auto-WinUSB failed for %04x:%04x: %s", ad.vid, ad.pid, driver_detail.c_str());
          std::lock_guard<std::mutex> l(_m);
          if (gen != _gen) return;
          _opening = false;
          _state = State::Waiting;
          _message = !win_driver::is_elevated()
                         ? "Administrator privileges needed for auto-WinUSB (click Restart as Admin in Signal tab)."
                         : ("WinUSB driver switch failed: " + driver_detail);
          _cause = driver_detail;
          _next_try_s = now_s() + 5.0;
          return;
        }
        if (switched) {
          std::this_thread::sleep_for(std::chrono::milliseconds(500));
        }
      }
    }
#endif

    if (do_switch) {
      std::string detail;
      const wsdr::Usb3Switch sw = wsdr::request_usb3(wsdr::kPid8812bu, ad.bus, ad.port, &detail, force_switch);
      KP_LOGI("usb_link: USB 3 switch on %s -> %s (%s)", ad.key().c_str(), wsdr::usb3_switch_name(sw), detail.c_str());
      if (sw == wsdr::Usb3Switch::Requested) {
        std::lock_guard<std::mutex> l(_m);
        if (gen == _gen) {
          _opening = false;
          _switch_deadline_s = now_s() + 8.0;
          _state = State::Switching;
          _message = "Waiting for adapter to reconnect at USB 3...";
        }
        return;
      }
      if (sw == wsdr::Usb3Switch::Failed) {
        KP_LOGW("usb_link: USB 3 switch failed: %s (trying open directly)", detail.c_str());
      }
    }

    try {
      {
        std::lock_guard<std::mutex> l(_m);
        if (gen != _gen) return;
        _state = kind;
        _message = kind == State::Reopening ? "Reopening adapter..." : "Starting RTL8812BU radio...";
      }
      _radio.open(-1);
      const bool ss = _radio.superspeed();
      {
        std::lock_guard<std::mutex> l(_m);
        if (gen != _gen) {
          _radio.close();
          return;
        }
        _opening = false;
        _usb2 = !ss;
        _state = State::Running;
        _message = ss ? "Connected (USB 3.0)" : "Connected (USB 2.0 - B&W analog only)";
        _cause.clear();
        _failures = 0;
        _last_banks = 0;
        _banks_moved_s = now_s();
        _holding = false;
        _need_reapply = true;
      }
      KP_LOGI("usb_link: radio open (USB %s)", ss ? "3.0" : "2.0");
    } catch (const std::exception &e) {
      const std::string what = e.what();
      std::string friendly = "Failed to start adapter.";
      if (what.find("NOT_SUPPORTED") != std::string::npos) {
#ifdef _WIN32
        friendly = "Windows Wi-Fi driver is active. Enable Auto-WinUSB (run as Admin) or use Zadig.";
#else
        friendly = os_permission_hint();
#endif
      } else if (what.find("permission") != std::string::npos || what.find("ACCESS") != std::string::npos) {
        friendly = os_permission_hint();
      } else if (what.find("busy") != std::string::npos || what.find("claim") != std::string::npos) {
        friendly = os_busy_hint();
      } else if (what.find("not found") != std::string::npos) {
        friendly = "Plug in an RTL8812BU USB Wi-Fi adapter.";
      }
      KP_LOGE("usb_link: open failed: %s", what.c_str());
      std::lock_guard<std::mutex> l(_m);
      if (gen != _gen) return;
      _opening = false;
      _failures++;
      const double wait_s = std::min(8.0, 1.5 * _failures);
      _state = what.find("not found") != std::string::npos ? State::NoAdapter : State::Waiting;
      _message = friendly;
      _cause = what;
      _next_try_s = now_s() + wait_s;
    }
  });
}

void DesktopUsbLink::tick(const DesktopSettings &s) {
  _auto_winusb.store(s.auto_winusb, std::memory_order_relaxed);
  const double t = now_s();
  bool fire_up = false;
  {
    std::lock_guard<std::mutex> l(_m);
    if (!_started) return;
    if (_need_reapply && _state == State::Running) {
      _need_reapply = false;
      fire_up = true;
    }
  }
  if (fire_up && _on_radio_up) _on_radio_up();

  State st;
  bool opening;
  double next_try, sw_dl, last_scan;
  {
    std::lock_guard<std::mutex> l(_m);
    st = _state;
    opening = _opening;
    next_try = _next_try_s;
    sw_dl = _switch_deadline_s;
    last_scan = _last_scan_s;
  }

  if (st == State::Running) {
    if (t - _last_poll_s >= 0.2) {
      _last_poll_s = t;
      poll_status();
    }
    return;
  }

  if (_sim_mode || opening || t < next_try || _auto_winusb_paused.load(std::memory_order_relaxed)) return;
  if (t - last_scan < 0.75) return;
  {
    std::lock_guard<std::mutex> l(_m);
    _last_scan_s = t;
  }

  const auto list = enumerate_adapters();
  if (list.empty()) {
    std::lock_guard<std::mutex> l(_m);
    if (sw_dl > t) {
      _state = State::Switching;
      _message = "Waiting for adapter to reconnect at USB 3...";
    } else {
      _switch_deadline_s = 0.0;
      _switched_key.clear();
      _adapter = {};
      if (_state != State::NoAdapter) {
        _state = State::NoAdapter;
        _message = "Plug in an RTL8812BU USB Wi-Fi adapter.";
        _cause.clear();
      }
    }
    return;
  }

  // Pick a SuperSpeed adapter if multiple are present, otherwise the first.
  AdapterInfo chosen = list.front();
  for (const auto &a : list) {
    if (a.superspeed) {
      chosen = a;
      break;
    }
  }
  {
    std::lock_guard<std::mutex> l(_m);
    _adapter = chosen;
    _switch_deadline_s = 0.0;
  }
  open_adapter(State::Opening, "Opening " + chosen.name + "...", false);
}

void DesktopUsbLink::poll_status() {
  const std::string raw = _radio.status_json();
  StatusSnapshot snap;
  try {
    json j = json::parse(raw);
    snap.open = jget(j, "open", false);
    snap.usb3 = jget(j, "usb3", false);
    snap.chip = jget<std::string>(j, "chip", "");
    snap.rx_state = jget<std::string>(j, "rx_state", "");
    snap.rx_error = jget<std::string>(j, "rx_error", "");
    snap.last_fault = jget<std::string>(j, "last_fault", "");
    snap.mode = jget<std::string>(j, "mode", "idle");
    snap.kind = jget<std::string>(j, "kind", "analog");
    snap.freq_hz = jget(j, "freq_hz", 0.0);
    snap.watch_hz = jget(j, "watch_hz", 0.0);
    snap.fs = jget(j, "fs", 0.0);
    snap.watch_msps = jget(j, "watch_msps", 0);
    snap.fallback = jget(j, "fallback", false);
    snap.dead = jget(j, "dead", false);
    snap.wedged = jget(j, "wedged", false);
    snap.banks = jget<uint64_t>(j, "banks", 0);
    snap.dropped = jget<uint64_t>(j, "dropped", 0);
    snap.decode_dropped = jget<uint64_t>(j, "decode_dropped", 0);
    snap.stream_dropped = jget<uint64_t>(j, "stream_dropped", 0);
    snap.restarts = jget<uint64_t>(j, "restarts", 0);
    snap.unwedged = jget<uint64_t>(j, "unwedged", 0);
    snap.holed = jget<uint64_t>(j, "holed", 0);
    snap.dsp_load = jget(j, "dsp_load", 0.0);
    snap.decode_load = jget(j, "decode_load", 0.0);
    snap.demod_load = jget(j, "demod_load", 0.0);
    snap.gain_db = jget(j, "gain_db", 0.0);
    snap.gain_auto = jget(j, "gain_auto", true);
    snap.snr_db = jget(j, "snr_db", -1.0f);
    snap.carrier_mhz = jget(j, "carrier_mhz", 0.0);
    snap.scan_step = jget(j, "scan_step", 0);
    snap.scan_steps = jget(j, "scan_steps", 0);

    if (j.contains("video") && j["video"].is_object()) {
      const auto &v = j["video"];
      snap.locked = jget(v, "locked", false);
      snap.holding = jget(v, "holding", false);
      snap.lock_frac = jget(v, "lock", 0.0f);
      snap.video_std = jget<std::string>(v, "std", "?");
      snap.video_rate = jget(v, "rate", 0.0);
      snap.fps = jget(v, "fps", 0.0f);
      snap.colour = jget(v, "colour", false);
      snap.hdz_aspect = jget<std::string>(v, "aspect", "");
    }
    if (j.contains("antennas") && j["antennas"].is_object()) {
      const auto &a = j["antennas"];
      snap.diversity_mode = jget<std::string>(a, "diversity", "off");
      snap.active_ant = jget(a, "active", 0);
      snap.ant_switches = jget(a, "switches", 0);
      snap.snr_a = jget(a, "snr_a", 0.0f);
      snap.snr_b = jget(a, "snr_b", 0.0f);
      snap.snr_c = jget(a, "snr_c", 0.0f);
      snap.b_share = jget(a, "b_share", 0.0f);
      snap.coherence = jget(a, "coherence", 0.0f);
      snap.lag = jget(a, "lag", 0);
      snap.lag_measured = jget(a, "lag_measured", false);
    }
    if (j.contains("hdz") && j["hdz"].is_object()) {
      const auto &h = j["hdz"];
      snap.hdz_mode = jget<std::string>(h, "mode", "");
      snap.hdz_evm_db = jget(h, "evm_db", 0.0f);
      snap.hdz_blocks = jget<uint64_t>(h, "blocks", 0);
      snap.hdz_bad_blocks = jget<uint64_t>(h, "bad_blocks", 0);
    }
    if (j.contains("link") && j["link"].is_object()) {
      snap.hdz_fc = jget<std::string>(j["link"], "fc", "");
    }
    if (j.contains("pilots") && j["pilots"].is_array()) {
      for (const auto &p : j["pilots"]) {
        PilotInfo pi;
        pi.mhz = jget(p, "mhz", 0.0);
        pi.kind = jget<std::string>(p, "kind", "analog");
        pi.name = jget<std::string>(p, "name", "");
        pi.std_name = jget<std::string>(p, "std", "");
        pi.snr = jget(p, "snr", 0.0f);
        pi.evm = jget(p, "evm", 0.0f);
        snap.pilots.push_back(std::move(pi));
      }
    }
    if (j.contains("test") && j["test"].is_object()) {
      const auto &ts = j["test"];
      snap.test.done = jget(ts, "done", false);
      snap.test.active = !snap.test.done;
      snap.test.rate_msps = jget(ts, "rate_msps", 0);
      snap.test.elapsed_s = jget(ts, "seconds", 0.0);
      snap.test.total_s = 15.0;
      snap.test.banks = jget<uint64_t>(ts, "banks", 0);
      snap.test.expected = jget<uint64_t>(ts, "expected", 0);
      snap.test.lost = jget<uint64_t>(ts, "lost", 0);
      snap.test.bad_seconds = jget(ts, "bad_seconds", 0);
      snap.test.restarts = jget<uint64_t>(ts, "restarts", 0);
      snap.test.decode_dropped = jget<uint64_t>(ts, "decode_dropped", 0);
      snap.test.loss_pct =
          snap.test.expected > 0 ? (100.0 * static_cast<double>(snap.test.lost) / static_cast<double>(snap.test.expected)) : 0.0;
      char vbuf[128];
      if (snap.test.bad_seconds == 0 && snap.test.restarts == 0 && snap.test.lost == 0) {
        std::snprintf(vbuf, sizeof vbuf, "OK (0 bad s, 0.0%% lost)");
      } else {
        std::snprintf(vbuf, sizeof vbuf, "%d bad s, %.2f%% lost, %llu restarts", snap.test.bad_seconds,
                      snap.test.loss_pct, static_cast<unsigned long long>(snap.test.restarts));
      }
      snap.test.verdict = vbuf;
      snap.test.raw_json = ts.dump(2);
    }
  } catch (...) {
  }

  try {
    json rj = json::parse(_radio.recording_json());
    snap.iq_rec.waiting = !jget<std::string>(rj, "waiting", "").empty();
    snap.iq_rec.busy = !jget<std::string>(rj, "busy", "").empty();
    snap.iq_rec.writing_out = jget(rj, "writing_out", false);
    snap.iq_rec.done_s = jget(rj, "done_s", 0.0);
    snap.iq_rec.total_s = jget(rj, "total_s", 0.0);
    snap.iq_rec.written = jget(rj, "written", 0.0);
    snap.iq_rec.last = jget<std::string>(rj, "last", "");
    snap.iq_rec.last_end = jget<std::string>(rj, "last_end", "none");
  } catch (...) {
  }

  const double t = now_s();
  bool need_reopen = false;
  std::string reason;
  {
    std::lock_guard<std::mutex> l(_m);
    _status = snap;
    if (snap.banks != _last_banks) {
      _last_banks = snap.banks;
      _banks_moved_s = t;
    }
    if (_state == State::Running && !_sim_mode) {
      if (snap.wedged) {
        need_reopen = true;
        reason = "USB data path wedged, restarting radio...";
      } else if (snap.dead) {
        need_reopen = true;
        reason = "Radio stopped unexpectedly, reopening...";
      } else if (snap.banks > 0 && (t - _banks_moved_s) > 3.5) {
        need_reopen = true;
        reason = "Stream stalled, reopening adapter...";
      }
    }
  }
  if (need_reopen) {
    KP_LOGW("usb_link: %s", reason.c_str());
    {
      std::lock_guard<std::mutex> l(_m);
      _holding = true;
    }
    if (_on_hold_picture) _on_hold_picture(4500);
    enqueue([this] { _radio.close(); });
    open_adapter(State::Reopening, reason, false);
  }
}

SpectrumData DesktopUsbLink::fetch_spectrum(double lo_mhz, double hi_mhz) {
  SpectrumData d;
  if (!_radio.is_open()) return d;
  try {
    json j = json::parse(_radio.spectrum_json(lo_mhz * 1e6, hi_mhz * 1e6));
    d.first_mhz = jget(j, "first_mhz", lo_mhz);
    d.bin_mhz = jget(j, "bin_mhz", 0.0);
    d.at_mhz = jget(j, "at_mhz", 0.0);
    d.at_width_mhz = jget(j, "at_width_mhz", 0.0);
    d.sweeps = jget(j, "sweeps", 0);
    if (j.contains("db") && j["db"].is_array()) {
      d.db.reserve(j["db"].size());
      for (const auto &v : j["db"]) d.db.push_back(v.is_null() ? -1000.0f : v.get<float>());
    }
    if (j.contains("carriers") && j["carriers"].is_array()) {
      for (const auto &c : j["carriers"]) {
        d.carriers.push_back({jget(c, "mhz", 0.0), jget(c, "width", 0.0), jget(c, "snr", 0.0f),
                              jget<std::string>(c, "kind", "")});
      }
    }
    if (j.contains("signals") && j["signals"].is_array()) {
      for (const auto &sg : j["signals"]) {
        d.signals.push_back({jget(sg, "lo_mhz", 0.0), jget(sg, "hi_mhz", 0.0), jget<std::string>(sg, "kind", ""),
                             jget<std::string>(sg, "label", ""), jget(sg, "active", false)});
      }
    }
  } catch (...) {
  }
  return d;
}

void DesktopUsbLink::apply_settings(const DesktopSettings &s, bool retune_if_needed) {
  if (!_radio.is_open()) return;
  _radio.set_picture(s.picture_opts());
  _radio.set_osd_shown(s.hdz_show_osd);
  _radio.set_hdz_hide(s.hdz_hide_bad_blocks);
  _radio.set_diversity(s.diversity == 1 ? kp::Diversity::Combine
                       : s.diversity == 2 ? kp::Diversity::Best
                                          : kp::Diversity::Off);
  _radio.set_blind_spot_repair(s.blind_spot_repair);
  const int rate_sel = (s.rate_mode == 2) ? 2 : 1;
  const bool may_fb = (s.rate_mode == 0);
  bool changed = _radio.set_watch_rate(rate_sel, may_fb);
  changed |= _radio.set_offset_tuning(s.offset_tuning);
  changed |= _radio.set_gain(s.gain_auto ? -1.0 : static_cast<double>(s.gain_db));
  if (retune_if_needed && changed) {
    _radio.watch(s.channel_mhz * 1e6, s.hdz ? kp::Kind::Hdz : kp::Kind::Analog);
  }
}

void DesktopUsbLink::tune(double mhz, bool hdz) {
  if (!_radio.is_open()) return;
  _radio.watch(mhz * 1e6, hdz ? kp::Kind::Hdz : kp::Kind::Analog);
}

void DesktopUsbLink::scan(double prefer_mhz, bool prefer_hdz) {
  if (!_radio.is_open()) return;
  _radio.scan(prefer_mhz * 1e6, prefer_hdz ? kp::Kind::Hdz : kp::Kind::Analog);
}

void DesktopUsbLink::sweep(double lo_mhz, double hi_mhz) {
  if (!_radio.is_open()) return;
  _radio.sweep(lo_mhz * 1e6, hi_mhz * 1e6);
}

void DesktopUsbLink::stop_sweep(double resume_mhz, bool hdz) {
  if (!_radio.is_open()) return;
  _radio.watch(resume_mhz * 1e6, hdz ? kp::Kind::Hdz : kp::Kind::Analog);
}

void DesktopUsbLink::start_usb_check(int rate_sel, double seconds) {
  if (!_radio.is_open()) return;
  _radio.stream_test(rate_sel, seconds);
}

void DesktopUsbLink::start_iq_capture(double seconds, const std::string &prefix) {
  if (!_radio.is_open()) return;
  _radio.record(seconds, prefix);
}

bool DesktopUsbLink::load_osd_font(const uint32_t *argb, int w, int h) {
  return _radio.set_osd_font(argb, w, h);
}

DesktopUsbLink::State DesktopUsbLink::state() const {
  std::lock_guard<std::mutex> l(_m);
  return _state;
}

std::string DesktopUsbLink::message() const {
  std::lock_guard<std::mutex> l(_m);
  return _message;
}

std::string DesktopUsbLink::cause() const {
  std::lock_guard<std::mutex> l(_m);
  return _cause;
}

bool DesktopUsbLink::usb2() const {
  std::lock_guard<std::mutex> l(_m);
  return _usb2;
}

AdapterInfo DesktopUsbLink::adapter() const {
  std::lock_guard<std::mutex> l(_m);
  return _adapter;
}

StatusSnapshot DesktopUsbLink::status() const {
  std::lock_guard<std::mutex> l(_m);
  return _status;
}

}  // namespace kp::desktop
