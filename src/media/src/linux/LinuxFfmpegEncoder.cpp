// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
// Linux video encode through FFmpeg. Encoders, tried in order for --encoder auto:
//   vaapi: VA-API (Intel, AMD, and Mesa's d3d12 driver under WSL2). Frames are converted to NV12 by the VA
//          video processor (VPP) on the GPU: DMA-BUF frames are imported with no copy, shared-memory frames
//          are uploaded first. If VPP is missing, libswscale converts on the CPU.
//   nvenc: NVIDIA's encoder from CPU NV12 frames (NVIDIA's Linux driver has no VA-API encode).
//   software: libx264 (or libopenh264), so a recording never fails outright; flagged in the stats.
//             OpenH264 takes only YUV420P, so the CPU path converts to whichever format the encoder takes.
// Shared-memory frames are copied once (into a VA surface, or by swscale) inside the capture callback,
// because PipeWire reuses the buffer as soon as the callback returns.
#include "canawesome/media/VideoEncoder.hpp"
#include "../ffmpeg/FitScaler.hpp"
#include "../ffmpeg/Muxer.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_vaapi.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
}

#include <va/va.h>
#include <va/va_drmcommon.h>

#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

namespace canawesome::media {

namespace {

constexpr std::size_t kMaxQueued = 8; // frames waiting for the encoder before new ones are dropped

constexpr std::uint32_t fourcc(char a, char b, char c, char d)
{
    return static_cast<std::uint32_t>(a) | (static_cast<std::uint32_t>(b) << 8) | (static_cast<std::uint32_t>(c) << 16) |
           (static_cast<std::uint32_t>(d) << 24);
}
constexpr std::uint32_t kXR24 = fourcc('X', 'R', '2', '4');
constexpr std::uint32_t kAR24 = fourcc('A', 'R', '2', '4');
constexpr std::uint32_t kXB24 = fourcc('X', 'B', '2', '4');
constexpr std::uint32_t kAB24 = fourcc('A', 'B', '2', '4');

AVPixelFormat avFormatOf(std::uint32_t drm)
{
    switch (drm) {
    case kXR24: return AV_PIX_FMT_BGR0;
    case kAR24: return AV_PIX_FMT_BGRA;
    case kXB24: return AV_PIX_FMT_RGB0;
    case kAB24: return AV_PIX_FMT_RGBA;
    default: return AV_PIX_FMT_NONE;
    }
}

// VA fourcc for the same memory layout (B, G, R, X bytes = VA_FOURCC_BGRX).
std::uint32_t vaFourccOf(std::uint32_t drm)
{
    switch (drm) {
    case kXR24: return VA_FOURCC_BGRX;
    case kAR24: return VA_FOURCC_BGRA;
    case kXB24: return VA_FOURCC_RGBX;
    case kAB24: return VA_FOURCC_RGBA;
    default: return 0;
    }
}

std::string averror(int code)
{
    char buf[AV_ERROR_MAX_STRING_SIZE]{};
    av_strerror(code, buf, sizeof(buf));
    return buf;
}

void check(int code, const char* what)
{
    if (code < 0) throw std::runtime_error(std::string(what) + ": " + averror(code));
}

void vaCheck(VAStatus s, const char* what)
{
    if (s != VA_STATUS_SUCCESS) throw std::runtime_error(std::string(what) + ": " + vaErrorStr(s));
}

class LinuxFfmpegEncoder final : public VideoEncoder {
public:
    LinuxFfmpegEncoder(std::shared_ptr<Muxer> muxer, const Origin* origin)
        : muxer_(std::move(muxer)), sharedOrigin_(origin), ownsMuxer_(muxer_ == nullptr)
    {
    }

    ~LinuxFfmpegEncoder() override
    {
        try {
            finish();
        } catch (...) {
        }
        destroyVpp();
        av_buffer_unref(&framesRef_);
        av_buffer_unref(&deviceRef_);
    }

