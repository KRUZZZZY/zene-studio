/*
 * CrashReporterContext.h - a crash report's text, read back as structured data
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

#ifndef ZENE_CRASH_REPORTER_CONTEXT_H
#define ZENE_CRASH_REPORTER_CONTEXT_H

#include <string>
#include <vector>

namespace lmms::crashreporter
{

// ---------------------------------------------------------------------------
// Q050-224.4: the same local crash context, readable by an agent
// ---------------------------------------------------------------------------
// The handler writes the context (thread id, fault address, frames, module rows)
// as text; crash.list_reports hands the same facts to an agent. This is the
// reading half: pure text in, plain data out. It never runs in a signal handler,
// touches no file and no Qt type, and is the same on every platform, so the
// report format has ONE reader and the command cannot drift from the writer.

//! One captured frame and the module that covers it.
struct ReportFrame
{
	int index = 0;
	unsigned long long address = 0;
	//! False when no module row of the report covers the frame.
	bool attributed = false;
	//! The module file's name (no directory) and its path as the report kept it.
	std::string module;
	std::string modulePath;
	//! address - the module's load bias; meaningful only when attributed.
	unsigned long long offset = 0;
};

//! One "module[j]=" row: a mapped object the frames fall in.
struct ReportModule
{
	unsigned long long start = 0;
	unsigned long long end = 0;
	unsigned long long bias = 0;
	std::string path;
};

struct ReportContext
{
	//! True only for text that starts with the reporter's own header line.
	bool parsed = false;
	int signal = 0;
	std::string signalName;
	unsigned long long faultAddress = 0;
	unsigned long long programCounter = 0;
	unsigned long long threadId = 0;
	unsigned long long processId = 0;
	unsigned long long unixTime = 0;
	std::string version;
	std::string platform;
	std::string compiler;
	std::string project;
	std::vector<ReportFrame> frames;
	std::vector<ReportModule> modules;
	//! True once the next start rewrote the report with "resolution=v1".
	bool resolved = false;
};

//! Reads \p report. Only newline-terminated lines are believed (the last one may
//! have been cut by the byte cap), unknown lines are skipped, a number that does
//! not parse leaves its field at zero, and anything that does not begin with the
//! header line comes back with parsed == false. Frames are attributed from the
//! report's own module rows, so the answer does not depend on whether the
//! post-crash resolution pass has run. Never throws on malformed input.
ReportContext parseReportContext(const std::string& report);

} // namespace lmms::crashreporter

#endif // ZENE_CRASH_REPORTER_CONTEXT_H
