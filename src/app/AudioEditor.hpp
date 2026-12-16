// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "canawesome/media/BeatDetect.hpp"
#include "canawesome/media/SoundDocument.hpp"
#include "canawesome/media/SoundFx.hpp"

#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

namespace canawesome::media {
class AudioOutput;
class StreamResampler;
} // namespace canawesome::media
namespace canawesome::capture {
class AudioCapture;
} // namespace canawesome::capture

namespace canawesome::app {

// The audio editor window's model: one sound in memory (media::SoundDocument) with a cursor and a selection,
// playback, recording from several sources at once into the sound at the cursor, effects, beat detection,
// and files in and out. Positions are in frames (samples per channel) at the sound's rate.
//
// Edits stop playback first, so the playback thread only ever reads a sound that is not changing.
class AudioEditor : public QObject {
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(int revision READ revision NOTIFY soundChanged)
    Q_PROPERTY(double frames READ frames NOTIFY soundChanged)
    Q_PROPERTY(int rate READ rate NOTIFY soundChanged)
    Q_PROPERTY(int channels READ channels NOTIFY soundChanged)
    Q_PROPERTY(double duration READ duration NOTIFY soundChanged)
    Q_PROPERTY(QString name READ name NOTIFY fileChanged)
    Q_PROPERTY(QString sourcePath READ sourcePath NOTIFY fileChanged)
    Q_PROPERTY(bool modified READ modified NOTIFY soundChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY soundChanged)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY soundChanged)
    Q_PROPERTY(QString undoText READ undoText NOTIFY soundChanged)
    Q_PROPERTY(QString redoText READ redoText NOTIFY soundChanged)

    Q_PROPERTY(double cursor READ cursor WRITE setCursor NOTIFY selectionChanged)
    Q_PROPERTY(double selectionStart READ selectionStart NOTIFY selectionChanged)
    Q_PROPERTY(double selectionEnd READ selectionEnd NOTIFY selectionChanged)
    Q_PROPERTY(bool hasSelection READ hasSelection NOTIFY selectionChanged)
    Q_PROPERTY(bool hasClipboard READ hasClipboard NOTIFY clipboardChanged)
    // Cuts and deletes blend the two sides over this many milliseconds, so a splice makes no click (0: off).
    Q_PROPERTY(double spliceFadeMs READ spliceFadeMs WRITE setSpliceFadeMs NOTIFY optionsChanged)
    Q_PROPERTY(bool snapToBeats READ snapToBeats WRITE setSnapToBeats NOTIFY optionsChanged)

    Q_PROPERTY(bool playing READ playing NOTIFY playingChanged)
    Q_PROPERTY(bool loop READ loop WRITE setLoop NOTIFY optionsChanged)
    Q_PROPERTY(double playhead READ playhead NOTIFY playheadChanged)
    Q_PROPERTY(bool canPlay READ canPlay CONSTANT)

    Q_PROPERTY(bool recording READ recording NOTIFY recordingChanged)
    Q_PROPERTY(QVariantList sources READ sources NOTIFY sourcesChanged)
    Q_PROPERTY(QVariantList levels READ levels NOTIFY levelsChanged)
    Q_PROPERTY(double recordStart READ recordStart NOTIFY recordingChanged)

    Q_PROPERTY(QVariantList beats READ beats NOTIFY beatsChanged)
    Q_PROPERTY(QVariantList onsets READ onsets NOTIFY beatsChanged)
    Q_PROPERTY(double bpm READ bpm NOTIFY beatsChanged)

    Q_PROPERTY(QVariantList effects READ effects NOTIFY effectsChanged)
    Q_PROPERTY(QVariantList formats READ formats CONSTANT)
    Q_PROPERTY(QString mediaFolder READ mediaFolder CONSTANT)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)

