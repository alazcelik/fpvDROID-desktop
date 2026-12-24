#include "app_ui.h"

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>

#include "channels.h"
#include "log.h"

namespace kp::desktop {

namespace {
double now_s() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

const ImVec4 kColAccent{0.22f, 0.74f, 0.97f, 1.0f};   // Sky cyan
const ImVec4 kColLive{0.13f, 0.77f, 0.37f, 1.0f};     // Live green
const ImVec4 kColWarn{0.96f, 0.62f, 0.04f, 1.0f};     // Amber
const ImVec4 kColErr{0.94f, 0.27f, 0.27f, 1.0f};      // Red
const ImVec4 kColDim{0.58f, 0.64f, 0.72f, 1.0f};      // Muted slate
const ImVec4 kColText{0.93f, 0.95f, 0.98f, 1.0f};     // Crisp white

std::string fmt_bytes(uint64_t b) {
  char buf[48];
  if (b >= (1ull << 30)) std::snprintf(buf, sizeof buf, "%.2f GB", b / double(1ull << 30));
  else if (b >= (1ull << 20)) std::snprintf(buf, sizeof buf, "%.1f MB", b / double(1ull << 20));
  else std::snprintf(buf, sizeof buf, "%.0f KB", b / 1024.0);
  return buf;
}

std::string fmt_time(double s) {
  int total = std::max(0, static_cast<int>(s));
  char buf[32];
  std::snprintf(buf, sizeof buf, "%02d:%02d", total / 60, total % 60);
  return buf;
}

}  // namespace

void LogBuffer::add(int level, const char *msg) {
  static const char *tag[] = {"D", "I", "W", "E"};
  const char *t = (level >= 0 && level <= 3) ? tag[level] : "I";
  std::string line = std::string("[") + t + "] " + (msg ? msg : "");
  std::lock_guard<std::mutex> l(_m);
  if (_lines.size() >= kMaxLines) _lines.pop_front();
  _lines.push_back(std::move(line));
}

std::vector<std::string> LogBuffer::snapshot() const {
  std::lock_guard<std::mutex> l(_m);
  return {_lines.begin(), _lines.end()};
}

bool LogBuffer::save_to_file(const std::string &path) const {
  std::error_code ec;
  std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
  std::ofstream out(path, std::ios::trunc);
  if (!out) return false;
  std::lock_guard<std::mutex> l(_m);
  for (const auto &line : _lines) out << line << "\n";
  return out.good();
}

void LogBuffer::clear() {
  std::lock_guard<std::mutex> l(_m);
  _lines.clear();
}

AppUi::AppUi(DesktopSettings &settings, DesktopUsbLink &link, FrameBridge &bridge, DvrRecorder &dvr, LogBuffer &logs)
    : _s(settings), _link(link), _bridge(bridge), _dvr(dvr), _logs(logs), _dvr_dir_buf(settings.dvr_dir) {
  _last_mouse_s = now_s();
}

void AppUi::apply_theme() {
  ImGui::StyleColorsDark();
  ImGuiStyle &st = ImGui::GetStyle();
  st.WindowRounding = 0.0f;
  st.ChildRounding = 8.0f;
  st.FrameRounding = 6.0f;
  st.GrabRounding = 6.0f;
  st.PopupRounding = 8.0f;
  st.TabRounding = 6.0f;
  st.ScrollbarRounding = 6.0f;
  st.WindowPadding = ImVec2(14, 14);
  st.FramePadding = ImVec2(10, 6);
  st.ItemSpacing = ImVec2(10, 8);
  st.WindowBorderSize = 0.0f;
  st.ChildBorderSize = 1.0f;

  ImVec4 *c = st.Colors;
  c[ImGuiCol_WindowBg] = ImVec4(0.055f, 0.067f, 0.086f, 1.0f);
  c[ImGuiCol_ChildBg] = ImVec4(0.086f, 0.106f, 0.137f, 1.0f);
  c[ImGuiCol_PopupBg] = ImVec4(0.09f, 0.11f, 0.14f, 0.98f);
  c[ImGuiCol_Border] = ImVec4(0.18f, 0.22f, 0.28f, 0.85f);
  c[ImGuiCol_FrameBg] = ImVec4(0.13f, 0.16f, 0.21f, 1.0f);
  c[ImGuiCol_FrameBgHovered] = ImVec4(0.18f, 0.22f, 0.29f, 1.0f);
  c[ImGuiCol_FrameBgActive] = ImVec4(0.22f, 0.27f, 0.35f, 1.0f);
  c[ImGuiCol_Button] = ImVec4(0.14f, 0.18f, 0.24f, 1.0f);
  c[ImGuiCol_ButtonHovered] = ImVec4(0.20f, 0.26f, 0.34f, 1.0f);
  c[ImGuiCol_ButtonActive] = ImVec4(0.16f, 0.45f, 0.65f, 1.0f);
  c[ImGuiCol_SliderGrab] = kColAccent;
  c[ImGuiCol_SliderGrabActive] = ImVec4(0.42f, 0.84f, 1.0f, 1.0f);
  c[ImGuiCol_CheckMark] = kColAccent;
  c[ImGuiCol_Header] = ImVec4(0.14f, 0.36f, 0.50f, 0.85f);
  c[ImGuiCol_HeaderHovered] = ImVec4(0.18f, 0.44f, 0.62f, 0.90f);
  c[ImGuiCol_HeaderActive] = ImVec4(0.22f, 0.52f, 0.72f, 1.0f);
  c[ImGuiCol_Text] = kColText;
  c[ImGuiCol_TextDisabled] = kColDim;
  c[ImGuiCol_PlotLines] = kColAccent;
}

void AppUi::leave_sweep_if_needed(int next_tab) {
  if (_sweeping_active && next_tab != TabSpectrum) {
    _sweeping_active = false;
    _link.stop_sweep(_s.channel_mhz, _s.hdz);
  }
}

void AppUi::set_menu_open(bool open) {
  if (_menu_open == open) return;
  _menu_open = open;
  if (!open) leave_sweep_if_needed(-1);
  _last_mouse_s = now_s();
}

void AppUi::set_tab(int tab) {
  tab = std::clamp(tab, 0, 5);
  leave_sweep_if_needed(tab);
  _tab = tab;
  if (_tab == TabSpectrum && _link.state() == DesktopUsbLink::State::Running && !_sweeping_active) {
    const auto sp = span_for_band(_s.band);
    _link.sweep(sp.first, sp.second);
    _sweeping_active = true;
  }
}

void AppUi::notify_mouse_activity() { _last_mouse_s = now_s(); }

void AppUi::tune_to(double mhz, bool hdz, char band) {
  _s.channel_mhz = mhz;
  _s.hdz = hdz;
  if (band) _s.band = band;
  _sweeping_active = false;
  _dvr.on_retune();
  _link.tune(mhz, hdz);
  settings_save(_s);
}

void AppUi::toggle_recording() {
  if (_dvr.is_recording()) {
    _dvr.stop();
    _toast = "Clip saved";
    _toast_until_s = now_s() + 2.5;
  } else {
    const int w = _bridge.width() > 0 ? _bridge.width() : 720;
    const int h = _bridge.height() > 0 ? _bridge.height() : 484;
    const StatusSnapshot st = _link.status();
    const int fps = (st.fps >= 20 && st.fps <= 100) ? static_cast<int>(std::lround(st.fps)) : (_s.hdz ? 60 : 60);
    std::string err;
    if (_dvr.start(w, h, fps, channel_label(_s.hdz, _s.band, _s.channel_mhz), _s, &err)) {
      _toast = "Recording started";
    } else {
      _toast = err.empty() ? "Cannot start recording" : err;
    }
    _toast_until_s = now_s() + 3.0;
  }
}

void AppUi::handle_shortcut(int action) {
  if (action == 0) set_menu_open(!_menu_open);
  else if (action == 1) toggle_recording();
  else if (action == 2) {
    if (_link.state() == DesktopUsbLink::State::Running) {
      _sweeping_active = false;
      _link.scan(_s.channel_mhz, _s.hdz);
      _toast = "Scanning bands...";
      _toast_until_s = now_s() + 2.5;
    }
  } else if (action == 3) {
    _s.show_hud = !_s.show_hud;
    settings_save(_s);
  } else if (action == 4) {
    _s.stereo = !_s.stereo;
    settings_save(_s);
  } else if (action == 5 || action == 6) {
    const auto next = step_channel(_s.hdz, _s.band, _s.channel_mhz, action == 5 ? -1 : 1);
    tune_to(next.mhz, _s.hdz, next.band);
  } else if (action >= 11 && action <= 18) {
    const auto list = active_channel_list(_s.hdz, _s.band);
    const size_t idx = static_cast<size_t>(action - 11);
    if (idx < list.size()) tune_to(list[idx].mhz, _s.hdz, list[idx].band);
  }
}

UiFrameResult AppUi::render(int view_w, int view_h, bool is_fullscreen) {
  UiFrameResult res;
  res.card_label = _test_card ? "" : channel_label(_s.hdz, _s.band, _s.channel_mhz);

  const double t = now_s();
  const StatusSnapshot st = _link.status();

  // Drive USB check step 1 -> step 2 progression.
  if (_usb_check_step == 1 && st.test.done) {
    _usb_check_40_result = st.test.verdict.empty() ? "done" : st.test.verdict;
    _usb_check_step = 2;
    _link.start_usb_check(2, 15.0);
  } else if (_usb_check_step == 2 && st.test.done && st.test.rate_msps == 20) {
    _usb_check_20_result = st.test.verdict.empty() ? "done" : st.test.verdict;
    _usb_check_step = 0;
  }

  // Drive auto-record state machine.
  const bool locked = st.locked || _test_card;
  const int fw = _bridge.width() > 0 ? _bridge.width() : 720;
  const int fh = _bridge.height() > 0 ? _bridge.height() : 484;
  const int fps = (st.fps >= 20 && st.fps <= 100) ? static_cast<int>(std::lround(st.fps)) : 60;
  _dvr.tick_auto(_s.auto_record && !_sweeping_active, locked, fw, fh, fps, res.card_label, _s);

  if (t - _last_dvr_stat_s >= 1.0) {
    _last_dvr_stat_s = t;
    _dvr_stats = DvrRecorder::folder_stats(_s.dvr_dir);
  }

  const float target_inset = _menu_open ? 1.0f : 0.0f;
  _inset += (target_inset - _inset) * 0.25f;
  if (std::abs(target_inset - _inset) < 0.01f) _inset = target_inset;
  res.inset = _inset;

  if (_menu_open) {
    draw_status_bar(view_w, is_fullscreen, res);

    const float bar_h = 46.0f;
    const float rail_w = 224.0f;
    const float pad = 12.0f;

    // Left rail (leaves a transparent cutout at the bottom for the live video preview!)
    ImGui::SetNextWindowPos(ImVec2(0, bar_h));
    ImGui::SetNextWindowSize(ImVec2(rail_w, static_cast<float>(view_h) - bar_h));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 0));  // Transparent so preview hole shows through
    ImGui::Begin("##rail", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBringToFrontOnFocus);

