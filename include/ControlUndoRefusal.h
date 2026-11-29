/*
 * ControlUndoRefusal.h - what control.undo would do now, in one place: the refusal rules control.undo answers
 *                        with and control.undo_depth reports as `can_undo` (Q050-512), and the file a
 *                        project save really writes.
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

#ifndef LMMS_CONTROL_UNDO_REFUSAL_H
#define LMMS_CONTROL_UNDO_REFUSAL_H

#include <optional>

#include <QString>

#include "ControlRegistry.h"
#include "lmms_export.h"

namespace lmms
{

class ProjectJournal;

namespace control
{

//! What control.undo would do right now (Q050-512). `canUndo` is true only when it would undo something - it is
//! false when the newest record refuses (a first save, an irreversible command, an evicted step), even though the
//! journal underneath still holds steps, which `journalCanUndo` reports (what the GUI's Ctrl+Z would unwind).
//! `refusedBy` / `refusal` name the record and the message control.undo would answer; empty when it would act.
struct UndoAvailability
{
	bool canUndo = false;
	bool journalCanUndo = false;
	QString refusedBy;
	QString refusal;
};

//! controlUndoAvailability() for the live registry and journal.
LMMS_EXPORT UndoAvailability controlUndoAvailability();

/*! The typed refusal control.undo answers for @a top, the newest record, or nullopt when it will act on it. ONE
 *  definition for the command and for controlUndoAvailability(). In this order, which is the contract:
 *   1. a record with no inverse - unless it is a project.open that loaded its saved undo history;
 *   2. a record whose step the stack's bound evicted;
 *   3. a journal-inverse record whose call left no step on the journal. */
LMMS_EXPORT std::optional<ControlResult> undoRefusal(const ControlRegistry& registry,
	const ControlRegistry::Transaction& top, const ProjectJournal* journal);

//! True when @a record's inverse is a registered COMMAND (a file revision), which control.undo dispatches.
LMMS_EXPORT bool undoesByCommand(const ControlRegistry& registry, const ControlRegistry::Transaction& record);

//! The file a project save to @a path really writes: the writer appends the project extension (.mmpz, or .mmp with
//! app/nommpz) to a name without .mmp/.mmpz/.mpt (DataFile::nameWithExtension).
LMMS_EXPORT QString projectPathWithExtension(const QString& path);

//! True when @a path names the session's own project file.
LMMS_EXPORT bool isSessionProjectFile(const QString& path);

//! @a path's bytes were replaced by older ones (a revision restore): when it is the session's own file, the
//! session no longer matches it, so the session is marked modified (Q050-512: an undo of a save left
//! `modified:false` with file and session different).
LMMS_EXPORT void noteProjectFileReplaced(const QString& path);

} // namespace control

} // namespace lmms

#endif // LMMS_CONTROL_UNDO_REFUSAL_H
