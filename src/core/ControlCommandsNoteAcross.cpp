/*
 * ControlCommandsNoteAcross.cpp - note.across: one note edit over several clips, one undo step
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

/*! ED-078 (0.5.0 L07): edit several clips at once. note.across runs ONE clip-scoped note command -
 *  transpose, velocity, humanise, time scale, ratchet, find and change, quantise, groove, restore
 *  timing, snap to scale - on every clip it names, with the same arguments. The handlers run inside
 *  this one, so the registry merges every clip's checkpoint into ONE undo step. Every clip and the
 *  arguments for each are checked before anything is written; a clip the command finds nothing to do
 *  in (no notes in scope) is reported, not fatal. A clip the command REFUSES for its own reasons (a time
 *  scale past the longest song) fails the whole batch: every clip and the undo history go back as they were. */

#include <QJsonArray>
#include <QSet>
#include <QTextStream>

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

#include "AutomationClip.h"
#include "ClipLinks.h"
#include "ControlEdit.h"
#include "DataFile.h"
#include "Engine.h"
#include "ProjectJournal.h"
#include "ControlRegistry.h"
#include "ControlRegistryGroups.h"
#include "ControlVocabulary.h"
#include "MidiClip.h"
#include "Note.h"
#include "Song.h"
#include "Track.h"

namespace lmms
{

using namespace control;

namespace
{

constexpr int MaxClips = 64;

const QStringList& acrossCommands()
{
	static const QStringList ids{QStringLiteral("note.transpose"), QStringLiteral("note.velocity_scale"),
		QStringLiteral("note.velocity_offset"), QStringLiteral("note.randomize"), QStringLiteral("note.scale"),
		QStringLiteral("note.ratchet"), QStringLiteral("note.transform_where"), QStringLiteral("note.restore_timing"),
		QStringLiteral("groove.quantize"), QStringLiteral("groove.apply"), QStringLiteral("scale.snap_notes")};
	return ids;
}

//! Every clip resolved and the command's arguments for it checked; false (with @a error) at the first that fails.
bool prepare(const ControlCommand& command, const QJsonArray& clips, const QJsonObject& args, QVector<QJsonObject>* calls,
	ControlResult* error)
{
	// Duplicates drop before the limit counts, so it bounds the clips EDITED, not the names given.
	QJsonArray unique;
	QSet<QString> seen;
	for (const QJsonValue& value : clips)
	{
		if (seen.contains(value.toString())) { continue; }  // a clip named twice is edited once
		seen.insert(value.toString());
		unique.append(value);
	}
	if (unique.isEmpty() || unique.size() > MaxClips)
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("'clips' names 1..%1 MIDI clips").arg(MaxClips));
		return false;
	}
	for (const QJsonValue& value : unique)
	{
		ClipRef ref;
		if (resolveMidiClip(value.toString(), &ref, error) == nullptr) { return false; }
		QJsonObject call = args;
		call.insert(QStringLiteral("clip"), value.toString());
		const QString invalid = ControlRegistry::validateArgs(command.argsSchema, call);
		if (!invalid.isEmpty())
		{
			*error = ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("%1: %2").arg(command.id, invalid));
			return false;
		}
		calls->append(call);
	}
	return true;
}

//! 'clips', plus every MIDI clip of each track in 'tracks' (edit a whole track, or several, at once).
bool clipsNamed(const QJsonObject& args, QJsonArray* clips, ControlResult* error)
{
	*clips = args.value(QStringLiteral("clips")).toArray();
	for (const QJsonValue& value : args.value(QStringLiteral("tracks")).toArray())
	{
		Track* track = resolveTrack(value.toString(), error);
		if (track == nullptr) { return false; }
		for (Clip* clip : track->getClips())
		{
			if (dynamic_cast<MidiClip*>(clip) != nullptr) { clips->append(clipIdOf(clip)); }
		}
	}
	return true;
}

//! One clip as it was: its saved state, its serialised text (to tell later whether anything changed it) and which
//! notes were selected (a restore recreates the notes, and a note's selection is not part of its saved state).
struct ClipBackup
{
	MidiClip* clip = nullptr;
	std::shared_ptr<DataFile> state;
	QString text;
	std::vector<int> selected;
};

QString textOf(DataFile& state)
{
	QString text;
	QTextStream stream(&text);
	state.content().firstChildElement().save(stream, 0);
	return text;
}

