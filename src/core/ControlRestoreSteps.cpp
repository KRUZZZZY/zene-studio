/*
 * ControlRestoreSteps.cpp - the recorded steps and transaction of project.restore_revision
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

#include "ControlRestoreSteps.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>

#include "ControlReversibility.h"
#include "Engine.h"
#include "ProjectRevisions.h"

namespace lmms::control
{

namespace
{

//! The recorded UNDO half of project.restore_revision when the restore CREATED
//! the project file: a file that never existed cannot be restored from revision
//! 0, so undo removes it. The same shape as revisions.restore's undo
//! (ControlCommandsRevisions.cpp, undoRestoreStep).
void removeRestoreCreatedFile(const QString& target)
{
	const bool removed = QFile::remove(target);
	const QFileInfo remaining(target);
	if (!removed && (remaining.exists() || remaining.isSymLink()))
	{
		control::recordActionRestoreFailure(
			QStringLiteral("the project file %1, created by project.restore_revision, could NOT be "
				"removed during undo - the path still exists").arg(target));
	}
}

//! The revision of \a projectPath whose bytes hash to \a sha256, or -1 when the
//! retained set holds no such revision.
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

} // namespace

//! Cluster 1175: a revision-0 restore over the bytes a project.save wrote undoes that save, session included.
//! Decided from the ledger BEFORE the restore moves the files.
std::optional<SessionRestore> planRestoredSession(const QString& target, int revision, bool liveExisted)
{
	if (!liveExisted) { return std::nullopt; }
	return control::planSessionRestore(target, revision, control::currentSessionState(Engine::getSong()));
}

//! The recorded undo and redo halves of a restore (journal action steps).
void recordRestoreSteps(const QString& target, bool liveExisted, const QString& restoredSha,
	const std::optional<control::SessionRestore>& sessionRestore)
{
	// The recorded halves REPORT their file operation, they do not swallow
	// it: a journal action's closure is `void`, so a restore that could not
	// put the file back has no other way to reach the caller - and the
	// sibling command (`revisions.restore`) reports the same failure the
	// same way, through the same channel.
	control::addUndoStep(
		[target, liveExisted, sessionRestore]() {
			if (!liveExisted) { removeRestoreCreatedFile(target); return; }
			QString reason;
			if (control::restoreProjectRevision(target, 0, &reason))
			{ control::leaveRestoredSession(target, sessionRestore); return; }
			control::recordActionRestoreFailure(
				QStringLiteral("the project file %1 was NOT put back from the revision this "
					"restore rotated in (revision 0) - %2. The live file still holds what it "
					"held when the undo ran; project.get_state reports the retained set and "
					"project.restore_revision restores what it still holds").arg(target, reason));
		},
		[target, restoredSha, sessionRestore]() {
			QString reason;
			// -1: the undo's own rotation left the set in a shape where these
			// bytes are no longer retained. Restoring some other revision
			// instead would be a wrong-bytes overwrite, so the redo leaves the
			// file as the undo left it - and says that it did.
			const int current = revisionHoldingBytes(target, restoredSha);
			if (current < 0)
			{
				control::recordActionRestoreFailure(
					QStringLiteral("the project file %1 was NOT re-restored: the bytes this "
						"restore brought in (sha256 %2) are no longer retained in the "
						"keep-3 set, so redo leaves the live file exactly as the undo left "
						"it. project.get_state reports the retained set").arg(target, restoredSha));
				return;
			}
			if (control::restoreProjectRevision(target, current, &reason))
			{ control::enterRestoredSession(target, sessionRestore); return; }
			control::recordActionRestoreFailure(
				QStringLiteral("the project file %1 was NOT re-restored from revision %2 - %3. "
					"The live file still holds what it held when the redo ran; "
					"project.get_state reports the retained set and restores what it still "
					"holds").arg(target).arg(current).arg(reason));
		});
}

//! The `__transaction` project.restore_revision records.
QJsonObject restoreTransaction(const QString& target, int revision, bool liveExisted)
{
	QJsonObject transaction;
	transaction.insert(QStringLiteral("before"),
		QJsonObject{{QStringLiteral("file"), target},
			{QStringLiteral("revision"), revision}});
	// A restore that CREATED the file is inverted by control.undo, the recorded step that
	// removes it (the same shape as revisions.restore's created-file case); otherwise the
	// inverse is the revision-0 restore that step performs.
	transaction.insert(QStringLiteral("inverse"), liveExisted
		? QJsonObject{{QStringLiteral("op"), QStringLiteral("project.restore_revision")},
			{QStringLiteral("args"), QJsonObject{{QStringLiteral("path"), target},
				{QStringLiteral("revision"), 0}}}}
		: QJsonObject{{QStringLiteral("op"), QStringLiteral("control.undo")},
			{QStringLiteral("args"), QJsonObject()}});
	transaction.insert(QStringLiteral("mechanism"), liveExisted
		? QStringLiteral("action checkpoint: the live file was rotated in as revision 0 before "
			"the restore, so the recorded undo step restores it (and the session state, when this "
			"restore undid a project.save)")
		: QStringLiteral("action checkpoint: the project file did not exist before this call, so "
			"the recorded undo step REMOVES the file the restore created - a file that never "
			"existed cannot be restored from revision 0"));
	transaction.insert(QStringLiteral("reversible"), true);
	return transaction;
}

} // namespace lmms::control