    void open(const EncoderOptions& options, void* /*device*/) override
    {
        options_ = options;
        options_.width &= ~1; // NV12 needs even dimensions
        options_.height &= ~1;
        if (ownsMuxer_) muxer_ = std::make_shared<Muxer>(options_.path);
        openCodec();
        stream_ = muxer_->addStream(codec_, options_.title);
        if (ownsMuxer_) muxer_->start();
        worker_ = std::thread([this] { encodeLoop(); });
    }

    bool submit(const capture::VideoFrame& frame) override
    {
        if (codec_ == nullptr || frame.crop.empty()) return false;
        std::int64_t origin = sharedOrigin_ ? sharedOrigin_->load() : firstNs_;
        if (origin < 0 && sharedOrigin_ == nullptr) origin = firstNs_ = frame.timestampNs;
        if (origin < 0 || frame.timestampNs < origin) return false; // before the recording started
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

        FramePtr out;
        try {
            if (frame.kind == capture::NativeKind::DmaBuf) {
                out = convertDmaBuf(frame);
            } else if (frame.kind == capture::NativeKind::Memory) {
                out = vppReady() ? uploadAndConvert(frame) : convertOnCpu(frame);
            }
        } catch (const std::exception& e) {
            std::lock_guard lock(mutex_);
            if (stats_.encoderName.find("ERROR") == std::string::npos) stats_.encoderName += std::string(" ERROR ") + e.what();
            ++stats_.droppedBusy;
            return false;
        }
        if (!out) {
            std::lock_guard lock(mutex_);
            ++stats_.droppedBusy;
            return false;
        }

        lastPts_ = pts;
        out->pts = pts; // microseconds, variable frame rate
        {
            std::lock_guard lock(mutex_);
            queue_.push_back(std::move(out));
            ++stats_.submitted;
        }
        wake_.notify_one();
        return true;
    }

    void finish() override
    {
        if (!worker_.joinable()) return;
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        wake_.notify_one();
        worker_.join();
        if (ownsMuxer_ && muxer_) muxer_->finish();
        avcodec_free_context(&codec_);
    }

    EncoderStats stats() const override
    {
        std::lock_guard lock(mutex_);
        return stats_;
    }

private:
    enum class Kind { Vaapi, Nvenc, Software };

    void openCodec()
    {
        std::vector<Kind> order;
        const std::string& e = options_.encoder;
        if (e == "auto") order = {Kind::Vaapi, Kind::Nvenc, Kind::Software};
        else if (e == "vaapi") order = {Kind::Vaapi};
        else if (e == "nvenc") order = {Kind::Nvenc};
        else if (e == "software" || e == "x264") order = {Kind::Software};
        else throw std::runtime_error("unknown --encoder " + e + " (auto, vaapi, nvenc, software)");

        std::string errors;
        for (Kind k : order) {
            try {
                tryOpen(k);
                return;
            } catch (const std::exception& ex) {
                errors += std::string(ex.what()) + "; ";
                avcodec_free_context(&codec_);
                av_buffer_unref(&framesRef_);
                av_buffer_unref(&deviceRef_);
                destroyVpp();
            }
        }
        throw std::runtime_error("no video encoder opened (" + errors + ")");
    }

