// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "AudioEditor.hpp"

#include "canawesome/capture/Audio.hpp"
#include "canawesome/capture/Camera.hpp"
#include "canawesome/media/AudioOutput.hpp"
#include "canawesome/media/SoundFile.hpp"
#include "canawesome/media/SoundFx.hpp"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace canawesome::app {

namespace {

// The editor's clipboard, shared by every editor window.
std::shared_ptr<media::SoundBuffer>& clipboard()
{
    static std::shared_ptr<media::SoundBuffer> c;
    return c;
}

constexpr std::size_t kMaxPreviewSeconds = 15;

} // namespace

// One device being recorded: packets queue up on its capture thread and are taken, resampled and mixed into
// the take on the UI thread.
struct AudioEditor::Source {
    QString id;
    QString name;
    std::unique_ptr<capture::AudioCapture> capture;
    int inRate = 48000;
    int inChannels = 2;
    float gain = 1;
    float pan = 0;

    struct Chunk {
        std::vector<float> samples;
        std::int64_t timestampNs = 0;
    };
    std::mutex mutex;
    std::vector<Chunk> queue;
    std::atomic<float> peak{0};

    std::unique_ptr<media::StreamResampler> resampler;
    bool anchored = false;
    double pos = 0;               // take frame the next resampled frame lands on
    std::int64_t expectedNs = 0;  // when the next packet should start, if nothing was lost
    float shownLevel = 0;
};

AudioEditor::AudioEditor(QObject* parent)
    : QObject(parent)
{
    name_ = tr("Untitled sound");
    playTimer_.setInterval(25);
    connect(&playTimer_, &QTimer::timeout, this, &AudioEditor::pollPlayback);
    recordTimer_.setInterval(40);
    connect(&recordTimer_, &QTimer::timeout, this, &AudioEditor::pollRecording);
    QSettings s;
    spliceFadeMs_ = s.value(QStringLiteral("audioEditor/spliceFadeMs"), 5.0).toDouble();
    snap_ = s.value(QStringLiteral("audioEditor/snapToBeats"), false).toBool();
}

AudioEditor::~AudioEditor()
{
    output_.reset();
    for (auto& s : captures_) s->capture->stop();
}

// ---- Properties ---------------------------------------------------------------------------------------------

void AudioEditor::setCursor(double frame)
{
    const auto f = static_cast<std::size_t>(std::clamp(frame, 0.0, frames()));
    if (f == cursor_ && selFrom_ == selTo_) return;
    cursor_ = f;
    selFrom_ = selTo_ = f;
    emit selectionChanged();
}

bool AudioEditor::hasClipboard() const { return clipboard() && !clipboard()->empty(); }

void AudioEditor::setSpliceFadeMs(double ms)
{
    ms = std::clamp(ms, 0.0, 100.0);
    if (ms == spliceFadeMs_) return;
    spliceFadeMs_ = ms;
    QSettings().setValue(QStringLiteral("audioEditor/spliceFadeMs"), ms);
    emit optionsChanged();
}

void AudioEditor::setSnapToBeats(bool on)
{
    if (on == snap_) return;
    snap_ = on;
    QSettings().setValue(QStringLiteral("audioEditor/snapToBeats"), on);
    emit optionsChanged();
}

void AudioEditor::setLoop(bool on)
{
    if (on == loop_) return;
    loop_ = on;
    emit optionsChanged();
}

bool AudioEditor::canPlay() const
{
#if defined(_WIN32)
    return true;
#else
    return false; // media::AudioOutput has no backend here yet
#endif
}

QVariantList AudioEditor::beats() const
{
    QVariantList out;
    out.reserve(static_cast<qsizetype>(beats_.beats.size()));
    for (double t : beats_.beats) out.push_back(t * rate());
    return out;
}

QVariantList AudioEditor::onsets() const
{
    QVariantList out;
    for (double t : beats_.onsets) out.push_back(t * rate());
    return out;
}

QVariantList AudioEditor::effectList(bool forClips)
{
    QVariantList out;
    for (const media::FxInfo& fx : media::SoundFx::list()) {
        if (forClips && (fx.generator || fx.changesLength)) continue;
        QVariantList params;
        for (const media::FxParam& p : fx.params) {
            QStringList choices;
            for (const auto& c : p.choices) choices << QString::fromStdString(c);
            params.push_back(QVariantMap{{QStringLiteral("id"), QString::fromStdString(p.id)},
                                         {QStringLiteral("name"), QString::fromStdString(p.name)},
                                         {QStringLiteral("unit"), QString::fromStdString(p.unit)},
                                         {QStringLiteral("min"), p.min},
                                         {QStringLiteral("max"), p.max},
                                         {QStringLiteral("value"), p.value},
                                         {QStringLiteral("step"), p.step},
                                         {QStringLiteral("log"), p.log},
                                         {QStringLiteral("choices"), choices}});
        }
        out.push_back(QVariantMap{{QStringLiteral("id"), QString::fromStdString(fx.id)},
                                  {QStringLiteral("name"), QString::fromStdString(fx.name)},
                                  {QStringLiteral("group"), QString::fromStdString(fx.group)},
                                  {QStringLiteral("tip"), QString::fromStdString(fx.tip)},
                                  {QStringLiteral("generator"), fx.generator},
                                  {QStringLiteral("changesLength"), fx.changesLength},
                                  {QStringLiteral("source"), QString::fromStdString(fx.source)},
                                  {QStringLiteral("params"), params}});
    }
    return out;
}

