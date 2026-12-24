# fpvDROID Desktop (Linux & Windows)

Native x64 desktop port of fpvDROID using the exact same RTL8812BU USB Wi-Fi adapters, radio stack (`wifi-sdr` + `devourer` + `libusb`), Analog NTSC/PAL decoder, HDZero decoder (with embedded Betaflight OSD font), and OpenGL renderer (`VideoRenderer`).

## Supported Adapters

| Adapter | USB ID |
| --- | --- |
| TP-Link Archer T4U v3 | `2357:0115` |
| TP-Link Archer T5U Plus | `2357:0116` |
| TP-Link Archer T3U | `2357:012d` |
| TP-Link Archer T3U Plus | `2357:0138` |
| Generic Realtek RTL8812BU | `0bda:b812` |

Plug the adapter directly into a **USB 3.0 port** (avoid hubs). The app automatically switches cold-plugged adapters from USB 2 to USB 3 once per plug-in. If running on a USB 2 link, analog video falls back to black & white and HDZero is disabled.

## Quick Start on CachyOS / Arch Linux

1. Install runtime dependencies:
   ```sh
   sudo pacman -S --needed sdl2-compat libusb ffmpeg
   ```
2. Download and unpack `fpvdroid-linux-x64.tar.gz` from [GitHub Releases](https://github.com/alazcelik/fpvDROID-desktop/releases/latest):
   ```sh
   curl -L -o fpvdroid-linux-x64.tar.gz https://github.com/alazcelik/fpvDROID-desktop/releases/latest/download/fpvdroid-linux-x64.tar.gz
   tar -xzf fpvdroid-linux-x64.tar.gz
   cd fpvdroid-linux-x64
   ```
3. Run the one-time adapter setup (grants udev access and unloads/blacklists `rtw88_8822bu`), then replug your adapter:
   ```sh
   sudo ./linux-setup-adapter.sh
   ```
4. Launch fpvDROID:
   ```sh
   ./fpvdroid
   ```

## One-Time Adapter Setup

### Linux
Keep the kernel `rtw88_8822bu` Wi-Fi driver off the adapter and grant user-level USB access:

```sh
sudo ./scripts/linux-setup-adapter.sh
```
(Or `sudo ./linux-setup-adapter.sh` inside the extracted release tarball.)

Then unplug and replug the adapter. To revert to normal Wi-Fi later, remove `/etc/modprobe.d/fpvdroid-blacklist-rtw88.conf` and reload `rtw88_8822bu`.

### Windows
`fpvdroid.exe` **automatically switches** any supported RTL8812BU adapter to Microsoft's built-in **WinUSB** driver when opened (accept the Administrator prompt once) and **automatically restores** the original Windows Wi-Fi driver when closed:

1. Plug the adapter directly into a **USB 3.0 port** (avoid hubs).
2. Launch `fpvdroid.exe` and accept the UAC prompt once.
3. Adapters that were already permanently bound to WinUSB (e.g. via Zadig) are left untouched on exit.
4. You can toggle this behavior or trigger **Switch to WinUSB** / **Restore Wi-Fi Driver** manually from the **Signal** tab.

Manual fallback (if Auto-WinUSB is disabled): install WinUSB with [Zadig](https://zadig.akeo.ie/) (**Options → List All Devices → WinUSB → Replace Driver**).

## DVR Recording

Install `ffmpeg` and ensure it is on `PATH` to enable MP4 recording (`libx264`). Auto-record starts after 1 second of stable lock and saves after 10 seconds of lost signal. Clips are saved to `Videos/fpvDROID/` by default.

## Keyboard Shortcuts

| Key | Action |
| --- | --- |
| `Esc` / `M` | Toggle Menu |
| `F` / Double-click | Toggle Fullscreen |
| `R` | Start / Stop DVR Recording |
| `S` | Scan All Bands |
| `H` | Toggle Fullscreen Telemetry HUD |
| `G` | Toggle Goggles Mode (side-by-side stereo) |
| `←` / `→` | Previous / Next Channel |
| `1` – `8` | Jump to Channel 1–8 |

## Building from Source

### Linux
```sh
sudo apt-get install -y cmake ninja-build pkg-config binutils-mipsel-linux-gnu xxd \
  libusb-1.0-0-dev libsdl2-dev libgl-dev libgles-dev libegl-dev ffmpeg
./scripts/build-linux.sh
```
Output is staged in `dist/fpvdroid-linux-x64/`.

### Windows (Cross-compiled from Linux)
```sh
sudo apt-get install -y cmake ninja-build pkg-config binutils-mipsel-linux-gnu xxd \
  gcc-mingw-w64-x86-64-posix g++-mingw-w64-x86-64-posix mingw-w64-tools
./scripts/build-windows.sh
```
Output is staged in `dist/fpvdroid-windows-x64/` with static `libstdc++`, `libgcc`, `winpthread`, `libusb`, and `SDL2` (no extra DLLs required).