    void tryOpen(Kind kind)
    {
        const std::string& c = options_.codec;
        std::vector<std::string> names;
        if (kind == Kind::Vaapi) names = {c + "_vaapi"};
        else if (kind == Kind::Nvenc) names = {c + "_nvenc"};
        else names = c == "hevc" ? std::vector<std::string>{"libx265"} : std::vector<std::string>{"libx264", "libopenh264"};

        if (kind == Kind::Vaapi) {
            // NULL device: FFmpeg tries the DRM render nodes, then X11 ($DISPLAY), which is how WSL2 reaches
            // Mesa's d3d12 driver (no /dev/dri there). LIBVA_DRIVER_NAME picks the driver when needed.
            check(av_hwdevice_ctx_create(&deviceRef_, AV_HWDEVICE_TYPE_VAAPI, nullptr, nullptr, 0), "VA-API device");
            framesRef_ = av_hwframe_ctx_alloc(deviceRef_);
            auto* frames = reinterpret_cast<AVHWFramesContext*>(framesRef_->data);
            frames->format = AV_PIX_FMT_VAAPI;
            frames->sw_format = AV_PIX_FMT_NV12;
            frames->width = options_.width;
            frames->height = options_.height;
            frames->initial_pool_size = 20; // encoder references plus our queue
            check(av_hwframe_ctx_init(framesRef_), "VA-API frames");
            initVpp();
        }

        std::string errors;
        for (const auto& name : names) {
            const AVCodec* encoder = avcodec_find_encoder_by_name(name.c_str());
            if (encoder == nullptr) {
                errors += name + ": not in this FFmpeg build; ";
                continue;
            }
            AVCodecContext* ctx = avcodec_alloc_context3(encoder);
            configure(ctx, encoder, name, kind);
            const int rc = avcodec_open2(ctx, encoder, nullptr);
            if (rc == 0) {
                codec_ = ctx;
                kind_ = kind;
                std::lock_guard lock(mutex_);
                stats_.encoderName = name + (kind == Kind::Software ? " (software)" : "");
                return;
            }
            errors += name + ": " + averror(rc) + "; ";
            avcodec_free_context(&ctx);
        }
        throw std::runtime_error(errors);
    }

    void configure(AVCodecContext* ctx, const AVCodec* encoder, const std::string& name, Kind kind) const
    {
        ctx->width = options_.width;
        ctx->height = options_.height;
        ctx->time_base = AVRational{1, 1'000'000};
        ctx->framerate = AVRational{options_.fps, 1};
        ctx->pix_fmt = kind == Kind::Vaapi ? AV_PIX_FMT_VAAPI : cpuInputFormat(ctx, encoder);
        if (kind == Kind::Vaapi) ctx->hw_frames_ctx = av_buffer_ref(framesRef_);
        if (muxer_->needsGlobalHeader()) ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        // A keyframe every second: the editor seeks to any frame by decoding at most one second of video
        // (decision 0012). Some compression efficiency is traded for that (not measured yet).
        ctx->gop_size = options_.fps;
        ctx->max_b_frames = 0;
        ctx->bit_rate = options_.bitrate > 0
                            ? options_.bitrate
                            : static_cast<std::int64_t>(0.08 * options_.width * options_.height * options_.fps);
        ctx->rc_max_rate = ctx->bit_rate * 2;
        ctx->rc_buffer_size = static_cast<int>(ctx->bit_rate);
        ctx->color_range = AVCOL_RANGE_MPEG;
        ctx->colorspace = AVCOL_SPC_BT709;
        ctx->color_primaries = AVCOL_PRI_BT709;
        ctx->color_trc = AVCOL_TRC_BT709;
        if (name.find("nvenc") != std::string::npos) {
            av_opt_set(ctx->priv_data, "preset", "p4", 0);
            av_opt_set(ctx->priv_data, "tune", "hq", 0);
            av_opt_set(ctx->priv_data, "rc", "vbr", 0);
        } else if (name == "libx264" || name == "libx265") {
            av_opt_set(ctx->priv_data, "preset", "veryfast", 0);
        } else if (kind == Kind::Vaapi) {
            av_opt_set(ctx->priv_data, "rc_mode", "VBR", 0);
        }
    }

    // ---- CPU path: libswscale into the encoder's format (black bars around the fitted picture) ----

    FramePtr convertOnCpu(const capture::VideoFrame& frame)
    {
        const AVPixelFormat src = avFormatOf(frame.drmFormat);
        if (src == AV_PIX_FMT_NONE || frame.data == nullptr) return nullptr;
        // VA-API uploads NV12; a CPU encoder takes the format it opened with.
        const AVPixelFormat dst = kind_ == Kind::Vaapi ? AV_PIX_FMT_NV12 : codec_->pix_fmt;
        FramePtr nv12 = scaler_.convert(frame.data, frame.stride, src, frame.crop, options_.width, options_.height, dst);
        if (kind_ != Kind::Vaapi) return nv12;

        FramePtr hw(av_frame_alloc());
        if (av_hwframe_get_buffer(framesRef_, hw.get(), 0) < 0) return nullptr; // every surface is in use
        check(av_hwframe_transfer_data(hw.get(), nv12.get(), 0), "upload NV12");
        return hw;
    }

