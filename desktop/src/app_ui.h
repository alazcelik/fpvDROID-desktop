#pragma once

#include <deque>
#include <mutex>
#include <string>
#include <vector>

#include "dvr.h"
#include "frame_bridge.h"
#include "settings.h"
#include "usb_link.h"
#include "video_renderer.h"
#include "win_driver.h"

namespace kp::desktop {

class LogBuffer {
public:
  void add(int level, const char *msg);
  std::vector<std::string> snapshot() const;
  bool save_to_file(const std::string &path) const;
  void clear();

private:
  mutable std::mutex _m;
  std::deque<std::string> _lines;
  static constexpr size_t kMaxLines = 500;
};

struct UiFrameResult {
  kp::Preview preview;
  float inset = 0.0f;  // 1.0 = preview box in menu rail, 0.0 = full screen
  std::string card_label;
  bool request_quit = false;
  bool request_fullscreen_toggle = false;
  bool request_restart_as_admin = false;
  bool settings_dirty = false;
  bool test_card_enabled = false;
};

class AppUi {
public:
  AppUi(DesktopSettings &settings, DesktopUsbLink &link, FrameBridge &bridge, DvrRecorder &dvr, LogBuffer &logs);

  void apply_theme();
  void set_menu_open(bool open);
  bool menu_open() const { return _menu_open; }
  void set_test_card(bool on) { _test_card = on; }
  bool test_card() const { return _test_card; }
  void set_tab(int tab);
  void notify_mouse_activity();
  void handle_shortcut(int key_action);  // 0=menu,1=record,2=scan,3=hud,4=goggles,5=prev_ch,6=next_ch,11..18=ch1..8

  UiFrameResult render(int view_w, int view_h, bool is_fullscreen);

private:
  enum Tab { TabChannel = 0, TabSpectrum, TabView, TabPicture, TabSignal, TabDvr };

  void draw_status_bar(int view_w, bool is_fullscreen, UiFrameResult &res);
  void draw_channel_tab(UiFrameResult &res);
  void draw_spectrum_tab(UiFrameResult &res);
  void draw_view_tab(int view_w, bool is_fullscreen, UiFrameResult &res);
  void draw_picture_tab(UiFrameResult &res);
  void draw_signal_tab(UiFrameResult &res);
  void draw_dvr_tab(UiFrameResult &res);
  void draw_fullscreen_hud(int view_w, int view_h, UiFrameResult &res);
  void draw_setup_guide_modal();

  void tune_to(double mhz, bool hdz, char band);
  void toggle_recording();
  void leave_sweep_if_needed(int next_tab);

  DesktopSettings &_s;
  DesktopUsbLink &_link;
  FrameBridge &_bridge;
  DvrRecorder &_dvr;
  LogBuffer &_logs;

  bool _menu_open = true;
  int _tab = TabChannel;
  bool _test_card = false;
  bool _show_setup_guide = false;
  bool _sweeping_active = false;
  float _inset = 1.0f;
  double _last_mouse_s = 0.0;
  double _last_spec_poll_s = 0.0;
  double _last_dvr_stat_s = 0.0;
  double _last_win_drv_poll_s = 0.0;
  std::vector<win_driver::DeviceDriverInfo> _win_drivers;
  SpectrumData _spectrum;
  DvrFolderStats _dvr_stats;
  std::string _toast;
  double _toast_until_s = 0.0;
  std::string _dvr_dir_buf;
  int _iq_capture_secs = 1;  // 0=2s, 1=5s, 2=10s
  int _usb_check_step = 0;  // 0=idle, 1=40MS/s running, 2=20MS/s running
  std::string _usb_check_40_result;
  std::string _usb_check_20_result;
};

}  // namespace kp::desktop
