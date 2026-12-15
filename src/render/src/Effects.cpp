// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/render/Effects.hpp"

#include "canawesome/core/Filters.hpp"
#include "canawesome/media/VideoDecoder.hpp"
#include "canawesome/render/ShapeRenderer.hpp"

#include <QFile>
#include <QHash>
#include <QImage>
#include <QImageReader>
#include <QRegularExpression>
#include <QThreadPool>
#include <rhi/qrhi.h>
#include <rhi/qshaderbaker.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <climits>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <tuple>

namespace canawesome::render {

namespace {

// The shader's kinds (filter.frag).
enum Kind {
    COPY = 0, GRAY = 1, SEPIA = 2, INVERT = 3, HUE = 4, ADJUST = 5, CURVES = 6, FILL = 7, VIGNETTE = 8, CHROMATIC = 9,
    CHANNELS = 10, SHAKE = 11, WAVE = 12, FUNHOUSE = 13, BLUR1D = 14, RADIALBLUR = 15, DIRBLUR = 16, BOKEH = 17,
    TILTSHIFT = 18, THRESHOLD = 19, ADDGLOW = 20, CRT = 21, VHS = 22, CONSOLE = 23, GLITCH = 24, ARTIFACTS = 25, TOON = 26,
    EDGES = 27, HALFTONE = 28, DISPLACE = 29, FLARE = 30, FILM = 31, BEZEL = 32, RAIN = 33, CHROMAKEY = 34, GRAIN = 35,
    // particles.frag
    DOTS = 100, SMOKE = 101, FOG = 102, DATA = 103, BLOCKS = 104,
};
// DOTS shapes.
enum Shape { SOFT = 0, DISC = 1, STREAK = 2, FLAKE = 3, SPARK = 4, RING = 5, CONFETTI = 6, FIREFLY = 7, STAR = 8 };

constexpr double kPi = 3.14159265358979;

// What a user shader is wrapped in: the same inputs as filter.frag, ShaderToy's names for them, and a main()
// that passes what lies off the frame through and applies the filter's mix.
const char* const kUserPrefix = R"(#version 440
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 canawesome_out;
layout(std140, binding = 0) uniform FilterParams {
    vec4 info;
    vec4 size;
    vec4 frame;
    vec4 flags;
    vec4 p[6];
    vec4 moreFaces[12];
} u;
layout(binding = 1) uniform sampler2D canawesome_src;
layout(binding = 2) uniform sampler2D canawesome_aux;
layout(binding = 3) uniform sampler2D canawesome_img;
#define iTime u.info.y
#define iResolution vec3(u.frame.zw * u.size.xy, 1.0)
#define iParams u.p[0]
#define iColor u.p[1]
#define iFrame int(u.info.y * 60.0)
#define iMouse vec4(0.0)
// Faces (faces.find) under the filter: up to eight, each its eyes (xy, zw) and mouth corners, in uv.
#define FACES 8
vec4 faceEyes(int i) { return i == 0 ? u.p[2] : i == 1 ? u.p[4] : i < FACES ? u.moreFaces[clamp(i - 2, 0, 5) * 2] : vec4(0.0); }
vec4 faceMouth(int i) { return i == 0 ? u.p[3] : i == 1 ? u.p[5] : i < FACES ? u.moreFaces[clamp(i - 2, 0, 5) * 2 + 1] : vec4(0.0); }
bool hasFace(int i) { vec4 e = faceEyes(i); return distance(e.xy, e.zw) > 1e-5; }
vec2 canawesome_tex(vec2 c) { return u.flags.y > 0.5 ? vec2(c.x, 1.0 - c.y) : c; }
vec2 canawesome_frameUV(vec2 st) { vec2 q = clamp(vec2(st.x, 1.0 - st.y), 0.0, 1.0); return u.frame.xy + q * u.frame.zw; }
vec4 canawesome_straight(vec4 c) { return c.a > 1e-5 ? vec4(c.rgb / c.a, c.a) : vec4(0.0); }
vec4 canawesome_picture(vec2 st) { return canawesome_straight(texture(canawesome_src, canawesome_tex(canawesome_frameUV(st)))); }
vec4 canawesome_input(vec2 st) { return texture(canawesome_aux, canawesome_tex(canawesome_frameUV(st))); }
vec4 canawesome_image(vec2 st) { return texture(canawesome_img, vec2(st.x, 1.0 - st.y)); }
)";
const char* const kUserSuffix = R"(
void main()
{
    vec2 q = (uv - u.frame.xy) / max(u.frame.zw, vec2(1e-6));
    if (q.x < 0.0 || q.y < 0.0 || q.x > 1.0 || q.y > 1.0) {
        canawesome_out = texture(canawesome_aux, canawesome_tex(uv));
        return;
    }
    vec2 st = vec2(q.x, 1.0 - q.y);
    vec4 c = vec4(0.0);
    mainImage(c, st * iResolution.xy);
    c = clamp(c, 0.0, 1.0);
    vec4 result = vec4(c.rgb * c.a, c.a);
    canawesome_out = u.info.z < 1.0 ? mix(canawesome_input(st), result, u.info.z) : result;
}
)";

// The user's code as the compiler sees it: ShaderToy's texture(iChannel0, ...) and texture(iChannel1, ...) read
// the frame's picture and the chosen image, the right way up whatever the graphics API.
QByteArray wrapUserShader(const std::string& code)
{
    QString body = QString::fromStdString(code);
    static const QRegularExpression ch0(QStringLiteral(R"(\btexture\s*\(\s*iChannel0\s*,)"));
    static const QRegularExpression ch1(QStringLiteral(R"(\btexture\s*\(\s*iChannel1\s*,)"));
    body.replace(ch0, QStringLiteral("canawesome_picture("));
    body.replace(ch1, QStringLiteral("canawesome_image("));
    return QByteArray(kUserPrefix) + "#line 1\n" + body.toUtf8() + kUserSuffix;
}

// Compiles for the given targets; the error (lines counted in the user's code) when it fails.
QShader bakeUserShader(const std::string& code, const QList<QShaderBaker::GeneratedShader>& targets, std::string* error)
{
    QShaderBaker baker;
    baker.setGeneratedShaders(targets);
    baker.setGeneratedShaderVariants({QShader::StandardShader});
    baker.setSourceString(wrapUserShader(code), QShader::FragmentStage);
    QShader s = baker.bake();
    if (!s.isValid() && error != nullptr) {
        *error = baker.errorMessage().toStdString();
        if (error->empty()) *error = "the shader did not compile";
    }
    return s;
}

