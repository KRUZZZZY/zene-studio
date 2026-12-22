/*
 * RealtimeMemory.h - which of the render thread's memory the process pins in RAM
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
 *
 */

#ifndef LMMS_REALTIME_MEMORY_H
#define LMMS_REALTIME_MEMORY_H

#include <QString>

#include <cstddef>
#include <cstdint>
#include <functional>

#include "lmms_export.h"

namespace lmms::realtimememory
{

/*! gui-1203: a late period ("deadline miss") on Linux came from major page faults on the render thread
 *  once the process's pages had been swapped out. Pinning the pages the render thread touches removes
 *  them. How much can be pinned depends on RLIMIT_MEMLOCK:
 *  - All: the limit is unlimited, or covers the whole address space with a margin - mlockall() with
 *    MCL_ONFAULT, so only pages that are touched are pinned.
 *  - RenderBuffers: a limit that covers only part of the process. The render-critical buffers
 *    (addRegion) and each render thread's stack window (lockCurrentThreadStack) are pinned one range
 *    at a time, within the limit. mlockall() is never called here: MCL_FUTURE under a limit would make
 *    a later allocation fail.
 *  - None: no locking allowed (limit 0), or not Linux. */
enum class LockMode
{
	None,
	RenderBuffers,
	All
};

//! The address-space headroom a limit needs on top of VmSize before mlockall() is chosen.
constexpr std::uint64_t Margin = std::uint64_t{256} * 1024 * 1024;

//! The prefaulted and locked part of a render thread's stack.
constexpr std::size_t StackWindowBytes = std::size_t{256} * 1024;

//! The operating system, as a seam. Tests replace it; defaultSystem() is the real one.
struct System
{
	//! RLIMIT_MEMLOCK's soft limit in bytes; *unlimited is set when there is none.
	std::function<std::uint64_t(bool* unlimited)> getLimit;
	//! VmSize from /proc/self/status, in bytes.
	std::function<std::uint64_t()> vmSize;
	//! mlockall(flags).
	std::function<bool(int flags)> lockAll;
	//! mlock(address, size).
	std::function<bool(const void* address, std::size_t size)> lockRange;
};

struct Result
{
	LockMode mode = LockMode::None;
	bool unlimited = false;
	//! The soft limit in bytes (0 when unlimited: see @a unlimited).
	std::uint64_t limitBytes = 0;
	std::uint64_t lockedBytes = 0;
	std::uint32_t regionsLocked = 0;
	std::uint32_t regionsSkipped = 0;
};

//! The Linux implementation; on other platforms the limit is 0 and nothing is ever locked.
LMMS_EXPORT System defaultSystem();

//! mlockall()'s flags for All mode: MCL_CURRENT | MCL_FUTURE | MCL_ONFAULT (4 when the headers lack it).
LMMS_EXPORT int allLockFlags();

//! The mode a limit, and the process's VmSize, allow.
LMMS_EXPORT LockMode decide(bool unlimited, std::uint64_t limit, std::uint64_t vmSize);

/*! Decides and locks, once, at engine start (control thread). A later call returns the first result. */
LMMS_EXPORT Result apply(const System& system);

/*! Registers a render-critical buffer (control thread). Before apply() it waits for apply(); afterwards, in
 *  RenderBuffers mode, it is locked at once. Never call it from the render thread. */
LMMS_EXPORT void addRegion(const void* address, std::size_t size);

/*! Prefaults and, in RenderBuffers mode, locks a window of the calling thread's stack. Call it once at the
 *  start of a render or worker thread, never per period. Does nothing before apply() or in None mode. */
LMMS_EXPORT void lockCurrentThreadStack();

/*! gui-1211: the SCHED_FIFO priority a render or worker thread asks for: the middle of the realtime range
 *  [@a lowest, @a highest], @a levelsAboveMiddle higher (the pool's workers ask for one more than the render
 *  thread, so a worker holding a job can never be kept off a core by the render thread spinning on it), kept inside the
 *  range and below a finite, non-zero RLIMIT_RTPRIO soft limit (@a limit, with @a unlimited set for RLIM_INFINITY).
 *  Pure, so the choice is tested without a kernel. */
LMMS_EXPORT int realtimePriorityFor(int lowest, int highest, std::uint64_t limit, bool unlimited, int levelsAboveMiddle);

/*! gui-1211: puts the CALLING thread in the realtime class where the OS permits it: SCHED_FIFO, else SCHED_RR,
 *  at realtimePriorityFor() of the host's range and RLIMIT_RTPRIO. QThread::setPriority / start(priority) only
 *  record a request on Linux and leave an unprivileged thread in the timesharing class, so the render thread and
 *  the worker pool call this themselves, once, at thread start, never per period. Where no realtime class is
 *  permitted, and off Linux, the thread keeps its class. Returns whether a realtime class was applied. */
LMMS_EXPORT bool raiseCurrentThreadToRealtime(int levelsAboveMiddle = 0) noexcept;

//! "all", "render buffers only (limit N MB)" or "none".
LMMS_EXPORT QString summaryText(const Result& result);

//! The state apply() and the regions left behind; safe to read from any non-audio thread.
LMMS_EXPORT Result current();

//! Test only: forgets apply(), the regions and the result.
LMMS_EXPORT void resetForTest();

} // namespace lmms::realtimememory

#endif // LMMS_REALTIME_MEMORY_H
