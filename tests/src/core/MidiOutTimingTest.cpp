/*
 * MidiOutTimingTest.cpp - repeated 1/32-note MIDI output timing through an ALSA loopback (Q050-246)
 *                                       reversibility contract (0.5.0 F6)
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute this and/or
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
 *  the engine does - each note at its frame offset inside a 256-frame period, from the period's start - and
 *  sends it through MidiPort into a real MidiAlsaSeq client, whose sequencer worker schedules every event
 *  on the ALSA queue (snd_seq_ev_schedule_real at the frame's due point, or snd_seq_ev_schedule_tick at the
 *  whole tick on the pre-Q050-246 path). Jitter = max |inter-onset interval - 62.5 ms|, in milliseconds;
 *  fixed latency drops out of an interval.
 *
 *  Deterministic fixture (testfix-MidiOutTimingTest, round 2): the original version measured kernel
 *  delivery stamps through a real ALSA loopback and was flaky on the train (fails under load, passes
 *  alone), and a first rewrite that stopped at the output queue weakened the coverage. This version keeps
 *  the whole product path - MidiPort::processOutEvent -> MidiAlsaSeq::processOutEventAt -> MidiOutQueue ->
 *  sequencer worker -> processQueuedOutEvent -> snd_seq_event_output - and replaces only the host
 *  surroundings that made it flaky:
 *  - the ALSA sequencer functions are faked in this translation unit (the same interposition
 *    MidiOutQueueTest uses for snd_rawmidi_*), recording every scheduled event; delivery instants are
 *    computed from the recorded schedule on the injected timeline below, which is what the kernel queue
 *    would deliver;
 *  - render periods start at synthetic instants on an injected clock
 *    (RenderPeriodClock::markPeriodStartForTesting), and the worker's "now" is injected
 *    (MidiAlsaSeq::setNowNsForTesting), so a run can place the worker exactly on time or exactly
 *    200 ms late, independent of host wake timing;
 *  - the worker is held at its port lookup by the sequencer mutex until the whole pattern is queued, so
 *    every run is one drain batch by construction, and completion is awaited on the recorder's condition
 *    variable (a latch with a fail-instead-of-hang deadline, not a timing assertion);
 *  - the dummy audio device Engine::init() starts is stopped, so its thread cannot overwrite the period
 *    clock the test drives.
 *  The assertions are the original ones: the whole-tick path measures > 1 ms of interval error, the
 *  frame-offset path <= 1 ms, in the on-time run and in the late-wake run. */

#include <QtTest>

#include <QMutex>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <vector>

#include "lmmsconfig.h"
#include "AudioDevice.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "MidiEvent.h"
#include "MidiPort.h"
#include "TimePos.h"

#ifdef LMMS_HAVE_ALSA
#include <alsa/asoundlib.h>
#include <poll.h>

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
constexpr std::int64_t LateByNs = 200000000LL;  //!< the late-wake run: worker "now" is 200 ms behind the pattern

