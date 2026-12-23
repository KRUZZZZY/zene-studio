/*
 * ControlCommandsRecording.cpp - the record.* group's JOURNALLING half: the
 *                                verbs that write, advance and retire a take's
 *                                crash-recovery side file (0.3.0).
 *
 * The engine half is include/RecordingJournal.h (the side file beside a take:
 * its format, its scanner and the BOUND it states) and TrackRecorder, whose
 * arm()/disarm() write and retire that journal around a real capture - so "a
 * recording that is in progress is journalled to disk" is a property of the
 * capture path, not of this group. What was missing is the AGENT SURFACE:
 * without commands a crashed capture could only be found by knowing the file
 * naming convention and reading the side file by hand, which is exactly the gap
 * AGENT-TOOLING.md section 1 makes a defect.
 *
 * `record.` is the family AGENT-TOOLING.md's boarded list already reserves for
 * the recording path (`record.punch_set`), and this group is the one that names
 * it. The recovery half of the group - what the next start does with a journal
 * an abnormal exit left behind - is ControlCommandsRecordingRecovery.cpp; the
 * two are one group and two translation units for the same reason the warp and
 * automation groups split (the file-length ratchet measures a file).
 *
 * WHAT IS PROVEN, and what is NOT, stated where the claim is:
 *  - a journal written for a take is found by the next start and the material
 *    it names is measured against the take's own bytes;
 *  - the reported recoverable count is `min(journal, file)`, so it can never
 *    promise audio that is not on disk;
 *  - control.undo takes a journal write back (the recorded inverse is the
 *    paired command, `applies: command`).
 * NOT in 0.3.0: nothing inserts the recovered take into the SESSION - see
 * record.recovery_restore's own description and docs/KNOWN-LIMITATIONS.md.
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
 * You should have received a copy of the GNU General Public License
 * along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 */

#include <cstdint>
#include <limits>

#include <QFileInfo>
#include <QJsonObject>
#include <QString>

#include "ControlEdit.h"
#include "ControlRecordingSupport.h"
#include "ControlRegistry.h"
#include "ControlReversibility.h"
#include "RecordingJournal.h"

