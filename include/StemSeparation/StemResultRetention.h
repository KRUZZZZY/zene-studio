/*
 * StemResultRetention.h - the bound on the finished stem buffers a job manager keeps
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

#ifndef LMMS_STEM_RESULT_RETENTION_H
#define LMMS_STEM_RESULT_RETENTION_H

#include <QHash>

#include <memory>

#include "StemSeparation/StemJobManager.h"
#include "StemSeparation/StemTypes.h"
#include "lmms_export.h"

namespace lmms
{

/*! The bytes a finished job's result holds: the frame counts of its four stem
 *  buffers times sizeof(SampleFrame), because a SampleBuffer IS the interleaved
 *  stereo stream (SampleBuffer.h; SampleFrame.h - the frame is two samples with
 *  no padding). A released, empty or not-yet-filled result counts as zero. */
LMMS_EXPORT qint64 stemResultBytes(const StemSet& stems);

/*! Gives back the stem buffers of the finished jobs that are outside the two
 *  retention bounds - StemJobManager::MaxRetainedResults and
 *  StemJobManager::DefaultResultRetentionBytes - newest job id first, and never
 *  @a keepJobId's own (the job whose result was just stored by the worker).
 *
 *  Jobs and their states stay: only the audio goes, so a swept job still answers
 *  state(), progress(), error() and quality(), and result() returns an empty
 *  StemSet for it. @a jobs is the manager's own map and the caller holds the
 *  manager's mutex, which is the same lock result() takes, so a reader never sees
 *  half a sweep.
 *
 *  In its own translation unit for the reason ControlStemWav.cpp has one: the
 *  file-length ratchet reads a file as a unit, and this is a self-contained job.
 */
LMMS_EXPORT void pruneStemResults(QHash<int, std::shared_ptr<StemJobManager::Job>>& jobs, int keepJobId);

} // namespace lmms

#endif // LMMS_STEM_RESULT_RETENTION_H