    const float preview_h = 150.0f;
    const float nav_h = std::max(180.0f, static_cast<float>(view_h) - bar_h - preview_h - pad * 3.0f);

    // Solid background behind navigation buttons
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(0, bar_h), ImVec2(rail_w, static_cast<float>(view_h) - preview_h - pad * 2.0f),
                      IM_COL32(18, 22, 29, 255));
    dl->AddRectFilled(ImVec2(0, static_cast<float>(view_h) - preview_h - pad * 2.0f),
                      ImVec2(pad, static_cast<float>(view_h)), IM_COL32(18, 22, 29, 255));
    dl->AddRectFilled(ImVec2(rail_w - pad, static_cast<float>(view_h) - preview_h - pad * 2.0f),
                      ImVec2(rail_w, static_cast<float>(view_h)), IM_COL32(18, 22, 29, 255));
    dl->AddRectFilled(ImVec2(0, static_cast<float>(view_h) - pad),
                      ImVec2(rail_w, static_cast<float>(view_h)), IM_COL32(18, 22, 29, 255));
    dl->AddLine(ImVec2(rail_w - 1, bar_h), ImVec2(rail_w - 1, static_cast<float>(view_h)), IM_COL32(42, 52, 66, 255));

    ImGui::SetCursorPos(ImVec2(pad, pad));
    ImGui::BeginChild("##tabs_box", ImVec2(rail_w - pad * 2, nav_h), false, ImGuiWindowFlags_NoBackground);
    static const char *kTabs[] = {"Channel", "Spectrum", "View", "Picture", "Signal", "DVR"};
    for (int i = 0; i < 6; i++) {
      const bool active = (_tab == i);
      if (active) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.36f, 0.52f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.18f, 0.44f, 0.62f, 1.0f));
      } else {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.10f, 0.12f, 0.16f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.15f, 0.19f, 0.25f, 1.0f));
      }
      if (ImGui::Button(kTabs[i], ImVec2(-1, 38))) set_tab(i);
      ImGui::PopStyleColor(2);
    }
    ImGui::EndChild();

    // Transparent preview cutout rectangle
    const float px0 = pad;
    const float py0 = static_cast<float>(view_h) - preview_h - pad;
    const float pw = rail_w - pad * 2;
    const float ph = preview_h;
    res.preview = kp::Preview{kp::Rect{px0, py0, pw, ph}, 10.0f};

    dl->AddRect(ImVec2(px0, py0), ImVec2(px0 + pw, py0 + ph),
                locked ? IM_COL32(34, 197, 94, 220) : IM_COL32(72, 86, 108, 220), 10.0f, 0, 1.5f);
    // Status dot & tiny label over preview top-left
    const ImU32 dot_col = _test_card ? IM_COL32(56, 189, 248, 255)
                          : locked   ? IM_COL32(34, 197, 94, 255)
                          : (_link.state() == DesktopUsbLink::State::Running) ? IM_COL32(245, 158, 11, 255)
                                                                              : IM_COL32(239, 68, 68, 255);
    dl->AddCircleFilled(ImVec2(px0 + 13, py0 + 13), 4.5f, dot_col);
    if (!locked) {
      dl->AddText(ImVec2(px0 + 24, py0 + 6), IM_COL32(240, 244, 248, 240),
                  _link.state() == DesktopUsbLink::State::Running ? "No lock" : "Watch");
    }

    ImGui::SetCursorScreenPos(ImVec2(px0, py0));
    if (ImGui::InvisibleButton("##preview_click", ImVec2(pw, ph))) {
      set_menu_open(false);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click to watch full screen (Esc / M for menu)");

    ImGui::End();
    ImGui::PopStyleColor();

    // Right content panel
    ImGui::SetNextWindowPos(ImVec2(rail_w, bar_h));
    ImGui::SetNextWindowSize(ImVec2(static_cast<float>(view_w) - rail_w, static_cast<float>(view_h) - bar_h));
    ImGui::Begin("##content", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBringToFrontOnFocus);
    switch (_tab) {
      case TabChannel: draw_channel_tab(res); break;
      case TabSpectrum: draw_spectrum_tab(res); break;
      case TabView: draw_view_tab(view_w, is_fullscreen, res); break;
      case TabPicture: draw_picture_tab(res); break;
      case TabSignal: draw_signal_tab(res); break;
      case TabDvr: draw_dvr_tab(res); break;
    }
    ImGui::End();
  } else {
    draw_fullscreen_hud(view_w, view_h, res);
  }

  if (_show_setup_guide) draw_setup_guide_modal();

  // Toast popup
  if (t < _toast_until_s && !_toast.empty()) {
    ImGui::SetNextWindowPos(ImVec2(view_w * 0.5f, view_h - 48.0f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowBgAlpha(0.88f);
    ImGui::Begin("##toast", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                     ImGuiWindowFlags_NoNav);
    ImGui::TextUnformatted(_toast.c_str());
    ImGui::End();
  }

  res.test_card_enabled = _test_card;
  return res;
}

void AppUi::draw_status_bar(int view_w, bool is_fullscreen, UiFrameResult &res) {
  ImGui::SetNextWindowPos(ImVec2(0, 0));
  ImGui::SetNextWindowSize(ImVec2(static_cast<float>(view_w), 46.0f));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14, 8));
  ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.06f, 0.075f, 0.10f, 1.0f));
  ImGui::Begin("##topbar", nullptr,
               ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                   ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoCollapse);

  const auto st_enum = _link.state();
  const StatusSnapshot st = _link.status();
  ImVec4 dot = kColDim;
  std::string text;
  if (_test_card) {
    dot = kColAccent;
    text = "Test Card Active";
  } else if (st_enum == DesktopUsbLink::State::Running) {
    if (st.locked) {
      dot = kColLive;
      char b[160];
      std::snprintf(b, sizeof b, "%s  %.0f MHz  |  %s  |  USB %s  |  %.0f fps",
                    channel_label(_s.hdz, _s.band, _s.channel_mhz).c_str(), _s.channel_mhz,
                    st.video_std.c_str(), _link.usb2() ? "2.0" : "3.0", st.fps);
      text = b;
    } else if (st.mode == "scan") {
      dot = kColAccent;
      text = "Scanning " + std::to_string(st.scan_step) + " / " + std::to_string(st.scan_steps);
    } else if (st.mode == "sweep") {
      dot = kColAccent;
      text = "Spectrum sweep active";
    } else {
      dot = kColWarn;
      text = _link.message().empty() ? "Connected - waiting for video signal" : _link.message();
    }
  } else if (st_enum == DesktopUsbLink::State::Switching || st_enum == DesktopUsbLink::State::Opening ||
             st_enum == DesktopUsbLink::State::Reopening) {
    dot = kColAccent;
    text = _link.message().empty() ? DesktopUsbLink::state_name(st_enum) : _link.message();
  } else {
    dot = kColErr;
    text = _link.message().empty() ? "Plug in an RTL8812BU USB Wi-Fi adapter." : _link.message();
  }

  ImGui::TextColored(kColAccent, "fpvDROID");
  ImGui::SameLine();
  {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float r = 4.5f;
    ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p.x + r + 1.0f, p.y + ImGui::GetTextLineHeight() * 0.5f), r,
                                                ImGui::ColorConvertFloat4ToU32(dot));
    ImGui::Dummy(ImVec2(r * 2.0f + 4.0f, ImGui::GetTextLineHeight()));
  }
  ImGui::SameLine();
  ImGui::TextUnformatted(text.c_str());
  const std::string cause = _link.cause();
  if (!cause.empty() && ImGui::IsItemHovered()) {
    ImGui::SetTooltip("%s", cause.c_str());
  }

  // Right-aligned controls
  const float right_x = static_cast<float>(view_w) - 340.0f;
  if (right_x > ImGui::GetCursorPosX() + 12.0f) ImGui::SameLine(right_x);
  else ImGui::SameLine();

  if (st_enum != DesktopUsbLink::State::Running && !_test_card) {
    if (ImGui::Button("Retry")) _link.retry_now();
    ImGui::SameLine();
    if (ImGui::Button("Setup Guide")) _show_setup_guide = true;
    ImGui::SameLine();
  } else {
    if (_dvr.is_recording()) {
      ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.14f, 0.14f, 1.0f));
      if (ImGui::Button(("REC " + fmt_time(_dvr.elapsed_s())).c_str())) toggle_recording();
      ImGui::PopStyleColor();
    } else {
      if (ImGui::Button("Rec (R)")) toggle_recording();
    }
    ImGui::SameLine();
  }

  if (ImGui::Button(is_fullscreen ? "Window (F)" : "Fullscreen (F)")) res.request_fullscreen_toggle = true;
  ImGui::SameLine();
  if (ImGui::Button("Watch")) set_menu_open(false);

  ImGui::End();
  ImGui::PopStyleColor();
  ImGui::PopStyleVar();
}