QShader loadShader(const char* path)
{
    QFile f(QString::fromLatin1(path));
    if (!f.open(QIODevice::ReadOnly)) throw std::runtime_error(std::string("missing shader ") + path);
    return QShader::fromSerialized(f.readAll());
}

struct PassUniforms {
    float info[4];  // kind, time, mix, seed
    float size[4];  // width, height, 1/width, 1/height
    float frame[4]; // x, y, w, h (0..1)
    float flags[4]; // y up in NDC, y up in framebuffers, unit, 0
    float p[24];
    float faces[48]; // faces 3 to 8 for user shaders (the first two are in p[8..23])
};
static_assert(sizeof(PassUniforms) == 352);

// A smooth wobble from -1 to 1: a few sines at unrelated rates.
double wobble(double t, double seed)
{
    return 0.5 * std::sin(t * 1.0 + seed) + 0.3 * std::sin(t * 2.31 + seed * 1.7) + 0.2 * std::sin(t * 4.73 + seed * 2.9);
}

} // namespace

std::array<float, 64> faceUniforms(std::span<const FaceLayer> layers, QRectF frame)
{
    std::array<float, 64> out{};
    if (frame.width() <= 0 || frame.height() <= 0) return out;
    std::size_t n = 0;
    for (auto it = layers.rbegin(); it != layers.rend() && n < core::kMaxTrackedFaces; ++it) {
        for (const core::FacePoints& f : it->faces) {
            if (n == core::kMaxTrackedFaces) break;
            // Eyes then mouth corners: numbers 4..11 of the face, parts of the picture from its top left.
            for (std::size_t j = 0; j < 4; ++j) {
                const double x = it->rect.x() + f[4 + 2 * j] * it->rect.width();
                const double y = it->rect.y() + f[5 + 2 * j] * it->rect.height();
                out[n * 8 + 2 * j] = static_cast<float>((x - frame.x()) / frame.width());
                out[n * 8 + 2 * j + 1] = static_cast<float>(1.0 - (y - frame.y()) / frame.height());
            }
            ++n;
        }
    }
    return out;
}

namespace {
// User shaders compiled ahead by prepareUserShaders, for every graphics API.
std::mutex preparedMutex;
std::map<std::string, QShader> prepared;
std::set<std::string> preparing;

QShader preparedShader(const std::string& code)
{
    std::lock_guard lock(preparedMutex);
    const auto it = prepared.find(code);
    return it != prepared.end() ? it->second : QShader();
}
} // namespace

void prepareUserShaders(const std::vector<std::string>& codes)
{
    for (const std::string& code : codes) {
        {
            std::lock_guard lock(preparedMutex);
            if (code.empty() || prepared.count(code) != 0 || !preparing.insert(code).second) continue;
        }
        QThreadPool::globalInstance()->start([code] {
            const QShader s = bakeUserShader(code,
                                             {{QShader::SpirvShader, QShaderVersion(100)},
                                              {QShader::HlslShader, QShaderVersion(50)},
                                              {QShader::MslShader, QShaderVersion(12)},
                                              {QShader::GlslShader, QShaderVersion(330)},
                                              {QShader::GlslShader, QShaderVersion(150)},
                                              {QShader::GlslShader, QShaderVersion(300, QShaderVersion::GlslEs)}},
                                             nullptr);
            std::lock_guard lock(preparedMutex);
            preparing.erase(code);
            if (prepared.size() > 64) prepared.clear();
            if (s.isValid()) prepared.emplace(code, s);
        });
    }
}

std::string checkUserShader(const std::string& code)
{
    std::string error;
    bakeUserShader(code, {{QShader::SpirvShader, QShaderVersion(100)}}, &error);
    return error;
}

