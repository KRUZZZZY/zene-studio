/*
 * MidiOutTimingTest.cpp - repeated 1/32-note MIDI output timing through an ALSA loopback (Q050-246)
 *                                       reversibility contract (0.5.0 F6)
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
 * License along with this program (at your option) any later version.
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

/*! Q050-246. A render-period driver produces a repeated 1/32-note pattern at 120 BPM (62.5 ms apart) the way
 *  the engine does - each note at its frame offset inside a 256-frame period, from the period's start.
 *  Jitter = max |inter-onset interval - 62.5 ms|, in milliseconds; fixed latency drops out of an interval.
 *
 *  Two runs on the same fixture: the pre-Q050-246 path (the event handed to the client with only its whole
 *  tick, as MidiClient::processOutEventAt's default did) and the product path (MidiPort ->
 *  MidiAlsaSeq::processOutEventAt with the frame offset). The first measures > 1 ms; the second must
 *  measure <= 1 ms. The first version of this test measured kernel delivery stamps through an ALSA
 *  sequencer loopback; see the deterministic-rewrite note at the end of this comment.
 *
 *  Deterministic rewrite (testfix-MidiOutTimingTest): the loopback measurement above was flaky on the train
 *  (fails under load, passes alone). Two wall-clock races made its 1 ms bound depend on host scheduling
 *  rather than on the product: Engine::init() starts the dummy device, whose own thread renders periods and
 *  writes the same RenderPeriodClock the test drives, so a dummy period could overwrite the period start
 *  between the test's expected-due read and the product's; and the sequencer worker (IdlePriority) had to
 *  wake, pop and schedule each note before its due point under arbitrary machine load. The product-owned
 *  quantity Q050-246 fixes is the due point handed to the ALSA queue (MidiOutQueue::Command::dueNs,
 *  scheduled by MidiAlsaSeq::processQueuedOutEvent as a real-time delay from it), so this test now captures
 *  that due point at the output-queue boundary through a PipeOnlyForTesting client (no sequencer thread, no
 *  ALSA device), with successive 256-frame periods marked at synthetic instants on an injected clock
 *  (RenderPeriodClock::markPeriodStartForTesting). The intervals, the 1 ms bound and the mean are asserted
 *  exactly as before, on the due points instead of the kernel stamps. Kernel delivery of a queued event is
 *  covered by MidiOutQueueTest::queuedEventReachesAnAlsaSequencerClientPromptly. */

#include <QtTest>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <vector>

#include "lmmsconfig.h"
#include "AudioDevice.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "MidiEvent.h"
#include "TimePos.h"

#ifdef LMMS_HAVE_ALSA
#include "MidiAlsaSeq.h"
#include "RenderPeriodClock.h"
#endif

using namespace lmms;

namespace
{

#ifdef LMMS_HAVE_ALSA
constexpr int Notes = 33;                 //!< 32 intervals
constexpr double TargetMs = 62.5;         //!< a 1/32 note at 120 BPM
constexpr f_cnt_t PeriodFrames = 256;

struct Jitter
{
	int intervals = 0;
	double maxAbsMs = 0.0;      //!< max |delivered interval - 62.5 ms|: includes the driver's own scheduling
	double meanAbsMs = 0.0;
	double meanMs = 0.0;
	double outputMaxAbsMs = 0.0;   //!< max |delivered interval - requested interval|: the output path alone
	double outputMeanAbsMs = 0.0;
};

Jitter measure(const std::vector<std::int64_t>& stampsNs)
{
	Jitter out;
	double sumAbs = 0.0;
	double sum = 0.0;
	for (std::size_t i = 1; i < stampsNs.size(); ++i)
	{
		const double interval = static_cast<double>(stampsNs[i] - stampsNs[i - 1]) / 1.0e6;
		const double error = std::fabs(interval - TargetMs);
		out.maxAbsMs = std::max(out.maxAbsMs, error);
		sumAbs += error;
		sum += interval;
		++out.intervals;
	}
	if (out.intervals > 0)
	{
		out.meanAbsMs = sumAbs / out.intervals;
		out.meanMs = sum / out.intervals;
	}
	return out;
}

//! Adds the output-path figures: each due interval against the interval the notes were requested at (the
//! notes' due points, period start + frame offset). The driver's own lateness is in both and cancels.
void measureAgainstRequested(Jitter* out, const std::vector<std::int64_t>& stampsNs, const std::vector<std::int64_t>& dueNs)
{
	double sumAbs = 0.0;
	int n = 0;
	for (std::size_t i = 1; i < stampsNs.size() && i < dueNs.size(); ++i)
	{
		const double delivered = static_cast<double>(stampsNs[i] - stampsNs[i - 1]) / 1.0e6;
		const double requested = static_cast<double>(dueNs[i] - dueNs[i - 1]) / 1.0e6;
		const double error = std::fabs(delivered - requested);
		out->outputMaxAbsMs = std::max(out->outputMaxAbsMs, error);
		sumAbs += error;
		++n;
	}
	if (n > 0) { out->outputMeanAbsMs = sumAbs / n; }
}

std::int64_t framesToNs(f_cnt_t frames, double rate)
{
	return static_cast<std::int64_t>(frames) * 1000000000LL / static_cast<std::int64_t>(rate);
}

auto timePointFromNs(std::int64_t ns) -> std::chrono::steady_clock::time_point
{
	return std::chrono::steady_clock::time_point{
		std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::nanoseconds{ns})};
}