struct Jitter
{
	int intervals = 0;
	double maxAbsMs = 0.0;      //!< max |delivered interval - 62.5 ms|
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

//! Adds the output-path figures: each delivered interval against the interval the engine requested (the
//! notes' due points, period start + frame offset). A constant delivery shift is in both and cancels.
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

//! One event as snd_seq_event_output received it (the fake ALSA queue's record).
struct FakeRecordedEvent
{
	int type = 0;
	unsigned int flags = 0;
	unsigned long tick = 0;
	long sec = 0;
	long nsec = 0;
	int sourcePort = -1;
	int key = 0;
	int velocity = 0;
};

struct FakeRecorder
{
	std::mutex mutex;
	std::condition_variable changed;
	std::vector<FakeRecordedEvent> events;
	std::atomic<int> nextPort{0};
};

FakeRecorder& fakeRecorder()
{
	static FakeRecorder recorder;
	return recorder;
}

unsigned char* fakeSeqStorage()
{
	static unsigned char storage[64] = {};
	return storage;
}

void recordFakeEvent(const snd_seq_event_t* ev)
{
	FakeRecordedEvent recorded;
	recorded.type = ev->type;
	recorded.flags = ev->flags;
	recorded.tick = ev->time.tick;
	recorded.sec = ev->time.time.tv_sec;
	recorded.nsec = ev->time.time.tv_nsec;
	recorded.sourcePort = ev->source.port;
	recorded.key = ev->data.note.note;
	recorded.velocity = ev->data.note.velocity;
	FakeRecorder& recorder = fakeRecorder();
	{
		std::lock_guard<std::mutex> lock(recorder.mutex);
		recorder.events.push_back(recorded);
	}
	recorder.changed.notify_all();
}

void resetFakeRecorder()
{
	FakeRecorder& recorder = fakeRecorder();
	std::lock_guard<std::mutex> lock(recorder.mutex);
	recorder.events.clear();
}

//! Latch: waits until the worker has scheduled @a count events. The deadline only turns a broken worker
//! into a failure instead of a hang (the sibling tests' bound); no assertion is made on elapsed time.
bool waitForFakeEvents(int count)
{
	FakeRecorder& recorder = fakeRecorder();
	std::unique_lock<std::mutex> lock(recorder.mutex);
	return recorder.changed.wait_for(lock, std::chrono::seconds(15),
		[&recorder, count] { return static_cast<int>(recorder.events.size()) >= count; });
}

std::vector<FakeRecordedEvent> takeFakeEvents()
{
	FakeRecorder& recorder = fakeRecorder();
	std::lock_guard<std::mutex> lock(recorder.mutex);
	return recorder.events;
}

//! The delivery instant of one scheduled event on the injected timeline: a real-time relative schedule
//! lands at injectedNow + delay (what the kernel queue delivers); a tick schedule leaves at the drain,
//! i.e. at injectedNow - the pre-Q050-246 whole-tick behaviour the original loopback measured.
std::int64_t fakeDeliveryNs(const FakeRecordedEvent& ev, std::int64_t injectedNowNs)
{
	if ((ev.flags & SND_SEQ_TIME_STAMP_REAL) != 0 && (ev.flags & SND_SEQ_TIME_MODE_REL) != 0)
	{
		return injectedNowNs + static_cast<std::int64_t>(ev.sec) * 1000000000LL + ev.nsec;
	}
	return injectedNowNs;
}

struct CollectedDeliveries
{
	std::vector<std::int64_t> on;
	std::vector<std::int64_t> off;
	bool allRealRelative = true;
};

CollectedDeliveries collectDeliveries(const std::vector<FakeRecordedEvent>& events, std::int64_t injectedNowNs)
{
	CollectedDeliveries deliveries;
	for (const FakeRecordedEvent& ev : events)
	{
		const bool realRelative = (ev.flags & SND_SEQ_TIME_STAMP_REAL) != 0 && (ev.flags & SND_SEQ_TIME_MODE_REL) != 0;
		if (ev.type == SND_SEQ_EVENT_NOTEON && ev.velocity > 0)
		{
			deliveries.on.push_back(fakeDeliveryNs(ev, injectedNowNs));
			deliveries.allRealRelative = deliveries.allRealRelative && realRelative;
		}
		if (ev.type == SND_SEQ_EVENT_NOTEOFF)
		{
			deliveries.off.push_back(fakeDeliveryNs(ev, injectedNowNs));
			deliveries.allRealRelative = deliveries.allRealRelative && realRelative;
		}
	}
	return deliveries;
}

//! Sends one note-on/note-off pair at @a offset frames into the current period. Framed sends through the
//! product caller path (MidiPort with the frame offset); legacy sends as the pre-Q050-246 default did
//! (whole tick only, straight to the client).
void sendNote(MidiPort* port, MidiAlsaSeq* client, bool framed, int sent, f_cnt_t offset, const TimePos& time)
{
	const MidiEvent on(MidiNoteOn, 0, 60 + sent % 12, 100);
	const MidiEvent off(MidiNoteOff, 0, 60 + sent % 12, 0);
	if (framed)
	{
		port->processOutEvent(on, time, offset);
		port->processOutEvent(off, time, offset);
	}
	else
	{
		client->processOutEvent(on, time, port);
		client->processOutEvent(off, time, port);
	}
}

//! Plays the pattern over synthetic 256-frame render periods on an injected clock starting at an arbitrary
//! T0 (only differences matter); @a requestedOn collects each note-on's requested due point. Returns T0.
std::int64_t playPattern(MidiPort* port, MidiAlsaSeq* client, bool framed, std::vector<std::int64_t>* requestedOn)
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
			sendNote(port, client, framed, sent, offset, time);
			++sent;
		}
		RenderPeriodClock::markPeriodEnd();
	}
	return t0Ns;
}

