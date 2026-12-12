/*
 * BlockPacer.h - non-bursting, clock-injected pacing for synthetic audio producers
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

#ifndef LMMS_TEST_BLOCK_PACER_H
#define LMMS_TEST_BLOCK_PACER_H

#include <algorithm>
#include <chrono>
#include <thread>

namespace lmms::test
{

//! The real clock for BlockPacer. A test substitutes a fake with the same three members.
struct SteadyClockSource
{
	using time_point = std::chrono::steady_clock::time_point;
	using duration = std::chrono::steady_clock::duration;

	time_point now() const { return std::chrono::steady_clock::now(); }
	void sleepUntil(time_point deadline) const { std::this_thread::sleep_until(deadline); }
};

//! Paces a stand-in audio thread at one block per period without ever bursting.
//!
//! A device delivers one period every ~10.7 ms. If the producing thread is
//! descheduled for two seconds, a real device does not hand over those two
//! seconds of audio at once - the missed periods are gone. An absolute schedule
//! (deadline_k = start + k * period) does the opposite: every deadline inside
//! the stall is already past, so the producer pushes the whole backlog back to
//! back and overflows the finite record ring by design. Here the next slot is
//! max(slot + period, now), so a stall costs one late block and the schedule
//! restarts from the wake-up time.
//!
//! Allocation-free and lock-free: safe on the allocation-probed producer thread.
template <class Source>
class BlockPacer
{
public:
	using time_point = typename Source::time_point;
	using duration = typename Source::duration;

	BlockPacer(Source& source, duration period)
		: m_source(source), m_next(source.now()), m_period(period) {}

	//! Sleeps until the current block's slot, then books the next one.
	void waitForSlot()
	{
		m_source.sleepUntil(m_next);
		m_next = std::max(m_next + m_period, m_source.now());
	}

private:
	Source& m_source;
	time_point m_next;
	duration m_period;
};

} // namespace lmms::test

#endif // LMMS_TEST_BLOCK_PACER_H