std::vector<FilterPass> filterPasses(const core::Json& filter, double seconds, double unit, double aspect)
{
    (void)aspect;
    std::vector<FilterPass> out;
    const std::string type = filter.value("type", std::string());
    const core::FilterType* t = core::findFilterType(type);
    if (t == nullptr) return out;
    const auto v = [&](const char* name) {
        for (const auto& p : t->params)
            if (std::strcmp(p.name, name) == 0) return static_cast<float>(core::filterValue(filter, p));
        return 0.0f;
    };
    const auto rgb = [&](const char* name) {
        for (const auto& p : t->params)
            if (std::strcmp(p.name, name) == 0) return core::filterColor(core::filterColorValue(filter, p));
        return std::array<float, 3>{0, 0, 0};
    };
    const auto u = static_cast<float>(unit);
    const auto secs = static_cast<float>(seconds);
    const auto one = [&](int kind, std::initializer_list<float> values) {
        FilterPass p;
        p.kind = kind;
        std::size_t i = 0;
        for (float x : values) p.p[i++] = x;
        out.push_back(p);
        return &out.back();
    };
    const auto withColor = [&](FilterPass* p, std::size_t at, std::array<float, 3> c) {
        p->p[at] = c[0];
        p->p[at + 1] = c[1];
        p->p[at + 2] = c[2];
    };

    const auto text = [&](const char* name) {
        for (const auto& p : t->params)
            if (std::strcmp(p.name, name) == 0) return core::filterTextValue(filter, p);
        return std::string();
    };

    if (type == "shader") {
        const auto c = rgb("color");
        FilterPass* p = one(kUserShaderKind, {v("p1"), v("p2"), v("p3"), v("p4"), c[0], c[1], c[2], 1.0f});
        p->code = text("code");
        p->image = text("image");
    } else if (type == "decolor") {
        FilterPass* p = one(kUserShaderKind, {v("amount"), v("style"), v("bleed"), v("soft"), v("noise"), 0, 0, 1.0f});
        p->code = core::kDecolorShader;
    } else if (type == "transition") {
        FilterPass* p = one(kUserShaderKind, {v("p1"), v("p2"), v("p3"), v("duration")});
        p->code = text("code");
    } else if (type == "heightmap") {
        const auto c = rgb("color");
        FilterPass* p = one(kUserShaderKind, {v("amount"), v("glare"), v("shine"), v("angle") / 360.0f, c[0], c[1], c[2], v("tile")});
        p->code = core::kHeightmapShader;
        p->image = text("image");
    } else if (type == "faceblur" || type == "eyes" || type == "bigeyes" || type == "lips") {
        FilterPass* p = nullptr;
        if (type == "faceblur") {
            p = one(kUserShaderKind, {v("mode"), v("size"), v("padding")});
            p->code = core::kFaceBlurShader;
        } else if (type == "eyes") {
            const std::string image = text("image");
            p = one(kUserShaderKind, {v("size"), v("wobble"), 0, 0, 0, 0, 0, image.empty() ? 0.0f : 1.0f});
            p->code = core::kFaceEyesShader;
            p->image = image;
        } else if (type == "bigeyes") {
            p = one(kUserShaderKind, {v("amount")});
            p->code = core::kBigEyesShader;
        } else {
            const auto c = rgb("color");
            p = one(kUserShaderKind, {v("strength"), v("selective"), v("height"), 0, c[0], c[1], c[2], 1.0f});
            p->code = core::kLipsShader;
        }
    } else if (type == "depthblur") {
        FilterPass* p = one(kUserShaderKind, {v("focus"), v("band"), v("radius") * u, v("highlights"), 0, 0, 0, v("invert")});
        p->code = core::kDepthBlurShader;
        p->image = text("image");
    } else if (type == "grayscale") one(GRAY, {v("amount")});
    else if (type == "sepia") one(SEPIA, {v("amount")});
    else if (type == "invert") one(INVERT, {v("threshold")});
    else if (type == "hue") one(HUE, {v("degrees") + v("speed") * secs});
    else if (type == "adjust") one(ADJUST, {v("brightness"), v("contrast"), v("saturation"), v("gamma")});
    else if (type == "curves") one(CURVES, {v("shadows"), v("midtones"), v("highlights"), v("red"), v("green"), v("blue")});
    else if (type == "fill") {
        const auto c = rgb("color");
        one(FILL, {c[0], c[1], c[2], v("opacity"), v("blend")});
    } else if (type == "crt") one(CRT, {v("scanlines"), v("curvature"), v("mask"), v("vignette"), v("flicker")});
    else if (type == "vhs") one(VHS, {v("wobble"), v("noise"), v("bleed"), v("tracking"), v("fade")});
    else if (type == "console") one(CONSOLE, {v("pixel") * u, v("levels"), v("dither"), v("palette")});
    else if (type == "film") one(FILM, {v("grain"), v("scratches"), v("jitter"), v("flicker"), v("sprockets")});
    else if (type == "grain") one(GRAIN, {v("amount"), v("size") * u, v("colour")});
    else if (type == "glitch") one(GLITCH, {v("amount"), v("block"), v("speed"), v("split")});
    else if (type == "artifacts") one(ARTIFACTS, {v("amount"), v("block") * u, v("speed")});
    else if (type == "chromatic") one(CHROMATIC, {v("amount"), v("edges")});
    else if (type == "channels") one(CHANNELS, {v("redX"), v("redY"), v("greenX"), v("greenY"), v("blueX"), v("blueY")});
    else if (type == "shake") {
        const double amp = v("amount") * 0.03;
        const double s = seconds * v("speed");
        const double rot = v("rotation");
        one(SHAKE, {static_cast<float>(amp * wobble(s, 0.0)), static_cast<float>(amp * wobble(s * 1.13, 4.0)),
                    static_cast<float>(rot * 0.04 * wobble(s * 0.9, 8.0)), static_cast<float>(1.0 + amp * 2.2 + rot * 0.04)});
    } else if (type == "wave")
        one(WAVE, {v("mode"), v("amplitude"), v("frequency"), static_cast<float>(v("speed") * seconds * 2 * kPi), v("x"), v("y")});
    else if (type == "funhouse") one(FUNHOUSE, {v("mode"), v("amount"), v("x"), v("y"), v("radius")});
    else if (type == "displace") one(DISPLACE, {v("amount"), v("scale"), v("speed") * secs});
    else if (type == "rain") one(RAIN, {v("amount"), v("size"), v("speed"), v("blur")});
    else if (type == "blur") {
        const float r = v("radius") * u;
        if (r < 0.5f) one(COPY, {});
        else {
            one(BLUR1D, {1, 0, r});
            one(BLUR1D, {0, 1, r});
        }
    } else if (type == "radialblur") one(RADIALBLUR, {v("mode"), v("amount"), v("x"), v("y")});
    else if (type == "motionblur") {
        const double a = v("angle") * kPi / 180.0;
        const double len = v("length") * unit;
        one(DIRBLUR, {static_cast<float>(len * std::cos(a)), static_cast<float>(len * std::sin(a))});
    } else if (type == "bokeh") one(BOKEH, {v("radius") * u, v("highlights")});
    else if (type == "dof") one(TILTSHIFT, {v("focus"), v("band"), v("radius") * u, static_cast<float>(v("angle") * kPi / 180.0)});
    else if (type == "glow") {
        const float r = v("radius") * u;
        one(THRESHOLD, {v("threshold"), v("warmth")});
        one(BLUR1D, {1, 0, r});
        one(BLUR1D, {0, 1, r});
        one(ADDGLOW, {v("strength")});
    } else if (type == "flare") {
        const auto c = rgb("color");
        auto* p = one(FLARE, {v("mode"), v("x"), v("y"), v("strength")});
        withColor(p, 4, c);
        p->p[8] = v("speed") * secs;
    } else if (type == "vignette") one(VIGNETTE, {v("shape"), v("size"), v("softness"), v("darkness"), v("blur")});
    else if (type == "toon") one(TOON, {v("levels"), v("edges"), v("threshold")});
    else if (type == "edges") {
        auto* p = one(EDGES, {v("strength"), v("mode")});
        withColor(p, 4, rgb("color"));
    } else if (type == "halftone") one(HALFTONE, {v("mode"), v("size") * u, static_cast<float>(v("angle") * kPi / 180.0), v("colour")});
    else if (type == "bezel") {
        auto* p = one(BEZEL, {v("style"), v("thickness")});
        withColor(p, 4, rgb("color"));
    } else if (type == "chromakey") {
        const auto c = rgb("color");
        const float cb = -0.1146f * c[0] - 0.3854f * c[1] + 0.5f * c[2];
        const float cr = 0.5f * c[0] - 0.4542f * c[1] - 0.0458f * c[2];
        one(CHROMAKEY, {cb, cr, v("tolerance") * 1.2f, v("softness") * 0.6f, v("spill")});
    }
    else {
        // Particles.
        static const std::map<std::string, int> shapes = {{"dust", SOFT},       {"bokehorbs", DISC}, {"rainfall", STREAK},
                                                          {"snowfall", FLAKE},  {"sparks", SPARK},   {"ash", FLAKE},
                                                          {"confetti", CONFETTI}, {"bubbles", RING}, {"fireflies", FIREFLY},
                                                          {"starfield", STAR}};
        const auto rad = [&](const char* n) { return static_cast<float>(v(n) * kPi / 180.0); };
        if (const auto s = shapes.find(type); s != shapes.end()) {
            const auto c = rgb("color");
            // A seed from the settings, so two clouds of the same kind do not line up.
            const float seed = std::fmod(v("size") * 7.31f + v("speed") * 0.013f + v("amount") * 3.7f, 50.0f);
            FilterPass* p = one(DOTS, {v("amount"), v("size"), v("speed"), rad("direction"), v("wander"), v("depth"),
                                       static_cast<float>(s->second), v("layers") + 1, c[0], c[1], c[2], v("opacity"), v("variety"),
                                       v("twinkle"), v("spin"), seed, v("blend")});
            (void)p;
        } else if (type == "smoke" || type == "fog") {
            const auto c = rgb("color");
            one(type == "smoke" ? SMOKE : FOG, {v("amount"), v("scale"), v("speed"), rad("direction"), v("height"), v("detail"), 0, 0,
                                                 c[0], c[1], c[2], v("opacity"), 0, 0, 0, 0, v("blend")});
        } else if (type == "datastream") {
            const auto c = rgb("color");
            one(DATA, {v("amount"), v("size"), v("speed"), v("trail"), v("head"), 0, 0, 0, c[0], c[1], c[2], v("opacity"), 0, 0, 0, 0, v("blend")});
        } else if (type == "glitchblocks") {
            const auto c = rgb("color");
            one(BLOCKS, {v("amount"), v("size"), v("speed"), 0, v("variety"), 0, 0, 0, c[0], c[1], c[2], v("opacity"), 0, 0, 0, 0, v("blend")});
        }
    }
    if (!out.empty()) out.back().lastOfFilter = true;
    for (auto& p : out) p.imageSeconds = seconds;
    return out;
}

