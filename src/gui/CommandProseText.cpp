/* CommandProseText.cpp - present command descriptions as prose
 * Copyright (c) 2026 Zene Studio contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "CommandProseText.h"
#include <QRegularExpression>
namespace lmms::gui
{
namespace
{
//! A code span as prose says it: the backticks are gone, and an identifier that is words joined by
//! underscores is said as words. A dotted id or a path is left whole (it names a thing, not two words).
QString codeSpanText(const QString& span)
{
	if (span.contains(QLatin1Char('.')) || span.contains(QLatin1Char('/'))) { return span; }
	return QString(span).replace(QLatin1Char('_'), QLatin1Char(' '));
}

//! @a text with every prose snake_case word said as words ("in_sync" -> "in sync"); a dotted id or a path
//! is not one, so "session.set_slot" and "docs/KNOWN-LIMITATIONS.md" keep their spelling.
QString spacedWords(const QString& text)
{
	static const QRegularExpression snake(QStringLiteral("(?<![\\w./])[a-z][a-z0-9]*(?:_[a-z0-9]+)+(?![\\w/])"));
	QList<QRegularExpressionMatch> found;
	QRegularExpressionMatchIterator it = snake.globalMatch(text);
	while (it.hasNext()) { found.append(it.next()); }
	QString out = text;
	for (int i = found.size() - 1; i >= 0; --i)
	{
		const QRegularExpressionMatch& match = found.at(i);
		out.replace(match.capturedStart(), match.capturedLength(),
			QString(match.captured()).replace(QLatin1Char('_'), QLatin1Char(' ')));
	}
	return out;
}

} // namespace

//! @a text as a musician reads it: Markdown code spans lose their backticks, and their identifiers and any
//! prose snake_case word are said as words. The registry keeps the original for commands_list and MCP.
QString proseText(const QString& text)
{
	QString out;
	int at = 0;
	while (at <= text.size())
	{
		const int open = text.indexOf(QLatin1Char('`'), at);
		if (open < 0) { out += spacedWords(text.mid(at)); break; }
		out += spacedWords(text.mid(at, open - at));
		const int close = text.indexOf(QLatin1Char('`'), open + 1);
		const int end = close < 0 ? text.size() : close;
		out += codeSpanText(text.mid(open + 1, end - open - 1));
		at = end + 1;
	}
	return out;
}

} // namespace lmms::gui
