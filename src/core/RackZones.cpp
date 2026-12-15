/*
 * RackZones.cpp - a rack's key zones and velocity zones: MIDI key ranges and
 *                 velocity ranges mapped to one of the rack's chains.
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

#include "RackZones.h"

#include <algorithm>
#include <cstddef>

#include <QDomDocument>

#include "AudioEngine.h"
#include "Engine.h"
#include "PathUtil.h"
#include "SampleBuffer.h"
#include "SampleDecoder.h"

namespace lmms
{

namespace
{

//! Both bounds inside the engine's range, and low <= high. One definition for
//! the key range and the velocity range, so the two cannot disagree about what
//! "a range" means.
bool isValidRange(int low, int high, int minimum, int maximum)
{
	if (low < minimum) { return false; }
	if (high > maximum) { return false; }
	return low <= high;
}

bool readIntAttribute(const QDomElement& element, const QString& name, int fallback, int& value)
{
	bool converted = false;
	value = element.attribute(name, QString::number(fallback)).toInt(&converted);
	return converted;
}

} // namespace

bool isValidRackZone(const RackZone& zone, int chainCount)
{
	if (!isValidRange(zone.lowKey, zone.highKey, RackZoneMinKey, RackZoneMaxKey)) { return false; }
	if (!isValidRange(zone.lowVelocity, zone.highVelocity, RackZoneMinVelocity,
			RackZoneMaxVelocity))
	{
		return false;
	}
	// A zone that names a chain the rack does not have is refused rather than
	// stored: a stored one could only ever fail to route, or - worse - route a
	// chain nobody asked for.
	if (zone.chain < 0) { return false; }
	return zone.chain < chainCount;
}

bool loadRackZoneSample(RackZone& zone)
{
	if (zone.loaded != nullptr) { return true; }
	if (zone.sample.isEmpty()) { return false; }
	// SampleDecoder directly, not SampleBuffer::fromFile: that one shows a message box on a failure,
	// and a zone whose file is missing is reported (sample_loaded false), not a dialog.
	auto decoded = SampleDecoder::decode(PathUtil::toAbsolute(zone.sample));
	if (!decoded || decoded->data.empty()) { return false; }
	zone.loaded = std::make_shared<const SampleBuffer>(std::move(decoded->data), decoded->sampleRate,
		PathUtil::toShortestRelative(zone.sample));
	return true;
}

void RackZones::edit(const std::function<void()>& change)
{
	// The audio workers resolve notes against this list (RackZoneFeed.h): a change waits for the period
	// boundary, as every other rack topology edit does. The guard is recursive, so a caller already
	// inside it (Rack::loadSettings) nests. The RAII guard releases the model-change guard even when
	// the change or the hook throws, so an exception cannot leave workers blocked.
	AudioEngine* engine = Engine::audioEngine();
	const auto guard = engine != nullptr ? engine->requestChangesGuard() : AudioEngine::RequestChangesGuard{};
	change();
	if (m_changed) { m_changed(); }
}

auto RackZones::zoneCount() const -> int
{
	return static_cast<int>(m_zones.size());
}

auto RackZones::zone(int index) const -> const RackZone*
{
	if (index < 0 || index >= zoneCount()) { return nullptr; }
	return &m_zones[static_cast<std::size_t>(index)];
}

auto RackZones::addZone(const RackZone& zone, const std::function<void()>& alongside) -> int
{
	RackZone loaded = zone;
	loadRackZoneSample(loaded);  // before the guard: the render never waits on a file
	edit([this, &loaded, &alongside]
	{
		m_zones.push_back(std::move(loaded));
		if (alongside) { alongside(); }
	});
	return zoneCount() - 1;
}

auto RackZones::insertZone(int index, const RackZone& zone) -> bool
{
	if (index < 0) { return false; }
	if (index > zoneCount()) { return false; }
	RackZone loaded = zone;
	loadRackZoneSample(loaded);
	edit([this, index, &loaded] { m_zones.insert(m_zones.begin() + index, std::move(loaded)); });
	return true;
}

auto RackZones::removeZone(int index) -> bool
{
	if (zone(index) == nullptr) { return false; }
	edit([this, index] { m_zones.erase(m_zones.begin() + index); });
	return true;
}

auto RackZones::resolve(int key, int velocity) const -> int
{
	// First match wins, in the order the zones were added - see the header.
	for (std::size_t i = 0; i < m_zones.size(); ++i)
	{
		const RackZone& candidate = m_zones[i];
		if (key < candidate.lowKey) { continue; }
		if (key > candidate.highKey) { continue; }
		if (velocity < candidate.lowVelocity) { continue; }
		if (velocity > candidate.highVelocity) { continue; }
		return static_cast<int>(i);
	}
	return -1;
}

void RackZones::assign(std::vector<RackZone> zones, const std::function<void()>& alongside)
{
	for (RackZone& zone : zones) { loadRackZoneSample(zone); }  // decoded before the guard, as addZone does
	edit([this, &zones, &alongside]
	{
		m_zones.swap(zones);
		if (alongside) { alongside(); }
	});
}

auto RackZones::matchMask(int key, int velocity) const -> std::uint64_t
{
	std::uint64_t mask = 0;
	for (const RackZone& candidate : m_zones)
	{
		const bool keyIn = key >= candidate.lowKey && key <= candidate.highKey;
		const bool velocityIn = velocity >= candidate.lowVelocity && velocity <= candidate.highVelocity;
		if (keyIn && velocityIn && candidate.chain >= 0 && candidate.chain < 64)
		{
			mask |= std::uint64_t{1} << candidate.chain;
		}
	}
	return mask;
}

void RackZones::clear()
{
	if (m_zones.empty()) { return; }
	edit([this] { m_zones.clear(); });
}

void RackZones::reindexChains(int removedIndex)
{
	if (m_zones.empty() || removedIndex < 1) { return; }
	edit([this, removedIndex] {
		std::vector<RackZone> kept;
		kept.reserve(m_zones.size());
		for (const RackZone& zone : m_zones)
		{
			// A zone on the chain that is gone can only fail to route now, so it
			// is dropped rather than left naming an index that means something else.
			if (zone.chain == removedIndex) { continue; }
			RackZone moved = zone;
			if (moved.chain > removedIndex) { --moved.chain; }
			kept.push_back(std::move(moved));
		}
		m_zones.swap(kept);
	});
}

void RackZones::saveSettings(QDomDocument& doc, QDomElement& rackElement) const
{
	for (const RackZone& zone : m_zones)
	{
		QDomElement zoneElement = doc.createElement(QStringLiteral("zone"));
		zoneElement.setAttribute(QStringLiteral("low_key"), zone.lowKey);
		zoneElement.setAttribute(QStringLiteral("high_key"), zone.highKey);
		zoneElement.setAttribute(QStringLiteral("low_velocity"), zone.lowVelocity);
		zoneElement.setAttribute(QStringLiteral("high_velocity"), zone.highVelocity);
		zoneElement.setAttribute(QStringLiteral("chain"), zone.chain);
		// Written only when the zone has one, so a project that never names a
		// sample does not grow an empty attribute it never carried.
		// A zone whose sample LOADED is written by the reference the engine stores for it
		// (loadRackZoneSample: PathUtil::toShortestRelative, as every sample owner stores
		// one), never by a `local:` reference: that one resolves against whichever file
		// the document is read from, so a copy written elsewhere - render.stems' temporary
		// snapshot, a save-as into another folder - lost the sample (cluster new-p17-28).
		// A reference that did not load is kept exactly as it was read.
		if (!zone.sample.isEmpty())
		{
			zoneElement.setAttribute(QStringLiteral("sample"),
				zone.loaded != nullptr ? zone.loaded->audioFile() : zone.sample);
		}
		rackElement.appendChild(zoneElement);
	}
}

void RackZones::loadSettings(const QDomElement& rackElement, int chainCount)
{
	std::vector<RackZone> read;
	for (QDomElement zoneElement = rackElement.firstChildElement(QStringLiteral("zone"));
		!zoneElement.isNull();
		zoneElement = zoneElement.nextSiblingElement(QStringLiteral("zone")))
	{
		RackZone zone;
		if (!readIntAttribute(zoneElement, QStringLiteral("low_key"), RackZoneMinKey, zone.lowKey))
		{
			continue;
		}
		if (!readIntAttribute(zoneElement, QStringLiteral("high_key"), RackZoneMaxKey, zone.highKey))
		{
			continue;
		}
		if (!readIntAttribute(zoneElement, QStringLiteral("low_velocity"), RackZoneMinVelocity,
				zone.lowVelocity))
		{
			continue;
		}
		if (!readIntAttribute(zoneElement, QStringLiteral("high_velocity"), RackZoneMaxVelocity,
				zone.highVelocity))
		{
			continue;
		}
		if (!readIntAttribute(zoneElement, QStringLiteral("chain"), 0, zone.chain)) { continue; }
		if (!isValidRackZone(zone, chainCount)) { continue; }
		zone.sample = zoneElement.attribute(QStringLiteral("sample"));
		loadRackZoneSample(zone);  // a missing file keeps its reference (saved back unchanged)
		read.push_back(std::move(zone));
	}
	// One swap under the guard: a reload never accumulates and never leaves a half-read list to a worker.
	edit([this, &read] { m_zones.swap(read); });
}

} // namespace lmms
