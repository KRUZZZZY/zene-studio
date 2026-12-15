/*
 * PluginHostChunkingLockFreeTest.cpp - the counters the plugin hosts write on
 *                                      the audio path must be lock-free by the
 *                                      language's guarantee, not by the target's
 *                                      habit (cluster new-p14-225-port)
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
 * License along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

/*
 * WHAT THIS PROVES, AND WHY IT IS SHAPED LIKE THIS.
 *
 * Both host paths call recordRequest()/recordChunk() (include/PluginHostChunking.h)
 * from inside the plug-in's process() - the audio thread (plugins/Vst3Effect/Vst3Host.cpp:619)
 * - and the CLAP note route calls recordPush()/recordDrop()/recordDelivered()
 * (include/PluginHostNotes.h) the same way. Those members are
 * `std::atomic<std::uint64_t>`, and C++ does NOT promise that a 64-bit atomic is
 * lock-free: on a target without a 64-bit compare-and-swap the implementation may
 * use an internal lock, and a control-thread read() would then block the audio
 * thread for the length of the snapshot.
 *
 * Nothing on x86-64 makes that visible - there the 64-bit atomics ARE lock-free, so
 * the old counters cannot be made to lock here. What can be held to account, and is,
 * is the guarantee itself: the two headers must carry the build guard that rejects a
 * target which would lock (the same `static_assert(... is_always_lock_free ...)`
 * shape src/core/RecorderTaps.cpp and src/core/AutomatableModel.cpp already use, checked
 * the same way RecordToolsTestParts2.h checks RecorderTaps.cpp). Without the guard the
 * header test below FAILS, and with it the test passes; the rest of the file holds the
 * counters to the behaviour the guard protects - exact counts on the normal, chunked,
 * exhaustion and reconfiguration paths, no allocator traffic on the audio path, and one
 * writer/one reader with no sleep, no timer and no timing-dependent assertion.
 */

#include <QtTest>

#include <QDir>
#include <QFile>
#include <QString>

#include <array>
#include <atomic>
#include <cstdint>
#include <thread>

#include "PluginHostChunking.h"
#include "PluginHostNotes.h"

#include "AllocationProbe.h"

using namespace lmms;

namespace
{

//! The text of a repository file named relative to the repository root, or an
//! empty string when it cannot be read. The test runs from build/tests, so the
//! path comes from QT_TESTCASE_SOURCEDIR (tests/) rather than from the cwd.
auto productSource(const char* relativeFile) -> QString
{
	const QDir testsSource(QStringLiteral(QT_TESTCASE_SOURCEDIR));
	QFile file(testsSource.absoluteFilePath(
		QStringLiteral("../") + QString::fromLatin1(relativeFile)));
	if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) { return {}; }
	return QString::fromUtf8(file.readAll());
}

//! The guard an audio-thread counter needs: a 64-bit atomic, always lock-free.
constexpr const char* lockFreeGuard =
	"static_assert(std::atomic<std::uint64_t>::is_always_lock_free";

//! Allocations plus frees made on this thread while @a body runs.
template<typename Body>
auto allocatorTrafficWhile(Body&& body) -> std::uint64_t
{
	test::resetAllocationCount();
	test::tlCountAllocations = true;
	body();
	test::tlCountAllocations = false;
	return test::tlAllocationCount + test::tlFreeCount;
}

//! One whole request prepared with @a preparedBlock, processed in one chunk.
void recordOneChunk(control::PluginHostChunkingCounters& counters, std::int64_t frames,
	std::int64_t preparedBlock)
{
	counters.recordRequest(frames, preparedBlock);
	counters.recordChunk();
}

} // namespace

