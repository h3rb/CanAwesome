// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// Zero-copy hardware encode on Windows: capture texture (BGRA) -> D3D11 video processor -> NV12 texture
// from an FFmpeg D3D11 frame pool -> NVENC / AMF / Media Foundation. Pixels never leave the GPU.
//
// Why FFmpeg over driving Media Foundation directly: one API for all three vendors plus muxing, the same
// library the editor needs for import and export, and the same code shape as VA-API on Linux.
// The NV12 conversion runs on the GPU's video engine so every encoder gets the format it handles natively.
#include "canawesome/media/VideoEncoder.hpp"
#include "../ffmpeg/Muxer.hpp"

#include <windows.h>
#include <d3d11_4.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d11va.h>
#include <libavutil/opt.h>
}

#include <winrt/base.h>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

namespace canawesome::media {

namespace {

constexpr std::size_t kMaxQueued = 8; // frames waiting for the encoder before new ones are dropped

std::string averror(int code)
{
    char buf[AV_ERROR_MAX_STRING_SIZE]{};
    av_strerror(code, buf, sizeof(buf));
    return buf;
}

void check(int code, const char* what)
{
    if (code < 0) {
        throw std::runtime_error(std::string(what) + ": " + averror(code));
    }
}

struct FrameDeleter {
    void operator()(AVFrame* f) const { av_frame_free(&f); }
};
using FramePtr = std::unique_ptr<AVFrame, FrameDeleter>;

class D3D11FfmpegEncoder final : public VideoEncoder {
public:
    D3D11FfmpegEncoder(std::shared_ptr<Muxer> muxer, const Origin* origin)
        : muxer_(std::move(muxer)), sharedOrigin_(origin), ownsMuxer_(muxer_ == nullptr)
    {
    }

    ~D3D11FfmpegEncoder() override
    {
        try {
            finish();
        } catch (...) {
        }
        av_buffer_unref(&framesRef_);
        av_buffer_unref(&deviceRef_);
    }

    void open(const EncoderOptions& options, void* device) override
    {
        options_ = options;
        options_.width &= ~1; // NV12 needs even dimensions
        options_.height &= ~1;
        device_.copy_from(static_cast<ID3D11Device*>(device));
        device_->GetImmediateContext(context_.put());
        // A display adapter without a video engine (Microsoft Basic Render Driver on VMs and CI runners) has
        // neither; say so as the std::runtime_error callers expect, not as a winrt::hresult_error.
        videoDevice_ = device_.try_as<ID3D11VideoDevice>();
        videoContext_ = context_.try_as<ID3D11VideoContext>();
        if (!videoDevice_ || !videoContext_) {
            throw std::runtime_error("this graphics adapter has no video engine for hardware encoding");
        }

        deviceRef_ = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA);
        auto* devCtx = reinterpret_cast<AVHWDeviceContext*>(deviceRef_->data);
        auto* d3dCtx = static_cast<AVD3D11VADeviceContext*>(devCtx->hwctx);
        d3dCtx->device = device_.get();
        device_->AddRef(); // FFmpeg releases it
        check(av_hwdevice_ctx_init(deviceRef_), "hwdevice init");
        d3dLock_ = d3dCtx;

        framesRef_ = av_hwframe_ctx_alloc(deviceRef_);
        auto* frames = reinterpret_cast<AVHWFramesContext*>(framesRef_->data);
        frames->format = AV_PIX_FMT_D3D11;
        frames->sw_format = AV_PIX_FMT_NV12;
        frames->width = options_.width;
        frames->height = options_.height;
        // 0 = one texture per surface, allocated on demand and recycled. A fixed pool is a texture array,
        // and NVIDIA's driver refuses NV12 arrays that can be render targets (E_INVALIDARG).
        frames->initial_pool_size = 0;
        static_cast<AVD3D11VAFramesContext*>(frames->hwctx)->BindFlags = D3D11_BIND_RENDER_TARGET;
        check(av_hwframe_ctx_init(framesRef_), "hwframes init");

        // The container decides whether codec headers go out-of-band, which must be set before the codec opens.
        if (ownsMuxer_) muxer_ = std::make_shared<Muxer>(options_.path);
        openCodec();
        stream_ = muxer_->addStream(codec_, options_.title);
        if (ownsMuxer_) muxer_->start();
        worker_ = std::thread([this] { encodeLoop(); });
    }

