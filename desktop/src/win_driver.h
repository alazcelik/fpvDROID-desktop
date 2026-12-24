#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace kp::desktop::win_driver {

struct DeviceDriverInfo {
  uint16_t vid = 0;
  uint16_t pid = 0;
  std::string instance_id;
  std::string service;   // e.g. "WINUSB", "rtwlanu", ""
  std::string inf_name;  // e.g. "oem42.inf"
  bool is_winusb = false;  // service == WINUSB && DeviceInterfaceGUIDs present
  bool managed_by_us = false;
};

bool is_supported_platform();
bool is_supported_vid_pid(uint16_t vid, uint16_t pid);
bool is_elevated();
bool relaunch_elevated(int argc, char **argv);
std::vector<DeviceDriverInfo> list_adapters();
bool has_managed_devices();

// Returns true if adapter is ready on WinUSB (already WinUSB or switched now).
// Sets *switched = true if we actually switched the driver during this call.
bool ensure_winusb_bound(uint16_t vid, uint16_t pid, const std::string &friendly_name,
                         bool *switched, std::string *detail);

// Restores all adapters switched by fpvDROID (current session + crash-recovery file).
// Returns count of devices restored (or -1 on error, with *detail filled).
int restore_all_drivers(std::string *detail = nullptr);

}  // namespace kp::desktop::win_driver