FilterScope filterScopeOf(const std::string& name)
{
    if (name == "above") return FilterScope::Above;
    if (name == "layer") return FilterScope::Layer;
    if (name == "frame") return FilterScope::Frame;
    return FilterScope::Below;
}

std::vector<FilterStep> filterStepsAt(std::span<const FilterClip> clips, std::span<const std::string> trackKinds, std::int64_t t)
{
    std::vector<FilterStep> out;
    const auto divider = static_cast<int>(std::find(trackKinds.begin(), trackKinds.end(), std::string("composite")) - trackKinds.begin());
    for (const FilterClip& c : clips) {
        if (t < c.startNs || t >= c.startNs + c.durationNs || !c.params.is_object()) continue;
        FilterStep s;
        s.scope = filterScopeOf(c.params.value("scope", std::string("below")));
        s.track = c.track;
        // After the composite divider a filter changes the finished frame, whatever its own scope.
        if (c.track > divider) s.scope = FilterScope::Frame;
        // A filter attached to a clip (core::AttachedFilter) names its track.
        if (const auto target = c.params.find("target"); target != c.params.end() && target->is_number_integer()) {
            const int i = target->get<int>();
            if (i < 0 || i >= static_cast<int>(trackKinds.size()) || trackKinds[static_cast<std::size_t>(i)] != "video") continue;
            s.scope = FilterScope::Layer;
            s.target = i;
        } else if (s.scope == FilterScope::Layer) {
            for (int i = std::min(c.track - 1, static_cast<int>(trackKinds.size()) - 1); i >= 0; --i) {
                if (trackKinds[static_cast<std::size_t>(i)] == "video") {
                    s.target = i;
                    break;
                }
            }
            if (s.target < 0) continue;
        }
        s.seconds = static_cast<double>(t - c.startNs) / 1e9;
        // fade: in and out over that many seconds; fadeIn and fadeOut: each end on its own (0: none).
        const double fade = c.params.value("fade", 0.0);
        const double fadeIn = c.params.value("fadeIn", fade), fadeOut = c.params.value("fadeOut", fade);
        const double left = static_cast<double>(c.startNs + c.durationNs - t) / 1e9;
        if (fadeIn > 0) s.strength = std::min(s.strength, std::clamp(s.seconds / fadeIn, 0.0, 1.0));
        if (fadeOut > 0) s.strength = std::min(s.strength, std::clamp(left / fadeOut, 0.0, 1.0));
        for (const auto& f : c.params.value("filters", core::Json::array())) {
            try {
                s.filters.push_back(core::normalizeFilter(f));
            } catch (const std::exception&) {
                // A filter this build does not know (a newer project): left out.
            }
        }
        if (!s.filters.empty()) out.push_back(std::move(s));
    }
    std::stable_sort(out.begin(), out.end(), [](const FilterStep& a, const FilterStep& b) { return a.track < b.track; });
    return out;
}

struct Effects::Resources {
    QRhi* rhi = nullptr;
    QShader vs;
    QShader fs;
    QShader particles;
    std::unique_ptr<QRhiSampler> sampler;
    std::unique_ptr<QRhiTexture> dummy;
    std::unique_ptr<QRhiBuffer> layoutUbuf;
    std::unique_ptr<QRhiShaderResourceBindings> layoutSrb;
    QSize size;
    struct Tex {
        std::unique_ptr<QRhiTexture> texture;
        std::unique_ptr<QRhiTextureRenderTarget> clear;
        std::unique_ptr<QRhiRenderPassDescriptor> clearPass;
        std::unique_ptr<QRhiTextureRenderTarget> keep;
        std::unique_ptr<QRhiRenderPassDescriptor> keepPass;
        bool busy = false;
    };
    std::vector<std::unique_ptr<Tex>> pool;
    std::vector<std::unique_ptr<QRhiBuffer>> ubufs;
    std::size_t ubufsUsed = 0;
    std::map<std::tuple<QRhiBuffer*, QRhiTexture*, QRhiTexture*>, std::unique_ptr<QRhiShaderResourceBindings>> srbs;
    std::map<std::tuple<QList<quint32>, bool, bool>, std::unique_ptr<QRhiGraphicsPipeline>> pipelines;

    // User shaders, by their code: compiled once (an empty shader when the code does not compile, and the pass
    // then copies its input).
    std::unique_ptr<QRhiShaderResourceBindings> userLayoutSrb;
    std::map<std::string, QShader> userShaders;
    std::map<std::pair<std::string, QList<quint32>>, std::unique_ptr<QRhiGraphicsPipeline>> userPipelines;
    std::map<std::tuple<QRhiBuffer*, QRhiTexture*, QRhiTexture*, QRhiTexture*>, std::unique_ptr<QRhiShaderResourceBindings>> userSrbs;
    std::unique_ptr<QRhiTexture> grey; // what iChannel1 reads when no picture is chosen
    bool greyUploaded = false;
    // Pictures user shaders read, by path (an empty pointer when one could not be read).
    std::map<std::string, std::unique_ptr<QRhiTexture>> images;

