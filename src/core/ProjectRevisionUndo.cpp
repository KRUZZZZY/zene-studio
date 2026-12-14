/*
 * ProjectRevisionUndo.cpp - takes one revision rotation back when the write it
 *                           was made for did not happen (Luna cluster 5736).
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

#include "ProjectRevisionUndo.h"

#include <QFile>
#include <QFileInfo>
#include <QUuid>

namespace lmms
{
namespace control
{

namespace
{

constexpr int OldestSlot = ProjectRevisionPolicy::Keep - 1;

//! True when both files can be read and hold the same bytes.
bool sameBytes(const QString& left, const QString& right)
{
	QFile a(left);
	QFile b(right);
	if (!a.open(QIODevice::ReadOnly) || !b.open(QIODevice::ReadOnly)) { return false; }
	if (a.size() != b.size()) { return false; }
	return a.readAll() == b.readAll();
}

//! Puts slot \a revision back as it was before the rotation. The slots are put back lowest first, so the
//! slot above this one still holds what the rotation copied up out of it.
bool restoreSlot(const ProjectRevisionUndo& undo, int revision)
{
	const QString slot = projectRevisionPath(undo.projectPath, revision);
	if (!undo.existed[revision]) { return !QFileInfo::exists(slot) || QFile::remove(slot); }
	if (revision < OldestSlot)
	{
		return copyProjectRevisionFile(projectRevisionPath(undo.projectPath, revision + 1), slot);
	}
	// The oldest slot was replaced only when the one below it existed, and was copied aside first.
	return undo.oldestAside.isEmpty() || copyProjectRevisionFile(undo.oldestAside, slot);
}

//! The first slot that could not be put back, or -1 when the whole set is as it was.
int putSetBack(const ProjectRevisionUndo& undo)
{
	for (int revision = 0; revision < ProjectRevisionPolicy::Keep; ++revision)
	{
		if (!restoreSlot(undo, revision)) { return revision; }
	}
	return -1;
}

//! Takes the rotation back. Empty when it was, else the sentence the reply carries.
QString takeBack(const ProjectRevisionUndo& undo)
{
	if (!undo.ready)
	{
		return QStringLiteral(" The revision set stays rotated: its oldest revision could not be "
			"copied aside before the save, so the rotation could not be taken back.");
	}
	const int failed = putSetBack(undo);
	if (failed < 0) { return QString(); }
	QString note = QStringLiteral(" The revision set could not be put back as it was before the "
		"save: revision %1 could not be restored.").arg(failed);
	if (!undo.oldestAside.isEmpty())
	{
		note += QStringLiteral(" The oldest revision from before the save is kept at %1.")
			.arg(undo.oldestAside);
	}
	return note;
}

} // namespace

ProjectRevisionUndo prepareProjectRevisionUndo(const QString& projectPath)
{
	ProjectRevisionUndo undo;
	undo.projectPath = projectPath;
	undo.ready = true;
	for (int revision = 0; revision < ProjectRevisionPolicy::Keep; ++revision)
	{
		undo.existed[revision] = QFileInfo::exists(projectRevisionPath(projectPath, revision));
	}
	// The rotation replaces the oldest slot only when there is a live file to
	// rotate in and the slot below the oldest holds a revision to shift up.
	const bool oldestReplaced = QFileInfo::exists(projectPath)
		&& undo.existed[OldestSlot] && undo.existed[OldestSlot - 1];
	if (!oldestReplaced) { return undo; }

	const QString aside = projectRevisionPath(projectPath, OldestSlot) + QStringLiteral(".undo.")
		+ QUuid::createUuid().toString(QUuid::WithoutBraces);
	undo.ready = copyProjectRevisionFile(projectRevisionPath(projectPath, OldestSlot), aside);
	if (undo.ready) { undo.oldestAside = aside; }
	return undo;
}

QString settleProjectRevisionUndo(const ProjectRevisionUndo& undo, bool rotated, bool written)
{
	// Revision 0 is a copy of the file the rotation found; while the live file
	// still holds those bytes the write replaced nothing, and revision 0 is not
	// the only copy of anything.
	const bool undoRotation = rotated && !written
		&& sameBytes(undo.projectPath, projectRevisionPath(undo.projectPath, 0));
	const QString note = undoRotation ? takeBack(undo) : QString();
	if (note.isEmpty() && !undo.oldestAside.isEmpty()) { QFile::remove(undo.oldestAside); }
	return note;
}

} // namespace control
} // namespace lmms
