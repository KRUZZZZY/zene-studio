/*
 * InstrumentOutputBuses.cpp - 0.5.0 MX-114: a hosted instrument's extra audio
 *                             output buses, each routable to a mixer channel.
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

#include "InstrumentOutputBuses.h"

#include <algorithm>

#include <QDomDocument>
#include <QDomElement>

#include "AudioBus.h"
#include "AudioBusHandle.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "LatencyCompensation.h"
#include "Mixer.h"
#include "SampleFrame.h"

namespace lmms
{

#ifdef LMMS_TESTING
namespace
{

std::atomic<int> s_mixerIndexCacheHitsForTesting{0};
std::atomic<int> s_mixerIndexFallbacksForTesting{0};

} // namespace

LMMS_EXPORT void resetMixerIndexLookupCountsForTesting()
{
	s_mixerIndexCacheHitsForTesting.store(0, std::memory_order_relaxed);
	s_mixerIndexFallbacksForTesting.store(0, std::memory_order_relaxed);
}

LMMS_EXPORT auto mixerIndexCacheHitsForTesting() -> int
{
	return s_mixerIndexCacheHitsForTesting.load(std::memory_order_relaxed);
}

LMMS_EXPORT auto mixerIndexFallbacksForTesting() -> int
{
	return s_mixerIndexFallbacksForTesting.load(std::memory_order_relaxed);
}
#endif

//! One bus's route and the storage its audio passes through.
struct InstrumentOutputBuses::Slot
{
	std::atomic<int> channelId{-1};          //!< the persistent id of the target channel; -1 = not routed
	mutable std::atomic<int> cachedIndex{-1}; //!< the mixer index that id had last period
	std::vector<SampleFrame> block;          //!< one period, sized by prepareSlot
	LatencyCompensation delay;               //!< the target channel's PDC alignment
};

namespace
{

//! RAII for the audio engine's model-change guard (recursive; a no-op without an engine).
class ChangeGuard
{
public:
	ChangeGuard() : m_engine(Engine::audioEngine()) { if (m_engine != nullptr) { m_engine->requestChangeInModel(); } }
	~ChangeGuard() { if (m_engine != nullptr) { m_engine->doneChangeInModel(); } }
	ChangeGuard(const ChangeGuard&) = delete;
	auto operator=(const ChangeGuard&) -> ChangeGuard& = delete;

private:
	AudioEngine* m_engine;
};

//! Interleaves one bus out of the planar output: mono buses play on both sides.
void interleave(SampleFrame* dst, const float* left, const float* right, f_cnt_t frames)
{
	for (f_cnt_t f = 0; f < frames; ++f)
	{
		dst[f][0] = left[f];
		dst[f][1] = right[f];
	}
}

} // namespace

InstrumentOutputBuses::InstrumentOutputBuses() = default;

InstrumentOutputBuses::~InstrumentOutputBuses()
{
	setSourceLatencyFrames(0);  // MX-157: off the mixer's list before the buses go
}

auto InstrumentOutputBuses::latentList() -> std::vector<InstrumentOutputBuses*>&
{
	static std::vector<InstrumentOutputBuses*> list;
	return list;
}

void InstrumentOutputBuses::setSourceLatencyFrames(int frames)
{
	frames = std::max(0, frames);
	if ((frames > 0) == m_listed)
	{
		m_sourceLatency.store(frames, std::memory_order_relaxed);
		return;
	}
	// The mixer walks the list inside the render period, which holds the guard: it never sees it change.
	ChangeGuard guard;
	auto& list = latentList();
	if (frames > 0) { list.push_back(this); }
	else { list.erase(std::remove(list.begin(), list.end(), this), list.end()); }
	m_listed = frames > 0;
	m_sourceLatency.store(frames, std::memory_order_relaxed);
}

void InstrumentOutputBuses::setLayout(const std::vector<InstrumentOutputBus>& buses)
{
	const auto count = std::min<std::size_t>(buses.size(), MaxBuses);
	ChangeGuard guard;
	for (int bus = static_cast<int>(count); bus < busCount(); ++bus)
	{
		// A route loaded for a bus absent from the previous layout is retained for a future layout.
		if (routeOf(bus) >= 0) { storeRoute(bus, -1); }
	}
	m_layout.assign(buses.begin(), buses.begin() + static_cast<std::ptrdiff_t>(count));
}

auto InstrumentOutputBuses::bus(int index) const -> const InstrumentOutputBus*
{
	return index >= 0 && index < busCount() ? &m_layout[static_cast<std::size_t>(index)] : nullptr;
}

void InstrumentOutputBuses::prepareSlot(Slot& slot)
{
	const f_cnt_t frames = Engine::audioEngine() != nullptr ? Engine::audioEngine()->framesPerPeriod() : 0;
	if (frames == 0 || slot.block.size() == static_cast<std::size_t>(frames)) { return; }
	slot.block.assign(static_cast<std::size_t>(frames), SampleFrame{});
	slot.delay.init(frames);
}

void InstrumentOutputBuses::storeRoute(int bus, int channelId)
{
	auto& slot = m_slots[static_cast<std::size_t>(bus)];
	const f_cnt_t frames = Engine::audioEngine() != nullptr ? Engine::audioEngine()->framesPerPeriod() : 0;
	std::unique_ptr<Slot> prepared;
	// A route that changes (removed, or moved to another channel) starts from an empty delay line, so audio
	// buffered for the old route never emerges on the new one. Re-publishing the same channel keeps it.
	const bool routeChanged = slot != nullptr && slot->channelId.load(std::memory_order_relaxed) != channelId;
	if (slot == nullptr || routeChanged
		|| (channelId >= 0 && frames != 0 && slot->block.size() != static_cast<std::size_t>(frames)))
	{
		prepared = std::make_unique<Slot>();
		// Prepare detached storage before the guard; render readers only see it after publication.
		if (channelId >= 0) { prepareSlot(*prepared); }
	}
	ChangeGuard guard;
	if (prepared != nullptr) { slot = std::move(prepared); }
	slot->channelId.store(channelId, std::memory_order_release);
	slot->cachedIndex.store(-1, std::memory_order_relaxed);
}

auto InstrumentOutputBuses::activeInLayout(int bus) const -> bool
{
	return bus >= 0 && bus < busCount() && m_layout[static_cast<std::size_t>(bus)].firstChannel >= 0;
}

auto InstrumentOutputBuses::activate(int bus) -> bool
{
	return m_enable && m_enable(bus) && activeInLayout(bus);
}

auto InstrumentOutputBuses::deactivate(int bus) -> bool
{
	if (!m_disable || !m_disable(bus)) { return false; }
	return !activeInLayout(bus);
}

auto InstrumentOutputBuses::route(int bus, int channelId) -> bool
{
	if (bus < 1 || bus >= busCount()) { return false; }
	if (channelId >= 0 && !activeInLayout(bus) && !activate(bus)) { return false; }
	storeRoute(bus, channelId);
	return true;
}

auto InstrumentOutputBuses::activation() const -> Activation
{
	Activation state(m_layout.size(), false);
	for (int bus = 0; bus < busCount(); ++bus) { state[static_cast<std::size_t>(bus)] = activeInLayout(bus); }
	return state;
}

auto InstrumentOutputBuses::restoreActivation(const Activation& before) -> bool
{
	bool restored = true;
	// Highest first, so a host that keeps its tail buses together switches the tail off first.
	for (int bus = busCount() - 1; bus >= 1; --bus)
	{
		const bool wasActive = static_cast<std::size_t>(bus) < before.size() && before[static_cast<std::size_t>(bus)];
		if (wasActive || !activeInLayout(bus)) { continue; }
		if (!deactivate(bus)) { restored = false; }
	}
	return restored;
}

auto InstrumentOutputBuses::routeOf(int bus) const -> int
{
	if (bus < 0 || bus >= MaxBuses || m_slots[static_cast<std::size_t>(bus)] == nullptr) { return -1; }
	return m_slots[static_cast<std::size_t>(bus)]->channelId.load(std::memory_order_acquire);
}

auto InstrumentOutputBuses::routedCount() const -> int
{
	int count = 0;
	for (int bus = 1; bus < MaxBuses; ++bus) { count += routeOf(bus) >= 0 ? 1 : 0; }
	return count;
}

void InstrumentOutputBuses::clearRoutes()
{
	for (int bus = 1; bus < MaxBuses; ++bus)
	{
		if (routeOf(bus) >= 0) { storeRoute(bus, -1); }
	}
}

void InstrumentOutputBuses::saveSettings(QDomDocument& doc, QDomElement& parent) const
{
	if (routedCount() == 0) { return; }
	QDomElement element = doc.createElement(QStringLiteral("outputbuses"));
	for (int bus = 1; bus < MaxBuses; ++bus)
	{
		if (routeOf(bus) < 0) { continue; }
		QDomElement entry = doc.createElement(QStringLiteral("route"));
		entry.setAttribute(QStringLiteral("bus"), bus);
		entry.setAttribute(QStringLiteral("channel"), routeOf(bus));
		element.appendChild(entry);
	}
	parent.appendChild(element);
}

void InstrumentOutputBuses::loadSettings(const QDomElement& parent)
{
	clearRoutes();
	const QDomElement element = parent.firstChildElement(QStringLiteral("outputbuses"));
	for (QDomElement entry = element.firstChildElement(QStringLiteral("route")); !entry.isNull();
		entry = entry.nextSiblingElement(QStringLiteral("route")))
	{
		const int bus = entry.attribute(QStringLiteral("bus")).toInt();
		bool channelValid = false;
		const int channel = entry.attribute(QStringLiteral("channel"), QStringLiteral("-1")).toInt(&channelValid);
		if (bus < 1 || bus >= MaxBuses || !channelValid || channel < 0) { continue; }
		// Through route() when the layout already has the bus (it may need enabling); kept otherwise.
		if (!route(bus, channel)) { storeRoute(bus, channel); }
	}
}

auto InstrumentOutputBuses::mixerIndexOf(Slot& slot, int channelId) const -> int
{
	Mixer* mixer = Engine::mixer();
	if (mixer == nullptr) { return -1; }
	const int channels = static_cast<int>(mixer->numChannels());
	const int cached = slot.cachedIndex.load(std::memory_order_relaxed);
	if (cached >= 0 && cached < channels && mixer->mixerChannel(cached)->id() == channelId)
	{
#ifdef LMMS_TESTING
		s_mixerIndexCacheHitsForTesting.fetch_add(1, std::memory_order_relaxed);
#endif
		return cached;
	}
	// The master (index 0) is a valid target too; a linear scan of pointers, no allocation.
#ifdef LMMS_TESTING
	s_mixerIndexFallbacksForTesting.fetch_add(1, std::memory_order_relaxed);
#endif
	for (int i = 0; i < channels; ++i)
	{
		if (mixer->mixerChannel(i)->id() != channelId) { continue; }
		slot.cachedIndex.store(i, std::memory_order_relaxed);
		return i;
	}
	return -1;
}

auto InstrumentOutputBuses::routedIndex(int bus) -> int
{
	if (bus < 1 || bus >= busCount() || m_slots[static_cast<std::size_t>(bus)] == nullptr) { return -1; }
	if (m_layout[static_cast<std::size_t>(bus)].firstChannel < 0) { return -1; }  // inactive: it plays nothing
	Slot& slot = *m_slots[static_cast<std::size_t>(bus)];
	const int channelId = slot.channelId.load(std::memory_order_acquire);
	return channelId < 0 ? -1 : mixerIndexOf(slot, channelId);
}

auto InstrumentOutputBuses::routedBuffer(int bus, f_cnt_t frames) -> SampleFrame*
{
	if (bus < 1 || bus >= busCount() || m_slots[static_cast<std::size_t>(bus)] == nullptr) { return nullptr; }
	Slot& slot = *m_slots[static_cast<std::size_t>(bus)];
	if (slot.channelId.load(std::memory_order_acquire) < 0) { return nullptr; }
	return slot.block.size() == static_cast<std::size_t>(frames) ? slot.block.data() : nullptr;
}

auto InstrumentOutputBuses::trackGain(InstrumentTrack* track) -> float
{
	if (track == nullptr) { return 1.0f; }
	return track->isMuted() ? 0.0f : track->audioBusHandle()->gain();
}

void InstrumentOutputBuses::send(int bus, f_cnt_t frames, float gain)
{
	SampleFrame* block = routedBuffer(bus, frames);
	if (block == nullptr) { return; }
	Slot& slot = *m_slots[static_cast<std::size_t>(bus)];
	if (!(gain > 0.0f))  // muted, or silenced by a layer's mute/solo (NaN counts as silent)
	{
		slot.delay.advanceSilence(frames);
		return;
	}
	const int index = mixerIndexOf(slot, slot.channelId.load(std::memory_order_acquire));
	if (index < 0) { return; }
	Mixer* mixer = Engine::mixer();
	// MX-157: the bus is already as late as the instrument; only the rest of the alignment is added.
	slot.delay.setDelayFrames(mixer->channelInputLatency(static_cast<mix_ch_t>(index)) - sourceLatencyFrames());
	slot.delay.processInPlace(block, frames);
	if (gain != 1.0f)  // a layer's level; 1 stays bit-identical
	{
		for (f_cnt_t frame = 0; frame < frames; ++frame) { block[frame] *= gain; }
	}
	SampleFrame* pair = block;
	AudioBus audio{&pair, 1, frames};
	audio.updateAll();
	mixer->mixToChannel(audio, static_cast<mix_ch_t>(index));
}

void InstrumentOutputBuses::deliver(const float* const* channels, int channelCount, f_cnt_t frames, float gain)
{
	for (int bus = 1; bus < busCount(); ++bus)
	{
		const InstrumentOutputBus& layout = m_layout[static_cast<std::size_t>(bus)];
		SampleFrame* block = routedBuffer(bus, frames);
		if (block == nullptr || layout.firstChannel < 0 || layout.firstChannel >= channelCount) { continue; }
		const int right = layout.channels > 1 && layout.firstChannel + 1 < channelCount
			? layout.firstChannel + 1 : layout.firstChannel;
		interleave(block, channels[layout.firstChannel], channels[right], frames);
		send(bus, frames, gain);
	}
}

} // namespace lmms