    bool submit(const capture::VideoFrame& frame) override
    {
        if (frame.kind != capture::NativeKind::D3D11Texture || codec_ == nullptr) {
            return false;
        }
        // Time zero: the recording's origin, or the first frame when this encoder owns its file.
        std::int64_t origin = sharedOrigin_ ? sharedOrigin_->load() : firstNs_;
        if (origin < 0 && sharedOrigin_ == nullptr) origin = firstNs_ = frame.timestampNs;
        if (origin < 0 || frame.timestampNs < origin) {
            return false; // before the recording started
        }
        const std::int64_t pts = framePts(frame.timestampNs - origin, lastPts_);
        if (pts < 0) {
            std::lock_guard lock(mutex_);
            ++stats_.coalesced;
            return true; // not a loss: the next frame carries the same picture
        }
        {
            std::unique_lock lock(mutex_);
            if (options_.offline) space_.wait(lock, [&] { return queue_.size() < kMaxQueued || stopping_; });
            if (queue_.size() >= kMaxQueued) {
                ++stats_.droppedBusy;
                return false;
            }
        }
        FramePtr hw(av_frame_alloc());
        if (av_hwframe_get_buffer(framesRef_, hw.get(), 0) < 0) {
            std::lock_guard lock(mutex_);
            ++stats_.droppedBusy; // every surface is still inside the encoder
            return false;
        }
        convert(frame, reinterpret_cast<ID3D11Texture2D*>(hw->data[0]),
                static_cast<UINT>(reinterpret_cast<std::intptr_t>(hw->data[1])));

        lastPts_ = pts;
        hw->pts = pts; // microseconds, variable frame rate

        {
            std::lock_guard lock(mutex_);
            queue_.push_back(std::move(hw));
            ++stats_.submitted;
        }
        wake_.notify_one();
        return true;
    }

    void finish() override
    {
        if (!worker_.joinable()) {
            return;
        }
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        wake_.notify_one();
        worker_.join();
        if (ownsMuxer_ && muxer_) muxer_->finish(); // a shared file is closed by its recording
        avcodec_free_context(&codec_);
    }

    EncoderStats stats() const override
    {
        std::lock_guard lock(mutex_);
        return stats_;
    }

private:
    void openCodec()
    {
        std::vector<std::string> names;
        const std::string& c = options_.codec;
        if (options_.encoder == "auto") {
            names = {c + "_nvenc", c + "_amf", c + "_mf"};
        } else {
            names = {c + "_" + options_.encoder};
        }
        std::string errors;
        for (const auto& name : names) {
            const AVCodec* encoder = avcodec_find_encoder_by_name(name.c_str());
            if (encoder == nullptr) {
                errors += name + ": not in this FFmpeg build; ";
                continue;
            }
            AVCodecContext* ctx = avcodec_alloc_context3(encoder);
            configure(ctx, name);
            const int rc = avcodec_open2(ctx, encoder, nullptr);
            if (rc == 0) {
                codec_ = ctx;
                stats_.encoderName = name;
                return;
            }
            errors += name + ": " + averror(rc) + "; ";
            avcodec_free_context(&ctx);
        }
        throw std::runtime_error("no hardware encoder opened (" + errors + ")");
    }

    void configure(AVCodecContext* ctx, const std::string& name) const
    {
        ctx->width = options_.width;
        ctx->height = options_.height;
        ctx->time_base = AVRational{1, 1'000'000};
        ctx->framerate = AVRational{options_.fps, 1};
        ctx->pix_fmt = AV_PIX_FMT_D3D11;
        if (muxer_->needsGlobalHeader()) {
            ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        }
        ctx->hw_frames_ctx = av_buffer_ref(framesRef_);
        // A keyframe every second: the editor seeks to any frame by decoding at most one second of video
        // (decision 0012). Some compression efficiency is traded for that (not measured yet).
        ctx->gop_size = options_.fps;
        ctx->max_b_frames = 0; // B-frames add latency and buy little for screen content
        // Rough rule: 0.08 bits per pixel per frame, enough for text-heavy screen content (guess, tune).
        ctx->bit_rate = options_.bitrate > 0
                            ? options_.bitrate
                            : static_cast<std::int64_t>(0.08 * options_.width * options_.height * options_.fps);
        ctx->rc_max_rate = ctx->bit_rate * 2;
        ctx->rc_buffer_size = static_cast<int>(ctx->bit_rate);
        // The video processor writes BT.709 limited range; tag it so players decode the same.
        ctx->color_range = AVCOL_RANGE_MPEG;
        ctx->colorspace = AVCOL_SPC_BT709;
        ctx->color_primaries = AVCOL_PRI_BT709;
        ctx->color_trc = AVCOL_TRC_BT709;
        if (name.find("nvenc") != std::string::npos) {
            av_opt_set(ctx->priv_data, "preset", "p4", 0);  // balanced; p1 is fastest
            av_opt_set(ctx->priv_data, "tune", "hq", 0);
            av_opt_set(ctx->priv_data, "rc", "vbr", 0);
        } else if (name.find("amf") != std::string::npos) {
            av_opt_set(ctx->priv_data, "usage", "transcoding", 0);
            av_opt_set(ctx->priv_data, "quality", "balanced", 0);
        } else if (name.find("_mf") != std::string::npos) {
            av_opt_set_int(ctx->priv_data, "hw_encoding", 1, 0); // never fall back to a software MFT
        }
    }