public:
    explicit AudioEditor(QObject* parent = nullptr);
    ~AudioEditor() override;

    [[nodiscard]] const media::SoundDocument& document() const { return doc_; }

    int revision() const { return static_cast<int>(doc_.revision() & 0x7fffffff); }
    double frames() const { return static_cast<double>(doc_.frames()); }
    int rate() const { return doc_.rate(); }
    int channels() const { return doc_.channels(); }
    double duration() const { return doc_.rate() > 0 ? frames() / doc_.rate() : 0; }
    QString name() const { return name_; }
    QString sourcePath() const { return sourcePath_; }
    bool modified() const { return doc_.modified(); }
    bool canUndo() const { return doc_.canUndo() && !recording(); }
    bool canRedo() const { return doc_.canRedo() && !recording(); }
    QString undoText() const { return QString::fromStdString(doc_.undoLabel()); }
    QString redoText() const { return QString::fromStdString(doc_.redoLabel()); }

    double cursor() const { return static_cast<double>(cursor_); }
    void setCursor(double frame);
    double selectionStart() const { return static_cast<double>(selFrom_); }
    double selectionEnd() const { return static_cast<double>(selTo_); }
    bool hasSelection() const { return selTo_ > selFrom_; }
    bool hasClipboard() const;
    double spliceFadeMs() const { return spliceFadeMs_; }
    void setSpliceFadeMs(double ms);
    bool snapToBeats() const { return snap_; }
    void setSnapToBeats(bool on);

    bool playing() const { return output_ != nullptr; }
    bool loop() const { return loop_; }
    void setLoop(bool on);
    double playhead() const { return static_cast<double>(playhead_); }
    bool canPlay() const;

    bool recording() const { return !captures_.empty(); }
    QVariantList sources() const { return sources_; }
    QVariantList levels() const { return levels_; }
    double recordStart() const { return static_cast<double>(recordAt_); }

    QVariantList beats() const;
    QVariantList onsets() const;
    double bpm() const { return beats_.bpm; }

    QVariantList effects() const { return effectList(false); }
    // Every effect as QML reads it ({id, name, group, tip, generator, changesLength, source, params: [{id, name,
    // unit, min, max, value, step, log, choices}]}). forClips: only those a timeline clip can use (no generators,
    // none that change the length).
    static QVariantList effectList(bool forClips);
    QVariantList formats() const;
    QString mediaFolder() const;
    QString error() const { return error_; }
    QString status() const { return status_; }

    // ---- Files ----
    // A new empty sound (rate in Hz, 1 or 2 channels).
    Q_INVOKABLE void newSound(int rate = 48000, int channels = 2);
    // Any sound file FFmpeg reads, or the sound of a video. False and `error` set when it cannot.
    Q_INVOKABLE bool open(const QString& path);
    Q_INVOKABLE bool openUrl(const QUrl& url) { return open(url.toLocalFile()); }
    // Writes the selection (or all, with `selectionOnly` false or no selection) to `path`, in `format` (a
    // formats() id; empty: from the extension). Returns the path written, or "" with `error` set.
    Q_INVOKABLE QString save(const QString& path, const QString& format, int bits, int kbps, bool selectionOnly = false);
    Q_INVOKABLE QString saveUrl(const QUrl& url, const QString& format, int bits, int kbps, bool selectionOnly = false)
    {
        return save(url.toLocalFile(), format, bits, kbps, selectionOnly);
    }
    // A new file in the media folder named after the sound, for the project's Media palette. Returns its path.
    Q_INVOKABLE QString saveToMedia(const QString& format, int bits, int kbps, bool selectionOnly = false);
    // Cuts the sound at every beat (or the selection's beats) and saves each piece to the media folder:
    // loops and one-shots for a game. Returns the paths.
    Q_INVOKABLE QStringList saveSlices(const QString& format, int bits, int kbps);
    // An unused file name in the media folder: "<name>.<ext>", "<name> 2.<ext>", ...
    Q_INVOKABLE QString freeMediaPath(const QString& base, const QString& extension) const;

    // ---- Selection ----
    Q_INVOKABLE void select(double from, double to);
    Q_INVOKABLE void selectAll();
    Q_INVOKABLE void selectNone();
    // The beat nearest `frame` when snapping is on (within `slackFrames`), else `frame`.
    Q_INVOKABLE double snap(double frame, double slackFrames) const;
    // Selects from the beat at or before `frame` to the next beat (a bar with `beats` beats).
    Q_INVOKABLE void selectBeat(double frame, int beats = 1);

    // ---- Edits (each one undo step) ----
    Q_INVOKABLE void cut();
    Q_INVOKABLE void copy();
    Q_INVOKABLE void paste(); // over the selection, or at the cursor
    Q_INVOKABLE void mixPaste(); // the clipboard mixed over what is at the cursor
    Q_INVOKABLE void deleteSelection();
    Q_INVOKABLE void crop(); // keeps only the selection
    Q_INVOKABLE void silence();
    Q_INVOKABLE void duplicate(); // the selection again, right after it
    Q_INVOKABLE void setFormat(int rate, int channels);
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();

    // ---- Effects ----
    // Runs effect `id` on the selection (all when nothing is selected); a generator goes in at the cursor
    // or in place of the selection.
    Q_INVOKABLE bool applyEffect(const QString& id, const QVariantMap& params);
    // Plays the selection (at most 15 s) through the effect, without changing anything.
    Q_INVOKABLE bool previewEffect(const QString& id, const QVariantMap& params);

    // ---- Beats ----
    Q_INVOKABLE void detectBeats(double sensitivity = 0.5, double minBpm = 60, double maxBpm = 200);
    Q_INVOKABLE void clearBeats();

    // ---- Playback ----
    Q_INVOKABLE void play();      // from the cursor (the selection, when there is one)
    Q_INVOKABLE void playFrom(double frame);
    Q_INVOKABLE void stop();      // stops; the cursor stays
    Q_INVOKABLE void togglePlay();

    // ---- Recording ----
    Q_INVOKABLE void refreshSources();
    // What a sound source is, by its name, for the Sources tab's groups, in their order: "speakers" (what the
    // computer plays), "mix" (a mix such as Stereo Mix or a monitor), "input" (line in, digital, virtual
    // cables), "mic", "webcam" (a camera's microphone: its name has a camera's in it, or says webcam).
    static QString sourceKind(const QString& name, bool system, const QStringList& cameras);
    // Records from every source in `ids` at once into the sound at the cursor: `mode` "insert" pushes what
    // follows later, "replace" writes over it (and over the selection, when there is one). `gains` and
    // `pans` map a source id to dB and to -1 (left) .. 1 (right).
    Q_INVOKABLE bool startRecording(const QStringList& ids, const QString& mode, const QVariantMap& gains, const QVariantMap& pans);
    Q_INVOKABLE void stopRecording();

    Q_INVOKABLE QString timeText(double frame, bool exact = true) const;