    // ---- GPU path: VA-API video processor, crop + scale + RGB->NV12 in one pass ----

    VADisplay vaDisplay() const
    {
        auto* dev = reinterpret_cast<AVHWDeviceContext*>(deviceRef_->data);
        return static_cast<AVVAAPIDeviceContext*>(dev->hwctx)->display;
    }

    void initVpp()
    {
        if (options_.convert == "cpu") return;
        VADisplay dpy = vaDisplay();
        const int count = vaMaxNumEntrypoints(dpy);
        std::vector<VAEntrypoint> eps(static_cast<std::size_t>(std::max(count, 1)));
        int n = 0;
        if (vaQueryConfigEntrypoints(dpy, VAProfileNone, eps.data(), &n) != VA_STATUS_SUCCESS) return;
        if (std::find(eps.begin(), eps.begin() + n, VAEntrypointVideoProc) == eps.begin() + n) return;
        if (vaCreateConfig(dpy, VAProfileNone, VAEntrypointVideoProc, nullptr, 0, &vppConfig_) != VA_STATUS_SUCCESS) return;
        if (vaCreateContext(dpy, vppConfig_, options_.width, options_.height, VA_PROGRESSIVE, nullptr, 0, &vppContext_) !=
            VA_STATUS_SUCCESS) {
            vaDestroyConfig(dpy, vppConfig_);
            vppConfig_ = VA_INVALID_ID;
            return;
        }
        vpp_ = true;
    }

    void destroyVpp()
    {
        if (!deviceRef_) return;
        VADisplay dpy = vaDisplay();
        if (uploadImage_.image_id != VA_INVALID_ID) vaDestroyImage(dpy, uploadImage_.image_id);
        if (uploadSurface_ != VA_INVALID_SURFACE) vaDestroySurfaces(dpy, &uploadSurface_, 1);
        if (vppContext_ != VA_INVALID_ID) vaDestroyContext(dpy, vppContext_);
        if (vppConfig_ != VA_INVALID_ID) vaDestroyConfig(dpy, vppConfig_);
        uploadImage_.image_id = VA_INVALID_ID;
        uploadSurface_ = VA_INVALID_SURFACE;
        vppContext_ = VA_INVALID_ID;
        vppConfig_ = VA_INVALID_ID;
        vpp_ = false;
    }

    bool vppReady() const { return kind_ == Kind::Vaapi && vpp_ && !vppFailed_; }

    // Runs the video processor from `source` into a new NV12 surface and waits until it has read the source.
    FramePtr process(VASurfaceID source, const capture::Rect& crop)
    {
        FramePtr hw(av_frame_alloc());
        if (av_hwframe_get_buffer(framesRef_, hw.get(), 0) < 0) return nullptr;
        const auto target = static_cast<VASurfaceID>(reinterpret_cast<std::uintptr_t>(hw->data[3]));
        const Placement p = fit(crop, options_.width, options_.height);
        VARectangle in{static_cast<int16_t>(crop.x), static_cast<int16_t>(crop.y), static_cast<uint16_t>(crop.width),
                       static_cast<uint16_t>(crop.height)};
        VARectangle out{static_cast<int16_t>(p.x), static_cast<int16_t>(p.y), static_cast<uint16_t>(p.w),
                        static_cast<uint16_t>(p.h)};
        VAProcPipelineParameterBuffer params{};
        params.surface = source;
        params.surface_region = &in;
        params.output_region = &out;
        params.output_background_color = 0xff000000; // black bars
        params.surface_color_standard = VAProcColorStandardSRGB;
        params.output_color_standard = VAProcColorStandardBT709;
        VADisplay dpy = vaDisplay();
        VABufferID buffer = VA_INVALID_ID;
        vaCheck(vaCreateBuffer(dpy, vppContext_, VAProcPipelineParameterBufferType, sizeof(params), 1, &params, &buffer),
                "VPP parameters");
        VAStatus s = vaBeginPicture(dpy, vppContext_, target);
        if (s == VA_STATUS_SUCCESS) s = vaRenderPicture(dpy, vppContext_, &buffer, 1);
        if (s == VA_STATUS_SUCCESS) s = vaEndPicture(dpy, vppContext_);
        vaDestroyBuffer(dpy, buffer);
        vaCheck(s, "VPP");
        // The source goes back to the compositor when we return; it must be fully read by then.
        vaCheck(vaSyncSurface(dpy, target), "VPP sync");
        return hw;
    }

