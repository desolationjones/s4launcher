cmake_minimum_required(VERSION 3.20)
project(launcher CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64")
  add_compile_options(-mcpu=cortex-a72)
endif()
add_compile_options(-Wall -Wextra)

file(STRINGS VERSION LAUNCHER_VERSION LIMIT_COUNT 1)

find_package(PkgConfig REQUIRED)
pkg_check_modules(DRM REQUIRED IMPORTED_TARGET libdrm)
pkg_check_modules(FREETYPE REQUIRED IMPORTED_TARGET freetype2)

# s4ui: display, canvas + text, front panel, USB keyboard and shared widgets for the Launcher and its apps
add_library(s4ui STATIC lib/Display.cpp lib/Canvas.cpp lib/Panel.cpp lib/Keyboard.cpp lib/Ui.cpp)
target_include_directories(s4ui PUBLIC lib)
target_link_libraries(s4ui PUBLIC PkgConfig::DRM PkgConfig::FREETYPE pthread)

add_executable(launcher src/Launcher.cpp src/Packages.cpp)
target_compile_definitions(launcher PRIVATE LAUNCHER_VERSION="${LAUNCHER_VERSION}")
target_link_libraries(launcher PRIVATE s4ui)

add_executable(wifi-setup apps/wifi-setup/src/main.cpp)
target_link_libraries(wifi-setup PRIVATE s4ui)

add_executable(terminal apps/terminal/src/main.cpp apps/terminal/src/Vt.cpp)
target_link_libraries(terminal PRIVATE s4ui util)

# Audio Routing: UI + routing service (JACK client)
pkg_check_modules(JACK REQUIRED IMPORTED_TARGET jack)
add_executable(audio-routing apps/audio-routing/src/main.cpp apps/audio-routing/src/Routing.cpp)
target_link_libraries(audio-routing PRIVATE s4ui PkgConfig::JACK)
add_executable(audio-routing-service apps/audio-routing/src/service.cpp apps/audio-routing/src/Routing.cpp apps/audio-routing/src/Bridge.cpp)
target_link_libraries(audio-routing-service PRIVATE PkgConfig::JACK pthread)

# Overlays and the panel mirror: the s4-overlay tool, and the hook that brings them to the S-4 app (LD_PRELOAD)
add_executable(s4-overlay src/Overlay.cpp src/Packages.cpp)
target_compile_definitions(s4-overlay PRIVATE LAUNCHER_VERSION="${LAUNCHER_VERSION}")
target_link_libraries(s4-overlay PRIVATE s4ui)
add_library(s4hook SHARED src/Hook.cpp)
target_include_directories(s4hook PRIVATE lib)
target_link_libraries(s4hook PRIVATE PkgConfig::DRM dl pthread)
set_target_properties(s4hook PROPERTIES PREFIX "lib" OUTPUT_NAME "s4hook")

# Hotkeys: the chord service and its settings screen
add_executable(hotkeysd apps/hotkeys/src/hotkeysd.cpp apps/hotkeys/src/Hotkeys.cpp src/Packages.cpp)
target_include_directories(hotkeysd PRIVATE lib src apps/hotkeys/src)
target_compile_definitions(hotkeysd PRIVATE LAUNCHER_VERSION="${LAUNCHER_VERSION}")
target_link_libraries(hotkeysd PRIVATE PkgConfig::DRM pthread)
add_executable(hotkeys apps/hotkeys/src/main.cpp apps/hotkeys/src/Hotkeys.cpp src/Packages.cpp)
target_include_directories(hotkeys PRIVATE src apps/hotkeys/src)
target_compile_definitions(hotkeys PRIVATE LAUNCHER_VERSION="${LAUNCHER_VERSION}")
target_link_libraries(hotkeys PRIVATE s4ui)

# MIDI Routing: BLE MIDI daemon
pkg_check_modules(ALSA REQUIRED IMPORTED_TARGET alsa)
add_executable(ble-midid apps/midi-routing/src/ble-midid.cpp)
target_link_libraries(ble-midid PRIVATE PkgConfig::ALSA)
add_library(s4midi SHARED apps/midi-routing/src/Splice.cpp)
target_link_libraries(s4midi PRIVATE dl pthread)
set_target_properties(s4midi PROPERTIES PREFIX "lib" OUTPUT_NAME "s4midi")
add_executable(midi-routing apps/midi-routing/src/main.cpp)
target_link_libraries(midi-routing PRIVATE s4ui)

# SonoBus: the viewer for SonoBus's X screen (built in the sonobus-build image, which has the X11 headers; see
# launcher/apps/sonobus/build.sh). Finds its X libraries in the app's lib folder.
pkg_check_modules(XTST IMPORTED_TARGET x11 xtst)
if(XTST_FOUND)
  add_executable(sonobus-view apps/sonobus/src/view.cpp apps/sonobus/src/XLink.cpp)
  target_link_libraries(sonobus-view PRIVATE s4ui PkgConfig::XTST)
  # DT_RPATH (not RUNPATH): the X libraries find their own dependencies (libxcb ...) there too
  set_target_properties(sonobus-view PROPERTIES BUILD_RPATH "$ORIGIN/lib")
  target_link_options(sonobus-view PRIVATE -Wl,--disable-new-dtags)
endif()