void AppUi::draw_channel_tab(UiFrameResult &res) {
  const StatusSnapshot st = _link.status();
  ImGui::TextColored(kColDim, "SYSTEM");
  if (ImGui::RadioButton("Analog", !_s.hdz)) {
    _s.hdz = false;
    res.settings_dirty = true;
    tune_to(_s.channel_mhz, false, _s.band);
  }
  ImGui::SameLine();
  if (ImGui::RadioButton("HDZero", _s.hdz)) {
    _s.hdz = true;
    if (_link.usb2()) {
      _toast = "HDZero requires USB 3.0";
      _toast_until_s = now_s() + 3.0;
    }
    res.settings_dirty = true;
    tune_to(_s.channel_mhz, true, _s.band);
  }

  ImGui::Spacing();
  ImGui::TextColored(kColDim, _s.hdz ? "HDZERO BAND" : "BAND");
  if (_s.hdz) {
    const bool is_low = (_s.band == 'L');
    if (ImGui::RadioButton("Raceband (R1-R8, E1, F1, F2, F4)", !is_low)) {
      _s.band = 'R';
      res.settings_dirty = true;
    }
    ImGui::SameLine();
    if (ImGui::RadioButton("Lowband (L1-L8)", is_low)) {
      _s.band = 'L';
      res.settings_dirty = true;
    }
  } else {
    for (size_t i = 0; i < kAnalogBands.size(); i++) {
      if (i > 0) ImGui::SameLine();
      const auto &b = kAnalogBands[i];
      const bool active = (_s.band == b.code);
      if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.45f, 0.65f, 1.0f));
      char label[32];
      std::snprintf(label, sizeof label, "%c  %s", b.code, b.title);
      if (ImGui::Button(label)) {
        _s.band = b.code;
        res.settings_dirty = true;
      }
      if (active) ImGui::PopStyleColor();
    }
  }

  ImGui::Spacing();
  ImGui::TextColored(kColDim, "CHANNELS");
  const auto list = active_channel_list(_s.hdz, _s.band);
  const float avail = ImGui::GetContentRegionAvail().x;
  const int cols = std::max(2, std::min(4, static_cast<int>(avail / 150.0f)));
  for (size_t i = 0; i < list.size(); i++) {
    if (i % cols != 0) ImGui::SameLine();
    const auto &ch = list[i];
    const bool selected = std::fabs(_s.channel_mhz - ch.mhz) < 1.0;
    if (selected) {
      ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.13f, 0.50f, 0.72f, 1.0f));
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.18f, 0.58f, 0.80f, 1.0f));
    }
    char lbl[48];
    std::snprintf(lbl, sizeof lbl, "%s\n%d MHz", ch.name, ch.mhz);
    if (ImGui::Button(lbl, ImVec2((avail - (cols - 1) * 10.0f) / cols, 56.0f))) {
      tune_to(ch.mhz, _s.hdz, ch.band);
      res.settings_dirty = true;
    }
    if (selected) ImGui::PopStyleColor(2);
  }

  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();
  const bool scanning = (st.mode == "scan");
  const bool ready = (_link.state() == DesktopUsbLink::State::Running);
  ImGui::BeginDisabled(!ready || scanning);
  if (ImGui::Button(scanning ? "Scanning..." : "Scan All Bands (S)", ImVec2(200, 38))) {
    _sweeping_active = false;
    _link.scan(_s.channel_mhz, _s.hdz);
  }
  ImGui::EndDisabled();
  if (scanning && st.scan_steps > 0) {
    ImGui::SameLine();
    char ptxt[32];
    std::snprintf(ptxt, sizeof ptxt, "%d of %d", st.scan_step, st.scan_steps);
    ImGui::ProgressBar(static_cast<float>(st.scan_step) / std::max(1, st.scan_steps), ImVec2(240, 26), ptxt);
  }

  if (!st.pilots.empty()) {
    ImGui::Spacing();
    ImGui::TextColored(kColDim, "DETECTED TRANSMITTERS");
    for (size_t i = 0; i < st.pilots.size(); i++) {
      const auto &p = st.pilots[i];
      char row[128];
      if (p.kind == "hdzero") {
        std::snprintf(row, sizeof row, "HDZ  %s  (%.0f MHz)   SNR %.1f dB   EVM %.1f dB",
                      p.name.c_str(), p.mhz, p.snr, p.evm);
      } else {
        std::snprintf(row, sizeof row, "%s  (%.0f MHz)   %s   SNR %.1f dB",
                      p.name.c_str(), p.mhz, p.std_name.c_str(), p.snr);
      }
      ImGui::PushID(static_cast<int>(i));
      if (ImGui::Button(row, ImVec2(-1, 34))) {
        const bool is_hdz = (p.kind == "hdzero");
        const auto *ch = is_hdz ? nearest_hdz_channel(p.mhz, 8.0) : nearest_channel(p.mhz, _s.band, 8.0);
        tune_to(p.mhz, is_hdz, ch ? ch->band : _s.band);
        res.settings_dirty = true;
      }
      ImGui::PopID();
    }
  }
}