//! Sends one note-on/note-off pair at @a offset frames into the current period; @a framed true sends through
//! the product path (processOutEventAt with the frame offset), false through the pre-Q050-246 one (whole
//! tick only, no due point).
void sendNote(MidiAlsaSeq* client, bool framed, int sent, f_cnt_t offset, const TimePos& time)
{
	const MidiEvent on(MidiNoteOn, 0, 60 + sent % 12, 100);
	const MidiEvent off(MidiNoteOff, 0, 60 + sent % 12, 0);
	if (framed)
	{
		client->processOutEventAt(on, time, nullptr, offset);
		client->processOutEventAt(off, time, nullptr, offset);
	}
	else
	{
		client->processOutEvent(on, time, nullptr);
		client->processOutEvent(off, time, nullptr);
	}
}

//! Plays the pattern over synthetic 256-frame render periods on an injected clock: each period starts at
//! T0 + p * periodDuration, and @a requestedOn collects each note-on's requested due point (period start +
//! frame offset). No pacing, thread or device is involved, so the requested points are exact on any host.
void playPattern(MidiAlsaSeq* client, bool framed, std::vector<std::int64_t>* requestedOn)
{
	const double rate = Engine::audioEngine()->outputSampleRate();
	const double noteFrames = rate * TargetMs / 1000.0;
	const std::int64_t periodNs = framesToNs(PeriodFrames, rate);
	const std::int64_t t0Ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
		std::chrono::steady_clock::now().time_since_epoch()).count();
	const f_cnt_t lastFrame = static_cast<f_cnt_t>(std::llround(noteFrames * (Notes - 1)));
	int sent = 0;
	for (f_cnt_t periodFrame = 0; sent < Notes && periodFrame <= lastFrame; periodFrame += PeriodFrames)
	{
		const std::int64_t periodStartNs = t0Ns + static_cast<std::int64_t>(periodFrame / PeriodFrames) * periodNs;
		RenderPeriodClock::markPeriodStartForTesting(timePointFromNs(periodStartNs));
		while (sent < Notes)
		{
			const auto onset = static_cast<f_cnt_t>(std::llround(noteFrames * sent));
			if (onset >= periodFrame + PeriodFrames) { break; }
			const f_cnt_t offset = onset - periodFrame;
			const TimePos time = TimePos::fromFrames(offset, Engine::framesPerTick());
			requestedOn->push_back(periodStartNs + framesToNs(offset, rate));
			sendNote(client, framed, sent, offset, time);
			++sent;
		}
		RenderPeriodClock::markPeriodEnd();
	}
}

struct CollectedDues
{
	std::vector<std::int64_t> on;
	std::vector<std::int64_t> off;
};

//! Pops every queued command through the PipeOnlyForTesting seam and collects the due points per type.
CollectedDues collectDues(MidiAlsaSeq* client)
{
	CollectedDues dues;
	const auto sink = [&dues](const MidiOutQueue::Command& command, bool) {
		if (command.event.type() == MidiNoteOn) { dues.on.push_back(command.dueNs); }
		if (command.event.type() == MidiNoteOff) { dues.off.push_back(command.dueNs); }
	};
	client->drainOutputForTesting(sink);
	return dues;
}

struct RunResult
{
	Jitter jitter;
	std::vector<std::int64_t> onDues;
	bool offDuesMatchOn = false;
	std::uint64_t overflow = 0;
};