struct RunResult
{
	Jitter jitter;
	int onCount = 0;
	bool offMatchOn = false;
	bool allRealRelative = false;
	bool waited = false;
	std::uint64_t overflow = 0;
};

#endif // LMMS_HAVE_ALSA

} // namespace

#ifdef LMMS_HAVE_ALSA
// The fake ALSA sequencer queue for this binary (the interposition MidiOutQueueTest uses for
// snd_rawmidi_*): every call MidiAlsaSeq makes is answered deterministically and snd_seq_event_output
// records the scheduled event. The real setters (tempo/timer/port-info fields) run against the calloc'd
// buffers these mallocs hand out; they are never given a kernel handle.
extern "C" int snd_seq_open(snd_seq_t** handle, const char*, int, int)
{
	*handle = reinterpret_cast<snd_seq_t*>(fakeSeqStorage());
	return 0;
}
extern "C" int snd_seq_close(snd_seq_t*) { return 0; }
extern "C" int snd_seq_set_client_name(snd_seq_t*, const char*) { return 0; }
extern "C" int snd_seq_alloc_queue(snd_seq_t*) { return 0; }
extern "C" int snd_seq_free_queue(snd_seq_t*, int) { return 0; }
extern "C" int snd_seq_control_queue(snd_seq_t*, int, int, int, snd_seq_event_t*) { return 0; }
extern "C" int snd_seq_queue_tempo_malloc(snd_seq_queue_tempo_t** ptr)
{
	*ptr = static_cast<snd_seq_queue_tempo_t*>(std::calloc(1, 1024));
	return *ptr != nullptr ? 0 : -1;
}
extern "C" void snd_seq_queue_tempo_free(snd_seq_queue_tempo_t* ptr) { std::free(ptr); }
extern "C" int snd_seq_set_queue_tempo(snd_seq_t*, int, snd_seq_queue_tempo_t*) { return 0; }
extern "C" int snd_seq_queue_timer_malloc(snd_seq_queue_timer_t** ptr)
{
	*ptr = static_cast<snd_seq_queue_timer_t*>(std::calloc(1, 1024));
	return *ptr != nullptr ? 0 : -1;
}
extern "C" void snd_seq_queue_timer_free(snd_seq_queue_timer_t* ptr) { std::free(ptr); }
extern "C" int snd_seq_get_queue_timer(snd_seq_t*, int, snd_seq_queue_timer_t*) { return 0; }
extern "C" int snd_seq_set_queue_timer(snd_seq_t*, int, snd_seq_queue_timer_t*) { return 0; }
extern "C" int snd_seq_drain_output(snd_seq_t*) { return 0; }
extern "C" int snd_seq_event_output(snd_seq_t*, snd_seq_event_t* ev)
{
	recordFakeEvent(ev);
	return 1;
}
extern "C" int snd_seq_poll_descriptors_count(snd_seq_t*, short) { return 1; }
extern "C" int snd_seq_poll_descriptors(snd_seq_t*, struct pollfd* fds, unsigned int, short)
{
	if (fds != nullptr) { fds[0] = {-1, POLLIN, 0}; }
	return 1;
}
extern "C" int snd_seq_event_input_pending(snd_seq_t*, int) { return 0; }
extern "C" int snd_seq_event_input(snd_seq_t*, snd_seq_event_t** ev)
{
	if (ev != nullptr) { *ev = nullptr; }
	return -1;
}
extern "C" int snd_seq_client_info_malloc(snd_seq_client_info_t** ptr)
{
	*ptr = static_cast<snd_seq_client_info_t*>(std::calloc(1, 1024));
	return *ptr != nullptr ? 0 : -1;
}
extern "C" void snd_seq_client_info_free(snd_seq_client_info_t* ptr) { std::free(ptr); }
extern "C" int snd_seq_query_next_client(snd_seq_t*, snd_seq_client_info_t*) { return -1; }
extern "C" int snd_seq_port_info_malloc(snd_seq_port_info_t** ptr)
{
	*ptr = static_cast<snd_seq_port_info_t*>(std::calloc(1, 1024));
	return *ptr != nullptr ? 0 : -1;
}
extern "C" void snd_seq_port_info_free(snd_seq_port_info_t* ptr) { std::free(ptr); }
extern "C" int snd_seq_query_next_port(snd_seq_t*, snd_seq_port_info_t*) { return -1; }
extern "C" int snd_seq_get_port_info(snd_seq_t*, int, snd_seq_port_info_t*) { return 0; }
extern "C" int snd_seq_set_port_info(snd_seq_t*, int, snd_seq_port_info_t*) { return 0; }
extern "C" int snd_seq_create_simple_port(snd_seq_t*, const char*, unsigned int, unsigned int)
{
	return fakeRecorder().nextPort.fetch_add(1, std::memory_order_relaxed);
}
extern "C" int snd_seq_delete_simple_port(snd_seq_t*, int) { return 0; }
#endif // LMMS_HAVE_ALSA

