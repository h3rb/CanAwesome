// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/render/Compositor.hpp"
#include "canawesome/render/Layout.hpp"

#include <QFile>
#include <QMatrix4x4>
#include <rhi/qrhi.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace canawesome::render {

namespace {

// The unit square onto a layer's four corners (its rect, corners pulled by its warp, turned about the rect's
// centre), as a projective map: the GPU divides by w, so the picture is drawn in perspective with no seam
// between the quad's two triangles.
QMatrix4x4 warpMatrix(const Layer& layer)
{
    const LayerMap m(layer);
    return QMatrix4x4(static_cast<float>(m.a), static_cast<float>(m.b), 0, static_cast<float>(m.c),
                      static_cast<float>(m.d), static_cast<float>(m.e), 0, static_cast<float>(m.f),
                      0, 0, 1, 0,
                      static_cast<float>(m.g), static_cast<float>(m.h), 0, 1);
}

} // namespace

// The scissor for `clip` (output pixels, top-left origin), or the whole output when it is empty. QRhi
// scissors count from the bottom left.
inline QRhiScissor scissorFor(QRect clip, QSize output)
{
    if (clip.isEmpty()) return QRhiScissor(0, 0, output.width(), output.height());
    return QRhiScissor(clip.x(), output.height() - clip.y() - clip.height(), clip.width(), clip.height());
}

namespace {

QShader loadShader(const char* path)
{
    QFile f(QString::fromLatin1(path));
    if (!f.open(QIODevice::ReadOnly)) throw std::runtime_error(std::string("missing shader ") + path);
    return QShader::fromSerialized(f.readAll());
}

struct LayerUniforms {
    float mvp[16];
    float params[4];
    float shape[4]; // corner radius, width, height (output pixels), pixel block size (0: none)
    float mask[4];  // the part drawn, in the layer's 0..1 coordinates: x, y, w, h (w 0: all of it)
    float source[4]; // the part of the frame shown (a crop), in its 0..1 coordinates: x, y, w, h
    float border[4]; // a line inside the edge: red, green, blue, width in output pixels (0: none)
    float key[4];    // a colour taken out: its Cb, Cr, tolerance, softness (tolerance 0: none)
    float adjust[4]; // colour adjustment: brightness shift, contrast, saturation, 1 when on
    float wipe[4];   // a wipe: pattern (0: none), progress, softness
};
static_assert(sizeof(LayerUniforms) == 192);

constexpr std::array<float, 8> kQuad = {0, 0, 1, 0, 0, 1, 1, 1}; // triangle strip, top-left origin

} // namespace

struct Compositor::Resources {
    std::unique_ptr<QRhiBuffer> quad;
    std::unique_ptr<QRhiSampler> sampler;
    std::unique_ptr<QRhiTexture> dummy;
    std::unique_ptr<QRhiBuffer> layoutUbuf;
    std::unique_ptr<QRhiShaderResourceBindings> layoutSrb;
    std::unique_ptr<QRhiGraphicsPipeline> pipeline;
    QList<quint32> passFormat;
    QShader vs;
    QShader fs;
    bool quadUploaded = false;
};

struct Compositor::Slot {
    std::shared_ptr<const media::DecodedFrame> frame; // what the textures hold
    media::PlaneLayout layout = media::PlaneLayout::Yuv420p;
    QSize size;
    std::unique_ptr<QRhiTexture> planes[4]; // Y, U (NV12: UV), V, alpha
    std::unique_ptr<QRhiBuffer> ubuf;
    std::unique_ptr<QRhiShaderResourceBindings> srb;
    LayerUniforms uniforms{};
    bool visible = false;
};

Compositor::Compositor(QRhi* rhi) : rhi_(rhi), res_(std::make_unique<Resources>())
{
    res_->vs = loadShader(":/canawesome/render/shaders/layer.vert.qsb");
    res_->fs = loadShader(":/canawesome/render/shaders/layer.frag.qsb");

    res_->quad.reset(rhi_->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, sizeof(kQuad)));
    res_->quad->create();
    res_->sampler.reset(rhi_->newSampler(QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::None,
                                         QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
    res_->sampler->create();
    res_->dummy.reset(rhi_->newTexture(QRhiTexture::R8, QSize(1, 1)));
    res_->dummy->create();
    res_->layoutUbuf.reset(rhi_->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(LayerUniforms)));
    res_->layoutUbuf->create();
    res_->layoutSrb.reset(rhi_->newShaderResourceBindings());
    const auto stages = QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage;
    res_->layoutSrb->setBindings({
        QRhiShaderResourceBinding::uniformBuffer(0, stages, res_->layoutUbuf.get()),
        QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage, res_->dummy.get(),
                                                  res_->sampler.get()),
        QRhiShaderResourceBinding::sampledTexture(2, QRhiShaderResourceBinding::FragmentStage, res_->dummy.get(),
                                                  res_->sampler.get()),
        QRhiShaderResourceBinding::sampledTexture(3, QRhiShaderResourceBinding::FragmentStage, res_->dummy.get(),
                                                  res_->sampler.get()),
        QRhiShaderResourceBinding::sampledTexture(4, QRhiShaderResourceBinding::FragmentStage, res_->dummy.get(),
                                                  res_->sampler.get()),
    });
    res_->layoutSrb->create();
}