namespace lmms
{

using namespace control;         // the shared vocabulary lives in ControlVocabulary.h
using namespace recordingjournal;

namespace
{

// ---------------------------------------------------------------------------
// record.journal_begin
// ---------------------------------------------------------------------------

/*! The recorded undo for a begin that wrote OVER a side file: the journal that was
 *  already there - the `restored` tombstone a recovery leaves - is put back as it
 *  was (its state, its journalled frame count and the take's own metadata), and a
 *  redo writes this capture's journal again.
 *
 *  A paired command cannot carry those contents: the only command that removes the
 *  journal a begin created, record.recovery_discard, would delete a side file that
 *  was there BEFORE the call and take the tombstone's contents with it. So the
 *  inverse is ONE recorded ACTION step over the same file - the mechanism
 *  record.recovery_place uses for it, one control.undo on the engine's own stack.
 *  A step that cannot write reports it, so control.undo refuses, typed, instead of
 *  answering `undone: true` over a journal it did not restore.
 */
QJsonObject journalBeginOverwriteTransaction(const QString& journalPath,
	const TakeJournal& previous, const TakeJournal& journal)
{
	addUndoStep(
		[journalPath, previous]() {
			if (!write(journalPath, previous))
			{
				recordActionRestoreFailure(QStringLiteral("the recording journal %1 could NOT be "
					"written back to the contents it had before record.journal_begin (state '%2'), "
					"so the side file is still the one that call wrote")
					.arg(journalPath, previous.state));
			}
		},
		[journalPath, journal]() {
			if (!write(journalPath, journal))
			{
				recordActionRestoreFailure(QStringLiteral("the recording journal %1 could NOT be "
					"written again for the capture record.journal_begin started").arg(journalPath));
			}
		});
	return transactionPayload(takeJson(previous),
		// The inverse is the recorded step above, so it is advertised as the one command that
		// replays it (cluster new-p14-46); the prose stays in the mechanism.
		QStringLiteral("control.undo"), QJsonObject(), true,
		QStringLiteral("action checkpoint (rewrite the recording journal's previous contents): the "
			"side file record.journal_begin wrote over was already "
			"there, so the recorded step rewrites that journal - its state, its journalled frame "
			"count and the take's own metadata - through the writer the command uses, and a redo "
			"writes this capture's journal again. The take's WAV is never moved, rewritten or "
			"deleted"));
}

ControlResult journalBegin(const QJsonObject& args)
{
	const QString take = takeArg(args);
	if (take.isEmpty())
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'take' is required: the absolute path of the capture's WAV file"));
	}
	if (!QFileInfo(take).isAbsolute())
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'take' must be an ABSOLUTE path: a relative one names a different "
				"file in the next process's working directory, which is the run this journal "
				"exists to be found by"));
	}
	const int sampleRate = static_cast<int>(args.value(QStringLiteral("sample_rate")).toDouble());
	if (sampleRate <= 0)
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'sample_rate' is required and must be positive (the journal's own "
				"lag bound is expressed against it)"));
	}

	// A side file that is already there is recovery state this call would
	// destroy: it is the only record of what a crashed capture had reached the
	// disk, recovery reports min(frames_on_disk, frames in the take's file), and
	// writing a fresh journal at framesOnDisk 0 over it drops the offer to zero.
	// So a side file is REFUSED, not replaced - whether it reads or not, because
	// a side file that cannot be read still names material a crash left behind
	// and overwriting it would look like a clean start. The one exception is a
	// side file that is NOT an interrupted capture: the `restored` tombstone
	// record.recovery_restore / record.recovery_place leave behind, whose own
	// recorded INVERSE is this command putting the offer back (the paired
	// command's undo path), so refusing it would break undo of a recovery. A
	// begin that takes that exception OWES the tombstone back: see
	// journalBeginOverwriteTransaction() below.
	const QString journalPath = journalPathFor(take);
	TakeJournal previous;
	const bool hadJournal = QFileInfo::exists(journalPath);
	if (hadJournal)
	{
		if (!read(journalPath, &previous))
		{
			return ControlResult::failure(ControlErrorKind::Refused,
				QStringLiteral("the recording journal %1 exists but cannot be read: it is "
					"truncated or damaged, and it is the only record of what a crashed capture "
					"reached. It is left untouched - inspect it, or remove it by hand, then "
					"begin again").arg(journalPath));
		}
		if (isRecoverable(previous))
		{
			return ControlResult::failure(ControlErrorKind::Refused,
				QStringLiteral("'%1' is already journalled for an interrupted capture (state "
					"'%2', %3 recoverable frames): beginning a new capture here would erase that "
					"offer, so the journal %4 is left as it is. Retire it first - "
					"record.journal_finish for a capture that had stopped cleanly, or "
					"record.recovery_discard to keep the take's WAV and drop the offer - then "
					"begin again").arg(take, previous.state)
					.arg(recoverableFrames(previous))
					.arg(journalPath));
		}
	}

	TakeJournal journal;
	journal.takePath = take;
	journal.state = QStringLiteral("in_progress");
	journal.sampleRate = sampleRate;
	journal.channels = args.value(QStringLiteral("channels")).toInt(1);
	journal.framesOnDisk = 0;
	journal.projectPath = args.value(QStringLiteral("project")).toString();
	journal.track = args.value(QStringLiteral("track")).toString();
	journal.startTicks = args.contains(QStringLiteral("start_ticks"))
		? static_cast<qint64>(args.value(QStringLiteral("start_ticks")).toDouble())
		: -1;
	if (!write(journalPath, journal))
	{
		return ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("could not write the recording journal %1").arg(journalPath));
	}

	QJsonObject result = takeJson(journal);
	QJsonObject transaction;
	if (hadJournal)
	{
		// The side file this call wrote over was not its own. Its contents are what
		// the undo has to put back, and the paired discard command cannot carry
		// them: it removes a journal that was there before the call.
		transaction = journalBeginOverwriteTransaction(journalPath, previous, journal);
	}
	else
	{
		QJsonObject before;
		before.insert(QStringLiteral("take"), take);
		// The journal this call wrote did not exist as a capture before it, so the
		// one honest inverse is the paired command that discards it: control.undo
		// removes the side file this call created.
		transaction = commandTransaction(before, QStringLiteral("record.recovery_discard"),
			QJsonObject{{QStringLiteral("take"), take}});
	}
	result.insert(QStringLiteral("__transaction"), transaction);
	return ControlResult::success(result);
}

