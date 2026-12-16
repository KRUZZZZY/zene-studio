/*
 * Vst3ChunkProbeState.h - the state layout of tests/data/vst3-chunk-probe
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

#ifndef LMMS_TEST_VST3_CHUNK_PROBE_STATE_H
#define LMMS_TEST_VST3_CHUNK_PROBE_STATE_H

#include <cstdint>

namespace lmms::vst3::chunkprobe
{

/*! Mirrors ProbeState in tests/data/vst3-chunk-probe/vst3-chunk-probe.cpp: the
 *  plug-in's own account of the calls it was given and of the transport the
 *  host reported with them, saved through IComponent::getState and read back
 *  through HostedPlugin::saveState(). Every member is 4 or 8 bytes wide, so
 *  both sides see the same offsets; the last four bytes of the blob are the
 *  alignment padding the 8-byte members leave, which the fixture zeroes.
 *
 *  The host-level test (Vst3ChunkProbeTest) and the product-level one
 *  (Vst3EffectIntegrationTest) read this blob through this header, so the
 *  layout has one mirror rather than one per test.
 */
struct ProbeState
{
	std::int32_t magic;
	std::int32_t version;
	std::int64_t projectTimeFirst;   //!< context.projectTimeSamples of the first call since setActive
	std::int64_t projectTimeLast;    //!< ... and of the most recent one
	std::int64_t continousTimeFirst; //!< context.continousTimeSamples, the same two calls
	std::int64_t continousTimeLast;
	float gain;
	std::int32_t declaredMaxBlock;  //!< what setupProcessing() declared
	std::int32_t blocks;            //!< process() calls since setActive(true)
	std::int32_t framesProcessed;   //!< frames those calls asked for, in total
	std::int32_t maxBlock;          //!< largest numSamples seen
	std::int32_t oversizedCalls;    //!< calls with numSamples > declaredMaxBlock
	std::int32_t recordedCount;     //!< entries of `recorded` that are valid
	std::int32_t contextStateFirst; //!< context.state of the first call since setActive
	std::int32_t contextStateLast;  //!< ... and of the most recent one
	std::int32_t recorded[16];
};
static_assert(sizeof(ProbeState) == 144, "the state layout in the fixture changed");

constexpr std::int32_t ProbeStateMagic = 0x43484E4B; // 'CHNK'
constexpr std::int32_t ProbeStateVersion = 2;
constexpr std::int32_t MaxRecorded = 16;

} // namespace lmms::vst3::chunkprobe

#endif // LMMS_TEST_VST3_CHUNK_PROBE_STATE_H
