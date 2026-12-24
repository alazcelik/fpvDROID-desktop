#!/usr/bin/env bash
# Configures Linux USB permissions and unloads/blacklists rtw88_8822bu for fpvDROID desktop.
# Usage: sudo ./scripts/linux-setup-adapter.sh
set -euo pipefail

if [[ "${EUID:-$(id -u)}" -ne 0 ]]; then
  echo "Please run as root: sudo $0" >&2
  exit 1
fi

RULES_FILE=/etc/udev/rules.d/99-fpvdroid-rtl8812bu.rules
MODPROBE_FILE=/etc/modprobe.d/fpvdroid-blacklist-rtw88.conf

cat >"$RULES_FILE" <<'EOF'
# fpvDROID supported RTL8812BU USB Wi-Fi adapters
SUBSYSTEM=="usb", ATTR{idVendor}=="2357", ATTR{idProduct}=="0115", MODE="0666"
SUBSYSTEM=="usb", ATTR{idVendor}=="2357", ATTR{idProduct}=="0116", MODE="0666"
SUBSYSTEM=="usb", ATTR{idVendor}=="2357", ATTR{idProduct}=="012d", MODE="0666"
SUBSYSTEM=="usb", ATTR{idVendor}=="2357", ATTR{idProduct}=="0138", MODE="0666"
SUBSYSTEM=="usb", ATTR{idVendor}=="0bda", ATTR{idProduct}=="b812", MODE="0666"
EOF

cat >"$MODPROBE_FILE" <<'EOF'
# Keep the kernel Wi-Fi driver off RTL8812BU adapters so fpvDROID can use them as an SDR.
# Remove this file and reboot (or run modprobe rtw88_8822bu) to restore normal Wi-Fi.
blacklist rtw88_8822bu
EOF

if lsmod | grep -q '^rtw88_8822bu '; then
  echo "Unloading rtw88_8822bu..."
  modprobe -r rtw88_8822bu || true
fi

udevadm control --reload-rules
udevadm trigger --subsystem-match=usb

echo "Done!"
echo "  udev rule: $RULES_FILE"
echo "  modprobe:  $MODPROBE_FILE"
echo "Unplug and replug your RTL8812BU adapter, then launch fpvdroid."
