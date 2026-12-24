#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <imgui.h>
#include <backends/imgui_impl_opengl3.h>
#include <backends/imgui_impl_sdl2.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "app_ui.h"
#include "channels.h"
#include "desktop_gl.h"
#include "dvr.h"
#include "frame_bridge.h"
#include "log.h"
#include "osd_font.h"
#include "settings.h"
#include "test_card.h"
#include "usb_link.h"
#include "video_renderer.h"
#include "win_driver.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

using namespace kp::desktop;

namespace {
LogBuffer *g_logs = nullptr;

#ifdef _WIN32
std::atomic<bool> g_restore_on_ctrl{false};

BOOL WINAPI win_console_ctrl_handler(DWORD ctrl_type) {
  if (ctrl_type == CTRL_C_EVENT || ctrl_type == CTRL_BREAK_EVENT || ctrl_type == CTRL_CLOSE_EVENT ||
      ctrl_type == CTRL_LOGOFF_EVENT || ctrl_type == CTRL_SHUTDOWN_EVENT) {
    if (g_restore_on_ctrl.load(std::memory_order_relaxed) && win_driver::has_managed_devices()) {
      win_driver::restore_all_drivers();
    }
  }
  return FALSE;
}
#endif

void log_sink(kp::LogLevel lvl, const char *msg) {
  if (g_logs) g_logs->add(static_cast<int>(lvl), msg);
  static const char *tag[] = {"D", "I", "W", "E"};
  std::fprintf(stderr, "[fpvdroid %s] %s\n", tag[static_cast<int>(lvl)], msg);
}

bool write_ppm(const std::string &path, int w, int h, const std::vector<uint8_t> &rgb) {
  if (w <= 0 || h <= 0 || rgb.size() < static_cast<size_t>(w) * h * 3) return false;
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out) return false;
  out << "P6\n" << w << " " << h << "\n255\n";
  out.write(reinterpret_cast<const char *>(rgb.data()), static_cast<std::streamsize>(static_cast<size_t>(w) * h * 3));
  return out.good();
}

void print_help() {
  std::printf(
      "fpvDROID Desktop (Linux & Windows) - RTL8812BU Analog & HDZero FPV Receiver\n"
      "Usage: fpvdroid [options]\n"
      "  --fullscreen              Start in fullscreen watch mode\n"
      "  --channel NAME            Start on channel (e.g. R4, F2, E1, L1)\n"
      "  --hdz                     Start in HDZero mode\n"
      "  --test-card               Enable built-in test card generator\n"
      "  --record-test SECONDS OUT Record test-card video to OUT (.mp4) and exit\n"
      "  --smoke-test FRAMES OUT   Render N frames, save screenshot to OUT (.ppm), and exit\n"
      "  --tab NAME                Initial tab: channel|spectrum|view|picture|signal|dvr\n"
      "  --no-elevate              Do not prompt for UAC elevation on Windows startup\n"
      "  -v                        Enable debug logging\n"
      "  -h, --help                Show this help\n");
}
}  // namespace

