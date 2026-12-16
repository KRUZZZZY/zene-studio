/*
 * ControlRestoreSteps.h - the recorded steps and transaction of project.restore_revision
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

#ifndef LMMS_CONTROL_RESTORE_STEPS_H
#define LMMS_CONTROL_RESTORE_STEPS_H

#include <optional>

#include <QJsonObject>
#include <QString>

#include "ControlSessionLedger.h"

namespace lmms::control
{

//! Cluster 1175: what a revision-0 restore of \a target undoes in the session (nullopt when it undoes no save, or
//! when there was no live file). Decided BEFORE the restore moves the files.
std::optional<SessionRestore> planRestoredSession(const QString& target, int revision, bool liveExisted);

//! Records the undo and redo halves of a restore that SUCCEEDED, as one journal action step; they carry the session
//! the same way the restore did.
void recordRestoreSteps(const QString& target, bool liveExisted, const QString& restoredSha,
	const std::optional<SessionRestore>& sessionRestore);

//! The `__transaction` project.restore_revision records.
QJsonObject restoreTransaction(const QString& target, int revision, bool liveExisted);

} // namespace lmms::control

#endif // LMMS_CONTROL_RESTORE_STEPS_H
