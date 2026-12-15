/*
 * ControlCommandsCrashContext.h - the crash context crash.list_reports adds to a report entry
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of Zene Studio (an LMMS-derived product); it is derived
 * from LMMS - https://lmms.io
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

#ifndef ZENE_CONTROL_COMMANDS_CRASH_CONTEXT_H
#define ZENE_CONTROL_COMMANDS_CRASH_CONTEXT_H

#include <string>

#include <QJsonObject>

#include "CrashReporterContext.h"

namespace lmms
{

//! The context fields of one report, as the wire carries them (Q050-224.4).
//! Addresses are "0x<hex>" strings because a 64-bit address does not survive a
//! JSON number. Always the same keys: a file that is not a report of this
//! reporter gives context_parsed false and empty values rather than no keys.
QJsonObject crashContextJson(const crashreporter::ReportContext& context);

//! Reads the head of the report file at \p path (at most the largest report the
//! reporter writes, plus slack for the resolution lines) and returns its context
//! fields. An unreadable file gives the same unparsed shape.
QJsonObject crashContextJsonForFile(const std::string& path);

} // namespace lmms

#endif // ZENE_CONTROL_COMMANDS_CRASH_CONTEXT_H
