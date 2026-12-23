# SPDX-FileCopyrightText: 2026 Entergalactic LC
# SPDX-License-Identifier: GPL-3.0-or-later
qt_add_executable(canawesome WIN32 MACOSX_BUNDLE main.cpp CrashReports.cpp CrashReports.hpp FolderMerge.hpp PortableMode.cpp PortableMode.hpp PreviewBench.cpp PreviewBench.hpp)

if(WIN32)
    configure_file(canawesome.rc.in "${CMAKE_CURRENT_BINARY_DIR}/canawesome.rc" @ONLY)
    target_sources(canawesome PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/canawesome.rc")
endif()

# Pictures for the timeline strip (image://thumbnails).
target_sources(canawesome PRIVATE Thumbnails.cpp Thumbnails.hpp)

# Ui.qml: preferences and icon paths every page shares.
set_source_files_properties(qml/Ui.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)

qt_add_qml_module(canawesome
    URI CanAwesome
    VERSION 1.0
    QML_FILES qml/Main.qml qml/AboutDialog.qml qml/ShortcutsDialog.qml qml/RecorderPage.qml qml/RegionPicker.qml qml/RecordMarks.qml qml/ShadeLayer.qml qml/Countdown.qml qml/TimelineStrip.qml qml/Ui.qml qml/FilterInspector.qml qml/FilterSlider.qml qml/Sidebar.qml qml/PaletteDrag.qml qml/TemplateEditor.qml qml/ModifierInspector.qml qml/PluginDialog.qml qml/ControlDeck.qml qml/ClipProperties.qml qml/HistoryPanel.qml qml/TeleprompterWindow.qml qml/FaceLampWindow.qml qml/LampColorDialog.qml qml/ControlsDialog.qml qml/AgentPreferences.qml qml/AudioEditorWindow.qml qml/AudioEffectsPanel.qml qml/SoundFxEditor.qml
    SOURCES GlobalShortcut.cpp GlobalShortcut.hpp ControlsController.cpp ControlsController.hpp RecordTray.cpp RecordTray.hpp PreviewItem.cpp PreviewItem.hpp ProjectController.cpp ProjectController.hpp ProjectModifiers.cpp StripTest.cpp StripTest.hpp SidebarTest.cpp SidebarTest.hpp LinksTest.cpp LinksTest.hpp AgentServer.cpp AgentServer.hpp AgentAccess.cpp AgentAccess.hpp AgentMedia.cpp AgentMedia.hpp ExportController.cpp ExportController.hpp PluginPackage.cpp PluginPackage.hpp PluginStore.cpp PluginStore.hpp TaskbarProgress.cpp TaskbarProgress.hpp RecorderController.cpp RecorderController.hpp SourceLevels.cpp SourceLevels.hpp Waveforms.cpp Waveforms.hpp Transcription.cpp Transcription.hpp SpeechModels.cpp SpeechModels.hpp UserShaders.cpp UserShaders.hpp ShaderHighlighter.cpp ShaderHighlighter.hpp ScreenMarks.cpp ScreenMarks.hpp Teleprompter.cpp Teleprompter.hpp TeleprompterText.cpp TeleprompterText.hpp FaceLamp.cpp FaceLamp.hpp CloseTest.cpp CloseTest.hpp LampTest.cpp LampTest.hpp MarksTest.cpp MarksTest.hpp AudioEditor.cpp AudioEditor.hpp WaveformView.cpp WaveformView.hpp AudioTest.cpp AudioTest.hpp)

target_link_libraries(canawesome PRIVATE CanAwesome::core CanAwesome::media CanAwesome::render CanAwesome::recorder CanAwesome::transcribe CanAwesome::vision
    Qt6::Core Qt6::CorePrivate Qt6::Gui Qt6::GuiPrivate Qt6::Network Qt6::Widgets Qt6::Qml Qt6::Quick Qt6::QuickControls2)
canawesome_set_warnings(canawesome)
target_sources(canawesome PRIVATE WindowPlacement.hpp)
if(WIN32)
    # MiniDumpWriteDump, for crash reports.
    target_link_libraries(canawesome PRIVATE Dbghelp)
    # DwmGetWindowAttribute, for the outline round a window to record.
    target_link_libraries(canawesome PRIVATE Dwmapi)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # Global shortcuts through the desktop's GlobalShortcuts portal, over D-Bus.
    find_package(Qt6 REQUIRED COMPONENTS DBus)
    target_sources(canawesome PRIVATE PortalShortcuts.cpp PortalShortcuts.hpp)
    target_link_libraries(canawesome PRIVATE Qt6::DBus)
    target_compile_definitions(canawesome PRIVATE CANAWESOME_PORTAL_SHORTCUTS)
endif()

# The app icon for the window (qrc:/icon/...). canawesome.rc.in puts it in the executable too, for Explorer, the
# Start menu and the taskbar. scripts/make-icon.py draws it.
qt_add_resources(canawesome "icon" PREFIX "/icon" BASE "icon" FILES icon/canawesome-256.png)

# The splash picture. On Windows the splash itself is drawn natively before Qt starts (NativeSplash.cpp), from
# the copy canawesome.rc.in builds in; elsewhere QSplashScreen shows qrc:/splash/splash.jpg. The About dialog shows
# the qrc copy on every platform.
qt_add_resources(canawesome "splash" PREFIX "/splash" BASE "splash" FILES splash/splash.jpg)
if(WIN32)
    target_sources(canawesome PRIVATE NativeSplash.cpp NativeSplash.hpp)
    target_link_libraries(canawesome PRIVATE windowscodecs)
endif()

# The toolbar and inspector icons (qrc:/icons/<name>.svg): one colour, which the style tints to the text's.
file(GLOB canawesome_icons CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/icons/*.svg")
qt_add_resources(canawesome "icons" PREFIX "/icons" BASE "icons" FILES ${canawesome_icons})

# The license, notices and third-party license texts, for the About dialog (qrc:/notices/...).
qt_add_resources(canawesome "notices"
    PREFIX "/notices"
    BASE "${PROJECT_SOURCE_DIR}"
    FILES "${PROJECT_SOURCE_DIR}/LICENSE" "${PROJECT_SOURCE_DIR}/NOTICE.md" "${PROJECT_SOURCE_DIR}/THIRD_PARTY_NOTICES.md"
          "${PROJECT_SOURCE_DIR}/licenses/LGPL-3.0.txt" "${PROJECT_SOURCE_DIR}/licenses/MIT-quickjs-ng.txt"
          "${PROJECT_SOURCE_DIR}/licenses/MIT-whisper.cpp.txt" "${PROJECT_SOURCE_DIR}/licenses/MIT-nlohmann-json.txt"
          "${PROJECT_SOURCE_DIR}/licenses/MIT-onnxruntime.txt" "${PROJECT_SOURCE_DIR}/licenses/MIT-yunet.txt"
          "${PROJECT_SOURCE_DIR}/licenses/BSD-2-Clause-openh264.txt")
# qmlcachegen's C++ for RegionPicker.qml trips C4702 (unreachable code) inside Qt's templates.
if(MSVC)
    target_compile_options(canawesome PRIVATE /wd4702)
endif()

install(TARGETS canawesome
    BUNDLE  DESTINATION .
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

# FFmpeg is linked as shared libraries (LGPL): run with its DLLs next to the executable.
canawesome_copy_ffmpeg_dlls(canawesome)
canawesome_copy_onnx(canawesome)

# Built-in plugins load from plugins/ next to the executable.
add_custom_command(TARGET canawesome POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CANAWESOME_BUILTIN_PLUGINS}" "$<TARGET_FILE_DIR:canawesome>/plugins")

# Deploys Qt shared libraries and QML imports next to the app (windeployqt on Windows).
# Dynamic linking is an LGPLv3 requirement: never switch Qt to static.
# Leaves out Microsoft's shader compilers (d3dcompiler_47.dll ships with Windows; dxcompiler.dll and dxil.dll are
# for Direct3D 12, which CanAwesome doesn't use) and Mesa's software OpenGL: none is needed, and none is in
# THIRD_PARTY_NOTICES.md.
qt_generate_deploy_qml_app_script(
    TARGET canawesome
    OUTPUT_SCRIPT deploy_script
    NO_UNSUPPORTED_PLATFORM_ERROR
    DEPLOY_TOOL_OPTIONS --no-system-d3d-compiler --no-system-dxc-compiler --no-opengl-sw)
install(SCRIPT ${deploy_script})

# So the built app runs by double-click from the build folder too, not only from an install: copy Qt's DLLs,
# plugins and QML imports next to it after each build (windeployqt skips files that are already current).
option(CANAWESOME_DEPLOY_QT_IN_BUILD "Copy Qt's runtime next to the app after building (Windows)" ON)
if(WIN32 AND CANAWESOME_DEPLOY_QT_IN_BUILD AND TARGET Qt6::windeployqt)
    add_custom_command(TARGET canawesome POST_BUILD
        COMMAND Qt6::windeployqt --no-translations --no-compiler-runtime --no-system-d3d-compiler --no-system-dxc-compiler --no-opengl-sw
                --qmldir "${CMAKE_CURRENT_SOURCE_DIR}/qml" "$<TARGET_FILE:canawesome>"
        COMMENT "Copying Qt's runtime next to canawesome.exe"
        VERBATIM)
endif()
