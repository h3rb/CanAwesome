// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "canawesome/plugins/Plugin.hpp"

extern "C" {
#include <quickjs.h>
}

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <sstream>
#include <cstring>
#include <stdexcept>

namespace canawesome::plugins {

namespace {

using Clock = std::chrono::steady_clock;

// Most shapes one render() call may return; more is a runaway plugin.
constexpr std::int64_t kMaxShapes = 2000;

// Merges the manifest's parameter defaults with an instance's overrides. Runs inside the plugin's
// context but is held only by the host, never put on the global object.
constexpr const char* kMergeParams = R"JS((function (declared, overrides) {
    const out = {};
    for (const k in declared) {
        const d = declared[k];
        out[k] = d !== null && typeof d === "object" && "default" in d ? d.default : d;
    }
    for (const k in overrides) out[k] = overrides[k];
    return Object.freeze(out);
}))JS";

std::string readFile(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read " + path.string());
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

int hexDigit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

} // namespace

bool parseColor(const std::string& text, Color& out)
{
    if (text.empty() || text[0] != '#') return false;
    const std::string h = text.substr(1);
    for (char c : h) {
        if (hexDigit(c) < 0) return false;
    }
    auto pair = [&](std::size_t i) { return static_cast<float>(hexDigit(h[i]) * 16 + hexDigit(h[i + 1])) / 255.0f; };
    auto single = [&](std::size_t i) { return static_cast<float>(hexDigit(h[i]) * 17) / 255.0f; };
    if (h.size() == 3) {
        out = {single(0), single(1), single(2), 1.0f};
    } else if (h.size() == 6) {
        out = {pair(0), pair(2), pair(4), 1.0f};
    } else if (h.size() == 8) {
        out = {pair(0), pair(2), pair(4), pair(6)};
    } else {
        return false;
    }
    return true;
}

struct Plugin::Impl {
    JSRuntime* rt = nullptr;
    JSContext* ctx = nullptr;
    JSValue render = JS_UNDEFINED;
    JSValue merge = JS_UNDEFINED;
    JSValue declared = JS_UNDEFINED;
    std::vector<JSValue> instances;
    std::string name;
    std::string version;
    int api = 1;
    std::string error;
    PluginLimits limits;
    Stats stats;
    Clock::time_point deadline{};
    bool interrupted = false;

    ~Impl()
    {
        if (ctx != nullptr) {
            for (JSValue& v : instances) JS_FreeValue(ctx, v);
            JS_FreeValue(ctx, render);
            JS_FreeValue(ctx, merge);
            JS_FreeValue(ctx, declared);
            JS_FreeContext(ctx);
        }
        if (rt != nullptr) JS_FreeRuntime(rt);
    }

    static int onInterrupt(JSContext*, void* opaque)
    {
        auto* self = static_cast<Impl*>(opaque);
        if (Clock::now() > self->deadline) {
            self->interrupted = true;
            return 1;
        }
        return 0;
    }

