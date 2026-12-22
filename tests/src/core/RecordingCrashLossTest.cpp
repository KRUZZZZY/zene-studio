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
// <take> <report> <total-blocks> <fail-start> <fail-blocks>` arms a TrackRecorder and pushes
// <total-blocks> blocks of 512 frames one by one. After each push it waits only until the
// writer has *recorded* that block (framesRecorded == framesPushed) - never until it has
// committed it. That latch is the deterministic surrogate for the device clock that paced
// the original version (and whose sleep_until catch-up bursts after a scheduling stall
// made the measured loss equal the stall: see RecordingJournal.h, the bound holds while
// the disk-writer is healthy, not while it is stalled):
//
//   * Because the pusher never runs ahead of the writer's recording, the only lag left
//     unaccounted at any sample is recorded-but-not-journalled - exactly the lag the
//     writer's commit cadence must bound. The child samples that lag after every block
//     and reports the worst outside the failure window; a writer that stops committing,
//     or commits ever less often, accumulates lag across the sustained run and trips it.
//   * Two rows additionally make the take's directory read-only for a stretch of blocks
//     (the already-open WAV keeps appending; the journal's QSaveFile temp can no longer
//     be created, so journal writes fail), then restore it. The recorder must retry the
//     failed commit promptly after the directory is writable again instead of waiting
//     out a whole fresh journal interval with a stale journal on disk, or the loss at
//     the kill exceeds the bound by the frames pushed during the failure. The child
//     verifies the read-only directory really refuses a probe file (exit 6 otherwise),
//     so the injection can never silently degrade into a no-op (e.g. under root).
//   * Finally the child kills itself with SIGKILL (no destructor, no disarm, no flush).
//     The parent runs the recovery path (journal scan and recoverableFrames) and asserts
//     the recovered take loses at most the stated bound, and that the sampled lag stayed
//     inside it. Nothing in the setup waits for a commit, so neither assertion follows
//     from the setup: both fail if the writer's journal lag grows.

#include <QtTest>

#include <csignal>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <system_error>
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

//! Waits until \a condition holds, yielding to the disk-writer thread. This is a latch on
//! the recorder's own counters, not a timing assumption: however long the wait takes, the
//! state it observes (and everything the parent asserts about it) is the same. If the
//! writer never satisfies it the child's parent-side waitForFinished fails the test.
template <typename Condition>
void waitForCondition(Condition&& condition)
{
	while (!condition()) { std::this_thread::yield(); }
}

//! Makes \a dir read-only or writable again (owner write bit). False only when the
//! permission change itself failed; \a probe names a file the caller creates to verify
//! a read-only directory really refuses new files.
bool setDirWritable(const std::filesystem::path& dir, bool writable)
{
	const auto perms = std::filesystem::perms::owner_write | std::filesystem::perms::group_write
		| std::filesystem::perms::others_write;
	std::error_code ec;
	if (writable)
	{
		std::filesystem::permissions(dir, perms, std::filesystem::perm_options::add, ec);
	}
	else
	{
		std::filesystem::permissions(dir, perms, std::filesystem::perm_options::remove, ec);
	}
	return !ec;
}

