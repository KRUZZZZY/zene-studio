/*
 * Vst3ClientHostExport.cpp - the export barrier, the dropped-event count and the
 *                            test seams of one out-of-process VST3 instance
 *                            (Q050-265.1)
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
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

/*! WHY THIS IS A SEPARATE TRANSLATION UNIT. Three things do not belong to the
 *  audio-thread transport that `Vst3ClientHost.cpp` is: the export barrier
 *  callback (offlinerender::Participant, called by ProjectRenderer BETWEEN
 *  periods), the dropped-output-event counter the agent surface reads, and the
 *  LMMS_TESTING seams a test drives the shipped process() through. Together
 *  they are also what kept that file over the tree's 500-line ratchet. The two
 *  mapped segments they share are in Vst3ClientHostSegments.h. */

#include <chrono>
#include <cstdint>
#include <thread>

#include "Vst3ClientHost.h"
#include "Vst3ClientHostSegments.h"

namespace lmms::vst3
{

auto ClientHost::outputEventsDropped() const -> std::uint32_t
{
	if (!m_running.load(std::memory_order_acquire) || m_segments == nullptr) { return 0; }
	return m_segments->shared->outputEventsDropped.load(std::memory_order_relaxed);
}

/*! The export barrier: called by ProjectRenderer between two periods, never on
 *  the audio thread. It returns once the period the host has published is the
 *  period the client has finished, so the render period that follows reads the
 *  client's own frames instead of the silence of a deadline it did not make.
 *  A client that is gone leaves onFinished() to clear `m_running`, which ends
 *  the wait at once; a client that hangs ends it at `limitMs`. */
void ClientHost::waitUntilCaughtUp(int limitMs)
{
	if (!m_running.load(std::memory_order_acquire) || m_segments == nullptr) { return; }
	const link::Shared& shared = *m_segments->shared;
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(limitMs);
	while (m_running.load(std::memory_order_acquire)
		&& shared.ready.load(std::memory_order_acquire) < shared.request.load(std::memory_order_acquire)
		&& std::chrono::steady_clock::now() < deadline)
	{
		std::this_thread::sleep_for(std::chrono::microseconds(100));
	}
}

#ifdef LMMS_TESTING
/*! Test seam: what start() does to the link, without a process. The test plays
 *  the client's part against the SHIPPED process(), which is the point: the
 *  clock, the slot choice and the delivery are the ones a real client sees. */
auto ClientHost::openForTest(std::uint32_t sampleRate, int framesPerPeriod, int inChannels,
	int outChannels) -> bool
{
	if (m_segments != nullptr) { return false; }
	link::Shared geometry;
	geometry.sampleRate = sampleRate;
	geometry.framesPerPeriod = static_cast<std::uint32_t>(framesPerPeriod);
	geometry.inChannels = static_cast<std::uint32_t>(inChannels);
	geometry.outChannels = static_cast<std::uint32_t>(outChannels);
	geometry.paramCount = 0;
	QString reported;
	if (!openSegments(geometry, {}, {}, {}, &reported)) { return false; }
	m_published.store(0, std::memory_order_relaxed);
	m_delivered.store(0, std::memory_order_relaxed);
	m_outputEventsPending = false;
	m_overruns.store(0, std::memory_order_relaxed);
	m_segments->shared->outputEventsDropped.store(0, std::memory_order_relaxed);
	m_state = State::Running;
	m_running.store(true, std::memory_order_release);
	// start() registers too: the export barrier is part of what the test drives.
	if (!m_inRenderBarrier)
	{
		offlinerender::add(this);
		m_inRenderBarrier = true;
	}
	return true;
}

auto ClientHost::linkForTest() -> link::Shared*
{
	return m_segments != nullptr ? m_segments->shared : nullptr;
}

auto ClientHost::slotForTest(std::uint32_t index) -> link::Slot*
{
	return m_segments != nullptr ? link::slotAt(m_segments->base, index) : nullptr;
}

auto ClientHost::floatsForTest(std::uint32_t index) -> float*
{
	return m_segments != nullptr ? link::slotFloatsAt(m_segments->base, *m_segments->shared, index)
		: nullptr;
}
#endif // LMMS_TESTING

} // namespace lmms::vst3