void AppUi::draw_spectrum_tab(UiFrameResult &res) {
  const double t = now_s();
  const ChannelPlan plan = spectrum_plan(_s.spectrum_system, _s.band, _s.dji_model);

  ImGui::TextColored(kColDim, "CHANNEL PLAN");
  if (ImGui::RadioButton("Analog##sp", _s.spectrum_system == 0)) {
    _s.spectrum_system = 0;
    res.settings_dirty = true;
  }
  ImGui::SameLine();
  if (ImGui::RadioButton("DJI##sp", _s.spectrum_system == 1)) {
    _s.spectrum_system = 1;
    res.settings_dirty = true;
  }
  ImGui::SameLine();
  if (ImGui::RadioButton("HDZero##sp", _s.spectrum_system == 2)) {
    _s.spectrum_system = 2;
    res.settings_dirty = true;
  }

  if (_s.spectrum_system == 1) {
    ImGui::SameLine();
    ImGui::TextColored(kColDim, "  |  ");
    ImGui::SameLine();
    const char *models[] = {"V1/V2", "O3", "O4"};
    for (int i = 0; i < 3; i++) {
      if (i > 0) ImGui::SameLine();
      if (ImGui::RadioButton(models[i], _s.dji_model == i)) {
        _s.dji_model = i;
        res.settings_dirty = true;
      }
    }
  } else {
    ImGui::SameLine();
    ImGui::TextColored(kColDim, "  |  ");
    ImGui::SameLine();
    const bool low = (_s.band == 'L');
    if (ImGui::RadioButton("5.8 GHz", !low)) {
      _s.band = 'R';
      res.settings_dirty = true;
      if (_sweeping_active) _link.sweep(kMainSpanLo, kMainSpanHi);
    }
    ImGui::SameLine();
    if (ImGui::RadioButton("Lowband", low)) {
      _s.band = 'L';
      res.settings_dirty = true;
      if (_sweeping_active) _link.sweep(kLowSpanLo, kLowSpanHi);
    }
  }

  if (_link.state() == DesktopUsbLink::State::Running) {
    if (!_sweeping_active) {
      _link.sweep(plan.lo_mhz, plan.hi_mhz);
      _sweeping_active = true;
    }
    if (t - _last_spec_poll_s >= 0.15) {
      _last_spec_poll_s = t;
      _spectrum = _link.fetch_spectrum(plan.lo_mhz, plan.hi_mhz);
    }
  }

  ImGui::SameLine();
  ImGui::TextColored(kColDim, "   Sweeps: %d   (Click spectrum to tune)", _spectrum.sweeps);

  const ImVec2 canvas_pos = ImGui::GetCursorScreenPos();
  const ImVec2 avail = ImGui::GetContentRegionAvail();
  const float cw = std::max(300.0f, avail.x);
  const float ch = std::max(240.0f, std::min(380.0f, avail.y - 140.0f));
  const ImVec2 canvas_end(canvas_pos.x + cw, canvas_pos.y + ch);

  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(canvas_pos, canvas_end, IM_COL32(12, 16, 22, 255), 8.0f);
  dl->AddRect(canvas_pos, canvas_end, IM_COL32(45, 56, 72, 255), 8.0f);

  const double lo = plan.lo_mhz, hi = plan.hi_mhz;
  const float db_min = -4.0f, db_max = 46.0f;
  const auto x_of = [&](double mhz) { return canvas_pos.x + static_cast<float>((mhz - lo) / (hi - lo)) * cw; };
  const auto y_of = [&](float db) {
    const float u = std::clamp((db - db_min) / (db_max - db_min), 0.0f, 1.0f);
    return canvas_end.y - 24.0f - u * (ch - 48.0f);
  };

  // Horizontal dB grid
  for (int db = 0; db <= 40; db += 10) {
    const float y = y_of(static_cast<float>(db));
    dl->AddLine(ImVec2(canvas_pos.x, y), ImVec2(canvas_end.x, y), IM_COL32(34, 42, 54, 255));
    char lb[16];
    std::snprintf(lb, sizeof lb, "+%d dB", db);
    dl->AddText(ImVec2(canvas_pos.x + 6, y - 14), IM_COL32(120, 134, 152, 220), lb);
  }

  // Detected digital/Wi-Fi spans
  for (const auto &sg : _spectrum.signals) {
    const float x0 = std::max(canvas_pos.x, x_of(sg.lo_mhz));
    const float x1 = std::min(canvas_end.x, x_of(sg.hi_mhz));
    if (x1 <= x0) continue;
    ImU32 fill = IM_COL32(168, 85, 247, 45);
    ImU32 border = IM_COL32(192, 132, 252, 180);
    if (sg.kind == "wifi") {
      fill = sg.active ? IM_COL32(239, 68, 68, 45) : IM_COL32(245, 158, 11, 30);
      border = sg.active ? IM_COL32(239, 68, 68, 170) : IM_COL32(245, 158, 11, 140);
    } else if (sg.kind == "hdzero" || sg.kind == "hdzero_narrow") {
      fill = IM_COL32(34, 197, 94, 45);
      border = IM_COL32(34, 197, 94, 180);
    }
    dl->AddRectFilled(ImVec2(x0, canvas_pos.y + 20), ImVec2(x1, canvas_end.y - 24), fill);
    dl->AddRect(ImVec2(x0, canvas_pos.y + 20), ImVec2(x1, canvas_end.y - 24), border);
    dl->AddText(ImVec2(x0 + 4, canvas_pos.y + 24), border, sg.label.c_str());
  }

  // Channel plan markers
  for (const auto &m : plan.markers) {
    const float x = x_of(m.mhz);
    if (x < canvas_pos.x || x > canvas_end.x) continue;
    dl->AddLine(ImVec2(x, canvas_pos.y + 20), ImVec2(x, canvas_end.y - 24),
                m.wide ? IM_COL32(148, 163, 184, 70) : IM_COL32(100, 116, 139, 100));
    dl->AddText(ImVec2(x - 10, canvas_end.y - 20), IM_COL32(190, 200, 214, 220), m.name);
  }

  // Active sweep cursor
  if (_spectrum.at_mhz > lo && _spectrum.at_mhz < hi) {
    const float sx0 = x_of(_spectrum.at_mhz - _spectrum.at_width_mhz * 0.5);
    const float sx1 = x_of(_spectrum.at_mhz + _spectrum.at_width_mhz * 0.5);
    dl->AddRectFilled(ImVec2(sx0, canvas_pos.y), ImVec2(sx1, canvas_end.y - 24), IM_COL32(56, 189, 248, 22));
  }

  // Trace curve
  if (_spectrum.db.size() >= 2 && _spectrum.bin_mhz > 0) {
    std::vector<ImVec2> pts;
    pts.reserve(_spectrum.db.size());
    const float base_y = y_of(0);
    for (size_t i = 0; i < _spectrum.db.size(); i++) {
      const float v = _spectrum.db[i];
      if (v < -500.0f) continue;
      const double f = _spectrum.first_mhz + i * _spectrum.bin_mhz;
      pts.emplace_back(x_of(f), y_of(v));
    }
    for (size_t i = 1; i < pts.size(); i++) {
      dl->AddLine(pts[i - 1], pts[i], IM_COL32(56, 189, 248, 255), 2.0f);
      if (pts[i].y < base_y) {
        dl->AddQuadFilled(ImVec2(pts[i - 1].x, base_y), ImVec2(pts[i].x, base_y), pts[i], pts[i - 1],
                          IM_COL32(56, 189, 248, 36));
      }
    }
  } else {
    const char *empty_msg = _link.state() == DesktopUsbLink::State::Running ? "Collecting spectrum sweep..."
                                                                           : "Connect an adapter to sweep 5.8 GHz spectrum.";
    dl->AddText(ImVec2(canvas_pos.x + cw * 0.5f - 130.0f, canvas_pos.y + ch * 0.5f - 8.0f),
                IM_COL32(148, 163, 184, 220), empty_msg);
  }

  ImGui::InvisibleButton("##spec_canvas", ImVec2(cw, ch));
  if (ImGui::IsItemHovered()) {
    const float mx = ImGui::GetIO().MousePos.x;
    const double hover_mhz = lo + ((mx - canvas_pos.x) / cw) * (hi - lo);
    ImGui::SetTooltip("%.1f MHz", hover_mhz);
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
      const bool target_hdz = (_s.spectrum_system == 2);
      const auto *c = target_hdz ? nearest_hdz_channel(hover_mhz, 10.0) : nearest_channel(hover_mhz, _s.band, 10.0);
      tune_to(c ? c->mhz : hover_mhz, target_hdz, c ? c->band : _s.band);
      set_tab(TabChannel);
      res.settings_dirty = true;
    }
  }

  ImGui::Spacing();
  ImGui::TextColored(kColDim, "DETECTED SIGNALS");
  if (_spectrum.carriers.empty() && _spectrum.signals.empty()) {
    ImGui::TextDisabled("None detected yet.");
  } else {
    for (size_t i = 0; i < _spectrum.carriers.size(); i++) {
      const auto &c = _spectrum.carriers[i];
      const bool is_hdz = (c.kind == "hdzero" || c.kind == "hdzero_narrow");
      const bool tunable = c.kind.empty() || is_hdz;
      char lbl[128];
      std::snprintf(lbl, sizeof lbl, "%.1f MHz  (%.0f MHz wide, +%.1f dB)  %s", c.mhz, c.width, c.snr,
                    c.kind.empty() ? "Analog" : c.kind.c_str());
      ImGui::BeginDisabled(!tunable);
      ImGui::PushID(static_cast<int>(i));
      if (ImGui::Button(lbl, ImVec2(380, 30))) {
        const auto *ch_e = is_hdz ? nearest_hdz_channel(c.mhz, 8.0) : nearest_channel(c.mhz, _s.band, 8.0);
        tune_to(ch_e ? ch_e->mhz : c.mhz, is_hdz, ch_e ? ch_e->band : _s.band);
        set_tab(TabChannel);
        res.settings_dirty = true;
      }
      ImGui::PopID();
      ImGui::EndDisabled();
    }
  }
}