class PluginHostChunkingLockFreeTest : public QObject
{
	Q_OBJECT

private slots:
	//! Supported-platform requirement: the counter type is lock-free on this build.
	void theAudioCountersAreLockFreeOnThisBuild();
	//! The build guard: a target whose 64-bit atomics would lock is refused, not
	//! allowed to lock the audio thread.
	void bothCounterHeadersCarryTheBuildGuard();
	//! Normal path: one request per period, one chunk per request.
	void requestAndChunkCountsAreExact();
	//! A request larger than the prepared block is counted as a chunked one.
	void aRequestBeyondThePreparedBlockIsCountedAsChunked();
	//! Exhaustion: the max compare-exchange keeps the largest request in any order.
	void maxRequestedFramesKeepsTheLargestRequest();
	//! Reconfiguration: the reported block is the last request's, and chunking follows it.
	void preparedBlockFollowsReconfiguration();
	//! An unprepared host (no block size yet) counts no chunked request.
	void anUnpreparedRequestCountsNoMultiChunk();
	//! Audio-thread rule: the counter path neither allocates nor frees.
	void theAudioPathDoesNotTouchTheAllocator();
	//! One writer and one reader: no snapshot may report more than was recorded.
	void aConcurrentReaderSeesNoImpossibleCount();
};

void PluginHostChunkingLockFreeTest::theAudioCountersAreLockFreeOnThisBuild()
{
	QVERIFY2(std::atomic<std::uint64_t>::is_always_lock_free,
		"the host counters' 64-bit atomic is not lock-free on this target");
	QVERIFY2(std::atomic<std::int64_t>::is_always_lock_free,
		"the host counters' signed 64-bit atomic is not lock-free on this target");
}

void PluginHostChunkingLockFreeTest::bothCounterHeadersCarryTheBuildGuard()
{
	for (const char* header : {"include/PluginHostChunking.h", "include/PluginHostNotes.h"})
	{
		const QString text = productSource(header);
		QVERIFY2(!text.isEmpty(), header);
		QVERIFY2(text.contains(QString::fromLatin1(lockFreeGuard)), header);
	}
}

void PluginHostChunkingLockFreeTest::requestAndChunkCountsAreExact()
{
	control::PluginHostChunkingCounters counters;
	QCOMPARE(counters.read().requests, std::uint64_t{0});

	recordOneChunk(counters, 512, 512);
	recordOneChunk(counters, 512, 512);

	const control::PluginHostChunkingStats stats = counters.read();
	QCOMPARE(stats.requests, std::uint64_t{2});
	QCOMPARE(stats.chunks, std::uint64_t{2});
	QCOMPARE(stats.frames, std::uint64_t{1024});
	QCOMPARE(stats.multiChunkRequests, std::uint64_t{0});
	QCOMPARE(stats.framesBeyondPreparedBlock, std::uint64_t{0});
	QCOMPARE(stats.maxRequestedFrames, std::int64_t{512});
	QCOMPARE(stats.preparedBlock, std::int64_t{512});
}

void PluginHostChunkingLockFreeTest::aRequestBeyondThePreparedBlockIsCountedAsChunked()
{
	control::PluginHostChunkingCounters counters;
	counters.recordRequest(1000, 256);
	for (int chunk = 0; chunk < 4; ++chunk) { counters.recordChunk(); }

	const control::PluginHostChunkingStats stats = counters.read();
	QCOMPARE(stats.requests, std::uint64_t{1});
	QCOMPARE(stats.chunks, std::uint64_t{4});
	QCOMPARE(stats.frames, std::uint64_t{1000});
	QCOMPARE(stats.multiChunkRequests, std::uint64_t{1});
	QCOMPARE(stats.framesBeyondPreparedBlock, std::uint64_t{744});
	QCOMPARE(stats.maxRequestedFrames, std::int64_t{1000});
	QCOMPARE(stats.preparedBlock, std::int64_t{256});
}

