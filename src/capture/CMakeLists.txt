# SPDX-FileCopyrightText: 2026 Entergalactic LC
# SPDX-License-Identifier: GPL-3.0-or-later
# capture: screen, window and input capture behind a platform-neutral interface. Qt-free.
add_library(canawesome_capture STATIC src/FrameStats.cpp src/AudioLevels.cpp)
add_library(CanAwesome::capture ALIAS canawesome_capture)

target_include_directories(canawesome_capture PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_features(canawesome_capture PUBLIC cxx_std_20)
canawesome_set_warnings(canawesome_capture)

if(WIN32)
    target_sources(canawesome_capture PRIVATE src/win/WgcCapture.cpp src/win/RawInputRecorder.cpp src/win/WasapiCapture.cpp
        src/win/MfCamera.cpp)
    # C++/WinRT ships with the Windows SDK (10.0.26100+ for MinUpdateInterval).
    target_compile_definitions(canawesome_capture PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_link_libraries(canawesome_capture PRIVATE d3d11 dxgi dwmapi dxva2 windowsapp ole32 avrt mfplat mf mfreadwrite mfuuid)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # Portal and GNOME ScreenCast over D-Bus (GIO), frames and audio from PipeWire, outputs from Wayland.
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(CANAWESOME_LINUX_CAPTURE REQUIRED IMPORTED_TARGET
        libpipewire-0.3 gio-2.0 gio-unix-2.0 wayland-client)
    # Webcams through V4L2; MJPG frames decode with libjpeg-turbo (its BGRX output).
    find_package(JPEG REQUIRED)
    target_sources(canawesome_capture PRIVATE src/linux/ScreenCastSession.cpp src/linux/PipeWireCapture.cpp
        src/linux/PipeWireAudio.cpp src/linux/WaylandOutputs.cpp src/linux/V4l2Camera.cpp src/linux/CameraConvert.cpp)
    target_link_libraries(canawesome_capture PRIVATE PkgConfig::CANAWESOME_LINUX_CAPTURE JPEG::JPEG)
    # PipeWire's SPA headers build pods with C compound literals and narrow freely: their style, not ours.
    set_source_files_properties(src/linux/PipeWireCapture.cpp src/linux/PipeWireAudio.cpp PROPERTIES
        COMPILE_OPTIONS "-Wno-pedantic;-Wno-conversion;-Wno-sign-conversion;-Wno-missing-field-initializers")
else()
    target_sources(canawesome_capture PRIVATE src/Unsupported.cpp src/NoCamera.cpp)
endif()
