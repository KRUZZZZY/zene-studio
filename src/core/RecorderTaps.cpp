/*
 * RecorderTaps.cpp - recording the master or a channel's output instead of the input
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
#include "RecorderTaps.h"

#include <array>
#include <atomic>
#include <cstdint>

#include "AudioEngine.h"
#include "Engine.h"
#include "Mixer.h"
#include "MultiTrackRecorder.h"
#include "TrackRecorder.h"

namespace lmms::recordertaps
{

namespace
{

//! One route's tap in one word, so a tap read while the UI thread changes it is the old one or the new one,
//! never half of each: the channel id + 1 in the high 32 bits (a zero word is the default Tap), then the
//! point, the side and the source a byte each.
using Entry = std::atomic<std::uint64_t>;

// The mixer workers and the render thread read the table (channelAt(), master(), audioTapped()): a target
// whose 64-bit atomic takes a lock would lock on the audio path, so it must not build. The word cannot be
// narrowed instead: a channel id is any int, and mixer channels are unbounded.
static_assert(std::atomic<std::uint64_t>::is_always_lock_free,
	"the recorder tap table requires an always-lock-free 64-bit atomic");
static_assert(std::atomic<int>::is_always_lock_free,
	"the recorder tapped-route count requires an always-lock-free int atomic");

std::uint64_t pack(const Tap& tap)
{
	const std::uint32_t channel = static_cast<std::uint32_t>(tap.channelId) + 1u;
	return std::uint64_t{channel} << 32 | std::uint64_t{static_cast<std::uint8_t>(tap.point)} << 16
		| std::uint64_t{static_cast<std::uint8_t>(tap.side)} << 8 | std::uint64_t{static_cast<std::uint8_t>(tap.source)};
}

Tap unpack(std::uint64_t word)
{
	const auto channel = static_cast<std::int32_t>(static_cast<std::uint32_t>(word >> 32) - 1u);
	return {static_cast<Source>(word & 0xff), channel, static_cast<int>((word >> 16) & 0xff), static_cast<int>((word >> 8) & 0xff)};
}

std::array<Entry, MultiTrackRecorder::MaxRoutes>& activeTable()
{
	static std::array<Entry, MultiTrackRecorder::MaxRoutes> entries{};  // every route on the input
	return entries;
}

std::array<Entry, MultiTrackRecorder::MaxRoutes>& pendingTable()
{
	static std::array<Entry, MultiTrackRecorder::MaxRoutes> entries{};  // set() writes here until a period boundary
	return entries;
}

//! Route @a route's pending tap: what get() and tapped() report, and beginPeriod() publishes.
Tap pendingTapOf(std::size_t route) noexcept
{
	return unpack(pendingTable()[route].load(std::memory_order_acquire));
}

//! Route @a route's active tap as the audio thread reads it.
Tap activeTapOf(std::size_t route) noexcept
{
	return unpack(activeTable()[route].load(std::memory_order_acquire));
}

//! How many routes take something other than the input: 0 keeps every tap a single load.
std::atomic<int>& tappedCount()
{
	static std::atomic<int> count{0};
	return count;
}

//! Push @a frames frames of one side into route @a route: @a samples strided by @a stride (1 planar, 2 interleaved).
void push(int route, const float* samples, int stride, f_cnt_t frames) noexcept
{
	MultiTrackRecorder& recorder = Engine::audioEngine()->recorder();
	if (route < recorder.trackCount()) { recorder.track(route).processInputInterleaved(samples, stride, frames); }
}

//! Whether mixer channel @a channelId still exists. With no mixer there is nothing to check against: true.
bool channelExists(int channelId)
{
	Mixer* mixer = Engine::mixer();
	if (mixer == nullptr) { return true; }
	for (int i = 0; i < static_cast<int>(mixer->numChannels()); ++i)
	{
		if (mixer->mixerChannel(i)->id() == channelId) { return true; }
	}
	return false;
}

} // namespace

void set(int route, const Tap& tap)
{
	if (route < 0 || route >= MultiTrackRecorder::MaxRoutes) { return; }
	const Tap stored = tap.source == Source::Channel && !channelExists(tap.channelId) ? Tap{} : tap;
	// Only the pending table: beginPeriod() publishes it at the next period boundary.
	pendingTable()[static_cast<std::size_t>(route)].store(pack(stored), std::memory_order_release);
}

Tap get(int route)
{
	if (route < 0 || route >= MultiTrackRecorder::MaxRoutes) { return {}; }
	return pendingTapOf(static_cast<std::size_t>(route));
}

bool tapped(int route) noexcept
{
	return route >= 0 && route < MultiTrackRecorder::MaxRoutes && pendingTapOf(static_cast<std::size_t>(route)).source != Source::Input;
}

int channelDeleted(int channelId)
{
	int reset = 0;
	for (auto& entry : pendingTable())
	{
		const Tap tap = unpack(entry.load(std::memory_order_acquire));
		if (tap.source != Source::Channel || tap.channelId != channelId) { continue; }
		entry.store(pack(Tap{}), std::memory_order_release);
		++reset;
	}
	return reset;
}

void beginPeriod() noexcept
{
	auto& pending = pendingTable();
	auto& active = activeTable();
	for (std::size_t route = 0; route < pending.size(); ++route)
	{
		const std::uint64_t next = pending[route].load(std::memory_order_acquire);
		const std::uint64_t current = active[route].load(std::memory_order_relaxed);
		if (next == current) { continue; }
		const bool wasTapped = unpack(current).source != Source::Input;
		const bool isTapped = unpack(next).source != Source::Input;
		// The count rises before a tap is published and falls after one is withdrawn: no block finds the
		// route skipped by the input path while the taps still read a count of 0.
		if (isTapped && !wasTapped) { tappedCount().fetch_add(1, std::memory_order_relaxed); }
		active[route].store(next, std::memory_order_release);
		if (!isTapped && wasTapped) { tappedCount().fetch_sub(1, std::memory_order_relaxed); }
	}
}

bool audioTapped(int route) noexcept
{
	return route >= 0 && route < MultiTrackRecorder::MaxRoutes && activeTapOf(static_cast<std::size_t>(route)).source != Source::Input;
}

void channelAt(const MixerChannel& channel, SidechainTapPoint point, f_cnt_t frames) noexcept
{
	if (tappedCount().load(std::memory_order_relaxed) == 0) { return; }
	const bool postFader = point == SidechainTapPoint::PostFader || point == SidechainTapPoint::PostFaderNoGain;
	for (std::size_t route = 0; route < activeTable().size(); ++route)
	{
		const Tap tap = activeTapOf(route);
		if (tap.source != Source::Channel || tap.channelId != channel.id() || tap.point != static_cast<int>(point)) { continue; }
		const int side = tap.side;
		// After the fader the channel's signal is planar (one array a side); before it, interleaved frames.
		if (postFader) { push(static_cast<int>(route), channel.m_postFaderBuffer.buffer(static_cast<std::size_t>(side)).data(), 1, frames); }
		else { push(static_cast<int>(route), channel.m_buffer[0].data() + side, 2, frames); }
	}
}

void master(const SampleFrame* buffer, f_cnt_t frames) noexcept
{
	if (tappedCount().load(std::memory_order_relaxed) == 0 || buffer == nullptr) { return; }
	for (std::size_t route = 0; route < activeTable().size(); ++route)
	{
		const Tap tap = activeTapOf(route);
		if (tap.source != Source::Master) { continue; }
		push(static_cast<int>(route), buffer[0].data() + tap.side, 2, frames);
	}
}

} // namespace lmms::recordertaps
