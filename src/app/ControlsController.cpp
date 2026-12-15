// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ControlsController.hpp"

#include "PortableMode.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJSEngine>
#include <QKeySequence>
#include <QLoggingCategory>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>

namespace canawesome::app {

namespace {

Q_LOGGING_CATEGORY(lc, "canawesome.controls")

namespace ctl = core::controls;
using core::Json;

struct Default {
    const char* name;
    const char* label;
    const char* group;
    std::vector<const char*> keys;
};

// Every app action, in the order the Controls page and the shortcuts list show them. The keys are the
// ones CanAwesome has always had.
const std::vector<Default>& defaults()
{
    static const std::vector<Default> list{
        {"ui.new-project", QT_TR_NOOP("New project"), "Anywhere", {"Ctrl+N"}},
        {"ui.open-project", QT_TR_NOOP("Open a project"), "Anywhere", {"Ctrl+O"}},
        {"ui.save-project", QT_TR_NOOP("Save the project"), "Anywhere", {"Ctrl+S"}},
        {"ui.save-project-as", QT_TR_NOOP("Save the project under another name"), "Anywhere", {"Ctrl+Shift+S"}},
        {"ui.add-media", QT_TR_NOOP("Add media (video and sound files)"), "Anywhere", {"Ctrl+I"}},
        {"ui.export", QT_TR_NOOP("Export the timeline to a video file"), "Anywhere", {"Ctrl+E"}},
        {"edit.undo", QT_TR_NOOP("Undo"), "Anywhere", {"Ctrl+Z"}},
        {"edit.redo", QT_TR_NOOP("Redo"), "Anywhere", {"Ctrl+Y", "Ctrl+Shift+Z"}},
        {"ui.history", QT_TR_NOOP("Show the undo history"), "Anywhere", {"Ctrl+H"}},
        {"ui.shortcuts", QT_TR_NOOP("Show the keyboard shortcuts"), "Anywhere", {"F1"}},
        {"ui.controls", QT_TR_NOOP("Change keys and controls"), "Anywhere", {}},

        {"transport.toggle", QT_TR_NOOP("Play or pause"), "Playback", {"Space"}},
        {"transport.mute", QT_TR_NOOP("Mute or unmute the preview"), "Playback", {"M"}},
        {"transport.loop", QT_TR_NOOP("Loop playback: the marked part, or the whole timeline"), "Playback", {"L"}},
        {"playhead.step-back", QT_TR_NOOP("Step one frame back"), "Playback", {"Left"}},
        {"playhead.step-forward", QT_TR_NOOP("Step one frame forward"), "Playback", {"Right"}},
        {"playhead.start", QT_TR_NOOP("Jump to the start"), "Playback", {"Home"}},
        {"playhead.end", QT_TR_NOOP("Jump to the end"), "Playback", {"End"}},
        {"playhead.previous-edit", QT_TR_NOOP("Jump to the previous place a clip starts or ends"), "Playback", {"Up"}},
        {"playhead.next-edit", QT_TR_NOOP("Jump to the next place a clip starts or ends"), "Playback", {"Down"}},
        {"range.mark-in", QT_TR_NOOP("Mark where the part to export starts"), "Playback", {"I"}},
        {"range.mark-out", QT_TR_NOOP("Mark where the part to export ends"), "Playback", {"O"}},
        {"range.clear", QT_TR_NOOP("Clear the marked part"), "Playback", {"Alt+X"}},
        {"marker.add-here", QT_TR_NOOP("Add a marker at the playhead"), "Playback", {"Ctrl+M"}},
        {"marker.previous", QT_TR_NOOP("Jump to the previous marker"), "Playback", {"Ctrl+Left"}},
        {"marker.next", QT_TR_NOOP("Jump to the next marker"), "Playback", {"Ctrl+Right"}},

        {"clip.split-here", QT_TR_NOOP("Split at the playhead (the selected clip, or every track when nothing is selected)"), "Timeline", {"S"}},
        {"selection.delete", QT_TR_NOOP("Delete the selected clip"), "Timeline", {"Del", "Backspace"}},
        {"selection.ripple-delete", QT_TR_NOOP("Delete the selected clip and close the gap"), "Timeline", {"Shift+Del", "Ctrl+Del"}},
        {"selection.copy", QT_TR_NOOP("Copy the selected clip"), "Timeline", {"Ctrl+C"}},
        {"selection.paste", QT_TR_NOOP("Paste a copy at the playhead"), "Timeline", {"Ctrl+V"}},
        {"selection.cut", QT_TR_NOOP("Cut the selected clip: copy it, then delete it"), "Timeline", {"Ctrl+X"}},
        {"selection.duplicate", QT_TR_NOOP("Duplicate the selected clip right after itself"), "Timeline", {"Ctrl+D"}},
        {"selection.nudge-back", QT_TR_NOOP("Nudge the selected clip a frame earlier"), "Timeline", {"Alt+Left"}},
        {"selection.nudge-forward", QT_TR_NOOP("Nudge the selected clip a frame later"), "Timeline", {"Alt+Right"}},
        {"selection.nudge-back-second", QT_TR_NOOP("Nudge the selected clip a second earlier"), "Timeline", {"Alt+Shift+Left"}},
        {"selection.nudge-forward-second", QT_TR_NOOP("Nudge the selected clip a second later"), "Timeline", {"Alt+Shift+Right"}},
        {"selection.clear", QT_TR_NOOP("Clear the selection"), "Timeline", {"Esc"}},
        {"range.cut", QT_TR_NOOP("Cut the marked part out of every track and close the gap"), "Timeline", {"Ctrl+Shift+X"}},
        {"timeline.zoom-in", QT_TR_NOOP("Zoom the timeline in"), "Timeline", {"=", "Ctrl+=", "Ctrl++"}},
        {"timeline.zoom-out", QT_TR_NOOP("Zoom the timeline out"), "Timeline", {"-", "Ctrl+-"}},
        {"timeline.fit", QT_TR_NOOP("Fit the whole timeline (time zoom back to 1:1)"), "Timeline", {"0", "Ctrl+0"}},
        {"timeline.taller", QT_TR_NOOP("Make the timeline's tracks taller"), "Timeline", {"Alt+=", "Alt++"}},
        {"timeline.shorter", QT_TR_NOOP("Make the timeline's tracks shorter"), "Timeline", {"Alt+-"}},
        {"timeline.reset-height", QT_TR_NOOP("Tracks back to their usual height (1:1)"), "Timeline", {"Alt+0"}},
        {"timeline.group", QT_TR_NOOP("Group: fold the marked part, or the selected clip and the clips linked to it, into one element"), "Timeline", {"Ctrl+G"}},
        {"timeline.ungroup", QT_TR_NOOP("Ungroup the selected group"), "Timeline", {"Ctrl+Shift+G"}},
        {"timeline.open-group", QT_TR_NOOP("Open the selected group to work inside it, or close the open one"), "Timeline", {"Ctrl+Shift+E"}},
        {"view.zoom-in", QT_TR_NOOP("Zoom the canvas view in"), "Timeline", {"Ctrl+Shift+=", "Ctrl+Shift++"}},
        {"view.zoom-out", QT_TR_NOOP("Zoom the canvas view out"), "Timeline", {"Ctrl+Shift+-", "Ctrl+Shift+_"}},
        {"view.fit", QT_TR_NOOP("Fit the frame in the view"), "Timeline", {"Ctrl+Shift+1", "Ctrl+Shift+!"}},

        {"add.callout", QT_TR_NOOP("Add a callout"), "Add at the playhead", {"C"}},
        {"add.step", QT_TR_NOOP("Add a numbered step"), "Add at the playhead", {"N"}},
        {"add.highlight", QT_TR_NOOP("Add a highlight"), "Add at the playhead", {"H"}},
        {"add.arrow", QT_TR_NOOP("Add an arrow"), "Add at the playhead", {"A"}},
        {"add.blur", QT_TR_NOOP("Add a blur"), "Add at the playhead", {"B"}},
        {"add.zoom", QT_TR_NOOP("Add a zoom"), "Add at the playhead", {"Z"}},
        {"add.caption", QT_TR_NOOP("Add a caption"), "Add at the playhead", {"T"}},
    };
    return list;
}

QString normalized(const QString& key)
{
    const QKeySequence seq = QKeySequence::fromString(key, QKeySequence::PortableText);
    const QString text = seq.toString(QKeySequence::PortableText);
    return text.isEmpty() ? key : text;
}

QString str(const std::string& s)
{
    return QString::fromStdString(s);
}

} // namespace

const ctl::Profile& ControlsController::builtInKeyboard()
{
    static const ctl::Profile profile = [] {
        ctl::Profile p{"keyboard", "Keyboard", "keyboard", {}};
        for (const auto& d : defaults())
            for (const char* key : d.keys) p.bindings.push_back({normalized(QString::fromLatin1(key)).toStdString(), d.name});
        return p;
    }();
    return profile;
}

QString ControlsController::storePath()
{
    const QString portable = portableRoot();
    return QDir(portable.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) : portable + QStringLiteral("/data"))
        .filePath(QStringLiteral("controls/keyboard.json"));
}