class MidiOutTimingTest : public QObject
{
	Q_OBJECT

#ifdef LMMS_HAVE_ALSA
	//! One full-path run: MidiPort (or the legacy client call) -> real sequencer worker -> fake ALSA
	//! queue, with the worker held at its first mutex until the pattern is queued and its "now" injected
	//! at T0 + @a lateByNs. Returns the delivery-interval figures on the injected timeline.
	RunResult run(bool framed, std::int64_t lateByNs)
	{
		resetFakeRecorder();
		MidiAlsaSeq client;
		MidiPort port(QStringLiteral("Q050-246 timing"), &client, nullptr, nullptr, MidiPort::Mode::Output);
		std::vector<std::int64_t> requestedOn;
		std::int64_t injectedNowNs = 0;
		{
			QMutexLocker locker(&client.seqMutexForTesting());
			const std::int64_t t0Ns = playPattern(&port, &client, framed, &requestedOn);
			injectedNowNs = t0Ns + lateByNs;
			client.setNowNsForTesting(injectedNowNs);
		}
		RunResult result;
		result.waited = waitForFakeEvents(2 * Notes);
		result.overflow = client.outputQueueOverflowCount();
		const CollectedDeliveries collected = collectDeliveries(takeFakeEvents(), injectedNowNs);
		result.onCount = static_cast<int>(collected.on.size());
		result.offMatchOn = collected.off == collected.on;
		result.allRealRelative = collected.allRealRelative;
		result.jitter = measure(collected.on);
		measureAgainstRequested(&result.jitter, collected.on, requestedOn);
		return result;
	}