    // Shared memory: copy rows into a VA surface (the one CPU copy), then convert on the GPU.
    FramePtr uploadAndConvert(const capture::VideoFrame& frame)
    {
        const std::uint32_t fmt = vaFourccOf(frame.drmFormat);
        if (fmt == 0 || frame.data == nullptr) return nullptr;
        VADisplay dpy = vaDisplay();
        try {
            if (uploadSurface_ == VA_INVALID_SURFACE || uploadW_ != frame.width || uploadH_ != frame.height ||
                uploadFourcc_ != fmt) {
                if (uploadImage_.image_id != VA_INVALID_ID) vaDestroyImage(dpy, uploadImage_.image_id);
                if (uploadSurface_ != VA_INVALID_SURFACE) vaDestroySurfaces(dpy, &uploadSurface_, 1);
                uploadImage_.image_id = VA_INVALID_ID;
                VASurfaceAttrib attr{};
                attr.type = VASurfaceAttribPixelFormat;
                attr.flags = VA_SURFACE_ATTRIB_SETTABLE;
                attr.value.type = VAGenericValueTypeInteger;
                attr.value.value.i = static_cast<int>(fmt);
                vaCheck(vaCreateSurfaces(dpy, VA_RT_FORMAT_RGB32, static_cast<unsigned>(frame.width),
                                         static_cast<unsigned>(frame.height), &uploadSurface_, 1, &attr, 1),
                        "RGB surface");
                VAImageFormat imageFormat{};
                imageFormat.fourcc = fmt;
                imageFormat.byte_order = VA_LSB_FIRST;
                imageFormat.bits_per_pixel = 32;
                vaCheck(vaCreateImage(dpy, &imageFormat, frame.width, frame.height, &uploadImage_), "RGB image");
                uploadW_ = frame.width;
                uploadH_ = frame.height;
                uploadFourcc_ = fmt;
            }
            void* mapped = nullptr;
            vaCheck(vaMapBuffer(dpy, uploadImage_.buf, &mapped), "map RGB image");
            auto* dst = static_cast<std::uint8_t*>(mapped) + uploadImage_.offsets[0];
            const std::size_t row = static_cast<std::size_t>(frame.width) * 4;
            for (int y = 0; y < frame.height; ++y) {
                std::memcpy(dst + static_cast<std::size_t>(y) * uploadImage_.pitches[0],
                            frame.data + static_cast<std::ptrdiff_t>(y) * frame.stride, row);
            }
            vaUnmapBuffer(dpy, uploadImage_.buf);
            vaCheck(vaPutImage(dpy, uploadSurface_, uploadImage_.image_id, 0, 0, static_cast<unsigned>(frame.width),
                               static_cast<unsigned>(frame.height), 0, 0, static_cast<unsigned>(frame.width),
                               static_cast<unsigned>(frame.height)),
                    "upload RGB");
            return process(uploadSurface_, frame.crop);
        } catch (const std::exception& e) {
            // This driver cannot do it: fall back to swscale for the rest of the recording.
            vppFailed_ = true;
            std::lock_guard lock(mutex_);
            stats_.encoderName += std::string(" (GPU convert failed: ") + e.what() + "; CPU convert)";
            return convertOnCpu(frame);
        }
    }

