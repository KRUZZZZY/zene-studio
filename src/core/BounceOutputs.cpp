/*
 * BounceOutputs.cpp - install, commit, roll back and discard a prepared bounce output.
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

#include "BounceInPlace.h"

#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QUuid>

#include "Engine.h"
#include "Song.h"

namespace lmms
{

namespace
{

/*! Puts the previous output that installPreparedOutput kept aside back where it was, and forgets
 *  it only once the rename really succeeded. It refuses to overwrite a destination that is occupied
 *  - QFile::rename would replace it - because that file is not ours: the preserved take stays under
 *  backupPath, and @a error names both paths. A restore that does not happen keeps backupPath and
 *  replacedPrevious: that file IS the previous output and the value object is the only record of its
 *  name. Returns true when there was nothing to restore, or it was restored.
 */
bool restorePreviousOutput(BounceInPlace::PreparedRender* prepared, QString* error)
{
	if (!prepared->replacedPrevious) { return true; }
	if (QFileInfo::exists(prepared->outputPath))
	{
		*error = QStringLiteral("'%1' is occupied; the previous output is still at '%2'")
			.arg(prepared->outputPath, prepared->backupPath);
		return false;
	}
	if (!QFile::rename(prepared->backupPath, prepared->outputPath))
	{
		*error = QStringLiteral("the previous output is still at '%1'").arg(prepared->backupPath);
		return false;
	}
	prepared->replacedPrevious = false;
	prepared->backupPath.clear();
	return true;
}

} // namespace

void BounceInPlace::appendReason(QString* error, const QString& detail)
{
	if (error == nullptr || detail.isEmpty()) { return; }
	*error = error->isEmpty() ? detail : *error + QStringLiteral("; ") + detail;
}

bool BounceInPlace::namesOpenProject(const QString& outPath)
{
	const QString project = Engine::getSong()->projectFileName();
	return !project.isEmpty() && namesTheSameFile(project, outPath);
}

bool BounceInPlace::installPreparedOutput(PreparedRender* prepared, QString* error)
{
	if (prepared == nullptr || error == nullptr) { return false; }
	if (Engine::getSong() != nullptr && namesOpenProject(prepared->outputPath))
	{
		*error = QStringLiteral("the output path is the open project file: a bounce would replace the session");
		return false;
	}
	if (QFileInfo::exists(prepared->outputPath))
	{
		prepared->backupPath = prepared->outputPath + QStringLiteral(".backup.")
			+ QUuid::createUuid().toString(QUuid::WithoutBraces);
		if (!QFile::rename(prepared->outputPath, prepared->backupPath))
		{
			*error = QStringLiteral("could not preserve the existing output file");
			return false;
		}
		prepared->replacedPrevious = true;
	}
	if (!QFile::rename(prepared->stagedPath, prepared->outputPath))
	{
		*error = QStringLiteral("could not install the completed render");
		// A restore that does not happen keeps the preserved output and its name; say where it is.
		QString restoreError;
		if (!restorePreviousOutput(prepared, &restoreError)) { appendReason(error, restoreError); }
		return false;
	}
	prepared->installed = true;
	return true;
}

void BounceInPlace::commitPreparedOutput(PreparedRender* prepared)
{
	if (prepared == nullptr) { return; }
	if (prepared->replacedPrevious) { QFile::remove(prepared->backupPath); }
	prepared->backupPath.clear();
	prepared->replacedPrevious = false;
	prepared->installed = false;
}

bool BounceInPlace::rollbackPreparedOutput(PreparedRender* prepared, QString* error)
{
	if (prepared == nullptr || error == nullptr) { return false; }
	if (prepared->installed)
	{
		// Only our own render can be at the destination while `installed` is set. The flag goes the
		// moment that render is gone, so a retry can never delete a file that appeared there since
		// this call failed - and when the removal fails the render is still there, so it stays set.
		if (QFileInfo::exists(prepared->outputPath) && !QFile::remove(prepared->outputPath))
		{
			*error = QStringLiteral("could not remove the installed render at '%1'").arg(prepared->outputPath);
			return false;
		}
		prepared->installed = false;
	}
	return restorePreviousOutput(prepared, error);
}

void BounceInPlace::discardPreparedRender(PreparedRender* prepared)
{
	if (prepared == nullptr) { return; }
	if (!prepared->installed) { QFile::remove(prepared->stagedPath); }
	if (prepared->scratch) { prepared->scratch->remove(); }
	prepared->scratch.reset();
}

} // namespace lmms