    // BGRA capture texture -> NV12 slice, scaled to fit with black bars. Runs on the GPU video engine.
    void convert(const capture::VideoFrame& frame, ID3D11Texture2D* target, UINT slice)
    {
        auto* source = static_cast<ID3D11Texture2D*>(frame.texture);
        D3D11_TEXTURE2D_DESC desc{};
        source->GetDesc(&desc);
        d3dLock_->lock(d3dLock_->lock_ctx);
        ensureProcessor(desc.Width, desc.Height);

        // Views are cached per texture. Each entry holds a reference to its texture, so a pointer can never be
        // freed and handed out again for a different texture while the stale view is still cached.
        auto& in = inputViews_[source];
        if (!in.view) {
            D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC vd{};
            vd.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
            winrt::check_hresult(videoDevice_->CreateVideoProcessorInputView(source, enumerator_.get(), &vd, in.view.put()));
            in.texture.copy_from(source);
        }
        // Keyed by texture AND slice: with initial_pool_size 0 every FFmpeg surface is its own texture at
        // slice 0, so a slice-only key wrote every frame into the first surface and left the rest
        // uninitialised (all-zero NV12, which plays as solid green).
        auto& out = outputViews_[{target, slice}];
        if (!out.view) {
            D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC vd{};
            vd.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2DARRAY;
            vd.Texture2DArray.FirstArraySlice = slice;
            vd.Texture2DArray.ArraySize = 1;
            winrt::check_hresult(videoDevice_->CreateVideoProcessorOutputView(target, enumerator_.get(), &vd, out.view.put()));
            out.texture.copy_from(target);
        }

        const RECT src{frame.crop.x, frame.crop.y, frame.crop.x + frame.crop.width, frame.crop.y + frame.crop.height};
        // Fit the crop inside the output, keeping its aspect ratio.
        const double scale = std::min(static_cast<double>(options_.width) / frame.crop.width,
                                      static_cast<double>(options_.height) / frame.crop.height);
        const LONG w = static_cast<LONG>(frame.crop.width * scale) & ~1;
        const LONG h = static_cast<LONG>(frame.crop.height * scale) & ~1;
        const LONG x = ((options_.width - w) / 2) & ~1;
        const LONG y = ((options_.height - h) / 2) & ~1;
        const RECT dst{x, y, x + w, y + h};
        videoContext_->VideoProcessorSetStreamSourceRect(processor_.get(), 0, TRUE, &src);
        videoContext_->VideoProcessorSetStreamDestRect(processor_.get(), 0, TRUE, &dst);

        D3D11_VIDEO_PROCESSOR_STREAM stream{};
        stream.Enable = TRUE;
        stream.pInputSurface = in.view.get();
        const HRESULT hr = videoContext_->VideoProcessorBlt(processor_.get(), out.view.get(), 0, 1, &stream);
        d3dLock_->unlock(d3dLock_->lock_ctx);
        winrt::check_hresult(hr);
    }

