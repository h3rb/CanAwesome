# SPDX-FileCopyrightText: 2026 Entergalactic LC
# SPDX-License-Identifier: GPL-3.0-or-later
# media: encoders, muxing and decoding (FFmpeg, LGPL shared build). Qt-free.
add_library(canawesome_media STATIC src/AudioSync.cpp src/AudioMixer.cpp src/Denoiser.cpp src/FileAudioOutput.cpp src/FrameSource.cpp src/Palette.cpp src/GifWriter.cpp
    src/SoundBuffer.cpp src/SoundDocument.cpp src/SoundFx.cpp src/BeatDetect.cpp src/SoundFileWav.cpp)
add_library(CanAwesome::media ALIAS canawesome_media)

target_include_directories(canawesome_media PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(canawesome_media PUBLIC CanAwesome::capture)
canawesome_set_warnings(canawesome_media)

# Sound playback for the preview.
if(WIN32)
    target_sources(canawesome_media PRIVATE src/win/WasapiOutput.cpp)
    target_compile_definitions(canawesome_media PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_link_libraries(canawesome_media PRIVATE ole32 avrt windowsapp)
else()
    target_sources(canawesome_media PRIVATE src/NoAudioOutput.cpp)
endif()

if(WIN32 AND CANAWESOME_WITH_FFMPEG)
    target_sources(canawesome_media PRIVATE src/win/D3D11FfmpegEncoder.cpp src/ffmpeg/Muxer.cpp src/ffmpeg/FitScaler.cpp src/ffmpeg/AudioTrack.cpp
        src/ffmpeg/Recording.cpp src/ffmpeg/Repair.cpp src/ffmpeg/VideoDecoder.cpp src/ffmpeg/AudioReader.cpp src/ffmpeg/AnimationWriter.cpp src/ffmpeg/SoundFile.cpp)
    target_compile_definitions(canawesome_media PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_link_libraries(canawesome_media PRIVATE FFmpeg::avcodec FFmpeg::avformat FFmpeg::avutil FFmpeg::swresample FFmpeg::swscale d3d11 windowsapp)
    # FFmpeg headers trip /W4 (C-style enum and conversion warnings); they are not our code.
    target_compile_options(canawesome_media PRIVATE /external:anglebrackets /external:W0)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CANAWESOME_WITH_FFMPEG)
    # The distribution's FFmpeg (pkg-config) and libva for the VA-API video processor.
    find_package(FFmpeg REQUIRED COMPONENTS swscale)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(CANAWESOME_LIBVA REQUIRED IMPORTED_TARGET libva)
    target_sources(canawesome_media PRIVATE src/linux/LinuxFfmpegEncoder.cpp src/ffmpeg/Muxer.cpp src/ffmpeg/FitScaler.cpp src/ffmpeg/AudioTrack.cpp
        src/ffmpeg/Recording.cpp src/ffmpeg/Repair.cpp src/ffmpeg/VideoDecoder.cpp src/ffmpeg/AudioReader.cpp src/ffmpeg/AnimationWriter.cpp src/ffmpeg/SoundFile.cpp)
    target_link_libraries(canawesome_media PRIVATE FFmpeg::avcodec FFmpeg::avformat FFmpeg::avutil FFmpeg::swresample
        FFmpeg::swscale PkgConfig::CANAWESOME_LIBVA)
else()
    target_sources(canawesome_media PRIVATE src/NoEncoder.cpp src/NoDecoder.cpp src/NoSoundFile.cpp)
endif()
