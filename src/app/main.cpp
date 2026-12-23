// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "CrashReports.hpp"
#include "GlobalShortcut.hpp"
#include "PortableMode.hpp"
#include "PreviewBench.hpp"
#include "Thumbnails.hpp"
#include "ProjectController.hpp"
#include "AgentServer.hpp"
#include "ExportController.hpp"
#include "PreviewItem.hpp"
#include "RecordTray.hpp"
#include "RecorderController.hpp"
#include "Teleprompter.hpp"
#include "CloseTest.hpp"
#include "LampTest.hpp"
#include "MarksTest.hpp"
#include "AudioTest.hpp"
#include "NativeSplash.hpp"
#include "LinksTest.hpp"
#include "SidebarTest.hpp"
#include "StripTest.hpp"
#include "WindowPlacement.hpp"
#include "canawesome/core/BuildInfo.hpp"
#include "canawesome/core/Filters.hpp"

#include <QCommandLineParser>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QColor>
#include <QDateTime>
#include <QFileInfo>
#include <QElapsedTimer>
#include <QScreen>
#include <QPixmap>
#include <QSettings>
#include <QSplashScreen>
#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <vector>
#include <QApplication>
#include <QGuiApplication>
#include <QIcon>
#include <QJSValue>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <cstdio>
#include <cstdlib>
#include <QTimer>

#ifdef _WIN32
#include <windows.h>
#endif

