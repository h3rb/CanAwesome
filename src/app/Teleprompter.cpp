// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Teleprompter.hpp"
#include "TeleprompterText.hpp"

#include <QFile>
#include <QGuiApplication>
#include <QScreen>
#include <QStringDecoder>

#ifdef _WIN32
#include <windows.h>
#endif

namespace canawesome::app {

namespace {

constexpr qint64 kMaxScriptBytes = 4 * 1024 * 1024; // a script, not a book

} // namespace

QString Teleprompter::readScript(const QUrl& file)
{
    error_.clear();
    const QString path = file.isLocalFile() ? file.toLocalFile() : file.toString();
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        error_ = tr("%1 could not be opened: %2").arg(path, f.errorString());
        return {};
    }
    if (f.size() > kMaxScriptBytes) {
        error_ = tr("%1 is too long for a script (more than 4 MB)").arg(path);
        return {};
    }
    const QByteArray bytes = f.readAll();
    // UTF-8 (with or without a byte order mark) or UTF-16 with one; anything else is read as Latin-1.
    QString text;
    if (auto encoding = QStringConverter::encodingForData(bytes)) {
        QStringDecoder decode(*encoding);
        text = decode(bytes);
    } else {
        QStringDecoder utf8(QStringDecoder::Utf8);
        text = utf8(bytes);
        if (utf8.hasError()) text = QString::fromLatin1(bytes);
    }
    text.remove(QChar(0xFEFF));
    const QString lower = path.toLower();
    if (lower.endsWith(QStringLiteral(".md")) || lower.endsWith(QStringLiteral(".markdown"))) text = scriptFromMarkdown(text);
    else text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    if (text.trimmed().isEmpty()) {
        error_ = tr("%1 has no text to read").arg(path);
        return {};
    }
    return text;
}

QVariantList Teleprompter::displays() const
{
    QVariantList out;
    const auto screens = QGuiApplication::screens();
    for (int i = 0; i < screens.size(); ++i) {
        const QScreen* s = screens[i];
        const QRect g = s->geometry();
        out.append(QVariantMap{{QStringLiteral("index"), i},
                               {QStringLiteral("name"), s->name()},
                               {QStringLiteral("manufacturer"), s->manufacturer()},
                               {QStringLiteral("model"), s->model()},
                               {QStringLiteral("x"), g.x()},
                               {QStringLiteral("y"), g.y()},
                               {QStringLiteral("width"), g.width()},
                               {QStringLiteral("height"), g.height()},
                               {QStringLiteral("primary"), s == QGuiApplication::primaryScreen()},
                               {QStringLiteral("prompter"), looksLikePrompter(s->name(), s->manufacturer(), s->model())}});
    }
    return out;
}

int Teleprompter::prompterDisplay() const
{
    const auto screens = QGuiApplication::screens();
    for (int i = 0; i < screens.size(); ++i)
        if (looksLikePrompter(screens[i]->name(), screens[i]->manufacturer(), screens[i]->model())) return i;
    return -1;
}

bool Teleprompter::excludeFromCapture(QWindow* window) const
{
    if (window == nullptr) return false;
#ifdef _WIN32
    return SetWindowDisplayAffinity(reinterpret_cast<HWND>(window->winId()), WDA_EXCLUDEFROMCAPTURE) != FALSE;
#else
    return false;
#endif
}

} // namespace canawesome::app
