/*
 * InstrumentLayersBaseNotes.cpp - 0.5.0 MX-112: the direct base-instrument
 * note-on outcomes of an instrument layer rack, kept in per-key FIFOs so a
 * same-key note-off pairs with the note-on it belongs to (cluster new-p18-38).
 *
 * Split out of InstrumentLayers.cpp for the file-length ratchet. The rack
 * model itself (zones, layers, mixes, live routing) stays there; this TU
 * holds only the base-instrument note gate's outcome queues: lock-free
 * fixed-size entry rings like the live-layer routes, so the note paths
 * allocate nothing and take no lock.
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

#include "InstrumentLayers.h"

#include <algorithm>

#include "volume.h"

namespace lmms
{

namespace
{

bool validBaseKey(int key) { return key >= 0 && key < NumKeys; }

//! A MIDI velocity in the zones' velocity space (the track's base velocity is note volume 100).
int volumeOfVelocity(int velocity, int baseVelocity) { return velocity * DefaultVolume / std::max(1, baseVelocity); }

//! Direct base-instrument outcomes reuse the live routes' state bits: bit 0 = accepted, bits 1..5 =
//! channel code (0 = any, else MIDI channel + 1), bits 6..29 = sequence, bits 30..31 = state.
constexpr std::uint32_t BaseRouteStateShift = 30, BaseRouteAccepted = 1u, BaseRouteChannelShift = 1, BaseRouteChannelMask = 0x1Fu;
constexpr std::uint32_t BaseRouteSequenceShift = 6, BaseRouteSequenceMask = (1u << (BaseRouteStateShift - BaseRouteSequenceShift)) - 1u;
constexpr std::uint32_t BaseRouteStateMask = 3u << BaseRouteStateShift, BaseRouteWriting = 1u << BaseRouteStateShift;
constexpr std::uint32_t BaseRouteActive = 2u << BaseRouteStateShift, BaseRouteReading = 3u << BaseRouteStateShift;

//! The FIFO channel code for a MIDI channel: 0 (any) outside 0..15, else channel + 1.
int baseChannelCode(int channel) { return channel >= 0 && channel < 16 ? channel + 1 : 0; }

std::uint32_t baseRouteSequence(std::uint32_t route) { return (route >> BaseRouteSequenceShift) & BaseRouteSequenceMask; }

std::uint32_t baseRouteAge(std::uint32_t route, std::uint32_t nextSequence) { return (nextSequence - baseRouteSequence(route)) & BaseRouteSequenceMask; }

int baseRouteChannelCode(std::uint32_t route) { return static_cast<int>((route >> BaseRouteChannelShift) & BaseRouteChannelMask); }

//! A wildcard entry (code 0) matches any note-off, and a wildcard note-off matches any entry.
bool baseRouteMatches(std::uint32_t route, int channelCode)
{
	const int code = baseRouteChannelCode(route);
	return channelCode == 0 || code == 0 || code == channelCode;
}

//! Index of the oldest of the first @a count found routes, by modular age against @a nextSequence.
std::size_t oldestBaseRoute(const std::array<std::uint32_t, InstrumentLayers::MaxActiveBaseNotesPerKey>& found, std::size_t count,
	std::uint32_t nextSequence)
{
	std::size_t oldest = 0;
	for (std::size_t i = 1; i < count; ++i) { if (baseRouteAge(found[i], nextSequence) > baseRouteAge(found[oldest], nextSequence)) { oldest = i; } }
	return oldest;
}

} // namespace

auto InstrumentLayers::baseTakesNoteOn(int key, int velocity, std::atomic_bool* noteAccepted, int baseVelocity, int channel) -> bool
{
	if (!validBaseKey(key))
	{
		if (noteAccepted != nullptr) { noteAccepted->store(true, std::memory_order_release); }
		return true;
	}
	const bool plays = basePlays(key, volumeOfVelocity(velocity, baseVelocity));
	if (noteAccepted != nullptr)
	{
		noteAccepted->store(plays, std::memory_order_release);
		return plays;
	}
	// Direct (no clip handle): remember the outcome, in on-order, for this key's note-offs to pair with.
	admitBaseNoteOn(key, plays, baseChannelCode(channel));
	return plays;
}

auto InstrumentLayers::baseTakesNoteOff(int key, const std::atomic_bool* noteAccepted, int channel) -> bool
{
	if (!validBaseKey(key)) { return true; }
	if (noteAccepted != nullptr) { return noteAccepted->load(std::memory_order_acquire); }
	BaseKeyRoutes& routes = m_baseRoutes[static_cast<std::size_t>(key)];
	const int channelCode = baseChannelCode(channel);
	bool accepted = false;
	int entryChannelCode = 0;
	// Overflow outcomes are older note-ons than the pending ones, so their offs pair first - unless this
	// off names a channel whose own pending note it belongs to. No matching outcome: forward as before.
	if (takeOldestBaseNote(routes.overflow, channelCode, accepted, entryChannelCode)) { return accepted; }
	if (takeOldestBaseNote(routes.pending, channelCode, accepted, entryChannelCode)) { return accepted; }
	return true;
}

auto InstrumentLayers::rememberBaseNote(BaseNoteQueue& routes, bool accepted, int channelCode) -> bool
{
	const std::uint32_t payload = (static_cast<std::uint32_t>(channelCode) & BaseRouteChannelMask) << BaseRouteChannelShift
		| (accepted ? BaseRouteAccepted : 0u);
	for (std::atomic<std::uint32_t>& entry : routes.entries)
	{
		std::uint32_t expected = 0;
		if (!entry.compare_exchange_strong(expected, BaseRouteWriting, std::memory_order_acquire, std::memory_order_relaxed)) { continue; }
		const std::uint32_t sequence = routes.nextSequence.fetch_add(1, std::memory_order_relaxed) & BaseRouteSequenceMask;
		entry.store(BaseRouteActive | (sequence << BaseRouteSequenceShift) | payload, std::memory_order_release);
		return true;
	}
	return false;
}

auto InstrumentLayers::takeOldestBaseNote(BaseNoteQueue& routes, int channelCode, bool& accepted, int& entryChannelCode) -> bool
{
	for (;;)
	{
		std::array<std::atomic<std::uint32_t>*, MaxActiveBaseNotesPerKey> entries{};
		std::array<std::uint32_t, MaxActiveBaseNotesPerKey> found{};
		std::size_t count = 0;
		for (std::atomic<std::uint32_t>& entry : routes.entries)
		{
			const std::uint32_t route = entry.load(std::memory_order_acquire);
			if ((route & BaseRouteStateMask) == BaseRouteActive && baseRouteMatches(route, channelCode)) { entries[count] = &entry; found[count++] = route; }
		}
		if (count == 0) { return false; }
		const std::size_t oldest = oldestBaseRoute(found, count, routes.nextSequence.load(std::memory_order_relaxed));
		std::uint32_t expected = found[oldest];
		if (!entries[oldest]->compare_exchange_strong(expected, (expected & ~BaseRouteStateMask) | BaseRouteReading,
			std::memory_order_acquire, std::memory_order_relaxed)) { continue; }
		entries[oldest]->store(0, std::memory_order_release);
		accepted = (expected & BaseRouteAccepted) != 0;
		entryChannelCode = baseRouteChannelCode(expected);
		return true;
	}
}

void InstrumentLayers::admitBaseNoteOn(int key, bool accepted, int channelCode)
{
	BaseKeyRoutes& routes = m_baseRoutes[static_cast<std::size_t>(key)];
	for (;;)
	{
		if (rememberBaseNote(routes.pending, accepted, channelCode)) { return; }
		bool stolenAccepted = false;
		int stolenChannelCode = 0;
		// Full: steal the oldest pending outcome into the overflow FIFO, then retry for the freed slot.
		if (takeOldestBaseNote(routes.pending, 0, stolenAccepted, stolenChannelCode)) { appendOverflowBaseNote(routes, stolenAccepted, stolenChannelCode); }
	}
}

void InstrumentLayers::appendOverflowBaseNote(BaseKeyRoutes& routes, bool accepted, int channelCode)
{
	for (;;)
	{
		if (rememberBaseNote(routes.overflow, accepted, channelCode)) { return; }
		bool droppedAccepted = false;
		int droppedChannelCode = 0;
		// Both FIFOs full (256 pending outcomes for the key): the oldest overflow outcome is dropped.
		takeOldestBaseNote(routes.overflow, 0, droppedAccepted, droppedChannelCode);
	}
}

void InstrumentLayers::clearBaseRoutes()
{
	for (BaseKeyRoutes& routes : m_baseRoutes)
	{
		for (std::atomic<std::uint32_t>& entry : routes.pending.entries) { entry.store(0, std::memory_order_relaxed); }
		for (std::atomic<std::uint32_t>& entry : routes.overflow.entries) { entry.store(0, std::memory_order_relaxed); }
		routes.pending.nextSequence.store(0, std::memory_order_relaxed);
		routes.overflow.nextSequence.store(0, std::memory_order_relaxed);
	}
}

} // namespace lmms
