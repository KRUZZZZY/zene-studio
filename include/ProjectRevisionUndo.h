/*
 * ProjectRevisionUndo.h - takes one revision rotation back when the write it
 *                         was made for did not happen.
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

#ifndef LMMS_PROJECT_REVISION_UNDO_H
#define LMMS_PROJECT_REVISION_UNDO_H

#include <array>

#include <QString>

#include "ProjectRevisions.h"
#include "lmms_export.h"

namespace lmms
{
namespace control
{

/*! What it takes to put a project's revision set back the way it was before one
 * rotateProjectRevision() (Luna cluster 5736).
 *
 * project.save rotates BEFORE it writes, so a write that then fails would leave
 * the set shifted: rev0 a copy of the file that was never replaced, and the
 * oldest revision gone. The rotation copies rev(n-1) over rev(n), so every slot
 * it changes still has its old bytes one slot up, except the oldest: that one is
 * copied aside here before the rotation, and only when the rotation would
 * replace it.
 */
struct ProjectRevisionUndo
{
	QString projectPath;
	//! Which of the policy's slots held a file before the rotation.
	std::array<bool, ProjectRevisionPolicy::Keep> existed{};
	//! The copy of the oldest slot; empty when the rotation does not replace it.
	QString oldestAside;
	//! False when the oldest slot could not be copied aside: the rotation then cannot be taken back.
	bool ready = false;
};

//! Records \a projectPath's revision set, to be called right before rotateProjectRevision().
LMMS_EXPORT ProjectRevisionUndo prepareProjectRevisionUndo(const QString& projectPath);

/*! Settles \a undo once the write the rotation was made for has answered.
 *
 * \a rotated says the rotation copied the live file into revision 0
 * (rotateProjectRevision returned more than 0). \a written says the write
 * succeeded; the rotation is then kept. A failed write is taken back only while
 * the live file still holds exactly the bytes of revision 0: a write that
 * replaced the file before failing keeps the rotation, because revision 0 is
 * then the only copy of the file it replaced. The aside copy is removed unless
 * putting the set back failed part-way.
 *
 * Returns an empty string when the set is as it should be, otherwise a sentence
 * for the caller's reply saying what was left where.
 */
LMMS_EXPORT QString settleProjectRevisionUndo(const ProjectRevisionUndo& undo, bool rotated, bool written);

} // namespace control
} // namespace lmms

#endif // LMMS_PROJECT_REVISION_UNDO_H