    void arm(double ms)
    {
        interrupted = false;
        deadline = Clock::now() + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double, std::milli>(ms));
    }

    std::string exceptionText(double budgetMs)
    {
        JSValue e = JS_GetException(ctx);
        std::string text;
        if (interrupted) {
            text = "stopped after its time budget of " + std::to_string(static_cast<int>(budgetMs)) + " ms";
        } else {
            const char* s = JS_ToCString(ctx, e);
            text = s != nullptr ? s : "unknown error";
            if (s != nullptr) JS_FreeCString(ctx, s);
            JSValue stack = JS_GetPropertyStr(ctx, e, "stack");
            if (JS_IsString(stack)) {
                const char* st = JS_ToCString(ctx, stack);
                if (st != nullptr && *st != '\0') text += std::string("\n") + st;
                if (st != nullptr) JS_FreeCString(ctx, st);
            }
            JS_FreeValue(ctx, stack);
        }
        JS_FreeValue(ctx, e);
        return text;
    }

    std::string str(JSValueConst obj, const char* key, const std::string& fallback = {})
    {
        JSValue v = JS_GetPropertyStr(ctx, obj, key);
        std::string out = fallback;
        if (JS_IsString(v)) {
            const char* s = JS_ToCString(ctx, v);
            if (s != nullptr) {
                out = s;
                JS_FreeCString(ctx, s);
            }
        }
        JS_FreeValue(ctx, v);
        return out;
    }

    float num(JSValueConst obj, const char* key, float fallback = 0)
    {
        JSValue v = JS_GetPropertyStr(ctx, obj, key);
        double d = fallback;
        if (JS_IsNumber(v)) JS_ToFloat64(ctx, &d, v);
        JS_FreeValue(ctx, v);
        return std::isfinite(d) ? static_cast<float>(d) : fallback;
    }

    bool flag(JSValueConst obj, const char* key)
    {
        JSValue v = JS_GetPropertyStr(ctx, obj, key);
        const bool b = JS_ToBool(ctx, v) > 0;
        JS_FreeValue(ctx, v);
        return b;
    }

    Color color(JSValueConst obj, const char* key)
    {
        Color c;
        const std::string s = str(obj, key);
        if (!s.empty() && !parseColor(s, c)) throw std::runtime_error(std::string("bad colour in ") + key + ": " + s);
        return c;
    }

    Shape toShape(JSValueConst obj)
    {
        Shape s;
        const std::string type = str(obj, "type");
        if (type == "rect") {
            s.kind = ShapeKind::Rect;
        } else if (type == "ellipse") {
            s.kind = ShapeKind::Ellipse;
        } else if (type == "line") {
            s.kind = ShapeKind::Line;
        } else if (type == "triangle") {
            s.kind = ShapeKind::Triangle;
        } else if (type == "text") {
            s.kind = ShapeKind::Text;
        } else if (type == "model") {
            s.kind = ShapeKind::Model;
        } else if (type == "image") {
            s.kind = ShapeKind::Image;
        } else {
            throw std::runtime_error("unknown shape type \"" + type + "\"");
        }
        s.x = num(obj, "x");
        s.y = num(obj, "y");
        s.w = num(obj, "w");
        s.h = num(obj, "h");
        s.x2 = num(obj, "x2");
        s.y2 = num(obj, "y2");
        s.x3 = num(obj, "x3");
        s.y3 = num(obj, "y3");
        s.radius = num(obj, "radius");
        s.rotation = num(obj, "rotation");
        s.fill = color(obj, "fill");
        s.stroke = color(obj, "stroke");
        s.strokeWidth = num(obj, s.kind == ShapeKind::Line ? "width" : "strokeWidth", s.kind == ShapeKind::Line ? 4.0f : 0.0f);
        s.opacity = std::clamp(num(obj, "opacity", 1.0f), 0.0f, 1.0f);
        if (s.kind == ShapeKind::Text) {
            s.text = str(obj, "text");
            if (s.text.size() > 1000) s.text.resize(1000);
            s.size = std::clamp(num(obj, "size", 32.0f), 1.0f, 400.0f);
            const std::string align = str(obj, "align", "center");
            s.align = align == "left" ? -1 : align == "right" ? 1 : 0;
            s.bold = flag(obj, "bold");
            s.font = str(obj, "font");
            if (s.font.size() > 1024) s.font.clear();
        }
        if (s.kind == ShapeKind::Image) {
            s.model = str(obj, "image");
            if (s.model.size() > 1024) s.model.clear();
        }
        if (s.kind == ShapeKind::Model) {
            s.model = str(obj, "model");
            if (s.model.size() > 1024) s.model.clear();
            s.size = std::clamp(num(obj, "size", 400.0f), 1.0f, 4000.0f);
            s.tilt = std::clamp(num(obj, "tilt", 0.0f), -90.0f, 90.0f);
        }
        return s;
    }
};

Plugin::Plugin() : impl_(std::make_unique<Impl>()) {}
Plugin::~Plugin() = default;