Compositor::~Compositor() = default;

void Compositor::ensurePipeline(QRhiRenderTarget* target)
{
    QRhiRenderPassDescriptor* rp = target->renderPassDescriptor();
    const QList<quint32> format = rp->serializedFormat();
    if (res_->pipeline != nullptr && format == res_->passFormat) return;

    res_->pipeline.reset(rhi_->newGraphicsPipeline());
    res_->pipeline->setShaderStages({{QRhiShaderStage::Vertex, res_->vs}, {QRhiShaderStage::Fragment, res_->fs}});
    QRhiVertexInputLayout input;
    input.setBindings({{2 * sizeof(float)}});
    input.setAttributes({{0, 0, QRhiVertexInputAttribute::Float2, 0}});
    res_->pipeline->setVertexInputLayout(input);
    res_->pipeline->setTopology(QRhiGraphicsPipeline::TriangleStrip);
    res_->pipeline->setFlags(QRhiGraphicsPipeline::UsesScissor);
    QRhiGraphicsPipeline::TargetBlend blend;
    blend.enable = true;
    blend.srcColor = QRhiGraphicsPipeline::One;
    blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    blend.srcAlpha = QRhiGraphicsPipeline::One;
    blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    res_->pipeline->setTargetBlends({blend});
    res_->pipeline->setShaderResourceBindings(res_->layoutSrb.get());
    res_->pipeline->setRenderPassDescriptor(rp);
    res_->pipeline->setSampleCount(target->sampleCount());
    if (!res_->pipeline->create()) throw std::runtime_error("cannot create the compositor pipeline");
    res_->passFormat = format;
}