    const QShader& userShader(const std::string& code)
    {
        auto it = userShaders.find(code);
        if (it != userShaders.end()) return it->second;
        if (userShaders.size() > 32) userShaders.clear(), userPipelines.clear();
        // Compiled ahead on a worker thread, when the preview was given its filters.
        if (QShader ready = preparedShader(code); ready.isValid()) return userShaders.emplace(code, ready).first->second;
        QList<QShaderBaker::GeneratedShader> targets;
        switch (rhi->backend()) {
        case QRhi::D3D11:
        case QRhi::D3D12: targets = {{QShader::HlslShader, QShaderVersion(50)}}; break;
        case QRhi::Vulkan: targets = {{QShader::SpirvShader, QShaderVersion(100)}}; break;
        case QRhi::Metal: targets = {{QShader::MslShader, QShaderVersion(12)}}; break;
        case QRhi::OpenGLES2:
            targets = {{QShader::GlslShader, QShaderVersion(330)}, {QShader::GlslShader, QShaderVersion(150)},
                       {QShader::GlslShader, QShaderVersion(300, QShaderVersion::GlslEs)}};
            break;
        default: targets = {{QShader::SpirvShader, QShaderVersion(100)}}; break;
        }
        return userShaders.emplace(code, bakeUserShader(code, targets, nullptr)).first->second;
    }

    // An animated picture: its frames, decoded once, with when each starts. The texture holds `shown`.
    struct Animation {
        std::vector<QImage> frames;
        std::vector<double> starts; // seconds
        double length = 0;
        int shown = -1;
    };
    std::map<std::string, Animation> animations;

    // A video picture: decoded frame by frame as the clip plays, at most 1280 across.
    struct VideoPicture {
        std::unique_ptr<media::VideoDecoder> decoder;
        std::int64_t shownFrom = INT64_MIN; // the frame in the texture covers [shownFrom, shownTo)
        std::int64_t shownTo = INT64_MIN;
        std::int64_t readTo = INT64_MIN; // where the decoder is: the end of the last frame it gave
    };
    std::map<std::string, VideoPicture> videos;

    static bool isVideoFile(const std::string& path)
    {
        const auto dot = path.find_last_of('.');
        if (dot == std::string::npos) return false;
        std::string ext = path.substr(dot + 1);
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return ext == "mp4" || ext == "mov" || ext == "mkv" || ext == "webm" || ext == "avi" || ext == "m4v";
    }

    // A decoded frame as RGBA, every `step`th pixel, so a big video stays small.
    static QImage toImage(const media::DecodedFrame& f, int step)
    {
        const int w = f.width / step;
        const int h = f.height / step;
        QImage out(w, h, QImage::Format_RGBA8888_Premultiplied);
        if (out.isNull() || f.planes[0] == nullptr) return {};
        const bool nv12 = f.layout == media::PlaneLayout::Nv12;
        // BT.709 or BT.601, limited or full range.
        const float kr = f.bt601 ? 0.299f : 0.2126f;
        const float kb = f.bt601 ? 0.114f : 0.0722f;
        const float kg = 1 - kr - kb;
        const float ys = f.fullRange ? 1.0f : 255.0f / 219.0f;
        const float cs = f.fullRange ? 1.0f : 255.0f / 224.0f;
        const float yo = f.fullRange ? 0.0f : 16.0f;
        for (int y = 0; y < h; ++y) {
            const int sy = y * step;
            const std::uint8_t* yr = f.planes[0] + static_cast<std::ptrdiff_t>(sy) * f.strides[0];
            const std::uint8_t* ur = f.planes[1] + static_cast<std::ptrdiff_t>(sy / 2) * f.strides[1];
            const std::uint8_t* vr = nv12 ? ur : f.planes[2] + static_cast<std::ptrdiff_t>(sy / 2) * f.strides[2];
            const std::uint8_t* ar = f.layout == media::PlaneLayout::Yuva420p && f.planes[3] != nullptr
                                         ? f.planes[3] + static_cast<std::ptrdiff_t>(sy) * f.strides[3]
                                         : nullptr;
            auto* o = out.scanLine(y);
            for (int x = 0; x < w; ++x) {
                const int sx = x * step;
                const float Y = (static_cast<float>(yr[sx]) - yo) * ys;
                const float U = (static_cast<float>(nv12 ? ur[(sx / 2) * 2] : ur[sx / 2]) - 128.0f) * cs;
                const float V = (static_cast<float>(nv12 ? vr[(sx / 2) * 2 + 1] : vr[sx / 2]) - 128.0f) * cs;
                const float r = Y + 2 * (1 - kr) * V;
                const float b = Y + 2 * (1 - kb) * U;
                const float g = (Y - kr * r - kb * b) / kg;
                const float a = ar != nullptr ? ar[sx] / 255.0f : 1.0f;
                auto px = [a](float c) { return static_cast<std::uint8_t>(std::clamp(c * a, 0.0f, 255.0f) + 0.5f); };
                o[x * 4 + 0] = px(r);
                o[x * 4 + 1] = px(g);
                o[x * 4 + 2] = px(b);
                o[x * 4 + 3] = static_cast<std::uint8_t>(a * 255.0f + 0.5f);
            }
        }
        return out;
    }

