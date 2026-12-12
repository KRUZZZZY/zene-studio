/*
 * RenderDiagnostics.cpp - each instrument track's synthesis load and the engine's late periods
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

#include "RenderDiagnostics.h"

#include <algorithm>
#include <cmath>
#include <ctime>
#ifdef __linux__
#include <sys/resource.h>
#endif

#include "DspLoadProbe.h"

namespace lmms
{

namespace
{

//! What @a periods periods without a sample leave of a smoothed figure.
float decayOver(std::uint64_t periods) noexcept
{
	return static_cast<float>(std::pow(1.0 - DspLoadProbe::Smoothing, static_cast<double>(periods)));
}

} // namespace

void SynthesisLoad::fold(std::uint64_t period, double periodSeconds) noexcept
{
	const std::uint64_t last = m_foldedPeriod.load(std::memory_order_relaxed);
	if (period == last || periodSeconds <= 0.0) { return; }
	const std::uint64_t nanos = m_nanos.exchange(0, std::memory_order_relaxed);
	float previous = m_percent.load(std::memory_order_relaxed);
	if (last != 0 && period > last + 1) { previous *= decayOver(period - last - 1); }  // the periods it was silent
	const auto sample = static_cast<float>(100.0 * static_cast<double>(nanos) * 1e-9 / periodSeconds);
	m_percent.store(previous + (sample - previous) * DspLoadProbe::Smoothing, std::memory_order_relaxed);
	m_foldedPeriod.store(period, std::memory_order_release);
}

float SynthesisLoad::percent(std::uint64_t currentPeriod) const noexcept
{
	const std::uint64_t last = m_foldedPeriod.load(std::memory_order_acquire);
	const float value = m_percent.load(std::memory_order_relaxed);
	if (last == 0) { return 0.0f; }
	// The period after the last fold may still be rendering; only the ones past it went by without a note.
	return currentPeriod > last + 1 ? value * decayOver(currentPeriod - last - 1) : value;
}

LatePeriodLog::ThreadUsage LatePeriodLog::ThreadUsage::sample() noexcept
{
	ThreadUsage usage;
#if defined(__linux__) || defined(__APPLE__)
	timespec spent{};
	if (::clock_gettime(CLOCK_THREAD_CPUTIME_ID, &spent) == 0)
	{
		usage.cpuNanos = static_cast<std::uint64_t>(spent.tv_sec) * 1000000000ull + static_cast<std::uint64_t>(spent.tv_nsec);
	}
#endif
#ifdef __linux__
	rusage resources{};
	if (::getrusage(RUSAGE_THREAD, &resources) == 0)
	{
		usage.involuntarySwitches = static_cast<std::uint64_t>(resources.ru_nivcsw);
		usage.majorFaults = static_cast<std::uint64_t>(resources.ru_majflt);
		usage.minorFaults = static_cast<std::uint64_t>(resources.ru_minflt);
	}
#endif
	return usage;
}

LatePeriodLog::ThreadCost LatePeriodLog::ThreadUsage::since(const ThreadUsage& earlier) const noexcept
{
	const auto delta = [](std::uint64_t now, std::uint64_t before) -> std::uint64_t { return now > before ? now - before : 0; };
	const auto clamp = [](std::uint64_t value) { return static_cast<std::uint32_t>(std::min<std::uint64_t>(value, 0xffffffffull)); };
	return ThreadCost{clamp(delta(cpuNanos, earlier.cpuNanos) / 1000), clamp(delta(involuntarySwitches, earlier.involuntarySwitches)),
		clamp(delta(majorFaults, earlier.majorFaults)), clamp(delta(minorFaults, earlier.minorFaults)),
		clamp(delta(workerWaitNanos, earlier.workerWaitNanos) / 1000)};
}

const char* LatePeriodLog::causeName(Cause cause) noexcept
{
	switch (cause)
	{
	case Cause::WorkerWait: return "worker-wait";
	case Cause::CpuBound: return "cpu-bound";
	case Cause::Memory: return "memory";
	case Cause::OffCpu: return "off-cpu";
	case Cause::Unknown: break;
	}
	return "unknown";
}

LatePeriodLog::Cause LatePeriodLog::Mark::cause() const noexcept
{
	if (cost.cpuMicros == 0 && cost.involuntarySwitches == 0 && cost.majorFaults == 0) { return Cause::Unknown; }
	if (2ull * cost.workerWaitMicros >= tookMicros) { return Cause::WorkerWait; }
	if (2ull * cost.cpuMicros >= tookMicros) { return Cause::CpuBound; }
	return cost.majorFaults > 0 ? Cause::Memory : Cause::OffCpu;
}

void LatePeriodLog::record(tick_t tick, bool playing, std::uint32_t tookMicros, std::uint32_t periodMicros) noexcept
{
	record(tick, playing, tookMicros, periodMicros, ThreadCost{});
}

void LatePeriodLog::record(tick_t tick, bool playing, std::uint32_t tookMicros, std::uint32_t periodMicros,
	const ThreadCost& cost) noexcept
{
	const std::uint64_t index = m_count.load(std::memory_order_relaxed);
	Slot& slot = m_slots[index % Capacity];
	slot.sequence.store(2 * index + 1, std::memory_order_relaxed);
	std::atomic_thread_fence(std::memory_order_release);
	slot.tick.store(tick, std::memory_order_relaxed);
	slot.playing.store(playing, std::memory_order_relaxed);
	slot.tookMicros.store(tookMicros, std::memory_order_relaxed);
	slot.periodMicros.store(periodMicros, std::memory_order_relaxed);
	slot.cpuMicros.store(cost.cpuMicros, std::memory_order_relaxed);
	slot.involuntarySwitches.store(cost.involuntarySwitches, std::memory_order_relaxed);
	slot.majorFaults.store(cost.majorFaults, std::memory_order_relaxed);
	slot.minorFaults.store(cost.minorFaults, std::memory_order_relaxed);
	slot.workerWaitMicros.store(cost.workerWaitMicros, std::memory_order_relaxed);
	slot.sequence.store(2 * index + 2, std::memory_order_release);
	m_count.store(index + 1, std::memory_order_release);
}

std::vector<LatePeriodLog::Mark> LatePeriodLog::recent() const
{
	const std::uint64_t count = m_count.load(std::memory_order_acquire);
	const std::uint64_t first = count > Capacity ? count - Capacity : 0;
	std::vector<Mark> marks;
	marks.reserve(static_cast<std::size_t>(count - first));
	for (std::uint64_t index = first; index < count; ++index)
	{
		const Slot& slot = m_slots[index % Capacity];
		const std::uint64_t before = slot.sequence.load(std::memory_order_acquire);
		if (before != 2 * index + 2) { continue; }  // overwritten by a newer mark meanwhile
		Mark mark;
		mark.serial = index + 1;
		mark.tick = slot.tick.load(std::memory_order_relaxed);
		mark.playing = slot.playing.load(std::memory_order_relaxed);
		mark.tookMicros = slot.tookMicros.load(std::memory_order_relaxed);
		mark.periodMicros = slot.periodMicros.load(std::memory_order_relaxed);
		mark.cost.cpuMicros = slot.cpuMicros.load(std::memory_order_relaxed);
		mark.cost.involuntarySwitches = slot.involuntarySwitches.load(std::memory_order_relaxed);
		mark.cost.majorFaults = slot.majorFaults.load(std::memory_order_relaxed);
		mark.cost.minorFaults = slot.minorFaults.load(std::memory_order_relaxed);
		mark.cost.workerWaitMicros = slot.workerWaitMicros.load(std::memory_order_relaxed);
		std::atomic_thread_fence(std::memory_order_acquire);
		if (slot.sequence.load(std::memory_order_relaxed) != before) { continue; }  // torn: a newer mark took the slot
		marks.push_back(mark);
	}
	return marks;
}

} // namespace lmms
