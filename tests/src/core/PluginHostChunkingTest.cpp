/*
 * PluginHostChunkingTest.cpp - the chunking counters' own contract
 *                              (cluster new-p10-304-port)
 *
 * THE BUG. PluginHostChunkingCounters::recordRequest() takes the request's
 * frame count as std::int64_t and adds it to a std::uint64_t total with a plain
 * cast. Nothing in the counter checks the sign, and the parameter type admits a
 * negative value, so recordRequest(-1, block) adds UINT64_MAX to `frames` - and
 * `plugin.host_chunking` reports that total over the control socket, so one such
 * call makes the whole reported figure nonsense.
 *
 * WHY THE GUARD IS AT THE COUNTER AND NOT AT THE CALLER. Both host paths
 * already refuse a nonpositive request before they count it:
 * plugins/ClapEffect/ClapHost.cpp (`if (frames < 0) { return false; }` then
 * `if (frames == 0) { return true; }`) and plugins/Vst3Effect/Vst3Host.cpp
 * (`if (!d.prepared || !d.processor || frames <= 0) { return; }`). That makes
 * the corruption unreachable from the DAW's own audio path, and it also settles
 * what the counters mean: a process() call only reaches a plug-in with a
 * positive frame count, which is exactly what `requests` documents ("process()
 * calls that reached the plug-in", include/PluginHostChunking.h). The counter is
 * an LMMS_EXPORT class in an installed header, though, so the value it is handed
 * is not under the hosts' control; the guard therefore sits where the cast is,
 * and it keeps the counter's documented meaning rather than inventing a new one.
 *
 * THE CONTRACT THIS TEST PINS DOWN.
 *  - a positive request is counted: requests, frames, the high-water mark, the
 *    prepared block, and - above the prepared block - one multi-chunk request
 *    plus the frames beyond it;
 *  - a negative frame count is NOT a request: no counter moves, and the totals
 *    stay usable afterwards;
 *  - a zero frame count is not one either (both hosts return before counting
 *    it, and Vst3ChunkProbeTest::testZeroFramesIsANoOp pins that at the host);
 *  - the guard rejects only what is unrepresentable: the largest positive int64
 *    request is still counted in full, so no legitimate caller loses a count;
 *  - the prepared block reported is the most recent request's, not the first
 *    one's (reprepare reconfigures it, and the counter follows).
 *
 * The seam is the counters' public API - the same object the two host paths
 * write on the audio thread and `plugin.host_chunking`
 * (src/core/ControlCommandsHostChunking.cpp) reads. Every case runs on its own
 * instance, so no case depends on the process-wide counters another one used,
 * and nothing here touches a thread, a clock or the engine: the values are
 * injected, so the result is deterministic.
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
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor
 * Boston, MA 02110-1301 USA.
 *
 */

#include "PluginHostChunking.h"

#include <QtTest>

#include <cstdint>
#include <limits>

using lmms::control::PluginHostChunkingCounters;

class PluginHostChunkingTest : public QObject
{
	Q_OBJECT

private slots:
	void testAPositiveRequestIsCounted();
	void testARequestLargerThanThePreparedBlockIsCounted();
	void testANegativeFrameCountIsNotARequest();
	void testAZeroFrameCountIsNotARequest();
	void testTheLargestPositiveRequestIsStillCounted();
	void testTheLastPreparedBlockIsReported();
};

//! The normal path: one request that fits the prepared block, and its chunk.
void PluginHostChunkingTest::testAPositiveRequestIsCounted()
{
	PluginHostChunkingCounters counters;
	counters.recordRequest(300, 512);
	counters.recordChunk();

	const auto stats = counters.read();
	QCOMPARE(stats.requests, std::uint64_t{1});
	QCOMPARE(stats.frames, std::uint64_t{300});
	QCOMPARE(stats.chunks, std::uint64_t{1});
	QCOMPARE(stats.maxRequestedFrames, std::int64_t{300});
	QCOMPARE(stats.preparedBlock, std::int64_t{512});
	QCOMPARE(stats.multiChunkRequests, std::uint64_t{0});
	QCOMPARE(stats.framesBeyondPreparedBlock, std::uint64_t{0});
}

//! A request larger than the prepared block: one multi-chunk request, and the
//! frames beyond the block are the ones a truncating host would have dropped.
void PluginHostChunkingTest::testARequestLargerThanThePreparedBlockIsCounted()
{
	PluginHostChunkingCounters counters;
	counters.recordRequest(1061, 512);
	counters.recordChunk();
	counters.recordChunk();
	counters.recordChunk();

	const auto stats = counters.read();
	QCOMPARE(stats.requests, std::uint64_t{1});
	QCOMPARE(stats.frames, std::uint64_t{1061});
	QCOMPARE(stats.chunks, std::uint64_t{3});
	QCOMPARE(stats.maxRequestedFrames, std::int64_t{1061});
	QCOMPARE(stats.multiChunkRequests, std::uint64_t{1});
	QCOMPARE(stats.framesBeyondPreparedBlock, std::uint64_t{1061 - 512});
}

