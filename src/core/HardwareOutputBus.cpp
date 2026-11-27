/*
 * HardwareOutputBus.cpp - the device's output channels beyond the master: what each hardware output carries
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

#include "HardwareOutputBus.h"

#include <algorithm>

namespace lmms
{

namespace
{

/*! The channels a route leaves on the bus: its last channel plus one, and none when it carried no frame.
 *  `used` is "the channels written, plus one" (HardwareOutputBus.h), and what active() - the device feed's
 *  choice of path - and the next swap()'s clearing read, so a route that writes nothing records nothing.
 *  Realtime: a comparison and an addition, as the assignment it replaces. */
inline int channelsRecorded(f_cnt_t count, int channel) noexcept
{
	return count > 0 ? channel + 1 : 0;
}

} // namespace

void HardwareOutputBus::init(f_cnt_t frames)
{
	m_frames = std::max<f_cnt_t>(frames, 1);
	for (Side& side : m_sides)
	{
		side.data.assign(static_cast<std::size_t>(MaxChannels) * m_frames, 0.f);
		side.mono.assign(m_frames, 0.f);
		side.used = 0;
		side.master = Placement{};
	}
	m_write = 0;
}

void HardwareOutputBus::swap() noexcept
{
	m_write = 1 - m_write;
	Side& side = m_sides[m_write];
	std::fill_n(side.data.begin(), static_cast<std::size_t>(side.used) * m_frames, 0.f);
	std::fill(side.mono.begin(), side.mono.end(), 0.f);
	side.used = 0;
	side.master = Placement{};
}

void HardwareOutputBus::add(int start, int width, const SampleFrame* src, f_cnt_t frames, float gain) noexcept
{
	Side& side = m_sides[m_write];
	if (src == nullptr || start < 0 || side.data.empty()) { return; }
	const f_cnt_t count = std::min(frames, m_frames);
	const int sides = width == 1 ? 1 : 2;
	// A route that does not fit entirely inside the bus is dropped whole, before any channel is written.
	// Overflow-safe: start + sides could overflow for a start near INT_MAX.
	if (start > MaxChannels - sides) { return; }
	// A one-channel device plays the downmix of every route. Each route contributes the average of its
	// pair - for width 1 the same value its plane gets - so overlapping routes do not average each
	// other, and a mono route keeps the level it was written at.
	float* mono = side.mono.data();
	for (f_cnt_t f = 0; f < count; ++f) { mono[f] += gain * 0.5f * (src[f][0] + src[f][1]); }
	for (int s = 0; s < sides; ++s)
	{
		const int channel = start + s;
		float* plane = side.data.data() + static_cast<std::size_t>(channel) * m_frames;
		for (f_cnt_t f = 0; f < count; ++f)
		{
			plane[f] += gain * (sides == 1 ? 0.5f * (src[f][0] + src[f][1]) : src[f][s]);
		}
		side.used = std::max(side.used, channelsRecorded(count, channel));
	}
}

void HardwareOutputBus::addPlane(int channel, const float* src, f_cnt_t frames, float gain, const float* gains) noexcept
{
	Side& side = m_sides[m_write];
	if (src == nullptr || channel < 0 || channel >= MaxChannels || side.data.empty()) { return; }
	const f_cnt_t count = std::min(frames, m_frames);
	float* plane = side.data.data() + static_cast<std::size_t>(channel) * m_frames;
	float* mono = side.mono.data();
	for (f_cnt_t f = 0; f < count; ++f)
	{
		const float sample = src[f] * gain * (gains != nullptr ? gains[f] : 1.f);
		plane[f] += sample;
		mono[f] += sample;
	}
	side.used = std::max(side.used, channelsRecorded(count, channel));
}

bool HardwareOutputBus::active() const noexcept
{
	const Side& side = readSide();
	return side.used > 0 || !(side.master == Placement{});
}

float HardwareOutputBus::sample(int channel, f_cnt_t frame, const SampleFrame& master) const noexcept
{
	// A frame outside the period is no audio: silence, not the next channel's plane or past the storage.
	if (frame < 0 || frame >= m_frames) { return 0.f; }
	const Side& side = readSide();
	float value = channel >= 0 && channel < side.used ? side.data[static_cast<std::size_t>(channel) * m_frames + frame] : 0.f;
	const Placement& at = side.master;
	if (at.start < 0 || channel < at.start || channel >= at.start + at.width) { return value; }
	return value + (at.width == 1 ? 0.5f * (master[0] + master[1]) : master[channel - at.start]);
}

float HardwareOutputBus::monoSample(f_cnt_t frame, const SampleFrame& master) const noexcept
{
	if (frame < 0 || frame >= m_frames) { return 0.f; }
	const Side& side = readSide();
	const float value = side.mono.empty() ? 0.f : side.mono[static_cast<std::size_t>(frame)];
	return value + (side.master.start == 0 ? master.average() : 0.f);
}

int HardwareOutputBus::channelsInUse() const noexcept
{
	const Side& side = readSide();
	const int master = side.master.start < 0 ? 0 : side.master.start + side.master.width;
	return std::max(side.used, master);
}

} // namespace lmms
