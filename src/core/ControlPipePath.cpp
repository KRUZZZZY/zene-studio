/*
 * ControlPipePath.cpp - the shape rules a Windows named-pipe control path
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

// The rules are declared in the header; this is their one implementation.
// The TU is pure Qt and needs no Win32, so it is compiled in every
// configuration - listenWin32() calls it on Windows, and the regression
// test drives it directly on every host.

#include "ControlPipePath.h"

namespace lmms
{

namespace control
{

//! The named-pipe namespace. Compared case-insensitively by the caller
//! because Windows resolves pipe names that way, and required in full:
//! CreateNamedPipeW wants \\.\pipe\<name>, not a bare <name>.
namespace
{

const QString kPipeNamespace = QStringLiteral("\\\\.\\pipe\\");

//! The longest pipe name Windows accepts, the prefix included (the SDK's
//! own bound). A longer one is refused as a typed invalid_args rather
//! than surfacing as a bare ERROR_FILENAME_EXCED_RANGE.
constexpr int kMaxPipeNameChars = 256;

} // namespace

QString pipePathShapeError(const QString& path)
{
	if (path.size() <= kPipeNamespace.size())
	{
		return QStringLiteral("the control socket path names the pipe namespace "
			"without a pipe name (\"\\\\.\\pipe\\<name>\" needs a non-empty "
			"name); got \"%1\"").arg(path);
	}
	if (path.size() > kMaxPipeNameChars)
	{
		return QStringLiteral("the control socket path is too long (%1 characters; "
			"a Windows pipe name is at most %2)").arg(path.size()).arg(kMaxPipeNameChars);
	}
	return QString();
}

} // namespace control

} // namespace lmms