QVariantList AudioEditor::formats() const
{
    QVariantList out;
    for (const media::SoundFormat& f : media::soundFormats()) {
        QVariantList bits, rates;
        for (int b : f.bits) bits << b;
        for (int r : f.bitrates) rates << r;
        out.push_back(QVariantMap{{QStringLiteral("id"), QString::fromStdString(f.id)},
                                  {QStringLiteral("name"), QString::fromStdString(f.name)},
                                  {QStringLiteral("extension"), QString::fromStdString(f.extension)},
                                  {QStringLiteral("lossless"), f.lossless},
                                  {QStringLiteral("available"), f.available},
                                  {QStringLiteral("bits"), bits},
                                  {QStringLiteral("bitrates"), rates},
                                  {QStringLiteral("defaultBitrate"), f.defaultBitrate}});
    }
    return out;
}

QString AudioEditor::mediaFolder() const
{
    // Next to the recordings (the Record tab's folder), in a folder of its own.
    const QString videos = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
    const QString base = QSettings().value(QStringLiteral("recorder/folder"), QDir(videos).filePath(QStringLiteral("CanAwesome"))).toString();
    return QDir(base).filePath(QStringLiteral("Audio"));
}

void AudioEditor::setError(const QString& e)
{
    error_ = e;
    emit errorChanged();
}

void AudioEditor::setStatus(const QString& s)
{
    status_ = s;
    emit statusChanged();
}

QString AudioEditor::timeText(double frame, bool exact) const
{
    const double s = rate() > 0 ? frame / rate() : 0;
    const auto ms = static_cast<qint64>(std::llround(s * 1000));
    const qint64 h = ms / 3600000, m = (ms / 60000) % 60, sec = (ms / 1000) % 60, milli = ms % 1000;
    QString t = h > 0 ? QStringLiteral("%1:%2:%3").arg(h).arg(m, 2, 10, QLatin1Char('0')).arg(sec, 2, 10, QLatin1Char('0'))
                      : QStringLiteral("%1:%2").arg(m).arg(sec, 2, 10, QLatin1Char('0'));
    if (exact) t += QStringLiteral(".%1").arg(milli, 3, 10, QLatin1Char('0'));
    return t;
}

// ---- Edits --------------------------------------------------------------------------------------------------

std::size_t AudioEditor::spliceFrames() const { return static_cast<std::size_t>(spliceFadeMs_ / 1000.0 * rate()); }

void AudioEditor::edited(media::SoundDocument::Span span, bool selectResult)
{
    if (selectResult) {
        selFrom_ = span.from;
        selTo_ = span.to;
        cursor_ = span.from;
    }
    clampSelection();
    emit soundChanged();
    emit selectionChanged();
    emit reveal(static_cast<double>(span.from));
}

void AudioEditor::clampSelection()
{
    const std::size_t n = doc_.frames();
    selFrom_ = (std::min)(selFrom_, n);
    selTo_ = std::clamp(selTo_, selFrom_, n);
    cursor_ = (std::min)(cursor_, n);
}

namespace {

// Moves beat times (seconds) for an edit that changed [from, oldEnd) into [from, from + newLen).
void shiftBeats(std::vector<double>& beats, double rate, std::size_t from, std::size_t oldEnd, std::size_t newEnd)
{
    if (beats.empty() || rate <= 0) return;
    const double a = static_cast<double>(from) / rate, b = static_cast<double>(oldEnd) / rate;
    const double delta = (static_cast<double>(newEnd) - static_cast<double>(oldEnd)) / rate;
    if (std::abs(delta) < 1e-12) return;
    std::vector<double> out;
    for (double t : beats) {
        if (t < a) out.push_back(t);
        else if (t >= b) out.push_back(t + delta);
    }
    beats = std::move(out);
}

} // namespace

void AudioEditor::cut()
{
    if (!hasSelection() || recording()) return;
    copy();
    deleteSelection();
    setStatus(tr("Cut %1").arg(timeText(static_cast<double>(clipboard()->frames()))));
}

void AudioEditor::copy()
{
    if (!hasSelection()) return;
    clipboard() = std::make_shared<media::SoundBuffer>(doc_.copy(selFrom_, selTo_));
    emit clipboardChanged();
    setStatus(tr("Copied %1").arg(timeText(static_cast<double>(selTo_ - selFrom_))));
}