void AppUi::draw_view_tab(int, bool is_fullscreen, UiFrameResult &res) {
  ImGui::TextColored(kColDim, "ASPECT RATIO (ANALOG)");
  if (ImGui::RadioButton("4:3", _s.aspect_mode == 0)) { _s.aspect_mode = 0; res.settings_dirty = true; }
  ImGui::SameLine();
  if (ImGui::RadioButton("16:9", _s.aspect_mode == 1)) { _s.aspect_mode = 1; res.settings_dirty = true; }

  ImGui::Spacing();
  ImGui::TextColored(kColDim, "SCALING");
  if (ImGui::RadioButton("Fit (black bars)", _s.fit_mode == 0)) { _s.fit_mode = 0; res.settings_dirty = true; }
  ImGui::SameLine();
  if (ImGui::RadioButton("Stretch", _s.fit_mode == 1)) { _s.fit_mode = 1; res.settings_dirty = true; }
  ImGui::SameLine();
  if (ImGui::RadioButton("Crop", _s.fit_mode == 2)) { _s.fit_mode = 2; res.settings_dirty = true; }

  ImGui::Spacing();
  if (ImGui::SliderFloat("Picture Size", &_s.scale, 0.3f, 2.0f, "%.2fx")) res.settings_dirty = true;

  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();
  ImGui::TextColored(kColDim, "GOGGLES MODE (SIDE-BY-SIDE STEREO)");
  if (ImGui::Checkbox("Enable Goggles Mode (G)", &_s.stereo)) res.settings_dirty = true;
  if (_s.stereo) {
    if (ImGui::SliderFloat("Eye Picture Size", &_s.goggles_scale, 0.3f, 1.5f, "%.2fx")) res.settings_dirty = true;
    if (ImGui::SliderFloat("Eye Spacing (IPD shift)", &_s.eye_shift, -0.20f, 0.20f, "%+.3f")) res.settings_dirty = true;
    if (ImGui::SliderFloat("Horizontal Offset", &_s.offset_x, -0.25f, 0.25f, "%+.3f")) res.settings_dirty = true;
    if (ImGui::SliderFloat("Vertical Offset", &_s.offset_y, -0.25f, 0.25f, "%+.3f")) res.settings_dirty = true;
    if (ImGui::Button("Reset Goggles Alignment")) {
      _s.goggles_scale = 0.85f;
      _s.eye_shift = _s.offset_x = _s.offset_y = 0.0f;
      res.settings_dirty = true;
    }
  }

  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();
  ImGui::TextColored(kColDim, "DISPLAY");
  if (ImGui::Checkbox("Vsync (off enables low-latency strip drawing)", &_s.vsync)) res.settings_dirty = true;
  if (ImGui::Checkbox("Show Telemetry HUD in Fullscreen (H)", &_s.show_hud)) res.settings_dirty = true;
  ImGui::Spacing();
  if (ImGui::Button(is_fullscreen ? "Exit Fullscreen (F)" : "Enter Fullscreen (F)", ImVec2(200, 34)))
    res.request_fullscreen_toggle = true;
}

