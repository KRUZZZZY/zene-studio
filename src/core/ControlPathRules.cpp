/*
 * ControlPathRules.cpp - which strings a control command accepts as an absolute
 *                        file path (cluster 2896)
 *
 * plugin.state_save used to test `path.startsWith('/')`, which refuses every
 * Windows drive and UNC path. The rule is now a function of the path style so
 * both are provable on any host; the host's style picks the one a command uses.
 * POSIX keeps exactly its old meaning (a leading '/'); Windows adds drive and UNC paths on top of it.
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

#include "ControlPathRules.h"

#include <atomic>

namespace lmms
{

namespace
{

bool isSeparator(QChar c)
{
	return c == QLatin1Char('/') || c == QLatin1Char('\\');
}

//! `X:\` or `X:/` - the drive WITHOUT a separator (`X:x`) is drive-relative.
bool isDriveAbsolute(const QString& path)
{
	return path.size() >= 3 && path.at(0).isLetter() && path.at(1) == QLatin1Char(':')
		&& isSeparator(path.at(2));
}

//! `\\server\share[...]` / `//server/share[...]`: a non-empty server AND a non-empty share.
bool isUncAbsolute(const QString& path)
{
	if (path.size() < 2 || !isSeparator(path.at(0)) || !isSeparator(path.at(1))) { return false; }
	qsizetype serverEnd = 2;
	while (serverEnd < path.size() && !isSeparator(path.at(serverEnd))) { ++serverEnd; }
	if (serverEnd == 2 || serverEnd >= path.size()) { return false; }
	return serverEnd + 1 < path.size() && !isSeparator(path.at(serverEnd + 1));
}

//! -1 = no override; else a ControlPathStyle value (control commands run on the UI thread; atomic keeps the seam race-free).
std::atomic<int> s_styleOverride{-1};

} // namespace

void controlSetHostPathStyleOverride(std::optional<ControlPathStyle> style)
{
	s_styleOverride.store(style ? static_cast<int>(*style) : -1);
}

ControlPathStyle controlHostPathStyle()
{
	const int forced = s_styleOverride.load();
	if (forced >= 0) { return static_cast<ControlPathStyle>(forced); }
#if defined(Q_OS_WIN)
	return ControlPathStyle::Windows;
#else
	return ControlPathStyle::Posix;
#endif
}

bool controlIsAbsoluteFilePath(const QString& path, ControlPathStyle style)
{
	// The leading '/' rule is the one every host accepted before this function existed;
	// the Windows style adds to it and never takes it away.
	if (path.startsWith(QLatin1Char('/'))) { return true; }
	return style == ControlPathStyle::Windows && (isDriveAbsolute(path) || isUncAbsolute(path));
}

bool controlIsAbsoluteFilePath(const QString& path)
{
	return controlIsAbsoluteFilePath(path, controlHostPathStyle());
}

} // namespace lmms