ClipBackup backupOf(MidiClip* clip)
{
	ClipBackup backup;
	backup.clip = clip;
	backup.state = std::make_shared<DataFile>(DataFile::Type::JournalData);
	clip->saveState(*backup.state, backup.state->content());
	backup.text = textOf(*backup.state);
	int index = 0;
	for (const Note* note : clip->notes())
	{
		if (note->selected()) { backup.selected.push_back(index); }
		++index;
	}
	return backup;
}

//! The clips a batch can change: the named ones and every member of their link groups, because a handler that
//! edits a linked clip mirrors the edit to the others (ClipLinks::mirrorContent).
std::vector<MidiClip*> reachableClips(const QVector<QJsonObject>& calls)
{
	std::vector<MidiClip*> clips;
	const auto add = [&clips](MidiClip* clip) {
		if (clip != nullptr && std::find(clips.begin(), clips.end(), clip) == clips.end()) { clips.push_back(clip); }
	};
	for (const QJsonObject& call : calls)
	{
		ClipRef ref;
		ControlResult unused;
		MidiClip* clip = resolveMidiClip(call.value(QStringLiteral("clip")).toString(), &ref, &unused);
		add(clip);
		if (clip == nullptr) { continue; }
		for (Clip* member : ClipLinks::groupOf(clip)) { add(dynamic_cast<MidiClip*>(member)); }
	}
	return clips;
}

//! Puts @a backup's clip back when something changed it, with the same notes selected.
//! Returns whether the state it restored carried automation (the caller fixes the ids up once).
bool restoreClip(const ClipBackup& backup)
{
	DataFile now(DataFile::Type::JournalData);
	backup.clip->saveState(now, now.content());
	if (textOf(now) == backup.text) { return false; }  // untouched: its notes and their selection stay as they are
	backup.clip->restoreState(backup.state->content().firstChildElement());
	const auto& notes = backup.clip->notes();
	for (const int index : backup.selected)
	{
		if (index >= 0 && index < static_cast<int>(notes.size())) { notes[index]->setSelected(true); }
	}
	return !backup.state->content().elementsByTagName(QStringLiteral("automationclip")).isEmpty();
}

//! What the batch can put back: every clip it can reach, the undo/redo history and the project's modified flag as
//! they were before the first handler ran. A handler that refuses a clip (note.scale past the longest song) after
//! earlier clips took their edit would otherwise leave a half-applied batch behind a reply that says it worked.
class BatchBackup
{
public:
	BatchBackup(const QVector<QJsonObject>& calls)
	{
		for (MidiClip* clip : reachableClips(calls)) { m_clips.push_back(backupOf(clip)); }
		if (const Song* song = Engine::getSong()) { m_modified = song->isModified(); }
		if (ProjectJournal* journal = Engine::projectJournal())
		{
			// The stacks are implicitly shared, so holding a copy is cheap.
			m_history = journal->detachHistory();
			ProjectJournal::DetachedHistory live = m_history;
			journal->reattachHistory(std::move(live));
			m_hasHistory = true;
		}
	}

	//! Every clip a handler changed as it was, the journal as it was (the steps the handlers pushed and the redo
	//! steps they cleared), and the modified flag as it was.
	void restore()
	{
		ProjectJournal* journal = Engine::projectJournal();
		const bool journalling = journal != nullptr && journal->isJournalling();
		if (journal != nullptr) { journal->setJournalling(false); }  // a restore must not push a step of its own
		bool automation = false;
		for (const ClipBackup& backup : m_clips) { automation = restoreClip(backup) || automation; }
		if (automation) { AutomationClip::resolveAllIDs(); }  // the fix-up ProjectJournal runs after a restore that carried one
		if (journal != nullptr)
		{
			journal->setJournalling(journalling);
			if (m_hasHistory) { journal->reattachHistory(std::move(m_history)); }
		}
		Song* song = Engine::getSong();
		if (song != nullptr && !m_modified) { song->noteProjectSaved(song->projectFileName()); }  // clears the flag, keeps the file name
	}

private:
	std::vector<ClipBackup> m_clips;
	ProjectJournal::DetachedHistory m_history;
	bool m_hasHistory = false;
	bool m_modified = false;
};