    // The frame of `v` showing at `seconds` (its last one past the end), or a null image when the texture
    // already holds it. A jump back, or more than two seconds ahead, seeks; otherwise it decodes forward.
    static QImage videoFrame(VideoPicture& v, double seconds)
    {
        const auto& info = v.decoder->info();
        const std::int64_t frame = static_cast<std::int64_t>(1e9 / std::max(1.0, info.frameRate));
        std::int64_t t = static_cast<std::int64_t>(std::max(0.0, seconds) * 1e9);
        if (info.durationNs > 0) t = std::min(t, info.durationNs - frame / 2);
        if (t >= v.shownFrom && t < v.shownTo) return {};
        if (t < v.readTo - frame || t > v.readTo + 2'000'000'000LL || v.readTo == INT64_MIN) v.decoder->seek(t);
        std::shared_ptr<media::DecodedFrame> f;
        for (int guard = 0; guard < 2000; ++guard) {
            auto n = v.decoder->next(t);
            if (!n) break; // the end: keep the last frame we had
            v.readTo = n->ptsNs + std::max<std::int64_t>(1, n->durationNs);
            if (n->holder) f = n;
            if (v.readTo > t) break;
        }
        if (!f) return {};
        v.shownFrom = f->ptsNs;
        v.shownTo = f->ptsNs + std::max<std::int64_t>(1, f->durationNs);
        int step = 1;
        while (f->width / step > 1280 || f->height / step > 1280) ++step;
        return toImage(*f, step);
    }

    // The texture for `path` at `seconds` (an animated GIF plays once and holds its last frame, as a depth
    // video made for the clip does), uploaded through `b` when it changes; the grey one when there is none.
    QRhiTexture* image(const std::string& path, QRhiResourceUpdateBatch* b, double seconds = 0)
    {
        if (!greyUploaded) {
            QImage g(1, 1, QImage::Format_RGBA8888);
            g.fill(QColor(128, 128, 128));
            b->uploadTexture(grey.get(), g);
            greyUploaded = true;
        }
        if (path.empty()) return grey.get();
        auto it = images.find(path);
        if (it == images.end()) {
            std::unique_ptr<QRhiTexture> t;
            QImageReader reader(QString::fromStdString(path));
            QImage img;
            if (isVideoFile(path)) {
                try {
                    media::DecoderOptions options;
                    options.hardware = "software";
                    options.threads = 2;
                    VideoPicture v;
                    v.decoder = media::VideoDecoder::open(path, options);
                    img = videoFrame(v, seconds);
                    if (!img.isNull()) videos[path] = std::move(v);
                } catch (const std::exception&) {
                    img = {};
                }
            } else if (reader.supportsAnimation() && reader.imageCount() != 1) {
                Animation a;
                double at = 0;
                // At most 1280 across and 256 MB of frames in all: a long GIF keeps its first part.
                qsizetype bytes = 0;
                for (int i = 0; i < 1200 && bytes < 256LL * 1024 * 1024; ++i) {
                    QImage f = reader.read();
                    if (f.isNull()) break;
                    if (f.width() > 1280 || f.height() > 1280) f = f.scaled(1280, 1280, Qt::KeepAspectRatio, Qt::SmoothTransformation);
                    a.frames.push_back(f.convertToFormat(QImage::Format_RGBA8888_Premultiplied));
                    bytes += a.frames.back().sizeInBytes();
                    a.starts.push_back(at);
                    at += std::max(10, reader.nextImageDelay() > 0 ? reader.nextImageDelay() : 100) / 1000.0;
                }
                a.length = at;
                if (!a.frames.empty()) {
                    img = a.frames.front();
                    a.shown = 0;
                    animations[path] = std::move(a);
                }
            } else {
                img = reader.read();
            }
            if (!img.isNull()) {
                if (img.width() > 4096 || img.height() > 4096) img = img.scaled(4096, 4096, Qt::KeepAspectRatio, Qt::SmoothTransformation);
                img = img.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
                t.reset(rhi->newTexture(QRhiTexture::RGBA8, img.size()));
                if (t->create()) b->uploadTexture(t.get(), img);
                else t.reset();
            }
            if (images.size() > 16) images.clear(), userSrbs.clear(), animations.clear(), videos.clear();
            it = images.emplace(path, std::move(t)).first;
        }
        if (!it->second) return grey.get();
        if (auto v = videos.find(path); v != videos.end()) {
            try {
                const QImage f = videoFrame(v->second, seconds);
                if (!f.isNull() && f.size() == it->second->pixelSize()) b->uploadTexture(it->second.get(), f);
            } catch (const std::exception&) {
                videos.erase(v); // keeps the last frame shown
            }
        }
        if (auto a = animations.find(path); a != animations.end()) {
            auto& an = a->second;
            const auto next = std::upper_bound(an.starts.begin(), an.starts.end(), std::max(0.0, seconds));
            const int want = static_cast<int>(std::max<std::ptrdiff_t>(0, next - an.starts.begin() - 1));
            if (want != an.shown && an.frames[static_cast<std::size_t>(want)].size() == it->second->pixelSize()) {
                b->uploadTexture(it->second.get(), an.frames[static_cast<std::size_t>(want)]);
                an.shown = want;
            }
        }
        return it->second.get();
    }

    QRhiShaderResourceBindings* userSrbFor(QRhiBuffer* ub, QRhiTexture* src, QRhiTexture* aux, QRhiTexture* img)
    {
        auto& slot = userSrbs[{ub, src, aux, img}];
        if (!slot) {
            slot.reset(rhi->newShaderResourceBindings());
            slot->setBindings({
                QRhiShaderResourceBinding::uniformBuffer(0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage, ub),
                QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage, src, sampler.get()),
                QRhiShaderResourceBinding::sampledTexture(2, QRhiShaderResourceBinding::FragmentStage, aux, sampler.get()),
                QRhiShaderResourceBinding::sampledTexture(3, QRhiShaderResourceBinding::FragmentStage, img, sampler.get()),
            });
            if (!slot->create()) throw std::runtime_error("cannot create user shader bindings");
        }
        return slot.get();
    }

    // The pipeline for a user shader, or null when it did not compile.
    QRhiGraphicsPipeline* userPipeline(QRhiRenderTarget* target, const std::string& code)
    {
        const QShader& shader = userShader(code);
        if (!shader.isValid()) return nullptr;
        QRhiRenderPassDescriptor* rp = target->renderPassDescriptor();
        auto& slot = userPipelines[{code, rp->serializedFormat()}];
        if (!slot) {
            slot.reset(rhi->newGraphicsPipeline());
            slot->setShaderStages({{QRhiShaderStage::Vertex, vs}, {QRhiShaderStage::Fragment, shader}});
            slot->setVertexInputLayout({});
            slot->setTopology(QRhiGraphicsPipeline::Triangles);
            slot->setShaderResourceBindings(userLayoutSrb.get());
            slot->setRenderPassDescriptor(rp);
            slot->setSampleCount(target->sampleCount());
            if (!slot->create()) {
                slot.reset();
                userShaders[code] = QShader();
                return nullptr;
            }
        }
        return slot.get();
    }

    Tex* make()
    {
        auto t = std::make_unique<Tex>();
        t->texture.reset(rhi->newTexture(QRhiTexture::RGBA8, size, 1, QRhiTexture::RenderTarget));
        if (!t->texture->create()) throw std::runtime_error("cannot create a filter texture");
        t->clear.reset(rhi->newTextureRenderTarget({QRhiColorAttachment(t->texture.get())}));
        t->clearPass.reset(t->clear->newCompatibleRenderPassDescriptor());
        t->clear->setRenderPassDescriptor(t->clearPass.get());
        if (!t->clear->create()) throw std::runtime_error("cannot create a filter target");
        t->keep.reset(rhi->newTextureRenderTarget({QRhiColorAttachment(t->texture.get())}, QRhiTextureRenderTarget::PreserveColorContents));
        t->keepPass.reset(t->keep->newCompatibleRenderPassDescriptor());
        t->keep->setRenderPassDescriptor(t->keepPass.get());
        if (!t->keep->create()) throw std::runtime_error("cannot create a filter target");
        pool.push_back(std::move(t));
        return pool.back().get();
    }

