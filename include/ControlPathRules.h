/*
 * ControlPathRules.h - which strings a control command accepts as an absolute
 *                      file path (cluster 2896)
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

#ifndef LMMS_CONTROL_PATH_RULES_H
#define LMMS_CONTROL_PATH_RULES_H

#include <QString>

#include <optional>

#include "lmms_export.h"

namespace lmms
{

//! The two spellings of "absolute" a control command can meet.
enum class ControlPathStyle
{
	Posix,    //!< a leading '/'
	Windows   //!< what POSIX accepts (a leading '/'), plus `C:\x` / `C:/x` (a drive WITH a separator) and `\\server\share`
};

//! The style of the host this build runs on (or the test override below).
LMMS_EXPORT ControlPathStyle controlHostPathStyle();

/*! Whether \a path is an absolute filesystem path in \a style. The Windows style is a
 *  SUPERSET of the POSIX one: a leading '/' was accepted before this rule existed and
 *  stays accepted. A drive-relative `C:x`, a lone `\\server`, a rooted-but-driveless `\x`
 *  and Qt's resource paths (`:/x`) are not absolute in either style. The style is a parameter so both
 *  rules can be proven on any host; commands pass controlHostPathStyle().
 */
LMMS_EXPORT bool controlIsAbsoluteFilePath(const QString& path, ControlPathStyle style);

/*! TEST SEAM: makes controlHostPathStyle() answer \a style instead of the build's own,
 *  so a test on one host can drive a command through the other host's rule; an empty
 *  optional restores the build's own. Never set outside tests.
 */
LMMS_EXPORT void controlSetHostPathStyleOverride(std::optional<ControlPathStyle> style);

//! controlIsAbsoluteFilePath() in the host's own style: what a command should call.
LMMS_EXPORT bool controlIsAbsoluteFilePath(const QString& path);

} // namespace lmms

#endif // LMMS_CONTROL_PATH_RULES_H
