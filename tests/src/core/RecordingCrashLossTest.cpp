/*
 * RecordingCrashLossTest.cpp - Q050-045: a real crash loses well under a second of
 *                              recorded audio, and capture stays allocation-free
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
 *
 */

// The test binary doubles as the crashing process. `RecordingCrashLossTest --crash-child
// <take> <report> <pre-blocks> <final-blocks> <writer-catches-up>` arms a TrackRecorder and
// pushes blocks of 512 frames in two phases, synchronised on the recorder's own counters
// instead of the wall clock (the previous version paced the pushes with sleep_until, and a
// scheduling stall longer than the loss bound - CPU throttling in a loaded test bar does
// exactly this - made sleep_until return immediately for every missed period, so the child
// burst-pushed far more audio than the writer had journalled and the measured loss was the
// stall, not the recorder's lag: see RecordingJournal.h, the bound holds while the
// disk-writer is healthy, not while it is stalled):
//
//   * pre-blocks are pushed in stages of ten blocks (5120 frames: the first block multiple
//     at or over the 4800-frame journal interval), waiting after each stage until the
//     writer has both recorded every pushed frame and committed past it. A stage therefore
//     ends exactly on a journal commit: journalled == recorded == pushed, with nothing in
//     flight. The child reports that journalled count as `synced`.
//   * final-blocks are then pushed with nothing in between, and the child kills itself
//     with SIGKILL (no destructor, no disarm, no flush) - either at once, or, when
//     writer-catches-up is set, after waiting until the writer has recorded every pushed
//     frame (the deterministic form of the old "grace" sleep: a latch on framesRecorded,
//     not an arbitrary number of milliseconds).
//
// Whatever the writer thread manages to do during the final burst can only move the
// recovered count up from `synced` (commits are monotonic, a crash mid-commit leaves the
// previous journal and header), so lost <= final-blocks * 512 <= the stated bound for
// every row, on every scheduler. The parent then runs the recovery path (journal scan and
// recoverableFrames) on what the dead process left and compares it with those exact counts.

#include <QtTest>

#include <csignal>
#include <cstdint>
#include <fstream>
#include <thread>
#include <vector>

#include <QCoreApplication>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>

#include <sndfile.h>

#include "RecordingJournal.h"
#include "TrackRecorder.h"

#include "AllocationProbe.h"

namespace recjournal = lmms::recordingjournal;