    void resize(QSize s)
    {
        if (s == size) return;
        srbs.clear();
        userSrbs.clear();
        pool.clear();
        size = s;
        make(); // the first one is also what renderers are prepared against
    }

    Tex* take()
    {
        for (auto& t : pool) {
            if (!t->busy) {
                t->busy = true;
                return t.get();
            }
        }
        Tex* t = make();
        t->busy = true;
        return t;
    }

    QRhiBuffer* nextUbuf()
    {
        if (ubufsUsed == ubufs.size()) {
            std::unique_ptr<QRhiBuffer> b(rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(PassUniforms)));
            if (!b->create()) throw std::runtime_error("cannot create a filter uniform buffer");
            ubufs.push_back(std::move(b));
        }
        return ubufs[ubufsUsed++].get();
    }

    QRhiShaderResourceBindings* srbFor(QRhiBuffer* ub, QRhiTexture* src, QRhiTexture* aux)
    {
        auto& slot = srbs[{ub, src, aux}];
        if (!slot) {
            slot.reset(rhi->newShaderResourceBindings());
            slot->setBindings({
                QRhiShaderResourceBinding::uniformBuffer(0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage, ub),
                QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage, src, sampler.get()),
                QRhiShaderResourceBinding::sampledTexture(2, QRhiShaderResourceBinding::FragmentStage, aux, sampler.get()),
            });
            if (!slot->create()) throw std::runtime_error("cannot create filter bindings");
        }
        return slot.get();
    }

    QRhiGraphicsPipeline* pipeline(QRhiRenderTarget* target, bool blend, bool particle)
    {
        QRhiRenderPassDescriptor* rp = target->renderPassDescriptor();
        auto& slot = pipelines[{rp->serializedFormat(), blend, particle}];
        if (!slot) {
            slot.reset(rhi->newGraphicsPipeline());
            slot->setShaderStages({{QRhiShaderStage::Vertex, vs}, {QRhiShaderStage::Fragment, particle ? particles : fs}});
            slot->setVertexInputLayout({});
            slot->setTopology(QRhiGraphicsPipeline::Triangles);
            if (blend) {
                QRhiGraphicsPipeline::TargetBlend b;
                b.enable = true;
                b.srcColor = QRhiGraphicsPipeline::One;
                b.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
                b.srcAlpha = QRhiGraphicsPipeline::One;
                b.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
                slot->setTargetBlends({b});
            }
            slot->setShaderResourceBindings(layoutSrb.get());
            slot->setRenderPassDescriptor(rp);
            slot->setSampleCount(target->sampleCount());
            if (!slot->create()) throw std::runtime_error("cannot create the filter pipeline");
        }
        return slot.get();
    }
};

Effects::Effects(QRhi* rhi) : res_(std::make_unique<Resources>())
{
    Resources& r = *res_;
    r.rhi = rhi;
    r.vs = loadShader(":/canawesome/render/shaders/filter.vert.qsb");
    r.fs = loadShader(":/canawesome/render/shaders/filter.frag.qsb");
    r.particles = loadShader(":/canawesome/render/shaders/particles.frag.qsb");
    r.sampler.reset(rhi->newSampler(QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::None, QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
    r.sampler->create();
    r.dummy.reset(rhi->newTexture(QRhiTexture::RGBA8, QSize(1, 1)));
    r.dummy->create();
    r.layoutUbuf.reset(rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(PassUniforms)));
    r.layoutUbuf->create();
    r.layoutSrb.reset(rhi->newShaderResourceBindings());
    r.layoutSrb->setBindings({
        QRhiShaderResourceBinding::uniformBuffer(0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage, r.layoutUbuf.get()),
        QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage, r.dummy.get(), r.sampler.get()),
        QRhiShaderResourceBinding::sampledTexture(2, QRhiShaderResourceBinding::FragmentStage, r.dummy.get(), r.sampler.get()),
    });
    r.layoutSrb->create();
    r.grey.reset(rhi->newTexture(QRhiTexture::RGBA8, QSize(1, 1)));
    r.grey->create();
    r.userLayoutSrb.reset(rhi->newShaderResourceBindings());
    r.userLayoutSrb->setBindings({
        QRhiShaderResourceBinding::uniformBuffer(0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage, r.layoutUbuf.get()),
        QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage, r.dummy.get(), r.sampler.get()),
        QRhiShaderResourceBinding::sampledTexture(2, QRhiShaderResourceBinding::FragmentStage, r.dummy.get(), r.sampler.get()),
        QRhiShaderResourceBinding::sampledTexture(3, QRhiShaderResourceBinding::FragmentStage, r.dummy.get(), r.sampler.get()),
    });
    r.userLayoutSrb->create();
}

Effects::~Effects() = default;

QRhiRenderTarget* Effects::sceneTarget(QSize size)
{
    res_->resize(size);
    return res_->pool.front()->keep.get();
}

