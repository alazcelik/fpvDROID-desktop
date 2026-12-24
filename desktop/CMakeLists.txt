cmake_minimum_required(VERSION 3.22)
project(fpvdroid_desktop C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(FPVDROID_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)
option(FPVDROID_BUILD_SIM "Build fpvdroid_sim GUI linked with sim_receiver.cpp" ON)
option(FPVDROID_STATIC_WIN "Statically link runtime and dependencies on Windows MinGW" ON)

# ---- Patches + wifi-sdr + devourer + libusb ----
if(WIN32)
  include(${FPVDROID_ROOT}/native/cmake/libusb_windows.cmake)
endif()
if(DEFINED ENV{FPVDROID_MIPS_PREFIX})
  set(MIPS_AS "$ENV{FPVDROID_MIPS_PREFIX}as" CACHE FILEPATH "")
  set(MIPS_LD "$ENV{FPVDROID_MIPS_PREFIX}ld" CACHE FILEPATH "")
  set(MIPS_OBJCOPY "$ENV{FPVDROID_MIPS_PREFIX}objcopy" CACHE FILEPATH "")
endif()
include(${FPVDROID_ROOT}/native/cmake/patches.cmake)
add_subdirectory(${FPVDROID_ROOT}/native/dsp dsp)
add_subdirectory(${FPVDROID_ROOT}/third_party/wifi-sdr wifi-sdr EXCLUDE_FROM_ALL)
if(WIN32)
  target_link_libraries(devourer PUBLIC usb-1.0-static)
endif()

# ---- fpvdroid_radio ----
include(${FPVDROID_ROOT}/native/radio/sources.cmake)
add_library(fpvdroid_radio STATIC ${FPVDROID_RADIO_SOURCES})
target_include_directories(fpvdroid_radio PUBLIC ${FPVDROID_ROOT}/native/radio)
target_link_libraries(fpvdroid_radio PUBLIC fpvdroid_dsp hdz_dsp wsdrcore)
target_compile_options(fpvdroid_radio PRIVATE -O2 -Wall -Wextra)

# ---- Embedded HDZero OSD font header (BTFL_000.bmp -> btfl_000_bmp.h) ----
find_program(XXD xxd REQUIRED)
set(GEN_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${GEN_DIR})
add_custom_command(
  OUTPUT ${GEN_DIR}/btfl_000_bmp.h
  COMMAND ${CMAKE_COMMAND} -E chdir ${FPVDROID_ROOT}/android/app/src/main/assets/osd
          ${XXD} -i BTFL_000.bmp ${GEN_DIR}/btfl_000_bmp.h
  DEPENDS ${FPVDROID_ROOT}/android/app/src/main/assets/osd/BTFL_000.bmp
  COMMENT "Embedding BTFL_000.bmp HDZero OSD font")
add_custom_target(fpvdroid_osd_asset DEPENDS ${GEN_DIR}/btfl_000_bmp.h)

# ---- SDL2 ----
set(SDL2_SRC_DIR "" CACHE PATH "Optional path to SDL2 source tree for static cross-compile")
if(SDL2_SRC_DIR)
  set(SDL_SHARED OFF CACHE BOOL "" FORCE)
  set(SDL_STATIC ON CACHE BOOL "" FORCE)
  set(SDL_TEST OFF CACHE BOOL "" FORCE)
  set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
  set(SDL_AUDIO OFF CACHE BOOL "" FORCE)
  set(SDL_JOYSTICK OFF CACHE BOOL "" FORCE)
  set(SDL_HAPTIC OFF CACHE BOOL "" FORCE)
  set(SDL_SENSOR OFF CACHE BOOL "" FORCE)
  set(SDL_POWER OFF CACHE BOOL "" FORCE)
  add_subdirectory(${SDL2_SRC_DIR} sdl2 EXCLUDE_FROM_ALL)
  set(FPV_SDL2_TARGET SDL2::SDL2-static)
else()
  find_package(SDL2 REQUIRED)
  if(TARGET SDL2::SDL2)
    set(FPV_SDL2_TARGET SDL2::SDL2)
  else()
    set(FPV_SDL2_TARGET ${SDL2_LIBRARIES})
  endif()
endif()

# ---- Desktop OpenGL 3.3 Core renderer ----
add_library(fpvdroid_render_desktop STATIC
  ${CMAKE_CURRENT_SOURCE_DIR}/src/desktop_gl.cpp
  ${FPVDROID_ROOT}/native/render/video_renderer.cpp
  ${FPVDROID_ROOT}/native/render/no_signal.cpp
  ${FPVDROID_ROOT}/native/render/latency.cpp)
target_compile_definitions(fpvdroid_render_desktop PUBLIC FPVDROID_DESKTOP_GL=1)
target_include_directories(fpvdroid_render_desktop PUBLIC
  ${FPVDROID_ROOT}/native/render
  ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(fpvdroid_render_desktop PUBLIC fpvdroid_dsp ${FPV_SDL2_TARGET})
target_compile_options(fpvdroid_render_desktop PRIVATE -O2 -Wall -Wextra)

# ---- Dear ImGui ----
set(IMGUI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui)
add_library(imgui STATIC
  ${IMGUI_DIR}/imgui.cpp
  ${IMGUI_DIR}/imgui_draw.cpp
  ${IMGUI_DIR}/imgui_tables.cpp
  ${IMGUI_DIR}/imgui_widgets.cpp
  ${IMGUI_DIR}/backends/imgui_impl_sdl2.cpp
  ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp)
target_include_directories(imgui PUBLIC ${IMGUI_DIR} ${IMGUI_DIR}/backends)
target_link_libraries(imgui PUBLIC ${FPV_SDL2_TARGET})
if(WIN32)
  target_link_libraries(imgui PUBLIC opengl32)
else()
  find_package(OpenGL REQUIRED)
  target_link_libraries(imgui PUBLIC OpenGL::GL)
endif()

find_package(Threads REQUIRED)

# ---- Common GUI sources ----
set(FPV_GUI_SOURCES
  src/main.cpp
  src/app_ui.cpp
  src/usb_link.cpp
  src/win_driver.cpp
  src/frame_bridge.cpp
  src/dvr.cpp
  src/osd_font.cpp
  src/settings.cpp)

if(WIN32)
  list(APPEND FPV_GUI_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/cmake/fpvdroid.rc)
endif()

function(configure_fpv_gui target)
  add_dependencies(${target} fpvdroid_osd_asset)
  target_include_directories(${target} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party
    ${FPVDROID_ROOT}/native/radio
    ${FPVDROID_ROOT}/native/render
    ${FPVDROID_ROOT}/native/dsp
    ${FPVDROID_ROOT}/third_party/wifi-sdr/src
    ${GEN_DIR})
  target_compile_options(${target} PRIVATE -O2 -Wall -Wextra)
  if(WIN32)
    set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/cmake/fpvdroid.rc PROPERTIES
      OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/cmake/fpvdroid.manifest)
    target_link_libraries(${target} PRIVATE
      opengl32 shell32 ws2_32 advapi32 ole32 setupapi newdev cfgmgr32 crypt32 wintrust)
    if(FPVDROID_STATIC_WIN AND MINGW)
      target_link_options(${target} PRIVATE -static -mwindows)
    elseif(MINGW)
      target_link_options(${target} PRIVATE -mwindows)
    endif()
  endif()
endfunction()

add_executable(fpvdroid ${FPV_GUI_SOURCES})
target_link_libraries(fpvdroid PRIVATE fpvdroid_radio fpvdroid_render_desktop imgui Threads::Threads)
configure_fpv_gui(fpvdroid)

if(FPVDROID_BUILD_SIM)
  add_executable(fpvdroid_sim ${FPV_GUI_SOURCES} ${FPVDROID_RADIO_SOURCES} ${FPVDROID_ROOT}/native/tools/sim_receiver.cpp)
  target_compile_definitions(fpvdroid_sim PRIVATE FPVDROID_DESKTOP_SIM=1)
  target_link_libraries(fpvdroid_sim PRIVATE fpvdroid_dsp hdz_dsp wsdrcore fpvdroid_render_desktop imgui Threads::Threads)
  configure_fpv_gui(fpvdroid_sim)
endif()

# ---- CLI tools (built alongside GUI for convenience) ----
add_executable(kp_live ${FPVDROID_ROOT}/native/tools/kp_live.cpp)
target_link_libraries(kp_live PRIVATE fpvdroid_radio Threads::Threads)
if(WIN32 AND FPVDROID_STATIC_WIN AND MINGW)
  target_link_options(kp_live PRIVATE -static)
endif()

add_executable(kp_replay ${FPVDROID_ROOT}/native/tools/kp_replay.cpp)
target_include_directories(kp_replay PRIVATE ${FPVDROID_ROOT}/native/radio ${FPVDROID_ROOT}/third_party/wifi-sdr/src)
target_link_libraries(kp_replay PRIVATE fpvdroid_dsp)
if(WIN32 AND FPVDROID_STATIC_WIN AND MINGW)
  target_link_options(kp_replay PRIVATE -static)
endif()

add_executable(hdz_replay ${FPVDROID_ROOT}/native/tools/hdz_replay.cpp)
target_include_directories(hdz_replay PRIVATE ${FPVDROID_ROOT}/native/radio ${FPVDROID_ROOT}/native/dsp ${FPVDROID_ROOT}/third_party/wifi-sdr/src)
target_link_libraries(hdz_replay PRIVATE hdz_dsp)
if(WIN32 AND FPVDROID_STATIC_WIN AND MINGW)
  target_link_options(hdz_replay PRIVATE -static)
endif()

add_executable(kp_gen ${FPVDROID_ROOT}/native/tools/kp_gen.cpp)
target_include_directories(kp_gen PRIVATE ${FPVDROID_ROOT}/native/dsp ${FPVDROID_ROOT}/native/radio ${FPVDROID_ROOT}/third_party/wifi-sdr/src)
target_link_libraries(kp_gen PRIVATE fpvdroid_dsp hdz_dsp)
if(WIN32 AND FPVDROID_STATIC_WIN AND MINGW)
  target_link_options(kp_gen PRIVATE -static)
endif()
