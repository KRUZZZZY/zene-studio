/*
 * ControlChangeReport.h - what a structural clip edit changed, named in its reply and its
 *                         project_changed event (Q050-520, Rune engine item E4).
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

#ifndef LMMS_CONTROL_CHANGE_REPORT_H
#define LMMS_CONTROL_CHANGE_REPORT_H

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QSet>
#include <QString>

#include "LmmsTypes.h"
#include "lmms_export.h"

namespace lmms
{

struct ControlCommand;
struct ControlResult;

namespace control::changes
{

/*! THE RULE (docs/CLIP-CHANGE-REPORT.md). A command in the declared set (reportsChanges) answers, on
 *  success, an additive `changes` object
 *
 *      {"created": [clip ids], "removed": [clip ids], "modified": [clip ids],
 *       "states": {"<clip id>": [track id, position, length, start_offset]},   // created + modified
 *       "tracks": {"created": [track ids], "removed": [track ids]}}            // only when tracks changed
 *
 *  and its project_changed event carries the same object. It is NOT assembled by each handler: the
 *  registry photographs the arrangement's clips (id -> track, position, length, start offset) before
 *  the handler runs and again after it, and names the difference. So it is complete by construction
 *  - the overlap rule's trims, splits and deletions, ripple's shifts, a Track checkpoint's restore
 *  under control.undo - and every clip appears exactly once. A clip whose four facts are what they
 *  were is not named, even when the command was aimed at it. Control (UI) thread only; nothing here
 *  runs on, allocates on or locks the audio thread. */

//! The four facts of one clip that a front end draws it from.
struct ClipFacts
{
	QString track;
	tick_t position = 0;
	tick_t length = 0;
	tick_t startOffset = 0;
	bool operator==(const ClipFacts& other) const
	{
		return track == other.track && position == other.position && length == other.length
			&& startOffset == other.startOffset;
	}
	bool operator!=(const ClipFacts& other) const { return !(*this == other); }
};

//! The arrangement at one instant: every clip by its stable id, and every track id.
struct Photo
{
	QHash<int, ClipFacts> clips;
	QSet<QString> tracks;
	bool taken = false;
};

//! True for the commands whose replies and events carry `changes`.
LMMS_EXPORT bool reportsChanges(const QString& commandId);
//! The declared set, sorted (docs, tests).
LMMS_EXPORT QStringList reportingCommands();

LMMS_EXPORT Photo photograph();
//! The difference between two photographs, as the wire object above (empty lists included).
LMMS_EXPORT QJsonObject difference(const Photo& before, const Photo& after);

//! Declares `changes` in \a command's resultSchema when the command is in the set (registerCommand).
LMMS_EXPORT void declareOn(ControlCommand* command);

/*! The registry's one seam: constructed before a handler runs, it photographs when the command
 *  reports changes and is not part of an enclosing mutating command's change; attach() then adds
 *  the difference to a successful, non-preview reply. */
class LMMS_EXPORT Recorder
{
public:
	Recorder(const QString& commandId, bool enclosedByMutating);
	void attach(ControlResult* result);
	//! The object attach() added, empty when it added none: what the event carries.
	const QJsonObject& changes() const { return m_changes; }

private:
	Photo m_before;
	QJsonObject m_changes;
};

/*! The serialised project_changed line within \a maxBytes. The bound, applied in this order (each
 *  step only when the line is still too long): drop `args` (`args_omitted`, the rule before this);
 *  drop `changes.states` (`changes.states_omitted`); replace the id lists with their counts
 *  (`changes_omitted: true`, `changes.counts`). \a event holds everything but args and changes. */
LMMS_EXPORT QByteArray fitEvent(const QJsonObject& event, const QJsonObject& args, bool withArgs,
	const QJsonObject& changes, int maxBytes);

} // namespace control::changes

} // namespace lmms

#endif // LMMS_CONTROL_CHANGE_REPORT_H