int main(int argc, char* argv[])
{
#ifdef _WIN32
    // The splash before anything else, Qt included: drawn with plain Win32 on its own thread, it names each
    // library as it loads. The guard takes it down on every way out of main().
    const bool splashing =
        canawesome::app::splash::isPlainStart(argc, argv) && !canawesome::app::splash::skippedInPreferences();
    if (splashing) canawesome::app::splash::start();
    struct SplashGuard {
        ~SplashGuard() { canawesome::app::splash::finish(); }
    } splashGuard;
#endif
    // QApplication (not QGuiApplication) for the tray icon's menu, which is a widget.
    QApplication app(argc, argv);
#ifdef _WIN32
    canawesome::app::splash::stage(L"Setting up", 20, 35);
#endif
    const auto& info = canawesome::core::buildInfo();
    QGuiApplication::setApplicationName(QStringLiteral("CanAwesome"));
    // No organization name: Qt puts it in the data path (%APPDATA%\<organization>\CanAwesome), and the app's
    // folder should be %APPDATA%\CanAwesome. QSettings falls back to the domain when the name is empty, so the
    // settings live under CanAwesome too (HKCU\Software\CanAwesome\CanAwesome).
    QGuiApplication::setOrganizationDomain(QStringLiteral("CanAwesome"));
    QGuiApplication::setApplicationVersion(
        QString::fromUtf8(info.version.data(), static_cast<qsizetype>(info.version.size())));
    // Before any QSettings or QML engine exists: both read the locations it sets.
    const bool portable = !canawesome::app::enablePortableMode().isEmpty();
    // Then, before anything reads settings or the data folder (crash reports, autosaves, the QML engine).
    if (const QString moved = canawesome::app::moveOldAppData(); !moved.isEmpty())
        std::fprintf(stderr, "moved from an older version's folder: %s\n", qPrintable(moved));
    // After the name and portable mode, which choose the folder; before anything that could crash.
    canawesome::app::CrashReports::install();

    // Fusion follows the palette set in Main.qml on every platform; the native styles ignore parts of it.
    QQuickStyle::setStyle(QStringLiteral("Fusion"));
    QGuiApplication::setWindowIcon(QIcon(QStringLiteral(":/icon/canawesome-256.png")));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("CanAwesome. Pass up to four video files to preview them as timeline tracks."));
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption hwOption(QStringLiteral("hw"),
                                      QStringLiteral("Preview decoding: software (default; seeks fastest), auto (hardware where available), d3d11va, vaapi."),
                                      QStringLiteral("mode"), QStringLiteral("software"));
    const QCommandLineOption benchOption(QStringLiteral("bench"),
                                         QStringLiteral("Run the preview bench: play for <seconds>, then scrub, print the results and exit."),
                                         QStringLiteral("seconds"));
    const QCommandLineOption reportOption(QStringLiteral("bench-report"), QStringLiteral("Also write the bench results to <file>."),
                                          QStringLiteral("file"));
    const QCommandLineOption sizeOption(QStringLiteral("size"), QStringLiteral("Window size, e.g. 1920x1080."),
                                        QStringLiteral("WxH"), QStringLiteral("1280x800"));
    const QCommandLineOption calloutsOption(QStringLiteral("callouts"),
                                            QStringLiteral("Draw <count> animated callouts (the built-in plugin) over the tracks."),
                                            QStringLiteral("count"), QStringLiteral("0"));
    const QCommandLineOption grabOption(QStringLiteral("grab"),
                                        QStringLiteral("Show the frame at --at seconds, save the window to <file> and exit."),
                                        QStringLiteral("file"));
    const QCommandLineOption atOption(QStringLiteral("at"), QStringLiteral("Timeline position for --grab, in seconds."),
                                      QStringLiteral("seconds"), QStringLiteral("3"));
    const QCommandLineOption recordOption(QStringLiteral("record"),
                                          QStringLiteral("Smoke test: record the main display and the default microphone for <seconds> "
                                                         "through the recorder page, then exit (with --grab: save the window halfway)."),
                                          QStringLiteral("seconds"));
    const QCommandLineOption regionTestOption(QStringLiteral("region-test"),
                                              QStringLiteral("Smoke test: open the region picker on the main screen, select a "
                                                             "rectangle, save the picker to <file>, print the region and exit."),
                                              QStringLiteral("file"));
    const QCommandLineOption hotkeyTestOption(QStringLiteral("hotkey-test"),
                                              QStringLiteral("Smoke test: check the record hotkey is registered, press a spare global "
                                                             "shortcut (Ctrl+Shift+F24) system-wide, report whether it arrived and exit."));
    const QCommandLineOption countdownTestOption(QStringLiteral("countdown-test"),
                                                 QStringLiteral("Smoke test: run the 3-2-1 countdown on the main screen, save it to <file> "
                                                                "mid-count, print how long it took and exit."),
                                                 QStringLiteral("file"));
    const QCommandLineOption editTestOption(QStringLiteral("edit-test"),
                                            QStringLiteral("Smoke test: split the first clip at 2 s, move its second half to 6 s, "
                                                           "save the project to <file>, open it again and print each step (with "
                                                           "--grab, the window is saved after the edits)."),
                                            QStringLiteral("file"));
    const QCommandLineOption deckTestOption(QStringLiteral("deck-test"),
                                            QStringLiteral("Smoke test: record the main display, the default microphone and computer "
                                                           "audio with the control deck showing; switch sources off, pause, then run an "
                                                           "instant replay and save one, saving the deck to <folder> at each step, and exit."),
                                            QStringLiteral("folder"));
    const QCommandLineOption prompterTestOption(QStringLiteral("prompter-test"),
                                                QStringLiteral("Smoke test: load a script into the teleprompter, run a rehearsal, move the "
                                                               "window and go full screen and back, check the project keeps its place, save pictures to <folder> and exit."),
                                                QStringLiteral("folder"));
    parser.addOption(prompterTestOption);
    parser.addOptions({hwOption, benchOption, reportOption, sizeOption, calloutsOption, grabOption, atOption, recordOption,
                       regionTestOption, hotkeyTestOption, countdownTestOption, editTestOption, deckTestOption});
    const QCommandLineOption agentOption(QStringLiteral("agent"),
                                         QStringLiteral("Turn on the agent socket for this run (JSON-RPC on the local socket "
                                                        "canawesome-agent; see canawesome-cli call)."));
    parser.addOption(agentOption);
    const QCommandLineOption agentPortOption(QStringLiteral("agent-port"),
                                             QStringLiteral("Turn on the agent socket and its network socket on <port> for this run "
                                                            "(MCP at http://127.0.0.1:<port>/mcp, this computer only unless Preferences "
                                                            "allow other addresses)."),
                                             QStringLiteral("port"));
    parser.addOption(agentPortOption);
    const QCommandLineOption exportOption(QStringLiteral("export"),
                                          QStringLiteral("Render the timeline to <file> (.mp4 or .mkv, .gif, or .png for one frame) without opening a window, "
                                                         "then exit. The timeline is the project (.canawesome) or the video "
                                                         "files given, one per track."),
                                          QStringLiteral("file"));
    const QCommandLineOption exportSizeOption(QStringLiteral("export-size"), QStringLiteral("Export size (default 1920x1080)."),
                                              QStringLiteral("WxH"), QStringLiteral("1920x1080"));
    const QCommandLineOption exportFpsOption(QStringLiteral("export-fps"), QStringLiteral("Export frame rate (default 60)."),
                                             QStringLiteral("fps"), QStringLiteral("60"));
    const QCommandLineOption exportMaxOption(QStringLiteral("export-max-mb"),
                                             QStringLiteral("Keep the exported video under this many megabytes (for sites "
                                                            "with an upload limit), by picking its bitrate."),
                                             QStringLiteral("MB"));
    parser.addOptions({exportOption, exportSizeOption, exportFpsOption, exportMaxOption});
    const QCommandLineOption stripTestOption(QStringLiteral("strip-test"),
                                             QStringLiteral("Smoke test: drive the timeline strip with the mouse (select, split, trim, "
                                                            "move, delete, undo), print each step, save the window to <file> and exit."),
                                             QStringLiteral("file"));
    parser.addOption(stripTestOption);
    const QCommandLineOption marksTestOption(QStringLiteral("marks-test"),
                                             QStringLiteral("Smoke test: open the region picker on each display and check the "
                                                            "dimmer and the window outline land where they should, then exit."));
    parser.addOption(marksTestOption);
    const QCommandLineOption lampTestOption(QStringLiteral("lamp-test"),
                                            QStringLiteral("Smoke test: open the face lamp, drag its colour, change its shape, go full "
                                                           "screen and back, play <folder>/loop.gif (or loop.mp4) if it is there, and "
                                                           "check when recording opens and closes it. Saves pictures in <folder> and exits."),
                                            QStringLiteral("folder"));
    parser.addOption(lampTestOption);
    const QCommandLineOption closeTestOption(QStringLiteral("close-test"),
                                             QStringLiteral("Smoke test: show one of the windows apart from the main one (outline, "
                                                            "dimmer, deck, lamp, prompter or audio), close the main window and check "
                                                            "that ends CanAwesome. deck records the main display for a moment."),
                                             QStringLiteral("which"));
    parser.addOption(closeTestOption);
    const QCommandLineOption audioTestOption(QStringLiteral("audio-test"),
                                             QStringLiteral("Smoke test: open the audio editor, make a click track, find its beats, cut, "
                                                            "undo, run effects, zoom and save to the media; print each step, save pictures "
                                                            "of the window in <folder> and exit."),
                                             QStringLiteral("folder"));
    parser.addOption(audioTestOption);
    const QCommandLineOption sidebarTestOption(QStringLiteral("sidebar-test"),
                                               QStringLiteral("Smoke test: drag media and modifiers from the sidebar to the timeline and "
                                                              "the picture, print each step, save pictures of the window in <folder> and exit."),
                                               QStringLiteral("folder"));
    parser.addOption(sidebarTestOption);
    const QCommandLineOption linksTestOption(QStringLiteral("links-test"),
                                             QStringLiteral("Smoke test: a recording linked to its speakers track; scroll, zoom, drag and "
                                                            "drop round it and check every clip stays where it is, then the link graphic, "
                                                            "pins and canvas fitting. Saves pictures of the window in <folder> and exits."),
                                             QStringLiteral("folder"));
    parser.addOption(linksTestOption);
    const QCommandLineOption journalCrashOption(QStringLiteral("journal-crash"),
                                                QStringLiteral("Smoke test: split and move clips, write the project to <file>, then "
                                                               "exit at once as a crash would (no clean-up). Run --journal-recover next."),
                                                QStringLiteral("file"));
    const QCommandLineOption journalRecoverOption(QStringLiteral("journal-recover"),
                                                  QStringLiteral("Smoke test: recover the newest crashed journal and compare the project "
                                                                 "with <file> (from --journal-crash)."),
                                                  QStringLiteral("file"));
    parser.addOption(journalCrashOption);
    parser.addOption(journalRecoverOption);
    parser.addPositionalArgument(QStringLiteral("files"), QStringLiteral("Video files, one per track."));
    const QCommandLineOption crashTestOption(QStringLiteral("crash-test"),
                                             QStringLiteral("Smoke test: crash at once, so a crash report is written to the crashes folder."));
    parser.addOption(crashTestOption);
    parser.process(app);
    if (parser.isSet(crashTestOption)) canawesome::app::CrashReports::crashForTest();

    if (parser.isSet(exportOption)) {
        // Headless: build the timeline, render it on this thread, print progress, exit.
        canawesome::app::ProjectController project;
        const QStringList inputs = parser.positionalArguments();
        const bool ok = inputs.size() == 1 && (inputs.front().endsWith(QStringLiteral(".canawesome"), Qt::CaseInsensitive)
                                                  || inputs.front().endsWith(QStringLiteral(".awesomecam"), Qt::CaseInsensitive)
                                                  || inputs.front().endsWith(QStringLiteral(".camawesome"), Qt::CaseInsensitive))
                            ? project.load(inputs.front())
                            : !inputs.isEmpty() && project.addFiles(inputs);
        if (!ok) {
            std::fprintf(stderr, "export: %s\n",
                         inputs.isEmpty() ? "give a project or video files" : project.error().toUtf8().constData());
            return 2;
        }
        canawesome::render::ExportOptions o;
        o.path = QFileInfo(parser.value(exportOption)).absoluteFilePath().toStdString();
        const QStringList wh = parser.value(exportSizeOption).split(QLatin1Char('x'));
        o.width = wh.value(0).toInt();
        o.height = wh.value(1).toInt();
        o.fps = parser.value(exportFpsOption).toInt();
        o.pluginsDir = canawesome::app::ExportController::pluginsDir().toStdString();
        o.zooms = canawesome::core::zoomRegions(project.rendered());
        o.trackKinds = canawesome::core::trackKinds(project.rendered());
        o.look = canawesome::core::lookOf(project.rendered().look);
        o.markers = project.rendered().markers;
        const auto clips = canawesome::app::ExportController::clipsOf(project.rendered());
        if (parser.isSet(exportMaxOption)) {
            std::int64_t end = 0;
            for (const auto& c : clips) end = (std::max)(end, c.startNs + c.durationNs);
            o.bitrate = canawesome::app::ExportController::bitrateForSize(
                parser.value(exportMaxOption).toDouble(), static_cast<double>(end) / 1e9, o.audio,
                canawesome::app::ExportController::bitrateFor("high", o.codec, o.width, o.height, o.fps));
        }
        try {
            int lastPercent = -1;
            const auto r = canawesome::render::exportTimeline(
                clips, o,
                [&lastPercent](const canawesome::render::ExportProgress& p) {
                    const int percent = static_cast<int>(100 * p.frames / (std::max<std::int64_t>)(p.totalFrames, 1));
                    if (percent / 10 == lastPercent / 10) return;
                    lastPercent = percent;
                    std::printf("%3d%%  %lld/%lld frames  %.1f s\n", percent, static_cast<long long>(p.frames),
                                static_cast<long long>(p.totalFrames), p.elapsedS);
                    std::fflush(stdout);
                });
            std::printf("exported %s\n%lld frames, %.2f s of timeline in %.2f s (%.1fx real time), %s via %s\n", r.path.c_str(),
                        static_cast<long long>(r.frames), r.durationS, r.elapsedS, r.durationS / (std::max)(r.elapsedS, 1e-6),
                        r.encoder.c_str(), r.backend.c_str());
            return 0;
        } catch (const std::exception& e) {
            std::fprintf(stderr, "export failed: %s\n", e.what());
            return 1;
        }
    }

    // A plain start (files and --hw or --agent at most) opens the window where it was last time and keeps
    // track of it, and shows the splash; tests, benches and grabs get the default or --size, no splash, and
    // leave the saved place alone.
    QStringList modes = parser.optionNames();
    modes.removeAll(QStringLiteral("hw"));
    modes.removeAll(QStringLiteral("agent"));
    modes.removeAll(QStringLiteral("agent-port"));
    const bool rememberWindow = modes.isEmpty();

