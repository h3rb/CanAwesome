# Third-party notices

Components shipped with CanAwesome binaries. Update this file in the same change that adds, removes or upgrades a shipped dependency, and put the component's license text in [licenses/](licenses/). The app shows this file and those texts under About.

| Component | Version | License | How it ships | Obligations |
|---|---|---|---|---|
| Qt 6 (Core, Gui, Network, Widgets, Qml, Quick, Quick Controls, Shader Tools) | 6.12.1 | LGPL-3.0-only ([text](licenses/LGPL-3.0.txt)) | Shared libraries next to the executable | Dynamic linking; license text and notice in the About screen; Qt source or a written offer for it; users may replace the Qt libraries |
| FFmpeg (libavcodec, libavformat, libavutil, libswscale, libswresample) | 9.1 (BtbN `win64-lgpl-shared` build) | LGPL-3.0-or-later ([text](licenses/LGPL-3.0.txt)) | Shared libraries next to the executable | Dynamic linking; license text in the About screen; source for the exact version; users may replace the DLLs. Never a GPL or `--enable-nonfree` build without a decision note |
| OpenH264 (inside FFmpeg's libavcodec, the software H.264 encoder used when neither a hardware encoder nor Windows' own software encoder is there) | BtbN build's pinned commit (1bca623) | BSD-2-Clause ([text](licenses/BSD-2-Clause-openh264.txt)) | Part of the FFmpeg shared libraries | Keep the copyright notice and disclaimer. Built from source, so Cisco's H.264 patent license (which covers only Cisco's own binaries) does not apply; Windows' Media Foundation encoder is tried first for that reason |
| QuickJS-ng | 0.18.0 | MIT ([text](licenses/MIT-quickjs-ng.txt)) | Compiled into the plugins library | Keep the copyright and permission notice |
| whisper.cpp and ggml | 1.9.6 | MIT ([text](licenses/MIT-whisper.cpp.txt)) | Compiled in (speech to text) | Keep the copyright and permission notice |
| ONNX Runtime (CPU) | 1.32.0 | MIT ([text](licenses/MIT-onnxruntime.txt)); its own third-party notices ship beside it as `onnxruntime-ThirdPartyNotices.txt` | Shared library next to the executable (face finding), in builds with `CANAWESOME_WITH_ONNX` | Keep the copyright and permission notice, and its third-party notices |
| YuNet face detection model (OpenCV Zoo, `face_detection_yunet_2023mar.onnx`) | 2023mar | MIT ([text](licenses/MIT-yunet.txt)) | Model file in `models/` next to the executable, in builds with `CANAWESOME_WITH_ONNX` | Keep the copyright and permission notice |
| nlohmann/json | 3.12.0 | MIT ([text](licenses/MIT-nlohmann-json.txt)) | Header-only, compiled in | Keep the copyright and permission notice |

Qt Shader Tools (used to compile the shaders you write) contains glslang and SPIRV-Cross, under Apache-2.0, BSD-3-Clause, MIT and other licenses compatible with the GPL; their notices are at https://doc.qt.io/qt-6/qtshadertools-attribution-glslang.html and https://doc.qt.io/qt-6/qtshadertools-attribution-spirvcross.html.

The LGPL-3.0 text builds on the GNU GPL version 3, which is CanAwesome's own [LICENSE](LICENSE).

Not shipped: speech models (downloaded by the user from inside the app, on request; each model's license is shown where it is offered). Build and test only: Catch2 (BSL-1.0).

## Source code

- CanAwesome: https://github.com/h3rb/CanAwesome
- Qt: https://download.qt.io/official_releases/qt/6.12/6.12.1/
- FFmpeg: https://ffmpeg.org/releases/ (release 9.1), and the build scripts at https://github.com/BtbN/FFmpeg-Builds
- OpenH264: https://github.com/cisco/openh264 (commit 1bca62311e447fd9c39fc93de2c4b96cd5ce971c)
- QuickJS-ng: https://github.com/quickjs-ng/quickjs/releases/tag/v0.18.0
- whisper.cpp: https://github.com/ggml-org/whisper.cpp/releases/tag/v1.9.6
- nlohmann/json: https://github.com/nlohmann/json/releases/tag/v3.12.0
- ONNX Runtime: https://github.com/microsoft/onnxruntime/releases/tag/v1.32.0
- YuNet: https://huggingface.co/opencv/face_detection_yunet (from https://github.com/opencv/opencv_zoo)

## Replacing the libraries

The Qt and FFmpeg libraries are the `Qt6*.dll`, `av*.dll`, `sw*.dll` files next to `canawesome.exe` (and the `qml` and `plugins` folders Qt uses). Replacing them with compatible builds of the same major versions is allowed and supported.