void Effects::render(QRhiCommandBuffer* cb, QRhiResourceUpdateBatch* updates, const SceneParts& parts, std::span<const FilterStep> steps,
                     QRhiRenderTarget* out)
{
    Resources& r = *res_;
    QRhi* rhi = r.rhi;
    r.resize(out->pixelSize());
    for (auto& t : r.pool) t->busy = false;
    r.ubufsUsed = 0;
    using Tex = Resources::Tex;
    const QSize size = r.size;

    QRhiResourceUpdateBatch* pending = updates;
    Tex* open = nullptr;
    const auto endPass = [&] {
        if (open != nullptr) cb->endPass();
        open = nullptr;
    };
    const auto batch = [&] {
        QRhiResourceUpdateBatch* b = pending;
        pending = nullptr;
        return b;
    };
    // Starts drawing onto `t`: cleared to `color`, or keeping what it holds (one pass for consecutive draws).
    const auto drawOn = [&](Tex* t, bool clear, QColor color) {
        if (open == t && !clear) return;
        endPass();
        cb->beginPass(clear ? static_cast<QRhiRenderTarget*>(t->clear.get()) : t->keep.get(), color, {1.0f, 0}, batch());
        open = t;
    };

    PassUniforms base{};
    base.size[0] = static_cast<float>(size.width());
    base.size[1] = static_cast<float>(size.height());
    base.size[2] = 1.0f / static_cast<float>(std::max(1, size.width()));
    base.size[3] = 1.0f / static_cast<float>(std::max(1, size.height()));
    QRectF frame = parts.frame.isEmpty() ? QRectF(0, 0, size.width(), size.height()) : parts.frame;
    base.frame[0] = static_cast<float>(frame.x() / size.width());
    base.frame[1] = static_cast<float>(frame.y() / size.height());
    base.frame[2] = static_cast<float>(frame.width() / size.width());
    base.frame[3] = static_cast<float>(frame.height() / size.height());
    base.flags[0] = rhi->isYUpInNDC() ? 1.0f : 0.0f;
    base.flags[1] = rhi->isYUpInFramebuffer() ? 1.0f : 0.0f;
    base.flags[2] = static_cast<float>(parts.unit);
    const double aspect = frame.width() / std::max(1.0, frame.height());

    // One pass of the filter shader from `from` (and `input`) into `to` (cleared), or blended over what `to`
    // holds; or into the final target.
    const auto pass = [&](QRhiRenderTarget* target, bool clear, bool blend, Tex* from, Tex* input, const FilterPass& fp, float time,
                          float mix) {
        PassUniforms u = base;
        u.info[0] = static_cast<float>(fp.kind);
        u.info[1] = time;
        u.info[2] = mix;
        std::memcpy(u.p, fp.p.data(), sizeof(u.p));
        QRhiBuffer* ub = r.nextUbuf();
        QRhiResourceUpdateBatch* b = batch();
        if (b == nullptr) b = rhi->nextResourceUpdateBatch();
        QRhiGraphicsPipeline* user = nullptr;
        QRhiTexture* img = nullptr;
        if (fp.kind == kUserShaderKind) {
            user = r.userPipeline(target, fp.code);
            if (user != nullptr) {
                img = r.image(fp.image, b, fp.imageSeconds);
                std::memcpy(u.p + 8, parts.faces.data(), sizeof(float) * 16);
                std::memcpy(u.faces, parts.faces.data() + 16, sizeof(u.faces));
            }
            else u.info[0] = COPY; // code that does not compile leaves the picture as it was
        }
        b->updateDynamicBuffer(ub, 0, sizeof(PassUniforms), &u);
        endPass();
        cb->beginPass(target, clear ? QColor(0, 0, 0, 0) : parts.clear, {1.0f, 0}, b);
        cb->setGraphicsPipeline(user != nullptr ? user : r.pipeline(target, blend, fp.kind >= DOTS && fp.kind != kUserShaderKind));
        cb->setViewport(QRhiViewport(0, 0, static_cast<float>(target->pixelSize().width()), static_cast<float>(target->pixelSize().height())));
        cb->setShaderResources(user != nullptr ? r.userSrbFor(ub, from->texture.get(), input->texture.get(), img)
                                               : r.srbFor(ub, from->texture.get(), input->texture.get()));
        cb->draw(3);
        cb->endPass();
    };
    // Runs a step's filters over `x`, which then holds the result.
    const auto applyStep = [&](Tex*& x, const FilterStep& step) {
        for (const core::Json& f : step.filters) {
            const auto passes = filterPasses(f, step.seconds, parts.unit, aspect);
            if (passes.empty()) continue;
            const float mix = static_cast<float>(std::clamp(f.value("mix", 1.0) * step.strength, 0.0, 1.0));
            Tex* input = x;
            Tex* prev = x;
            for (const FilterPass& fp : passes) {
                Tex* to = r.take();
                pass(to->clear.get(), true, false, prev, input, fp, static_cast<float>(step.seconds), fp.lastOfFilter ? mix : 1.0f);
                if (prev != input) prev->busy = false;
                prev = to;
            }
            input->busy = false;
            x = prev;
        }
    };
    const auto composite = [&](Tex* from, Tex* onto) {
        FilterPass copy;
        pass(onto->keep.get(), false, true, from, from, copy, 0, 1);
        from->busy = false;
    };

    // Filters on one video track.
    std::map<int, std::vector<const FilterStep*>> layerSteps;
    std::vector<const FilterStep*> structure; // below and above, by track
    std::vector<const FilterStep*> frameSteps;
    for (const FilterStep& s : steps) {
        if (s.scope == FilterScope::Layer) layerSteps[s.target].push_back(&s);
        else if (s.scope == FilterScope::Frame) frameSteps.push_back(&s);
        else structure.push_back(&s);
    }

    struct Level {
        Tex* tex;
        const FilterStep* step;
    };
    std::vector<Level> levels;
    Tex* root = r.take();
    drawOn(root, true, parts.clear);
    if (parts.background != nullptr) parts.background->draw(cb, size);
    levels.push_back({root, nullptr});

    std::size_t next = 0;
    bool shapesDrawn = parts.shapes == nullptr;
    // Draws everything on tracks before `track`, back to front, onto the top level.
    const auto drawBefore = [&](long long track) {
        for (;;) {
            const long long layerTrack = next < parts.layers.size() ? parts.layers[next].track : LLONG_MAX;
            const long long shapeTrack = shapesDrawn ? LLONG_MAX : parts.shapesTrack;
            if (std::min(layerTrack, shapeTrack) >= track) return;
            if (layerTrack <= shapeTrack) {
                std::size_t end = next;
                while (end < parts.layers.size() && parts.layers[end].track == layerTrack) ++end;
                const auto own = layerSteps.find(static_cast<int>(layerTrack));
                if (own != layerSteps.end()) {
                    Tex* t = r.take();
                    drawOn(t, true, QColor(0, 0, 0, 0));
                    parts.compositor->draw(cb, size, next, end - next);
                    endPass();
                    for (const FilterStep* s : own->second) applyStep(t, *s);
                    composite(t, levels.back().tex);
                } else {
                    drawOn(levels.back().tex, false, parts.clear);
                    parts.compositor->draw(cb, size, next, end - next);
                }
                next = end;
            } else {
                drawOn(levels.back().tex, false, parts.clear);
                parts.shapes->draw(cb, size);
                shapesDrawn = true;
            }
        }
    };
    for (const FilterStep* s : structure) {
        drawBefore(s->track);
        if (s->scope == FilterScope::Below) {
            endPass();
            applyStep(levels.back().tex, *s);
        } else {
            Tex* t = r.take();
            drawOn(t, true, QColor(0, 0, 0, 0));
            levels.push_back({t, s});
        }
    }
    drawBefore(LLONG_MAX);
    endPass();
    while (levels.size() > 1) {
        Level top = levels.back();
        levels.pop_back();
        applyStep(top.tex, *top.step);
        composite(top.tex, levels.back().tex);
    }
    if (parts.captions != nullptr) {
        drawOn(levels.front().tex, false, parts.clear);
        parts.captions->draw(cb, size);
        endPass();
    }
    for (const FilterStep* s : frameSteps) applyStep(levels.front().tex, *s);

    FilterPass copy;
    pass(out, false, false, levels.front().tex, levels.front().tex, copy, 0, 1);
    if (pending != nullptr) pending->release();
}

} // namespace canawesome::render