#endif // LMMS_HAVE_ALSA

} // namespace

class MidiOutTimingTest : public QObject
{
	Q_OBJECT

#ifdef LMMS_HAVE_ALSA
	RunResult run(bool framed)
	{
		MidiAlsaSeq client{MidiAlsaSeq::PipeOnlyForTesting{}};
		std::vector<std::int64_t> requestedOn;
		playPattern(&client, framed, &requestedOn);
		RunResult result;
		result.overflow = client.outputQueueOverflowCount();
		CollectedDues collected = collectDues(&client);
		result.onDues = collected.on;
		result.offDuesMatchOn = collected.off == collected.on;
		result.jitter = measure(result.onDues);
		measureAgainstRequested(&result.jitter, result.onDues, requestedOn);
		return result;
	}

	static void report(const char* path, const Jitter& jitter)
	{
		qInfo("Q050_246_MIDI_JITTER path=%s notes=%d target_ms=%.3f mean_interval_ms=%.4f max_abs_error_ms=%.4f "
			"mean_abs_error_ms=%.4f output_path_max_abs_error_ms=%.4f output_path_mean_abs_error_ms=%.4f "
			"period_frames=%lu rate=%u tempo_bpm=120 setup=\"deterministic due-point capture at the "
			"MidiAlsaSeq output queue (PipeOnlyForTesting sink, synthetic 256-frame periods on an injected "
			"clock); no ALSA device, sequencer thread or wall-clock pacing\"",
			path, Notes, TargetMs, jitter.meanMs, jitter.maxAbsMs, jitter.meanAbsMs, jitter.outputMaxAbsMs, jitter.outputMeanAbsMs,
			static_cast<unsigned long>(PeriodFrames), static_cast<unsigned>(Engine::audioEngine()->outputSampleRate()));
	}
#endif

private slots:
	void initTestCase()
	{
		Engine::init(true);
		// This case is the sole writer of the RenderPeriodClock it drives: Engine::init() starts the dummy
		// device, whose own thread renders periods and marks the same clock, so a dummy period landing
		// between a synthetic mark and the product's read would replace the injected period start.
		Engine::audioEngine()->audioDev()->stopProcessing();
		QVERIFY2(!Engine::audioEngine()->audioDev()->isRunning(), "the dummy device rendered periods behind this case");
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	//! Criterion 1 and 2: the due-point measurement of both paths; the product path holds the 1 ms bound.
	void thirtySecondNotesAreScheduledAtTheirFrameOffset()
	{
#ifndef LMMS_HAVE_ALSA
		QSKIP("Zene was built without ALSA sequencer support");
#else
		const RunResult legacy = run(false);
		report("whole-tick (before Q050-246)", legacy.jitter);
		const RunResult framed = run(true);
		report("frame-offset (Q050-246)", framed.jitter);

		QCOMPARE(static_cast<int>(legacy.onDues.size()), Notes);
		QCOMPARE(legacy.jitter.intervals, Notes - 1);
		QCOMPARE(static_cast<int>(framed.onDues.size()), Notes);
		QCOMPARE(framed.jitter.intervals, Notes - 1);
		QCOMPARE(legacy.overflow, std::uint64_t{0});
		QCOMPARE(framed.overflow, std::uint64_t{0});
		QVERIFY2(framed.offDuesMatchOn, "a note-off was not due at its note-on's frame offset");

		// The fixture shows the problem: whole ticks carry no frame position, so every due point is 0 and
		// the notes collapse onto the period's drain instead of keeping their 62.5 ms spacing.
		QVERIFY2(legacy.jitter.outputMaxAbsMs > 1.0, qPrintable(QStringLiteral("the whole-tick path measured %1 ms").arg(legacy.jitter.outputMaxAbsMs)));
		// The product path holds the bound, asserted on the output path's own figure (due vs requested
		// interval) exactly as the loopback version asserted it on the delivered stamps.
		QVERIFY2(framed.jitter.outputMaxAbsMs <= 1.0, qPrintable(QStringLiteral("1/32-note output jitter %1 ms > 1 ms").arg(framed.jitter.outputMaxAbsMs)));
		QVERIFY(std::fabs(framed.jitter.meanMs - TargetMs) < 0.1);
		QVERIFY(std::fabs(legacy.jitter.meanMs) < 0.1);
#endif
	}
};

QTEST_GUILESS_MAIN(MidiOutTimingTest)
#include "MidiOutTimingTest.moc"
