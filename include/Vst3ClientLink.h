/*
 * Vst3ClientLink.h - the transport between a VST3 host instance and its client
 *                    process (out-of-process VST3 hosting, stage 1)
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

#ifndef LMMS_VST3_CLIENT_LINK_H
#define LMMS_VST3_CLIENT_LINK_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

/*! The shared-memory transport between ONE VST3 instance and its client.
 *
 *  WHO WRITES WHAT. The host writes a period's input planes, parameter values,
 *  MIDI events and transport state into one of two slots and then publishes the
 *  period number in `request` (release). The client reads that slot, processes
 *  it, writes its output planes and the parameter values the plug-in ended up
 *  with back into the SAME slot, and publishes the period number in `ready`
 *  (release). The host reads the previous period's output from the other slot.
 *
 *  WHY TWO SLOTS AND NO WAIT. This is a single-producer/single-consumer
 *  double buffer, so the host's audio thread never waits for the client at all:
 *  it publishes a period and renders the newest period the client has finished,
 *  which is a pipeline of exactly one period. Nothing on the audio thread
 *  allocates, takes a lock, waits, or does I/O: one memcpy per plane and two
 *  relaxed atomic stores are the whole cost outside the copies. The price of
 *  the pipeline is one period of latency, which the effect reports through the
 *  existing latency/PDC path.
 *
 *  THE PUBLICATION SEQUENCE IS THE CLOCK (protocol 2). `request` counts the
 *  periods the host has PUBLISHED, and it is gap-free: the host publishes
 *  `request + 1` only when the slot that request will live in is free, i.e.
 *  when the client has finished the period that occupied it two publishes
 *  earlier. A period the host cannot publish is NOT counted - both counters are
 *  left alone, so a client that is late finds the same request waiting for it
 *  and catches up on its own. (Protocol 1 counted the host's audio calls
 *  instead; a client two periods behind made every later call advance that
 *  count without publishing, `ready` could never reach it again, and the
 *  instance stayed silent for good.) `ready` counts the periods the client has
 *  finished; the host delivers the newest of them exactly once, from
 *  `ready % 2`, and `overruns` counts the calls that published nothing.
 *
 *  MIDI OUT. A plug-in that generates notes writes them into its block's output
 *  event list; the client copies that list into the slot it just finished
 *  (`outputEventCount`/`outputEvents`) before it publishes `ready`, so the host
 *  reads the events together with the period they belong to, with their frame
 *  offsets inside it. A list that does not fit the slot is truncated and
 *  `outputEventsDropped` counts what was lost - never a silent loss.
 *
 *  The layout is fixed and versioned, and it is plain POD so a compiler change
 *  on one side can never move a field the other side reads: every field is at
 *  an offset computed below, and `kProtocolVersion` names the layout.
 *
 *  This header is deliberately Qt-free and C++-only: it is compiled into the
 *  host module (Qt) and into the client executable (also Qt, but the transport
 *  must not depend on it).
 */
namespace lmms::vst3::link
{

//! Bumped whenever the layout below changes in a way the other side cannot read.
inline constexpr std::uint32_t kProtocolVersion = 2;

//! MIDI events one period can carry. A period with more is refused, not grown.
inline constexpr std::uint32_t kMaxMidiEventsPerSlot = 64;

//! What the client says it is doing. Written once per state change.
enum class Status : std::uint32_t
{
	Starting = 0, //!< attached, module not loaded yet
	Running = 1,  //!< the plug-in is loaded, prepared and can process
	Failed = 2,   //!< could not start; `error` says why
	Stopped = 3   //!< leaving on the host's request
};

//! One MIDI event, as the client pushes it into the plug-in's own queue.
struct MidiEvent
{
	std::uint32_t type = 0;      //!< lmms::MidiEventTypes (0x80 .. 0xEF)
	std::uint32_t channel = 0;   //!< 0 .. 15
	std::uint32_t data0 = 0;     //!< note key / controller number
	std::uint32_t data1 = 0;     //!< note velocity / controller value
	std::int32_t frameOffset = 0; //!< frames from the start of the block
};

//! The fixed header of one period slot.
struct Slot
{
	std::uint32_t frames = 0;       //!< frames this period carries
	std::uint32_t inChannels = 0;   //!< input planes present
	std::uint32_t outChannels = 0;  //!< output planes present
	std::uint32_t paramCount = 0;   //!< parameter values present
	std::uint32_t eventCount = 0;   //!< MIDI events present
	std::uint32_t playing = 0;      //!< transport is playing
	double tempo = 0.0;             //!< the song's tempo, for a plug-in that follows it
	MidiEvent events[kMaxMidiEventsPerSlot]{};        //!< notes INTO the plug-in
	//! The events the plug-in produced for this period (protocol 2). The client
	//! writes the count last, before its release store of `ready`.
	std::uint32_t outputEventCount = 0;
	MidiEvent outputEvents[kMaxMidiEventsPerSlot]{};  //!< notes OUT of the plug-in
};

//! The block header: the geometry (written once before the client starts), the
//! two period counters, the client's status and the diagnostics it reports.
struct Shared
{
	std::uint32_t version = kProtocolVersion;
	std::uint32_t sampleRate = 0;
	std::uint32_t framesPerPeriod = 0;
	std::uint32_t inChannels = 0;
	std::uint32_t outChannels = 0;
	std::uint32_t paramCount = 0;