namespace
{

constexpr int Rate = 48000;
constexpr int BlockFrames = 512;
//! Blocks per latched stage of the crash child: 10 * 512 = 5120 frames is the first block
//! multiple at or over the journal interval at this rate (4800 frames), so a stage's one
//! commit lands exactly at the stage's end, whatever batch sizes the writer read in.
constexpr int BlocksPerCommitStage = 10;

//! Pushes \a count blocks with this thread's allocation counting switched on for exactly
//! the pushes (the latch waits between stages happen with counting off, on this thread,
//! so only the audio-side entry point is ever measured).
void pushBlocksCountingAllocations(lmms::TrackRecorder& recorder, std::vector<float>& block, int count)
{
	lmms::test::tlCountAllocations = true;
	for (int b = 0; b < count; ++b)
	{
		recorder.processInputInterleaved(block.data(), 1, BlockFrames);
	}
	lmms::test::tlCountAllocations = false;
}

#ifndef _WIN32
// Only the crash child below pushes blocks; leaving this outside the guard makes it an
// unused function in the Windows translation unit, which the hosted mingw64 build rejects.
void pushBlock(lmms::TrackRecorder& recorder, std::vector<float>& block, std::size_t index)
{
	for (std::size_t i = 0; i < block.size(); ++i)
	{
		block[i] = 0.5f * static_cast<float>((index * block.size() + i) % 100) / 100.f;
	}
	recorder.processInputInterleaved(block.data(), 1, static_cast<lmms::f_cnt_t>(block.size()));
}

//! Pushes \a count blocks, the pattern continuing at block \a index (advanced past them).
void pushBlocks(lmms::TrackRecorder& recorder, std::vector<float>& block, std::size_t& index, int count)
{
	for (int b = 0; b < count; ++b)
	{
		pushBlock(recorder, block, index);
		++index;
	}
}

//! Waits until \a condition holds, yielding to the disk-writer thread. This is a latch on
//! the recorder's own counters, not a timing assumption: however long the wait takes, the
//! state it observes (and everything the parent asserts about it) is the same. If the
//! writer never satisfies it the child's parent-side waitForFinished fails the test.
template <typename Condition>
void waitForCondition(Condition&& condition)
{
	while (!condition()) { std::this_thread::yield(); }
}

//! The crashing process: never returns. See the file header for the two-phase protocol:
//! latched stages up to a known journal commit, one unlatched final burst, then SIGKILL.
int runCrashChild(const char* take, const char* report, int preBlocks, int finalBlocks,
	bool writerCatchesUp)
{
	if (preBlocks % BlocksPerCommitStage != 0) { return 4; } // a stage must end on its commit
	lmms::TrackRecorder recorder;
	if (!recorder.arm(take, Rate, 0)) { return 2; }
	std::vector<float> block(BlockFrames, 0.f);
	std::size_t index = 0;

	std::uint64_t commitsBefore = recorder.commitCount();
	for (int done = 0; done < preBlocks; done += BlocksPerCommitStage)
	{
		pushBlocks(recorder, block, index, BlocksPerCommitStage);
		// The stage ends on its commit: the writer recorded every pushed frame and the
		// commit past them landed (commitCount moves only after the journal is written),
		// so journalled == recorded == pushed and the writer is idle and stable here.
		waitForCondition([&recorder, commitsBefore] {
			return recorder.commitCount() > commitsBefore
				&& recorder.framesRecorded() == recorder.framesPushed();
		});
		commitsBefore = recorder.commitCount();
	}
	// Exact, because the audio side is single-threaded here and the writer is idle: this is
	// the frames_on_disk value the journal on disk holds at this moment.
	const std::uint64_t synced = recorder.journalledFrames();

	pushBlocks(recorder, block, index, finalBlocks);
	if (writerCatchesUp)
	{
		// The writer has written every pushed frame when this latch releases; for the
		// rows that use it the final burst is under one journal interval, so no commit
		// has fired since `synced` and the journal and header still name exactly it.
		waitForCondition([&recorder] {
			return recorder.framesRecorded() == recorder.framesPushed();
		});
	}
	const std::uint64_t captured = recorder.framesPushed();
	{
		std::ofstream out(report, std::ios::trunc);
		out << captured << ' ' << synced << ' ' << recorder.framesRecorded() << ' '
			<< recorder.commitCount() << ' ' << recorder.commitNanoseconds() << ' '
			<< recorder.overflowCount() << '\n';
	}
	raise(SIGKILL);
	return 3; // unreachable
}
#endif

} // namespace

class RecordingCrashLossTest : public QObject
{
	Q_OBJECT

private slots:
	//! A child process records and is SIGKILLed at controlled points: a known number of
	//! latched stages in (each ending exactly on a journal commit - see the file header),
	//! then a final burst of a known size. Each time the recovered take must hold at least
	//! the last latched commit, and lose at most that final burst - which every row keeps
	//! inside the stated bound, and under a second.
	void sigkillAtControlledPointsLosesLessThanTheBound_data()
	{
		QTest::addColumn<int>("preBlocks");
		QTest::addColumn<int>("finalBlocks");
		QTest::addColumn<bool>("writerCatchesUp");
		QTest::newRow("immediately after the first block") << 0 << 1 << false;
		QTest::newRow("a few blocks in") << 0 << 6 << false;
		QTest::newRow("just under one commit interval") << 0 << 9 << false;
		QTest::newRow("just over one commit interval") << 10 << 2 << false;
		QTest::newRow("0.5 s in") << 40 << 8 << false;
		QTest::newRow("0.5 s in, writer wrote every pushed frame") << 40 << 8 << true;
		QTest::newRow("1 s in") << 90 << 5 << false;
		QTest::newRow("1 s in, writer wrote every pushed frame") << 90 << 5 << true;
		QTest::newRow("2.1 s in") << 190 << 8 << false;
		QTest::newRow("2.1 s in, just under the bound after the last commit") << 190 << 17 << false;
	}