std::unique_ptr<Plugin> Plugin::loadFolder(const std::filesystem::path& folder, const PluginLimits& limits)
{
    return fromSource(readFile(folder / "manifest.json"), readFile(folder / "main.js"), limits);
}

// QuickJS limits the native (C) stack its interpreter uses. AddressSanitizer pads every stack frame with
// redzones, so the same script needs several times the stack under it; scale the limit so sanitizer builds
// run the plugins that release builds run.
#if defined(__SANITIZE_ADDRESS__)
constexpr std::size_t kSanitizerStackScale = 4;
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
constexpr std::size_t kSanitizerStackScale = 4;
#else
constexpr std::size_t kSanitizerStackScale = 1;
#endif
#else
constexpr std::size_t kSanitizerStackScale = 1;
#endif

std::unique_ptr<Plugin> Plugin::fromSource(const std::string& manifestJson, const std::string& script,
                                           const PluginLimits& limits)
{
    std::unique_ptr<Plugin> p(new Plugin);
    Impl& d = *p->impl_;
    d.limits = limits;
    d.rt = JS_NewRuntime();
    if (d.rt == nullptr) throw std::runtime_error("cannot create a JavaScript runtime");
    JS_SetMemoryLimit(d.rt, limits.memoryBytes);
    JS_SetMaxStackSize(d.rt, limits.stackBytes * kSanitizerStackScale);
    JS_SetInterruptHandler(d.rt, &Impl::onInterrupt, &d);
    // The standard language only. No quickjs-libc (std, os), no module loader, no host objects.
    d.ctx = JS_NewContext(d.rt);
    if (d.ctx == nullptr) throw std::runtime_error("cannot create a JavaScript context");

    JSValue manifest = JS_ParseJSON(d.ctx, manifestJson.c_str(), manifestJson.size(), "manifest.json");
    if (JS_IsException(manifest)) throw std::runtime_error("manifest.json: " + d.exceptionText(0));
    d.name = d.str(manifest, "name");
    d.version = d.str(manifest, "version", "0");
    JSValue api = JS_GetPropertyStr(d.ctx, manifest, "api");
    double apiNumber = 1;
    const bool apiGiven = !JS_IsUndefined(api);
    const bool apiIsNumber = JS_IsNumber(api) && JS_ToFloat64(d.ctx, &apiNumber, api) == 0;
    JS_FreeValue(d.ctx, api);
    if (apiGiven && (!apiIsNumber || apiNumber < 1 || apiNumber > 1000 || apiNumber != std::floor(apiNumber))) {
        JS_FreeValue(d.ctx, manifest);
        throw std::runtime_error("manifest.json: \"api\" must be a whole number, such as 1");
    }
    d.api = static_cast<int>(apiNumber);
    if (d.api > kPluginApi) {
        const std::string who = d.name.empty() ? std::string("this plugin") : d.name;
        JS_FreeValue(d.ctx, manifest);
        throw std::runtime_error(who + " needs plugin API " + std::to_string(d.api) + "; this version of CanAwesome runs API " +
                                 std::to_string(kPluginApi) + ". Update CanAwesome to use it.");
    }
    JSValue permissions = JS_GetPropertyStr(d.ctx, manifest, "permissions");
    std::int64_t permissionCount = 0;
    if (JS_IsArray(permissions)) JS_GetLength(d.ctx, permissions, &permissionCount);
    std::string firstPermission;
    if (permissionCount > 0) {
        JSValue first = JS_GetPropertyUint32(d.ctx, permissions, 0);
        if (JS_IsString(first)) {
            const char* s = JS_ToCString(d.ctx, first);
            firstPermission = s != nullptr ? s : "";
            if (s != nullptr) JS_FreeCString(d.ctx, s);
        }
        JS_FreeValue(d.ctx, first);
    }
    JS_FreeValue(d.ctx, permissions);
    d.declared = JS_GetPropertyStr(d.ctx, manifest, "params");
    JS_FreeValue(d.ctx, manifest);
    if (d.name.empty()) throw std::runtime_error("manifest.json has no name");
    if (permissionCount > 0) {
        throw std::runtime_error(d.name + " asks for permission \"" + firstPermission +
                                 "\"; this version cannot grant permissions to plugins");
    }

    d.arm(500);
    d.merge = JS_Eval(d.ctx, kMergeParams, std::strlen(kMergeParams), "<host>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(d.merge)) throw std::runtime_error("host prelude: " + d.exceptionText(500));

    d.arm(500); // loading a plugin may build tables, but not forever
    JSValue result = JS_Eval(d.ctx, script.c_str(), script.size(), "main.js", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(result)) throw std::runtime_error(d.name + ": " + d.exceptionText(500));
    JS_FreeValue(d.ctx, result);

    JSValue global = JS_GetGlobalObject(d.ctx);
    d.render = JS_GetPropertyStr(d.ctx, global, "render");
    JS_FreeValue(d.ctx, global);
    if (!JS_IsFunction(d.ctx, d.render)) throw std::runtime_error(d.name + ": main.js defines no render(time, params) function");
    return p;
}

const std::string& Plugin::name() const { return impl_->name; }
const std::string& Plugin::version() const { return impl_->version; }
int Plugin::api() const { return impl_->api; }
const std::string& Plugin::lastError() const { return impl_->error; }
Plugin::Stats Plugin::stats() const { return impl_->stats; }

int Plugin::addInstance(const std::string& paramsJson)
{
    Impl& d = *impl_;
    JSValue overrides = JS_ParseJSON(d.ctx, paramsJson.c_str(), paramsJson.size(), "params");
    if (JS_IsException(overrides)) throw std::runtime_error("instance parameters: " + d.exceptionText(0));
    JSValue args[2] = {d.declared, overrides};
    d.arm(100);
    JSValue params = JS_Call(d.ctx, d.merge, JS_UNDEFINED, 2, args);
    JS_FreeValue(d.ctx, overrides);
    if (JS_IsException(params)) throw std::runtime_error("instance parameters: " + d.exceptionText(100));
    d.instances.push_back(params);
    return static_cast<int>(d.instances.size()) - 1;
}

bool Plugin::render(int instance, double time, std::vector<Shape>& out)
{
    Impl& d = *impl_;
    if (instance < 0 || static_cast<std::size_t>(instance) >= d.instances.size()) {
        d.error = "no such instance";
        return false;
    }
    const auto start = Clock::now();
    d.arm(d.limits.callBudgetMs);
    JSValue args[2] = {JS_NewFloat64(d.ctx, time), d.instances[static_cast<std::size_t>(instance)]};
    JSValue result = JS_Call(d.ctx, d.render, JS_UNDEFINED, 2, args);
    bool ok = true;
    const std::size_t before = out.size();
    if (JS_IsException(result)) {
        d.error = d.name + ": " + d.exceptionText(d.limits.callBudgetMs);
        ok = false;
    } else if (!JS_IsArray(result)) {
        d.error = d.name + ": render() must return an array of shapes";
        ok = false;
    } else {
        std::int64_t n = 0;
        JS_GetLength(d.ctx, result, &n);
        if (n > kMaxShapes) {
            d.error = d.name + ": render() returned " + std::to_string(n) + " shapes (limit " + std::to_string(kMaxShapes) + ")";
            ok = false;
        }
        for (std::int64_t i = 0; ok && i < n; ++i) {
            JSValue item = JS_GetPropertyUint32(d.ctx, result, static_cast<std::uint32_t>(i));
            try {
                out.push_back(d.toShape(item));
            } catch (const std::exception& e) {
                d.error = d.name + ": shape " + std::to_string(i) + ": " + e.what();
                ok = false;
            }
            JS_FreeValue(d.ctx, item);
        }
    }
    JS_FreeValue(d.ctx, result);
    if (!ok) {
        out.resize(before);
        ++d.stats.failures;
    }
    const double ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    ++d.stats.calls;
    d.stats.totalMs += ms;
    d.stats.maxMs = std::max(d.stats.maxMs, ms);
    return ok;
}

} // namespace canawesome::plugins