signals:
    void soundChanged();
    void fileChanged();
    void selectionChanged();
    void clipboardChanged();
    void optionsChanged();
    void playingChanged();
    void playheadChanged();
    void recordingChanged();
    void sourcesChanged();
    void levelsChanged();
    void beatsChanged();
    void effectsChanged();
    void errorChanged();
    void statusChanged();
    // Asks the view to bring a frame into sight (after an edit, or as the playhead runs off the screen).
    void reveal(double frame);

private:
    struct Source;

    void edited(media::SoundDocument::Span span, bool selectResult);
    void setError(const QString& e);
    void setStatus(const QString& s);
    void clampSelection();
    void pollPlayback();
    void pollRecording();
    void drainSources(bool all);
    media::FxParams toParams(const QString& id, const QVariantMap& params) const;
    std::size_t spliceFrames() const;
    void startOutput(std::shared_ptr<const media::SoundBuffer> preview, std::size_t from, std::size_t to);

    media::SoundDocument doc_;
    QString name_;
    QString sourcePath_;
    std::size_t cursor_ = 0;
    std::size_t selFrom_ = 0;
    std::size_t selTo_ = 0;
    double spliceFadeMs_ = 5;
    bool snap_ = false;
    QString error_;
    QString status_;

    // Playback.
    std::unique_ptr<media::AudioOutput> output_;
    std::shared_ptr<const media::SoundBuffer> preview_; // an effect preview plays this instead of the sound
    std::atomic<std::size_t> pulled_{0};   // next frame the device will be given
    std::size_t playFrom_ = 0;
    std::size_t playTo_ = 0;
    std::atomic<bool> playEnded_{false};
    bool loop_ = false;
    std::size_t playhead_ = 0;
    QTimer playTimer_;

    // Recording.
    std::vector<std::unique_ptr<Source>> captures_;
    QVariantList sources_;
    QVariantList levels_;
    std::size_t recordAt_ = 0;
    std::int64_t originNs_ = -1;  // capture-clock time of output frame 0 of the take
    std::size_t committed_ = 0;    // take frames handed to the document
    std::vector<float> mix_;       // take frames from `committed_` on, mixed so far
    QTimer recordTimer_;

    media::BeatResult beats_;
};

} // namespace canawesome::app
