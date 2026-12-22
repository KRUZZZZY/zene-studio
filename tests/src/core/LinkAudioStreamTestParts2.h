/*
 * LinkAudioStreamTest.cpp - the PCM stream between instances (Q050-024,
 *                           include/LinkAudioStream.h, docs/LINK-AUDIO.md).
 *
 * HERMETIC: every socket here is bound to 127.0.0.1 and every peer is 127.0.0.1. The one test that
 * runs Ableton Link confines its discovery to the loopback interface first (see pcmStreamsWhileLinkSyncIsActive).
 * Nothing is multicast or broadcast beyond the loopback interface (the Link test confines Link's discovery
 * to it), there is no name lookup, UPnP or internet.
 *
 * Proof of the acceptance criteria: the codec, the ring and the refusals pin the
 * building blocks; loopbackExchangeIsSampleExact moves a counting ramp from one
 * stream to another over a real UDP socket and compares every sample;
 * audioThreadAllocatesNothing counts operator new on the calling thread through
 * the shared AllocationProbe; realtimeStressReportsBoundedUnderrunsAndLatency runs
 * two threads on a 1 ms cadence (a 48 kHz, 48-frame period each) for 3 s and
 * bounds underruns, buffered latency and ordering; the command tests show the
 * registered surface, its undo, and that link.* (tempo, quantum) is untouched.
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

// Complete fixture method definitions; included once after the fixture declaration.

void LinkAudioStreamTest::omittedEnabledIsRefusedAndTheRunningStreamKeepsRunning() {
	// 'enabled' is required by the schema (ControlCommandsLinkAudio.cpp:180; docs/LINK-AUDIO.md:80), so a call
	// that only sets peer/latency is refused by ControlRegistry::invoke before mergeArgs runs: the stream stays up.
	const ControlResult on = run(QStringLiteral("link.audio_set_enabled"),
		{{QStringLiteral("enabled"), true}, {QStringLiteral("listen_port"), 0}});
	QVERIFY2(on.ok, qPrintable(on.errorMessage));
	QVERIFY(run(QStringLiteral("link.audio_get_state")).result.value(QStringLiteral("running")).toBool());

	const ControlResult omitted = run(QStringLiteral("link.audio_set_enabled"),
		{{QStringLiteral("peer"), QStringLiteral("127.0.0.1")}, {QStringLiteral("latency_ms"), 40}});
	QVERIFY(!omitted.ok);
	QVERIFY2(omitted.errorMessage.contains(QStringLiteral("missing required property 'enabled'")),
		qPrintable(omitted.errorMessage));
	QVERIFY(run(QStringLiteral("link.audio_get_state")).result.value(QStringLiteral("running")).toBool());

	QVERIFY(run(QStringLiteral("link.audio_set_enabled"), {{QStringLiteral("enabled"), false}}).ok);
	QVERIFY(!run(QStringLiteral("link.audio_get_state")).result.value(QStringLiteral("running")).toBool());
}

void LinkAudioStreamTest::omittedSendKeepsSendingOffWhileThePeerStays() {
	// Deterministic: loopback only, listen_port 0, no sleeps, no threads.
	// The regression: mergeArgs (in src/core/ControlCommandsLinkAudio.cpp) re-derives 'send' from the peer whenever
	// 'send' is absent, so a peer that is already set turns sending on when a later call omits 'send'.
	QVERIFY(run(QStringLiteral("link.audio_set_enabled"), {{QStringLiteral("enabled"), false}}).ok);

	// (b) start with send off and a peer set, the case the bug needs.
	const ControlResult on = run(QStringLiteral("link.audio_set_enabled"),
		{{QStringLiteral("enabled"), true}, {QStringLiteral("peer"), QStringLiteral("127.0.0.1")},
		 {QStringLiteral("send"), false}, {QStringLiteral("listen_port"), 0}});
	QVERIFY2(on.ok, qPrintable(on.errorMessage));
	QVERIFY(on.result.value(QStringLiteral("running")).toBool());
	QVERIFY(!on.result.value(QStringLiteral("send")).toBool());
	// RAII: an early QVERIFY below must not leave the socket running.
	const auto stopStream = qScopeGuard([] {
		AudioStreamConfig off = LinkAudioStream::instance()->config();
		off.enabled = false;
		std::string e;
		LinkAudioStream::instance()->configure(off, &e);
	});

	// (c) the regression: only 'enabled' is given. The peer is still set; send must keep its value (false).
	const ControlResult kept = run(QStringLiteral("link.audio_set_enabled"), {{QStringLiteral("enabled"), true}});
	QVERIFY2(kept.ok, qPrintable(kept.errorMessage));
	QVERIFY2(!kept.result.value(QStringLiteral("send")).toBool(),
		"omitted 'send' was re-derived from the peer and turned sending on");
	QCOMPARE(kept.result.value(QStringLiteral("peer")).toString(), QStringLiteral("127.0.0.1"));
	QVERIFY(!run(QStringLiteral("link.audio_get_state")).result.value(QStringLiteral("send")).toBool());
	const QJsonObject before = kept.result.value(QStringLiteral("__transaction")).toObject()
		.value(QStringLiteral("before")).toObject();
	QVERIFY(!before.value(QStringLiteral("send")).toBool());

	// (d) the intended implication: a peer that is supplied, with 'send' omitted, turns sending on.
	const ControlResult inferred = run(QStringLiteral("link.audio_set_enabled"),
		{{QStringLiteral("enabled"), true}, {QStringLiteral("peer"), QStringLiteral("127.0.0.1")},
		 {QStringLiteral("listen_port"), 0}});
	QVERIFY2(inferred.ok, qPrintable(inferred.errorMessage));
	QVERIFY(inferred.result.value(QStringLiteral("send")).toBool());

	// (e) failure path: a bad peer is refused and nothing changes.
	const QJsonObject beforeBad = run(QStringLiteral("link.audio_get_state")).result;
	const ControlResult bad = run(QStringLiteral("link.audio_set_enabled"),
		{{QStringLiteral("enabled"), true}, {QStringLiteral("peer"), QStringLiteral("not-an-ip")}});
	QVERIFY(!bad.ok);
	const QJsonObject afterBad = run(QStringLiteral("link.audio_get_state")).result;
	QVERIFY(afterBad.value(QStringLiteral("running")).toBool());
	QCOMPARE(afterBad.value(QStringLiteral("send")).toBool(), beforeBad.value(QStringLiteral("send")).toBool());
	QCOMPARE(afterBad.value(QStringLiteral("peer")).toString(), beforeBad.value(QStringLiteral("peer")).toString());

	// (f) explicit override while the peer stays; one undo step each way.
	const ControlResult explicitOff = run(QStringLiteral("link.audio_set_enabled"),
		{{QStringLiteral("enabled"), true}, {QStringLiteral("send"), false}});
	QVERIFY2(explicitOff.ok, qPrintable(explicitOff.errorMessage));
	QVERIFY(!explicitOff.result.value(QStringLiteral("send")).toBool());
	QCOMPARE(explicitOff.result.value(QStringLiteral("peer")).toString(), QStringLiteral("127.0.0.1"));
	const ControlResult undo = run(QStringLiteral("control.undo"));
	QVERIFY2(undo.ok, qPrintable(undo.errorMessage));
	QVERIFY(run(QStringLiteral("link.audio_get_state")).result.value(QStringLiteral("send")).toBool());
	const ControlResult redo = run(QStringLiteral("control.redo"));
	QVERIFY2(redo.ok, qPrintable(redo.errorMessage));
	QVERIFY(!run(QStringLiteral("link.audio_get_state")).result.value(QStringLiteral("send")).toBool());

	QVERIFY(run(QStringLiteral("link.audio_set_enabled"), {{QStringLiteral("enabled"), false}}).ok);
	QVERIFY(!run(QStringLiteral("link.audio_get_state")).result.value(QStringLiteral("running")).toBool());
}
void LinkAudioStreamTest::anUnderrunDiscardsTheStalePartialFrames() {
	// No socket, no thread, no sleep: the RX ring is filled through the test seam.
	constexpr std::size_t Period = 480;   // 10 ms at 48 kHz
	LinkAudioStream stream;
	LinkAudioStreamTestAccess::enableReceiver(stream, 5);   // 5 ms wanted, so the target is two periods
	std::vector<SampleFrame> mix(Period, SampleFrame(0.f, 0.f));
	stream.process(mix.data(), mix.size(), Rate);   // the epoch bump of enableReceiver is taken here

	// 1000 frames of 1.0: the target (960) is reached and the first period plays.
	std::vector<float> first(1000 * AudioChannels, 1.f);
	QCOMPARE(LinkAudioStreamTestAccess::writeRx(stream, first.data(), 1000), std::size_t{1000});
	for (int period = 0; period < 2; ++period)   // 1000 -> 520 -> 40 frames left
	{
		std::fill(mix.begin(), mix.end(), SampleFrame(0.f, 0.f));
		stream.process(mix.data(), mix.size(), Rate);
		QCOMPARE(mix.front().left(), 1.f);
	}
	QCOMPARE(stream.report().underruns, std::uint64_t{0});

	// The third period needs 480 frames and the ring has 40: an underrun, and those 40 frames
	// belong to the audio before the gap - they go with it.
	std::fill(mix.begin(), mix.end(), SampleFrame(0.f, 0.f));
	stream.process(mix.data(), mix.size(), Rate);
	QCOMPARE(stream.report().underruns, std::uint64_t{1});
	for (const SampleFrame& frame : mix)
	{
		QCOMPARE(frame.left(), 0.f);
		QCOMPARE(frame.right(), 0.f);
	}

	// Fresh audio arrives: the next period must start with it, not with the stale frames.
	std::vector<float> second(960 * AudioChannels, 2.f);
	QCOMPARE(LinkAudioStreamTestAccess::writeRx(stream, second.data(), 960), std::size_t{960});
	std::fill(mix.begin(), mix.end(), SampleFrame(0.f, 0.f));
	stream.process(mix.data(), mix.size(), Rate);
	QCOMPARE(mix.front().left(), 2.f);
	QCOMPARE(mix.front().right(), 2.f);
	QCOMPARE(stream.report().underruns, std::uint64_t{1});
	QCOMPARE(stream.report().latencyMs, 10.0);   // 960 fresh frames less one period: nothing stale is left
}
void LinkAudioStreamTest::theStreamLeavesLinkSyncAlone() {
	// Link stays OFF here (it would multicast); the claim is that the two surfaces share no
	// state: link.* answers identically with the stream running, and link's own setters work.
	const QJsonObject before = run(QStringLiteral("link.get_state")).result;
	const ControlResult started = run(QStringLiteral("link.audio_set_enabled"),
		{{QStringLiteral("enabled"), true}, {QStringLiteral("listen_port"), 0}});
	QVERIFY2(started.ok, qPrintable(started.errorMessage));
	const QJsonObject during = run(QStringLiteral("link.get_state")).result;
	for (const char* key : {"enabled", "model", "quantum", "start_stop_sync", "session_tempo", "peer_count"})
	{
		QCOMPARE(during.value(QLatin1String(key)), before.value(QLatin1String(key)));
	}
	QVERIFY(run(QStringLiteral("link.set_quantum"), {{QStringLiteral("quantum"), 8}}).ok);
	QCOMPARE(run(QStringLiteral("link.get_state")).result.value(QStringLiteral("quantum")).toInt(), 8);
	QVERIFY(run(QStringLiteral("link.audio_get_state")).result.value(QStringLiteral("running")).toBool());
	run(QStringLiteral("link.set_quantum"), {{QStringLiteral("quantum"), before.value(QStringLiteral("quantum")).toInt()}});
	run(QStringLiteral("link.audio_set_enabled"), {{QStringLiteral("enabled"), false}});
}
void LinkAudioStreamTest::reconfigureAndDisableClearThePrimedReportBeforeTheNextPeriod() {
	// Deterministic, no sleep and no race: prime through the receive seams, then reconfigure
	// or disable and read report() before any further process() period.
	constexpr std::size_t Period = 480;   // 10 ms at 48 kHz; the jitter target at 5 ms is two periods
	LinkAudioStream stream;
	std::string why;
	LinkAudioStreamTestAccess::enableReceiver(stream, 5);
	std::vector<SampleFrame> mix(Period, SampleFrame(0.f, 0.f));
	stream.process(mix.data(), mix.size(), Rate);   // the epoch bump of enableReceiver is taken here
	std::vector<float> incoming(960 * AudioChannels, 1.f);
	QCOMPARE(LinkAudioStreamTestAccess::writeRx(stream, incoming.data(), 960), std::size_t{960});
	std::fill(mix.begin(), mix.end(), SampleFrame(0.f, 0.f));
	stream.process(mix.data(), mix.size(), Rate);
	QCOMPARE(stream.report().primed, true);

	// Reconfigure path (publish -> resetCounters): no period has run on the new configuration,
	// so the report must already say unprimed; the period counter proves the reset ran.
	QVERIFY2(stream.configure(receiver(5), &why), why.c_str());
	QVERIFY(stream.report().running);
	QCOMPARE(stream.report().periods, std::uint64_t{0});
	QCOMPARE(stream.report().primed, false);

	// The normal path still works after that: an empty period stays unprimed, fresh audio primes.
	stream.process(mix.data(), mix.size(), Rate);
	QCOMPARE(stream.report().primed, false);
	std::fill(incoming.begin(), incoming.end(), 1.f);
	QCOMPARE(LinkAudioStreamTestAccess::writeRx(stream, incoming.data(), 960), std::size_t{960});
	stream.process(mix.data(), mix.size(), Rate);
	QCOMPARE(stream.report().primed, true);

	// Disable path: configure() stops the stream and no publish/resetCounters runs, so the
	// stopped report must say unprimed at once.
	QVERIFY2(stream.configure(AudioStreamConfig{}, &why), why.c_str());
	QVERIFY(!stream.report().running);
	QCOMPARE(stream.report().primed, false);

	// Prime once more, then reconfigure to send-only: receivePeriod never runs again there,
	// so a stale primed flag cleared only by a receive period would survive forever.
	QVERIFY2(stream.configure(receiver(5), &why), why.c_str());
	stream.process(mix.data(), mix.size(), Rate);
	QCOMPARE(LinkAudioStreamTestAccess::writeRx(stream, incoming.data(), 960), std::size_t{960});
	stream.process(mix.data(), mix.size(), Rate);
	QCOMPARE(stream.report().primed, true);
	QVERIFY2(stream.configure(senderTo(9), &why), why.c_str());
	QCOMPARE(stream.report().primed, false);
	stream.process(mix.data(), mix.size(), Rate);
	QCOMPARE(stream.report().primed, false);
	QVERIFY2(stream.configure(AudioStreamConfig{}, &why), why.c_str());
	QCOMPARE(stream.report().primed, false);
}
void LinkAudioStreamTest::anInFlightPeriodDoesNotRestorePrimedAfterDisable() {
	// Controlled interleaving, no time or scheduling assumption: the report-hold seam stops the
	// audio thread inside receivePeriod(), after it computed primed=true for a period that
	// tap() had already started, and before it publishes that verdict. The disable below lands
	// entirely inside that held window; releasing the hold then lets the old period finish.
	constexpr std::size_t Period = 480;   // 10 ms at 48 kHz; the jitter target at 5 ms is two periods
	LinkAudioStream stream;
	std::string why;
	QVERIFY2(stream.configure(receiver(5), &why), why.c_str());
	std::vector<SampleFrame> mix(Period, SampleFrame(0.f, 0.f));
	stream.process(mix.data(), mix.size(), Rate);   // warmup: learn the rate, take the epoch
	std::vector<float> incoming(960 * AudioChannels, 1.f);
	QCOMPARE(LinkAudioStreamTestAccess::writeRx(stream, incoming.data(), 960), std::size_t{960});

	const std::uint64_t holdsBefore = LinkAudioStreamSeam::reportHolds();
	LinkAudioStreamSeam::setReportHold(true);
	std::thread audio([&] { stream.process(mix.data(), mix.size(), Rate); });
	// Whatever fails below, the held period is released and joined before locals are destroyed.
	struct ReleaseAndJoin {
		std::thread& thread;
		~ReleaseAndJoin()
		{
			LinkAudioStreamSeam::setReportHold(false);
			if (thread.joinable()) { thread.join(); }
		}
	} guard{audio};
	QVERIFY2(waitForReportHolds(holdsBefore + 1, 5000), "the audio thread never reached the report hold");

	QVERIFY2(stream.configure(AudioStreamConfig{}, &why), why.c_str());   // disable, period still held
	QVERIFY(!stream.report().running);
	LinkAudioStreamSeam::setReportHold(false);
	audio.join();
	QCOMPARE(stream.report().primed, false);   // the old period's verdict must not resurrect primed
	QVERIFY(!stream.report().running);
}
void LinkAudioStreamTest::anInFlightPeriodDoesNotRestorePrimedAfterReconfigure() {
	// The same held period, landed across a reconfiguration to a fresh enabled stream instead
	// of a disable: the new configuration must not report the old period's primed verdict.
	constexpr std::size_t Period = 480;
	LinkAudioStream stream;
	std::string why;
	QVERIFY2(stream.configure(receiver(5), &why), why.c_str());
	std::vector<SampleFrame> mix(Period, SampleFrame(0.f, 0.f));
	stream.process(mix.data(), mix.size(), Rate);   // warmup: learn the rate, take the epoch
	std::vector<float> incoming(960 * AudioChannels, 1.f);
	QCOMPARE(LinkAudioStreamTestAccess::writeRx(stream, incoming.data(), 960), std::size_t{960});

	const std::uint64_t holdsBefore = LinkAudioStreamSeam::reportHolds();
	LinkAudioStreamSeam::setReportHold(true);
	std::thread audio([&] { stream.process(mix.data(), mix.size(), Rate); });
	struct ReleaseAndJoin {
		std::thread& thread;
		~ReleaseAndJoin()
		{
			LinkAudioStreamSeam::setReportHold(false);
			if (thread.joinable()) { thread.join(); }
		}
	} guard{audio};
	QVERIFY2(waitForReportHolds(holdsBefore + 1, 5000), "the audio thread never reached the report hold");

	QVERIFY2(stream.configure(receiver(5), &why), why.c_str());   // reconfigure, period still held
	QVERIFY(stream.report().running);
	LinkAudioStreamSeam::setReportHold(false);
	audio.join();
	QCOMPARE(stream.report().primed, false);   // stale verdict masked; no new period has primed yet

	// The normal path still works on the new configuration: fresh audio primes it again.
	stream.process(mix.data(), mix.size(), Rate);
	QCOMPARE(LinkAudioStreamTestAccess::writeRx(stream, incoming.data(), 960), std::size_t{960});
	stream.process(mix.data(), mix.size(), Rate);
	QCOMPARE(stream.report().primed, true);
	QVERIFY2(stream.configure(AudioStreamConfig{}, &why), why.c_str());
}