int main(int argc, char **argv) {
#ifdef _WIN32
  if (AttachConsole(ATTACH_PARENT_PROCESS)) {
    FILE *fp = nullptr;
    freopen_s(&fp, "CONOUT$", "w", stdout);
    freopen_s(&fp, "CONOUT$", "w", stderr);
  }
#endif
  SDL_SetMainReady();

  bool start_fs = false;
  bool start_test_card = false;
  bool verbose = false;
  bool no_elevate = false;
  int smoke_frames = 0;
  std::string smoke_out;
  double record_test_s = 0.0;
  std::string record_test_dir;
  std::string cli_channel;
  bool cli_hdz = false;
  bool cli_hdz_set = false;
  int start_tab = -1;

  for (int i = 1; i < argc; i++) {
    const std::string arg = argv[i];
    if (arg == "-h" || arg == "--help") {
      print_help();
      return 0;
    } else if (arg == "--fullscreen") {
      start_fs = true;
    } else if (arg == "--test-card") {
      start_test_card = true;
    } else if (arg == "--no-elevate") {
      no_elevate = true;
    } else if (arg == "--hdz") {
      cli_hdz = true;
      cli_hdz_set = true;
    } else if (arg == "--channel" && i + 1 < argc) {
      cli_channel = argv[++i];
    } else if (arg == "--tab" && i + 1 < argc) {
      const std::string t = argv[++i];
      if (t == "channel") start_tab = 0;
      else if (t == "spectrum") start_tab = 1;
      else if (t == "view") start_tab = 2;
      else if (t == "picture") start_tab = 3;
      else if (t == "signal") start_tab = 4;
      else if (t == "dvr") start_tab = 5;
    } else if (arg == "--smoke-test" && i + 2 < argc) {
      smoke_frames = std::max(1, std::atoi(argv[++i]));
      smoke_out = argv[++i];
    } else if (arg == "--record-test" && i + 2 < argc) {
      record_test_s = std::atof(argv[++i]);
      record_test_dir = argv[++i];
    } else if (arg == "-v") {
      verbose = true;
    }
  }

  LogBuffer logs;
  g_logs = &logs;
  kp::set_log_sink(log_sink);
  kp::set_log_debug(verbose);

  DesktopSettings settings = settings_load();
  if (cli_hdz_set) settings.hdz = cli_hdz;
  if (!cli_channel.empty()) {
    if (const auto *ch = find_channel_by_name(cli_channel)) {
      settings.channel_mhz = ch->mhz;
      settings.band = ch->band;
    } else {
      const double mhz = std::atof(cli_channel.c_str());
      if (mhz >= 5000 && mhz <= 6100) settings.channel_mhz = mhz;
    }
  }

#ifdef FPVDROID_DESKTOP_SIM
  const bool sim_mode = (std::getenv("KP_SIM_FILE") != nullptr && *std::getenv("KP_SIM_FILE") != '\0');
#else
  const bool sim_mode = false;
#endif

#ifdef _WIN32
  if (settings.auto_winusb && !no_elevate && !sim_mode && !start_test_card && smoke_frames == 0 &&
      record_test_s == 0.0 && !win_driver::is_elevated()) {
    KP_LOGI("win_driver: requesting Administrator elevation for automatic WinUSB switching...");
    if (win_driver::relaunch_elevated(argc, argv)) {
      return 0;
    }
    KP_LOGW("win_driver: elevation declined or failed; continuing without auto-WinUSB.");
  }
  g_restore_on_ctrl.store(settings.auto_winusb, std::memory_order_relaxed);
  SetConsoleCtrlHandler(win_console_ctrl_handler, TRUE);
#endif
  (void)no_elevate;

  // Headless test-card DVR verification shortcut
  if (record_test_s > 0.0) {
    settings.dvr_dir = record_test_dir.empty() ? default_dvr_dir() : record_test_dir;
    DvrRecorder dvr;
    std::string err;
    if (!dvr.start(720, 484, 30, "TEST", settings, &err)) {
      std::fprintf(stderr, "record-test start failed: %s\n", err.c_str());
      return 1;
    }
    std::vector<uint8_t> px;
    const int n = std::max(15, static_cast<int>(record_test_s * 30));
    for (int i = 0; i < n; i++) {
      kp::test_card(px, 720, 484, i);
      dvr.push_rgbx(px.data(), 720, 484, nullptr, false);
    }
    dvr.stop();
    const std::string saved = dvr.last_saved();
    if (saved.empty()) {
      std::fprintf(stderr, "record-test failed: %s\n", dvr.last_error().c_str());
      return 1;
    }
    std::printf("%s\n", saved.c_str());
    return 0;
  }

  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) {
    std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
    return 1;
  }

  SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, 0);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);

  uint32_t win_flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI;
  if (start_fs) win_flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
  SDL_Window *window = SDL_CreateWindow(
      sim_mode ? "fpvDROID Desktop (Simulator)" : "fpvDROID Desktop",
      SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, settings.win_w, settings.win_h, win_flags);
  if (!window) {
    std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
    SDL_Quit();
    return 1;
  }

  SDL_GLContext gl_ctx = SDL_GL_CreateContext(window);
  if (!gl_ctx) {
    std::fprintf(stderr, "SDL_GL_CreateContext failed: %s\n", SDL_GetError());
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 1;
  }
  SDL_GL_MakeCurrent(window, gl_ctx);
  SDL_GL_SetSwapInterval(settings.vsync ? 1 : 0);

  if (!kp::desktop_gl::load()) {
    std::fprintf(stderr, "Failed to load OpenGL 3.3 Core functions.\n");
    SDL_GL_DeleteContext(gl_ctx);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 1;
  }
  KP_LOGI("gl: %s | %s", kp::desktop_gl::version_string(), kp::desktop_gl::renderer_string());

  kp::VideoRenderer renderer;
  if (!renderer.init()) {
    std::fprintf(stderr, "VideoRenderer::init failed.\n");
    SDL_GL_DeleteContext(gl_ctx);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 1;
  }

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO &io = ImGui::GetIO();
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  io.IniFilename = nullptr;

  ImGui_ImplSDL2_InitForOpenGL(window, gl_ctx);
  ImGui_ImplOpenGL3_Init("#version 330 core");

  FrameBridge bridge;
  DvrRecorder dvr;
  std::atomic<bool> record_osd{settings.record_osd};
  DesktopUsbLink *link_ptr = nullptr;

  DesktopUsbLink link(
      [&](const kp::Frame &f) { bridge.push_frame(f); },
      [&](const kp::Frame &f, kp::PictureBuffer &buf) {
        dvr.keep_frame(f, buf, record_osd.load(std::memory_order_relaxed));
      },
      sim_mode,
      [&]() {
        if (!link_ptr) return;
        std::vector<uint32_t> font_px;
        int fw = 0, fh = 0;
        if (load_embedded_osd_font(font_px, fw, fh)) {
          if (link_ptr->load_osd_font(font_px.data(), fw, fh)) {
            KP_LOGI("osd: loaded embedded BTFL_000.bmp (%dx%d)", fw, fh);
          }
        }
        link_ptr->apply_settings(settings, false);
        link_ptr->tune(settings.channel_mhz, settings.hdz);
      },
      [&](int ms) { bridge.hold(ms); });
  link_ptr = &link;

  AppUi ui(settings, link, bridge, dvr, logs);
  ui.apply_theme();
  ui.set_test_card(start_test_card);
  if (start_fs) ui.set_menu_open(false);
  if (start_tab >= 0) ui.set_tab(start_tab);

  // Skip hardware probing during pure --test-card --smoke-test runs so nothing touches USB unexpectedly.
  link.set_auto_winusb(settings.auto_winusb);
  if (!(smoke_frames > 0 && start_test_card && !sim_mode)) {
    link.start();
  }

  bool is_fullscreen = start_fs;
  bool running = true;
  bool restart_as_admin = false;
  int frame_count = 0;
  int test_card_tick = 0;
  bool last_vsync = settings.vsync;
  auto last_card_t = std::chrono::steady_clock::now();

  while (running) {
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
      ImGui_ImplSDL2_ProcessEvent(&ev);
      if (ev.type == SDL_QUIT) {
        running = false;
      } else if (ev.type == SDL_MOUSEMOTION || ev.type == SDL_MOUSEBUTTONDOWN) {
        ui.notify_mouse_activity();
        if (ev.type == SDL_MOUSEBUTTONDOWN && ev.button.button == SDL_BUTTON_LEFT && ev.button.clicks == 2 &&
            !io.WantCaptureMouse) {
          is_fullscreen = !is_fullscreen;
          SDL_SetWindowFullscreen(window, is_fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
        }
      } else if (ev.type == SDL_KEYDOWN && !ev.key.repeat && !io.WantTextInput) {
        const SDL_Keycode sym = ev.key.keysym.sym;
        if (sym == SDLK_ESCAPE || sym == SDLK_m) ui.handle_shortcut(0);
        else if (sym == SDLK_f) {
          is_fullscreen = !is_fullscreen;
          SDL_SetWindowFullscreen(window, is_fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
        } else if (sym == SDLK_r) ui.handle_shortcut(1);
        else if (sym == SDLK_s) ui.handle_shortcut(2);
        else if (sym == SDLK_h) ui.handle_shortcut(3);
        else if (sym == SDLK_g) ui.handle_shortcut(4);
        else if (sym == SDLK_LEFT) ui.handle_shortcut(5);
        else if (sym == SDLK_RIGHT) ui.handle_shortcut(6);
        else if (sym >= SDLK_1 && sym <= SDLK_8) ui.handle_shortcut(11 + (sym - SDLK_1));
      }
    }

    if (ui.test_card()) {
      auto now = std::chrono::steady_clock::now();
      if (frame_count == 0 || std::chrono::duration<double>(now - last_card_t).count() >= (1.0 / 30.0)) {
        last_card_t = now;
        bridge.push_test_card(720, 484, ++test_card_tick);
        if (dvr.is_recording()) {
          std::vector<uint8_t> tmp;
          kp::test_card(tmp, 720, 484, test_card_tick);
          dvr.push_rgbx(tmp.data(), 720, 484, nullptr, false);
        }
      }
    }

    link.tick(settings);

    int win_w = 0, win_h = 0, draw_w = 0, draw_h = 0;
    SDL_GetWindowSize(window, &win_w, &win_h);
    SDL_GL_GetDrawableSize(window, &draw_w, &draw_h);
    if (draw_w <= 0 || draw_h <= 0) {
      SDL_Delay(16);
      continue;
    }

    SDL_DisplayMode dm{};
    float refresh_hz = 60.0f;
    if (SDL_GetCurrentDisplayMode(SDL_GetWindowDisplayIndex(window), &dm) == 0 && dm.refresh_rate > 0)
      refresh_hz = static_cast<float>(dm.refresh_rate);

    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplSDL2_NewFrame();
    ImGui::NewFrame();

    const UiFrameResult res = ui.render(win_w, win_h, is_fullscreen);
    if (res.request_quit) running = false;
    if (res.request_restart_as_admin) {
      restart_as_admin = true;
      running = false;
    }
    if (res.request_fullscreen_toggle) {
      is_fullscreen = !is_fullscreen;
      SDL_SetWindowFullscreen(window, is_fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
    }
    if (res.settings_dirty) {
      record_osd.store(settings.record_osd, std::memory_order_relaxed);
      link.set_auto_winusb(settings.auto_winusb);
#ifdef _WIN32
      g_restore_on_ctrl.store(settings.auto_winusb, std::memory_order_relaxed);
#endif
      link.apply_settings(settings, true);
      if (settings.vsync != last_vsync) {
        SDL_GL_SetSwapInterval(settings.vsync ? 1 : 0);
        last_vsync = settings.vsync;
      }
      settings_save(settings);
    }

    ImGui::Render();

    // Map logical preview rect to drawable pixels (for HiDPI displays)
    const float sx = win_w > 0 ? static_cast<float>(draw_w) / win_w : 1.0f;
    const float sy = win_h > 0 ? static_cast<float>(draw_h) / win_h : 1.0f;
    kp::Preview scaled_preview = res.preview;
    scaled_preview.box.x *= sx;
    scaled_preview.box.y *= sy;
    scaled_preview.box.w *= sx;
    scaled_preview.box.h *= sy;
    scaled_preview.radius *= sx;

    bridge.sync_and_draw(renderer, draw_w, draw_h, settings.view_opts(), scaled_preview, res.inset, res.card_label,
                         refresh_hz);

    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

    frame_count++;
    if (smoke_frames > 0 && frame_count >= smoke_frames) {
      std::vector<uint8_t> rgb;
      kp::desktop_gl::read_framebuffer_rgb(draw_w, draw_h, rgb);
      if (!write_ppm(smoke_out, draw_w, draw_h, rgb)) {
        std::fprintf(stderr, "smoke-test: failed to write %s\n", smoke_out.c_str());
        running = false;
        SDL_GL_SwapWindow(window);
        break;
      }
      KP_LOGI("smoke-test: wrote %s (%dx%d, frame %d)", smoke_out.c_str(), draw_w, draw_h, frame_count);
      SDL_GL_SwapWindow(window);
      break;
    }

    SDL_GL_SwapWindow(window);
    if (!settings.vsync) SDL_Delay(1);
  }

  if (!is_fullscreen) {
    SDL_GetWindowSize(window, &settings.win_w, &settings.win_h);
    settings_save(settings);
  }

  dvr.stop();
  link.shutdown();
#ifdef _WIN32
  if (restart_as_admin) {
    g_restore_on_ctrl.store(false, std::memory_order_relaxed);
    if (!win_driver::relaunch_elevated(argc, argv)) {
      KP_LOGW("win_driver: restart as Admin was cancelled or failed.");
    }
  } else if (settings.auto_winusb && win_driver::has_managed_devices()) {
    std::string detail;
    const int restored = win_driver::restore_all_drivers(&detail);
    KP_LOGI("win_driver: exit restore finished (restored=%d, %s)", restored, detail.c_str());
  }
#endif
  (void)restart_as_admin;

  ImGui_ImplOpenGL3_Shutdown();
  ImGui_ImplSDL2_Shutdown();
  ImGui::DestroyContext();
  renderer.destroy(true);
  SDL_GL_DeleteContext(gl_ctx);
  SDL_DestroyWindow(window);
  SDL_Quit();
  g_logs = nullptr;
  return 0;
}
