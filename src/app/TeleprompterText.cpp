// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
#include "TeleprompterText.hpp"

#include <QRegularExpression>
#include <QStringList>

namespace canawesome::app {

QString scriptFromMarkdown(const QString& text)
{
    QString out;
    const QStringList lines = text.split(QLatin1Char('\n'));
    static const QRegularExpression heading(QStringLiteral("^\\s{0,3}#{1,6}\\s+"));
    static const QRegularExpression bullet(QStringLiteral("^\\s*([-*+]|\\d+[.)])\\s+"));
    static const QRegularExpression quote(QStringLiteral("^\\s*>\\s?"));
    static const QRegularExpression emphasis(QStringLiteral("(?<!\\w)(\\*\\*|__|\\*|_|`)(?=\\S)(.+?)(?<=\\S)\\1(?!\\w)"));
    static const QRegularExpression link(QStringLiteral("\\[([^\\]]+)\\]\\([^)]*\\)"));
    static const QRegularExpression rule(QStringLiteral("^\\s*([-*_])(\\s*\\1){2,}\\s*$"));
    for (QString line : lines) {
        if (line.endsWith(QLatin1Char('\r'))) line.chop(1);
        if (rule.match(line).hasMatch()) {
            out += QLatin1Char('\n');
            continue;
        }
        line.remove(heading);
        line.remove(quote);
        line.remove(bullet);
        line.replace(link, QStringLiteral("\\1"));
        // Twice, for emphasis inside emphasis.
        for (int i = 0; i < 2; ++i) line.replace(emphasis, QStringLiteral("\\2"));
        out += line + QLatin1Char('\n');
    }
    while (out.endsWith(QStringLiteral("\n\n"))) out.chop(1);
    return out.trimmed().isEmpty() ? QString() : out;
}

bool looksLikePrompter(const QString& name, const QString& manufacturer, const QString& model)
{
    const QString all = (name + QLatin1Char(' ') + manufacturer + QLatin1Char(' ') + model).toLower();
    return all.contains(QStringLiteral("prompter")) || all.contains(QStringLiteral("elgato"));
}

} // namespace canawesome::app
