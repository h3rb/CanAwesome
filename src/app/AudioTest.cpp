// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "AudioTest.hpp"

#include "AudioEditor.hpp"
#include "ProjectController.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>

#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <vector>

namespace canawesome::app {

void startAudioTest(QQuickWindow* window, const QString& folder)
{
    auto* audioWindow = window->findChild<QQuickWindow*>(QStringLiteral("audioEditorWindow"));
    auto* editor = audioWindow != nullptr ? audioWindow->findChild<AudioEditor*>(QStringLiteral("audioEditor")) : nullptr;
    auto* project = window->findChild<ProjectController*>(QStringLiteral("project"));
    if (audioWindow == nullptr || editor == nullptr || project == nullptr) {
        std::fprintf(stderr, "audio test: the audio editor is missing\n");
        QCoreApplication::exit(1);
        return;
    }
    if (!folder.isEmpty()) QDir().mkpath(folder);
    auto failures = std::make_shared<int>(0);
    const auto check = [failures](const QString& step, bool ok, const QString& detail = {}) {
        if (!ok) ++*failures;
        std::printf("%-58s %s%s%s\n", step.toUtf8().constData(), ok ? "ok" : "FAILED", detail.isEmpty() ? "" : "  ",
                    detail.toUtf8().constData());
        std::fflush(stdout);
    };
    const auto grab = [audioWindow, folder](const char* name) {
        if (!folder.isEmpty()) audioWindow->grabWindow().save(QDir(folder).filePath(QString::fromLatin1(name)));
    };
    // Media files go to a folder of the test's own; the setting is put back at the end.
    auto temp = std::make_shared<QTemporaryDir>();
    const QVariant folderWas = QSettings().value(QStringLiteral("recorder/folder"));
    QSettings().setValue(QStringLiteral("recorder/folder"), temp->path());

    const double rate = 48000;
    using Step = std::function<void()>;
    auto steps = std::make_shared<std::vector<Step>>();
    auto frames0 = std::make_shared<double>(0);

    steps->push_back([=] {
        // Open it the way a person does from the media palette.
        QObject* openButton = window->findChild<QObject*>(QStringLiteral("openSoundEditor"));
        if (openButton != nullptr) QMetaObject::invokeMethod(openButton, "clicked");
        check(QStringLiteral("Open Sound Editor in the media palette opens the audio editor"),
              openButton != nullptr && audioWindow->isVisible());
        editor->newSound(48000, 2);
        check(QStringLiteral("the audio editor opens on a new, empty sound"), audioWindow->isVisible() && editor->frames() == 0);
    });
    steps->push_back([=] {
        editor->applyEffect(QStringLiteral("click"), {{QStringLiteral("bpm"), 120}, {QStringLiteral("beats"), 16}});
        editor->select(0, 0);
        QMetaObject::invokeMethod(audioWindow, "zoomFit");
        check(QStringLiteral("a click track: 16 beats at 120 BPM is 8 s"), std::abs(editor->duration() - 8.0) < 0.01,
              QString::number(editor->duration()));
    });
    steps->push_back([=] {
        editor->detectBeats(0.5, 60, 200);
        check(QStringLiteral("beats found at 120 BPM"), std::abs(editor->bpm() - 120) < 2, QString::number(editor->bpm()));
        check(QStringLiteral("a beat for each click"), std::abs(editor->beats().size() - 16) <= 1, QString::number(editor->beats().size()));
        grab("audio-beats.png");
    });
    steps->push_back([=] {
        editor->selectBeat(2.2 * rate, 2);
        const double len = (editor->selectionEnd() - editor->selectionStart()) / rate;
        check(QStringLiteral("a double-click selects a bar of two beats (1 s)"), std::abs(len - 1.0) < 0.03, QString::number(len));
        *frames0 = editor->frames();
        editor->cut();
        check(QStringLiteral("cut takes the bar out"), std::abs(editor->frames() - (*frames0 - rate)) < 0.03 * rate);
        check(QStringLiteral("the beats after the cut move with the sound"), std::abs(editor->beats().size() - 14) <= 1,
              QString::number(editor->beats().size()));
    });
    steps->push_back([=] {
        editor->setCursor(0);
        editor->paste();
        check(QStringLiteral("paste puts it back at the start"), std::abs(editor->frames() - *frames0) < 2);
        editor->undo();
        editor->undo();
        check(QStringLiteral("undo twice: as it was"), editor->frames() == *frames0 && editor->canRedo());
    });
    steps->push_back([=] {
        editor->select(2 * rate, 6 * rate);
        const bool ok = editor->applyEffect(QStringLiteral("reverb"), {{QStringLiteral("room"), 80}});
        check(QStringLiteral("reverb on the selection"), ok && editor->frames() == *frames0, editor->error());
        editor->setCursor(editor->frames());
        editor->applyEffect(QStringLiteral("tone"), {{QStringLiteral("freq"), 440}, {QStringLiteral("seconds"), 1.5}});
        check(QStringLiteral("a tone goes in at the cursor"), std::abs(editor->frames() - (*frames0 + 1.5 * rate)) < 2);
        editor->select(0, 2 * rate);
        QMetaObject::invokeMethod(audioWindow, "zoomFit");
        grab("audio-editor.png");
    });
    steps->push_back([=] {
        QMetaObject::invokeMethod(audioWindow, "zoomSelection");
        grab("audio-zoomed.png");
        editor->select(0.5 * rate, 0.5 * rate + 200);
        QMetaObject::invokeMethod(audioWindow, "zoomSelection");
        grab("audio-samples.png");
        check(QStringLiteral("zoomed in to single samples"), audioWindow->property("fpp").toDouble() < 1.0,
              QString::number(audioWindow->property("fpp").toDouble()));
        QMetaObject::invokeMethod(audioWindow, "zoomFit");
        editor->refreshSources();
    });
    steps->push_back([=] {
        const QStringList cams{QStringLiteral("HD Pro Webcam C920")};
        const auto kind = [&](const char* name, bool system = false) { return AudioEditor::sourceKind(QString::fromLatin1(name), system, cams); };
        check(QStringLiteral("sources are told apart by kind"),
              kind("Speakers (Realtek(R) Audio)", true) == QStringLiteral("speakers") && kind("Stereo Mix (Realtek(R) Audio)") == QStringLiteral("mix")
                  && kind("Monitor of Built-in Audio") == QStringLiteral("mix") && kind("Line In (Realtek(R) Audio)") == QStringLiteral("input")
                  && kind("CABLE Output (VB-Audio Virtual Cable)") == QStringLiteral("input")
                  && kind("Microphone (Yeti Stereo Microphone)") == QStringLiteral("mic") && kind("Microphone Array (Intel)") == QStringLiteral("mic")
                  && kind("Microphone (HD Pro Webcam C920)") == QStringLiteral("webcam") && kind("Microphone (BRIO 300)") == QStringLiteral("webcam"));
        bool ordered = true;
        int last = -1;
        static const QStringList order{QStringLiteral("speakers"), QStringLiteral("mix"), QStringLiteral("input"), QStringLiteral("mic"), QStringLiteral("webcam")};
        for (const QVariant& v : editor->sources()) {
            const int k = static_cast<int>(order.indexOf(v.toMap().value(QStringLiteral("kind")).toString()));
            ordered = ordered && k >= last;
            last = k;
        }
        check(QStringLiteral("sources are listed speakers and mixes first, webcams last"), ordered);
    });
    // The Sources and Beats tabs of the side panel, for the pictures.
    for (int tab : {0, 2}) {
        steps->push_back([=] {
            QObject* tabs = audioWindow->findChild<QObject*>(QStringLiteral("audioPanelTabs"));
            if (tabs != nullptr) tabs->setProperty("currentIndex", tab);
        });
        steps->push_back([=] { grab(tab == 0 ? "audio-sources-tab.png" : "audio-beats-tab.png"); });
    }
    steps->push_back([=] {
        QObject* tabs = audioWindow->findChild<QObject*>(QStringLiteral("audioPanelTabs"));
        if (tabs != nullptr) tabs->setProperty("currentIndex", 1);
        QObject* list = audioWindow->findChild<QObject*>(QStringLiteral("audioEffectList"));
        QObject* panel = list != nullptr ? list->parent() : nullptr;
        if (panel != nullptr) panel->setProperty("currentId", QStringLiteral("compressor"));
    });
    steps->push_back([=] { grab("audio-effect-settings.png"); });
    steps->push_back([=] {
        audioWindow->setProperty("note", QString());
        QMetaObject::invokeMethod(audioWindow, "saveToMedia", Q_ARG(QVariant, false));
        bool inMedia = false;
        QString path;
        for (const QVariant& v : project->mediaFiles()) {
            const QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("path")).toString().startsWith(QDir::fromNativeSeparators(temp->path()))) {
                inMedia = true;
                path = m.value(QStringLiteral("path")).toString();
            }
        }
        check(QStringLiteral("saved to the project's media"), inMedia, path + QStringLiteral(" ") + editor->error());
        check(QStringLiteral("the file is on disk"), !path.isEmpty() && QFileInfo(path).size() > 1000);
        check(QStringLiteral("saving clears the changed mark"), !editor->modified());
    });
    steps->push_back([=] {
        editor->open(QDir(temp->path()).filePath(QStringLiteral("Audio")) + QLatin1Char('/') +
                     QDir(QDir(temp->path()).filePath(QStringLiteral("Audio"))).entryList(QDir::Files).value(0));
        check(QStringLiteral("the saved file opens again"), std::abs(editor->duration() - (*frames0 / rate + 1.5)) < 0.01,
              QString::number(editor->duration()) + QStringLiteral(" ") + editor->error());
        const QStringList slices = editor->saveSlices(QStringLiteral("wav"), 16, 0);
        check(QStringLiteral("no slices before beats are found"), slices.isEmpty());
        editor->detectBeats(0.5, 60, 200);
        const QStringList cut = editor->saveSlices(QStringLiteral("wav"), 16, 0);
        check(QStringLiteral("slices at the beats"), cut.size() >= 15, QString::number(cut.size()));
    });

    auto next = std::make_shared<std::function<void(std::size_t)>>();
    *next = [=](std::size_t k) {
        if (k >= steps->size()) {
            if (folderWas.isValid()) QSettings().setValue(QStringLiteral("recorder/folder"), folderWas);
            else QSettings().remove(QStringLiteral("recorder/folder"));
            audioWindow->setProperty("closeConfirmed", true);
            audioWindow->close();
            std::printf("%s\n", *failures == 0 ? "audio test passed" : "audio test FAILED");
            std::fflush(stdout);
            QCoreApplication::exit(*failures == 0 ? 0 : 1);
            return;
        }
        (*steps)[k]();
        QTimer::singleShot(400, qApp, [next, k] { (*next)(k + 1); });
    };
    QTimer::singleShot(1000, qApp, [next] { (*next)(0); });
}

} // namespace canawesome::app
