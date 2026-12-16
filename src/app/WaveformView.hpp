// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QColor>
#include <QPointer>
#include <QQuickPaintedItem>
#include <QtQml/qqmlregistration.h>

namespace canawesome::app {

class AudioEditor;

// Draws an AudioEditor's sound: a lane per channel with its waveform (min and max a column, or the samples
// themselves joined up when zoomed in past one a pixel), a time ruler, the selection, beats, the cursor, the
// playhead and the part being recorded. As an overview (`overview`), the whole sound with the part the main
// view shows (`windowStart`..`windowEnd`) framed.
//
// The view is `framesPerPixel` frames a pixel from `viewStart`. Mouse handling is the QML's; frameAt() and
// xAt() convert.
class WaveformView : public QQuickPaintedItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(canawesome::app::AudioEditor* editor READ editor WRITE setEditor NOTIFY editorChanged)
    Q_PROPERTY(double viewStart READ viewStart WRITE setViewStart NOTIFY viewChanged)
    Q_PROPERTY(double framesPerPixel READ framesPerPixel WRITE setFramesPerPixel NOTIFY viewChanged)
    Q_PROPERTY(bool overview READ overview WRITE setOverview NOTIFY viewChanged)
    Q_PROPERTY(double windowStart READ windowStart WRITE setWindowStart NOTIFY viewChanged)
    Q_PROPERTY(double windowEnd READ windowEnd WRITE setWindowEnd NOTIFY viewChanged)
    Q_PROPERTY(int rulerHeight READ rulerHeight CONSTANT)
    // Vertical zoom: 1 shows full scale; 2 doubles the waveform's height (quiet sound).
    Q_PROPERTY(double gain READ gain WRITE setGain NOTIFY viewChanged)

public:
    explicit WaveformView(QQuickItem* parent = nullptr);

    AudioEditor* editor() const { return editor_; }
    void setEditor(AudioEditor* e);
    double viewStart() const { return viewStart_; }
    void setViewStart(double f);
    double framesPerPixel() const { return fpp_; }
    void setFramesPerPixel(double f);
    bool overview() const { return overview_; }
    void setOverview(bool on);
    double windowStart() const { return windowStart_; }
    void setWindowStart(double f);
    double windowEnd() const { return windowEnd_; }
    void setWindowEnd(double f);
    int rulerHeight() const { return overview_ ? 0 : 20; }
    double gain() const { return gain_; }
    void setGain(double g);

    Q_INVOKABLE double frameAt(double x) const;
    Q_INVOKABLE double xAt(double frame) const;
    // Which channel lane a y falls in (-1: the ruler).
    Q_INVOKABLE int laneAt(double y) const;

    void paint(QPainter* painter) override;

signals:
    void editorChanged();
    void viewChanged();

private:
    double effectiveFpp() const;
    double effectiveStart() const;

    QPointer<AudioEditor> editor_;
    double viewStart_ = 0;
    double fpp_ = 256;
    bool overview_ = false;
    double windowStart_ = 0;
    double windowEnd_ = 0;
    double gain_ = 1;
};

} // namespace canawesome::app