void AppUi::draw_picture_tab(UiFrameResult &res) {
  ImGui::TextColored(kColDim, "ANALOG PICTURE FILTERS (ZERO ADDED LATENCY)");
  res.settings_dirty |= ImGui::Checkbox("Weak signal recovery (keeps shapes visible in static)", &_s.weak_signal);
  res.settings_dirty |= ImGui::Checkbox("Hide static rows (replaces interference bursts)", &_s.hold_torn);
  res.settings_dirty |= ImGui::Checkbox("Noise filter (reduces color speckle and grain)", &_s.noise_filter);
  res.settings_dirty |= ImGui::Checkbox("Comb filter (sharper detail, removes rainbow fringes)", &_s.comb);
  res.settings_dirty |= ImGui::Checkbox("Smooth lines (edge-directed deinterlacing)", &_s.smooth_lines);
  res.settings_dirty |= ImGui::Checkbox("Auto levels (adaptive black/white contrast)", &_s.auto_levels);

  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();
  ImGui::TextColored(kColDim, "HDZERO");
  res.settings_dirty |= ImGui::Checkbox("Show flight controller OSD", &_s.hdz_show_osd);
  res.settings_dirty |= ImGui::Checkbox("Hide bad blocks (repair/hold corrupt tiles)", &_s.hdz_hide_bad_blocks);
}

