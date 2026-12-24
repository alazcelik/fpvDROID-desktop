#include "settings.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#else
#include <unistd.h>
#endif

namespace kp::desktop {

namespace fs = std::filesystem;
using nlohmann::json;

namespace {
std::string env_str(const char *name) {
  const char *v = std::getenv(name);
  return (v && *v) ? std::string(v) : std::string();
}

std::string home_dir() {
#ifdef _WIN32
  std::string h = env_str("USERPROFILE");
  if (!h.empty()) return h;
  std::string d = env_str("HOMEDRIVE"), p = env_str("HOMEPATH");
  if (!d.empty() && !p.empty()) return d + p;
  return ".";
#else
  std::string h = env_str("HOME");
  return h.empty() ? "." : h;
#endif
}

template <typename T>
void get_if(const json &j, const char *key, T &out) {
  if (auto it = j.find(key); it != j.end()) {
    try {
      out = it->get<T>();
    } catch (...) {
    }
  }
}
}  // namespace

std::string settings_path() {
#ifdef _WIN32
  std::string base = env_str("APPDATA");
  if (base.empty()) base = home_dir();
  return (fs::path(base) / "fpvDROID" / "settings.json").string();
#else
  std::string xdg = env_str("XDG_CONFIG_HOME");
  fs::path base = xdg.empty() ? fs::path(home_dir()) / ".config" : fs::path(xdg);
  return (base / "fpvdroid" / "settings.json").string();
#endif
}

std::string default_dvr_dir() {
#ifdef _WIN32
  return (fs::path(home_dir()) / "Videos" / "fpvDROID").string();
#else
  return (fs::path(home_dir()) / "Videos" / "fpvDROID").string();
#endif
}

std::string default_capture_dir() {
  return (fs::path(home_dir()) / "Downloads" / "fpvDROID").string();
}

DesktopSettings settings_load() {
  DesktopSettings s;
  s.dvr_dir = default_dvr_dir();
  std::ifstream in(settings_path());
  if (!in) return s;
  try {
    json j = json::parse(in);
    get_if(j, "hdz", s.hdz);
    std::string b;
    get_if(j, "band", b);
    if (!b.empty()) s.band = b[0];
    get_if(j, "channel_mhz", s.channel_mhz);
    get_if(j, "spectrum_system", s.spectrum_system);
    get_if(j, "dji_model", s.dji_model);
    get_if(j, "weak_signal", s.weak_signal);
    get_if(j, "hold_torn", s.hold_torn);
    get_if(j, "noise_filter", s.noise_filter);
    get_if(j, "comb", s.comb);
    get_if(j, "smooth_lines", s.smooth_lines);
    get_if(j, "auto_levels", s.auto_levels);
    get_if(j, "hdz_show_osd", s.hdz_show_osd);
    get_if(j, "hdz_hide_bad_blocks", s.hdz_hide_bad_blocks);
    get_if(j, "aspect_mode", s.aspect_mode);
    get_if(j, "fit_mode", s.fit_mode);
    get_if(j, "scale", s.scale);
    get_if(j, "stereo", s.stereo);
    get_if(j, "goggles_scale", s.goggles_scale);
    get_if(j, "eye_shift", s.eye_shift);
    get_if(j, "offset_x", s.offset_x);
    get_if(j, "offset_y", s.offset_y);
    get_if(j, "vsync", s.vsync);
    get_if(j, "show_hud", s.show_hud);
    get_if(j, "diversity", s.diversity);
    get_if(j, "rate_mode", s.rate_mode);
    get_if(j, "offset_tuning", s.offset_tuning);
    get_if(j, "blind_spot_repair", s.blind_spot_repair);
    get_if(j, "gain_auto", s.gain_auto);
    get_if(j, "gain_db", s.gain_db);
    get_if(j, "auto_winusb", s.auto_winusb);
    get_if(j, "auto_record", s.auto_record);
    get_if(j, "record_osd", s.record_osd);
    get_if(j, "dvr_quality", s.dvr_quality);
    get_if(j, "dvr_custom_mbps", s.dvr_custom_mbps);
    get_if(j, "dvr_keep_gb", s.dvr_keep_gb);
    get_if(j, "dvr_dir", s.dvr_dir);
    get_if(j, "win_w", s.win_w);
    get_if(j, "win_h", s.win_h);
  } catch (...) {
  }
  if (s.dvr_dir.empty()) s.dvr_dir = default_dvr_dir();
  s.scale = std::clamp(s.scale, 0.2f, 3.0f);
  s.goggles_scale = std::clamp(s.goggles_scale, 0.2f, 2.0f);
  s.eye_shift = std::clamp(s.eye_shift, -0.25f, 0.25f);
  s.offset_x = std::clamp(s.offset_x, -0.5f, 0.5f);
  s.offset_y = std::clamp(s.offset_y, -0.5f, 0.5f);
  s.diversity = std::clamp(s.diversity, 0, 2);
  s.rate_mode = std::clamp(s.rate_mode, 0, 2);
  s.win_w = std::clamp(s.win_w, 640, 7680);
  s.win_h = std::clamp(s.win_h, 400, 4320);
  return s;
}

bool settings_save(const DesktopSettings &s) {
  std::error_code ec;
  fs::path p = settings_path();
  fs::create_directories(p.parent_path(), ec);
  json j;
  j["hdz"] = s.hdz;
  j["band"] = std::string(1, s.band);
  j["channel_mhz"] = s.channel_mhz;
  j["spectrum_system"] = s.spectrum_system;
  j["dji_model"] = s.dji_model;
  j["weak_signal"] = s.weak_signal;
  j["hold_torn"] = s.hold_torn;
  j["noise_filter"] = s.noise_filter;
  j["comb"] = s.comb;
  j["smooth_lines"] = s.smooth_lines;
  j["auto_levels"] = s.auto_levels;
  j["hdz_show_osd"] = s.hdz_show_osd;
  j["hdz_hide_bad_blocks"] = s.hdz_hide_bad_blocks;
  j["aspect_mode"] = s.aspect_mode;
  j["fit_mode"] = s.fit_mode;
  j["scale"] = s.scale;
  j["stereo"] = s.stereo;
  j["goggles_scale"] = s.goggles_scale;
  j["eye_shift"] = s.eye_shift;
  j["offset_x"] = s.offset_x;
  j["offset_y"] = s.offset_y;
  j["vsync"] = s.vsync;
  j["show_hud"] = s.show_hud;
  j["diversity"] = s.diversity;
  j["rate_mode"] = s.rate_mode;
  j["offset_tuning"] = s.offset_tuning;
  j["blind_spot_repair"] = s.blind_spot_repair;
  j["gain_auto"] = s.gain_auto;
  j["gain_db"] = s.gain_db;
  j["auto_winusb"] = s.auto_winusb;
  j["auto_record"] = s.auto_record;
  j["record_osd"] = s.record_osd;
  j["dvr_quality"] = s.dvr_quality;
  j["dvr_custom_mbps"] = s.dvr_custom_mbps;
  j["dvr_keep_gb"] = s.dvr_keep_gb;
  j["dvr_dir"] = s.dvr_dir;
  j["win_w"] = s.win_w;
  j["win_h"] = s.win_h;
  std::ofstream out(p, std::ios::trunc);
  if (!out) return false;
  out << j.dump(2) << "\n";
  return out.good();
}

bool open_folder_in_os(const std::string &path) {
  std::error_code ec;
  fs::create_directories(path, ec);
#ifdef _WIN32
  std::wstring wpath = fs::path(path).wstring();
  HINSTANCE res = ShellExecuteW(nullptr, L"open", wpath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
  return reinterpret_cast<intptr_t>(res) > 32;
#else
  pid_t pid = fork();
  if (pid == 0) {
    execlp("xdg-open", "xdg-open", path.c_str(), static_cast<char *>(nullptr));
    _exit(127);
  }
  return pid > 0;
#endif
}

}  // namespace kp::desktop
