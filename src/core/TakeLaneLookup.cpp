/*
 * TakeLaneLookup.cpp - the composite's tick lookup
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

#include <cstddef>

namespace lmms
{

int TakeLaneModel::segmentIndexAt(int tick, int* probes) const
{
	int steps = 0;
	int found = -1;
	for (std::size_t i = 0; i < m_segments.size(); ++i)
	{
		++steps;
		const TakeLaneSegment& seg = m_segments[i];
		if (tick < seg.beginTick) { break; }
		if (tick >= seg.endTick) { continue; }
		found = static_cast<int>(i);
		break;
	}
	if (probes != nullptr) { *probes = steps; }
	return found;
}

} // namespace lmms
