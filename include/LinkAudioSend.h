/*
 * LinkAudioSend.h - the audio thread's copy of the master's frames into the TX ring
 *                   (include/LinkAudioStream.h, docs/LINK-AUDIO.md).
 *
 * The ring takes what fits and says how much it took (AudioRing::write), so a chunk of a
 * period may be accepted in part. The frames the ring refused are the ones still to send:
 * the copy must resume at the first refused frame, never step over it, or the tail of the
 * chunk is lost with no error and the peer plays audio with a hole in it.
 *
 * This is the whole loop and it lives here, header-only, because the loop is the defect's
 * only observable: the ring drains on the I/O thread, so a test cannot make its own partial
 * write happen at a chosen frame without a second thread and a race. sendFramesInChunks takes
 * the writer as a callable, and the regression drives it with a scripted one.
 *
 * Realtime-safe: no allocation, no lock, no I/O, no logging. The interleaved buffer is the
 * caller's preallocated one (one chunk of frames), and the writer is inlined at the call site.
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

#ifndef LMMS_LINK_AUDIO_SEND_H
#define LMMS_LINK_AUDIO_SEND_H

#include <algorithm>
#include <cstddef>

#include "LinkAudioStream.h"
#include "SampleFrame.h"

namespace lmms::link
{

/*! Copy \a count frames into \a buf \a chunk frames at a time (interleaved, AudioChannels wide)
 *  and hand each chunk to \a write, which accepts what fits and returns the frames it took.
 *  Only the frames it took advance the copy, so a chunk the writer could not fully take is
 *  retried from the first refused frame instead of being skipped; a writer that takes nothing
 *  ends the loop rather than being asked again in a spin. Returns the frames written.
 *  Realtime-safe: no allocation, no lock; \a buf must hold \a chunk frames. */
template <typename Write>
std::size_t sendFramesInChunks(const SampleFrame* frames, std::size_t count, std::size_t chunk, float* buf,
	Write&& write)
{
	std::size_t written = 0;
	while (written < count)
	{
		const std::size_t n = std::min(count - written, chunk);
		for (std::size_t i = 0; i < n; ++i)
		{
			buf[i * AudioChannels] = frames[written + i].left();
			buf[i * AudioChannels + 1] = frames[written + i].right();
		}
		const std::size_t w = write(buf, n);
		written += w;
		if (w == 0) { break; }
	}
	return written;
}

} // namespace lmms::link

#endif // LMMS_LINK_AUDIO_SEND_H
