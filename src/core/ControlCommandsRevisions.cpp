/*
 * ControlCommandsRevisions.cpp - the `revisions.*` command group (SPEC A11-A16):
 *                                the in-app revision timeline over the artefacts
 *                                this engine already writes (feature-list row 76).
 *
 * THE ITEM THIS CLOSES. OWNER-31 item 30 (feature-list row 76) is the revision
 * timeline: list the revisions a project has, with their source and timestamp,
 * compare one against another, and restore one. The artefacts are already on
 * disk and are written by three different subsystems for their own reasons - the
 * keep-3 rotation `project.save` performs, the `<file>.bak` DataFile::writeFile
 * makes on every interface save, the `recover.mmp` (+ `.info` sidecar) autosave,
 * and the project's own git history where it lives in a repository. This group is
 * the missing SURFACE over them; include/RevisionTimeline.h holds the engine half
 * and states what the timeline deliberately is not (it is not `mmpz-git diff`).
 *
 * A16, honestly, because this is the part that is easy to overclaim:
 *   revisions.list     not_mutating  - it reads files, their metadata and git
 *                                      history and writes nothing
 *   revisions.compare  not_mutating  - it reads two documents and counts their
 *                                      elements
 *   revisions.restore  true_inverse  - an action checkpoint: the live file is
 *                                      rotated into the keep-3 set before the
 *                                      staged bytes replace it, so the recorded
 *                                      undo step restores revision 0 - and where
 *                                      there was no live file the recorded step
 *                                      REMOVES the file the restore created, while
 *                                      that file still holds the bytes it wrote.
 *                                      A live file over the policy's 8 MiB cap
 *                                      cannot be rotated, and then the restore is
 *                                      REFUSED, typed, before anything is written
 *                                      (the named fallback: the file on disk is
 *                                      the one a user already has, and the
 *                                      revision is still listed and readable).
 *
 * By default the session in memory is NOT reloaded by a restore - the file on disk
 * is what is restored, exactly as project.restore_revision states for its own
 * restore - so `project.open` is how a caller works on the restored bytes. With
 * `reload` (what the Revisions list's Restore button asks for) the open session IS
 * reloaded from the restored file, and the one undo step puts back the file AND
 * the displaced session.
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
 * You should have received a copy of the GNU General Public License along
 * with this program (see COPYING); if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include <memory>

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>

#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "ControlReversibility.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "ProjectRevisions.h"
#include "RevisionTimeline.h"
#include "SessionCheckpoint.h"
#include "Song.h"

namespace lmms
{

using namespace control; // the shared vocabulary lives in ControlVocabulary.h

namespace
{

//! The project a call is about: the `project` argument, else the session's own
//! file. Empty means there is nothing to list, which is a typed refusal rather
//! than an empty timeline nobody can tell from "no revisions".
QString targetProject(const QJsonObject& args, QString* error)
{
	QString target = args.value(QStringLiteral("project")).toString();
	if (target.isEmpty()) { target = Engine::getSong()->projectFileName(); }
	if (target.isEmpty())
	{
		*error = QStringLiteral("no 'project' given and the session has no project file yet");
	}
	return target;
}

//! The autosave file this build looks at: ConfigManager's own recovery file,
//! read here rather than assumed, so a test can point the timeline elsewhere
//! (ZENE_RECOVERY_FILE overrides it - without that a test inherits the real
//! session's recover.mmp.bak and its 'gone' ids resolve: RevisionTimelineTest).
QString autosaveFile()
{
	const QString overridden = qEnvironmentVariable("ZENE_RECOVERY_FILE");
	if (!overridden.isEmpty()) { return overridden; }
	return ConfigManager::inst()->recoveryFile();
}

QString sha256OfFile(const QString& path)
{
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly)) { return QString(); }
	QCryptographicHash hash(QCryptographicHash::Algorithm::Sha256);
	if (!hash.addData(&file)) { return QString(); }
	return QString::fromLatin1(hash.result().toHex());
}

//! The keep-3 revision whose bytes hash to \a sha256, or -1 when the retained
//! set holds no such revision.
int revisionHoldingBytes(const QString& projectPath, const QString& sha256)
{
	if (sha256.isEmpty()) { return -1; }
	for (const QJsonValue& value
		: control::projectRevisionState(projectPath).value(QStringLiteral("revisions")).toArray())
	{
		const QJsonObject entry = value.toObject();
		if (entry.value(QStringLiteral("sha256")).toString() == sha256)
		{
			return entry.value(QStringLiteral("revision")).toInt();
		}
	}
	return -1;
}

//! Whether \a id names a position in the keep-3 set ('rev0'..'rev2') rather than
//! a STABLE artefact ('backup', 'autosave', 'git:<sha>'). Only a position moves
//! when the set rotates; the others name a file, so re-resolving the same id
//! after a rotation still finds the same bytes.
bool isRotationId(const QString& id)
{
	if (!id.startsWith(QStringLiteral("rev"))) { return false; }
	const QString number = id.mid(3);
	return !number.isEmpty()
		&& number.size() == 1
		&& number.at(0) >= QLatin1Char('0') && number.at(0) <= QLatin1Char('2');
}

//! Whether \a target still holds the bytes the restore wrote: a regular file
//! whose sha256 is \a restoredSha. A symlink is never that file - QFileInfo
//! would follow it - so the link itself is checked first.
bool holdsRestoredBytes(const QString& target, const QString& restoredSha)
{
	const QFileInfo info(target);
	return !info.isSymLink() && info.isFile() && !restoredSha.isEmpty()
		&& sha256OfFile(target) == restoredSha;
}

//! The undo of a restore that CREATED the file: remove it, but only while it
//! still holds the bytes the restore wrote. Anything else at the path was written
//! after the restore, and undo must not delete a newer file (BUG 9).
void undoCreatedFileStep(const QString& target, const QString& restoredSha)
{
	// Nothing at the path: there is nothing for this undo to remove.
	const QFileInfo before(target);
	if (!before.exists() && !before.isSymLink()) { return; }
	if (!holdsRestoredBytes(target, restoredSha))
	{
		control::recordActionRestoreFailure(
			QStringLiteral("the project file %1, created by revisions.restore, was changed after the "
				"restore - it no longer holds the bytes the restore wrote - so undo left it in place "
				"rather than remove a file it did not create").arg(target));
		return;
	}
	const bool removed = QFile::remove(target);
	const QFileInfo remaining(target);
	if (!removed && (remaining.exists() || remaining.isSymLink()))
	{
		control::recordActionRestoreFailure(
			QStringLiteral("the project file %1, created by revisions.restore, could NOT be "
				"removed during undo - the path still exists").arg(target));
	}
}

//! The recorded UNDO half of revisions.restore: put revision 0 - the file the
//! restore rotated in - back over the live file, or, when the restore CREATED
//! the file, remove it, because a file that never existed cannot be restored.
void undoRestoreStep(const QString& target, bool liveExisted, const QString& restoredSha)
{
	if (liveExisted)
	{
		QString reason;
		if (control::restoreProjectRevision(target, 0, &reason)) { return; }
		control::recordActionRestoreFailure(
			QStringLiteral("the project file %1 was NOT put back from the revision this "
				"restore rotated in (revision 0) - %2. The live file still holds what it "
				"held when the undo ran; revisions.list reports the retained set and "
				"restores what it still holds").arg(target, reason));
		return;
	}
	undoCreatedFileStep(target, restoredSha);
}

//! The recorded REDO half: re-restore the revision the call chose, from that
//! revision's own artefact (a redo replays the step, so a vanished artefact
//! fails exactly as the undo's does). Reported the same way, through the same
//! channel.
void redoRestoreStep(const QString& target, const QString& recoveryFile,
	const QString& id, const QString& restoredSha)
{
	QString reason;
	if (isRotationId(id))
	{
		// -1: the undo's own rotation left the set in a shape where these
		// bytes are no longer retained. Restoring some other revision
		// instead would be a wrong-bytes overwrite, so the redo leaves the
		// file as the undo left it.
		const int current = revisionHoldingBytes(target, restoredSha);
		if (current < 0)
		{
			control::recordActionRestoreFailure(
				QStringLiteral("the project file %1 was NOT re-restored: the bytes this "
					"restore brought in (sha256 %2) are no longer retained in the "
					"keep-3 set, so redo leaves the live file exactly as the undo left "
					"it. revisions.list reports the retained set").arg(target, restoredSha));
			return;
		}
		if (control::restoreProjectRevision(target, current, &reason)) { return; }
		control::recordActionRestoreFailure(
			QStringLiteral("the project file %1 was NOT re-restored from revision %2 - %3. "
				"The live file still holds what it held when the redo ran; revisions.list "
				"reports the retained set and restores what it still holds")
				.arg(target).arg(current).arg(reason));
		return;
	}
	if (control::restoreTimelineRevision(target, recoveryFile, id, &reason)) { return; }
	control::recordActionRestoreFailure(
		QStringLiteral("the project file %1 was NOT re-restored from revision '%2' - %3. "
			"The live file still holds what it held when the redo ran; revisions.list "
			"reports the retained set and restores what it still holds")
			.arg(target, id, reason));
}

//! Record the ONE action step a successful restore carries: the undo restores
//! revision 0 (the file this call rotated in) - or, when the restore CREATED the
//! file, removes it, because a file that never existed cannot be restored. The
//! redo re-resolves \a restoredSha, not \a id, when \a id was a rotation position.
void recordRestoreUndoStep(const QString& target, const QString& recoveryFile,
	const QString& id, bool liveExisted, const QString& restoredSha)
{
	control::addUndoStep(
		[target, liveExisted, restoredSha]() { undoRestoreStep(target, liveExisted, restoredSha); },
		[target, recoveryFile, id, restoredSha]() { redoRestoreStep(target, recoveryFile, id, restoredSha); });
}

// ---------------------------------------------------------------------------
// revisions.list
// ---------------------------------------------------------------------------

void registerRevisionsList(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("revisions.list");
	cmd.group = QStringLiteral("revisions");
	cmd.verb = QStringLiteral("list");
	cmd.description = QStringLiteral("The project's revision timeline: every revision this machine "
		"still holds, newest first, each with the SOURCE it came from ('rotation' - the keep-3 "
		"revision set project.save rotates, '<file>.rev0..rev2'; 'backup' - the '<file>.bak' a save "
		"from the interface writes; 'autosave' - the periodic recover.mmp and the recover.mmp.bak "
		"it replaced; 'git' - the commits that touched the file where the project lives in a git "
		"repository), its timestamp (UTC; an autosave reports its sidecar's recorded savedUTC), its "
		"size and its sha256. Read-only: nothing is written and no new store is created. The `id` "
		"each entry carries is what revisions.compare and revisions.restore take. The `git` half is "
		"bounded and optional: 'include_git' false, no git on the machine, or no repository, and the "
		"`git` object says which - without failing the list. With 'include_current' true the project "
		"file as it is on disk now is listed too, as the entry 'live' (source 'project'): the entry "
		"the older revisions are compared against, which revisions.restore refuses.");
	cmd.argsSchema = objectSchema({
		{QStringLiteral("project"), stringProperty()},
		{QStringLiteral("include_git"), booleanProperty()},
		{QStringLiteral("include_current"), booleanProperty()},
	});
	cmd.resultSchema = objectSchema({
		{QStringLiteral("file"), stringProperty()},
		{QStringLiteral("count"), integerProperty()},
		{QStringLiteral("sources"), objectProperty()},
		{QStringLiteral("revisions"), arrayProperty()},
		{QStringLiteral("git"), objectProperty()},
	});
	cmd.mutating = false;
	cmd.handler = [](const QJsonObject& args) {
		QString error;
		const QString target = targetProject(args, &error);
		if (target.isEmpty())
		{
			return ControlResult::failure(ControlErrorKind::InvalidArgs, error);
		}
		const bool includeGit = args.contains(QStringLiteral("include_git"))
			? args.value(QStringLiteral("include_git")).toBool()
			: true;
		return ControlResult::success(revisionTimelineState(target, autosaveFile(), includeGit,
			args.value(QStringLiteral("include_current")).toBool(false)));
	};
	registry.registerCommand(cmd);
}

//! How a failed `readRevisionBytes` is typed (cluster new-p18-3, round 2): an
//! artefact that is simply not there (unresolvable id, absent file, unreadable
//! git commit) is NotFound; an artefact that IS there but could not be read or
//! restored from (over the cap, not a regular file, open/read failure) is
//! Refused. \a artefactPresent comes from `readRevisionBytes` itself.
ControlErrorKind revisionReadFailureKind(bool artefactPresent)
{
	return artefactPresent ? ControlErrorKind::Refused : ControlErrorKind::NotFound;
}

// ---------------------------------------------------------------------------
// revisions.compare
// ---------------------------------------------------------------------------

void registerRevisionsCompare(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("revisions.compare");
	cmd.group = QStringLiteral("revisions");
	cmd.verb = QStringLiteral("compare");
	cmd.description = QStringLiteral("Compare two revisions of a project, or one revision "
		"against the file as it is on disk now (the id 'live', which only this command accepts - "
		"revisions.list reports the working file only when asked, with include_current). The result reports each "
		"side's id, source, timestamp, size and sha256, whether the two are byte-identical, and a "
		"STRUCTURAL comparison of the two documents: how many elements of each tag each side holds, "
		"the element totals and the tags that differ. That is a summary, not a semantic diff - the "
		"musical diff of two project documents is tools/mmpz-git's (`mmpz-git diff`), outside this "
		"process. Read-only.");
	cmd.argsSchema = objectSchema({
		{QStringLiteral("project"), stringProperty()},
		{QStringLiteral("a"), stringProperty()},
		{QStringLiteral("b"), stringProperty()},
	}, {QStringLiteral("a")});
	cmd.resultSchema = objectSchema({
		{QStringLiteral("file"), stringProperty()},
		{QStringLiteral("a"), objectProperty()},
		{QStringLiteral("b"), objectProperty()},
		{QStringLiteral("comparison"), objectProperty()},
	});
	cmd.mutating = false;
	cmd.handler = [](const QJsonObject& args) {
		QString error;
		const QString target = targetProject(args, &error);
		if (target.isEmpty())
		{
			return ControlResult::failure(ControlErrorKind::InvalidArgs, error);
		}
		const QString leftId = args.value(QStringLiteral("a")).toString();
		QString rightId = args.value(QStringLiteral("b")).toString();
		if (rightId.isEmpty()) { rightId = revisionLiveId(); }

		const QString recoveryFile = autosaveFile();
		QByteArray leftBytes;
		QByteArray rightBytes;
		RevisionEntry left;
		RevisionEntry right;
		bool leftPresent = false;
		if (!readRevisionBytes(target, recoveryFile, leftId, &leftBytes, &left, &error,
			&leftPresent))
		{
			return ControlResult::failure(revisionReadFailureKind(leftPresent),
				QStringLiteral("'a' could not be read: %1").arg(error));
		}
		bool rightPresent = false;
		if (!readRevisionBytes(target, recoveryFile, rightId, &rightBytes, &right, &error,
			&rightPresent))
		{
			return ControlResult::failure(revisionReadFailureKind(rightPresent),
				QStringLiteral("'b' could not be read: %1").arg(error));
		}

		QJsonObject result;
		result.insert(QStringLiteral("file"), target);
		result.insert(QStringLiteral("a"), revisionEntryJson(left));
		result.insert(QStringLiteral("b"), revisionEntryJson(right));
		result.insert(QStringLiteral("comparison"),
			compareRevisionDocuments(leftBytes, rightBytes));
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

// ---------------------------------------------------------------------------
// revisions.restore
// ---------------------------------------------------------------------------

//! The path two spellings of one file share: its canonical path, or - for a file that is not there
//! yet - its cleaned absolute path.
QString comparablePath(const QString& path)
{
	const QFileInfo info(path);
	const QString canonical = info.canonicalFilePath();
	return canonical.isEmpty() ? QDir::cleanPath(info.absoluteFilePath()) : canonical;
}

//! Whether \a target is the project file the open session was loaded from or saved to - the only
//! file a restore may reload the session from.
bool isOpenSessionFile(const QString& target)
{
	const QString open = Engine::getSong()->projectFileName();
	return !open.isEmpty() && comparablePath(open) == comparablePath(target);
}

//! What a restore did beyond replacing the file.
struct RestoreReport
{
	QString sha;                //!< sha256 of the file after the restore
	bool reloadAsked = false;   //!< the caller asked for the session to be reloaded
	bool reloaded = false;      //!< it was, and the one undo step carries both halves
	QString note;               //!< why a reload that was asked for did not happen
	QJsonObject checkpoint;     //!< the session checkpoint's own report, when a reload was tried
};

//! The restore that also reloads the open session from the restored file, in ONE undo step.
//! False, typed and with nothing changed, when the file cannot be restored or the session
//! checkpoint does not fit the undo budget. True once the file was replaced; \a report says
//! whether the session was reloaded, and when it was not, the file's own undo step is recorded.
bool restoreIntoSession(const QString& target, const QString& recoveryFile, const QString& id,
	bool liveExisted, RestoreReport* report, QString* error)
{
	const auto sha = std::make_shared<QString>();
	control::SessionFileStep step;
	step.prepare = [target, recoveryFile, id, sha](QString* why) {
		if (!control::restoreTimelineRevision(target, recoveryFile, id, why)) { return false; }
		*sha = sha256OfFile(target);
		return true;
	};
	step.undo = [target, liveExisted, sha]() { undoRestoreStep(target, liveExisted, *sha); };
	step.redo = [target, recoveryFile, id, sha]() { redoRestoreStep(target, recoveryFile, id, *sha); };
	control::SessionCheckpoint checkpoint;
	QString note;
	if (!control::reloadProjectWithFileStep(target, step, &checkpoint, &note))
	{
		*error = note;
		return false;
	}
	report->sha = *sha;
	report->reloaded = checkpoint.pushed;
	report->note = checkpoint.pushed ? QString() : note;
	report->checkpoint = checkpoint.toJson();
	if (!checkpoint.pushed) { recordRestoreUndoStep(target, recoveryFile, id, liveExisted, report->sha); }
	return true;
}

//! The restore itself. The restore comes BEFORE the checkpoint is recorded (Luna cluster 4877):
//! restoreTimelineRevision() is the call that can refuse, and it can refuse AFTER the revision's own
//! bytes were read - a live file over the policy's per-revision cap cannot be rotated, and that
//! rotation is what makes the restore recoverable. A step registered first left a typed REFUSED
//! failure still pushing one, so the caller's next control.undo spent itself on a checkpoint for a
//! file this command never touched.
//!
//! The recorded undo step is identified by CONTENT (Luna cluster 4878): a 'rev0'..'rev2' id is a
//! POSITION in the keep-3 set and every rotation shifts it, so the redo re-resolves the sha256 of the
//! bytes this restore brought in. An id naming a stable artefact ('backup', 'autosave',
//! 'git:<sha>') is re-resolved as itself.
bool applyRestore(const QJsonObject& args, const QString& target, const QString& recoveryFile,
	const QString& id, bool liveExisted, RestoreReport* report, QString* error)
{
	report->reloadAsked = args.value(QStringLiteral("reload")).toBool(false);
	if (report->reloadAsked && isOpenSessionFile(target))
	{
		return restoreIntoSession(target, recoveryFile, id, liveExisted, report, error);
	}
	if (!control::restoreTimelineRevision(target, recoveryFile, id, error)) { return false; }
	report->sha = sha256OfFile(target);
	recordRestoreUndoStep(target, recoveryFile, id, liveExisted, report->sha);
	if (report->reloadAsked)
	{
		report->note = QStringLiteral("the file restored is not the project open in this session, so "
			"there was no session to reload");
	}
	return true;
}

//! How the caller recovers what the restore replaced.
QString recoveredBy(bool liveExisted, bool reloaded)
{
	if (!liveExisted)
	{
		return QStringLiteral("nothing: the restore created the file, so control.undo "
			"removes it again while it still holds the bytes the restore wrote");
	}
	if (reloaded)
	{
		return QStringLiteral("control.undo, in ONE step: it puts the replaced file back (revision 0 of "
			"the keep-3 set) and the session you had before the restore, with any unsaved changes");
	}
	return QStringLiteral("revision 0 of the keep-3 set (the file this restore replaced), through "
		"control.undo or project.restore_revision");
}

QString restoreMechanism(bool liveExisted, bool reloaded)
{
	if (!liveExisted)
	{
		return QStringLiteral("action checkpoint: the project file did not exist before this "
			"call, so the recorded undo step REMOVES the file the restore created while "
			"it still holds the bytes it wrote - a "
			"file that never existed cannot be restored. The redo re-restores the "
			"revision from its own artefact");
	}
	QString text = QStringLiteral("action checkpoint: the live file was rotated into the 'keep-3' "
		"revision set before the staged revision replaced it, and the recorded undo "
		"step restores revision 0 (the file this call replaced). The redo re-restores "
		"the revision this call chose, from its own artefact - which is why a "
		"file-level inverse is a COMMAND here and not a journal step (see "
		"docs/A16-REVERSIBILITY.md)");
	if (reloaded)
	{
		text += QStringLiteral(". The session was reloaded from the restored file, and the SAME step puts "
			"the displaced session back (a snapshot of it, unsaved changes included) together with the file");
	}
	return text;
}

QJsonObject restoreResult(const QString& target, const QString& id, const RevisionEntry& entry,
	qint64 bytes, bool liveExisted, const RestoreReport& report)
{
	QJsonObject result;
	result.insert(QStringLiteral("file"), target);
	result.insert(QStringLiteral("id"), id);
	result.insert(QStringLiteral("source"), entry.source.isEmpty()
			? QStringLiteral("rotation") : entry.source);
	result.insert(QStringLiteral("restored"), true);
	result.insert(QStringLiteral("reloaded"), report.reloaded);
	if (!report.note.isEmpty()) { result.insert(QStringLiteral("reload_note"), report.note); }
	if (!report.checkpoint.isEmpty()) { result.insert(QStringLiteral("checkpoint"), report.checkpoint); }
	result.insert(QStringLiteral("bytes"), bytes);
	result.insert(QStringLiteral("sha256"), report.sha);
	result.insert(QStringLiteral("revisions"), control::projectRevisionState(target));
	result.insert(QStringLiteral("recovered_by"), recoveredBy(liveExisted, report.reloaded));
	return result;
}

void registerRevisionsRestore(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("revisions.restore");
	cmd.group = QStringLiteral("revisions");
	cmd.verb = QStringLiteral("restore");
	cmd.description = QStringLiteral("Restore one revision of the project OVER the file on disk, "
		"by the `id` revisions.list reports (rev0..rev2, 'backup', 'autosave', 'autosave_prev' or "
		"'git:<sha>'). The live file is rotated into the keep-3 revision set BEFORE it is replaced, "
		"so the restore is itself recoverable - control.undo puts the replaced file back, or, when "
		"there was no file on disk yet, removes the one this call created. Refused, typed and "
		"without writing anything, when the id names no revision (or 'live', the project as it is "
		"now), when the source exceeds the policy's 8 MiB per-revision cap, or when the live file "
		"does (its rotation would have to be bounded by the same cap, and a truncated project is a "
		"corrupt revision). By default the session in memory is NOT reloaded: call project.open "
		"afterwards to work on the restored bytes. With `reload` true, and the file being the "
		"project open in this session, the session IS reloaded from the restored file - what the "
		"Revisions list's Restore button asks for - and ONE control.undo puts back both the file "
		"and the session that was replaced, unsaved changes included.");
	cmd.argsSchema = objectSchema({
		{QStringLiteral("project"), stringProperty()},
		{QStringLiteral("id"), stringProperty()},
		{QStringLiteral("reload"), booleanProperty()},
	}, {QStringLiteral("id")});
	cmd.resultSchema = objectSchema({
		{QStringLiteral("file"), stringProperty()},
		{QStringLiteral("id"), stringProperty()},
		{QStringLiteral("source"), stringProperty()},
		{QStringLiteral("restored"), booleanProperty()},
		{QStringLiteral("reloaded"), booleanProperty()},
		{QStringLiteral("reload_note"), stringProperty()},
		{QStringLiteral("checkpoint"), objectProperty()},
		{QStringLiteral("bytes"), integerProperty()},
		{QStringLiteral("sha256"), stringProperty()},
		{QStringLiteral("revisions"), objectProperty()},
		{QStringLiteral("recovered_by"), stringProperty()},
	});
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) {
		QString error;
		const QString target = targetProject(args, &error);
		if (target.isEmpty())
		{
			return ControlResult::failure(ControlErrorKind::InvalidArgs, error);
		}
		const QString id = args.value(QStringLiteral("id")).toString();
		if (id.isEmpty())
		{
			return ControlResult::failure(ControlErrorKind::InvalidArgs,
				QStringLiteral("no 'id' given: revisions.list reports the ids this project has"));
		}
		if (id == revisionLiveId())
		{
			return ControlResult::failure(ControlErrorKind::Refused,
				QStringLiteral("revisions.restore: 'live' is the project file as it is now, so there is "
					"nothing to restore - choose an older revision"));
		}
		const QString recoveryFile = autosaveFile();

		// Read the revision FIRST: an unknown id, a vanished artefact or one over
		// the cap must refuse before the undo step is recorded and before
		// anything is written. Typed by presence (cluster new-p18-3, round 2):
		// absent is NotFound, present-but-unreadable is Refused.
		QByteArray bytes;
		RevisionEntry entry;
		bool artefactPresent = false;
		if (!readRevisionBytes(target, recoveryFile, id, &bytes, &entry, &error,
			&artefactPresent))
		{
			return ControlResult::failure(revisionReadFailureKind(artefactPresent),
				QStringLiteral("revisions.restore: %1").arg(error));
		}

		const bool liveExisted = QFileInfo::exists(target);
		const qint64 replacedBytes = liveExisted ? QFileInfo(target).size() : 0;
		RestoreReport report;
		if (!applyRestore(args, target, recoveryFile, id, liveExisted, &report, &error))
		{
			return ControlResult::failure(ControlErrorKind::Refused,
				QStringLiteral("revisions.restore: %1").arg(error));
		}

		QJsonObject result = restoreResult(target, id, entry, static_cast<qint64>(bytes.size()),
			liveExisted, report);
		result.insert(QStringLiteral("__transaction"), transactionPayload(
			QJsonObject{{QStringLiteral("file"), target}, {QStringLiteral("id"), id},
				{QStringLiteral("live_file_existed"), liveExisted},
				{QStringLiteral("replaced_bytes"), replacedBytes}},
			// The inverse IS the action checkpoint recorded above, so it is
			// advertised as the one command that replays it (Luna cluster 1223).
			// Naming revisions.restore here advertised THIS command with the same
			// id: replaying it re-applied the revision the restore just chose
			// instead of putting the replaced file back, so the advertised inverse
			// was self-referential and never a true inverse. It also passed the
			// target as `path`, while this command's args schema takes `project`
			// (see the schema above) and is closed, so a client replaying the pair
			// it was handed was refused as InvalidArgs.
			QStringLiteral("control.undo"),
			QJsonObject(),
			true,
			restoreMechanism(liveExisted, report.reloaded)));
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

} // namespace

void registerRevisionsCommands(ControlRegistry& registry)
{
	registerRevisionsList(registry);
	registerRevisionsCompare(registry);
	registerRevisionsRestore(registry);
}

} // namespace lmms
