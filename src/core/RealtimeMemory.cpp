/*
 * RealtimeMemory.cpp - which of the render thread's memory the process pins in RAM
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

#include "RealtimeMemory.h"

#include <algorithm>
#include <cstdio>
#include <limits>
#include <mutex>

#ifdef __linux__
#include <sched.h>
#include <sys/mman.h>
#include <sys/resource.h>
#endif

#if defined(_MSC_VER)
#define LMMS_RTMEM_NOINLINE __declspec(noinline)
#else
#define LMMS_RTMEM_NOINLINE __attribute__((noinline))
#endif

namespace lmms::realtimememory
{

namespace
{

constexpr std::uint64_t Unknown = std::numeric_limits<std::uint64_t>::max();
constexpr std::size_t PageSize = 4096;
constexpr std::size_t MaxRegions = 16;

#ifdef __linux__
#ifdef MCL_ONFAULT
constexpr int OnFault = MCL_ONFAULT;
#else
constexpr int OnFault = 4;
#endif
constexpr int AllFlags = MCL_CURRENT | MCL_FUTURE | OnFault;
#else
constexpr int AllFlags = 1 | 2 | 4;  // stand-ins: the flags only reach the System seam
#endif

struct Region
{
	const void* address = nullptr;
	std::size_t size = 0;
};

struct State
{
	bool applied = false;
	Result result;
	std::uint64_t budget = 0;
	System system;
	Region regions[MaxRegions];
	std::size_t regionCount = 0;
};

// Guards s_state. Taken on the control thread, by a render thread as it starts, and by GUI readers;
// never per period, never by the audio callback.
std::mutex s_mutex;
State s_state;

//! Locks one range if it fits the budget and the system accepts it; otherwise counts it as skipped.
bool lockWithin(State& state, const void* address, std::size_t size)
{
	const bool fits = size > 0 && state.result.lockedBytes + size <= state.budget;
	if (fits && state.system.lockRange && state.system.lockRange(address, size))
	{
		state.result.lockedBytes += size;
		++state.result.regionsLocked;
		return true;
	}
	++state.result.regionsSkipped;
	return false;
}

void lockPending(State& state)
{
	for (std::size_t i = 0; i < state.regionCount; ++i)
	{
		lockWithin(state, state.regions[i].address, state.regions[i].size);
	}
}

std::uint64_t readLimit(const System& system, bool* unlimited)
{
	*unlimited = false;
	return system.getLimit ? system.getLimit(unlimited) : 0;
}

std::uint64_t readVmSize(const System& system)
{
	return system.vmSize ? system.vmSize() : Unknown;
}

bool tryLockAll(const System& system)
{
	return system.lockAll && system.lockAll(allLockFlags());
}

//! Picks the mode, falls back when mlockall() is refused, and locks what was registered before.
void configure(State& state, const System& system)
{
	bool unlimited = false;
	const std::uint64_t limit = readLimit(system, &unlimited);
	Result& result = state.result;
	result.unlimited = unlimited;
	result.limitBytes = unlimited ? 0 : limit;
	state.budget = unlimited ? Unknown : limit;
	result.mode = decide(unlimited, limit, readVmSize(system));
	if (result.mode == LockMode::All && !tryLockAll(system)) { result.mode = LockMode::RenderBuffers; }
	if (result.mode == LockMode::RenderBuffers) { lockPending(state); }
	else { result.regionsSkipped = 0; }
	state.regionCount = 0;
}

//! The window lives in this frame, so the pages touched here are the thread's own stack.
LMMS_RTMEM_NOINLINE void prefaultAndLockStackWindow(bool lockIt)
{
	volatile unsigned char window[StackWindowBytes];
	for (std::size_t i = 0; i < StackWindowBytes; i += PageSize) { window[i] = 0; }
	window[StackWindowBytes - 1] = 0;
	if (!lockIt) { return; }

	const auto start = reinterpret_cast<std::uintptr_t>(const_cast<const unsigned char*>(window));
	const std::uintptr_t first = start & ~(PageSize - 1);
	const std::uintptr_t last = (start + StackWindowBytes + PageSize - 1) & ~(PageSize - 1);
	const std::lock_guard lock(s_mutex);
	lockWithin(s_state, reinterpret_cast<const void*>(first), static_cast<std::size_t>(last - first));
}

#ifdef __linux__
std::uint64_t linuxLimit(bool* unlimited)
{
	rlimit limit{};
	if (getrlimit(RLIMIT_MEMLOCK, &limit) != 0) { return 0; }
	*unlimited = limit.rlim_cur == RLIM_INFINITY;
	return *unlimited ? 0 : static_cast<std::uint64_t>(limit.rlim_cur);
}

//! VmSize in bytes, or Unknown (which never makes decide() pick All).
std::uint64_t linuxVmSize()
{
	std::FILE* file = std::fopen("/proc/self/status", "r");
	if (file == nullptr) { return Unknown; }
	char line[256];
	unsigned long long kilobytes = 0;
	bool found = false;
	while (!found && std::fgets(line, sizeof line, file) != nullptr)
	{
		found = std::sscanf(line, "VmSize: %llu kB", &kilobytes) == 1;
	}
	std::fclose(file);
	return found ? static_cast<std::uint64_t>(kilobytes) * 1024 : Unknown;
}

bool linuxLockAll(int flags) { return mlockall(flags) == 0; }

bool linuxLockRange(const void* address, std::size_t size) { return mlock(address, size) == 0; }
#endif

} // namespace

System defaultSystem()
{
	System system;
#ifdef __linux__
	system.getLimit = linuxLimit;
	system.vmSize = linuxVmSize;
	system.lockAll = linuxLockAll;
	system.lockRange = linuxLockRange;
#else
	system.getLimit = [](bool* unlimited) { *unlimited = false; return std::uint64_t{0}; };
	system.vmSize = [] { return std::uint64_t{0}; };
	system.lockAll = [](int) { return false; };
	system.lockRange = [](const void*, std::size_t) { return false; };
#endif
	return system;
}

int allLockFlags() { return AllFlags; }

LockMode decide(bool unlimited, std::uint64_t limit, std::uint64_t vmSize)
{
	// Written as a subtraction so a VmSize near the top of the range cannot wrap.
	if (unlimited || (limit >= Margin && limit - Margin >= vmSize)) { return LockMode::All; }
	return limit > 0 ? LockMode::RenderBuffers : LockMode::None;
}

Result apply(const System& system)
{
	const std::lock_guard lock(s_mutex);
	if (!s_state.applied)
	{
		s_state.system = system;
		configure(s_state, system);
		s_state.applied = true;
	}
	return s_state.result;
}

void addRegion(const void* address, std::size_t size)
{
	const std::lock_guard lock(s_mutex);
	State& state = s_state;
	if (state.applied)
	{
		if (state.result.mode == LockMode::RenderBuffers) { lockWithin(state, address, size); }
	}
	else if (state.regionCount < MaxRegions) { state.regions[state.regionCount++] = Region{address, size}; }
	else { ++state.result.regionsSkipped; }
}

void lockCurrentThreadStack()
{
	const LockMode mode = current().mode;  // None until apply() has run
	if (mode == LockMode::None) { return; }
	prefaultAndLockStackWindow(mode == LockMode::RenderBuffers);
}

int realtimePriorityFor(int lowest, int highest, std::uint64_t limit, bool unlimited, int levelsAboveMiddle)
{
	int priority = lowest + (highest - lowest) / 2 + levelsAboveMiddle;
	priority = std::max(lowest, std::min(highest, priority));
	if (!unlimited && limit > 0 && limit < static_cast<std::uint64_t>(priority)) { priority = static_cast<int>(limit); }
	return priority;
}

bool raiseCurrentThreadToRealtime(int levelsAboveMiddle) noexcept
{
#ifdef __linux__
	const int lowest = ::sched_get_priority_min(SCHED_FIFO);
	const int highest = ::sched_get_priority_max(SCHED_FIFO);
	if (lowest < 0 || highest <= lowest) { return false; }
	rlimit limit{};
	const bool known = ::getrlimit(RLIMIT_RTPRIO, &limit) == 0;
	sched_param param{};
	param.sched_priority = realtimePriorityFor(lowest, highest, known ? static_cast<std::uint64_t>(limit.rlim_cur) : 0,
		!known || limit.rlim_cur == RLIM_INFINITY, levelsAboveMiddle);
	return ::sched_setscheduler(0, SCHED_FIFO, &param) == 0 || ::sched_setscheduler(0, SCHED_RR, &param) == 0;
#else
	(void) levelsAboveMiddle;
	return false;
#endif
}

QString summaryText(const Result& result)
{
	switch (result.mode)
	{
	case LockMode::All: return QStringLiteral("all");
	case LockMode::RenderBuffers:
		return QStringLiteral("render buffers only (limit %1 MB)")
			.arg(static_cast<qulonglong>((result.limitBytes + (1u << 19)) >> 20));
	case LockMode::None: break;
	}
	return QStringLiteral("none");
}

Result current()
{
	const std::lock_guard lock(s_mutex);
	return s_state.result;
}

void resetForTest()
{
	const std::lock_guard lock(s_mutex);
	s_state = State{};
}

} // namespace lmms::realtimememory
