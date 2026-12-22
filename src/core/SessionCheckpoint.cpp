/*
 * SessionCheckpoint.cpp - Q050-044: one undo step that puts the whole session back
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

#include "SessionCheckpoint.h"

#include <functional>
#include <utility>

#include <QDomDocument>
#include <QDomElement>

#include "ControlReversibility.h"
#include "DocumentIndex.h"
#include "Engine.h"
#include "ProjectJournal.h"
#include "Song.h"

namespace lmms
{
namespace control
{

struct SessionJournal
{
	ProjectJournal::DetachedHistory history;
};

namespace
{

QString megabytes(qint64 bytes)
{
	return QString::number(static_cast<double>(bytes) / (1024.0 * 1024.0), 'f', 2);
}

//! Puts a checkpoint's session back as it was captured: its snapshot, and the container format it had.
//! A restore keeps the format of the session it replaces (Song::restoreUndoSnapshot), so the captured
//! format is set here - and only when the restore took, since a refused one leaves the session as it was.
bool restoreCheckpointSession(Song* song, const QByteArray& snapshot, const QString& file,
	const QStringList& skipped, bool containerV2)
{
	const bool restored = song->restoreUndoSnapshot(snapshot, file, skipped);
	if (restored) { song->setContainerV2Project(containerV2); }
	return restored;
}

//! The history the opened project was opened with, held between the step's undo (which takes it off
//! the stack) and its redo (which puts it back with the project). One holder per step, so a second
//! undo/redo cycle of the same step replaces what it holds rather than doubling it.
struct HeldHistory
{
	ProjectJournal::LoadedSteps steps;
};

//! The undo step restores the pre-action session; redo restores the captured post-action session.
//! \a fileStep, when given, is the file change the same step undoes and redoes with it.
void pushRestoreStep(SessionCheckpoint& checkpoint, bool discardLoadedSteps,
	const std::shared_ptr<const QByteArray>& after, const QString& fileAfter,
	const QStringList& skippedAfter, bool containerAfter, const SessionFileStep* fileStep = nullptr)
{
	const std::function<void()> fileUndo = fileStep != nullptr ? fileStep->undo : std::function<void()>();
	const std::function<void()> fileRedo = fileStep != nullptr ? fileStep->redo : std::function<void()>();
	const std::shared_ptr<const QByteArray> before = checkpoint.before;
	const QString fileBefore = checkpoint.fileBefore;
	const QStringList skippedBefore = checkpoint.skippedBefore;
	const bool containerBefore = checkpoint.containerV2Before;
	const std::shared_ptr<HeldHistory> held = std::make_shared<HeldHistory>();

	std::function<void()> undo = [before, fileBefore, skippedBefore, containerBefore, held, discardLoadedSteps, fileUndo]() {
		if (fileUndo) { fileUndo(); }
		Song* song = Engine::getSong();
		restoreCheckpointSession(song, *before, fileBefore, skippedBefore, containerBefore);
		// An opened project's history is that project's, not the displaced session's: it comes off the
		// stack here (one more undo would otherwise reach into the other project) and this step's redo
		// puts it back with the project it belongs to.
		if (discardLoadedSteps)
		{
			if (ProjectJournal* journal = Engine::projectJournal()) { held->steps = journal->detachLoadedSteps(); }
		}
	};
	std::function<void()> redo = [after, fileAfter, skippedAfter, containerAfter, held, fileRedo]() {
		const bool restored = restoreCheckpointSession(Engine::getSong(), *after, fileAfter, skippedAfter, containerAfter);
		if (fileRedo) { fileRedo(); }
		// The session is the opened project again, so its own history comes back with it - for nothing
		// when the load was refused (the session is not that project) or the project had no history.
		if (restored && !held->steps.steps.isEmpty())
		{
			if (ProjectJournal* journal = Engine::projectJournal()) { journal->reattachLoadedSteps(std::move(held->steps)); }
		}
	};
	addStructuralUndoStep(std::move(undo), std::move(redo), checkpoint.retainedBytes);
}

//! What a snapshot says about the project, independent of attribute order (QDom keeps attributes in a
//! hash, so two captures of the same project need not be byte-equal): the digest of every child of the
//! document root, without the root's own id counter, which a restore never rewinds. Empty when the
//! document cannot be read.
QString contentDigest(const QByteArray& compressed)
{
	QDomDocument document;
	if (!document.setContent(qUncompress(compressed))) { return QString(); }
	QString digest;
	for (QDomElement child = document.documentElement().firstChildElement(); !child.isNull();
		child = child.nextSiblingElement())
	{
		digest += child.tagName() + QLatin1Char(' ') + sectionDigest(child) + QLatin1Char('\n');
	}
	return digest;
}

//! A copy of the journal's history. The stacks are implicitly shared, so the copy is cheap, and the live
//! journal detaches from it on its next push: what the action does to the journal leaves the copy as it was.
std::shared_ptr<const SessionJournal> holdJournal(ProjectJournal* journal)
{
	auto held = std::make_shared<SessionJournal>();
	held->history = journal->detachHistory();
	ProjectJournal::DetachedHistory live = held->history;
	journal->reattachHistory(std::move(live));
	return held;
}

//! Puts the journal back as it was when \a checkpoint was taken: every step the action pushed is dropped,
//! and the redo steps it cleared and the older steps it evicted return. False when nothing was held.
bool restoreJournal(const SessionCheckpoint& checkpoint)
{
	ProjectJournal* journal = Engine::projectJournal();
	if (journal == nullptr || !checkpoint.journalBefore) { return false; }
	ProjectJournal::DetachedHistory history = checkpoint.journalBefore->history;
	journal->reattachHistory(std::move(history));
	return true;
}

//! Drops what the script pushed: the held history comes back, or, without one, the script's own steps go.
void dropScriptSteps(const SessionCheckpoint& checkpoint, ProjectJournal* journal, quint64 serialBefore)
{
	if (restoreJournal(checkpoint)) { return; }
	journal->discardTopSteps(journal->retainedStepsFrom(serialBefore + 1));
}

//! Puts the session and the journal back as they were when \a checkpoint was taken (a refused open: the
//! load cleared the journal, so the displaced session's history has to come back with the session).
void rollBack(const SessionCheckpoint& checkpoint, Song* song)
{
	restoreCheckpointSession(song, *checkpoint.before, checkpoint.fileBefore, checkpoint.skippedBefore,
		checkpoint.containerV2Before);
	restoreJournal(checkpoint);
}

SessionCheckpoint skipped(const QString& why)
{
	SessionCheckpoint checkpoint;
	checkpoint.note = why;
	return checkpoint;
}

bool retainedPairFits(SessionCheckpoint* checkpoint, const QString& action,
	const std::shared_ptr<const QByteArray>& after, QString* refusal)
{
	checkpoint->retainedBytes = checkpoint->bytes + after->size();
	if (checkpoint->retainedBytes <= checkpoint->limit) { return true; }
	checkpoint->state = SessionCheckpoint::State::TooLarge;
	checkpoint->note = QStringLiteral("%1 refused: the pre-action snapshot is %2 MiB and its redo state is %3 MiB; "
		"keeping both would use %4 MiB, over the %5 MiB undo budget. Nothing was changed. Save the project, "
		"or raise the budget with control.set_undo_depth {bytes} and run it again")
		.arg(action, megabytes(checkpoint->bytes), megabytes(after->size()),
			megabytes(checkpoint->retainedBytes), megabytes(checkpoint->limit));
	if (refusal != nullptr) { *refusal = checkpoint->note; }
	return false;
}

bool pushLoadedSessionForRedo(SessionCheckpoint* checkpoint, Song* song, QString* refusal,
	const SessionFileStep* fileStep = nullptr)
{
	QStringList skippedAfter;
	const auto after = song->captureUndoSnapshot(&skippedAfter);
	if (!after)
	{
		rollBack(*checkpoint, song);
		checkpoint->note = QStringLiteral("project.open refused: the loaded project could not be captured for redo, "
			"so the previous session was restored");
		if (refusal != nullptr) { *refusal = checkpoint->note; }
		return false;
	}
	checkpoint->containerV2After = song->isContainerV2Project();
	if (!retainedPairFits(checkpoint, QStringLiteral("project.open"), after, refusal))
	{
		rollBack(*checkpoint, song);
		return false;
	}
	pushRestoreStep(*checkpoint, true, after, song->projectFileName(), skippedAfter, checkpoint->containerV2After,
		fileStep);
	checkpoint->pushed = true;
	return true;
}

bool sessionDiffers(const QString& after, const SessionCheckpoint& checkpoint,
	const QString& fileAfter, const QStringList& skippedAfter)
{
	return after.isEmpty() || after != contentDigest(*checkpoint.before)
		|| fileAfter != checkpoint.fileBefore || skippedAfter != checkpoint.skippedBefore;
}

} // namespace

QJsonObject SessionCheckpoint::toJson() const
{
	QJsonObject out;
	out.insert(QStringLiteral("taken"), taken());
	out.insert(QStringLiteral("undoable"), pushed);
	out.insert(QStringLiteral("bytes"), static_cast<double>(bytes));
	out.insert(QStringLiteral("retained_bytes"), static_cast<double>(retainedBytes));
	out.insert(QStringLiteral("limit_bytes"), static_cast<double>(limit));
	out.insert(QStringLiteral("note"), note);
	return out;
}

SessionCheckpoint takeSessionCheckpoint(const QString& action, bool onlyWhenModified)
{
	Song* song = Engine::getSong();
	ProjectJournal* journal = Engine::projectJournal();
	if (song == nullptr || journal == nullptr || !journal->isJournalling())
	{
		return skipped(QStringLiteral("the engine's undo journal is not recording, so no step can be kept"));
	}
	if (onlyWhenModified && !song->isModified())
	{
		return skipped(QStringLiteral("the session has no unsaved changes, so the open loses "
			"nothing that was not already saved"));
	}
	SessionCheckpoint checkpoint;
	checkpoint.before = song->captureUndoSnapshot(&checkpoint.skippedBefore);
	if (!checkpoint.before)
	{
		return skipped(QStringLiteral("the session cannot be captured right now (a load is running)"));
	}
	checkpoint.fileBefore = song->projectFileName();
	checkpoint.containerV2Before = song->isContainerV2Project();
	checkpoint.bytes = checkpoint.before->size();
	checkpoint.limit = journal->maxUndoBytes();
	if (checkpoint.bytes > checkpoint.limit)
	{
		checkpoint.state = SessionCheckpoint::State::TooLarge;
		checkpoint.note = QStringLiteral("%1 refused: the session's undo checkpoint is %2 MiB "
			"(compressed) and the undo budget is %3 MiB, so the step that would undo this could not be "
			"kept. Nothing was changed. Save the project (project.save), or raise the budget with "
			"control.set_undo_depth {bytes} and run it again")
			.arg(action, megabytes(checkpoint.bytes), megabytes(checkpoint.limit));
		return checkpoint;
	}
	checkpoint.journalBefore = holdJournal(journal);
	checkpoint.state = SessionCheckpoint::State::Taken;
	return checkpoint;
}

bool loadProjectWithCheckpoint(const QString& path, const QStringList& skipSections,
	SessionCheckpoint* checkpoint, QString* refusal)
{
	SessionCheckpoint taken = takeSessionCheckpoint(QStringLiteral("project.open"), true);
	if (checkpoint != nullptr) { *checkpoint = taken; }
	if (taken.refused())
	{
		if (refusal != nullptr) { *refusal = taken.note; }
		return false;
	}

	Song* song = Engine::getSong();
	// The load's own answer (new-p12-258). A REFUSAL leaves the previous session loaded, so
	// there is nothing to keep for redo; a CANCELLED load does replace it with a new project,
	// so the displaced session is still kept - exactly what this did when it read the absence
	// of a refusal, now said in the load's terms.
	const Song::LoadResult loaded = song->loadProject(path, skipSections);
	const bool checkpointReady = !taken.taken() || loaded == Song::LoadResult::Refused
		|| pushLoadedSessionForRedo(&taken, song, refusal);
	if (checkpoint != nullptr) { *checkpoint = taken; }
	return checkpointReady;
}

bool reloadProjectWithFileStep(const QString& path, const SessionFileStep& step,
	SessionCheckpoint* checkpoint, QString* note)
{
	note->clear();
	SessionCheckpoint taken = takeSessionCheckpoint(QStringLiteral("revisions.restore"), false);
	if (checkpoint != nullptr) { *checkpoint = taken; }
	if (taken.refused())
	{
		*note = taken.note;
		return false;
	}
	if (!step.prepare(note)) { return false; }
	if (!taken.taken())
	{
		*note = taken.note;  // no step could be kept, so the session is not replaced
		return true;
	}
	Song* song = Engine::getSong();
	// Same reading as loadProjectWithCheckpoint(): only a REFUSAL is the load's refusal
	// (new-p12-258); a cancelled load still gets its redo step.
	const Song::LoadResult loaded = song->loadProject(path, QStringList());
	if (loaded == Song::LoadResult::Refused) { *note = song->loadRefusal(); }
	else { pushLoadedSessionForRedo(&taken, song, note, &step); }
	if (checkpoint != nullptr) { *checkpoint = taken; }
	return true;
}

void finishScriptCheckpoint(SessionCheckpoint* checkpoint, quint64 serialBefore, bool* changed,
	QString* refusal)
{
	*changed = false;
	ProjectJournal* journal = Engine::projectJournal();
	if (checkpoint == nullptr || !checkpoint->taken() || journal == nullptr) { return; }

	Song* song = Engine::getSong();
	QStringList skippedAfter;
	const auto now = song->captureUndoSnapshot(&skippedAfter);
	if (!now)
	{
		restoreCheckpointSession(song, *checkpoint->before, checkpoint->fileBefore, checkpoint->skippedBefore,
			checkpoint->containerV2Before);
		dropScriptSteps(*checkpoint, journal, serialBefore);
		const QString why = QStringLiteral("script.run refused: the script's project result could not be captured "
			"for redo, so the previous session was restored");
		if (refusal != nullptr) { *refusal = why; }
		checkpoint->note = why;
		return;
	}
	const QString after = contentDigest(*now);
	*changed = sessionDiffers(after, *checkpoint, song->projectFileName(), skippedAfter);
	if (!*changed) { return; }
	checkpoint->containerV2After = song->isContainerV2Project();
	if (!retainedPairFits(checkpoint, QStringLiteral("script.run"), now, refusal))
	{
		restoreCheckpointSession(song, *checkpoint->before, checkpoint->fileBefore, checkpoint->skippedBefore,
			checkpoint->containerV2Before);
		dropScriptSteps(*checkpoint, journal, serialBefore);
		*changed = false;
		return;
	}

	// The finer steps the script pushed are subsumed: this one restores the whole project. It goes onto the
	// history as it was before the script, so older steps the script's steps evicted are kept.
	dropScriptSteps(*checkpoint, journal, serialBefore);
	pushRestoreStep(*checkpoint, false, now, song->projectFileName(), skippedAfter, checkpoint->containerV2After);
	checkpoint->pushed = true;
}

} // namespace control
} // namespace lmms