    // DMA-BUF: import the compositor's buffer as a VA surface (no copy) and convert on the GPU.
    FramePtr convertDmaBuf(const capture::VideoFrame& frame)
    {
        if (!vppReady()) throw std::runtime_error("DMA-BUF frames need VA-API with a video processor");
        const std::uint32_t fmt = vaFourccOf(frame.drmFormat);
        if (fmt == 0 || frame.planeCount < 1) return nullptr;
        VADRMPRIMESurfaceDescriptor desc{};
        desc.fourcc = fmt;
        desc.width = static_cast<uint32_t>(frame.width);
        desc.height = static_cast<uint32_t>(frame.height);
        desc.num_objects = 1;
        desc.objects[0].fd = frame.planes[0].fd;
        desc.objects[0].size = static_cast<uint32_t>(frame.planes[0].offset + frame.planes[0].stride * static_cast<std::uint32_t>(frame.height));
        desc.objects[0].drm_format_modifier = frame.modifier;
        desc.num_layers = 1;
        desc.layers[0].drm_format = frame.drmFormat;
        desc.layers[0].num_planes = static_cast<uint32_t>(frame.planeCount);
        for (int i = 0; i < frame.planeCount; ++i) {
            desc.layers[0].object_index[i] = 0;
            desc.layers[0].offset[i] = frame.planes[i].offset;
            desc.layers[0].pitch[i] = frame.planes[i].stride;
        }
        VASurfaceAttrib attrs[2]{};
        attrs[0].type = VASurfaceAttribMemoryType;
        attrs[0].flags = VA_SURFACE_ATTRIB_SETTABLE;
        attrs[0].value.type = VAGenericValueTypeInteger;
        attrs[0].value.value.i = VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2;
        attrs[1].type = VASurfaceAttribExternalBufferDescriptor;
        attrs[1].flags = VA_SURFACE_ATTRIB_SETTABLE;
        attrs[1].value.type = VAGenericValueTypePointer;
        attrs[1].value.value.p = &desc;
        VADisplay dpy = vaDisplay();
        VASurfaceID source = VA_INVALID_SURFACE;
        vaCheck(vaCreateSurfaces(dpy, VA_RT_FORMAT_RGB32, desc.width, desc.height, &source, 1, attrs, 2), "import DMA-BUF");
        FramePtr out;
        try {
            out = process(source, frame.crop);
        } catch (...) {
            vaDestroySurfaces(dpy, &source, 1);
            throw;
        }
        vaDestroySurfaces(dpy, &source, 1);
        return out;
    }

    void encodeLoop()
    {
        AVPacket* packet = av_packet_alloc();
        for (;;) {
            FramePtr frame;
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock, [&] { return stopping_ || !queue_.empty(); });
                if (queue_.empty()) break;
                frame = std::move(queue_.front());
                queue_.pop_front();
            }
            space_.notify_all();
            if (avcodec_send_frame(codec_, frame.get()) == 0) writePackets(packet);
        }
        avcodec_send_frame(codec_, nullptr);
        writePackets(packet);
        av_packet_free(&packet);
    }

    void writePackets(AVPacket* packet)
    {
        while (avcodec_receive_packet(codec_, packet) == 0) {
            const auto size = static_cast<std::uint64_t>(packet->size);
            muxer_->write(packet, codec_->time_base, stream_);
            std::lock_guard lock(mutex_);
            ++stats_.packets;
            stats_.bytes += size;
        }
    }

    EncoderOptions options_;
    Kind kind_ = Kind::Software;
    AVBufferRef* deviceRef_ = nullptr;
    AVBufferRef* framesRef_ = nullptr;
    AVCodecContext* codec_ = nullptr;
    FitScaler scaler_;

    bool vpp_ = false;
    bool vppFailed_ = false;
    VAConfigID vppConfig_ = VA_INVALID_ID;
    VAContextID vppContext_ = VA_INVALID_ID;
    VASurfaceID uploadSurface_ = VA_INVALID_SURFACE;
    VAImage uploadImage_ = [] { VAImage i{}; i.image_id = VA_INVALID_ID; return i; }();
    int uploadW_ = 0;
    int uploadH_ = 0;
    std::uint32_t uploadFourcc_ = 0;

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
    return std::make_unique<LinuxFfmpegEncoder>(std::move(muxer), origin);
}

std::unique_ptr<VideoEncoder> createHardwareEncoder()
{
    return createPlatformEncoder(nullptr, nullptr);
}

} // namespace canawesome::media