void AudioEditor::paste()
{
    if (!hasClipboard() || recording()) return;
    stop();
    const std::size_t from = hasSelection() ? selFrom_ : cursor_, to = hasSelection() ? selTo_ : cursor_;
    const std::size_t before = doc_.frames();
    const auto span = doc_.replace(from, to, *clipboard(), tr("Paste").toStdString());
    shiftBeats(beats_.beats, rate(), from, to, to + doc_.frames() - before);
    emit beatsChanged();
    edited(span, true);
}

void AudioEditor::mixPaste()
{
    if (!hasClipboard() || recording()) return;
    stop();
    const media::SoundBuffer clip = media::conform(*clipboard(), rate(), channels());
    const std::size_t from = cursor_;
    const std::size_t to = (std::min)(doc_.frames(), from + clip.frames());
    const auto span = doc_.apply(from, to, [&](const media::SoundBuffer& in) {
        media::SoundBuffer out = in;
        out.resize(clip.frames()); // past the end it grows the sound
        for (std::size_t i = 0; i < out.samples.size(); ++i) out.samples[i] += clip.samples[i];
        return out;
    }, tr("Mix paste").toStdString());
    edited(span, true);
}

void AudioEditor::deleteSelection()
{
    if (!hasSelection() || recording()) return;
    stop();
    const std::size_t from = selFrom_, to = selTo_;
    doc_.erase(from, to, tr("Delete").toStdString(), spliceFrames());
    shiftBeats(beats_.beats, rate(), from, to, from);
    emit beatsChanged();
    edited({from, from}, true);
}

void AudioEditor::crop()
{
    if (!hasSelection() || recording()) return;
    stop();
    const std::size_t from = selFrom_, to = selTo_;
    doc_.crop(from, to, tr("Crop").toStdString());
    std::vector<double> kept;
    for (double t : beats_.beats) {
        const double s = t - static_cast<double>(from) / rate();
        if (s >= 0 && s * rate() <= static_cast<double>(to - from)) kept.push_back(s);
    }
    beats_.beats = std::move(kept);
    beats_.onsets.clear();
    emit beatsChanged();
    edited({0, doc_.frames()}, true);
}

void AudioEditor::silence()
{
    if (!hasSelection() || recording()) return;
    stop();
    const auto span = doc_.apply(selFrom_, selTo_, [](const media::SoundBuffer& in) {
        media::SoundBuffer out = in;
        std::fill(out.samples.begin(), out.samples.end(), 0.0f);
        return out;
    }, tr("Silence").toStdString());
    edited(span, true);
}

void AudioEditor::duplicate()
{
    if (!hasSelection() || recording()) return;
    stop();
    const std::size_t len = selTo_ - selFrom_;
    const std::size_t at = selTo_;
    const auto span = doc_.insert(at, doc_.copy(selFrom_, selTo_), tr("Duplicate").toStdString());
    shiftBeats(beats_.beats, rate(), at, at, at + len);
    emit beatsChanged();
    edited(span, true);
}

void AudioEditor::setFormat(int newRate, int newChannels)
{
    if (recording()) return;
    stop();
    const double scale = static_cast<double>(newRate) / rate();
    doc_.setFormat(newRate, std::clamp(newChannels, 1, 2), tr("Change format").toStdString());
    cursor_ = static_cast<std::size_t>(static_cast<double>(cursor_) * scale);
    selFrom_ = static_cast<std::size_t>(static_cast<double>(selFrom_) * scale);
    selTo_ = static_cast<std::size_t>(static_cast<double>(selTo_) * scale);
    edited({selFrom_, selTo_}, false);
}

void AudioEditor::undo()
{
    if (!canUndo()) return;
    stop();
    const std::size_t before = doc_.frames();
    const auto span = doc_.undo();
    // The undone span now holds what was there; beats move back by the change in length.
    const std::ptrdiff_t delta = static_cast<std::ptrdiff_t>(doc_.frames()) - static_cast<std::ptrdiff_t>(before);
    shiftBeats(beats_.beats, rate(), span.from, static_cast<std::size_t>(static_cast<std::ptrdiff_t>(span.to) - delta), span.to);
    emit beatsChanged();
    setStatus(tr("Undid %1").arg(redoText()));
    edited(span, true);
}

void AudioEditor::redo()
{
    if (!canRedo()) return;
    stop();
    const std::size_t before = doc_.frames();
    const auto span = doc_.redo();
    const std::ptrdiff_t delta = static_cast<std::ptrdiff_t>(doc_.frames()) - static_cast<std::ptrdiff_t>(before);
    shiftBeats(beats_.beats, rate(), span.from, static_cast<std::size_t>(static_cast<std::ptrdiff_t>(span.to) - delta), span.to);
    emit beatsChanged();
    setStatus(tr("Redid %1").arg(undoText()));
    edited(span, true);
}

// ---- Selection ----------------------------------------------------------------------------------------------

void AudioEditor::select(double from, double to)
{
    if (to < from) std::swap(from, to);
    const double n = frames();
    selFrom_ = static_cast<std::size_t>(std::clamp(from, 0.0, n));
    selTo_ = static_cast<std::size_t>(std::clamp(to, 0.0, n));
    cursor_ = selFrom_;
    emit selectionChanged();
}

