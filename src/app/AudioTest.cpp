// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "AudioTest.hpp"

#include "AudioEditor.hpp"
#include "ProjectController.hpp"
#include "canawesome/media/AudioMixer.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJSValue>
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
    auto clipId = std::make_shared<QString>();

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
    // Sound effects on a timeline clip: Modifiers lists them, a clip takes them, the mix hears them.
    steps->push_back([=] {
        bool listed = false;
        if (QObject* bar = window->findChild<QObject*>(QStringLiteral("sidebar"))) {
            const QVariant v = bar->property("sections");
            const QVariantList sections = v.canConvert<QJSValue>() ? v.value<QJSValue>().toVariant().toList() : v.toList();
            for (const QVariant& sec : sections) {
                for (const QVariant& item : sec.toMap().value(QStringLiteral("items")).toList()) {
                    const QVariantMap m = item.toMap();
                    listed = listed || (m.value(QStringLiteral("kind")).toString() == QStringLiteral("sound") && m.value(QStringLiteral("effect")).toString() == QStringLiteral("reverb"));
                }
            }
        }
        check(QStringLiteral("Modifiers lists the sound effects (Reverb among them)"), listed);
        bool noGenerators = true;
        for (const QVariant& e : ProjectController::soundEffects())
            noGenerators = noGenerators && !e.toMap().value(QStringLiteral("generator")).toBool() && !e.toMap().value(QStringLiteral("changesLength")).toBool();
        check(QStringLiteral("no generators or length changes among them"), noGenerators && ProjectController::soundEffects().size() > 30,
              QString::number(ProjectController::soundEffects().size()));

        QString media, path;
        for (const QVariant& v : project->mediaFiles()) {
            const QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("path")).toString().startsWith(QDir::fromNativeSeparators(temp->path()))) {
                media = m.value(QStringLiteral("id")).toString();
                path = m.value(QStringLiteral("path")).toString();
            }
        }
        const QVariantMap track = project->run(QStringLiteral("track.add"), {{QStringLiteral("kind"), QStringLiteral("audio")}}).toMap();
        const QVariantMap clip = project->run(QStringLiteral("clip.add"), {{QStringLiteral("track"), track.value(QStringLiteral("id"))},
                                                                         {QStringLiteral("media"), media},
                                                                         {QStringLiteral("start"), 0.0}}).toMap();
        const QString id = clip.value(QStringLiteral("id")).toString();
        project->run(QStringLiteral("clip.add-sound-fx"), {{QStringLiteral("clip"), id}, {QStringLiteral("effect"), QStringLiteral("amplify")},
                                                          {QStringLiteral("params"), QVariantMap{{QStringLiteral("gain"), -20.0}}}});
        QVariantMap sound;
        for (const QVariant& v : project->sounds()) {
            if (v.toMap().value(QStringLiteral("path")).toString() == path) sound = v.toMap();
        }
        const QVariantList fx = sound.value(QStringLiteral("soundFx")).toList();
        check(QStringLiteral("a clip takes a sound effect"), fx.size() == 1 && fx.value(0).toMap().value(QStringLiteral("id")).toString() == QStringLiteral("amplify"),
              id + QStringLiteral(" ") + project->error());

        // The mix of the clip's first 8 s (the click track), as is and with its effect: 20 dB quieter.
        const auto level = [&](bool withFx) {
            media::MixClip c;
            c.path = path.toStdString();
            c.durationNs = 8'000'000'000;
            if (withFx) c.effects = {{"amplify", {{"gain", -20.0}}}};
            media::AudioMixer m({c}, 48000, 2);
            m.seek(0);
            std::vector<float> out(static_cast<std::size_t>(48000) * 8 * 2);
            m.mix(out.data(), 48000 * 8);
            double sum = 0;
            for (float v : out) sum += static_cast<double>(v) * v;
            return std::sqrt(sum / static_cast<double>(out.size()));
        };
        const double plain = level(false), quiet = level(true);
        check(QStringLiteral("the mix hears it (20 dB quieter)"), plain > 0 && std::abs(20 * std::log10(quiet / plain) + 20) < 0.5,
              QString::number(20 * std::log10(quiet / std::max(plain, 1e-12))));
        // Its effects, as the clip's Effects… popup shows them.
        project->run(QStringLiteral("clip.add-sound-fx"), {{QStringLiteral("clip"), id}, {QStringLiteral("effect"), QStringLiteral("reverb")}});
        project->run(QStringLiteral("clip.add-sound-fx"), {{QStringLiteral("clip"), id}, {QStringLiteral("effect"), QStringLiteral("eq10")}});
        if (QObject* strip = window->findChild<QObject*>(QStringLiteral("timeline"))) strip->setProperty("selectedClip", id);
        *clipId = id;
    });
    steps->push_back([=] {
        QObject* pop = window->findChild<QObject*>(QStringLiteral("soundFxEditor"));
        if (pop != nullptr) {
            // Shown over the window's corner for the picture (the editor page cannot be drawn without a GPU).
            auto* button = window->findChild<QQuickItem*>(QStringLiteral("soundFxButton"));
            const QPointF at = button != nullptr ? button->mapToScene(QPointF(0, 0)) : QPointF();
            pop->setProperty("x", 40 - at.x());
            pop->setProperty("y", 60 - at.y());
            QMetaObject::invokeMethod(pop, "open");
        }
        const QVariant chain = pop != nullptr ? pop->property("chain") : QVariant();
        const QVariantList list = chain.canConvert<QJSValue>() ? chain.value<QJSValue>().toVariant().toList() : chain.toList();
        check(QStringLiteral("the selected clip's Effects popup lists its three"), list.size() == 3, QString::number(list.size()));
    });
    steps->push_back([=] {
        if (!folder.isEmpty()) window->grabWindow().save(QDir(folder).filePath(QStringLiteral("audio-clip-effects.png")));
        if (QObject* pop = window->findChild<QObject*>(QStringLiteral("soundFxEditor"))) QMetaObject::invokeMethod(pop, "close");
        const QString id = *clipId;
        project->run(QStringLiteral("clip.set-sound-fx"), {{QStringLiteral("clip"), id}, {QStringLiteral("effects"), QVariantList{}}});
        QString path;
        for (const QVariant& v : project->mediaFiles())
            if (v.toMap().value(QStringLiteral("path")).toString().startsWith(QDir::fromNativeSeparators(temp->path()))) path = v.toMap().value(QStringLiteral("path")).toString();
        bool cleared = false;
        for (const QVariant& v : project->sounds())
            if (v.toMap().value(QStringLiteral("path")).toString() == path) cleared = v.toMap().value(QStringLiteral("soundFx")).toList().isEmpty();
        check(QStringLiteral("and gives them all back"), cleared);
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