	//! The newest period the host published (release by the host). Gap-free: it
	//! counts publications, not audio calls (see the header comment).
	std::atomic<std::uint32_t> request{0};
	//! The last period the client finished (release by the client).
	std::atomic<std::uint32_t> ready{0};
	//! The client's Status, as its integer value.
	std::atomic<std::uint32_t> status{static_cast<std::uint32_t>(Status::Starting)};
	//! Set by the host to ask the client to leave.
	std::atomic<std::uint32_t> quit{0};
	//! Periods the host rendered as silence because the client was behind.
	std::atomic<std::uint32_t> overruns{0};
	//! The plug-in's own latency in frames, published by the client after prepare.
	std::atomic<std::uint32_t> latency{0};
	//! 1 once the client has published parameter values at least once.
	std::atomic<std::uint32_t> paramsKnown{0};
	//! Output events the plug-in produced that did not fit a slot (diagnostics).
	std::atomic<std::uint32_t> outputEventsDropped{0};
	//! The reason a client failed to start. Written once, before `status` says Failed.
	char error[256]{};
};

//! The header of the segment that carries the initial state (see initBlob()):
//! the parameter ids both sides must agree on, then the two state chunks.
struct InitHeader
{
	std::uint32_t version = kProtocolVersion;
	std::uint32_t paramCount = 0;
	std::uint32_t componentStateBytes = 0;
	std::uint32_t controllerStateBytes = 0;
};

namespace detail
{
inline constexpr std::size_t align64(std::size_t bytes) { return (bytes + 63u) & ~std::size_t{63}; }
} // namespace detail

//! The offset of the shared header (page aligned: the mapping starts there).
inline constexpr std::size_t kSharedOffset = 0;
//! The offset of the first slot's header.
inline constexpr std::size_t kSlot0Offset = detail::align64(sizeof(Shared));
//! The distance between the two slot headers.
inline constexpr std::size_t kSlotStride = detail::align64(sizeof(Slot));
//! Where the first slot's float area starts.
inline constexpr std::size_t kFloatsOffset = kSlot0Offset + 2 * kSlotStride;

//! Floats one slot carries: its input planes, its output planes, its parameters.
inline auto slotFloats(const Shared& shared) -> std::size_t
{
	return (static_cast<std::size_t>(shared.inChannels) + shared.outChannels)
			* shared.framesPerPeriod
		+ shared.paramCount;
}

//! Bytes the whole block needs for a geometry.
inline auto blockBytes(const Shared& shared) -> std::size_t
{
	return kFloatsOffset + 2 * slotFloats(shared) * sizeof(float);
}

//! The slot header at `index` (0 or 1) of a mapped block.
inline auto slotAt(unsigned char* base, std::uint32_t index) -> Slot*
{
	return reinterpret_cast<Slot*>(base + kSlot0Offset + static_cast<std::size_t>(index) * kSlotStride);
}

//! The float area of the slot at `index`: input planes, then output planes,
//! then the parameter values.
inline auto slotFloatsAt(unsigned char* base, const Shared& shared, std::uint32_t index) -> float*
{
	return reinterpret_cast<float*>(base + kFloatsOffset
		+ static_cast<std::size_t>(index) * slotFloats(shared) * sizeof(float));
}

//! The input plane `channel` of a slot's float area.
inline auto inputPlane(float* floats, const Shared& shared, std::uint32_t channel) -> float*
{
	return floats + static_cast<std::size_t>(channel) * shared.framesPerPeriod;
}

//! The output plane `channel` of a slot's float area.
inline auto outputPlane(float* floats, const Shared& shared, std::uint32_t channel) -> float*
{
	return floats + (static_cast<std::size_t>(shared.inChannels) + channel) * shared.framesPerPeriod;
}

//! The parameter values of a slot's float area.
inline auto parametersOf(float* floats, const Shared& shared) -> float*
{
	return floats + (static_cast<std::size_t>(shared.inChannels) + shared.outChannels)
		* shared.framesPerPeriod;
}

//! Bytes the init segment needs for `paramCount` ids and two state chunks.
inline auto initBytes(std::uint32_t paramCount, std::size_t componentBytes, std::size_t controllerBytes) -> std::size_t
{
	return detail::align64(sizeof(InitHeader))
		+ static_cast<std::size_t>(paramCount) * sizeof(std::uint32_t)
		+ componentBytes + controllerBytes;
}

//! The parameter ids the init segment carries.
inline auto initIds(unsigned char* base) -> std::uint32_t*
{
	return reinterpret_cast<std::uint32_t*>(base + detail::align64(sizeof(InitHeader)));
}

//! The component state chunk the init segment carries.
inline auto initComponentState(unsigned char* base) -> unsigned char*
{
	const auto* header = reinterpret_cast<const InitHeader*>(base);
	return base + detail::align64(sizeof(InitHeader))
		+ static_cast<std::size_t>(header->paramCount) * sizeof(std::uint32_t);
}

//! The controller state chunk the init segment carries.
inline auto initControllerState(unsigned char* base) -> unsigned char*
{
	const auto* header = reinterpret_cast<const InitHeader*>(base);
	return initComponentState(base) + header->componentStateBytes;
}

static_assert(std::atomic<std::uint32_t>::is_always_lock_free,
	"the VST3 client link's counters must be lock free: they are read on the audio thread");

} // namespace lmms::vst3::link

#endif // LMMS_VST3_CLIENT_LINK_H
