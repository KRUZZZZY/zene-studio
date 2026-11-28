/*
 * ControlChangeReport.cpp - what a structural clip edit changed (Q050-520; the rule is in
 *                           include/ControlChangeReport.h, the decision record in
 *                           docs/CLIP-CHANGE-REPORT.md).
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
 */

#include "ControlChangeReport.h"

#include <QJsonArray>
#include <QJsonDocument>

#include <algorithm>

#include "Clip.h"
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "Song.h"
#include "Track.h"

namespace lmms::control::changes
{

namespace
{

/*! The declared set: every command that creates, removes, moves, resizes or re-windows arrangement clips,
 *  directly or through the overlap and ripple rules, plus the three that unwind or replay such a change. */
const QSet<QString>& reportingSet()
{
	static const QSet<QString> ids{
		QStringLiteral("clip.add"), QStringLiteral("clip.move"), QStringLiteral("clip.resize"),
		QStringLiteral("clip.trim"), QStringLiteral("clip.split"), QStringLiteral("clip.split_at"),
		QStringLiteral("clip.delete"), QStringLiteral("clip.duplicate"), QStringLiteral("clip.import_file"),
		QStringLiteral("clip.join"), QStringLiteral("clip.repeat"), QStringLiteral("clip.consolidate"),
		QStringLiteral("clip.slip"), QStringLiteral("clip.time_scale"), QStringLiteral("clip.speed"),
		QStringLiteral("clip.remove_silence"), QStringLiteral("clip.crossfade"),
		QStringLiteral("range.clear"), QStringLiteral("range.crop"), QStringLiteral("range.delete"),
		QStringLiteral("range.duplicate"), QStringLiteral("range.insert_time"), QStringLiteral("range.paste"),
		QStringLiteral("range.split"), QStringLiteral("range.consolidate"), QStringLiteral("range.bounce"),
		QStringLiteral("arrangement.nudge"),
		QStringLiteral("control.undo"), QStringLiteral("control.redo"), QStringLiteral("control.history_jump"),
	};
	return ids;
}

QJsonArray sortedIds(QVector<int> ids)
{
	std::sort(ids.begin(), ids.end());
	QJsonArray out;
	for (const int id : ids) { out.append(clipId(id)); }
	return out;
}

QJsonArray sortedStrings(QStringList values)
{
	values.sort();
	return QJsonArray::fromStringList(values);
}

QJsonArray stateOf(const ClipFacts& facts)
{
	return QJsonArray{facts.track, facts.position, facts.length, facts.startOffset};
}

QJsonObject trackChanges(const Photo& before, const Photo& after)
{
	QStringList created;
	QStringList removed;
	for (const QString& id : after.tracks) { if (!before.tracks.contains(id)) { created.append(id); } }
	for (const QString& id : before.tracks) { if (!after.tracks.contains(id)) { removed.append(id); } }
	if (created.isEmpty() && removed.isEmpty()) { return QJsonObject(); }
	return QJsonObject{{QStringLiteral("created"), sortedStrings(created)},
		{QStringLiteral("removed"), sortedStrings(removed)}};
}

QJsonObject idArraySchema()
{
	return QJsonObject{{QStringLiteral("type"), QStringLiteral("array")},
		{QStringLiteral("items"), stringProperty()}};
}

//! The `changes` property as the result schemas declare it.
QJsonObject changesSchema()
{
	QJsonObject schema = objectSchema({
		{QStringLiteral("created"), idArraySchema()},
		{QStringLiteral("removed"), idArraySchema()},
		{QStringLiteral("modified"), idArraySchema()},
		{QStringLiteral("states"), objectProperty()},
		{QStringLiteral("tracks"), objectSchema({{QStringLiteral("created"), idArraySchema()},
			{QStringLiteral("removed"), idArraySchema()}})},
	}, {QStringLiteral("created"), QStringLiteral("removed"), QStringLiteral("modified"), QStringLiteral("states")});
	schema.insert(QStringLiteral("description"), QStringLiteral("Every arrangement clip this call created, removed or "
		"modified (position, length, start offset or track), each named once, side effects of the overlap and ripple "
		"rules included; states maps each created or modified clip to [track, position, length, start_offset]. "
		"docs/CLIP-CHANGE-REPORT.md"));
	return schema;
}

QJsonObject countsOf(const QJsonObject& changes)
{
	return QJsonObject{{QStringLiteral("created"), changes.value(QStringLiteral("created")).toArray().size()},
		{QStringLiteral("removed"), changes.value(QStringLiteral("removed")).toArray().size()},
		{QStringLiteral("modified"), changes.value(QStringLiteral("modified")).toArray().size()}};
}

QByteArray compact(const QJsonObject& object)
{
	return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

} // namespace

bool reportsChanges(const QString& commandId)
{
	return reportingSet().contains(commandId);
}

QStringList reportingCommands()
{
	QStringList out = reportingSet().values();
	out.sort();
	return out;
}

Photo photograph()
{
	Photo photo;
	if (Engine::getSong() == nullptr) { return photo; }
	photo.taken = true;
	for (const Track* track : Engine::getSong()->tracks()) { photo.tracks.insert(trackIdOf(track)); }
	for (const ClipRef& ref : enumerateClips())
	{
		ClipFacts facts;
		facts.track = trackIdOf(ref.track);
		facts.position = ref.clip->startPosition().getTicks();
		facts.length = ref.clip->length().getTicks();
		facts.startOffset = ref.clip->startTimeOffset().getTicks();
		photo.clips.insert(ref.id, facts);
	}
	return photo;
}

QJsonObject difference(const Photo& before, const Photo& after)
{
	QVector<int> created;
	QVector<int> removed;
	QVector<int> modified;
	QJsonObject states;
	for (auto it = after.clips.cbegin(); it != after.clips.cend(); ++it)
	{
		const auto was = before.clips.constFind(it.key());
		if (was == before.clips.cend()) { created.append(it.key()); }
		else if (*was != it.value()) { modified.append(it.key()); }
		else { continue; }
		states.insert(clipId(it.key()), stateOf(it.value()));
	}
	for (auto it = before.clips.cbegin(); it != before.clips.cend(); ++it)
	{
		if (!after.clips.contains(it.key())) { removed.append(it.key()); }
	}
	QJsonObject out{{QStringLiteral("created"), sortedIds(created)}, {QStringLiteral("removed"), sortedIds(removed)},
		{QStringLiteral("modified"), sortedIds(modified)}, {QStringLiteral("states"), states}};
	const QJsonObject tracks = trackChanges(before, after);
	if (!tracks.isEmpty()) { out.insert(QStringLiteral("tracks"), tracks); }
	return out;
}

void declareOn(ControlCommand* command)
{
	if (!reportsChanges(command->id)) { return; }
	// A command with no result schema is not checked at all; it gains an OPEN one (no additionalProperties
	// refusal) that declares this one field, so declaring it asserts nothing about the fields it already had.
	if (!command->resultSchema.contains(QStringLiteral("properties")))
	{
		command->resultSchema = QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
			{QStringLiteral("properties"), QJsonObject()}};
	}
	QJsonObject properties = command->resultSchema.value(QStringLiteral("properties")).toObject();
	properties.insert(QStringLiteral("changes"), changesSchema());
	command->resultSchema.insert(QStringLiteral("properties"), properties);
}

Recorder::Recorder(const QString& commandId, bool enclosedByMutating)
{
	// A call nested in a mutating command is part of THAT command's change, which its own recorder names.
	if (!enclosedByMutating && reportsChanges(commandId)) { m_before = photograph(); }
}

void Recorder::attach(ControlResult* result)
{
	if (!m_before.taken || !result->ok) { return; }
	// A preview changed nothing, and the photographs cannot say what it WOULD change: no field rather than an
	// empty one that reads as "nothing would change".
	if (result->result.value(QStringLiteral("dry_run")).toBool(false)) { return; }
	m_changes = difference(m_before, photograph());
	result->result.insert(QStringLiteral("changes"), m_changes);
}

QByteArray fitEvent(const QJsonObject& event, const QJsonObject& args, bool withArgs, const QJsonObject& changes,
	int maxBytes)
{
	QJsonObject full = event;
	if (!changes.isEmpty()) { full.insert(QStringLiteral("changes"), changes); }
	if (withArgs) { full.insert(QStringLiteral("args"), args); }
	QByteArray line = compact(full);
	if (line.size() <= maxBytes) { return line; }
	if (withArgs)
	{
		full.remove(QStringLiteral("args"));
		full.insert(QStringLiteral("args_omitted"), true);
		line = compact(full);
		if (line.size() <= maxBytes || changes.isEmpty()) { return line; }
	}
	QJsonObject idsOnly = changes;
	idsOnly.remove(QStringLiteral("states"));
	idsOnly.insert(QStringLiteral("states_omitted"), true);
	full.insert(QStringLiteral("changes"), idsOnly);
	line = compact(full);
	if (line.size() <= maxBytes) { return line; }
	full.insert(QStringLiteral("changes"), QJsonObject{{QStringLiteral("counts"), countsOf(changes)}});
	full.insert(QStringLiteral("changes_omitted"), true);
	return compact(full);
}

} // namespace lmms::control::changes