// ---------------------------------------------------------------------------
// record.journal_update
// ---------------------------------------------------------------------------
//! An undo / redo step's journal write. The step callbacks are void, so a side
//! file that cannot be written is reported through recordActionRestoreFailure
//! and control.undo answers a typed Refused instead of "undone" - the same shape
//! record.recovery_restore records for the same side file.
void rewriteJournalOrReport(const QString& journalPath, const TakeJournal& journal)
{
	if (write(journalPath, journal)) { return; }
	recordActionRestoreFailure(QStringLiteral("record.journal_update: could not rewrite the recording "
		"journal %1").arg(journalPath));
}

ControlResult journalUpdate(const QJsonObject& args)
{
	TakeJournal journal;
	ControlResult error;
	if (!readJournal(args, &journal, &error)) { return error; }

	const double raw = args.value(QStringLiteral("frames_on_disk")).toDouble(-1.0);
	if (raw < 0.0)
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'frames_on_disk' is required and must not be negative"));
	}
	// Bounded before the cast (casting a double past uint64's range is undefined),
	// at the range the take's state reports the count in (frames_journalled is a qint64).
	if (raw >= static_cast<double>(std::numeric_limits<qint64>::max()))
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'frames_on_disk' %1 is past the largest frame count a journal "
				"records").arg(raw));
	}
	const std::uint64_t frames = static_cast<std::uint64_t>(raw);
	// Monotonic on purpose: the field says how much of the take had reached disk
	// when the journal was last written, so a smaller number would un-record
	// material a previous update already made recoverable.
	if (frames < journal.framesOnDisk)
	{
		return ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("'frames_on_disk' would move BACKWARDS (%1 < %2): the journal only "
				"ever records that MORE of the take reached disk")
				.arg(frames).arg(journal.framesOnDisk));
	}

	const QJsonObject before = takeJson(journal);
	// The journal EXACTLY as this call read it: what the undo step writes back.
	const TakeJournal previous = journal;
	journal.framesOnDisk = frames;
	const QString journalPath = journalPathFor(journal.takePath);
	if (!write(journalPath, journal))
	{
		return ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("could not rewrite the recording journal %1").arg(journalPath));
	}

	// ONE action step. The paired command this used to record - this same command with the previous,
	// SMALLER frames_on_disk - is refused by the monotonicity rule above, so the inverse of an update
	// that advances the count could not be replayed at all. The step rewrites the whole journal as it
	// was read (state, frame count, project, track, start position), the shape
	// record.recovery_restore records for the same side file. The forward rule is untouched: a plain
	// backwards update is still refused.
	addUndoStep(
		[previous, journalPath]() { rewriteJournalOrReport(journalPath, previous); },
		[updated = journal, journalPath]() { rewriteJournalOrReport(journalPath, updated); });

	QJsonObject result = takeJson(journal);
	result.insert(QStringLiteral("__transaction"),
		transactionPayload(before, QStringLiteral("control.undo"), QJsonObject(), true,
			QStringLiteral("action checkpoint: the recorded undo step rewrites the take's journal exactly as "
				"it was before the update - state, frame count, project, track and start position - and "
				"redo writes the advanced count again. The side file is not project state, so the "
				"project journal holds nothing for it, and the paired command cannot carry the inverse: "
				"record.journal_update refuses every count that moves BACKWARDS")));
	return ControlResult::success(result);
}

// ---------------------------------------------------------------------------
// record.journal_finish
// ---------------------------------------------------------------------------
ControlResult journalFinish(const QJsonObject& args)
{
	TakeJournal journal;
	ControlResult error;
	if (!readJournal(args, &journal, &error)) { return error; }

	const QJsonObject before = takeJson(journal);
	if (!remove(journalPathFor(journal.takePath)))
	{
		return ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("could not remove the recording journal %1")
				.arg(journalPathFor(journal.takePath)));
	}

	QJsonObject inverseArgs;
	inverseArgs.insert(QStringLiteral("take"), journal.takePath);
	inverseArgs.insert(QStringLiteral("sample_rate"), journal.sampleRate);
	inverseArgs.insert(QStringLiteral("channels"), journal.channels);

	QJsonObject result;
	result.insert(QStringLiteral("take"), journal.takePath);
	result.insert(QStringLiteral("journal"), journalPathFor(journal.takePath));
	result.insert(QStringLiteral("state"), QStringLiteral("finished"));
	result.insert(QStringLiteral("removed"), true);
	result.insert(QStringLiteral("frames_recoverable"), static_cast<qint64>(0));
	result.insert(QStringLiteral("__transaction"),
		commandTransaction(before, QStringLiteral("record.journal_begin"), inverseArgs));
	return ControlResult::success(result);
}

