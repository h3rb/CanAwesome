# SPDX-FileCopyrightText: 2026 Entergalactic LC
# SPDX-License-Identifier: GPL-3.0-or-later
add_executable(canawesome-cli main.cpp CallCommand.cpp CaptureCommand.cpp McpCommand.cpp RepairCommand.cpp)
target_link_libraries(canawesome-cli PRIVATE CanAwesome::core CanAwesome::capture CanAwesome::media CanAwesome::recorder)
canawesome_set_warnings(canawesome-cli)
if(WIN32)
    target_compile_definitions(canawesome-cli PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_link_libraries(canawesome-cli PRIVATE d3d11 dxgi dwmapi pdh windowsapp)
endif()
install(TARGETS canawesome-cli RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
canawesome_copy_ffmpeg_dlls(canawesome-cli)

# FFmpeg is linked as shared libraries (LGPL): run and ship its DLLs next to the executable. Only the libraries
# CanAwesome links (the ones THIRD_PARTY_NOTICES.md lists), not avdevice and avfilter.
if(WIN32 AND CANAWESOME_WITH_FFMPEG AND FFMPEG_ROOT)
    file(GLOB _ffmpeg_dlls "${FFMPEG_ROOT}/bin/avcodec-*.dll" "${FFMPEG_ROOT}/bin/avformat-*.dll" "${FFMPEG_ROOT}/bin/avutil-*.dll"
                           "${FFMPEG_ROOT}/bin/swresample-*.dll" "${FFMPEG_ROOT}/bin/swscale-*.dll")
    install(FILES ${_ffmpeg_dlls} DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
if(WIN32)
    target_link_libraries(canawesome-cli PRIVATE shell32 ws2_32) # CommandLineToArgvW: UTF-8 arguments; the network socket
endif()