void AppUi::draw_signal_tab(UiFrameResult &res) {
  const AdapterInfo ad = _link.adapter();
  const StatusSnapshot st = _link.status();

  ImGui::BeginChild("##ad_card", ImVec2(-1, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
  if (_link.is_sim()) {
    ImGui::TextColored(kColAccent, "Simulated Receiver (KP_SIM_FILE)");
    ImGui::TextDisabled("Running full radio + decoder pipeline from IQ recording.");
  } else if (ad.vid != 0) {
    ImGui::TextColored(ad.superspeed ? kColLive : kColWarn, "%s  (%04x:%04x)", ad.name.c_str(), ad.vid, ad.pid);
    ImGui::TextDisabled("USB Bus %d  Port %s  |  Link: %s", ad.bus, ad.port.c_str(),
                        ad.superspeed ? "USB 3.0 SuperSpeed" : "USB 2.0 High-Speed");
  } else {
    ImGui::TextColored(kColErr, "No compatible RTL8812BU adapter detected");
    ImGui::TextDisabled("Supported: Archer T4U v3, T5U Plus, T3U, T3U Plus, generic 0bda:b812");
  }
  if (!_link.is_sim() && _link.state() != DesktopUsbLink::State::Running) {
    const std::string msg = _link.message();
    const std::string cause = _link.cause();
    if (!msg.empty()) ImGui::TextColored(kColWarn, "%s", msg.c_str());
    if (!cause.empty()) {
      ImGui::PushStyleColor(ImGuiCol_Text, kColErr);
      ImGui::TextWrapped("Detail: %s", cause.c_str());
      ImGui::PopStyleColor();
    }
  }
  if (!_link.is_sim()) {
    if (ImGui::Button("Reconnect")) _link.reconnect();
    ImGui::SameLine();
    if (ImGui::Button("Switch to USB 3")) _link.force_usb3_switch();
    ImGui::SameLine();
  }
  if (ImGui::Button("Setup Guide")) _show_setup_guide = true;
  ImGui::EndChild();

#ifdef _WIN32
  {
    const double t = now_s();
    if (t - _last_win_drv_poll_s >= 1.0) {
      _last_win_drv_poll_s = t;
      _win_drivers = win_driver::list_adapters();
    }
    const bool elevated = win_driver::is_elevated();

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    ImGui::TextColored(kColDim, "WINDOWS DRIVER (AUTO-WINUSB)");
    if (elevated) {
      ImGui::TextColored(kColLive, "Privileges: Administrator (auto-WinUSB enabled)");
    } else {
      ImGui::TextColored(kColWarn, "Privileges: Standard user (admin needed to switch USB driver)");
      ImGui::SameLine();
      if (ImGui::Button("Restart as Admin")) res.request_restart_as_admin = true;
    }

    if (!_win_drivers.empty()) {
      for (const auto &d : _win_drivers) {
        const char *label = d.is_winusb
                                ? (d.managed_by_us ? "WinUSB (auto — Wi-Fi restores on exit)" : "WinUSB (external)")
                                : (d.service.empty() ? "No driver" : d.service.c_str());
        ImVec4 col = d.is_winusb ? kColLive : kColWarn;
        ImGui::TextColored(col, "  %04x:%04x  ->  %s", d.vid, d.pid, label);
      }
    }

    res.settings_dirty |=
        ImGui::Checkbox("Auto-switch to WinUSB on open & restore Wi-Fi on close", &_s.auto_winusb);

    ImGui::BeginDisabled(!elevated || _link.is_sim());
    if (ImGui::Button("Switch to WinUSB")) {
      _link.switch_driver_to_winusb();
      _last_win_drv_poll_s = 0.0;
    }
    ImGui::SameLine();
    if (ImGui::Button("Restore Wi-Fi Driver")) {
      _link.restore_wifi_driver();
      _last_win_drv_poll_s = 0.0;
    }
    ImGui::EndDisabled();
  }
#endif

  ImGui::Spacing();
  ImGui::TextColored(kColDim, "RECEIVER OPTIONS");
  if (ImGui::RadioButton("Diversity: Combine", _s.diversity == 1)) { _s.diversity = 1; res.settings_dirty = true; }
  ImGui::SameLine();
  if (ImGui::RadioButton("Best", _s.diversity == 2)) { _s.diversity = 2; res.settings_dirty = true; }
  ImGui::SameLine();
  if (ImGui::RadioButton("Off", _s.diversity == 0)) { _s.diversity = 0; res.settings_dirty = true; }

  if (ImGui::RadioButton("Rate: Auto (40->20)", _s.rate_mode == 0)) { _s.rate_mode = 0; res.settings_dirty = true; }
  ImGui::SameLine();
  if (ImGui::RadioButton("40 MS/s", _s.rate_mode == 1)) { _s.rate_mode = 1; res.settings_dirty = true; }
  ImGui::SameLine();
  if (ImGui::RadioButton("20 MS/s", _s.rate_mode == 2)) { _s.rate_mode = 2; res.settings_dirty = true; }

  res.settings_dirty |= ImGui::Checkbox("Off-centre tuning (avoids DC notch artifact at 40 MS/s)", &_s.offset_tuning);
  res.settings_dirty |= ImGui::Checkbox("Blind spot repair (undoes chip DC filter)", &_s.blind_spot_repair);
  res.settings_dirty |= ImGui::Checkbox("Auto gain", &_s.gain_auto);
  if (!_s.gain_auto) {
    ImGui::SameLine();
    ImGui::SetNextItemWidth(220);
    if (ImGui::SliderFloat("Gain (dB)", &_s.gain_db, 0.0f, 60.0f, "%.0f dB")) res.settings_dirty = true;
  }

  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();
  ImGui::TextColored(kColDim, "LIVE TELEMETRY");
  const LatencyStats lat = _bridge.latency_stats();
  ImGui::Text("USB: %s   Rate: %.0f MS/s   Dropped: %llu stream / %llu usb / %llu decode   Restarts: %llu",
              st.usb3 ? "3.0" : (_link.state() == DesktopUsbLink::State::Running ? "2.0" : "--"),
              st.fs / 1e6, (unsigned long long)st.stream_dropped, (unsigned long long)st.dropped,
              (unsigned long long)st.decode_dropped, (unsigned long long)st.restarts);
  ImGui::Text("DSP load: %.0f%%   Decode load: %.0f%%   Gain: %.0f dB (%s)   Latency: %.1f ms (top %.1f)",
              st.dsp_load * 100.0, st.decode_load * 100.0, st.gain_db, st.gain_auto ? "auto" : "manual",
              lat.handed.bottom, lat.handed.top);
  ImGui::Text("Antenna A: %.1f dB   B: %.1f dB   Combined: %.1f dB   B share: %.2f   Coherence: %.2f   Lag: %d%s",
              st.snr_a, st.snr_b, st.snr_c, st.b_share, st.coherence, st.lag, st.lag_measured ? "" : " (?)");
  if (_s.hdz && !st.hdz_mode.empty()) {
    ImGui::Text("HDZero: %s   EVM: %.1f dB   Blocks: %llu (bad %llu)   FC: %s",
                st.hdz_mode.c_str(), st.hdz_evm_db, (unsigned long long)st.hdz_blocks,
                (unsigned long long)st.hdz_bad_blocks, st.hdz_fc.c_str());
  }

  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();
  ImGui::TextColored(kColDim, "DEVELOPER OPTIONS");
  const bool ready = (_link.state() == DesktopUsbLink::State::Running);
  ImGui::BeginDisabled(!ready || _usb_check_step != 0);
  if (ImGui::Button("USB Check (40 & 20 MS/s)")) {
    _usb_check_step = 1;
    _usb_check_40_result.clear();
    _usb_check_20_result.clear();
    _link.start_usb_check(1, 15.0);
  }
  ImGui::EndDisabled();
  if (_usb_check_step != 0) {
    ImGui::SameLine();
    ImGui::TextColored(kColAccent, "Testing %d MS/s... %.0f / 15s (%.2f%% lost)", _usb_check_step == 1 ? 40 : 20,
                       st.test.elapsed_s, st.test.loss_pct);
  } else if (!_usb_check_40_result.empty() || !_usb_check_20_result.empty()) {
    ImGui::SameLine();
    ImGui::TextDisabled("40M: %s | 20M: %s", _usb_check_40_result.c_str(), _usb_check_20_result.c_str());
  }

  ImGui::SetNextItemWidth(100);
  ImGui::Combo("##iq_s", &_iq_capture_secs, "2 s\0005 s\00010 s\0");
  ImGui::SameLine();
  ImGui::BeginDisabled(!ready || st.iq_rec.busy || st.iq_rec.waiting);
  if (ImGui::Button("IQ Capture (.pk48)")) {
    const double secs = _iq_capture_secs == 0 ? 2.0 : _iq_capture_secs == 1 ? 5.0 : 10.0;
    const std::string dir = default_capture_dir();
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    char name[64];
    std::snprintf(name, sizeof name, "iq_%lld", static_cast<long long>(std::time(nullptr)));
    _link.start_iq_capture(secs, (std::filesystem::path(dir) / name).string());
    _toast = "IQ capture saved to " + dir;
    _toast_until_s = now_s() + 3.0;
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ImGui::Checkbox("Built-in Test Card", &_test_card)) {
    if (!_test_card) _bridge.clear();
  }

  ImGui::Spacing();
  if (ImGui::Button("Save Logs")) {
    const std::string path = (std::filesystem::path(default_capture_dir()) / "fpvdroid.log").string();
    _toast = _logs.save_to_file(path) ? ("Logs saved to " + path) : "Failed to save logs";
    _toast_until_s = now_s() + 3.0;
  }
  ImGui::SameLine();
  if (ImGui::Button("Clear Logs")) _logs.clear();
  ImGui::SameLine();
  if (ImGui::Button("Open Captures Folder")) open_folder_in_os(default_capture_dir());

  ImGui::BeginChild("##logview", ImVec2(-1, std::max(100.0f, ImGui::GetContentRegionAvail().y)), true);
  const auto lines = _logs.snapshot();
  for (const auto &line : lines) ImGui::TextUnformatted(line.c_str());
  if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 20.0f) ImGui::SetScrollHereY(1.0f);
  ImGui::EndChild();
}

void AppUi::draw_dvr_tab(UiFrameResult &res) {
  if (!DvrRecorder::ffmpeg_available()) {
    ImGui::TextColored(kColWarn, "ffmpeg was not found on PATH. Install ffmpeg to enable MP4 DVR recording.");
    ImGui::Spacing();
  }

  if (_dvr.is_recording()) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.14f, 0.14f, 1.0f));
    if (ImGui::Button(("Stop Recording (" + fmt_time(_dvr.elapsed_s()) + ")").c_str(), ImVec2(240, 42)))
      toggle_recording();
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::TextDisabled("Frames: %llu (dropped %llu)", (unsigned long long)_dvr.frames_written(),
                        (unsigned long long)_dvr.frames_dropped());
  } else {
    if (ImGui::Button("Start Recording (R)", ImVec2(240, 42))) toggle_recording();
  }
  if (!_dvr.last_error().empty()) ImGui::TextColored(kColErr, "Error: %s", _dvr.last_error().c_str());
  if (!_dvr.last_saved().empty()) ImGui::TextColored(kColLive, "Last clip: %s", _dvr.last_saved().c_str());

  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();
  res.settings_dirty |= ImGui::Checkbox("Auto-record (start after 1s lock, stop after 10s loss)", &_s.auto_record);
  res.settings_dirty |= ImGui::Checkbox("Record HDZero OSD in clips", &_s.record_osd);

  ImGui::Spacing();
  ImGui::TextColored(kColDim, "QUALITY");
  if (ImGui::RadioButton("Low", _s.dvr_quality == 0)) { _s.dvr_quality = 0; res.settings_dirty = true; }
  ImGui::SameLine();
  if (ImGui::RadioButton("Balanced", _s.dvr_quality == 1)) { _s.dvr_quality = 1; res.settings_dirty = true; }
  ImGui::SameLine();
  if (ImGui::RadioButton("Best", _s.dvr_quality == 2)) { _s.dvr_quality = 2; res.settings_dirty = true; }
  ImGui::SameLine();
  if (ImGui::RadioButton("Custom", _s.dvr_quality == 3)) { _s.dvr_quality = 3; res.settings_dirty = true; }
  if (_s.dvr_quality == 3) {
    ImGui::SetNextItemWidth(220);
    if (ImGui::SliderInt("Bitrate (Mb/s)", &_s.dvr_custom_mbps, 2, 50)) res.settings_dirty = true;
  }

  ImGui::Spacing();
  ImGui::TextColored(kColDim, "STORAGE LIMIT");
  const int limits[] = {0, 1, 5, 20};
  const char *limit_names[] = {"All", "1 GB", "5 GB", "20 GB"};
  for (int i = 0; i < 4; i++) {
    if (i > 0) ImGui::SameLine();
    if (ImGui::RadioButton(limit_names[i], _s.dvr_keep_gb == limits[i])) {
      _s.dvr_keep_gb = limits[i];
      res.settings_dirty = true;
    }
  }

  ImGui::Spacing();
  ImGui::TextColored(kColDim, "OUTPUT FOLDER");
  char buf[512];
  std::snprintf(buf, sizeof buf, "%s", _dvr_dir_buf.c_str());
  ImGui::SetNextItemWidth(420);
  if (ImGui::InputText("##dvr_dir", buf, sizeof buf)) {
    _dvr_dir_buf = buf;
    _s.dvr_dir = buf;
    res.settings_dirty = true;
  }
  ImGui::SameLine();
  if (ImGui::Button("Open Folder")) open_folder_in_os(_s.dvr_dir);
  ImGui::TextDisabled("%d clips   |   %s used   |   %s free",
                      _dvr_stats.clip_count, fmt_bytes(_dvr_stats.total_bytes).c_str(),
                      fmt_bytes(_dvr_stats.free_bytes).c_str());
}

