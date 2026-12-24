// FPV channel tables, HDZero bands, and Spectrum channel plans matching Android fpvDROID.
#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <string>
#include <vector>

namespace kp::desktop {

struct ChannelEntry {
  const char *name;
  char band;
  int index;  // 1..8
  int mhz;
};

struct BandInfo {
  char code;
  const char *title;
  std::array<ChannelEntry, 8> channels;
};

inline constexpr std::array<BandInfo, 6> kAnalogBands{{
    {'R', "Raceband", {{
        {"R1", 'R', 1, 5658}, {"R2", 'R', 2, 5695}, {"R3", 'R', 3, 5732}, {"R4", 'R', 4, 5769},
        {"R5", 'R', 5, 5806}, {"R6", 'R', 6, 5843}, {"R7", 'R', 7, 5880}, {"R8", 'R', 8, 5917},
    }}},
    {'F', "Fatshark", {{
        {"F1", 'F', 1, 5740}, {"F2", 'F', 2, 5760}, {"F3", 'F', 3, 5780}, {"F4", 'F', 4, 5800},
        {"F5", 'F', 5, 5820}, {"F6", 'F', 6, 5840}, {"F7", 'F', 7, 5860}, {"F8", 'F', 8, 5880},
    }}},
    {'A', "Boscam A", {{
        {"A1", 'A', 1, 5865}, {"A2", 'A', 2, 5845}, {"A3", 'A', 3, 5825}, {"A4", 'A', 4, 5805},
        {"A5", 'A', 5, 5785}, {"A6", 'A', 6, 5765}, {"A7", 'A', 7, 5745}, {"A8", 'A', 8, 5725},
    }}},
    {'B', "Boscam B", {{
        {"B1", 'B', 1, 5733}, {"B2", 'B', 2, 5752}, {"B3", 'B', 3, 5771}, {"B4", 'B', 4, 5790},
        {"B5", 'B', 5, 5809}, {"B6", 'B', 6, 5828}, {"B7", 'B', 7, 5847}, {"B8", 'B', 8, 5866},
    }}},
    {'E', "Boscam E", {{
        {"E1", 'E', 1, 5705}, {"E2", 'E', 2, 5685}, {"E3", 'E', 3, 5665}, {"E4", 'E', 4, 5645},
        {"E5", 'E', 5, 5885}, {"E6", 'E', 6, 5905}, {"E7", 'E', 7, 5925}, {"E8", 'E', 8, 5945},
    }}},
    {'L', "Lowband", {{
        {"L1", 'L', 1, 5362}, {"L2", 'L', 2, 5399}, {"L3", 'L', 3, 5436}, {"L4", 'L', 4, 5473},
        {"L5", 'L', 5, 5510}, {"L6", 'L', 6, 5547}, {"L7", 'L', 7, 5584}, {"L8", 'L', 8, 5621},
    }}},
}};

inline constexpr std::array<ChannelEntry, 12> kHdzRaceband{{
    {"R1", 'R', 1, 5658}, {"R2", 'R', 2, 5695}, {"R3", 'R', 3, 5732}, {"R4", 'R', 4, 5769},
    {"R5", 'R', 5, 5806}, {"R6", 'R', 6, 5843}, {"R7", 'R', 7, 5880}, {"R8", 'R', 8, 5917},
    {"E1", 'E', 1, 5705}, {"F1", 'F', 1, 5740}, {"F2", 'F', 2, 5760}, {"F4", 'F', 4, 5800},
}};

inline constexpr std::array<ChannelEntry, 8> kHdzLowband{{
    {"L1", 'L', 1, 5362}, {"L2", 'L', 2, 5399}, {"L3", 'L', 3, 5436}, {"L4", 'L', 4, 5473},
    {"L5", 'L', 5, 5510}, {"L6", 'L', 6, 5547}, {"L7", 'L', 7, 5584}, {"L8", 'L', 8, 5621},
}};

inline constexpr int kLowSpanLo = 5340;
inline constexpr int kLowSpanHi = 5640;
inline constexpr int kMainSpanLo = 5635;
inline constexpr int kMainSpanHi = 5955;
inline constexpr double kSameChannelMhz = 8.0;
inline constexpr double kDjiWideMhz = 30.0;

struct PlanMarker {
  const char *name;
  double mhz;
  bool wide = false;
  bool analog_tunable = false;
  char band = 'R';
};

struct ChannelPlan {
  const char *title;
  std::vector<PlanMarker> markers;
  bool analog = false;
  bool hdz = false;
  int lo_mhz = kMainSpanLo;
  int hi_mhz = kMainSpanHi;
};

inline const BandInfo &find_band(char code) {
  const char up = static_cast<char>(std::toupper(static_cast<unsigned char>(code)));
  for (const auto &b : kAnalogBands)
    if (b.code == up) return b;
  return kAnalogBands[0];
}

inline int band_index(char code) {
  const char up = static_cast<char>(std::toupper(static_cast<unsigned char>(code)));
  for (size_t i = 0; i < kAnalogBands.size(); i++)
    if (kAnalogBands[i].code == up) return static_cast<int>(i);
  return 0;
}

inline std::pair<int, int> span_for_band(char band) {
  return std::toupper(static_cast<unsigned char>(band)) == 'L' ? std::pair{kLowSpanLo, kLowSpanHi}
                                                                : std::pair{kMainSpanLo, kMainSpanHi};
}

inline const ChannelEntry *find_channel_by_name(const std::string &raw) {
  if (raw.size() < 2) return nullptr;
  std::string up = raw;
  for (char &c : up) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  for (const auto &b : kAnalogBands)
    for (const auto &ch : b.channels)
      if (up == ch.name) return &ch;
  return nullptr;
}

inline const ChannelEntry *nearest_channel(double mhz, char prefer_band, double max_off_mhz = kSameChannelMhz) {
  const ChannelEntry *best = nullptr;
  double best_dist = max_off_mhz;
  auto check = [&](const ChannelEntry &c) {
    const double d = std::fabs(c.mhz - mhz);
    if (d < best_dist - 0.01) {
      best_dist = d;
      best = &c;
    }
  };
  for (const auto &c : find_band(prefer_band).channels) check(c);
  for (const auto &b : kAnalogBands) {
    if (b.code == find_band(prefer_band).code) continue;
    for (const auto &c : b.channels) check(c);
  }
  return best;
}

inline const ChannelEntry *nearest_hdz_channel(double mhz, double max_off_mhz = kSameChannelMhz) {
  const ChannelEntry *best = nullptr;
  double best_dist = max_off_mhz;
  for (const auto &c : kHdzRaceband) {
    const double d = std::fabs(c.mhz - mhz);
    if (d < best_dist - 0.01) best_dist = d, best = &c;
  }
  for (const auto &c : kHdzLowband) {
    const double d = std::fabs(c.mhz - mhz);
    if (d < best_dist - 0.01) best_dist = d, best = &c;
  }
  return best;
}

inline std::vector<ChannelEntry> active_channel_list(bool hdz, char band) {
  if (!hdz) {
    const auto &b = find_band(band);
    return {b.channels.begin(), b.channels.end()};
  }
  if (std::toupper(static_cast<unsigned char>(band)) == 'L')
    return {kHdzLowband.begin(), kHdzLowband.end()};
  return {kHdzRaceband.begin(), kHdzRaceband.end()};
}

inline ChannelEntry step_channel(bool hdz, char band, double current_mhz, int delta) {
  auto list = active_channel_list(hdz, band);
  if (list.empty()) return kAnalogBands[0].channels[3];
  int best = 0;
  double best_d = 1e9;
  for (int i = 0; i < static_cast<int>(list.size()); i++) {
    const double d = std::fabs(list[i].mhz - current_mhz);
    if (d < best_d) best_d = d, best = i;
  }
  const int n = static_cast<int>(list.size());
  const int next = ((best + delta) % n + n) % n;
  return list[next];
}

// Spectrum plans: spectrum_system 0=Analog, 1=DJI, 2=HDZero; dji_model 0=V1/V2, 1=O3, 2=O4.
inline ChannelPlan spectrum_plan(int spectrum_system, char band, int dji_model) {
  if (spectrum_system == 1) {
    if (dji_model == 1) {
      return {"DJI O3",
              {{"CH1", 5768.5}, {"CH2", 5804.5}, {"CH3", 5839.5}, {"40M", 5794.5, true}},
              false, false, kMainSpanLo, kMainSpanHi};
    }
    if (dji_model == 2) {
      return {"DJI O4",
              {{"CH1", 5768.5}, {"CH2", 5789.5}, {"CH3", 5814.5}, {"40/60M", 5794.5, true}},
              false, false, kMainSpanLo, kMainSpanHi};
    }
    return {"DJI V1/V2",
            {{"CH1", 5660.0}, {"CH2", 5695.0}, {"CH3", 5735.0}, {"CH4", 5770.0},
             {"CH5", 5805.0}, {"CH6", 5878.0}, {"CH7", 5914.0}, {"CH8", 5839.0},
             {"CH1 50M", 5695.0, true}, {"CH2 50M", 5770.0, true},
             {"CH3 50M", 5878.0, true}, {"CH8 50M", 5839.0, true}},
            false, false, kMainSpanLo, kMainSpanHi};
  }
  if (spectrum_system == 2) {
    const bool low = std::toupper(static_cast<unsigned char>(band)) == 'L';
    ChannelPlan p{low ? "HDZero Lowband" : "HDZero Raceband", {}, false, true,
                  low ? kLowSpanLo : kMainSpanLo, low ? kLowSpanHi : kMainSpanHi};
    auto list = active_channel_list(true, band);
    std::sort(list.begin(), list.end(), [](const ChannelEntry &a, const ChannelEntry &b) { return a.mhz < b.mhz; });
    for (const auto &c : list) p.markers.push_back({c.name, static_cast<double>(c.mhz), false, false, c.band});
    return p;
  }
  const auto &b = find_band(band);
  const auto sp = span_for_band(b.code);
  ChannelPlan p{b.title, {}, true, false, sp.first, sp.second};
  for (const auto &c : b.channels) p.markers.push_back({c.name, static_cast<double>(c.mhz), false, true, c.band});
  std::sort(p.markers.begin(), p.markers.end(), [](const PlanMarker &a, const PlanMarker &b) { return a.mhz < b.mhz; });
  return p;
}

inline std::string channel_label(bool hdz, char band, double mhz) {
  const ChannelEntry *c = hdz ? nearest_hdz_channel(mhz, 3.0) : nearest_channel(mhz, band, 3.0);
  if (c) return c->name;
  char buf[32];
  std::snprintf(buf, sizeof buf, "%.0f", mhz);
  return buf;
}

}  // namespace kp::desktop
