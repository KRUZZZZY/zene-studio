/*
 * HardwareIoTestRouting.h - included by HardwareIoTest.cpp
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

void HardwareIoTest::anUndoCancelsThePingItRequested() {
	QVERIFY(ok(QStringLiteral("mixer.hardware_insert"), {{QStringLiteral("channel"), ch(1)}, {QStringLiteral("enabled"), true},
		{QStringLiteral("send"), QStringLiteral("9/10")}, {QStringLiteral("return"), QStringLiteral("3")}}));
	QVERIFY(ok(QStringLiteral("mixer.hardware_insert_ping"), {{QStringLiteral("channel"), ch(1)}}));
	auto& insert = Engine::mixer()->mixerChannel(1)->m_hardwareIo.insert;
	QVERIFY(insert.pingState() != HardwareInsert::PingState::Idle);  // the click is in flight

	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QVERIFY2(insert.pingState() == HardwareInsert::PingState::Idle,
		"the undone ping can still land a measured latency after the undo");

	QVERIFY(run(QStringLiteral("control.undo")).ok);  // the insert itself
	QVERIFY(!Engine::mixer()->mixerChannel(1)->m_hardwareIo.insert.enabled());
}
void HardwareIoTest::anEmptyIoSetupAddsNoUndoStep() {
	const int depthBefore = Engine::projectJournal()->undoDepth();
	QVERIFY(ok(QStringLiteral("audio.io_setup"), QJsonObject{}));
	QCOMPARE(Engine::projectJournal()->undoDepth(), depthBefore);
}
void HardwareIoTest::settingHardwareOutputToItsCurrentRouteAddsNoUndoStep() {
	const QString id = ch(1);
	QVERIFY(ok(QStringLiteral("mixer.hardware_output"), {{QStringLiteral("channel"), id}, {QStringLiteral("output"), QStringLiteral("default")}}));
	const int depthBefore = Engine::projectJournal()->undoDepth();
	QVERIFY(ok(QStringLiteral("mixer.hardware_output"), {{QStringLiteral("channel"), id}, {QStringLiteral("output"), QStringLiteral("default")}}));
	QCOMPARE(Engine::projectJournal()->undoDepth(), depthBefore);

	QVERIFY(ok(QStringLiteral("mixer.hardware_output"), {{QStringLiteral("channel"), id}, {QStringLiteral("output"), QStringLiteral("3/4")}}));
	const int depthBefore2 = Engine::projectJournal()->undoDepth();
	QVERIFY(ok(QStringLiteral("mixer.hardware_output"), {{QStringLiteral("channel"), id}, {QStringLiteral("output"), QStringLiteral("3/4")}}));
	QCOMPARE(Engine::projectJournal()->undoDepth(), depthBefore2);
}
void HardwareIoTest::aCancelledPingIsNotRevivedByAPeriodThatHadReadTheRequest() {
	HardwareInsert insert;

	// The period read the request; the undo calls the ping off; the period claims the
	// request anyway: the claim must not bring the ping back.
	insert.requestPing();
	const auto requested = insert.pingWord();
	insert.cancelPing();
	QVERIFY2(!insert.claimPing(requested), "a period that had read the request put the ping back after the cancel");
	QCOMPARE(static_cast<int>(insert.pingState()), static_cast<int>(HardwareInsert::PingState::Idle));
	QCOMPARE(insert.settings().measured, -1);

	// The click is on its way; the undo calls the ping off; the period hears the click and
	// publishes what it measured: the answer must not land either.
	insert.requestPing();
	QVERIFY(insert.claimPing(insert.pingWord()));
	QCOMPARE(static_cast<int>(insert.pingState()), static_cast<int>(HardwareInsert::PingState::Waiting));
	const auto waiting = insert.pingWord();
	insert.cancelPing();
	QVERIFY2(!insert.publishPingResult(waiting, 1234), "a ping that was called off published its measurement");
	QCOMPARE(static_cast<int>(insert.pingState()), static_cast<int>(HardwareInsert::PingState::Idle));
	QCOMPARE(insert.settings().measured, -1);
}
void HardwareIoTest::aDeviceResetDropsAPingRequestedAtTheOldRate() {
	AudioEngine* engine = Engine::audioEngine();
	const f_cnt_t frames = engine->framesPerPeriod();
	QVERIFY(frames > 0);
	const sample_rate_t oldRate = engine->outputSampleRate() + 1;  // the rate the device ran at before the reset
	QVERIFY(oldRate > 0);
	HardwareInsert insert;
	HardwareInsert::Settings on;
	on.enabled = true;
	on.ret = {10000, 2};  // no engine input can accidentally complete the ping
	insert.setSettings(on, frames);

	// The request carries the rate the device ran at when it was made; the click it asks for is the
	// next period's. A device reset in between means that period runs at another rate, so the click
	// would go out into a loop it was never asked for. The request must be dropped instead, and no
	// click may reach the send.
	insert.requestPingAt(oldRate);
	std::vector<SampleFrame> block(static_cast<std::size_t>(frames), SampleFrame{});
	insert.process(block.data(), frames, *engine);
	QCOMPARE(static_cast<int>(insert.pingState()), static_cast<int>(HardwareInsert::PingState::Idle));
	QCOMPARE(insert.settings().measured, -1);
	const SampleFrame* dropped = insert.takeSend();
	QVERIFY(dropped != nullptr);
	for (f_cnt_t f = 0; f < frames; ++f)
	{
		const SampleFrame& frame = dropped[static_cast<std::size_t>(f)];
		QVERIFY2(std::abs(frame[0]) < HardwareInsert::PingLevel / 2
			&& std::abs(frame[1]) < HardwareInsert::PingLevel / 2,
			"a ping requested at the old rate clicked into the reset device");
	}

	// A request made at the rate the device now runs at still sends its click and waits for the answer.
	insert.requestPing();
	std::vector<SampleFrame> next(static_cast<std::size_t>(frames), SampleFrame{});
	insert.process(next.data(), frames, *engine);
	QCOMPARE(static_cast<int>(insert.pingState()), static_cast<int>(HardwareInsert::PingState::Waiting));
	const SampleFrame* click = insert.takeSend();
	QVERIFY(click != nullptr);
	QVERIFY2(std::abs(click[0][0] - HardwareInsert::PingLevel) < 1e-6f
		&& std::abs(click[0][1] - HardwareInsert::PingLevel) < 1e-6f,
		"a ping at the rate the device runs at no longer clicks");
}

void HardwareIoTest::aDeviceReplacementCancelsARequestedPing() {
	AudioEngine* engine = Engine::audioEngine();
	const f_cnt_t frames = engine->framesPerPeriod();
	const sample_rate_t rate = engine->outputSampleRate();
	QVERIFY(frames > 0);
	QVERIFY2(rate > 0, "the engine reports no output rate to replace its device at");
	HardwareInsert& insert = Engine::mixer()->mixerChannel(2)->m_hardwareIo.insert;
	HardwareInsert::Settings on;
	on.enabled = true;
	on.ret = {10000, 2};  // no engine input can accidentally complete the ping
	insert.setSettings(on, frames);
	insert.requestPing();
	QCOMPARE(static_cast<int>(insert.pingState()), static_cast<int>(HardwareInsert::PingState::Requested));

	{
		DeviceReplacement replacement(engine);
		replacement.replaceAt(rate);
		// The replacement kept the rate, so the rate guard in process() cannot see it: the swap
		// itself has to call the ping off, before any period runs.
		QCOMPARE(engine->outputSampleRate(), rate);
		QVERIFY2(insert.pingState() == HardwareInsert::PingState::Idle,
			"a ping requested before the device was replaced survived the swap");
		QCOMPARE(insert.settings().measured, -1);

		// The next period sends the channel's own block: no click, no blanked period.
		std::vector<SampleFrame> block(static_cast<std::size_t>(frames), SampleFrame(0.25f, 0.25f));
		insert.process(block.data(), frames, *engine);
		QCOMPARE(static_cast<int>(insert.pingState()), static_cast<int>(HardwareInsert::PingState::Idle));
		const SampleFrame* sent = insert.takeSend();
		QVERIFY(sent != nullptr);
		QVERIFY2(sendCarries(sent, frames, 0.25f), "the period after the swap sent a click, or a blanked block");
		QCOMPARE(insert.settings().measured, -1);
	}
	insert.setSettings(HardwareInsert::Settings{}, frames);  // the channel is as it was
}
void HardwareIoTest::aDeviceReplacementCancelsAWaitingPing() {
	AudioEngine* engine = Engine::audioEngine();
	const f_cnt_t frames = engine->framesPerPeriod();
	const sample_rate_t rate = engine->outputSampleRate();
	QVERIFY(frames > 0);
	QVERIFY2(rate > 0, "the engine reports no output rate to replace its device at");
	HardwareInsert& insert = Engine::mixer()->mixerChannel(1)->m_hardwareIo.insert;
	HardwareInsert::Settings loop;
	loop.enabled = true;
	loop.send = {2, 2};  // the send pair, outputs 3/4
	loop.ret = {0, 2};   // inputs 1/2: the capture the test stages
	insert.setSettings(loop, frames);
	insert.requestPing();
	engine->renderNextPeriod();  // the period claims the request: the click is on its way
	QCOMPARE(static_cast<int>(insert.pingState()), static_cast<int>(HardwareInsert::PingState::Waiting));

	{
		DeviceReplacement replacement(engine);
		replacement.replaceAt(rate);
		QCOMPARE(engine->outputSampleRate(), rate);
		QVERIFY2(insert.pingState() == HardwareInsert::PingState::Idle,
			"a ping already waiting for its answer survived the swap");

		// The answer arrives after the replacement, above the threshold: the cancelled ping must not
		// land it as a measurement of the device that is gone.
		std::vector<SampleFrame> answer(static_cast<std::size_t>(frames), SampleFrame{});
		answer[0] = SampleFrame(HardwareInsert::PingLevel, HardwareInsert::PingLevel);
		engine->pushInputFrames(answer.data(), frames);
		engine->renderNextPeriod();
		QCOMPARE(static_cast<int>(insert.pingState()), static_cast<int>(HardwareInsert::PingState::Idle));
		QVERIFY2(insert.settings().measured == -1, "the cancelled ping landed the answer that arrived after the swap");
	}
	insert.setSettings(HardwareInsert::Settings{}, frames);  // the channel is as it was
}
void HardwareIoTest::everythingSurvivesASaveAndLoad() {
	Mixer* mixer = Engine::mixer();
	mixer->clear();  // a project with nothing routed
	while (mixer->numChannels() <= 2) { mixer->createChannel(); }
	QDomDocument plain;
	QDomElement plainMixer = plain.createElement(QStringLiteral("mixer"));
	plain.appendChild(plainMixer);
	mixer->saveSettings(plain, plainMixer);
	QVERIFY2(!plain.toString().contains(QStringLiteral("hardware")) && !plain.toString().contains(QStringLiteral("cue")),
		"a project that routes nothing to the hardware saves none of it");

	QVERIFY(ok(QStringLiteral("mixer.hardware_output"), {{QStringLiteral("channel"), ch(2)}, {QStringLiteral("output"), QStringLiteral("5/6")}}));
	QVERIFY(ok(QStringLiteral("mixer.cue_send"), {{QStringLiteral("channel"), ch(2)}, {QStringLiteral("cue"), QStringLiteral("B")},
		{QStringLiteral("level"), 0.7}, {QStringLiteral("pan"), 0.25}, {QStringLiteral("pre_fader"), false}}));
	QVERIFY(ok(QStringLiteral("mixer.cue_master"), {{QStringLiteral("cue"), QStringLiteral("B")}, {QStringLiteral("name"), QStringLiteral("Drummer")},
		{QStringLiteral("output"), QStringLiteral("7/8")}, {QStringLiteral("level"), 0.8}, {QStringLiteral("follow_listen"), false},
		{QStringLiteral("listen_to"), QStringLiteral("cue")}}));
	QVERIFY(ok(QStringLiteral("mixer.hardware_insert"), {{QStringLiteral("channel"), ch(2)}, {QStringLiteral("enabled"), true},
		{QStringLiteral("send"), QStringLiteral("9/10")}, {QStringLiteral("return"), QStringLiteral("3")}, {QStringLiteral("mix"), 0.5},
		{QStringLiteral("latency_frames"), 123}}));
	QDomDocument doc;
	QDomElement element = doc.createElement(QStringLiteral("mixer"));
	doc.appendChild(element);
	mixer->saveSettings(doc, element);
	mixer->clear();
	QVERIFY(hardwareio::cueMaster(1) == hardwareio::CueMaster{});
	mixer->loadSettings(element);

	verifyLoaded(*mixer);
	mixer->clear();
}
void HardwareIoTest::nonFiniteCueSettingsSanitizeToDefaults() {
	// A hand-edited project can carry level="nan" / pan="nan": std::clamp lets NaN through,
	// and it contaminates the cue's output samples. Loading must sanitize to the defaults.
	QDomDocument doc;
	QDomElement channelElement = doc.createElement(QStringLiteral("mixerchannel"));
	doc.appendChild(channelElement);
 QDomElement element = doc.createElement(QStringLiteral("hardwareio"));
 channelElement.appendChild(element);
 QDomElement cue = doc.createElement(QStringLiteral("cue"));
 cue.setAttribute(QStringLiteral("index"), 0);
 cue.setAttribute(QStringLiteral("level"), QStringLiteral("nan"));
 cue.setAttribute(QStringLiteral("pan"), QStringLiteral("nan"));
 element.appendChild(cue);
 ChannelHardwareIo loaded;
	 loaded.load(channelElement, Engine::audioEngine()->framesPerPeriod());
 QVERIFY(std::isfinite(loaded.cues[0].level) && std::isfinite(loaded.cues[0].pan));
 QCOMPARE(loaded.cues[0].level, 0.f);  // the attribute's own default: no send
 QCOMPARE(loaded.cues[0].pan, 0.f);    // centred

 QDomDocument mixDoc;
 QDomElement mixerElement = mixDoc.createElement(QStringLiteral("mixer"));
 mixDoc.appendChild(mixerElement);
 QDomElement cuemix = mixDoc.createElement(QStringLiteral("cuemix"));
 cuemix.setAttribute(QStringLiteral("index"), 0);
 cuemix.setAttribute(QStringLiteral("level"), QStringLiteral("nan"));
 mixerElement.appendChild(cuemix);
 hardwareio::loadMixer(mixerElement);
 QVERIFY(std::isfinite(hardwareio::cueMaster(0).level));
 QCOMPARE(hardwareio::cueMaster(0).level, 1.f);  // the cuemix's default level
 hardwareio::resetMixer();
}
void HardwareIoTest::nonFiniteCueFieldsAreRefused() {
	// A NaN is not a number in 0..2, but 'level < 0 || level > 2' (and the pan check) is false for it,
	// so a NaN passed the guard and became the send's level - saved with the project and summed into the
	// cue's output. The guard refuses what is not a finite number inside its range, as mixer.masking's
	// inRange() does, and a refused call changes nothing.
	const double nan = std::nan("");
	Mixer* mixer = Engine::mixer();
	while (mixer->numChannels() <= 2) { mixer->createChannel(); }
	QVERIFY(ok(QStringLiteral("mixer.cue_send"), {{QStringLiteral("channel"), ch(1)}, {QStringLiteral("cue"), QStringLiteral("C")},
		{QStringLiteral("level"), 0.5}, {QStringLiteral("pan"), 0.25}}));
	const hardwareio::CueSend before = mixer->mixerChannel(1)->m_hardwareIo.cues[2];

	const ControlResult badLevel = run(QStringLiteral("mixer.cue_send"), {{QStringLiteral("channel"), ch(1)},
		{QStringLiteral("cue"), QStringLiteral("C")}, {QStringLiteral("level"), nan}});
	QVERIFY2(!badLevel.ok, "a NaN level is not a number in 0..2");
	QCOMPARE(badLevel.errorKind, ControlErrorKind::InvalidArgs);
	QVERIFY2(!badLevel.result.contains(QStringLiteral("__transaction")), "a refused cue_send records no undo step");
	const ControlResult badPan = run(QStringLiteral("mixer.cue_send"), {{QStringLiteral("channel"), ch(1)},
		{QStringLiteral("cue"), QStringLiteral("C")}, {QStringLiteral("pan"), nan}});
	QVERIFY2(!badPan.ok, "a NaN pan is not a number in -1..1");
	QCOMPARE(badPan.errorKind, ControlErrorKind::InvalidArgs);
	QVERIFY2(mixer->mixerChannel(1)->m_hardwareIo.cues[2] == before, "a refused cue_send leaves the send it was given");

	QVERIFY(ok(QStringLiteral("mixer.cue_master"), {{QStringLiteral("cue"), QStringLiteral("D")}, {QStringLiteral("level"), 0.4}}));
	const ControlResult badMaster = run(QStringLiteral("mixer.cue_master"), {{QStringLiteral("cue"), QStringLiteral("D")},
		{QStringLiteral("level"), nan}});
	QVERIFY2(!badMaster.ok, "a NaN cue master level is not a number in 0..2");
	QCOMPARE(badMaster.errorKind, ControlErrorKind::InvalidArgs);
	QVERIFY2(std::isfinite(hardwareio::cueMaster(3).level) && hardwareio::cueMaster(3).level == 0.4f,
		"a refused cue_master leaves the cue master it was given");

	// The edges of both ranges stay accepted: the guard refuses what is not a number, not the limits.
	QVERIFY(ok(QStringLiteral("mixer.cue_send"), {{QStringLiteral("channel"), ch(1)}, {QStringLiteral("cue"), QStringLiteral("C")},
		{QStringLiteral("level"), 2.0}, {QStringLiteral("pan"), -1.0}}));
	QCOMPARE(mixer->mixerChannel(1)->m_hardwareIo.cues[2].level, 2.f);
	QCOMPARE(mixer->mixerChannel(1)->m_hardwareIo.cues[2].pan, -1.f);
	mixer->mixerChannel(1)->m_hardwareIo.clear();
	hardwareio::resetMixer();
}
void HardwareIoTest::malformedOutputKeepsTheDefaultRoute() {
	QDomDocument doc;
	QDomElement channelElement = doc.createElement(QStringLiteral("mixerchannel"));
	doc.appendChild(channelElement);
	QDomElement element = doc.createElement(QStringLiteral("hardwareio"));
	element.setAttribute(QStringLiteral("output"), QStringLiteral("3/5"));
	channelElement.appendChild(element);

	ChannelHardwareIo io;
	io.load(channelElement, Engine::audioEngine()->framesPerPeriod());
	QVERIFY2(!io.outputSet, "a route that does not parse must not replace the default");
	QVERIFY2(io.effectiveOutput(true) == (audioio::Destination{0, 2}),
		"the master must keep its default route (the outputs 1/2)");

	QDomElement noneChannel = doc.createElement(QStringLiteral("mixerchannel"));
	doc.appendChild(noneChannel);
	QDomElement noneElement = doc.createElement(QStringLiteral("hardwareio"));
	noneElement.setAttribute(QStringLiteral("output"), QStringLiteral("none"));
	noneChannel.appendChild(noneElement);

	ChannelHardwareIo none;
	none.load(noneChannel, Engine::audioEngine()->framesPerPeriod());
	QVERIFY(none.outputSet);
	QVERIFY(none.effectiveOutput(true).none());
}
void HardwareIoTest::malformedDuplicateCueOutputKeepsItsPreviousDefaultSemantics() {
	QDomDocument doc;
	QDomElement mixerElement = doc.createElement(QStringLiteral("mixer"));
	doc.appendChild(mixerElement);
	for (const QString& output : {QStringLiteral("3"), QStringLiteral("3/5")})
	{
		QDomElement cue = doc.createElement(QStringLiteral("cuemix"));
		cue.setAttribute(QStringLiteral("index"), 0);
		cue.setAttribute(QStringLiteral("output"), output);
		mixerElement.appendChild(cue);
	}

	// Before the shared parser refactor, the later malformed record set the cue back to its
	// default (nowhere) instead of retaining the earlier record's route.
	hardwareio::loadMixer(mixerElement);
	QVERIFY(hardwareio::cueMaster(0).output.none());
	hardwareio::resetMixer();
}
void HardwareIoTest::channelCueLoadsRequireExplicitIndices() {
	bool ignored = true;
	for (const bool omitIndex : {true, false})
	{
		QDomDocument doc;
		QDomElement channel = doc.createElement(QStringLiteral("channel"));
		doc.appendChild(channel);
		QDomElement hardware = doc.createElement(QStringLiteral("hardwareio"));
		channel.appendChild(hardware);
		QDomElement cue = doc.createElement(QStringLiteral("cue"));
		if (!omitIndex) { cue.setAttribute(QStringLiteral("index"), QStringLiteral("broken")); }
		cue.setAttribute(QStringLiteral("level"), QStringLiteral("0.75"));
		hardware.appendChild(cue);

		ChannelHardwareIo io;
		io.load(channel, Engine::audioEngine()->framesPerPeriod());
		ignored = ignored && io.cues[0] == hardwareio::CueSend{};
	}
	QVERIFY(ignored);
}
void HardwareIoTest::cueMasterLoadsRequireExplicitIndices() {
	bool ignored = true;
	for (const bool omitIndex : {true, false})
	{
		QDomDocument doc;
		QDomElement mixer = doc.createElement(QStringLiteral("mixer"));
		doc.appendChild(mixer);
		QDomElement cue = doc.createElement(QStringLiteral("cuemix"));
		if (!omitIndex) { cue.setAttribute(QStringLiteral("index"), QStringLiteral("broken")); }
		cue.setAttribute(QStringLiteral("name"), QStringLiteral("Invalid cue"));
		mixer.appendChild(cue);

		hardwareio::loadMixer(mixer);
		ignored = ignored && hardwareio::cueMaster(0) == hardwareio::CueMaster{};
	}
	QVERIFY(ignored);
}
void HardwareIoTest::malformedPrefaderKeepsItsDefault() {
	// "prefader" defaults to true. A malformed value ("abc") is not a zero: it must keep the default,
	// while a well-formed "0" still switches the send to post-fader.
	QDomDocument doc;
	QDomElement channelElement = doc.createElement(QStringLiteral("mixerchannel"));
	doc.appendChild(channelElement);
	QDomElement element = doc.createElement(QStringLiteral("hardwareio"));
	channelElement.appendChild(element);
	QDomElement malformed = doc.createElement(QStringLiteral("cue"));
	malformed.setAttribute(QStringLiteral("index"), 0);
	malformed.setAttribute(QStringLiteral("level"), QStringLiteral("0.5"));
	malformed.setAttribute(QStringLiteral("prefader"), QStringLiteral("abc"));
	element.appendChild(malformed);
	QDomElement zero = doc.createElement(QStringLiteral("cue"));
	zero.setAttribute(QStringLiteral("index"), 1);
	zero.setAttribute(QStringLiteral("level"), QStringLiteral("0.5"));
	zero.setAttribute(QStringLiteral("prefader"), QStringLiteral("0"));
	element.appendChild(zero);
	ChannelHardwareIo loaded;
	loaded.load(channelElement, Engine::audioEngine()->framesPerPeriod());
	QVERIFY(loaded.cues[0].preFader);   // malformed: the default, pre-fader
	QVERIFY(!loaded.cues[1].preFader);  // "0" is a real value: post-fader
}
void HardwareIoTest::malformedListenKeepsItsDefault() {
	// A cue master's "listen" defaults to true. A malformed value ("abc") must keep the default,
	// while a well-formed "0" still stops the cue following the listen.
	QDomDocument mixDoc;
	QDomElement mixerElement = mixDoc.createElement(QStringLiteral("mixer"));
	mixDoc.appendChild(mixerElement);
	QDomElement malformedMix = mixDoc.createElement(QStringLiteral("cuemix"));
	malformedMix.setAttribute(QStringLiteral("index"), 0);
	malformedMix.setAttribute(QStringLiteral("listen"), QStringLiteral("abc"));
	mixerElement.appendChild(malformedMix);
	QDomElement zeroMix = mixDoc.createElement(QStringLiteral("cuemix"));
	zeroMix.setAttribute(QStringLiteral("index"), 1);
	zeroMix.setAttribute(QStringLiteral("listen"), QStringLiteral("0"));
	mixerElement.appendChild(zeroMix);
	hardwareio::loadMixer(mixerElement);
	QVERIFY(hardwareio::cueMaster(0).followListen);   // malformed: the default, follows listen
	QVERIFY(!hardwareio::cueMaster(1).followListen);  // "0" switches it off
	hardwareio::resetMixer();
}
