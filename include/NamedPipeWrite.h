/*
 * NamedPipeWrite.h - the chunked-write loop of the Windows control transport,
 *                    kept out of the Windows-only translation unit so a POSIX
 *                    host can drive it.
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

#ifndef LMMS_NAMED_PIPE_WRITE_H
#define LMMS_NAMED_PIPE_WRITE_H

namespace lmms
{

//! How a chunked pipe write ended.
enum class PipeWriteEnd
{
	Complete,  //!< every byte was written
	PeerGone,  //!< a chunk was refused: the peer is gone or the instance is closing
	Stalled     //!< a completed chunk took no bytes: the pipe can make no progress
};

//! Write \p totalBytes through \p writeChunk, which is called with
//! (offset, size, *written) and returns false when the pipe lost the chunk, and
//! \p onProgress after every chunk that moved the offset (the caller refreshes
//! its idle deadline there, exactly as the Windows writer did inline).
//!
//! Why the loop is here. Everything in src/core/ControlServerWin32.cpp is inside
//! `#if defined(Q_OS_WIN)`, so a POSIX build compiles none of it and no test on
//! this host can reach the loop. The loop is the part that can fail to
//! terminate, so it is the part that lives where a test can drive it.
//!
//! BUG 6 (cluster new-p21-105): a completed chunk that reports zero bytes was
//! treated as progress. `sent += written` left the offset where it was, so the
//! next iteration offered the SAME range with the SAME size, forever, on the
//! client's thread - and only a positive count refreshed the connection's idle
//! deadline, so the deadline could not end it either. WriteFile documents
//! lpNumberOfBytesWritten as "potentially erroneous" for an asynchronous handle
//! and zeroes it before doing any work, so a TRUE return with zero bytes is a
//! documented outcome. A chunk that takes nothing is now a stall: the write
//! ends, and the caller retires the connection as it does for any other write
//! failure. The read side of the same transport already ends on a zero-byte
//! completion (`readChunk`: `if (got == 0) { return false; }`).
//!
//! Nothing here allocates, locks or waits: the caller's callbacks do the I/O.
template <typename WriteChunk, typename OnProgress>
PipeWriteEnd writeAllChunked(int totalBytes, WriteChunk&& writeChunk, OnProgress&& onProgress)
{
	int sent = 0;
	while (sent < totalBytes)
	{
		unsigned int written = 0;
		if (!writeChunk(sent, static_cast<unsigned int>(totalBytes - sent), &written))
		{
			return PipeWriteEnd::PeerGone;
		}
		if (written == 0) { return PipeWriteEnd::Stalled; }
		sent += static_cast<int>(written);
		onProgress();
	}
	return PipeWriteEnd::Complete;
}

} // namespace lmms

#endif // LMMS_NAMED_PIPE_WRITE_H