void AppUi::draw_fullscreen_hud(int view_w, int view_h, UiFrameResult &) {
  const StatusSnapshot st = _link.status();
  const LatencyStats lat = _bridge.latency_stats();
  const double idle_s = now_s() - _last_mouse_s;

  if (!_s.stereo && _s.show_hud) {
    ImGui::SetNextWindowPos(ImVec2(16, 16));
    ImGui::SetNextWindowBgAlpha(0.62f);
    ImGui::Begin("##hud", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                     ImGuiWindowFlags_NoNav);
    const std::string ch = channel_label(_s.hdz, _s.band, _s.channel_mhz);
    ImGui::TextColored(kColAccent, "%s", ch.c_str());
    ImGui::SameLine();
    ImGui::Text("%.0f MHz", _s.channel_mhz);
    if (_link.usb2()) {
      ImGui::SameLine();
      ImGui::TextColored(kColErr, "USB 2.0");
    } else if (st.carrier_mhz > 0) {
      ImGui::SameLine();
      ImGui::Text("%+.1f MHz", st.carrier_mhz - _s.channel_mhz);
    }
    if (!st.video_std.empty() && st.video_std != "?") {
      ImGui::SameLine();
      ImGui::Text("|  %s", st.video_std.c_str());
    }
    if (_link.state() == DesktopUsbLink::State::Running) {
      ImGui::SameLine();
      ImGui::Text("|  A %.0f dB  B %.0f dB  |  Lock %.0f%%  |  %.0f MS/s  |  CPU %.0f%%",
                  st.snr_a, st.snr_b, st.lock_frac * 100.0f, st.fs / 1e6, st.decode_load * 100.0);
    }
    if (lat.handed.bottom > 0.0f) {
      ImGui::SameLine();
      ImGui::Text("|  %.1f ms", lat.handed.bottom);
    }
    ImGui::End();
  }

  // Clickable corner buttons when mouse moved or while recording
  if (idle_s < 2.8 || _dvr.is_recording() || view_w < 900) {
    ImGui::SetNextWindowPos(ImVec2(static_cast<float>(view_w) - 180.0f, 16.0f));
    ImGui::SetNextWindowBgAlpha(0.65f);
    ImGui::Begin("##fs_actions", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoNav);
    if (_dvr.is_recording()) {
      ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.80f, 0.14f, 0.14f, 1.0f));
      if (ImGui::Button(("REC " + fmt_time(_dvr.elapsed_s())).c_str())) toggle_recording();
      ImGui::PopStyleColor();
    } else {
      if (ImGui::Button("REC")) toggle_recording();
    }
    ImGui::SameLine();
    if (ImGui::Button("MENU")) set_menu_open(true);
    ImGui::End();
  }
  (void)view_h;
}

void AppUi::draw_setup_guide_modal() {
  ImGui::OpenPopup("RTL8812BU Adapter Setup Guide");
  ImGui::SetNextWindowSize(ImVec2(640, 440), ImGuiCond_FirstUseEver);
  if (ImGui::BeginPopupModal("RTL8812BU Adapter Setup Guide", &_show_setup_guide)) {
    ImGui::TextColored(kColAccent, "Supported USB Wi-Fi Adapters (Realtek RTL8812BU)");
    ImGui::BulletText("TP-Link Archer T4U v3 (2357:0115)");
    ImGui::BulletText("TP-Link Archer T5U Plus (2357:0116)");
    ImGui::BulletText("TP-Link Archer T3U (2357:012d)");
    ImGui::BulletText("TP-Link Archer T3U Plus (2357:0138)");
    ImGui::BulletText("Generic Realtek RTL8812BU (0bda:b812)");
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    ImGui::TextColored(kColLive, "Windows (automatic WinUSB switching)");
    ImGui::TextWrapped(
        "fpvdroid.exe automatically switches supported RTL8812BU adapters to WinUSB when opened "
        "(accept the Administrator prompt once) and restores the original Wi-Fi driver when closed.\n"
        "Manual fallback if Auto-WinUSB is disabled:\n"
        "  1. Plug the adapter directly into a USB 3.0 port (avoid hubs).\n"
        "  2. Run Zadig (https://zadig.akeo.ie/), enable Options -> List All Devices.\n"
        "  3. Select the adapter, choose WinUSB, and click Replace Driver.");
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    ImGui::TextColored(kColLive, "Linux (udev rule + blacklist rtw88_8822bu)");
    ImGui::TextWrapped("Run the bundled helper script:\n  sudo ./scripts/linux-setup-adapter.sh\n\nOr manually:");
    ImGui::TextDisabled("  sudo modprobe -r rtw88_8822bu");
    ImGui::TextDisabled("  echo 'blacklist rtw88_8822bu' | sudo tee /etc/modprobe.d/fpvdroid.conf");
    ImGui::TextDisabled("  SUBSYSTEM==\"usb\", ATTR{idVendor}==\"2357\", ATTR{idProduct}==\"0115\", MODE=\"0666\"");
    ImGui::Spacing();
    if (ImGui::Button("Close", ImVec2(120, 32))) {
      _show_setup_guide = false;
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }
}

}  // namespace kp::desktop