void Compositor::prepare(QRhiResourceUpdateBatch* updates, QRhiRenderTarget* target, std::span<const Layer> layers)
{
    ensurePipeline(target);
    if (!res_->quadUploaded) {
        updates->uploadStaticBuffer(res_->quad.get(), kQuad.data());
        res_->quadUploaded = true;
    }

    const QSize out = target->pixelSize();
    QMatrix4x4 proj = rhi_->clipSpaceCorrMatrix();
    proj.ortho(0, static_cast<float>(out.width()), static_cast<float>(out.height()), 0, -1, 1);

    while (slots_.size() < layers.size()) slots_.push_back(std::make_unique<Slot>());
    active_ = layers.size();

    for (std::size_t i = 0; i < layers.size(); ++i) {
        const Layer& layer = layers[i];
        Slot& slot = *slots_[i];
        slot.visible = layer.frame != nullptr && layer.opacity > 0;
        if (!slot.visible) continue;
        const media::DecodedFrame& f = *layer.frame;

        // (Re)create textures when the picture's size or layout changes.
        const QSize size(f.width, f.height);
        if (slot.ubuf == nullptr || slot.size != size || slot.layout != f.layout) {
            const QSize chroma((f.width + 1) / 2, (f.height + 1) / 2);
            slot.planes[0].reset(rhi_->newTexture(QRhiTexture::R8, size));
            if (f.layout == media::PlaneLayout::Nv12) {
                slot.planes[1].reset(rhi_->newTexture(QRhiTexture::RG8, chroma));
                slot.planes[2].reset();
            } else {
                slot.planes[1].reset(rhi_->newTexture(QRhiTexture::R8, chroma));
                slot.planes[2].reset(rhi_->newTexture(QRhiTexture::R8, chroma));
            }
            if (f.layout == media::PlaneLayout::Yuva420p) {
                slot.planes[3].reset(rhi_->newTexture(QRhiTexture::R8, size));
            } else {
                slot.planes[3].reset();
            }
            for (auto& p : slot.planes) {
                if (p != nullptr && !p->create()) throw std::runtime_error("cannot create a frame texture");
            }
            if (slot.ubuf == nullptr) {
                slot.ubuf.reset(rhi_->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(LayerUniforms)));
                slot.ubuf->create();
            }
            QRhiTexture* v = slot.planes[2] != nullptr ? slot.planes[2].get() : res_->dummy.get();
            QRhiTexture* alpha = slot.planes[3] != nullptr ? slot.planes[3].get() : res_->dummy.get();
            slot.srb.reset(rhi_->newShaderResourceBindings());
            slot.srb->setBindings({
                QRhiShaderResourceBinding::uniformBuffer(
                    0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage, slot.ubuf.get()),
                QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage,
                                                          slot.planes[0].get(), res_->sampler.get()),
                QRhiShaderResourceBinding::sampledTexture(2, QRhiShaderResourceBinding::FragmentStage,
                                                          slot.planes[1].get(), res_->sampler.get()),
                QRhiShaderResourceBinding::sampledTexture(3, QRhiShaderResourceBinding::FragmentStage, v,
                                                          res_->sampler.get()),
                QRhiShaderResourceBinding::sampledTexture(4, QRhiShaderResourceBinding::FragmentStage, alpha,
                                                          res_->sampler.get()),
            });
            slot.srb->create();
            slot.size = size;
            slot.layout = f.layout;
            slot.frame.reset();
        }

        // Upload only frames the textures do not already hold.
        if (slot.frame != layer.frame) {
            const int planeCount = f.layout == media::PlaneLayout::Nv12 ? 2 : f.layout == media::PlaneLayout::Yuva420p ? 4 : 3;
            for (int p = 0; p < planeCount; ++p) {
                const int rows = p == 0 || p == 3 ? f.height : (f.height + 1) / 2;
                const auto bytes = static_cast<qsizetype>(f.strides[p]) * rows;
                QRhiTextureSubresourceUploadDescription sub;
                // The frame stays referenced by the slot until the batch has been submitted.
                sub.setData(QByteArray::fromRawData(reinterpret_cast<const char*>(f.planes[p]), bytes));
                sub.setDataStride(static_cast<quint32>(f.strides[p]));
                updates->uploadTexture(slot.planes[p].get(), QRhiTextureUploadEntry(0, 0, sub));
                uploadedBytes_ += static_cast<std::uint64_t>(bytes);
            }
            slot.frame = layer.frame;
            ++uploadedFrames_;
        }

        QMatrix4x4 model;
        const QPointF c = layer.rect.center();
        if (std::any_of(layer.warp.begin(), layer.warp.end(), [](float v) { return v != 0; })) {
            model = warpMatrix(layer);
        } else {
            model.translate(static_cast<float>(c.x()), static_cast<float>(c.y()));
            if (layer.rotationDeg != 0) model.rotate(layer.rotationDeg, 0, 0, 1);
            model.translate(static_cast<float>(-layer.rect.width() / 2), static_cast<float>(-layer.rect.height() / 2));
            model.scale(static_cast<float>(layer.rect.width()), static_cast<float>(layer.rect.height()));
        }
        const QMatrix4x4 mvp = proj * model;
        std::memcpy(slot.uniforms.mvp, mvp.constData(), sizeof(slot.uniforms.mvp));
        slot.uniforms.params[0] = layer.opacity;
        // 0: Y, U, V planes; 1: NV12; 2: Y, U, V and alpha.
        slot.uniforms.params[1] = f.layout == media::PlaneLayout::Nv12 ? 1.0f : f.layout == media::PlaneLayout::Yuva420p ? 2.0f : 0.0f;
        slot.uniforms.params[2] = f.fullRange ? 1.0f : 0.0f;
        slot.uniforms.params[3] = f.bt601 ? 1.0f : 0.0f;
        slot.uniforms.shape[0] = std::max(0.0f, layer.radius);
        slot.uniforms.shape[1] = static_cast<float>(layer.rect.width());
        slot.uniforms.shape[2] = static_cast<float>(layer.rect.height());
        slot.uniforms.shape[3] = std::max(0.0f, layer.pixelate);
        slot.uniforms.mask[0] = static_cast<float>(layer.mask.x());
        slot.uniforms.mask[1] = static_cast<float>(layer.mask.y());
        slot.uniforms.mask[2] = static_cast<float>(layer.mask.width());
        slot.uniforms.mask[3] = static_cast<float>(layer.mask.height());
        slot.uniforms.source[0] = static_cast<float>(layer.source.x());
        slot.uniforms.source[1] = static_cast<float>(layer.source.y());
        slot.uniforms.source[2] = static_cast<float>(layer.source.width());
        slot.uniforms.source[3] = static_cast<float>(layer.source.height());
        std::memcpy(slot.uniforms.border, layer.border.data(), sizeof(slot.uniforms.border));
        std::memcpy(slot.uniforms.key, layer.chromaKey.data(), sizeof(slot.uniforms.key));
        std::memcpy(slot.uniforms.wipe, layer.wipe.data(), sizeof(slot.uniforms.wipe));
        std::memcpy(slot.uniforms.adjust, layer.adjust.data(), sizeof(slot.uniforms.adjust));
        updates->updateDynamicBuffer(slot.ubuf.get(), 0, sizeof(LayerUniforms), &slot.uniforms);
    }
}

void Compositor::draw(QRhiCommandBuffer* cb, QSize outputPixels)
{
    draw(cb, outputPixels, 0, active_);
}

void Compositor::draw(QRhiCommandBuffer* cb, QSize outputPixels, std::size_t first, std::size_t count)
{
    if (res_->pipeline == nullptr || first >= active_) return;
    count = std::min(count, active_ - first);
    cb->setGraphicsPipeline(res_->pipeline.get());
    cb->setViewport(QRhiViewport(0, 0, static_cast<float>(outputPixels.width()), static_cast<float>(outputPixels.height())));
    cb->setScissor(scissorFor(clip_, outputPixels));
    const QRhiCommandBuffer::VertexInput vertices(res_->quad.get(), 0);
    for (std::size_t i = first; i < first + count; ++i) {
        Slot& slot = *slots_[i];
        if (!slot.visible) continue;
        cb->setShaderResources(slot.srb.get());
        cb->setVertexInput(0, 1, &vertices);
        cb->draw(4);
    }
}

} // namespace canawesome::render