#ifdef _WIN32
    if (!rememberWindow) canawesome::app::splash::finish();
    canawesome::app::splash::stage(L"Loading the interface", 35, 90);
#else
    // The splash, up before the QML engine starts loading, until the main window draws its first frame.
    std::unique_ptr<QSplashScreen> splash;
    if (rememberWindow && !QSettings().value(QStringLiteral("ui/skipSplash"), false).toBool()) {
        QPixmap picture(QStringLiteral(":/splash/splash.jpg"));
        if (!picture.isNull()) {
            // Half the screen's width at most, sharp on high-DPI screens.
            const QScreen* screen = QGuiApplication::primaryScreen();
            const qreal dpr = screen != nullptr ? screen->devicePixelRatio() : 1.0;
            const int maxWidth = screen != nullptr ? screen->availableGeometry().width() / 2 : picture.width();
            if (picture.width() > maxWidth * dpr)
                picture = picture.scaledToWidth(static_cast<int>(maxWidth * dpr), Qt::SmoothTransformation);
            picture.setDevicePixelRatio(dpr);
            splash = std::make_unique<QSplashScreen>(picture);
            // The version, PR and build day, centred at the very bottom, as the About dialog shows them.
            splash->showMessage(QString::fromStdString(canawesome::core::buildSummary()), Qt::AlignHCenter | Qt::AlignBottom,
                                QColor(128, 134, 156));
            splash->show();
            QCoreApplication::processEvents(); // paint it now: the engine blocks the event loop while it loads
        }
    }
#endif

    const QStringList size = parser.value(sizeOption).split(QLatin1Char('x'));
    canawesome::app::CrashReports crashReports; // outlives the engine that refers to it
    QQmlApplicationEngine engine;
    engine.addImageProvider(QStringLiteral("thumbnails"), new canawesome::app::Thumbnails); // the engine owns it
    engine.rootContext()->setContextProperty(QStringLiteral("appVersion"), QGuiApplication::applicationVersion());
    engine.rootContext()->setContextProperty(QStringLiteral("buildSummary"), QString::fromStdString(canawesome::core::buildSummary()));
    engine.rootContext()->setContextProperty(QStringLiteral("portableMode"), portable);
    engine.rootContext()->setContextProperty(QStringLiteral("crashReports"), &crashReports);
    engine.rootContext()->setContextProperty(QStringLiteral("qtVersion"), QString::fromLatin1(qVersion()));
    {
        // The license and notices built in (qrc:/notices), by path, for the About dialog.
        QVariantMap notices;
        QDirIterator it(QStringLiteral(":/notices"), QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            QFile f(it.next());
            if (f.open(QIODevice::ReadOnly)) notices.insert(it.filePath().mid(QStringLiteral(":/notices/").size()), QString::fromUtf8(f.readAll()));
        }
        engine.rootContext()->setContextProperty(QStringLiteral("notices"), notices);
    }
    QRect savedPlace = rememberWindow ? canawesome::app::savedWindowGeometry() : QRect();
    // Never bigger than the screen it opens on (1920 x 1080 at 150 % gives 1280 x 720 to lay out in), so the
    // title bar and the Record button are always in reach; --size is left as asked, for tests.
    const QScreen* opensOn = savedPlace.isValid() ? QGuiApplication::screenAt(savedPlace.center()) : nullptr;
    if (opensOn == nullptr) opensOn = QGuiApplication::primaryScreen();
    const QRect room = opensOn != nullptr ? opensOn->availableGeometry() : QRect(0, 0, 1280, 800);
    const int frame = 40; // the title bar and borders, which the window's own size leaves out
    QVariantMap initial{
        {QStringLiteral("initialFiles"), parser.positionalArguments()},
        {QStringLiteral("hardware"), parser.value(hwOption)},
        {QStringLiteral("agentSocket"), parser.isSet(agentOption) || parser.isSet(agentPortOption)},
        {QStringLiteral("agentPort"), parser.value(agentPortOption).toInt()},
        {QStringLiteral("width"), size.value(0).toInt() > 0 ? size.value(0).toInt() : (std::min)(1280, room.width() - 16)},
        {QStringLiteral("height"), size.value(1).toInt() > 0 ? size.value(1).toInt() : (std::min)(800, room.height() - frame)},
    };
    if (savedPlace.isValid()) {
        savedPlace.setWidth((std::min)(savedPlace.width(), room.width()));
        savedPlace.setHeight((std::min)(savedPlace.height(), room.height() - frame));
        savedPlace.moveLeft(std::clamp(savedPlace.x(), room.left(), room.right() - savedPlace.width() + 1));
        savedPlace.moveTop(std::clamp(savedPlace.y(), room.top(), room.bottom() - savedPlace.height() + 1));
        initial.insert(QStringLiteral("x"), savedPlace.x());
        initial.insert(QStringLiteral("y"), savedPlace.y());
        initial.insert(QStringLiteral("width"), savedPlace.width());
        initial.insert(QStringLiteral("height"), savedPlace.height());
    }
    engine.setInitialProperties(initial);
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app,
                     [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);
    engine.loadFromModule(QStringLiteral("CanAwesome"), QStringLiteral("Main"));
    if (rememberWindow && !engine.rootObjects().isEmpty()) {
        if (auto* main = qobject_cast<QQuickWindow*>(engine.rootObjects().constFirst())) {
            if (canawesome::app::savedWindowMaximized()) main->setWindowStates(Qt::WindowMaximized);
            canawesome::app::trackWindowPlacement(main);
        }
    }
