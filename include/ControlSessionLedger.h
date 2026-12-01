/*
 * ControlSessionLedger.h - which session state a file revision restore puts back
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

#ifndef LMMS_CONTROL_SESSION_LEDGER_H
#define LMMS_CONTROL_SESSION_LEDGER_H

#include <optional>

#include <QString>

namespace lmms
{

class Song;

namespace control
{

//! The three Song fields a project.save changes besides the file: its file name, its modified flag and its container
//! format.
struct SessionState
{
	QString file;
	bool modified = false;
	bool containerV2 = false;
};

//! A project.save over an existing file is undone by `project.restore_revision {revision: 0}`, which rewrites the FILE.
//! The save also moved the SESSION, and the restore is the one place that sees both halves of the undo, so it puts the
//! session back too - whoever dispatches it (control.undo, or a client applying the advertised inverse by hand).
//!
//! The ledger is how the restore knows it IS undoing a save: a save notes "restoring revision 0 over a live file whose
//! bytes hash to liveSha, with revision 0 hashing to rev0Sha, moves the session from `from` to `to`". The restore acts
//! only when those hashes and the session's file name still match, so a restore over a file somebody wrote since, or of
//! a session that has moved to another file, leaves the session alone.
struct SessionSwitch
{
	QString liveSha;
	QString rev0Sha;
	SessionState from;
	SessionState to;
};

SessionState currentSessionState(const Song* song);

//! Puts @a state back. The modified flag is only ever SET here, never cleared by a flag that is older than the session:
//! an edit made after the state was recorded (a GUI edit is no recorded command) must still prompt on close.
void applySessionState(Song* song, const SessionState& state);

//! Records (replacing any earlier entry for @a path) that restoring revision 0 of @a path is the way back from @a entry.
void noteSessionSwitch(const QString& path, const SessionSwitch& entry);

//! Forgets what is recorded for @a path: a save with no inverse leaves nothing for a restore to undo.
void forgetSessionSwitch(const QString& path);

//! What a project.save tells the ledger once the file is written: when it kept the replaced file as revision 0
//! (@a inverseAvailable), restoring revision 0 over the bytes it wrote is the way back, and the session moves from
//! @a after (the state the save left) to @a before (the state it found). Otherwise nothing is left for a restore to act on.
void noteSaveForRestore(const QString& target, bool inverseAvailable, const SessionState& before,
	const SessionState& after);

//! The two ledger entries around one restore, and the session moves between them.
//! \a forward is the entry the restore consumed; the restore leaves \a backward behind: restoring revision 0 again
//! (the recorded inverse, applied by hand or by control.undo) is the way back to the state it found.
struct SessionRestore
{
	SessionSwitch forward;
	SessionSwitch backward;
};

//! The plan of a restore of @a revision over @a path, made BEFORE it moves any file (it reads the live and revision-0
//! hashes): nullopt when it undoes no recorded save.
std::optional<SessionRestore> planSessionRestore(const QString& path, int revision, const SessionState& now);

//! After the file restore SUCCEEDED (the restore itself, or its redo): the session takes the forward target and the
//! ledger the backward entry. A nullopt plan changes nothing.
void enterRestoredSession(const QString& path, const std::optional<SessionRestore>& restore);

//! After the restore's recorded undo SUCCEEDED: the session goes back to what the restore found and the ledger holds
//! the forward entry again. A nullopt plan changes nothing.
void leaveRestoredSession(const QString& path, const std::optional<SessionRestore>& restore);

} // namespace control

} // namespace lmms

#endif // LMMS_CONTROL_SESSION_LEDGER_H