	static void report(const char* path, const Jitter& jitter)
	{
		qInfo("Q050_246_MIDI_JITTER path=%s notes=%d target_ms=%.3f mean_interval_ms=%.4f max_abs_error_ms=%.4f "
			"mean_abs_error_ms=%.4f output_path_max_abs_error_ms=%.4f output_path_mean_abs_error_ms=%.4f "
			"period_frames=%lu rate=%u tempo_bpm=120 setup=\"MidiPort -> MidiAlsaSeq worker -> fake ALSA "
			"queue (snd_seq_event_output recorded in-process), synthetic 256-frame periods and injected "
			"worker clock, mutex-latch batch; no kernel device or host wake timing\"",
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

	//! Normal path: worker on time (its injected now is the pattern's T0). Frame-offset scheduling keeps
	//! every interval within the 1 ms bound, as the loopback version asserted on kernel stamps.
	void thirtySecondNotesKeepSpacingWhenTheWorkerIsOnTime()
	{
#ifndef LMMS_HAVE_ALSA
		QSKIP("Zene was built without ALSA sequencer support");
#else
		const RunResult framed = run(true, 0);
		report("frame-offset on-time (Q050-246)", framed.jitter);
		QVERIFY2(framed.waited, "the sequencer worker never scheduled the pattern");
		QCOMPARE(framed.onCount, Notes);
		QCOMPARE(framed.overflow, std::uint64_t{0});
		QVERIFY2(framed.offMatchOn, "a note-off was not delivered at its note-on's instant");
		QVERIFY2(framed.allRealRelative, "a framed event was not scheduled real-time relative on the ALSA queue");
		QVERIFY2(framed.jitter.outputMaxAbsMs <= 1.0, qPrintable(QStringLiteral("1/32-note output jitter %1 ms > 1 ms").arg(framed.jitter.outputMaxAbsMs)));
		QVERIFY(std::fabs(framed.jitter.meanMs - TargetMs) < 0.1);
#endif
	}

	//! The train's failure shape, made deterministic: the worker wakes 200 ms late with the whole pattern
	//! queued (one drain batch). Notes whose due points passed must not collapse onto the wake instant -
	//! their spacing is preserved (constant shift drops out of the intervals), so the same 1 ms bound holds.
	void thirtySecondNotesKeepSpacingWhenTheWorkerWakesLate()
	{
#ifndef LMMS_HAVE_ALSA
		QSKIP("Zene was built without ALSA sequencer support");
#else
		const RunResult framed = run(true, LateByNs);
		report("frame-offset late-wake (Q050-246)", framed.jitter);
		QVERIFY2(framed.waited, "the sequencer worker never scheduled the pattern");
		QCOMPARE(framed.onCount, Notes);
		QCOMPARE(framed.overflow, std::uint64_t{0});
		QVERIFY2(framed.offMatchOn, "a note-off was not delivered at its note-on's instant");
		QVERIFY2(framed.allRealRelative, "a framed event was not scheduled real-time relative on the ALSA queue");
		QVERIFY2(framed.jitter.outputMaxAbsMs <= 1.0, qPrintable(QStringLiteral("1/32-note output jitter %1 ms > 1 ms").arg(framed.jitter.outputMaxAbsMs)));
		QVERIFY(std::fabs(framed.jitter.meanMs - TargetMs) < 0.1);
#endif
	}

	//! The fixture shows the original problem: whole ticks carry no frame position, so every note leaves
	//! at the drain and the intervals collapse (the pre-Q050-246 path measures > 1 ms).
	void wholeTickNotesCollapseOntoTheDrain()
	{
#ifndef LMMS_HAVE_ALSA
		QSKIP("Zene was built without ALSA sequencer support");
#else
		const RunResult legacy = run(false, 0);
		report("whole-tick (before Q050-246)", legacy.jitter);
		QVERIFY2(legacy.waited, "the sequencer worker never scheduled the pattern");
		QCOMPARE(legacy.onCount, Notes);
		QCOMPARE(legacy.overflow, std::uint64_t{0});
		QVERIFY2(legacy.jitter.outputMaxAbsMs > 1.0, qPrintable(QStringLiteral("the whole-tick path measured %1 ms").arg(legacy.jitter.outputMaxAbsMs)));
		QVERIFY(std::fabs(legacy.jitter.meanMs) < 0.1);
#endif
	}
};

QTEST_GUILESS_MAIN(MidiOutTimingTest)
#include "MidiOutTimingTest.moc"
