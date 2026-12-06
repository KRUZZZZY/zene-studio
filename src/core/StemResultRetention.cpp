/*
 * StemResultRetention.cpp - the bound on the finished stem buffers a job manager keeps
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

#include "StemSeparation/StemResultRetention.h"

#include <algorithm>
#include <functional>

#include <QList>

#include "SampleBuffer.h"
#include "SampleFrame.h"

namespace lmms
{

qint64 stemResultBytes(const StemSet& stems)
{
	qint64 bytes = 0;
	for (const auto& stem : stems)
	{
		if (stem != nullptr)
		{
			bytes += static_cast<qint64>(stem->size()) * static_cast<qint64>(sizeof(SampleFrame));
		}
	}
	return bytes;
}




void pruneStemResults(QHash<int, std::shared_ptr<StemJobManager::Job>>& jobs, int keepJobId)
{
	// Newest first: the newest result is the one a caller is about to collect.
	QList<int> ids = jobs.keys();
	std::sort(ids.begin(), ids.end(), std::greater<int>());
	int kept = 0;
	qint64 retained = 0;
	for (const int id : ids)
	{
		StemSet& stems = jobs.value(id)->stems;
		const qint64 bytes = stemResultBytes(stems);
		if (bytes == 0) { continue; }  // no result yet, or already given back
		const bool fits = kept < StemJobManager::MaxRetainedResults
			&& retained + bytes <= StemJobManager::DefaultResultRetentionBytes;
		if (id == keepJobId || fits)
		{
			++kept;
			retained += bytes;
			continue;
		}
		stems = StemSet{};
	}
}

} // namespace lmms
