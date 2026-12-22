/*
 * ControlPipePath.h - the shape rules a Windows named-pipe control path
 *                     must satisfy before listenWin32() may report success.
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

#ifndef LMMS_CONTROL_PIPE_PATH_H
#define LMMS_CONTROL_PIPE_PATH_H

#include "lmms_export.h"

#include <QString>

//! The shape rules for a `\\.\pipe\<name>` control path, cluster 4083.
//
//! listenWin32() reporting success is a promise that CreateNamedPipeW can
//! create the name on its accept thread. The bare namespace `\\.\pipe\`
//! (an empty name component) breaks that promise: the prefix check and
//! the length check both pass, startup reports listening, and creation
//! fails asynchronously where listen() can no longer report it. The
//! same true of a name past the SDK bound surfaces as a bare
//! ERROR_FILENAME_EXCED_RANGE instead of a typed refusal.
//
//! The rules live here, once, as pure Qt with no Win32 dependency, so
//! they are compiled and executed on every platform: the regression test
//! drives this function directly, and a comparison change that accepts
//! the bare namespace fails it on Linux as surely as on Windows.

namespace lmms
{

namespace control
{

//! The refusal for a pipe path whose shape itself is invalid, or an empty
//! string when the shape is usable. The caller checks the namespace
//! prefix itself (case-insensitively, as Windows resolves names); this
//! covers the two shape rules that remain: a non-empty name component,
//! and the SDK's maximum length (prefix included).
LMMS_EXPORT QString pipePathShapeError(const QString& path);

} // namespace control

} // namespace lmms

#endif // LMMS_CONTROL_PIPE_PATH_H
