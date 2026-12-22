# SPDX-FileCopyrightText: 2026 Entergalactic LC
# SPDX-License-Identifier: GPL-3.0-or-later
# Catch2 via FetchContent until vcpkg arrives with FFmpeg (spike 2). Test-only; never shipped.
include(FetchContent)
FetchContent_Declare(Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG        v3.16.1
    GIT_SHALLOW    TRUE
    SYSTEM
    FIND_PACKAGE_ARGS 3)
FetchContent_MakeAvailable(Catch2)

add_executable(canawesome_tests core/BuildInfoTest.cpp core/CommandBusTest.cpp core/TimelineTest.cpp core/ZoomTest.cpp core/AutoZoomTest.cpp core/CursorTest.cpp core/MouseTrackTest.cpp core/CaptionsTest.cpp core/TranscribeTest.cpp core/JournalTest.cpp core/RpcTest.cpp core/McpTest.cpp capture/FrameStatsTest.cpp capture/AudioLevelsTest.cpp capture/DesktopRegionTest.cpp
    media/AudioSyncTest.cpp media/FramePtsTest.cpp media/FrameSourceTest.cpp media/LimiterTest.cpp media/AudioMixerTest.cpp media/DenoiserTest.cpp media/PaletteTest.cpp media/GifWriterTest.cpp media/SoundEditTest.cpp plugins/PluginTest.cpp recorder/SessionTest.cpp)
target_link_libraries(canawesome_tests PRIVATE CanAwesome::core CanAwesome::capture CanAwesome::media CanAwesome::plugins CanAwesome::transcribe CanAwesome::recorder
    Catch2::Catch2WithMain)
target_compile_definitions(canawesome_tests PRIVATE CANAWESOME_BUILTIN_PLUGINS="${CANAWESOME_BUILTIN_PLUGINS}")
canawesome_set_warnings(canawesome_tests)
target_sources(canawesome_tests PRIVATE core/TransitionsTest.cpp core/PausesTest.cpp core/ModifiersTest.cpp core/ControlsTest.cpp)
# The Linux webcam's pixel conversion and mode choice (internal to the capture library).
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(JPEG REQUIRED)
    target_sources(canawesome_tests PRIVATE capture/CameraConvertTest.cpp)
    target_include_directories(canawesome_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/capture/src/linux)
    target_link_libraries(canawesome_tests PRIVATE JPEG::JPEG)
endif()
# Moving the app's data folder and unpacking plugins: app code that needs only Qt Core (found with the app).
if(TARGET Qt6::Core)
    target_sources(canawesome_tests PRIVATE app/FolderMergeTest.cpp app/PluginPackageTest.cpp app/TeleprompterTextTest.cpp ${PROJECT_SOURCE_DIR}/src/app/PluginPackage.cpp ${PROJECT_SOURCE_DIR}/src/app/TeleprompterText.cpp)
    # Who may use the agent network socket, and its HTTP (needs Qt Network, found with the app).
    target_sources(canawesome_tests PRIVATE app/AgentAccessTest.cpp ${PROJECT_SOURCE_DIR}/src/app/AgentAccess.cpp)
    target_link_libraries(canawesome_tests PRIVATE Qt6::Network)
    target_include_directories(canawesome_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
    target_link_libraries(canawesome_tests PRIVATE Qt6::Core Qt6::CorePrivate)
    # Where mouse actions are drawn over their screen clip (render's layout maths, header-only).
    if(TARGET CanAwesome::render)
        target_sources(canawesome_tests PRIVATE app/MouseActionsTest.cpp)
        target_link_libraries(canawesome_tests PRIVATE CanAwesome::render)
    endif()
endif()
# Before test discovery, which runs the executable: on a fresh Windows build nothing else has put the
# FFmpeg DLLs next to it yet.
canawesome_copy_ffmpeg_dlls(canawesome_tests)

include(Catch)
catch_discover_tests(canawesome_tests)

# Crash safety of recordings: drives the recorder's muxer directly, so it needs FFmpeg.
if(CANAWESOME_WITH_FFMPEG)
    target_sources(canawesome_tests PRIVATE media/RepairTest.cpp media/StillImageTest.cpp media/SoundFileFfmpegTest.cpp)
    target_link_libraries(canawesome_tests PRIVATE CanAwesome::recorder FFmpeg::avcodec FFmpeg::avformat FFmpeg::avutil)
    if(MSVC)
        target_compile_options(canawesome_tests PRIVATE /external:anglebrackets /external:W0)
    endif()
    # The Windows hardware encoder end to end; skips at run time where there is no GPU encoder.
    if(WIN32)
        target_sources(canawesome_tests PRIVATE media/D3D11EncoderTest.cpp media/ReplayTest.cpp)
        target_compile_definitions(canawesome_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
        target_link_libraries(canawesome_tests PRIVATE d3d11 windowsapp)
    endif()
endif()