	void sigkillAtControlledPointsLosesLessThanTheBound()
	{
#ifdef _WIN32
		QSKIP("SIGKILL of a child process is POSIX-only");
#else
		QFETCH(int, preBlocks);
		QFETCH(int, finalBlocks);
		QFETCH(bool, writerCatchesUp);
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString take = dir.filePath("crash.wav");
		const QString report = dir.filePath("report.txt");

		QProcess child;
		child.start(QCoreApplication::applicationFilePath(),
			{QStringLiteral("--crash-child"), take, report, QString::number(preBlocks),
				QString::number(finalBlocks), writerCatchesUp ? QStringLiteral("1") : QStringLiteral("0")});
		QVERIFY(child.waitForFinished(30000));
		QCOMPARE(child.exitStatus(), QProcess::CrashExit); // killed, not exited
		QVERIFY2(!QFile::exists(report) || QFileInfo(report).size() > 0, "child report empty");

		std::ifstream in(report.toStdString());
		std::uint64_t captured = 0, synced = 0, recordedAtReport = 0, commits = 0, nanos = 0, overflow = 1;
		in >> captured >> synced >> recordedAtReport >> commits >> nanos >> overflow;
		// The counts are exact: one pushing thread, and the latched stages ended on
		// commits (synced is the journal's frames_on_disk at the last latch).
		QCOMPARE(captured, static_cast<std::uint64_t>((preBlocks + finalBlocks) * BlockFrames));
		QCOMPARE(synced, static_cast<std::uint64_t>(preBlocks * BlockFrames));
		QCOMPARE(overflow, std::uint64_t{0});

		// THE RECOVERY PATH, exactly as File > Recover Recordings runs it.
		const auto found = recjournal::scan(dir.path());
		QCOMPARE(found.size(), 1);
		QVERIFY2(found.first().framesOnDisk >= synced,
			qPrintable(QStringLiteral("journal holds %1 frames, below the latched commit %2")
				.arg(found.first().framesOnDisk).arg(synced)));
		const std::uint64_t recovered = recjournal::recoverableFrames(found.first());
		QVERIFY(recovered <= captured);
		// Everything latched before the final burst survives the kill, however much of
		// the burst the writer also got into the journal before it died.
		QVERIFY2(recovered >= synced,
			qPrintable(QStringLiteral("recovered %1 frames, below the latched commit %2")
				.arg(recovered).arg(synced)));
		if (writerCatchesUp) { QCOMPARE(recovered, synced); }
		const std::uint64_t lost = captured - recovered;

		qInfo().noquote() << QStringLiteral("CRASHLOSS pre=%1 final=%2 catchup=%3 captured=%4 synced=%5 "
			"recorded_at_report=%6 recovered=%7 lost=%8 frames (%9 s) bound=%10 frames; "
			"commits_at_report=%11 commit_ms=%12")
			.arg(preBlocks).arg(finalBlocks).arg(writerCatchesUp).arg(captured).arg(synced)
			.arg(recordedAtReport).arg(recovered).arg(lost)
			.arg(static_cast<double>(lost) / Rate, 0, 'f', 4)
			.arg(recjournal::lossBoundFrames(Rate)).arg(commits).arg(nanos / 1.0e6, 0, 'f', 2);

		QVERIFY2(lost < static_cast<std::uint64_t>(Rate),
			qPrintable(QStringLiteral("lost %1 frames, a second or more").arg(lost)));
		QVERIFY2(lost <= recjournal::lossBoundFrames(Rate),
			qPrintable(QStringLiteral("lost %1 frames, above the stated bound %2")
				.arg(lost).arg(recjournal::lossBoundFrames(Rate))));

		// The recovered take must really hold those frames: open it with libsndfile, as
		// the recovery import does.
		SF_INFO info{};
		SNDFILE* sf = sf_open(take.toStdString().c_str(), SFM_READ, &info);
		QVERIFY2(sf != nullptr, "the crashed take does not open");
		QVERIFY2(static_cast<std::uint64_t>(info.frames) >= recovered,
			qPrintable(QStringLiteral("file holds %1 frames, recoverable claims %2")
				.arg(info.frames).arg(recovered)));
		std::vector<float> samples(static_cast<std::size_t>(recovered), 0.f);
		QCOMPARE(static_cast<std::uint64_t>(sf_readf_float(sf, samples.data(),
			static_cast<sf_count_t>(recovered))), recovered);
		sf_close(sf);
		// First frames carry the pattern the child wrote, so this is audio, not zero fill.
		if (recovered > 1) { QVERIFY(samples[1] > 0.f); }
#endif
	}