ControlsController::ControlsController(QObject* parent) : QObject(parent)
{
    for (const auto& d : defaults()) registry_.add({d.name, tr(d.label).toStdString(), d.group});
    registry_.setHandler([this](const std::string& name, const Json& params) {
        emit actionRequested(str(name), QJsonDocument::fromJson(QByteArray::fromStdString(params.dump())).object().toVariantMap());
        return Json{{"ran", name}};
    });
    load();
    rebuild();
}

void ControlsController::setProject(ProjectController* project)
{
    if (project == project_ || project_ != nullptr || project == nullptr) return; // commands are added once
    project_ = project;
    addCommands(project->bus());
    emit projectChanged();
}

void ControlsController::setTokenSource(const QJSValue& source)
{
    tokenSource_ = source;
    emit tokenSourceChanged();
}

void ControlsController::load()
{
    overrides_.clear();
    QFile f(storePath());
    if (!f.exists()) return;
    try {
        if (!f.open(QIODevice::ReadOnly)) throw std::runtime_error(f.errorString().toStdString());
        overrides_ = ctl::overridesFromJson(Json::parse(f.readAll().toStdString()), "keyboard");
        for (auto& [action, list] : overrides_)
            for (auto& b : list) b.control = normalized(str(b.control)).toStdString();
    } catch (const std::exception& e) {
        // A broken file must not take the keys away: start from the built-in keys and say why.
        overrides_.clear();
        lastError_ = tr("Your keys could not be read (%1), so the built-in keys are in use.").arg(QString::fromUtf8(e.what()));
        qCWarning(lc) << lastError_;
    }
}