#ifdef _WIN32
    const bool showingSplash = splashing && rememberWindow;
    const auto closeSplash = [] { canawesome::app::splash::finish(); };
    canawesome::app::splash::stage(L"Opening the editor", 90, 100);
#else
    const bool showingSplash = splash != nullptr;
    const auto closeSplash = [&splash] { splash.reset(); };
#endif
    if (showingSplash) {
        // Gone once the main window has drawn, so there is never a moment with neither on screen.
        auto* main = engine.rootObjects().isEmpty() ? nullptr : qobject_cast<QQuickWindow*>(engine.rootObjects().constFirst());
        if (main == nullptr) {
            closeSplash();
        } else {
            QObject::connect(main, &QQuickWindow::frameSwapped, main, [closeSplash, main] {
                QTimer::singleShot(0, main, [closeSplash, main] {
                    closeSplash();
                    main->raise();
                    main->requestActivate();
                });
            }, static_cast<Qt::ConnectionType>(Qt::QueuedConnection | Qt::SingleShotConnection));
        }
    }

    auto* preview = engine.rootObjects().isEmpty()
                        ? nullptr
                        : engine.rootObjects().constFirst()->findChild<canawesome::app::PreviewItem*>(QStringLiteral("preview"));
    if (preview != nullptr) preview->setCallouts(parser.value(calloutsOption).toInt());
    if ((parser.isSet(agentOption) || parser.isSet(agentPortOption)) && !engine.rootObjects().isEmpty()) {
        // Say where the socket is (or why it is not), for scripts that start the app and then connect.
        if (auto* agent = engine.rootObjects().constFirst()->findChild<canawesome::app::AgentServer*>(QStringLiteral("agent"))) {
            // Only when it changes: the status signal also fires for every client that comes and goes.
            const auto report = [agent, last = std::make_shared<QString>()] {
                const QString now = agent->status() + (agent->network() ? QStringLiteral("\n") + agent->networkStatus() : QString());
                if (now == *last) return;
                *last = now;
                std::fprintf(stderr, "agent: %s\n", agent->status().toUtf8().constData());
                if (agent->network()) std::fprintf(stderr, "agent network: %s\n", agent->networkStatus().toUtf8().constData());
            };
            report();
            QObject::connect(agent, &canawesome::app::AgentServer::statusChanged, agent, report);
        }
    }
    if ((parser.isSet(journalCrashOption) || parser.isSet(journalRecoverOption)) && !engine.rootObjects().isEmpty()) {
        auto* project = engine.rootObjects().constFirst()->findChild<canawesome::app::ProjectController*>(QStringLiteral("project"));
        if (project == nullptr) return 1;
        const bool crash = parser.isSet(journalCrashOption);
        const QString file = parser.value(crash ? journalCrashOption : journalRecoverOption);
        QTimer::singleShot(800, project, [project, crash, file] {
            if (crash) {
                project->splitAt(2.0);
                const QString right = project->clips().value(1).toMap().value(QStringLiteral("id")).toString();
                project->run(QStringLiteral("clip.move"), {{QStringLiteral("clip"), right}, {QStringLiteral("start"), 6.0}});
                project->undo();
                project->redo();
                QFile out(file);
                if (!out.open(QIODevice::WriteOnly)) std::_Exit(1);
                out.write(QByteArray::fromStdString(project->project().toJson().dump()));
                out.close();
                std::printf("journal %s\nclips %lld, undo \"%s\"; exiting without clean-up\n", project->journalPath().toUtf8().constData(),
                            static_cast<long long>(project->clips().size()), project->undoText().toUtf8().constData());
                std::fflush(stdout);
                std::_Exit(3); // no destructors: the journal and its lock stay behind
            }
            const QVariantList found = project->recoverable();
            std::printf("recoverable journals: %lld\n", static_cast<long long>(found.size()));
            if (found.isEmpty()) {
                QCoreApplication::exit(1);
                return;
            }
            const auto newest = found.constFirst().toMap();
            std::printf("recovering %s (%llu changes, file \"%s\")\n", newest.value(QStringLiteral("path")).toString().toUtf8().constData(),
                        newest.value(QStringLiteral("entries")).toULongLong(), newest.value(QStringLiteral("file")).toString().toUtf8().constData());
            const bool ok = project->recover(newest.value(QStringLiteral("path")).toString());
            QFile in(file);
            canawesome::core::Json saved = in.open(QIODevice::ReadOnly) ? canawesome::core::Json::parse(in.readAll().toStdString())
                                                                         : canawesome::core::Json();
            canawesome::core::Json now = project->project().toJson();
            // The history list is rebuilt by the replay, at the time of recovery and one command at a time, so it is
            // compared apart: the project itself must match exactly.
            if (saved.is_object()) saved.erase("history");
            if (now.is_object()) now.erase("history");
            const bool same = ok && saved == now;
            if (!same && saved.is_object() && now.is_object())
                for (const auto& [key, value] : now.items())
                    if (saved.value(key, canawesome::core::Json()) != value)
                        std::printf("differs: %s\n  saved:     %s\n  recovered: %s\n", key.c_str(), saved.value(key, canawesome::core::Json()).dump().c_str(),
                                    value.dump().c_str());
            std::printf("recovered: %s, same project: %s, modified: %s, undo \"%s\", still offered: %lld\n", ok ? "yes" : "no",
                        same ? "yes" : "no", project->modified() ? "yes" : "no", project->undoText().toUtf8().constData(),
                        static_cast<long long>(project->recoverable().size()));
            // The history came back: one undo takes back the move, and the clip is at 2 s again.
            project->undo();
            const double start = project->clips().value(1).toMap().value(QStringLiteral("start")).toDouble();
            std::printf("after undo: second clip starts at %.2f s\n", start);
            std::fflush(stdout);
            QCoreApplication::exit(same && start == 2.0 ? 0 : 1);
        });
    }
    if (parser.isSet(stripTestOption) && !engine.rootObjects().isEmpty()) {
        auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().constFirst());
        if (window == nullptr) return 1;
        canawesome::app::startStripTest(window, parser.value(stripTestOption));
    }
    if (parser.isSet(audioTestOption) && !engine.rootObjects().isEmpty()) {
        auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().constFirst());
        if (window == nullptr) return 1;
        canawesome::app::startAudioTest(window, parser.value(audioTestOption));
    }
    if (parser.isSet(marksTestOption) && !engine.rootObjects().isEmpty()) {
        auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().constFirst());
        if (window == nullptr) return 1;
        canawesome::app::startMarksTest(window);
    }
    if (parser.isSet(lampTestOption) && !engine.rootObjects().isEmpty()) {
        auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().constFirst());
        if (window == nullptr) return 1;
        canawesome::app::startLampTest(window, parser.value(lampTestOption));
    }
    if (parser.isSet(closeTestOption) && !engine.rootObjects().isEmpty()) {
        auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().constFirst());
        if (window == nullptr) return 1;
        canawesome::app::startCloseTest(window, parser.value(closeTestOption));
    }
    if (parser.isSet(sidebarTestOption) && !engine.rootObjects().isEmpty()) {
        auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().constFirst());
        if (window == nullptr) return 1;
        canawesome::app::startSidebarTest(window, parser.value(sidebarTestOption));
    }
    if (parser.isSet(linksTestOption) && !engine.rootObjects().isEmpty()) {
        auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().constFirst());
        if (window == nullptr) return 1;
        canawesome::app::startLinksTest(window, parser.value(linksTestOption));
    }
    if (parser.isSet(editTestOption) && !engine.rootObjects().isEmpty()) {
        auto* project = engine.rootObjects().constFirst()->findChild<canawesome::app::ProjectController*>(QStringLiteral("project"));
        if (project == nullptr) return 1;
        const QString file = parser.value(editTestOption);
        const bool exitAfter = !parser.isSet(grabOption);
        QTimer::singleShot(800, project, [project, file, exitAfter] {
            // The exit code says whether every step passed.
            bool passed = true;
            const auto step = [project, &passed](const char* what, bool ok) {
                passed = passed && ok;
                std::printf("%-26s %s  clips %lld, %.3f s, undo \"%s\"%s%s\n", what, ok ? "ok    " : "failed", static_cast<long long>(project->clips().size()),
                            project->duration(), project->undoText().toUtf8().constData(), project->error().isEmpty() ? "" : "  error: ",
                            project->error().toUtf8().constData());
            };
            step("opened", project->duration() > 0);
            step("split at 2 s", project->splitAt(2.0));
            const QString right = project->clips().size() > 1 ? project->clips()[1].toMap().value(QStringLiteral("id")).toString() : QString();
            step("move right half to 6 s",
                 project->run(QStringLiteral("clip.move"), {{QStringLiteral("clip"), right}, {QStringLiteral("start"), 6.0}}).isValid());
            step("move onto the left half", !project->run(QStringLiteral("clip.move"), {{QStringLiteral("clip"), right}, {QStringLiteral("start"), 1.0}}).isValid());
            project->undo();
            step("undo the move", true);
            project->redo();
            step("redo the move", true);
            step("save", project->save(file));
            project->newProject();
            step("new project", project->clips().isEmpty());
            step("open the saved project", project->load(file));
            step("same clips as saved", project->clips().size() == 2);
            step("listed first in recent projects",
                 project->recentProjects().value(0).compare(QDir::fromNativeSeparators(QFileInfo(file).absoluteFilePath()), Qt::CaseInsensitive) == 0);
            std::fflush(stdout);
            if (exitAfter) QCoreApplication::exit(passed ? 0 : 1);
        });
    }
    if (parser.isSet(benchOption) && !engine.rootObjects().isEmpty()) {
        if (preview == nullptr) return 1;
        canawesome::app::PreviewBench::Options opts;
        opts.playSeconds = parser.value(benchOption).toDouble();
        opts.reportPath = parser.value(reportOption);
        auto* bench = new canawesome::app::PreviewBench(preview, opts, &app);
        QObject::connect(bench, &canawesome::app::PreviewBench::finished, &app, [](int code) { QCoreApplication::exit(code); });
        bench->start();
    }
    if (parser.isSet(countdownTestOption) && !engine.rootObjects().isEmpty()) {
        auto* countdown = engine.rootObjects().constFirst()->findChild<QQuickWindow*>(QStringLiteral("countdown"));
        if (countdown == nullptr) return 1;
        const QString file = parser.value(countdownTestOption);
        auto* clock = new QElapsedTimer;
        QObject::connect(countdown, SIGNAL(finished()), &app, SLOT(quit()));
        QObject::connect(countdown, &QObject::destroyed, &app, [clock] { delete clock; });
        QObject::connect(&app, &QCoreApplication::aboutToQuit, countdown, [countdown, clock] {
            std::printf("countdown finished after %.2f s, window %s\n", static_cast<double>(clock->elapsed()) / 1000,
                        countdown->isVisible() ? "still showing" : "closed");
            std::fflush(stdout);
        });
        QTimer::singleShot(800, countdown, [countdown, clock] {
            clock->start();
            QMetaObject::invokeMethod(countdown, "startOnScreenNamed", Q_ARG(QVariant, QGuiApplication::primaryScreen()->name()));
        });
        QTimer::singleShot(1300, countdown, [countdown, file] { countdown->grabWindow().save(file); });
        QTimer::singleShot(6000, &app, [] { QCoreApplication::exit(1); });
    } else if (parser.isSet(hotkeyTestOption) && !engine.rootObjects().isEmpty()) {
        auto* record = engine.rootObjects().constFirst()->findChild<canawesome::app::GlobalShortcut*>(QStringLiteral("recordHotkey"));
        if (record == nullptr) return 1;
        // Linux binds through the portal asynchronously, so the state is printed when the test ends.
        auto printRecord = [record] {
            std::printf("record hotkey %s: %s\n", record->sequence().toUtf8().constData(), record->registered() ? "registered" : "not registered");
        };
        auto* tray = engine.rootObjects().constFirst()->findChild<canawesome::app::RecordTray*>(QStringLiteral("tray"));
        std::printf("tray icon: %s\n", tray == nullptr ? "missing" : !tray->available() ? "no tray on this desktop" : tray->visible() ? "shown" : "hidden");
        auto* spare = new canawesome::app::GlobalShortcut(&app);
        spare->setDescription(QStringLiteral("Hotkey test"));
        spare->setSequence(QStringLiteral("Ctrl+Shift+F24"));
        QObject::connect(spare, &canawesome::app::GlobalShortcut::activated, &app, [printRecord] {
            printRecord();
            std::printf("Ctrl+Shift+F24 arrived\n");
            std::fflush(stdout);
            QCoreApplication::exit(0);
        });
        QTimer::singleShot(500, &app, [] {
#ifdef _WIN32
            // Pressed system-wide, as another application having focus would see it.
            INPUT in[6]{};
            const WORD keys[3] = {VK_CONTROL, VK_SHIFT, VK_F24};
            for (int i = 0; i < 3; ++i) {
                in[i].type = INPUT_KEYBOARD;
                in[i].ki.wVk = keys[i];
                in[5 - i].type = INPUT_KEYBOARD;
                in[5 - i].ki.wVk = keys[i];
                in[5 - i].ki.dwFlags = KEYEVENTF_KEYUP;
            }
            SendInput(6, in, sizeof(INPUT));
#endif
            // Linux: no app may press keys for another on Wayland; the desktop's portal sends the activation
            // (scripts/test-portal-shortcuts.py stands in for one).
        });
        QTimer::singleShot(3000, &app, [printRecord] {
            printRecord();
            std::printf("Ctrl+Shift+F24 did not arrive\n");
            std::fflush(stdout);
            QCoreApplication::exit(1);
        });
    } else if (parser.isSet(regionTestOption) && !engine.rootObjects().isEmpty()) {
        auto* picker = engine.rootObjects().constFirst()->findChild<QQuickWindow*>(QStringLiteral("regionPicker"));
        if (picker == nullptr) return 1;
        const QString file = parser.value(regionTestOption);
        QTimer::singleShot(800, picker, [picker] {
            QMetaObject::invokeMethod(picker, "openOnScreenNamed", Q_ARG(QVariant, QGuiApplication::primaryScreen()->name()));
        });
        QTimer::singleShot(1600, picker, [picker] { picker->setProperty("selection", QRectF(200, 150, 640, 360)); });
        QTimer::singleShot(2400, picker, [picker, file] {
            picker->grabWindow().save(file);
            QVariant value;
            QMetaObject::invokeMethod(picker, "accept", Q_RETURN_ARG(QVariant, value));
            if (value.canConvert<QJSValue>()) value = value.value<QJSValue>().toVariant();
            const QVariantList r = value.toList();
            QStringList parts;
            for (const QVariant& v : r) parts << v.toString();
            std::printf("region %s (screen device pixel ratio %.2f)\n", parts.join(QLatin1Char(',')).toUtf8().constData(),
                        QGuiApplication::primaryScreen()->devicePixelRatio());
            std::fflush(stdout);
            QCoreApplication::exit(r.size() == 4 ? 0 : 1);
        });
    } else if (parser.isSet(recordOption) && !engine.rootObjects().isEmpty()) {
        auto* rec = engine.rootObjects().constFirst()->findChild<canawesome::app::RecorderController*>(QStringLiteral("recorder"));
        auto* project = engine.rootObjects().constFirst()->findChild<canawesome::app::ProjectController*>(QStringLiteral("project"));
        if (rec == nullptr || project == nullptr) return 1;
        const int ms = static_cast<int>(parser.value(recordOption).toDouble() * 1000);
        const QString grab = parser.value(grabOption);
        // Started and stopped through the command bus (record.start / record.stop), as an agent would.
        QTimer::singleShot(1000, rec, [rec, project, ms, grab] {
            QVariantList mics;
            for (const QVariant& m : rec->microphones()) {
                if (m.toMap().value(QStringLiteral("isDefault")).toBool()) mics << m.toMap().value(QStringLiteral("id"));
            }
            int display = 0;
            for (const QVariant& d : rec->displays()) {
                if (d.toMap().value(QStringLiteral("label")).toString().contains(QStringLiteral(", main"))) {
                    display = d.toMap().value(QStringLiteral("index")).toInt();
                }
            }
            if (!project->run(QStringLiteral("record.start"), {{QStringLiteral("target"), QStringLiteral("display")},
                                                                {QStringLiteral("display"), display},
                                                                {QStringLiteral("fps"), 60},
                                                                {QStringLiteral("microphones"), mics}})
                     .isValid()) {
                std::fprintf(stderr, "%s\n", project->error().toUtf8().constData());
                QCoreApplication::exit(1);
                return;
            }
            const bool refused = !project->run(QStringLiteral("record.start")).isValid();
            std::printf("second record.start refused: %s (%s)\n", refused ? "yes" : "no", project->error().toUtf8().constData());
            if (!grab.isEmpty()) {
                QTimer::singleShot(ms / 2, rec, [grab] {
                    for (QWindow* w : QGuiApplication::topLevelWindows()) {
                        if (auto* qw = qobject_cast<QQuickWindow*>(w)) qw->grabWindow().save(grab);
                    }
                });
            }
            QObject::connect(rec, &canawesome::app::RecorderController::recordingChanged, rec, [rec, project] {
                if (rec->recording()) return;
                std::printf("%s\n", rec->message().toUtf8().constData());
                for (const QVariant& t : rec->tracks()) {
                    const auto m = t.toMap();
                    std::printf("  %s %s: %llu frames, %llu dropped, peak %.1f dB\n", m.value(QStringLiteral("kind")).toString().toUtf8().constData(),
                                m.value(QStringLiteral("title")).toString().toUtf8().constData(), m.value(QStringLiteral("frames")).toULongLong(),
                                m.value(QStringLiteral("dropped")).toULongLong(), m.value(QStringLiteral("peakDb")).toDouble());
                }
                std::fflush(stdout);
                // After the page has put the recording on the timeline (recordingFinished, emitted next).
                QTimer::singleShot(0, project, [project] {
                    const auto clips = project->clips();
                    std::printf("timeline: %lld clip(s), %.2f s, undo \"%s\"\n", static_cast<long long>(clips.size()), project->duration(),
                                project->undoText().toUtf8().constData());
                    std::fflush(stdout);
                    QCoreApplication::exit(clips.size() == 1 ? 0 : 1);
                });
            });
            QTimer::singleShot(ms, rec, [rec, project] {
                project->run(QStringLiteral("record.stop"));
                std::printf("stop returned while saving: %s\n", rec->saving() ? "yes" : "no");
            });
        });
    } else if (parser.isSet(deckTestOption) && !engine.rootObjects().isEmpty()) {
        QObject* root = engine.rootObjects().constFirst();
        auto* rec = root->findChild<canawesome::app::RecorderController*>(QStringLiteral("recorder"));
        auto* project = root->findChild<canawesome::app::ProjectController*>(QStringLiteral("project"));
        auto* deck = root->findChild<QQuickWindow*>(QStringLiteral("controlDeck"));
        auto* page = root->findChild<QObject*>(QStringLiteral("recorderPage"));
        auto* main = qobject_cast<QWindow*>(root);
        if (rec == nullptr || project == nullptr || deck == nullptr || page == nullptr || main == nullptr) return 1;
        const QDir folder(parser.value(deckTestOption));
        QDir().mkpath(folder.absolutePath());
        // Each step runs `wait` ms after the one before it; a step returning false ends the test as failed.
        struct Step {
            int wait;
            std::function<bool()> run;
        };
        auto say = [](const char* what, bool ok) {
            std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
            std::fflush(stdout);
            return ok;
        };
        auto grab = [deck, folder, say](const char* name) {
            return say(name, deck->isVisible() && deck->grabWindow().save(folder.filePath(QString::fromLatin1(name))));
        };
        // The recording as Record starts it with the deck picked: the deck takes the window's place.
        auto startOnPage = [rec, page]() {
            QVariantMap config{{QStringLiteral("target"), QStringLiteral("display")}, {QStringLiteral("fps"), 30},
                               {QStringLiteral("systemAudio"), true}, {QStringLiteral("format"), QStringLiteral("mkv")}};
            QVariantList mics;
            for (const QVariant& m : rec->microphones())
                if (m.toMap().value(QStringLiteral("isDefault")).toBool()) mics << m.toMap().value(QStringLiteral("id"));
            config.insert(QStringLiteral("microphones"), mics);
            page->setProperty("whileRecording", QStringLiteral("deck"));
            QMetaObject::invokeMethod(page, "begin", Q_ARG(QVariant, config));
            return rec->recording();
        };
        // The same with the window kept open and the screen picked to start off, on the Record strip.
        auto startOpen = [rec, page]() {
            QVariantMap config{{QStringLiteral("target"), QStringLiteral("display")}, {QStringLiteral("fps"), 30},
                               {QStringLiteral("format"), QStringLiteral("mkv")}};
            page->setProperty("whileRecording", QStringLiteral("open"));
            QMetaObject::invokeMethod(page, "setStartOff", Q_ARG(QVariant, QStringLiteral("screen")), Q_ARG(QVariant, true));
            QMetaObject::invokeMethod(page, "begin", Q_ARG(QVariant, config));
            QMetaObject::invokeMethod(page, "setStartOff", Q_ARG(QVariant, QStringLiteral("screen")), Q_ARG(QVariant, false));
            return rec->recording();
        };
        auto grabMain = [main, folder, say](const char* name) {
            auto* quick = qobject_cast<QQuickWindow*>(main);
            return say(name, quick != nullptr && main->isVisible() && quick->grabWindow().save(folder.filePath(QString::fromLatin1(name))));
        };
        auto start = [rec, project, deck](double replay) {
            QVariantList mics;
            for (const QVariant& m : rec->microphones())
                if (m.toMap().value(QStringLiteral("isDefault")).toBool()) mics << m.toMap().value(QStringLiteral("id"));
            int display = 0;
            for (const QVariant& d : rec->displays())
                if (d.toMap().value(QStringLiteral("label")).toString().contains(QStringLiteral(", main")))
                    display = d.toMap().value(QStringLiteral("index")).toInt();
            const bool ok = project->run(QStringLiteral("record.start"), {{QStringLiteral("target"), QStringLiteral("display")},
                                                                          {QStringLiteral("display"), display},
                                                                          {QStringLiteral("fps"), 30},
                                                                          {QStringLiteral("microphones"), mics},
                                                                          {QStringLiteral("systemAudio"), true},
                                                                          {QStringLiteral("replay"), replay}})
                                .isValid();
            deck->setProperty("screenLabel", QStringLiteral("Display %1").arg(display + 1));
            deck->setVisible(ok);
            return ok;
        };
        auto stopped = [rec] { return !rec->recording() && !rec->saving(); };
        auto steps = std::make_shared<std::vector<Step>>(std::vector<Step>{
            {1000, [startOpen, say] { return say("Record with the window kept open", startOpen()); }},
            {1500, [rec, main, grabMain, say] {
                 const QVariantList tracks = rec->tracks();
                 return say("the window stays open", main->isVisible())
                        && say("the screen started off", !tracks.isEmpty() && !tracks.constFirst().toMap().value(QStringLiteral("on")).toBool())
                        && grabMain("strip-recording.png");
             }},
            {100, [rec, say] { rec->stop(); return say("stopped from the strip", true); }},
            {3000, [stopped, say] { return say("closed", stopped()); }},
            {1000, [startOnPage, say] { return say("Record with the deck picked", startOnPage()); }},
            {1500, [grab, main, say] { return say("the deck replaces the window", !main->isVisible()) && grab("deck-recording.png"); }},
            {100, [project, rec, say] {
                 // The microphone, after the screen: turned down to half.
                 return say("record.volume microphone half", project->run(QStringLiteral("record.volume"), {{QStringLiteral("index"), 1}, {QStringLiteral("volume"), 0.5}}).isValid())
                        && say("its volume shows half", std::abs(rec->tracks().value(1).toMap().value(QStringLiteral("volume")).toDouble() - 0.5) < 0.01);
             }},
            {600, [grab] { return grab("deck-volume.png"); }},
            {100, [project, say] {
                 return say("record.track screen off", project->run(QStringLiteral("record.track"), {{QStringLiteral("index"), 0}, {QStringLiteral("on"), false}}).isValid());
             }},
            {100, [project, say] {
                 return say("record.track microphone off", project->run(QStringLiteral("record.track"), {{QStringLiteral("index"), 1}, {QStringLiteral("on"), false}}).isValid());
             }},
            {600, [grab] { return grab("deck-sources-off.png"); }},
            {100, [project, say] { return say("record.pause", project->run(QStringLiteral("record.pause")).isValid()); }},
            {600, [grab] { return grab("deck-paused.png"); }},
            {100, [deck] { return deck->setProperty("roomAcross", 420.0); }},
            {600, [grab, deck, say] { return say("two lines on a narrow screen", deck->property("twoLines").toBool()) && grab("deck-two-lines.png"); }},
            {100, [deck] { return deck->setProperty("roomAcross", QGuiApplication::primaryScreen()->availableGeometry().width()); }},
            {300, [deck, say] { return say("one line again on a wide screen", !deck->property("twoLines").toBool()); }},
            {100, [page, say] { return say("Stop and edit", QMetaObject::invokeMethod(page, "stopAndEdit")); }},
            {3000, [stopped, main, deck, project, say] {
                 return say("closed", stopped()) && say("the window is back and the deck gone", main->isVisible() && !deck->isVisible())
                        && say("the recording is on the timeline to edit", !project->clips().isEmpty());
             }},
            {100, [project, rec, say] {
                 // The other places "When I stop" can put a recording: the beginning (the rest moves later),
                 // the cursor, and the Collected Media only.
                 const double before = project->duration();
                 const bool atStart = !project->placeRecording(rec->lastFile(), QStringLiteral("start")).isEmpty();
                 const double afterStart = project->duration();
                 const bool cursor = !project->placeRecording(rec->lastFile(), QStringLiteral("cursor"), 0.5).isEmpty();
                 const double afterCursor = project->duration();
                 const bool media = !project->placeRecording(rec->lastFile(), QStringLiteral("media")).isEmpty();
                 return say("a recording at the beginning moves the rest later", atStart && afterStart > before + 0.5)
                        && say("a recording at the cursor moves the rest later", cursor && afterCursor > afterStart + 0.5)
                        && say("Collected Media leaves the timeline as it is", media && std::abs(project->duration() - afterCursor) < 0.01);
             }},
            {500, [start, say] { return say("record.start replay", start(15)); }},
            {800, [grab] { return grab("deck-replay.png"); }},
            {2500, [project, say] { return say("record.save-replay", project->run(QStringLiteral("record.save-replay")).isValid()); }},
            {3000, [grab, rec, say] { return say("replay saved by command", rec->replaysSaved() == 1 && rec->lastReplayTrigger() == QStringLiteral("command")) && grab("deck-replay-saved.png"); }},
            {100, [rec, say] {
                 // Delay next (5 s by default) holds the clapperboard after a save.
                 return say("Delay next refuses a save right after one", rec->replayDelay() >= 4 && !rec->saveReplay(QStringLiteral("deck"))
                                                                          && rec->replayReadyAt() > QDateTime::currentMSecsSinceEpoch());
             }},
            {100, [project, say] { return say("record.stop replay", project->run(QStringLiteral("record.stop")).isValid()); }},
            {2500, [stopped, rec, say] {
                 return say("replay closed", stopped()) && say("Stop after a save adds no second replay", rec->replaysSaved() == 1);
             }},
            // Stopping an instant replay that saved nothing keeps its last stretch instead of losing the run.
            {500, [start, say] { return say("record.start replay, saved by nothing", start(15)); }},
            {3000, [project, rec, say] {
                 const qsizetype clips = project->clips().size();
                 rec->setProperty("clipsBeforeStop", clips);
                 return say("record.stop replay with none saved", project->run(QStringLiteral("record.stop")).isValid());
             }},
            {3000, [stopped, rec, project, main, say] {
                 const QString kept = rec->lastFile();
                 return say("replay closed", stopped())
                        && say("Stop kept the last stretch", rec->replaysSaved() == 1 && rec->lastReplayTrigger() == QStringLiteral("stop")
                                                                 && QFileInfo(kept).fileName().startsWith(QStringLiteral("Replay ")) && QFileInfo(kept).size() > 0)
                        && say("and placed it", project->hasMedia(kept)
                                                    && project->clips().size() > rec->property("clipsBeforeStop").toLongLong())
                        && say("the window is back on the Editor tab", main->isVisible() && main->findChild<QObject*>(QStringLiteral("mainTabs")) != nullptr
                                                                            && main->findChild<QObject*>(QStringLiteral("mainTabs"))->property("currentIndex").toInt() == 1);
             }},
            // The Record strip in Instant Replay Mode: Start with the clapperboard beside it, then the clapperboard
            // dimmed under the Delay next count after a save.
            {500, [page, main, say] {
                 QObject* box = page->findChild<QObject*>(QStringLiteral("replayBox"));
                 QObject* clapper = page->findChild<QObject*>(QStringLiteral("saveReplayButton"));
                 if (box != nullptr) box->setProperty("checked", true);
                 if (QObject* tabs = main->findChild<QObject*>(QStringLiteral("mainTabs"))) tabs->setProperty("currentIndex", 0);
                 return say("the clapperboard shows beside Start", box != nullptr && clapper != nullptr && clapper->property("visible").toBool());
             }},
            {800, [grabMain] { return grabMain("strip-replay-idle.png"); }},
            {100, [start, say] { return say("record.start replay on the strip", start(15)); }},
            {2500, [rec, say] { return say("the clapperboard saves", rec->saveReplay(QStringLiteral("button"))); }},
            {1200, [page, grabMain, say] {
                 QObject* wait = page->findChild<QObject*>(QStringLiteral("replayWait"));
                 // A screen that dropped frames says how many, inside its button (set here: this one keeps up).
                 // Repeater delegates are found through the item tree, not QObject children.
                 std::function<QQuickItem*(QQuickItem*)> find = [&find](QQuickItem* item) -> QQuickItem* {
                     if (item->objectName() == QStringLiteral("stripSource_0")) return item;
                     for (QQuickItem* c : item->childItems())
                         if (QQuickItem* f = find(c)) return f;
                     return nullptr;
                 };
                 QQuickItem* screen = qobject_cast<QQuickItem*>(page) ? find(qobject_cast<QQuickItem*>(page)) : nullptr;
                 if (screen != nullptr) screen->setProperty("dropped", 12);
                 return say("the seconds left show over it", wait != nullptr && wait->property("visible").toBool())
                        && say("dropped frames show in the screen's button", screen != nullptr && screen->property("showsDropped").toBool())
                        && grabMain("strip-replay-wait.png");
             }},
            {100, [rec, say] { rec->stop(); return say("stopped", true); }},
            {3000, [stopped, rec, page, say] {
                 QObject* box = page->findChild<QObject*>(QStringLiteral("replayBox"));
                 if (box != nullptr) box->setProperty("checked", false);
                 return say("closed", stopped()) && say("a saved replay means Stop keeps no other", rec->lastReplayTrigger() == QStringLiteral("button"));
             }},
        });
        auto next = std::make_shared<std::function<void(std::size_t)>>();
        *next = [steps, next, root](std::size_t i) {
            if (i >= steps->size()) {
                QCoreApplication::exit(0);
                return;
            }
            QTimer::singleShot((*steps)[i].wait, root, [steps, next, i] {
                if (!(*steps)[i].run()) {
                    QCoreApplication::exit(1);
                    return;
                }
                (*next)(i + 1);
            });
        };
        (*next)(0);
    } else if (parser.isSet(prompterTestOption) && !engine.rootObjects().isEmpty()) {
        QObject* root = engine.rootObjects().constFirst();
        auto* project = root->findChild<canawesome::app::ProjectController*>(QStringLiteral("project"));
        auto* page = root->findChild<QObject*>(QStringLiteral("recorderPage"));
        auto* prompter = root->findChild<QQuickWindow*>(QStringLiteral("teleprompterWindow"));
        auto* main = qobject_cast<QQuickWindow*>(root);
        if (project == nullptr || page == nullptr || prompter == nullptr || main == nullptr) {
            std::printf("teleprompter not found\n");
            return 1;
        }
        const QDir folder(parser.value(prompterTestOption));
        QDir().mkpath(folder.absolutePath());
        auto say = [](const char* what, bool ok) {
            std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
            std::fflush(stdout);
            return ok;
        };
        const QString scriptFile = folder.filePath(QStringLiteral("script.md"));
        {
            QFile f(scriptFile);
            if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return 1;
            QByteArray text = "# Welcome\n\nHello, and **welcome** to this demo of CanAwesome.\n\n";
            for (int i = 1; i <= 40; ++i) text += "Line " + QByteArray::number(i) + " of the script, read at an easy pace.\n";
            f.write(text);
        }
        QTimer::singleShot(1500, root, [=] {
            bool ok = true;
            canawesome::app::Teleprompter helper;
            const QString text = helper.readScript(QUrl::fromLocalFile(scriptFile));
            ok &= say("read the Markdown script", text.startsWith(QStringLiteral("Welcome\n\nHello, and welcome")));
            const QVariantMap changes{{QStringLiteral("script"), text}, {QStringLiteral("scriptName"), QStringLiteral("script.md")}};
            QMetaObject::invokeMethod(page, "setPrompter", Q_ARG(QVariant, QVariant(changes)));
            ok &= say("the script is in the project", project->teleprompter().value(QStringLiteral("script")).toString() == text);
            QMetaObject::invokeMethod(prompter, "rehearse", Q_ARG(QVariant, 0));
            ok &= say("the rehearsal shows the window", prompter->isVisible());
            if (!ok) QCoreApplication::exit(1);
        });
        QTimer::singleShot(4500, root, [=] {
            bool ok = say("it scrolls and times the read", prompter->property("playing").toBool() && prompter->property("elapsed").toDouble() > 2.0);
            std::printf("kept out of recordings: %s\n", prompter->property("excluded").toBool() ? "yes" : "no");
            ok &= say("prompter picture", prompter->grabWindow().save(folder.filePath(QStringLiteral("prompter.png"))));
            QMetaObject::invokeMethod(prompter, "stopRehearsal");
            prompter->setX(prompter->x() + 40);
            if (!ok) QCoreApplication::exit(1);
        });
        QTimer::singleShot(5500, root, [=] {
            const QVariantMap kept = project->teleprompter();
            bool ok = say("the project keeps where it moved", kept.value(QStringLiteral("x")).toInt() == prompter->x());
            ok &= say("record tab picture", main->grabWindow().save(folder.filePath(QStringLiteral("record-tab.png"))));
            if (!ok) QCoreApplication::exit(1);
            prompter->setProperty("testX", prompter->x());
            QMetaObject::invokeMethod(prompter, "toggleFullScreen");
        });
        QTimer::singleShot(7000, root, [=] {
            const QRect screen = prompter->screen()->geometry();
            bool ok = say("F11 fills the display it is on", prompter->property("fullScreen").toBool() && prompter->width() == screen.width());
            ok &= say("the project keeps full screen", project->teleprompter().value(QStringLiteral("fullScreen")).toBool());
            ok &= say("full screen picture", prompter->grabWindow().save(folder.filePath(QStringLiteral("prompter-full.png"))));
            if (!ok) QCoreApplication::exit(1);
            QMetaObject::invokeMethod(prompter, "toggleFullScreen");
        });
        QTimer::singleShot(8500, root, [=] {
            bool ok = say("back to the window where it was", !prompter->property("fullScreen").toBool() && prompter->x() == prompter->property("testX").toInt());
            ok &= say("the project keeps the window", !project->teleprompter().value(QStringLiteral("fullScreen")).toBool()
                                                         && project->teleprompter().value(QStringLiteral("x")).toInt() == prompter->x());
            QCoreApplication::exit(ok ? 0 : 1);
        });
    } else if (parser.isSet(grabOption) && preview != nullptr) {
        const QString file = parser.value(grabOption);
        const double at = parser.value(atOption).toDouble();
        QTimer::singleShot(1500, preview, [preview, at] { preview->seek(at); });
        QTimer::singleShot(3000, preview, [preview, file] {
            const bool saved = preview->window() != nullptr && preview->window()->grabWindow().save(file);
            QCoreApplication::exit(saved ? 0 : 1);
        });
    }
    return QGuiApplication::exec();
}