// ---------------------------------------------------------------------------
// registration
// ---------------------------------------------------------------------------
void registerJournalBegin(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("record.journal_begin");
	cmd.group = QStringLiteral("record");
	cmd.verb = QStringLiteral("journal_begin");
	cmd.description = QStringLiteral("Start a journalled capture: write the take journal "
		"(<take>.rec-journal) that makes a recording recoverable if this process dies before "
		"the capture stops cleanly. `take` must be absolute (a relative path names a different "
		"file in the next process). Write the journal, then arm the recorder against the same "
		"path, then keep it current with record.journal_update. REFUSED when a journal is "
		"already there and still protects an interrupted capture (or exists but cannot be "
		"read): starting over it would erase that recovery offer, so retire it first with "
		"record.journal_finish (a clean stop) or record.recovery_discard (keep the take's WAV, "
		"drop the offer). Reversible: with no journal there, the recorded inverse is the paired "
		"command record.recovery_discard, which control.undo dispatches to remove the journal "
		"this call created; when it wrote over a `restored` tombstone (the one side file it may "
		"replace, because this command is that undo's inverse), the recorded undo rewrites that "
		"journal's previous contents - its state, its journalled frame count and the take's own "
		"metadata - so control.undo puts the tombstone back instead of deleting a side file that "
		"was there before the call.");
	cmd.argsSchema = journalArgsSchema(true);
	cmd.resultSchema = recoveryResultSchema();
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) { return journalBegin(args); };
	registry.registerCommand(cmd);
}

void registerJournalUpdate(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("record.journal_update");
	cmd.group = QStringLiteral("record");
	cmd.verb = QStringLiteral("journal_update");
	cmd.description = QStringLiteral("Record how much of the take had reached disk at the "
		"last flush ('frames_on_disk'), which is the count the recovery offer reports as "
		"guaranteed. It must not move backwards: the journal only ever records that MORE of "
		"the take reached disk. The recorder's own disk-writer does this every tenth of a second of "
		"audio (recordingjournal::updateIntervalFrames), which is the whole of the lag bound. "
		"Reversible: the recorded undo step rewrites the journal exactly as it was before the update, so "
		"one control.undo puts the previous frame count back (the count itself only ever moves forward, "
		"so a plain backwards update is refused).");
	cmd.argsSchema = objectSchema({
		{QStringLiteral("take"), stringProperty()},
		{QStringLiteral("frames_on_disk"), integerProperty()},
	}, {QStringLiteral("take"), QStringLiteral("frames_on_disk")});
	cmd.resultSchema = recoveryResultSchema();
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) { return journalUpdate(args); };
	registry.registerCommand(cmd);
}

void registerJournalFinish(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("record.journal_finish");
	cmd.group = QStringLiteral("record");
	cmd.verb = QStringLiteral("journal_finish");
	cmd.description = QStringLiteral("End a journalled capture CLEANLY: remove the take "
		"journal so the next start does not offer this take as a crashed recording. This is "
		"what the recorder's own disarm() does - a clean stop leaves no journal, which is why "
		"'a journal is there' and 'the capture died' are the same fact. Reversible: the "
		"recorded inverse is record.journal_begin with the journal that was removed.");
	cmd.argsSchema = journalArgsSchema(true);
	cmd.resultSchema = objectSchema({
		{QStringLiteral("take"), stringProperty()},
		{QStringLiteral("journal"), stringProperty()},
		{QStringLiteral("state"), stringProperty()},
		{QStringLiteral("removed"), booleanProperty()},
		{QStringLiteral("frames_recoverable"), integerProperty()},
	});
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) { return journalFinish(args); };
	registry.registerCommand(cmd);
}

} // namespace

void registerRecordingCommands(ControlRegistry& registry)
{
	registerJournalBegin(registry);
	registerJournalUpdate(registry);
	registerJournalFinish(registry);
}

} // namespace lmms