void ControlsController::save()
{
    const QString path = storePath();
    if (overrides_.empty()) {
        QFile::remove(path);
        return;
    }
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        lastError_ = tr("Could not save your keys: %1").arg(f.errorString());
        return;
    }
    f.write(QByteArray::fromStdString(ctl::overridesToJson("keyboard", overrides_).dump(2)));
    if (!f.commit()) lastError_ = tr("Could not save your keys: %1").arg(f.errorString());
}

void ControlsController::rebuild()
{
    // Overrides of actions this version no longer has are kept in the file but do nothing.
    profile_ = ctl::applyOverrides(builtInKeyboard(), overrides_);
    keys_.clear();
    for (const auto& a : registry_.list()) {
        QStringList list;
        for (const auto& c : ctl::controlsFor(profile_, a.name)) list << str(c);
        keys_.insert(str(a.name), list);
    }
    emit changed();
}

QVariantList ControlsController::actions() const
{
    QVariantList out;
    for (const auto& a : registry_.list()) {
        QStringList defaultsList;
        for (const auto& c : ctl::controlsFor(builtInKeyboard(), a.name)) defaultsList << str(c);
        out.append(QVariantMap{{"name", str(a.name)},
                               {"label", str(a.label)},
                               {"group", str(a.group)},
                               {"keys", keys_.value(str(a.name))},
                               {"defaultKeys", defaultsList},
                               {"changed", overrides_.contains(a.name)}});
    }
    return out;
}

QVariantList ControlsController::conflicts() const
{
    QVariantList out;
    for (const auto& c : ctl::conflicts(profile_)) {
        QStringList labels;
        for (const auto& a : c.actions) labels << labelOf(str(a));
        out.append(QVariantMap{{"key", str(c.control)}, {"actions", labels}});
    }
    return out;
}

QString ControlsController::keyText(int key, int modifiers) const
{
    switch (key) {
    case Qt::Key_Control: case Qt::Key_Shift: case Qt::Key_Alt: case Qt::Key_Meta:
    case Qt::Key_AltGr: case Qt::Key_unknown: case 0:
        return {};
    default:
        break;
    }
    // Keep Shift for letters and named keys; Qt gives a shifted symbol ("!") its own key already.
    const auto mods = Qt::KeyboardModifiers(modifiers) & (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier);
    return QKeySequence(QKeyCombination(mods, Qt::Key(key))).toString(QKeySequence::PortableText);
}

QString ControlsController::actionForKey(const QString& key) const
{
    const auto* b = ctl::find(profile_, normalized(key).toStdString(), "press", {});
    return b == nullptr ? QString() : str(b->action);
}

QString ControlsController::labelOf(const QString& action) const
{
    const auto* info = registry_.info(action.toStdString());
    return info == nullptr ? action : str(info->label);
}