//! THE BUG: a negative frame count must not reach the unsigned totals.
void PluginHostChunkingTest::testANegativeFrameCountIsNotARequest()
{
	PluginHostChunkingCounters counters;
	counters.recordRequest(-1, 512);
	const auto stats = counters.read();
	qInfo("MEASURED after recordRequest(-1, 512): requests=%llu frames=%llu multiChunkRequests=%llu "
		  "framesBeyond=%llu maxRequestedFrames=%lld preparedBlock=%lld",
		static_cast<unsigned long long>(stats.requests), static_cast<unsigned long long>(stats.frames),
		static_cast<unsigned long long>(stats.multiChunkRequests),
		static_cast<unsigned long long>(stats.framesBeyondPreparedBlock),
		static_cast<long long>(stats.maxRequestedFrames), static_cast<long long>(stats.preparedBlock));

	QCOMPARE(stats.frames, std::uint64_t{0});
	QCOMPARE(stats.requests, std::uint64_t{0});
	QCOMPARE(stats.maxRequestedFrames, std::int64_t{0});
	QCOMPARE(stats.preparedBlock, std::int64_t{0});
	QCOMPARE(stats.multiChunkRequests, std::uint64_t{0});
	QCOMPARE(stats.framesBeyondPreparedBlock, std::uint64_t{0});

	// The totals are still usable: the next honest request counts exactly itself.
	counters.recordRequest(64, 512);
	const auto after = counters.read();
	QCOMPARE(after.requests, std::uint64_t{1});
	QCOMPARE(after.frames, std::uint64_t{64});
	QCOMPARE(after.maxRequestedFrames, std::int64_t{64});
	QCOMPARE(after.preparedBlock, std::int64_t{512});
}

//! A zero-frame call is not a request either: both host paths answer it without
//! reaching a plug-in, so counting it would count a request nothing made.
void PluginHostChunkingTest::testAZeroFrameCountIsNotARequest()
{
	PluginHostChunkingCounters counters;
	counters.recordRequest(0, 512);

	const auto stats = counters.read();
	QCOMPARE(stats.requests, std::uint64_t{0});
	QCOMPARE(stats.frames, std::uint64_t{0});
	QCOMPARE(stats.maxRequestedFrames, std::int64_t{0});
	QCOMPARE(stats.preparedBlock, std::int64_t{0});
	QCOMPARE(stats.multiChunkRequests, std::uint64_t{0});
	QCOMPARE(stats.framesBeyondPreparedBlock, std::uint64_t{0});
}

//! The guard rejects the sign, not the size: the largest positive request is
//! still counted in full, with no prepared block to exceed.
void PluginHostChunkingTest::testTheLargestPositiveRequestIsStillCounted()
{
	constexpr std::int64_t largest = std::numeric_limits<std::int64_t>::max();
	PluginHostChunkingCounters counters;
	counters.recordRequest(largest, 0);

	const auto stats = counters.read();
	QCOMPARE(stats.requests, std::uint64_t{1});
	QCOMPARE(stats.frames, static_cast<std::uint64_t>(largest));
	QCOMPARE(stats.maxRequestedFrames, largest);
	QCOMPARE(stats.preparedBlock, std::int64_t{0});
	QCOMPARE(stats.multiChunkRequests, std::uint64_t{0});
	QCOMPARE(stats.framesBeyondPreparedBlock, std::uint64_t{0});
}

//! Reconfiguration: the block size reported is the most recent request's.
void PluginHostChunkingTest::testTheLastPreparedBlockIsReported()
{
	PluginHostChunkingCounters counters;
	counters.recordRequest(300, 512);
	counters.recordRequest(100, 1024);

	const auto stats = counters.read();
	QCOMPARE(stats.requests, std::uint64_t{2});
	QCOMPARE(stats.frames, std::uint64_t{400});
	QCOMPARE(stats.maxRequestedFrames, std::int64_t{300});
	QCOMPARE(stats.preparedBlock, std::int64_t{1024});
	QCOMPARE(stats.multiChunkRequests, std::uint64_t{0});
	QCOMPARE(stats.framesBeyondPreparedBlock, std::uint64_t{0});
}

QTEST_GUILESS_MAIN(PluginHostChunkingTest)
#include "PluginHostChunkingTest.moc"