//! A clip the command finds nothing to do in - no notes, none selected, none long enough - answers NotFound or
//! Refused ("has no notes: there is nothing to transform") and is reported, not fatal. Every other failure is a
//! refusal of the arguments for THIS clip (note.scale past the longest song: InvalidArgs) or of the song (Busy),
//! and fails the batch.
bool refusesBatch(const ControlResult& done)
{
	return !done.ok && done.errorKind != ControlErrorKind::NotFound && done.errorKind != ControlErrorKind::Refused;
}

//! The handler once per clip. A refusal fails the batch (every clip and the undo history put back); a clip with
//! nothing to do is a row in @a results, and an edit that left an undo checkpoint counts in @a edited.
ControlResult runCalls(const ControlCommand& command, const QVector<QJsonObject>& calls, QJsonArray* results, int* edited)
{
	BatchBackup backup(calls);
	for (const QJsonObject& call : calls)
	{
		const ControlResult done = command.handler(call);
		if (refusesBatch(done))
		{
			backup.restore();
			return ControlResult::failure(done.errorKind, QStringLiteral("%1 refused clip %2 (%3); no clip was changed")
				.arg(command.id, call.value(QStringLiteral("clip")).toString(), done.errorMessage));
		}
		QJsonObject row{{QStringLiteral("clip"), call.value(QStringLiteral("clip"))}, {QStringLiteral("ok"), done.ok}};
		// A handler that succeeded WITHOUT changing anything left no journal checkpoint and
		// described no transaction (note.restore_timing over notes that keep no original timing
		// answers 'restored: 0'). Counting it as an edit would report clips as edited and return a
		// control.undo transaction that no undo step backs - replaying it would undo something else.
		if (done.ok && done.result.contains(QStringLiteral("__transaction"))) { ++*edited; }
		else if (!done.ok) { row.insert(QStringLiteral("error"), done.errorMessage); }
		results->append(row);
	}
	return ControlResult::success({});
}

ControlResult across(const QJsonObject& args)
{
	const QString id = args.value(QStringLiteral("command")).toString();
	const ControlCommand* command = ControlRegistry::instance()->command(id);
	if (command == nullptr || !acrossCommands().contains(id))
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'command' is one of %1").arg(acrossCommands().join(QStringLiteral(", "))));
	}
	ControlResult error;
	QJsonArray clips;
	if (!clipsNamed(args, &clips, &error)) { return error; }
	QVector<QJsonObject> calls;
	if (!prepare(*command, clips, args.value(QStringLiteral("args")).toObject(), &calls, &error)) { return error; }
	QJsonArray results;
	int edited = 0;
	const ControlResult refused = runCalls(*command, calls, &results, &edited);
	if (!refused.ok) { return refused; }
	if (edited == 0) { return ControlResult::failure(ControlErrorKind::NotFound, QStringLiteral("%1 changed none of the clips").arg(id)); }
	QJsonObject result{{QStringLiteral("command"), id}, {QStringLiteral("edited"), edited}, {QStringLiteral("clips"), results}};
	result.insert(QStringLiteral("__transaction"), transactionPayload({{QStringLiteral("clips"), args.value(QStringLiteral("clips"))}},
		QStringLiteral("control.undo"), {}, true, QStringLiteral("each clip's MidiClip checkpoint, merged into one step")));
	return ControlResult::success(result);
}

} // namespace

void registerNoteAcrossCommand(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.group = QStringLiteral("note");
	cmd.verb = QStringLiteral("across");
	cmd.id = QStringLiteral("note.across");
	cmd.description = QStringLiteral("Edit several clips at once: run one clip-scoped note command ('command': note.transpose, "
		"note.velocity_scale, note.velocity_offset, note.randomize, note.scale, note.ratchet, note.transform_where, "
		"note.restore_timing, groove.quantize, groove.apply or scale.snap_notes) with the same 'args' on every clip in "
		"'clips' and every MIDI clip of the tracks in 'tracks' (1..64 clips in all; 'clip' is filled in for each). Every clip and its arguments are checked before "
		"anything is written; 'clips' in the reply says which ones changed. ONE undo step for all of them.");
	cmd.argsSchema = objectSchema({{QStringLiteral("clips"), arrayProperty()}, {QStringLiteral("tracks"), arrayProperty()},
		{QStringLiteral("command"), stringProperty()}, {QStringLiteral("args"), objectProperty()}}, {QStringLiteral("command")});
	cmd.resultSchema = objectProperty();
	cmd.mutating = true;
	cmd.handler = across;
	registry.registerCommand(cmd);
}

} // namespace lmms