//! The crashing process: never returns. See the file header for the protocol: sustained
//! per-block pushes latched only on the writer having *recorded* each block (never on a
//! commit), journal-lag sampling, an optional read-only-directory failure window during
//! which journal writes fail, then SIGKILL at a moment the pusher controls exactly.
int runCrashChild(const char* take, const char* report, int totalBlocks, int failStart,
	int failBlocks)
{
	lmms::TrackRecorder recorder;
	if (!recorder.arm(take, Rate, 0)) { return 2; }
	const std::filesystem::path dir = std::filesystem::path(take).parent_path();
	std::vector<float> block(BlockFrames, 0.f);
	const std::uint64_t bound = recjournal::lossBoundFrames(Rate);
	std::uint64_t maxLag = 0;
	bool sampling = true;

	for (int i = 0; i < totalBlocks; ++i)
	{
		if (i == failStart && failBlocks > 0)
		{
			if (!setDirWritable(dir, false)) { return 5; }
			std::ofstream probe(dir / "journal-probe.tmp");
			if (probe) { std::filesystem::remove(dir / "journal-probe.tmp"); return 6; }
		}
		if (i == failStart + failBlocks && failBlocks > 0)
		{
			if (!setDirWritable(dir, true)) { return 5; }
		}
		const bool inWindow = failBlocks > 0 && i >= failStart && i < failStart + failBlocks;
		pushBlock(recorder, block, static_cast<std::size_t>(i));
		// Latch on recording only: the writer has written this block to the take file.
		// Whether it has also journalled it is precisely what the parent asserts about.
		waitForCondition([&recorder] {
			return recorder.framesRecorded() == recorder.framesPushed();
		});
		const std::uint64_t lag = recorder.framesPushed() - recorder.journalledFrames();
		if (inWindow) { sampling = false; }
		else if (!sampling && lag <= bound) { sampling = true; }
		if (sampling && lag > maxLag) { maxLag = lag; }
	}
	{
		std::ofstream out(report, std::ios::trunc);
		out << recorder.framesPushed() << ' ' << maxLag << ' ' << recorder.framesRecorded() << ' '
			<< recorder.commitCount() << ' ' << recorder.commitNanoseconds() << ' '
			<< recorder.overflowCount() << ' ' << recorder.journalledFrames() << '\n';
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
	//! A child process records sustained audio (pusher latched only on the writer having
	//! recorded each block - see the file header) and is SIGKILLed at a controlled point.
	//! The journal lag sampled after every block outside the failure window, and the loss
	//! in the recovered take, must both stay inside the stated bound: the setup never
	//! waits for a commit, so a writer whose journal lag accumulates - during sustained
	//! capture, or across a stretch of failed journal writes followed by recovery - fails.
	void sigkillAtControlledPointsLosesLessThanTheBound_data()
	{
		QTest::addColumn<int>("totalBlocks");
		QTest::addColumn<int>("failStart");
		QTest::addColumn<int>("failBlocks");
		QTest::newRow("immediately after the first block") << 1 << 0 << 0;
		QTest::newRow("a few blocks in") << 6 << 0 << 0;
		QTest::newRow("just under one commit interval") << 9 << 0 << 0;
		QTest::newRow("just over one commit interval") << 20 << 0 << 0;
		QTest::newRow("0.5 s in") << 48 << 0 << 0;
		QTest::newRow("1 s in") << 95 << 0 << 0;
		QTest::newRow("2.1 s in") << 198 << 0 << 0;
		QTest::newRow("journal writes fail mid-capture, killed soon after heal") << 47 << 20 << 25;
		QTest::newRow("journal writes fail mid-capture, sustained after heal") << 198 << 20 << 25;
	}

	void sigkillAtControlledPointsLosesLessThanTheBound()
	{
#ifdef _WIN32
		QSKIP("SIGKILL of a child process is POSIX-only");
#else
		QFETCH(int, totalBlocks);
		QFETCH(int, failStart);
		QFETCH(int, failBlocks);
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString take = dir.filePath("crash.wav");
		const QString report = dir.filePath("report.txt");

		QProcess child;
		child.start(QCoreApplication::applicationFilePath(),
			{QStringLiteral("--crash-child"), take, report, QString::number(totalBlocks),
				QString::number(failStart), QString::number(failBlocks)});
		QVERIFY(child.waitForFinished(30000));
		QCOMPARE(child.exitStatus(), QProcess::CrashExit); // killed, not exited
		// The child makes the take directory read-only during the failure window; put it
		// back defensively so QTemporaryDir cleanup (and nothing else) can proceed.
		std::error_code ec;
		std::filesystem::permissions(dir.path().toStdString(),
			std::filesystem::perms::owner_write | std::filesystem::perms::group_write
				| std::filesystem::perms::others_write,
			std::filesystem::perm_options::add, ec);
		QVERIFY2(!QFile::exists(report) || QFileInfo(report).size() > 0, "child report empty");

		std::ifstream in(report.toStdString());
		std::uint64_t captured = 0, maxLag = 0, recordedAtReport = 0, commits = 0, nanos = 0,
			overflow = 1, journalledInternal = 0;
		in >> captured >> maxLag >> recordedAtReport >> commits >> nanos >> overflow
			>> journalledInternal;
		QCOMPARE(captured, static_cast<std::uint64_t>(totalBlocks * BlockFrames));
		QCOMPARE(overflow, std::uint64_t{0});
		// SUSTAINED LAG: sampled after every block the writer had recorded, outside the
		// injected failure window. The setup never waits for a commit, so this fails if
		// the writer's journal lag accumulates during sustained capture.
		QVERIFY2(maxLag <= recjournal::lossBoundFrames(Rate),
			qPrintable(QStringLiteral("journal lag reached %1 frames, above the bound %2")
				.arg(maxLag).arg(recjournal::lossBoundFrames(Rate))));

		// THE RECOVERY PATH, exactly as File > Recover Recordings runs it.
		const auto found = recjournal::scan(dir.path());
		QCOMPARE(found.size(), 1);
		const std::uint64_t recovered = recjournal::recoverableFrames(found.first());
		QVERIFY(recovered <= captured);
		const std::uint64_t lost = captured - recovered;

		qInfo().noquote() << QStringLiteral("CRASHLOSS blocks=%1 fail=%2+%3 captured=%4 maxlag=%5 "
			"journalled_internal=%6 recorded_at_report=%7 recovered=%8 lost=%9 frames (%10 s) "
			"bound=%11 frames; commits_at_report=%12 commit_ms=%13")
			.arg(totalBlocks).arg(failStart).arg(failBlocks).arg(captured).arg(maxLag)
			.arg(journalledInternal).arg(recordedAtReport).arg(recovered).arg(lost)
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
			QByteArray(argv[5]).toInt(), QByteArray(argv[6]).toInt());
	}
#endif
	QCoreApplication app(argc, argv);
	RecordingCrashLossTest test;
	return QTest::qExec(&test, argc, argv);
}

#include "RecordingCrashLossTest.moc"
