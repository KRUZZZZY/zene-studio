/*
 * AbletonLinkZeroProgressWriteTest.cpp - the vendored asio's synchronous write loops
 *                                        against a peer that makes no progress.
 *
 * asio's composed synchronous writes (asio::write in
 * src/3rdparty/ableton-link/asio/include/asio/impl/write.hpp and asio::write_at in
 * .../impl/write_at.hpp) loop over the peer's write_some / write_some_at until the
 * buffers are consumed, the peer reports an error, or the completion condition returns
 * zero. A peer is allowed to report zero bytes with no error. The asynchronous twins of
 * both loops (impl/write.hpp's write_op and impl/write_at.hpp's write_at_op) break out
 * for exactly that case - `if ((!ec && bytes_transferred == 0) || buffers_.empty())
 * break;` - but the synchronous loops did not, so such a peer made asio::write (and
 * asio::write_at) spin forever in the calling thread.
 *
 * The scripted peers below make the stall visible instead of hanging: after the
 * configured number of zero-byte calls they report an error. A loop that ignores the
 * zero progress therefore ends one call later than it should, and that extra call is
 * what the test counts. No clock, thread, sleep or other timing is involved.
 *
 * The other slots pin the paths the new stop must not disturb: a write that makes
 * progress a byte at a time still completes, a completion condition still ends the
 * write at its limit, and a reporting peer's error is still returned after one call.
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

#include <QtTest>

#include <algorithm>
#include <cstddef>
#include <cstdint>

#include <asio/buffer.hpp>
#include <asio/completion_condition.hpp>
#include <asio/error.hpp>
#include <asio/write.hpp>
#include <asio/write_at.hpp>

namespace
{

// A synchronous write stream that accepts nothing: every call reports zero bytes, and
// the calls after the first `stallCalls` ones also report an error. That error is only
// there to bound the run - without the fix the loop retries the stalled write once and
// stops on it, which the call count exposes.
class StallingStream
{
public:
	explicit StallingStream(int stallCalls) : mStallCalls(stallCalls) {}

	template <typename ConstBufferSequence>
	std::size_t write_some(const ConstBufferSequence& buffers, asio::error_code& ec)
	{
		mOffered = static_cast<int>(asio::buffer_size(buffers));
		++mCalls;
		ec = asio::error_code();
		if (mCalls > mStallCalls)
		{
			ec = asio::error::operation_aborted;
		}
		return 0;
	}

	int calls() const { return mCalls; }
	int offered() const { return mOffered; }

private:
	int mStallCalls;
	int mCalls = 0;
	int mOffered = 0;
};

// A synchronous write stream that accepts at most `chunk` bytes per call: the normal
// path, and the proof that the stop on zero progress does not end a write that moves.
class ChunkStream
{
public:
	explicit ChunkStream(int chunk) : mChunk(static_cast<std::size_t>(chunk)) {}

	template <typename ConstBufferSequence>
	std::size_t write_some(const ConstBufferSequence& buffers, asio::error_code& ec)
	{
		++mCalls;
		ec = asio::error_code();
		const std::size_t written = std::min(mChunk, asio::buffer_size(buffers));
		mWritten += written;
		return written;
	}

	int calls() const { return mCalls; }
	int written() const { return static_cast<int>(mWritten); }

private:
	std::size_t mChunk;
	int mCalls = 0;
	std::size_t mWritten = 0;
};

// A synchronous write stream that fails at once: the failure path.
class FailingStream
{
public:
	template <typename ConstBufferSequence>
	std::size_t write_some(const ConstBufferSequence&, asio::error_code& ec)
	{
		++mCalls;
		ec = asio::error::operation_aborted;
		return 0;
	}

	int calls() const { return mCalls; }

private:
	int mCalls = 0;
};

// The random-access twin of StallingStream for asio::write_at: it also records the
// offset each call was given, so a stalled write must not advance past its start.
class StallingDevice
{
public:
	explicit StallingDevice(int stallCalls) : mStallCalls(stallCalls) {}

	template <typename ConstBufferSequence>
	std::size_t write_some_at(std::uint64_t offset,
		const ConstBufferSequence& buffers, asio::error_code& ec)
	{
		if (mCalls == 0)
		{
			mFirstOffset = static_cast<int>(offset);
		}
		mLastOffset = static_cast<int>(offset);
		mOffered = static_cast<int>(asio::buffer_size(buffers));
		++mCalls;
		ec = asio::error_code();
		if (mCalls > mStallCalls)
		{
			ec = asio::error::operation_aborted;
		}
		return 0;
	}

	int calls() const { return mCalls; }
	int firstOffset() const { return mFirstOffset; }
	int lastOffset() const { return mLastOffset; }
	int offered() const { return mOffered; }

private:
	int mStallCalls;
	int mCalls = 0;
	int mFirstOffset = 0;
	int mLastOffset = 0;
	int mOffered = 0;
};

// The random-access twin of ChunkStream: one byte (or `chunk`) per call, each at the
// offset the loop has reached so far.
class ChunkDevice
{
public:
	explicit ChunkDevice(int chunk) : mChunk(static_cast<std::size_t>(chunk)) {}

	template <typename ConstBufferSequence>
	std::size_t write_some_at(std::uint64_t offset,
		const ConstBufferSequence& buffers, asio::error_code& ec)
	{
		if (mCalls == 0)
		{
			mFirstOffset = static_cast<int>(offset);
		}
		mLastOffset = static_cast<int>(offset);
		++mCalls;
		ec = asio::error_code();
		const std::size_t written = std::min(mChunk, asio::buffer_size(buffers));
		mWritten += written;
		return written;
	}

	int calls() const { return mCalls; }
	int firstOffset() const { return mFirstOffset; }
	int lastOffset() const { return mLastOffset; }
	int written() const { return static_cast<int>(mWritten); }

private:
	std::size_t mChunk;
	int mCalls = 0;
	int mFirstOffset = 0;
	int mLastOffset = 0;
	std::size_t mWritten = 0;
};

} // namespace

class AbletonLinkZeroProgressWriteTest : public QObject
{
	Q_OBJECT

private slots:
	void aStalledWriteStopsAfterOneCall();
	void aPartialWriteStillCompletes();
	void aFailedWriteIsReportedOnce();
	void aCompletionConditionStillEndsTheWrite();
	void aStalledWriteAtStopsAfterOneCall();
	void aPartialWriteAtStillCompletes();
	void aFailedWriteAtIsReportedOnce();
};

// The finding: a write that reports zero bytes with no error must end the composed
// operation, as the asynchronous write_op does, instead of asking the peer again.
void AbletonLinkZeroProgressWriteTest::aStalledWriteStopsAfterOneCall()
{
	char data[4] = {'a', 'b', 'c', 'd'};
	StallingStream stream(1);
	asio::error_code ec;

	const std::size_t written =
		asio::write(stream, asio::buffer(data), asio::transfer_all(), ec);

	QCOMPARE(stream.calls(), 1);
	QCOMPARE(static_cast<int>(written), 0);
	QCOMPARE(stream.offered(), 4);
	QCOMPARE(ec.value(), 0);
}

void AbletonLinkZeroProgressWriteTest::aPartialWriteStillCompletes()
{
	char data[4] = {'a', 'b', 'c', 'd'};
	ChunkStream stream(1);
	asio::error_code ec;

	const std::size_t written =
		asio::write(stream, asio::buffer(data), asio::transfer_all(), ec);

	QCOMPARE(stream.calls(), 4);
	QCOMPARE(static_cast<int>(written), 4);
	QCOMPARE(stream.written(), 4);
	QCOMPARE(ec.value(), 0);
}

void AbletonLinkZeroProgressWriteTest::aFailedWriteIsReportedOnce()
{
	char data[2] = {'a', 'b'};
	FailingStream stream;
	asio::error_code ec;

	const std::size_t written =
		asio::write(stream, asio::buffer(data), asio::transfer_all(), ec);

	QCOMPARE(stream.calls(), 1);
	QCOMPARE(static_cast<int>(written), 0);
	QCOMPARE(ec.value(), static_cast<int>(asio::error::operation_aborted));
}

void AbletonLinkZeroProgressWriteTest::aCompletionConditionStillEndsTheWrite()
{
	char data[4] = {'a', 'b', 'c', 'd'};
	ChunkStream stream(1);
	asio::error_code ec;

	const std::size_t written =
		asio::write(stream, asio::buffer(data), asio::transfer_exactly(2), ec);

	QCOMPARE(stream.calls(), 2);
	QCOMPARE(static_cast<int>(written), 2);
	QCOMPARE(ec.value(), 0);
}

void AbletonLinkZeroProgressWriteTest::aStalledWriteAtStopsAfterOneCall()
{
	char data[4] = {'a', 'b', 'c', 'd'};
	StallingDevice device(1);
	asio::error_code ec;

	const std::size_t written = asio::write_at(
		device, 100, asio::buffer(data), asio::transfer_all(), ec);

	QCOMPARE(device.calls(), 1);
	QCOMPARE(static_cast<int>(written), 0);
	QCOMPARE(device.firstOffset(), 100);
	QCOMPARE(device.lastOffset(), 100);
	QCOMPARE(device.offered(), 4);
	QCOMPARE(ec.value(), 0);
}

void AbletonLinkZeroProgressWriteTest::aPartialWriteAtStillCompletes()
{
	char data[4] = {'a', 'b', 'c', 'd'};
	ChunkDevice device(1);
	asio::error_code ec;

	const std::size_t written = asio::write_at(
		device, 100, asio::buffer(data), asio::transfer_all(), ec);

	QCOMPARE(device.calls(), 4);
	QCOMPARE(static_cast<int>(written), 4);
	QCOMPARE(device.firstOffset(), 100);
	QCOMPARE(device.lastOffset(), 103);
	QCOMPARE(device.written(), 4);
	QCOMPARE(ec.value(), 0);
}

void AbletonLinkZeroProgressWriteTest::aFailedWriteAtIsReportedOnce()
{
	char data[2] = {'a', 'b'};
	// stallCalls == 0: the first call already reports the error, so the loop stops
	// with the peer's error code and no second call.
	StallingDevice device(0);
	asio::error_code ec;

	const std::size_t written = asio::write_at(
		device, 100, asio::buffer(data), asio::transfer_all(), ec);

	QCOMPARE(device.calls(), 1);
	QCOMPARE(static_cast<int>(written), 0);
	QCOMPARE(ec.value(), static_cast<int>(asio::error::operation_aborted));
}

QTEST_GUILESS_MAIN(AbletonLinkZeroProgressWriteTest)
#include "AbletonLinkZeroProgressWriteTest.moc"
