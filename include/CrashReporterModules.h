/*
 * CrashReporterModules.h - attributing a crash report's raw frame addresses to
 *                          the modules that were loaded when it was written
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

#ifndef ZENE_CRASH_REPORTER_MODULES_H
#define ZENE_CRASH_REPORTER_MODULES_H

#include <string>

namespace lmms::crashreporter
{

// ---------------------------------------------------------------------------
// Q050-224.3: module attribution, in three steps that never share a context
// ---------------------------------------------------------------------------
//  1. OUTSIDE a signal (recordLoadedModules): the loader is asked which objects
//     are mapped and where. This takes the loader lock and allocates, so it runs
//     only at install() and after a plug-in is instantiated - never on a
//     real-time thread and never in the handler. The answer is a fixed table.
//  2. IN the handler (appendModules): only compares the already-captured frame
//     addresses against that table (raw loads and integer compares, no loader
//     call, no allocation, no lock) and writes the matching rows into the
//     report next to the frames. The report is self-contained, because the next
//     process maps the same files at different addresses (ASLR).
//  3. AFTER the crash, in the next process (resolveReportText /
//     resolvePendingReport): the rows and the frames are read back as text and
//     each frame is rewritten as "<module>+0x<offset>" or "unresolved".

//! Rows one report can carry: enough for the modules a 24-frame chain touches,
//! small enough that frames plus rows stay inside kMaxReportBytes.
constexpr int kMaxReportModules = 12;

//! Modules the table keeps. A process with more executable mappings than this
//! loses the surplus, and a frame in one is reported as unresolved.
constexpr int kMaxLoadedModules = 384;

//! Bytes of a module path kept in the table, terminator included. A longer path
//! keeps its tail behind "...", because the file name is the useful part.
constexpr int kModulePathBytes = 80;

//! The largest report resolveReportText() will read. Anything bigger was not
//! written by this reporter and is returned unchanged.
constexpr unsigned long kMaxResolvableReportBytes = 4096;

//! Re-reads the loaded modules into the table the handler consults and returns
//! how many it kept. NOT signal-safe and NOT real-time safe: it takes the
//! loader lock and the module lock. Call it from install() and after loading a
//! plug-in. Returns 0 on Windows, which has no reporter.
int recordLoadedModules();

//! Handler half. Appends "modules=<n>" and one
//! "module[<j>]=0x<start> 0x<end> 0x<bias> <path>" row per distinct recorded
//! module that contains one of \p frames (at most kMaxReportModules), nothing
//! at all when \p count is 0. Async-signal-safe: bounds every write against
//! \p cap like the other appenders. Returns the new position.
unsigned long appendModules(char* buf, unsigned long cap, unsigned long pos,
	const unsigned long long* frames, int count);

//! The address to compare against a module's range: a return address points
//! one past the call, which may be the next module's first byte, so frames
//! after the first are looked up at address - 1. Frame 0 (the faulting
//! instruction) is exact.
unsigned long long moduleProbeAddress(unsigned long long frameAddress, int frameIndex);

//! Post-processing. Rewrites each "frame[i]=0x<addr>" line of \p report as
//! "frame[i]=0x<addr> <module>+0x<offset>" when a "module[j]=" row covers it,
//! or "frame[i]=0x<addr> unresolved" when none does, then appends
//! "resolution=v1", "frames_resolved=<n>" and "frames_unresolved=<n>".
//! Returned unchanged - never an error, never a partial rewrite - when the
//! report carries no frame data, carries no "modules=" row count (it predates
//! this step), was already resolved, or is larger than kMaxResolvableReportBytes.
//! Only newline-terminated lines are read, so a row cut off by the byte cap is
//! ignored rather than half-believed. Pure text in, text out; same on every
//! platform.
std::string resolveReportText(const std::string& report);

//! Resolves the report file at pendingReportPath() in place (a temporary file
//! and a rename, so a failed write leaves the original). True only when the
//! file was rewritten. Leaves the `offered` sentinel alone. Main thread, at
//! start-up, before the report is offered. False on Windows.
bool resolvePendingReport();

} // namespace lmms::crashreporter

#endif // ZENE_CRASH_REPORTER_MODULES_H