void PluginHostChunkingLockFreeTest::maxRequestedFramesKeepsTheLargestRequest()
{
	control::PluginHostChunkingCounters counters;
	const std::array<std::int64_t, 5> requests{64, 4096, 128, 4096, 32};
	for (const std::int64_t frames : requests) { counters.recordRequest(frames, 512); }

	const control::PluginHostChunkingStats stats = counters.read();
	QCOMPARE(stats.requests, std::uint64_t{5});
	QCOMPARE(stats.maxRequestedFrames, std::int64_t{4096});
	QCOMPARE(stats.frames, std::uint64_t{64 + 4096 + 128 + 4096 + 32});
	// 4096 > 512 twice, so both of those needed more than one chunk.
	QCOMPARE(stats.multiChunkRequests, std::uint64_t{2});
	QCOMPARE(stats.framesBeyondPreparedBlock, std::uint64_t{2 * (4096 - 512)});
}

void PluginHostChunkingLockFreeTest::preparedBlockFollowsReconfiguration()
{
	control::PluginHostChunkingCounters counters;
	recordOneChunk(counters, 512, 512);
	QCOMPARE(counters.read().multiChunkRequests, std::uint64_t{0});

	// The device was reloaded with a smaller period: the same 512-frame request now
	// exceeds the block it is prepared with, and the counters must say so against the
	// NEW block, not the one the first request saw.
	recordOneChunk(counters, 512, 256);

	const control::PluginHostChunkingStats stats = counters.read();
	QCOMPARE(stats.requests, std::uint64_t{2});
	QCOMPARE(stats.preparedBlock, std::int64_t{256});
	QCOMPARE(stats.multiChunkRequests, std::uint64_t{1});
	QCOMPARE(stats.framesBeyondPreparedBlock, std::uint64_t{256});
}

void PluginHostChunkingLockFreeTest::anUnpreparedRequestCountsNoMultiChunk()
{
	control::PluginHostChunkingCounters counters;
	counters.recordRequest(1024, 0);

	const control::PluginHostChunkingStats stats = counters.read();
	QCOMPARE(stats.requests, std::uint64_t{1});
	QCOMPARE(stats.multiChunkRequests, std::uint64_t{0});
	QCOMPARE(stats.framesBeyondPreparedBlock, std::uint64_t{0});
	QCOMPARE(stats.preparedBlock, std::int64_t{0});
}

void PluginHostChunkingLockFreeTest::theAudioPathDoesNotTouchTheAllocator()
{
	control::PluginHostChunkingCounters counters;
	const std::uint64_t traffic = allocatorTrafficWhile([&counters] {
		counters.recordRequest(512, 256);
		counters.recordChunk();
		counters.recordChunk();
		counters.read();
	});
	QCOMPARE(traffic, std::uint64_t{0});
}

void PluginHostChunkingLockFreeTest::aConcurrentReaderSeesNoImpossibleCount()
{
	control::PluginHostChunkingCounters counters;
	constexpr int periods = 2000;
	constexpr std::int64_t frames = 512;
	const std::uint64_t recorded = static_cast<std::uint64_t>(periods);

	std::atomic<bool> writing{true};
	std::thread writer([&counters, &writing] {
		for (int period = 0; period < periods; ++period) { recordOneChunk(counters, frames, frames); }
		writing.store(false, std::memory_order_release);
	});

	bool impossible = false;
	while (writing.load(std::memory_order_acquire))
	{
		const control::PluginHostChunkingStats stats = counters.read();
		impossible = impossible || stats.requests > recorded || stats.chunks > recorded
			|| stats.frames > recorded * static_cast<std::uint64_t>(frames)
			|| stats.maxRequestedFrames > frames;
	}
	writer.join();

	QVERIFY2(!impossible, "a snapshot reported more than the writer had recorded");
	const control::PluginHostChunkingStats stats = counters.read();
	QCOMPARE(stats.requests, recorded);
	QCOMPARE(stats.chunks, recorded);
	QCOMPARE(stats.frames, recorded * static_cast<std::uint64_t>(frames));
	QCOMPARE(stats.maxRequestedFrames, frames);
}

QTEST_GUILESS_MAIN(PluginHostChunkingLockFreeTest)
#include "PluginHostChunkingLockFreeTest.moc"