std::vector<ctl::Binding> ControlsController::currentBindings(const std::string& action) const
{
    std::vector<ctl::Binding> out;
    for (const auto& b : profile_.bindings)
        if (b.action == action) out.push_back(b);
    return out;
}

QString ControlsController::addKey(const QString& action, const QString& key)
{
    const std::string name = action.toStdString();
    const std::string control = normalized(key).toStdString();
    if (!registry_.has(name) || control.empty()) return {};
    QString takenFrom;
    for (const auto& a : registry_.list()) {
        if (a.name == name) continue;
        auto list = currentBindings(a.name);
        const auto before = list.size();
        std::erase_if(list, [&](const ctl::Binding& b) { return b.control == control; });
        if (list.size() != before) {
            takenFrom = str(a.label);
            overrides_[a.name] = list;
        }
    }
    auto list = currentBindings(name);
    if (std::none_of(list.begin(), list.end(), [&](const ctl::Binding& b) { return b.control == control; }))
        list.push_back({control, name});
    overrides_[name] = list;
    lastError_.clear();
    save();
    rebuild();
    return takenFrom;
}

void ControlsController::removeKey(const QString& action, const QString& key)
{
    const std::string name = action.toStdString();
    if (!registry_.has(name)) return;
    auto list = currentBindings(name);
    std::erase_if(list, [&](const ctl::Binding& b) { return b.control == normalized(key).toStdString(); });
    overrides_[name] = list;
    save();
    rebuild();
}

void ControlsController::setKeys(const QString& action, const QStringList& keys)
{
    const std::string name = action.toStdString();
    if (!registry_.has(name)) return;
    std::vector<ctl::Binding> list;
    for (const auto& k : keys)
        if (!k.isEmpty()) list.push_back({normalized(k).toStdString(), name});
    overrides_[name] = list;
    save();
    rebuild();
}

void ControlsController::resetAction(const QString& action)
{
    overrides_.erase(action.toStdString());
    save();
    rebuild();
}

void ControlsController::resetAll()
{
    overrides_.clear();
    lastError_.clear();
    save();
    rebuild();
}

bool ControlsController::exportTo(const QUrl& file)
{
    QSaveFile f(file.isLocalFile() ? file.toLocalFile() : file.toString());
    if (!f.open(QIODevice::WriteOnly)) {
        lastError_ = f.errorString();
        emit changed();
        return false;
    }
    f.write(QByteArray::fromStdString(ctl::overridesToJson("keyboard", overrides_).dump(2)));
    if (!f.commit()) {
        lastError_ = f.errorString();
        emit changed();
        return false;
    }
    return true;
}

bool ControlsController::importFrom(const QUrl& file)
{
    QFile f(file.isLocalFile() ? file.toLocalFile() : file.toString());
    try {
        if (!f.open(QIODevice::ReadOnly)) throw std::runtime_error(f.errorString().toStdString());
        auto imported = ctl::overridesFromJson(Json::parse(f.readAll().toStdString()), "keyboard");
        for (auto& [action, list] : imported)
            for (auto& b : list) b.control = normalized(str(b.control)).toStdString();
        overrides_ = std::move(imported);
    } catch (const std::exception& e) {
        lastError_ = tr("Could not read %1: %2").arg(f.fileName(), QString::fromUtf8(e.what()));
        emit changed();
        return false;
    }
    lastError_.clear();
    save();
    rebuild();
    return true;
}

Json ControlsController::runAction(const std::string& name, const Json& params)
{
    if (registry_.has(name)) return registry_.run(name, params);
    if (project_ == nullptr) throw core::CommandError(core::CommandError::Code::UnknownCommand, "no action " + name);
    const Json filled = ctl::resolveTokens(params, [this](std::string_view token) -> std::optional<Json> {
        if (!tokenSource_.isCallable()) return std::nullopt;
        const QJSValue v = tokenSource_.call({QJSValue(QString::fromUtf8(token.data(), qsizetype(token.size())))});
        if (v.isUndefined() || v.isNull() || v.isError()) return std::nullopt;
        if (v.isNumber()) return Json(v.toNumber());
        if (v.isBool()) return Json(v.toBool());
        const QString s = v.toString();
        if (s.isEmpty()) return std::nullopt;
        return Json(s.toStdString());
    });
    return project_->bus().execute(name, filled);
}

void ControlsController::run(const QString& name, const QVariantMap& params)
{
    try {
        (void)runAction(name.toStdString(), Json::parse(QJsonDocument(QJsonObject::fromVariantMap(params)).toJson(QJsonDocument::Compact).toStdString()));
    } catch (const std::exception& e) {
        qCWarning(lc) << name << e.what();
    }
}