	//! The recovery report states the bound, in frames and seconds at the project's rate.
	void theReportStatesTheMeasuredBound()
	{
		QCOMPARE(recjournal::updateIntervalFrames(48000), std::uint64_t{4800});
		QCOMPARE(recjournal::lossBoundFrames(48000), std::uint64_t{4800 + 4096});
		const QString text = recjournal::boundText(48000);
		QVERIFY2(text.contains(QStringLiteral("at most 8896 frames (0.185 s at 48000 Hz)")),
			qPrintable(text));
		QVERIFY(recjournal::lossBoundFrames(48000) < 48000u);
		QVERIFY(recjournal::lossBoundFrames(44100) < 44100u);
	}

	//! The audio thread pushes into the ring while the writer commits on its own thread;
	//! the audio side makes no allocation at all (thread-local counter: the writer's
	//! commits, which do allocate, are on another thread and are not counted). Pushes are
	//! latched in stages (see the file header) rather than paced by sleeps, so the writer
	//! provably commits between stages however the machine is loaded.
	void captureStaysAllocationFreeWhileTheWriterCommits()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		lmms::TrackRecorder recorder;
		QVERIFY(recorder.arm(dir.filePath("alloc.wav").toStdString(), Rate, 0));
		std::vector<float> block(BlockFrames, 0.25f);

		lmms::test::resetAllocationCount();
		std::uint64_t pushedTarget = 0;
		for (int stage = 0; stage < 12; ++stage) // 12 stages of 5120 frames: ~1.3 s of audio
		{
			pushBlocksCountingAllocations(recorder, block, BlocksPerCommitStage);
			pushedTarget += static_cast<std::uint64_t>(BlocksPerCommitStage * BlockFrames);
			QTRY_VERIFY(recorder.framesRecorded() >= pushedTarget);
		}
		const std::uint64_t allocations = lmms::test::tlAllocationCount;

		QTRY_VERIFY(recorder.commitCount() >= 5);
		const std::uint64_t commits = recorder.commitCount();
		const double commitMs = static_cast<double>(recorder.commitNanoseconds()) / 1.0e6;
		recorder.disarm();
		qInfo().noquote() << QStringLiteral("COMMITCOST commits=%1 total=%2 ms mean=%3 ms")
			.arg(commits).arg(commitMs, 0, 'f', 2).arg(commitMs / static_cast<double>(commits), 0, 'f', 3);
		QCOMPARE(allocations, std::uint64_t{0});
	}
};

int main(int argc, char** argv)
{
#ifndef _WIN32
	if (argc == 7 && QByteArray(argv[1]) == "--crash-child")
	{
		return runCrashChild(argv[2], argv[3], QByteArray(argv[4]).toInt(),
			QByteArray(argv[5]).toInt(), QByteArray(argv[6]) == "1");
	}
#endif
	QCoreApplication app(argc, argv);
	RecordingCrashLossTest test;
	return QTest::qExec(&test, argc, argv);
}

#include "RecordingCrashLossTest.moc"