    void ensureProcessor(UINT inWidth, UINT inHeight)
    {
        if (processor_ && inWidth == inWidth_ && inHeight == inHeight_) {
            return;
        }
        inputViews_.clear(); // views belong to the old enumerator
        outputViews_.clear();
        inWidth_ = inWidth;
        inHeight_ = inHeight;
        D3D11_VIDEO_PROCESSOR_CONTENT_DESC cd{};
        cd.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
        cd.InputWidth = inWidth;
        cd.InputHeight = inHeight;
        cd.OutputWidth = static_cast<UINT>(options_.width);
        cd.OutputHeight = static_cast<UINT>(options_.height);
        cd.Usage = D3D11_VIDEO_USAGE_OPTIMAL_SPEED;
        enumerator_ = nullptr;
        processor_ = nullptr;
        winrt::check_hresult(videoDevice_->CreateVideoProcessorEnumerator(&cd, enumerator_.put()));
        winrt::check_hresult(videoDevice_->CreateVideoProcessor(enumerator_.get(), 0, processor_.put()));

        D3D11_VIDEO_PROCESSOR_COLOR_SPACE in{};
        in.RGB_Range = 0; // full-range RGB from the compositor
        D3D11_VIDEO_PROCESSOR_COLOR_SPACE out{};
        out.YCbCr_Matrix = 1; // BT.709
        out.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
        videoContext_->VideoProcessorSetStreamColorSpace(processor_.get(), 0, &in);
        videoContext_->VideoProcessorSetOutputColorSpace(processor_.get(), &out);
        videoContext_->VideoProcessorSetStreamFrameFormat(processor_.get(), 0, D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
        videoContext_->VideoProcessorSetStreamAutoProcessingMode(processor_.get(), 0, FALSE);
        const D3D11_VIDEO_COLOR black{{0.0625f, 0.5f, 0.5f, 1.0f}}; // Y, Cb, Cr in limited range
        videoContext_->VideoProcessorSetOutputBackgroundColor(processor_.get(), TRUE, &black);
    }

    void encodeLoop()
    {
        AVPacket* packet = av_packet_alloc();
        for (;;) {
            FramePtr frame;
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock, [&] { return stopping_ || !queue_.empty(); });
                if (queue_.empty()) {
                    break; // stopping and drained
                }
                frame = std::move(queue_.front());
                queue_.pop_front();
            }
            space_.notify_all();
            if (avcodec_send_frame(codec_, frame.get()) == 0) {
                writePackets(packet);
            }
        }
        avcodec_send_frame(codec_, nullptr); // flush
        writePackets(packet);
        av_packet_free(&packet);
    }

    void writePackets(AVPacket* packet)
    {
        while (avcodec_receive_packet(codec_, packet) == 0) {
            const auto size = static_cast<std::uint64_t>(packet->size);
            muxer_->write(packet, codec_->time_base, stream_); // unrefs the packet
            std::lock_guard lock(mutex_);
            ++stats_.packets;
            stats_.bytes += size;
        }
    }

    EncoderOptions options_;
    winrt::com_ptr<ID3D11Device> device_;
    winrt::com_ptr<ID3D11DeviceContext> context_;
    winrt::com_ptr<ID3D11VideoDevice> videoDevice_;
    winrt::com_ptr<ID3D11VideoContext> videoContext_;
    winrt::com_ptr<ID3D11VideoProcessorEnumerator> enumerator_;
    winrt::com_ptr<ID3D11VideoProcessor> processor_;
    template <typename View>
    struct CachedView {
        winrt::com_ptr<ID3D11Texture2D> texture; // pins the key's address while the view is cached
        winrt::com_ptr<View> view;
    };
    std::map<ID3D11Texture2D*, CachedView<ID3D11VideoProcessorInputView>> inputViews_;
    std::map<std::pair<ID3D11Texture2D*, UINT>, CachedView<ID3D11VideoProcessorOutputView>> outputViews_;
    UINT inWidth_ = 0;
    UINT inHeight_ = 0;

    AVBufferRef* deviceRef_ = nullptr;
    AVBufferRef* framesRef_ = nullptr;
    AVD3D11VADeviceContext* d3dLock_ = nullptr;
    AVCodecContext* codec_ = nullptr;
    std::shared_ptr<Muxer> muxer_;
    const Origin* sharedOrigin_ = nullptr;
    bool ownsMuxer_ = true;
    AVStream* stream_ = nullptr;

    std::int64_t firstNs_ = -1;
    std::int64_t lastPts_ = -1;

    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::condition_variable space_; // offline: the queue has room again
    std::deque<FramePtr> queue_;
    bool stopping_ = false;
    EncoderStats stats_;
    std::thread worker_;
};

} // namespace

std::unique_ptr<VideoEncoder> createPlatformEncoder(std::shared_ptr<Muxer> muxer, const Origin* origin)
{
    return std::make_unique<D3D11FfmpegEncoder>(std::move(muxer), origin);
}

std::unique_ptr<VideoEncoder> createHardwareEncoder()
{
    return createPlatformEncoder(nullptr, nullptr);
}

} // namespace canawesome::media