Json ControlsController::listActions() const
{
    Json list = Json::array();
    for (const auto& a : registry_.list()) {
        Json keys = Json::array();
        for (const auto& c : ctl::controlsFor(profile_, a.name)) keys.push_back(c);
        list.push_back({{"name", a.name}, {"label", a.label}, {"group", a.group}, {"kind", a.kind}, {"keys", keys}});
    }
    return list;
}

void ControlsController::addCommands(core::CommandBus& bus)
{
    using core::CommandResult;
    // None of these change the project: not undoable. A bus command run by action.run records its own step.
    bus.add({"actions.list",
             "What keys and controls can run: the app's actions [{name, label, group, kind, keys}] (play, step, "
             "split at the playhead, dialogs...). Every bus command can be run too; commands.list has those",
             Json::parse(R"({"type":"object","additionalProperties":false})"), false},
            [this](const Json&) { return CommandResult{Json{{"actions", listActions()}}, {}, {}, {}}; });

    bus.add({"action.run",
             "Run an app action from actions.list, or any bus command, as a key or control would. In params, the "
             "text $playhead, $selection, $in or $out stands for the playhead's time, the selected clip, or the "
             "marked part's start or end right now",
             Json::parse(R"({"type":"object","properties":{"name":{"type":"string","minLength":3},
                 "params":{"type":"object","default":{}}},"required":["name"],"additionalProperties":false})"), false},
            [this](const Json& p) {
                const std::string name = p["name"];
                if (name == "action.run") throw std::invalid_argument("action.run cannot run itself");
                return CommandResult{runAction(name, p["params"]), {}, {}, {}};
            });

    bus.add({"controls.profile",
             "The keyboard profile in use: {format, id, name, device, bindings: [{control, action, ...}]}, the built-in "
             "keys with the person's changes, plus conflicts: [{control, actions}]",
             Json::parse(R"({"type":"object","additionalProperties":false})"), false},
            [this](const Json&) {
                Json out = ctl::toJson(profile_);
                Json list = Json::array();
                for (const auto& c : ctl::conflicts(profile_)) list.push_back({{"control", c.control}, {"actions", c.actions}});
                out["conflicts"] = list;
                return CommandResult{out, {}, {}, {}};
            });

    bus.add({"controls.bind",
             "Set the keys of an app action: keys is the whole list (empty: no key), or reset true to go back to the "
             "built-in keys. A key taken from another action is removed there. Saved at once",
             Json::parse(R"({"type":"object","properties":{"action":{"type":"string","minLength":3},
                 "keys":{"type":"array","items":{"type":"string","minLength":1}},"reset":{"type":"boolean","default":false}},
                 "required":["action"],"additionalProperties":false})"), false},
            [this](const Json& p) {
                const std::string action = p["action"];
                if (!registry_.has(action)) throw std::invalid_argument("no action " + action + " (see actions.list)");
                if (p["reset"].get<bool>()) {
                    resetAction(str(action));
                } else {
                    if (!p.contains("keys")) throw std::invalid_argument("give keys, or reset");
                    setKeys(str(action), {});
                    for (const auto& k : p["keys"]) addKey(str(action), str(k.get<std::string>()));
                }
                Json keys = Json::array();
                for (const auto& c : ctl::controlsFor(profile_, action)) keys.push_back(c);
                return CommandResult{Json{{"action", action}, {"keys", keys}}, {}, {}, {}};
            });

    bus.add({"controls.simulate",
             "Act as if a control had been used: control is a key's text (\"Ctrl+M\"). Runs what it is bound to and "
             "returns {action}, or {action: null} when it is bound to nothing. For tests, and to check a profile "
             "without the hardware",
             Json::parse(R"({"type":"object","properties":{"control":{"type":"string","minLength":1},
                 "gesture":{"type":"string","default":"press"}},"required":["control"],"additionalProperties":false})"), false},
            [this](const Json& p) {
                const std::string control = normalized(str(p["control"].get<std::string>())).toStdString();
                const auto* b = ctl::find(profile_, control, p["gesture"].get<std::string>(), {});
                if (b == nullptr) return CommandResult{Json{{"action", nullptr}}, {}, {}, {}};
                const ctl::Binding binding = *b; // runAction may rebuild the profile
                Json value = runAction(binding.action, binding.params);
                return CommandResult{Json{{"action", binding.action}, {"result", value}}, {}, {}, {}};
            });
}

} // namespace canawesome::app
