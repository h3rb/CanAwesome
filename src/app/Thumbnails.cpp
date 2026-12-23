// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Thumbnails.hpp"

#include "canawesome/media/VideoDecoder.hpp"

#include <QRunnable>
#include <QThread>
#include <QUrl>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <iterator>

namespace canawesome::app {

namespace {

class Response : public QQuickImageResponse, public QRunnable {
public:
    Response(Thumbnails* owner, QString path, qint64 ms, int height)
        : owner_(owner), path_(std::move(path)), ms_(ms), height_(height)
    {
        setAutoDelete(false); // the engine deletes it after `finished`
    }

    void run() override
    {
        if (!cancelled_) image_ = owner_->frameAt(path_, ms_, height_);
        emit finished();
    }
    // The picture scrolled away or the clip went: skip the decode if it hasn't started.
    void cancel() override { cancelled_ = true; }
    QQuickTextureFactory* textureFactory() const override { return QQuickTextureFactory::textureFactoryForImage(image_); }
    QString errorString() const override { return image_.isNull() ? QStringLiteral("cannot read a frame of ") + path_ : QString(); }

private:
    Thumbnails* owner_;
    QString path_;
    qint64 ms_;
    int height_;
    QImage image_;
    std::atomic<bool> cancelled_{false};
};

int clampByte(int v)
{
    return std::clamp(v, 0, 255);
}

constexpr std::size_t kIdleDecoders = 2;

} // namespace

Thumbnails::Thumbnails()
{
    // One low-priority worker: thumbnails are a nicety and must never compete with playback, export or the
    // rest of the machine.
    pool_.setMaxThreadCount(1);
    pool_.setThreadPriority(QThread::LowestPriority);
}

Thumbnails::~Thumbnails()
{
    pool_.waitForDone(); // the jobs use idle_
}

QQuickImageResponse* Thumbnails::requestImageResponse(const QString& id, const QSize& requestedSize)
{
    // <percent-encoded path>@<milliseconds>
    const qsizetype at = id.lastIndexOf(QLatin1Char('@'));
    const QString path = QUrl::fromPercentEncoding(id.left(at).toUtf8());
    const qint64 ms = at >= 0 ? id.mid(at + 1).toLongLong() : 0;
    const int height = requestedSize.height() > 0 ? std::min(requestedSize.height(), 360) : 72;
    auto* response = new Response(this, path, ms, height);
    pool_.start(response);
    return response;
}

QImage Thumbnails::frameAt(const QString& path, qint64 ms, int height)
{
    std::unique_ptr<media::VideoDecoder> decoder;
    {
        const std::lock_guard lock(mutex_);
        const auto found = std::find_if(idle_.rbegin(), idle_.rend(), [&](const auto& e) { return e.first == path; });
        if (found != idle_.rend()) {
            decoder = std::move(found->second);
            idle_.erase(std::next(found).base());
        }
    }
    QImage image;
    try {
        // On the CPU with one thread, never the GPU: the preview and export own the hardware decoders.
        if (decoder == nullptr) {
            media::DecoderOptions options;
            options.hardware = "software";
            options.threads = 1;
            decoder = media::VideoDecoder::open(path.toStdString(), options);
        }
        const std::int64_t t = std::clamp<std::int64_t>(ms * 1'000'000, 0, std::max<std::int64_t>(decoder->info().durationNs - 1, 0));
        // Only the keyframe at or before t: one decode per picture, however long the file's keyframe interval.
        decoder->seek(t);
        if (const auto f = decoder->next(); f != nullptr && f->holder != nullptr) image = toImage(*f, height);
    } catch (const std::exception&) {
        return {}; // missing or unreadable: the clip shows without pictures
    }
    const std::lock_guard lock(mutex_);
    idle_.emplace_back(path, std::move(decoder));
    if (idle_.size() > kIdleDecoders) idle_.erase(idle_.begin());
    return image;
}

QImage Thumbnails::toImage(const media::DecodedFrame& f, int height)
{
    if (f.width <= 0 || f.height <= 0 || f.planes[0] == nullptr || height <= 0) return {};
    const int h = std::min(height, f.height);
    const int w = std::max(1, static_cast<int>(static_cast<std::int64_t>(f.width) * h / f.height));
    QImage out(w, h, QImage::Format_RGB32);
    // Fixed-point BT.709 or BT.601, limited or full range (x 1024).
    const int ys = f.fullRange ? 1024 : 1192;
    const int cs = f.fullRange ? 1024 : 1166;
    const int rv = f.bt601 ? 1436 : 1613;
    const int gu = f.bt601 ? 352 : 192;
    const int gv = f.bt601 ? 731 : 479;
    const int bu = f.bt601 ? 1815 : 1900;
    const int y0 = f.fullRange ? 0 : 16;
    for (int y = 0; y < h; ++y) {
        const int sy = static_cast<int>(static_cast<std::int64_t>(y) * f.height / h);
        const std::uint8_t* yRow = f.planes[0] + static_cast<std::ptrdiff_t>(sy) * f.strides[0];
        const std::uint8_t* c1 = f.planes[1] + static_cast<std::ptrdiff_t>(sy / 2) * f.strides[1];
        const std::uint8_t* c2 = f.layout != media::PlaneLayout::Nv12 ? f.planes[2] + static_cast<std::ptrdiff_t>(sy / 2) * f.strides[2] : nullptr;
        auto* line = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < w; ++x) {
            const int sx = static_cast<int>(static_cast<std::int64_t>(x) * f.width / w);
            int u = 0;
            int v = 0;
            if (c2 != nullptr) {
                u = c1[sx / 2];
                v = c2[sx / 2];
            } else {
                u = c1[(sx / 2) * 2];
                v = c1[(sx / 2) * 2 + 1];
            }
            const int yy = (yRow[sx] - y0) * ys;
            u = (u - 128) * cs / 1024;
            v = (v - 128) * cs / 1024;
            line[x] = qRgb(clampByte((yy + rv * v) / 1024), clampByte((yy - gu * u - gv * v) / 1024), clampByte((yy + bu * u) / 1024));
        }
    }
    return out;
}

} // namespace canawesome::app
