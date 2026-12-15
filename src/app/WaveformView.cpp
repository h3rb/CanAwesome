// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "WaveformView.hpp"

#include "AudioEditor.hpp"

#include <QFont>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>
#include <vector>

namespace canawesome::app {

namespace {

const QColor kBack(0x0f, 0x0f, 0x12);
const QColor kLane(0x16, 0x16, 0x1a);
const QColor kGrid(0x2c, 0x2c, 0x31);
const QColor kWave(0x38, 0xbd, 0xf8);
const QColor kWaveSelected(0xa5, 0xe4, 0xff);
const QColor kSelection(56, 189, 248, 46);
const QColor kBeat(0xf5, 0x9e, 0x0b);
const QColor kPlayhead(0x22, 0xc5, 0x5e);
const QColor kRecord(0xef, 0x44, 0x44);
const QColor kText(0x8a, 0x8a, 0x90);

} // namespace

WaveformView::WaveformView(QQuickItem* parent)
    : QQuickPaintedItem(parent)
{
    setAntialiasing(true);
    setOpaquePainting(true);
    setFillColor(kBack);
}

void WaveformView::setEditor(AudioEditor* e)
{
    if (editor_ == e) return;
    if (editor_) disconnect(editor_, nullptr, this, nullptr);
    editor_ = e;
    if (e != nullptr) {
        for (auto sig : {&AudioEditor::soundChanged, &AudioEditor::selectionChanged, &AudioEditor::playheadChanged,
                         &AudioEditor::beatsChanged, &AudioEditor::recordingChanged, &AudioEditor::playingChanged}) {
            connect(e, sig, this, [this] { update(); });
        }
    }
    emit editorChanged();
    update();
}

void WaveformView::setViewStart(double f)
{
    if (f == viewStart_) return;
    viewStart_ = f;
    emit viewChanged();
    update();
}

void WaveformView::setFramesPerPixel(double f)
{
    f = std::clamp(f, 0.01, 1e9);
    if (f == fpp_) return;
    fpp_ = f;
    emit viewChanged();
    update();
}

void WaveformView::setOverview(bool on)
{
    if (on == overview_) return;
    overview_ = on;
    emit viewChanged();
    update();
}

void WaveformView::setWindowStart(double f)
{
    if (f == windowStart_) return;
    windowStart_ = f;
    emit viewChanged();
    update();
}

void WaveformView::setWindowEnd(double f)
{
    if (f == windowEnd_) return;
    windowEnd_ = f;
    emit viewChanged();
    update();
}

void WaveformView::setGain(double g)
{
    g = std::clamp(g, 0.25, 64.0);
    if (g == gain_) return;
    gain_ = g;
    emit viewChanged();
    update();
}

double WaveformView::effectiveFpp() const
{
    if (!overview_ || !editor_) return fpp_;
    return (std::max)(1.0, editor_->frames()) / (std::max)(1.0, width());
}

double WaveformView::effectiveStart() const { return overview_ ? 0.0 : viewStart_; }

double WaveformView::frameAt(double x) const { return effectiveStart() + x * effectiveFpp(); }

double WaveformView::xAt(double frame) const { return (frame - effectiveStart()) / effectiveFpp(); }

int WaveformView::laneAt(double y) const
{
    if (!editor_ || y < rulerHeight()) return -1;
    const int ch = (std::max)(1, editor_->channels());
    const double laneH = (height() - rulerHeight()) / ch;
    return std::clamp(static_cast<int>((y - rulerHeight()) / laneH), 0, ch - 1);
}

void WaveformView::paint(QPainter* p)
{
    const double w = width(), h = height();
    p->fillRect(QRectF(0, 0, w, h), kBack);
    if (!editor_) return;
    const media::SoundDocument& doc = editor_->document();
    const int ch = (std::max)(1, doc.channels());
    const double top = rulerHeight();
    const double laneH = (h - top) / ch;
    const double fpp = effectiveFpp();
    const double start = effectiveStart();
    const double total = static_cast<double>(doc.frames());
    const double rate = (std::max)(1, doc.rate());
    const auto columns = static_cast<int>(std::ceil(w));

    auto xOf = [&](double f) { return (f - start) / fpp; };

    // Lanes and their guides: the middle, and half scale.
    for (int c = 0; c < ch; ++c) {
        const double y0 = top + laneH * c;
        p->fillRect(QRectF(0, y0 + 1, (std::min)(w, xOf(total)), laneH - 2), kLane);
        p->setPen(QPen(kGrid, 1));
        const double mid = y0 + laneH / 2;
        p->drawLine(QPointF(0, mid), QPointF(w, mid));
        if (!overview_ && laneH > 60) {
            p->setPen(QPen(QColor(0x22, 0x22, 0x27), 1, Qt::DotLine));
            p->drawLine(QPointF(0, mid - laneH / 4 * gain_), QPointF(w, mid - laneH / 4 * gain_));
            p->drawLine(QPointF(0, mid + laneH / 4 * gain_), QPointF(w, mid + laneH / 4 * gain_));
        }
        if (c > 0) {
            p->setPen(QPen(kGrid, 1));
            p->drawLine(QPointF(0, y0), QPointF(w, y0));
        }
    }

    // The selection, behind the waveform.
    const double selA = editor_->selectionStart(), selB = editor_->selectionEnd();
    if (selB > selA) p->fillRect(QRectF(xOf(selA), top, (selB - selA) / fpp, h - top), kSelection);

    // What is being recorded.
    if (editor_->recording()) {
        const double a = xOf(editor_->recordStart()), b = xOf(static_cast<double>(doc.liveEnd()));
        p->fillRect(QRectF(a, top, b - a, h - top), QColor(239, 68, 68, 36));
    }

    // The waveform.
    if (total > 0) {
        if (fpp >= 1.0) {
            std::vector<media::PeakPair> cols;
            doc.peaks(start, start + columns * fpp, columns, cols);
            for (int c = 0; c < ch; ++c) {
                const double mid = top + laneH * c + laneH / 2;
                const double scale = (laneH / 2 - 2) * gain_;
                for (int x = 0; x < columns; ++x) {
                    const media::PeakPair& pk = cols[static_cast<std::size_t>(x) * static_cast<std::size_t>(ch) + static_cast<std::size_t>(c)];
                    if (pk.max < pk.min) continue;
                    const double f = start + x * fpp;
                    if (f >= total) break;
                    const bool sel = f >= selA && f < selB;
                    p->setPen(QPen(sel ? kWaveSelected : kWave, 1));
                    const double y1 = mid - std::clamp(static_cast<double>(pk.max), -1.0 / gain_, 1.0 / gain_) * scale;
                    const double y2 = mid - std::clamp(static_cast<double>(pk.min), -1.0 / gain_, 1.0 / gain_) * scale;
                    p->drawLine(QPointF(x + 0.5, y1), QPointF(x + 0.5, (std::max)(y2, y1 + 1)));
                }
            }
        } else {
            // Closer than a sample a pixel: the samples themselves, joined, with a dot each when there is room.
            const auto f0 = static_cast<std::size_t>((std::max)(0.0, std::floor(start)));
            const auto f1 = static_cast<std::size_t>((std::min)(total, std::ceil(start + w * fpp) + 1));
            const media::SoundBuffer& s = doc.sound();
            for (int c = 0; c < ch; ++c) {
                const double mid = top + laneH * c + laneH / 2;
                const double scale = (laneH / 2 - 2) * gain_;
                QPainterPath path;
                for (std::size_t f = f0; f < f1; ++f) {
                    const QPointF pt(xOf(static_cast<double>(f)), mid - static_cast<double>(s.frame(f)[c]) * scale);
                    if (f == f0) path.moveTo(pt);
                    else path.lineTo(pt);
                }
                p->setPen(QPen(kWave, 1.5));
                p->setBrush(Qt::NoBrush);
                p->drawPath(path);
                if (fpp < 0.15) {
                    p->setBrush(kWaveSelected);
                    p->setPen(Qt::NoPen);
                    for (std::size_t f = f0; f < f1; ++f)
                        p->drawEllipse(QPointF(xOf(static_cast<double>(f)), mid - static_cast<double>(s.frame(f)[c]) * scale), 2.5, 2.5);
                }
            }
        }
    }

    // Beats (amber) and, on the ruler, hits.
    const QVariantList beats = editor_->beats();
    if (!beats.isEmpty()) {
        QColor b = kBeat;
        b.setAlpha(overview_ ? 90 : 150);
        p->setPen(QPen(b, 1));
        for (const QVariant& v : beats) {
            const double x = xOf(v.toDouble());
            if (x < -1 || x > w + 1) continue;
            p->drawLine(QPointF(x, top), QPointF(x, h));
        }
    }

    // The ruler: times at a step that leaves room for their labels.
    if (!overview_) {
        p->fillRect(QRectF(0, 0, w, top), QColor(0x18, 0x18, 0x1b));
        p->setPen(QPen(kGrid, 1));
        p->drawLine(QPointF(0, top - 0.5), QPointF(w, top - 0.5));
        static constexpr double steps[] = {0.001, 0.002, 0.005, 0.01, 0.02, 0.05, 0.1, 0.2, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 1800, 3600};
        const double secPerPx = fpp / rate;
        double step = steps[std::size(steps) - 1];
        for (double s : steps) {
            if (s / secPerPx >= 90) {
                step = s;
                break;
            }
        }
        QFont font = p->font();
        font.setPixelSize(10);
        p->setFont(font);
        const double t0 = start / rate;
        const double first = std::floor(t0 / step) * step;
        for (double t = first; (t - t0) / secPerPx < w + step / secPerPx; t += step) {
            const double x = (t - t0) / secPerPx;
            p->setPen(QPen(kText, 1));
            p->drawLine(QPointF(x, top - 7), QPointF(x, top));
            for (int k = 1; k < 5; ++k) {
                const double xm = x + k * step / 5 / secPerPx;
                p->drawLine(QPointF(xm, top - 3), QPointF(xm, top));
            }
            if (t < 0) continue;
            const auto ms = static_cast<qint64>(std::llround(t * 1000));
            QString label = QStringLiteral("%1:%2").arg(ms / 60000).arg((ms / 1000) % 60, 2, 10, QLatin1Char('0'));
            if (step < 1) label += QStringLiteral(".%1").arg(ms % 1000, 3, 10, QLatin1Char('0')).left(step < 0.01 ? 4 : step < 0.1 ? 3 : 2);
            p->drawText(QPointF(x + 3, 11), label);
        }
        if (!beats.isEmpty()) {
            p->setPen(Qt::NoPen);
            p->setBrush(kBeat);
            for (const QVariant& v : beats) {
                const double x = xOf(v.toDouble());
                if (x < -4 || x > w + 4) continue;
                QPolygonF tri;
                tri << QPointF(x - 4, top - 7) << QPointF(x + 4, top - 7) << QPointF(x, top - 1);
                p->drawPolygon(tri);
            }
        }
    }

    // The cursor, the playhead, and in the overview the part the main view shows.
    if (!(selB > selA)) {
        p->setPen(QPen(QColor(0xe4, 0xe4, 0xe7), 1));
        const double x = std::round(xOf(editor_->cursor())) + 0.5;
        p->drawLine(QPointF(x, top), QPointF(x, h));
    } else {
        p->setPen(QPen(kWave, 1));
        p->drawLine(QPointF(xOf(selA), top), QPointF(xOf(selA), h));
        p->drawLine(QPointF(xOf(selB), top), QPointF(xOf(selB), h));
    }
    if (editor_->playing()) {
        p->setPen(QPen(kPlayhead, 2));
        const double x = xOf(editor_->playhead());
        p->drawLine(QPointF(x, 0), QPointF(x, h));
    }
    if (editor_->recording()) {
        p->setPen(QPen(kRecord, 2));
        const double x = xOf(static_cast<double>(doc.liveEnd()));
        p->drawLine(QPointF(x, 0), QPointF(x, h));
    }
    if (overview_ && windowEnd_ > windowStart_) {
        const double a = xOf(windowStart_), b = xOf(windowEnd_);
        p->setBrush(QColor(255, 255, 255, 18));
        p->setPen(QPen(QColor(0xe4, 0xe4, 0xe7, 160), 1));
        p->drawRect(QRectF(a, 0.5, (std::max)(3.0, b - a), h - 1));
    }
}

} // namespace canawesome::app