void AudioEditor::selectAll() { select(0, frames()); }

void AudioEditor::selectNone()
{
    selTo_ = selFrom_;
    emit selectionChanged();
}

double AudioEditor::snap(double frame, double slackFrames) const
{
    if (!snap_ || beats_.beats.empty()) return frame;
    double best = frame, bestD = slackFrames;
    for (double t : beats_.beats) {
        const double f = t * rate();
        const double d = std::abs(f - frame);
        if (d < bestD) {
            bestD = d;
            best = f;
        }
    }
    if (std::abs(frame) < slackFrames) return 0;
    if (std::abs(frame - frames()) < bestD) return frames();
    return best;
}

void AudioEditor::selectBeat(double frame, int count)
{
    if (beats_.beats.empty()) return;
    const double t = frame / rate();
    auto it = std::upper_bound(beats_.beats.begin(), beats_.beats.end(), t);
    const double start = it == beats_.beats.begin() ? 0.0 : *(it - 1);
    const auto startIndex = it == beats_.beats.begin() ? -1 : static_cast<std::ptrdiff_t>(it - beats_.beats.begin()) - 1;
    const auto endIndex = startIndex + (std::max)(1, count);
    const double end = endIndex < static_cast<std::ptrdiff_t>(beats_.beats.size()) ? beats_.beats[static_cast<std::size_t>(endIndex)] : duration();
    select(start * rate(), end * rate());
}

// ---- Files --------------------------------------------------------------------------------------------------

void AudioEditor::newSound(int newRate, int newChannels)
{
    if (recording()) return;
    stop();
    doc_.reset(media::SoundBuffer(std::clamp(newRate, 8000, 192000), std::clamp(newChannels, 1, 2)));
    name_ = tr("Untitled sound");
    sourcePath_.clear();
    cursor_ = selFrom_ = selTo_ = 0;
    beats_ = {};
    emit beatsChanged();
    emit fileChanged();
    edited({0, 0}, false);
}

bool AudioEditor::open(const QString& path)
{
    if (recording()) return false;
    stop();
    try {
        media::SoundBuffer b = media::readSoundFile(QDir::toNativeSeparators(path).toStdString(), 2);
        doc_.reset(std::move(b));
    } catch (const std::exception& e) {
        setError(tr("Could not open %1: %2").arg(QFileInfo(path).fileName(), QString::fromStdString(e.what())));
        return false;
    }
    name_ = QFileInfo(path).completeBaseName();
    sourcePath_ = path;
    cursor_ = selFrom_ = selTo_ = 0;
    beats_ = {};
    setError({});
    emit beatsChanged();
    emit fileChanged();
    edited({0, 0}, false);
    setStatus(tr("Opened %1: %2, %3 Hz, %4").arg(QFileInfo(path).fileName(), timeText(frames(), false)).arg(rate())
                  .arg(channels() == 1 ? tr("mono") : tr("stereo")));
    return true;
}

QString AudioEditor::save(const QString& path, const QString& format, int bits, int kbps, bool selectionOnly)
{
    if (path.isEmpty()) return {};
    QDir().mkpath(QFileInfo(path).absolutePath());
    media::SoundWriteOptions o;
    o.format = format.toStdString();
    o.bits = bits;
    o.bitrateKbps = kbps;
    try {
        if (selectionOnly && hasSelection()) media::writeSoundFile(path.toStdString(), doc_.copy(selFrom_, selTo_), o);
        else media::writeSoundFile(path.toStdString(), doc_.sound(), o);
    } catch (const std::exception& e) {
        setError(tr("Could not save %1: %2").arg(QFileInfo(path).fileName(), QString::fromStdString(e.what())));
        return {};
    }
    if (!selectionOnly || !hasSelection()) {
        doc_.markSaved();
        emit soundChanged();
    }
    setError({});
    setStatus(tr("Saved %1").arg(QDir::toNativeSeparators(path)));
    return path;
}

