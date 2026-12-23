// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "FaceLamp.hpp"

#include "Thumbnails.hpp"
#include "WindowPlacement.hpp"

#include "canawesome/media/VideoDecoder.hpp"

#include <QFileInfo>
#include <QQuickWindow>
#include <QSGImageNode>
#include <QSGTexture>

#include <algorithm>
#include <chrono>
#include <exception>
#include <stdexcept>
#include <string>

namespace canawesome::app {

namespace {

// A lamp needs no detail, and smaller pictures leave the processor to the recording.
constexpr int kMaxHeight = 720;

} // namespace

bool FaceLamp::reachable(const QRect& place) const
{
    return canawesome::app::reachable(place);
}

void FaceLamp::prepare(QWindow* window, const QRect& place, bool activate) const
{
    if (window == nullptr) return;
    window->setProperty("_q_showWithoutActivating", !activate);
    window->setWindowStates(Qt::WindowNoState);
    if (QScreen* on = QGuiApplication::screenAt(place.center()); on != nullptr && window->screen() != on) window->setScreen(on);
    window->setGeometry(place);
}

LampVideo::LampVideo(QQuickItem* parent) : QQuickItem(parent)
{
    setFlag(ItemHasContents);
}

LampVideo::~LampVideo()
{
    stopWorker();
}

void LampVideo::setSource(const QUrl& source)
{
    if (source == source_) return;
    source_ = source;
    emit sourceChanged();
    const bool had = ready();
    image_ = {};
    shown_ = 0;
    loops_ = 0;
    if (had) emit readyChanged();
    if (!error_.isEmpty()) {
        error_.clear();
        emit errorChanged();
    }
    update();
    restart();
}

void LampVideo::setPlaying(bool on)
{
    if (on == playing_) return;
    playing_ = on;
    emit playingChanged();
    restart();
}

void LampVideo::restart()
{
    stopWorker();
    if (!playing_ || source_.isEmpty()) return;
    const QString path = source_.isLocalFile() ? source_.toLocalFile() : source_.toString();
    worker_ = std::thread([this, path = path.toStdString(), run = run_] { work(path, run); });
}

void LampVideo::stopWorker()
{
    {
        const std::lock_guard lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    if (worker_.joinable()) worker_.join();
    stop_ = false;
    ++run_;
}

void LampVideo::work(const std::string& path, quint64 run)
{
    using Clock = std::chrono::steady_clock;
    const auto post = [this, run](const QImage& image, int loops) {
        QMetaObject::invokeMethod(this, [this, image, loops, run] { take(image, loops, run); }, Qt::QueuedConnection);
    };
    try {
        const auto decoder = media::VideoDecoder::open(path);
        int loops = 0;
        bool any = false;       // a picture since the last time at the start
        std::int64_t first = 0; // the time of the first one
        Clock::time_point began = Clock::now(); // when it is due
        Clock::time_point ends = began;         // when the last picture so far has had its time
        for (;;) {
            {
                const std::lock_guard lock(mutex_);
                if (stop_) return;
            }
            const auto frame = decoder->next();
            if (frame == nullptr) {
                if (!any) throw std::runtime_error("there are no pictures in it");
                decoder->seek(0);
                any = false;
                began = ends;
                ++loops;
                continue;
            }
            if (frame->holder == nullptr) continue;
            if (!any) {
                first = frame->ptsNs;
                any = true;
            }
            auto due = began + std::chrono::nanoseconds(frame->ptsNs - first);
            const auto length = std::chrono::nanoseconds(std::max<std::int64_t>(frame->durationNs, 1'000'000));
            const auto late = Clock::now() - due;
            if (late > std::chrono::seconds(1)) {
                // Far behind (the computer slept, or cannot keep up): carry on from here, not racing to catch up.
                began += late;
                due += late;
            }
            ends = due + length;
            if (late > length && late <= std::chrono::seconds(1)) continue; // its time has passed
            const QImage image = Thumbnails::toImage(*frame, kMaxHeight);
            {
                std::unique_lock lock(mutex_);
                if (wake_.wait_until(lock, due, [this] { return stop_; })) return;
            }
            post(image, loops);
        }
    } catch (const std::exception& e) {
        const QString why = QString::fromUtf8(e.what());
        QMetaObject::invokeMethod(this, [this, why, run] { fail(why, run); }, Qt::QueuedConnection);
    }
}

void LampVideo::take(const QImage& image, int loops, quint64 run)
{
    if (run != run_ || image.isNull()) return;
    const bool had = ready();
    image_ = image;
    imageNew_ = true;
    ++shown_;
    loops_ = loops;
    if (!had) emit readyChanged();
    emit frameShown();
    update();
}

void LampVideo::fail(const QString& why, quint64 run)
{
    if (run != run_) return;
    error_ = tr("%1 cannot be played: %2").arg(QFileInfo(source_.toLocalFile()).fileName(), why);
    emit errorChanged();
}

void LampVideo::geometryChange(const QRectF& now, const QRectF& before)
{
    QQuickItem::geometryChange(now, before);
    update();
}

QSGNode* LampVideo::updatePaintNode(QSGNode* old, UpdatePaintNodeData*)
{
    auto* node = static_cast<QSGImageNode*>(old);
    if (image_.isNull() || width() <= 0 || height() <= 0) {
        delete node;
        return nullptr;
    }
    const bool made = node == nullptr;
    if (made) {
        node = window()->createImageNode();
        node->setOwnsTexture(true);
        node->setFiltering(QSGTexture::Linear);
    }
    if (made || imageNew_) {
        node->setTexture(window()->createTextureFromImage(image_, QQuickWindow::TextureIsOpaque));
        imageNew_ = false;
    }
    // The middle of the picture, in the item's proportions.
    const QSizeF whole = image_.size();
    const QSizeF part = size().scaled(whole, Qt::KeepAspectRatio);
    node->setSourceRect(QRectF((whole.width() - part.width()) / 2, (whole.height() - part.height()) / 2, part.width(), part.height()));
    node->setRect(boundingRect());
    return node;
}

} // namespace canawesome::app
