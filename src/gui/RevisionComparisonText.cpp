/*
 * RevisionComparisonText.cpp - a revisions.compare reply as the lines a person reads
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#include "RevisionComparisonText.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QStringList>

namespace lmms::gui
{

namespace
{

constexpr int MaxTagsShown = 5;

QString tr(const char* text)
{
	return QCoreApplication::translate("RevisionComparisonText", text);
}

//! "+3", "-2" or "no change": a difference as a person reads it.
QString signedDelta(qint64 delta)
{
	if (delta == 0) { return tr("no change"); }
	return (delta > 0 ? QStringLiteral("+") : QString()) + QString::number(delta);
}

//! One side as "<id> (<source>, <UTC time>)"; the working file is "the project now".
QString sideName(const QJsonObject& side)
{
	const QString id = side.value(QStringLiteral("id")).toString();
	if (id == QLatin1String("live")) { return tr("the project now"); }
	QStringList parts{side.value(QStringLiteral("source")).toString()};
	const QString when = side.value(QStringLiteral("timestamp")).toString();
	if (!when.isEmpty()) { parts.append(when); }
	return QStringLiteral("%1 (%2)").arg(id, parts.join(QStringLiteral(", ")));
}

//! "tag 3 -> 4" for each of the first few differing tags, and how many more there are.
QString differingTagsText(const QJsonObject& comparison)
{
	QStringList shown;
	const QJsonArray tags = comparison.value(QStringLiteral("differing_tags")).toArray();
	for (const QJsonValue& value : tags)
	{
		if (shown.size() >= MaxTagsShown) { break; }
		const QJsonObject tag = value.toObject();
		shown.append(QStringLiteral("%1 %2 -> %3").arg(tag.value(QStringLiteral("tag")).toString())
			.arg(tag.value(QStringLiteral("a")).toInt()).arg(tag.value(QStringLiteral("b")).toInt()));
	}
	const int total = comparison.value(QStringLiteral("differing_tag_count")).toInt();
	if (total > shown.size()) { shown.append(tr("%1 more").arg(total - static_cast<int>(shown.size()))); }
	return shown.join(QStringLiteral(", "));
}

QString sizeLine(const QJsonObject& comparison)
{
	return tr("Size: %1 -> %2 bytes (%3)").arg(comparison.value(QStringLiteral("bytes_a")).toVariant().toLongLong())
		.arg(comparison.value(QStringLiteral("bytes_b")).toVariant().toLongLong())
		.arg(signedDelta(comparison.value(QStringLiteral("size_delta")).toVariant().toLongLong()));
}

//! The element totals live in the comparison's own per-side objects; the reply's "a" and "b" name the revisions.
QString elementsLine(const QJsonObject& comparison)
{
	return tr("Elements: %1 -> %2 (%3)")
		.arg(comparison.value(QStringLiteral("a")).toObject().value(QStringLiteral("elements")).toInt())
		.arg(comparison.value(QStringLiteral("b")).toObject().value(QStringLiteral("elements")).toInt())
		.arg(signedDelta(comparison.value(QStringLiteral("element_delta")).toInt()));
}

//! What differs, said so a person can act on it - the counts are structural and cannot see a setting.
QString tagsLine(const QJsonObject& comparison, bool identical)
{
	if (!comparison.value(QStringLiteral("differing_tags")).toArray().isEmpty())
	{
		return tr("Tags that differ: %1").arg(differingTagsText(comparison));
	}
	if (identical) { return tr("Tags that differ: none"); }
	return tr("Tags that differ: none - the difference is inside elements (a setting such as a mute or a "
		"value), which this structural comparison cannot show");
}

} // namespace

bool isRevisionComparison(const QJsonObject& reply)
{
	return reply.value(QStringLiteral("comparison")).isObject() && reply.value(QStringLiteral("a")).isObject()
		&& reply.value(QStringLiteral("b")).isObject();
}

QString revisionComparisonText(const QJsonObject& reply, int maxLines)
{
	const QJsonObject comparison = reply.value(QStringLiteral("comparison")).toObject();
	const bool identical = comparison.value(QStringLiteral("identical")).toBool();
	QStringList lines{
		tr("Compared: %1 with %2").arg(sideName(reply.value(QStringLiteral("a")).toObject()),
			sideName(reply.value(QStringLiteral("b")).toObject())),
		tr("Identical: %1").arg(identical ? tr("yes") : tr("no")),
		sizeLine(comparison),
	};
	if (comparison.value(QStringLiteral("readable")).toBool())
	{
		lines.append(elementsLine(comparison));
		lines.append(tagsLine(comparison, identical));
	}
	else
	{
		lines.append(tr("Contents: not readable as project documents, so only the sizes are compared"));
	}
	while (lines.size() > maxLines) { lines.removeLast(); }
	return lines.join(QLatin1Char('\n'));
}

} // namespace lmms::gui
