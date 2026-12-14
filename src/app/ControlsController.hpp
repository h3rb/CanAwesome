// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ProjectController.hpp"

#include <canawesome/core/Controls.hpp>

#include <QJSValue>
#include <QObject>
#include <QStringList>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

namespace canawesome::app {

// The app's actions (play, step, split at the playhead, open the export dialog, ...) and the keys bound
// to them. Keyboard shortcuts in Main.qml take their keys from `keys` and run their action through
// run(); the person can change any of them on the Controls page, and the changes are kept as overrides
// of the built-in keys in <data>/controls/keyboard.json. The same actions are reachable from the bus
// (actions.list, action.run, controls.*), so the agent socket, the CLI and, later, MIDI and other
// devices run exactly what a key runs. Design: docs/dev/controls.md.
class ControlsController : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(Controls)
    Q_PROPERTY(canawesome::app::ProjectController* project READ project WRITE setProject NOTIFY projectChanged)
    // Asked for a context token's value when an action's params use one: function(name) returning a
    // value, or undefined when there is none (no clip selected). Names: playhead, selection, in, out.
    Q_PROPERTY(QJSValue tokenSource READ tokenSource WRITE setTokenSource NOTIFY tokenSourceChanged)
    // action name -> list of key texts ("Ctrl+Shift+X"), for every action, empty when unbound.
    Q_PROPERTY(QVariantMap keys READ keys NOTIFY changed)
    // [{name, label, group, keys, defaultKeys, changed}] in display order.
    Q_PROPERTY(QVariantList actions READ actions NOTIFY changed)
    // [{key, actions: [label, ...]}]: keys bound to more than one action (only one of them can act).
    Q_PROPERTY(QVariantList conflicts READ conflicts NOTIFY changed)
    Q_PROPERTY(bool customized READ customized NOTIFY changed)
    Q_PROPERTY(QString lastError READ lastError NOTIFY changed)

public:
    explicit ControlsController(QObject* parent = nullptr);

    ProjectController* project() const { return project_; }
    void setProject(ProjectController* project);
    QJSValue tokenSource() const { return tokenSource_; }
    void setTokenSource(const QJSValue& source);

    QVariantMap keys() const { return keys_; }
    QVariantList actions() const;
    QVariantList conflicts() const;
    bool customized() const { return !overrides_.empty(); }
    QString lastError() const { return lastError_; }

    // The key text of a key press, as the profile stores it; empty for a modifier key on its own.
    Q_INVOKABLE QString keyText(int key, int modifiers) const;
    // The action a key runs, or "" (the first one, if several).
    Q_INVOKABLE QString actionForKey(const QString& key) const;
    Q_INVOKABLE QString labelOf(const QString& action) const;
    // Binds `key` to `action`, taking it from any action that had it. Returns the label of that action,
    // or "" when the key was free.
    Q_INVOKABLE QString addKey(const QString& action, const QString& key);
    Q_INVOKABLE void removeKey(const QString& action, const QString& key);
    Q_INVOKABLE void setKeys(const QString& action, const QStringList& keys);
    Q_INVOKABLE void resetAction(const QString& action);
    Q_INVOKABLE void resetAll();
    // Writes or reads the person's changes as a canawesome-controls/1 file. False with lastError on failure.
    Q_INVOKABLE bool exportTo(const QUrl& file);
    Q_INVOKABLE bool importFrom(const QUrl& file);

    // Runs an app action (emits actionRequested for the UI to do it) or, failing that, a bus command
    // with its tokens filled in. Returns what the command returned; throws core::CommandError.
    core::Json runAction(const std::string& name, const core::Json& params);
    // From QML: as runAction, reporting a failure in the log instead of throwing.
    Q_INVOKABLE void run(const QString& name, const QVariantMap& params = {});

    // The built-in keyboard profile.
    static const core::controls::Profile& builtInKeyboard();
    static QString storePath();

signals:
    void projectChanged();
    void tokenSourceChanged();
    void changed();
    // The UI runs the app action `name` (Main.qml's runAction).
    void actionRequested(const QString& name, const QVariantMap& params);

private:
    void addCommands(core::CommandBus& bus);
    void rebuild();
    void save();
    void load();
    core::Json listActions() const;
    std::vector<core::controls::Binding> currentBindings(const std::string& action) const;

    ProjectController* project_ = nullptr;
    QJSValue tokenSource_;
    core::controls::ActionRegistry registry_;
    core::controls::Overrides overrides_;
    core::controls::Profile profile_; // built-in with overrides applied
    QVariantMap keys_;
    QString lastError_;
};

} // namespace canawesome::app
