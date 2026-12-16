/*
 * TakeLaneLookup.cpp - the composite's tick lookup
 *
 * The render path asks which segment supplies a tick once per note, and the segment count is not bounded: lanes
 * are unbounded and a project load does not apply the per-lane budget. So the lookup is two binary searches over
 * data that is already ordered, and it allocates nothing. A loaded composite may overlap, which makes endTick
 * non-monotone; m_coverEnd (the running maximum of the ends) is what restores an ordered key to search.
 *
 * The render path also asks whether the composite names a take's lane at all (laneInComposite, the admission a
 * MUTED take needs to be scheduled), once per clip it schedules - not once per call, so it has to stay cheap too.
 * m_lanesInComposite is the composite's lane set, ordered and deduplicated by reindexSegments(), so that question
 * is a binary search over the lanes instead of a walk of the segments (cluster new-p12-220).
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
	// The composite's lane set is ordered, so membership is a binary search, not a walk of the segments.
	const auto named = std::partition_point(m_lanesInComposite.begin(), m_lanesInComposite.end(),
		[laneIndex, &steps](int lane) { ++steps; return lane < laneIndex; });
	if (probes != nullptr) { *probes = steps; }
	return named != m_lanesInComposite.end() && *named == laneIndex;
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
	// The lanes the composite names, once each: laneInComposite() answers the render thread from this.
	m_lanesInComposite.resize(m_segments.size());
	std::size_t named = 0;
	for (const TakeLaneSegment& seg : m_segments) { m_lanesInComposite[named++] = seg.laneIndex; }
	std::sort(m_lanesInComposite.begin(), m_lanesInComposite.end());
	m_lanesInComposite.erase(std::unique(m_lanesInComposite.begin(), m_lanesInComposite.end()),
		m_lanesInComposite.end());
}

} // namespace lmms