QString AudioEditor::freeMediaPath(const QString& base, const QString& extension) const
{
    QString clean = base;
    clean.replace(QRegularExpression(QStringLiteral(R"([\\/:*?"<>|])")), QStringLiteral("-"));
    if (clean.trimmed().isEmpty()) clean = tr("Sound");
    const QDir dir(mediaFolder());
    QString path = dir.filePath(clean + QLatin1Char('.') + extension);
    for (int i = 2; QFileInfo::exists(path); ++i) path = dir.filePath(QStringLiteral("%1 %2.%3").arg(clean).arg(i).arg(extension));
    return path;
}

QString AudioEditor::saveToMedia(const QString& format, int bits, int kbps, bool selectionOnly)
{
    QString ext = QStringLiteral("wav");
    for (const media::SoundFormat& f : media::soundFormats())
        if (QString::fromStdString(f.id) == format) ext = QString::fromStdString(f.extension);
    // A file that came from elsewhere keeps its original: the edit is a new file beside the recordings.
    const QString base = sourcePath_.isEmpty() ? name_ : tr("%1 (edited)").arg(name_);
    return save(freeMediaPath(selectionOnly && hasSelection() ? tr("%1 (part)").arg(name_) : base, ext), format, bits, kbps, selectionOnly);
}

QStringList AudioEditor::saveSlices(const QString& format, int bits, int kbps)
{
    QStringList out;
    if (beats_.beats.empty()) {
        setError(tr("Find the beats first: slices are cut at each beat."));
        return out;
    }
    QString ext = QStringLiteral("wav");
    for (const media::SoundFormat& f : media::soundFormats())
        if (QString::fromStdString(f.id) == format) ext = QString::fromStdString(f.extension);
    const std::size_t from = hasSelection() ? selFrom_ : 0, to = hasSelection() ? selTo_ : doc_.frames();
    std::vector<std::size_t> cuts{from};
    for (double t : beats_.beats) {
        const auto f = static_cast<std::size_t>(std::llround(t * rate()));
        if (f > from + 64 && f + 64 < to) cuts.push_back(f);
    }
    cuts.push_back(to);
    media::SoundWriteOptions o;
    o.format = format.toStdString();
    o.bits = bits;
    o.bitrateKbps = kbps;
    for (std::size_t i = 0; i + 1 < cuts.size(); ++i) {
        const QString path = freeMediaPath(tr("%1 slice %2").arg(name_).arg(i + 1, 2, 10, QLatin1Char('0')), ext);
        QDir().mkpath(QFileInfo(path).absolutePath());
        try {
            media::writeSoundFile(path.toStdString(), doc_.copy(cuts[i], cuts[i + 1]), o);
        } catch (const std::exception& e) {
            setError(tr("Could not save %1: %2").arg(QFileInfo(path).fileName(), QString::fromStdString(e.what())));
            return out;
        }
        out << path;
    }
    setError({});
    setStatus(tr("Saved %n slice(s) to %1", "", static_cast<int>(out.size())).arg(QDir::toNativeSeparators(mediaFolder())));
    return out;
}

// ---- Effects ------------------------------------------------------------------------------------------------

media::FxParams AudioEditor::toParams(const QString&, const QVariantMap& params) const
{
    media::FxParams p;
    for (auto it = params.begin(); it != params.end(); ++it) p[it.key().toStdString()] = it.value().toDouble();
    return p;
}

bool AudioEditor::applyEffect(const QString& id, const QVariantMap& params)
{
    if (recording()) return false;
    const media::FxInfo* info = media::SoundFx::find(id.toStdString());
    if (info == nullptr) {
        setError(tr("No effect named %1").arg(id));
        return false;
    }
    stop();
    const std::string label = info->name;
    const media::FxParams p = toParams(id, params);
    const bool generator = info->generator;
    std::size_t from = hasSelection() ? selFrom_ : (generator ? cursor_ : 0);
    std::size_t to = hasSelection() ? selTo_ : (generator ? cursor_ : doc_.frames());
    const std::size_t before = doc_.frames();
    try {
        const auto span = doc_.apply(from, to, [&](const media::SoundBuffer& in) {
            if (generator) return media::SoundFx::run(id.toStdString(), media::SoundBuffer(in.rate, in.channels), p);
            return media::SoundFx::run(id.toStdString(), in, p);
        }, label);
        shiftBeats(beats_.beats, rate(), from, to, to + doc_.frames() - before);
        emit beatsChanged();
        edited(span, true);
    } catch (const std::exception& e) {
        setError(tr("%1 failed: %2").arg(QString::fromStdString(label), QString::fromStdString(e.what())));
        return false;
    }
    setError({});
    setStatus(tr("Applied %1").arg(QString::fromStdString(label)));
    return true;
}

bool AudioEditor::previewEffect(const QString& id, const QVariantMap& params)
{
    if (recording()) return false;
    const media::FxInfo* info = media::SoundFx::find(id.toStdString());
    if (info == nullptr) return false;
    stop();
    const std::size_t maxLen = kMaxPreviewSeconds * static_cast<std::size_t>(rate());
    std::size_t from = hasSelection() ? selFrom_ : cursor_;
    std::size_t to = hasSelection() ? selTo_ : (std::min)(doc_.frames(), cursor_ + maxLen);
    to = (std::min)(to, from + maxLen);
    try {
        media::SoundBuffer in = info->generator ? media::SoundBuffer(rate(), channels()) : doc_.copy(from, to);
        auto out = std::make_shared<media::SoundBuffer>(media::SoundFx::run(id.toStdString(), in, toParams(id, params)));
        if (out->frames() > maxLen) out->resize(maxLen);
        startOutput(out, from, from + out->frames());
    } catch (const std::exception& e) {
        setError(QString::fromStdString(e.what()));
        return false;
    }
    return true;
}

// ---- Beats --------------------------------------------------------------------------------------------------

void AudioEditor::detectBeats(double sensitivity, double minBpm, double maxBpm)
{
    media::BeatOptions o;
    o.sensitivity = sensitivity;
    o.minBpm = minBpm;
    o.maxBpm = (std::max)(minBpm + 10, maxBpm);
    // Within the selection when there is one; times stay relative to the whole sound.
    const std::size_t from = hasSelection() ? selFrom_ : 0, to = hasSelection() ? selTo_ : doc_.frames();
    beats_ = media::detectBeats(doc_.copy(from, to), o);
    const double off = static_cast<double>(from) / rate();
    for (double& t : beats_.beats) t += off;
    for (double& t : beats_.onsets) t += off;
    emit beatsChanged();
    if (beats_.bpm > 0) setStatus(tr("%1 BPM, %n beat(s)", "", static_cast<int>(beats_.beats.size())).arg(beats_.bpm, 0, 'f', 1));
    else setStatus(tr("No steady beat found; %n hit(s) marked", "", static_cast<int>(beats_.onsets.size())));
}

void AudioEditor::clearBeats()
{
    beats_ = {};
    emit beatsChanged();
}

// ---- Playback -----------------------------------------------------------------------------------------------

void AudioEditor::startOutput(std::shared_ptr<const media::SoundBuffer> preview, std::size_t from, std::size_t to)
{
    stop();
    preview_ = std::move(preview);
    playFrom_ = from;
    playTo_ = (std::max)(to, from);
    pulled_ = from;
    playEnded_ = false;
    playhead_ = from;
    const int ch = channels();
    try {
        output_ = media::AudioOutput::open(rate(), ch, [this, ch](float* out, int n) {
            const auto chs = static_cast<std::size_t>(ch);
            const media::SoundBuffer& src = preview_ ? *preview_ : doc_.sound();
            const std::size_t offset = preview_ ? playFrom_ : 0;
            std::size_t at = pulled_.load();
            for (int i = 0; i < n; ++i) {
                if (at >= playTo_) {
                    if (loop_ && !preview_ && playTo_ > playFrom_) {
                        at = playFrom_;
                    } else {
                        std::fill(out + static_cast<std::size_t>(i) * chs, out + static_cast<std::size_t>(n) * chs, 0.0f);
                        playEnded_ = true;
                        break;
                    }
                }
                const std::size_t f = at - offset;
                const float* s = f < src.frames() ? src.frame(f) : nullptr;
                for (std::size_t c = 0; c < chs; ++c) out[static_cast<std::size_t>(i) * chs + c] = s != nullptr ? s[c] : 0.0f;
                ++at;
            }
            pulled_ = at;
        });
    } catch (const std::exception& e) {
        output_.reset();
        preview_.reset();
        setError(tr("Cannot play: %1").arg(QString::fromStdString(e.what())));
        return;
    }
    playTimer_.start();
    emit playingChanged();
}

void AudioEditor::play()
{
    if (recording() || doc_.frames() == 0) return;
    if (hasSelection()) startOutput(nullptr, selFrom_, selTo_);
    else startOutput(nullptr, cursor_ >= doc_.frames() ? 0 : cursor_, doc_.frames());
}

void AudioEditor::playFrom(double frame)
{
    if (recording() || doc_.frames() == 0) return;
    startOutput(nullptr, static_cast<std::size_t>(std::clamp(frame, 0.0, frames())), doc_.frames());
}

void AudioEditor::stop()
{
    if (!output_) return;
    playTimer_.stop();
    output_.reset(); // joins the playback thread
    preview_.reset();
    emit playingChanged();
}

void AudioEditor::togglePlay()
{
    if (playing()) stop();
    else play();
}

void AudioEditor::pollPlayback()
{
    if (!output_) return;
    const auto latency = static_cast<std::size_t>(static_cast<double>(output_->latencyNs()) * rate() / 1e9);
    const std::size_t at = pulled_.load();
    std::size_t head = at > latency ? at - latency : playFrom_;
    if (head < playFrom_) head = loop_ ? playTo_ - (std::min)(playTo_ - playFrom_, playFrom_ - head) : playFrom_;
    playhead_ = (std::min)(head, playTo_);
    emit playheadChanged();
    if (playEnded_ && at >= playTo_ && head >= playTo_) stop();
}

// ---- Recording ----------------------------------------------------------------------------------------------

QString AudioEditor::sourceKind(const QString& name, bool system, const QStringList& cameras)
{
    if (system) return QStringLiteral("speakers");
    const QString n = name.toLower();
    for (const QString& c : cameras) {
        if (!c.trimmed().isEmpty() && n.contains(c.trimmed().toLower())) return QStringLiteral("webcam");
    }
    static const QRegularExpression webcam(QStringLiteral(R"(web\s*cam|camera|\bcam\b|brio|c9[23]\d|c270|lifecam|kiyo|facecam|streamcam|insta360|obsbot|elgato cam)"));
    static const QRegularExpression mix(QStringLiteral(R"(stereo mix|what u hear|wave out|mix\b|monitor of|\.monitor$|loopback)"));
    static const QRegularExpression input(QStringLiteral(R"(line|digital|s/?pdif|optical|aux|cable output|virtual|voicemeeter|vb-audio|blackhole|hdmi|capture card|elgato|interface|\bin\b)"));
    static const QRegularExpression mic(QStringLiteral(R"(mic|headset|array|yeti|rode|shure|blue|podcast|lavalier)"));
    if (webcam.match(n).hasMatch()) return QStringLiteral("webcam");
    if (mix.match(n).hasMatch()) return QStringLiteral("mix");
    if (mic.match(n).hasMatch() && !input.match(n).hasMatch()) return QStringLiteral("mic");
    if (input.match(n).hasMatch()) return QStringLiteral("input");
    return QStringLiteral("mic");
}

void AudioEditor::refreshSources()
{
    sources_.clear();
    QStringList cameras;
    try {
        for (const capture::CameraInfo& c : capture::listCameras()) cameras << QString::fromStdString(c.name);
    } catch (const std::exception&) {
        // No camera list: names alone tell webcams apart.
    }
    static const QStringList order{QStringLiteral("speakers"), QStringLiteral("mix"), QStringLiteral("input"), QStringLiteral("mic"),
                                   QStringLiteral("webcam")};
    try {
        std::vector<std::pair<int, QVariantMap>> found;
        for (const capture::AudioDeviceInfo& d : capture::listAudioDevices()) {
            const QString name = QString::fromStdString(d.name);
            const QString kind = sourceKind(name, d.system, cameras);
            // Default devices first in their group.
            const int rank = static_cast<int>(order.indexOf(kind)) * 2 + (d.isDefault ? 0 : 1);
            found.emplace_back(rank, QVariantMap{{QStringLiteral("id"), QString::fromStdString(d.id)},
                                                 {QStringLiteral("name"), name},
                                                 {QStringLiteral("kind"), kind},
                                                 {QStringLiteral("system"), d.system},
                                                 {QStringLiteral("isDefault"), d.isDefault},
                                                 {QStringLiteral("rate"), d.sampleRate},
                                                 {QStringLiteral("channels"), d.channels}});
        }
        std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        for (auto& f : found) sources_.push_back(std::move(f.second));
    } catch (const std::exception& e) {
        setError(tr("Cannot list sound sources: %1").arg(QString::fromStdString(e.what())));
    }
    emit sourcesChanged();
}

bool AudioEditor::startRecording(const QStringList& ids, const QString& mode, const QVariantMap& gains, const QVariantMap& pans)
{
    if (recording()) return false;
    if (ids.isEmpty()) {
        setError(tr("Pick at least one source to record from."));
        return false;
    }
    stop();
    std::vector<std::unique_ptr<Source>> opened;
    for (const QString& id : ids) {
        auto s = std::make_unique<Source>();
        s->id = id;
        try {
            s->capture = capture::createAudioCapture(id.toStdString());
        } catch (const std::exception& e) {
            setError(tr("Cannot open %1: %2").arg(id, QString::fromStdString(e.what())));
            return false;
        }
        if (!s->capture) {
            setError(tr("Recording sound is not available on this system."));
            return false;
        }
        s->name = QString::fromStdString(s->capture->device().name);
        s->inRate = s->capture->format().sampleRate;
        s->inChannels = s->capture->format().channels;
        s->gain = static_cast<float>(std::pow(10.0, gains.value(id, 0.0).toDouble() / 20.0));
        s->pan = static_cast<float>(std::clamp(pans.value(id, 0.0).toDouble(), -1.0, 1.0));
        s->resampler = std::make_unique<media::StreamResampler>(s->inRate, rate(), s->inChannels);
        opened.push_back(std::move(s));
    }
    const bool replace = mode == QStringLiteral("replace");
    recordAt_ = hasSelection() ? selFrom_ : cursor_;
    originNs_ = -1;
    committed_ = 0;
    mix_.clear();
    beats_ = {};
    emit beatsChanged();
    doc_.beginLive(recordAt_, replace);
    captures_ = std::move(opened);
    for (auto& sp : captures_) {
        Source* s = sp.get();
        s->capture->start([s](const capture::AudioPacket& p) {
            const std::size_t n = static_cast<std::size_t>(p.frames) * static_cast<std::size_t>(s->inChannels);
            float pk = 0;
            for (std::size_t i = 0; i < n; ++i) pk = (std::max)(pk, std::abs(p.samples[i]));
            s->peak = (std::max)(s->peak.load(), pk * s->gain);
            std::lock_guard g(s->mutex);
            s->queue.push_back({std::vector<float>(p.samples, p.samples + n), p.timestampNs});
        });
    }
    recordTimer_.start();
    setError({});
    setStatus(tr("Recording from %n source(s)", "", static_cast<int>(captures_.size())));
    emit recordingChanged();
    emit soundChanged();
    return true;
}

void AudioEditor::drainSources(bool all)
{
    const int outCh = channels();
    const double outRate = rate();
    double maxEnd = static_cast<double>(committed_);
    for (auto& sp : captures_) {
        Source& s = *sp;
        std::vector<Source::Chunk> chunks;
        {
            std::lock_guard g(s.mutex);
            chunks.swap(s.queue);
        }
        std::vector<float> res;
        for (Source::Chunk& c : chunks) {
            const std::size_t inFrames = c.samples.size() / static_cast<std::size_t>(s.inChannels);
            if (originNs_ < 0) originNs_ = c.timestampNs;
            if (!s.anchored) {
                s.pos = (std::max)(0.0, static_cast<double>(c.timestampNs - originNs_) * outRate / 1e9);
                s.anchored = true;
            } else if (c.timestampNs - s.expectedNs > 30'000'000) {
                // The device sent nothing for a while (system audio while nothing plays): keep its place.
                s.pos += static_cast<double>(c.timestampNs - s.expectedNs) * outRate / 1e9;
            }
            s.expectedNs = c.timestampNs + static_cast<std::int64_t>(static_cast<double>(inFrames) * 1e9 / s.inRate);
            res.clear();
            s.resampler->process(c.samples.data(), inFrames, res);
            const std::size_t got = res.size() / static_cast<std::size_t>(s.inChannels);
            // Into the take, in the sound's channels, with the source's level and place left to right.
            const double angle = (static_cast<double>(s.pan) + 1) * std::numbers::pi / 4;
            const auto gl = static_cast<float>((std::min)(1.0, std::cos(angle) * std::numbers::sqrt2)) * s.gain;
            const auto gr = static_cast<float>((std::min)(1.0, std::sin(angle) * std::numbers::sqrt2)) * s.gain;
            const auto start = static_cast<std::ptrdiff_t>(std::llround(s.pos)) - static_cast<std::ptrdiff_t>(committed_);
            const std::size_t need = static_cast<std::size_t>(std::max<std::ptrdiff_t>(0, start + static_cast<std::ptrdiff_t>(got))) *
                                     static_cast<std::size_t>(outCh);
            if (mix_.size() < need) mix_.resize(need, 0.0f);
            for (std::size_t f = 0; f < got; ++f) {
                const std::ptrdiff_t at = start + static_cast<std::ptrdiff_t>(f);
                if (at < 0) continue; // already handed over: late data from a slow device is dropped
                const float* x = res.data() + f * static_cast<std::size_t>(s.inChannels);
                float* d = mix_.data() + static_cast<std::size_t>(at) * static_cast<std::size_t>(outCh);
                if (outCh == 1) {
                    float m = 0;
                    for (int c2 = 0; c2 < s.inChannels; ++c2) m += x[c2];
                    d[0] += m / static_cast<float>(s.inChannels) * s.gain;
                } else if (s.inChannels == 1) {
                    d[0] += x[0] * gl;
                    d[1] += x[0] * gr;
                } else {
                    d[0] += x[0] * gl;
                    d[1] += x[1] * gr;
                }
            }
            s.pos += static_cast<double>(got);
        }
        maxEnd = (std::max)(maxEnd, s.pos);
    }
    // Hand over what every source has had time to deliver: all of it at the end, else all but the last 150 ms.
    const double guard = all ? 0.0 : 0.15 * outRate;
    const auto ready = static_cast<std::size_t>((std::max)(static_cast<double>(committed_), maxEnd - guard));
    const std::size_t n = (std::min)(ready - committed_, mix_.size() / static_cast<std::size_t>(outCh));
    if (n > 0) {
        doc_.appendLive(mix_.data(), n);
        mix_.erase(mix_.begin(), mix_.begin() + static_cast<std::ptrdiff_t>(n * static_cast<std::size_t>(outCh)));
        committed_ += n;
    }
}

void AudioEditor::pollRecording()
{
    if (!recording()) return;
    drainSources(false);
    levels_.clear();
    for (auto& s : captures_) {
        const float pk = s->peak.exchange(0);
        s->shownLevel = (std::max)(pk, s->shownLevel * 0.85f);
        levels_.push_back(QVariantMap{{QStringLiteral("id"), s->id}, {QStringLiteral("name"), s->name}, {QStringLiteral("level"), s->shownLevel}});
    }
    emit levelsChanged();
    cursor_ = selFrom_ = selTo_ = doc_.liveEnd();
    emit soundChanged();
    emit selectionChanged();
    emit reveal(static_cast<double>(doc_.liveEnd()));
}

void AudioEditor::stopRecording()
{
    if (!recording()) return;
    recordTimer_.stop();
    for (auto& s : captures_) s->capture->stop();
    drainSources(true);
    captures_.clear();
    mix_.clear();
    const auto span = doc_.endLive(tr("Record").toStdString());
    levels_.clear();
    emit levelsChanged();
    emit recordingChanged();
    setStatus(tr("Recorded %1").arg(timeText(static_cast<double>(span.to - span.from))));
    edited(span, true);
}

} // namespace canawesome::app
