/*
 * TakeLaneLookup.cpp - the composite's tick lookup
 *
 * The render path asks which segment supplies a tick once per note, and the segment count is not bounded: lanes
 * are unbounded and a project load does not apply the per-lane budget. So the lookup is two binary searches over
 * data that is already ordered, and it allocates nothing. A loaded composite may overlap, which makes endTick
 * non-monotone; m_coverEnd (the running maximum of the ends) is what restores an ordered key to search.
 *
 * Copyright (c) 2026 Zene Studio contributors
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or modify it under
 * the terms of the GNU General Public License as published by the Free Software
 * Foundation; either version 2 of the License, or (at your option) any later
 * version.
 */

#include "TakeLane.h"

#include <algorithm>
#include <cstddef>
#include <limits>

namespace lmms
{

int TakeLaneModel::segmentIndexAt(int tick, int* probes) const
{
	int steps = 0;
	// The segments that start at or before the tick are a prefix of the ordered composite.
	const auto starts = std::partition_point(m_segments.begin(), m_segments.end(),
		[tick, &steps](const TakeLaneSegment& seg) { ++steps; return seg.beginTick <= tick; });
	// The first segment whose end passes the tick is where the running maximum of the ends first passes it.
	const auto covers = std::partition_point(m_coverEnd.begin(), m_coverEnd.end(),
		[tick, &steps](int coverEnd) { ++steps; return coverEnd <= tick; });
	if (probes != nullptr) { *probes = steps; }
	const auto index = covers - m_coverEnd.begin();
	return index < starts - m_segments.begin() ? static_cast<int>(index) : -1;
}

bool TakeLaneModel::laneInComposite(int laneIndex, int* probes) const
{
	int steps = 0;
	bool named = false;
	for (const TakeLaneSegment& seg : m_segments)
	{
		++steps;
		if (seg.laneIndex == laneIndex)
		{
			named = true;
			break;
		}
	}
	if (probes != nullptr) { *probes = steps; }
	return named;
}

void TakeLaneModel::reindexSegments()
{
	m_coverEnd.resize(m_segments.size());
	int reach = std::numeric_limits<int>::min();
	for (std::size_t i = 0; i < m_segments.size(); ++i)
	{
		reach = std::max(reach, m_segments[i].endTick);
		m_coverEnd[i] = reach;
	}
}

} // namespace lmms
