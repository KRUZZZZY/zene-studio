/*
 * HardwareIoTest.cpp - hardware outputs, cue mixes and hardware inserts (0.5.0 F1)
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

// Complete fixture method definitions; included once after the fixture declaration.

void HardwareIoTest::changingReturnRouteDropsQueuedFrames() {
	AudioEngine* engine = Engine::audioEngine();
	const f_cnt_t fpp = engine->framesPerPeriod();
	QVERIFY(fpp > 0);
	const f_cnt_t capturedFrames = 2 * fpp;
	MixerChannel* channel = Engine::mixer()->mixerChannel(1);
	HardwareInsert& insert = channel->m_hardwareIo.insert;
	insert.setSettings(HardwareInsert::Settings{}, fpp);

	std::vector<SampleFrame> captured(static_cast<std::size_t>(capturedFrames), SampleFrame(0.25f, 0.5f));
	engine->pushInputFrames(captured.data(), capturedFrames);
	engine->renderNextPeriod();
	QCOMPARE(engine->inputBufferFrames(), capturedFrames);

	HardwareInsert::Settings settings;
	settings.enabled = true;
	settings.ret = {0, 2};
	settings.mix = 1.f;
	settings.latencyOverride = 0;
	insert.setSettings(settings, fpp);

	std::vector<SampleFrame> first(static_cast<std::size_t>(fpp), SampleFrame{});
	insert.process(first.data(), fpp, *engine);
	bool firstMatches = true;
	for (f_cnt_t f = 0; f < fpp; ++f)
	{
		firstMatches = firstMatches && first[static_cast<std::size_t>(f)][0] == 0.25f
			&& first[static_cast<std::size_t>(f)][1] == 0.5f;
	}

	std::vector<SampleFrame> newCapture(static_cast<std::size_t>(capturedFrames), SampleFrame(-0.75f, 0.125f));
	settings.ret = {1, 1};
	insert.setSettings(settings, fpp);
	channel->m_muteModel.setValue(true);
	engine->pushInputFrames(newCapture.data(), capturedFrames);
	engine->renderNextPeriod();
	channel->m_muteModel.setValue(false);
	const bool newCaptureReady = engine->inputBufferFrames() == capturedFrames;

	std::vector<SampleFrame> afterRouteChange(static_cast<std::size_t>(fpp), SampleFrame{});
	insert.process(afterRouteChange.data(), fpp, *engine);
	bool newRouteMatches = true;
	for (f_cnt_t f = 0; f < fpp; ++f)
	{
		newRouteMatches = newRouteMatches && afterRouteChange[static_cast<std::size_t>(f)][0] == 0.125f
			&& afterRouteChange[static_cast<std::size_t>(f)][1] == 0.125f;
	}
	insert.setSettings(HardwareInsert::Settings{}, fpp);
	QVERIFY(newCaptureReady);
	QVERIFY(firstMatches);
	QVERIFY(newRouteMatches);
}
void HardwareIoTest::destinationsParse() {
	audioio::Side outputs;
	outputs.channels = 6;
	outputs.buses = {{QStringLiteral("Phones"), 2, 2}};
	audioio::Destination d;
	QVERIFY(audioio::parseDestination(QStringLiteral("3/4"), outputs, &d, nullptr) && d == (audioio::Destination{2, 2}));
	QVERIFY(audioio::parseDestination(QStringLiteral("5"), outputs, &d, nullptr) && d == (audioio::Destination{4, 1}));
	QVERIFY(audioio::parseDestination(QStringLiteral("phones"), outputs, &d, nullptr) && d == (audioio::Destination{2, 2}));
	QVERIFY(audioio::parseDestination(QStringLiteral("none"), outputs, &d, nullptr) && d.none());
	QString error;
	QVERIFY(!audioio::parseDestination(QStringLiteral("3/5"), outputs, &d, &error) && !error.isEmpty());
	QVERIFY(!audioio::parseDestination(QStringLiteral("0"), outputs, &d, nullptr));
	QVERIFY(!audioio::parseDestination(QStringLiteral("Talkback"), outputs, &d, nullptr));
	// A number names a channel of the side it is read on: it must be one of its channels
	// (cluster new-p8-269: a destination beyond the side's count was accepted and stored).
	audioio::Side twoOutputs;
	twoOutputs.channels = 2;
	QVERIFY(!audioio::parseDestination(QStringLiteral("3"), twoOutputs, &d, &error));
	QVERIFY(!error.isEmpty());
	error.clear();
	QVERIFY(!audioio::parseDestination(QStringLiteral("2/3"), twoOutputs, &d, &error));
	QVERIFY(!error.isEmpty());
	error.clear();
	QVERIFY(!audioio::parseDestination(QStringLiteral("127"), twoOutputs, &d, &error));
	QVERIFY(!error.isEmpty());
	QCOMPARE(audioio::destinationLabel({2, 2}, outputs), QStringLiteral("Phones"));
	QCOMPARE(audioio::channelLabel({4, 1}), QStringLiteral("5"));
}
void HardwareIoTest::theInterfaceIsNamedPerDeviceAndUndone() {
	const QString key = audioio::currentDeviceKey();
	const QJsonObject before = audioio::storedEntry(key);
	const QJsonObject outputsSetup{{QStringLiteral("channels"), 4},
		{QStringLiteral("names"), QJsonArray{QStringLiteral("Main L"), QStringLiteral("Main R"), QStringLiteral("HP L"), QStringLiteral("HP R")}},
		{QStringLiteral("buses"), QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("Main")}, {QStringLiteral("channels"), QStringLiteral("1/2")}},
			QJsonObject{{QStringLiteral("name"), QStringLiteral("Phones")}, {QStringLiteral("channels"), QStringLiteral("3/4")}}}}};
	const QJsonArray inputNames{QStringLiteral("Input 1"), QStringLiteral("Input 2"), QStringLiteral("Input 3"), QStringLiteral("Input 4"),
		QStringLiteral("Input 5"), QStringLiteral("Input 6"), QStringLiteral("Input 7"), QStringLiteral("Input 8")};
	const QJsonObject setupArgs{{QStringLiteral("outputs"), outputsSetup},
		{QStringLiteral("inputs"), QJsonObject{{QStringLiteral("names"), inputNames}}}};
	QVERIFY(ok(QStringLiteral("audio.io_setup"), setupArgs));
	const ControlResult list = run(QStringLiteral("audio.io_list"));
	QVERIFY(list.ok);
	const QJsonObject outputs = list.result.value(QStringLiteral("outputs")).toObject();
	const QJsonObject inputs = list.result.value(QStringLiteral("inputs")).toObject();
	QCOMPARE(outputs.value(QStringLiteral("requested")).toInt(), 4);
	QCOMPARE(outputs.value(QStringLiteral("granted")).toInt(), 2);  // the Dummy opens a stereo pair
	QCOMPARE(inputs.value(QStringLiteral("channels")).toArray().size(), inputs.value(QStringLiteral("requested")).toInt());
	QCOMPARE(outputs.value(QStringLiteral("buses")).toArray().at(1).toObject().value(QStringLiteral("name")).toString(), QStringLiteral("Phones"));
	QCOMPARE(outputs.value(QStringLiteral("channels")).toArray().at(2).toObject().value(QStringLiteral("name")).toString(), QStringLiteral("HP L"));
	const ControlResult routed = run(QStringLiteral("mixer.hardware_output"), {{QStringLiteral("channel"), ch(1)}, {QStringLiteral("output"), QStringLiteral("Phones")}});
	QVERIFY(routed.ok);
	const QJsonObject output = routed.result.value(QStringLiteral("output")).toObject();
	QCOMPARE(output.value(QStringLiteral("channels")).toString(), QStringLiteral("3/4"));
	QCOMPARE(output.value(QStringLiteral("status")).toString(), QStringLiteral("stereo_backend"));  // routed nowhere, and said so
	QCOMPARE(run(QStringLiteral("audio.io_setup"), {{QStringLiteral("outputs"), QJsonObject{{QStringLiteral("buses"), QJsonArray{
		QJsonObject{{QStringLiteral("name"), QStringLiteral("A")}, {QStringLiteral("channels"), QStringLiteral("1/2")}},
		QJsonObject{{QStringLiteral("name"), QStringLiteral("B")}, {QStringLiteral("channels"), QStringLiteral("2")}}}}}}}).errorKind,
		ControlErrorKind::InvalidArgs);  // overlapping buses
	QVERIFY(run(QStringLiteral("control.undo")).ok);  // the route
	QVERIFY(run(QStringLiteral("control.undo")).ok);  // the setup
	QVERIFY(audioio::storedEntry(key) == before);
}
void HardwareIoTest::aWronglyTypedBusesFieldIsRefusedAndKeepsTheBuses() {
	// cluster new-p15-262: a 'buses' value that is not an array must not reach audioio::parseSide, whose
	// toArray() reads it as no buses: that would save the side with its buses erased and report success.
	// The command's args schema types 'buses' as an array and is checked before the handler, so the call
	// fails as InvalidArgs, the stored setup keeps its buses and the refused call costs no undo step.
	const QString key = audioio::currentDeviceKey();
	const QJsonObject before = audioio::storedEntry(key);
	const QJsonObject withBuses{{QStringLiteral("channels"), 4}, {QStringLiteral("names"), QJsonArray{QStringLiteral("Main L"),
		QStringLiteral("Main R"), QStringLiteral("HP L"), QStringLiteral("HP R")}}, {QStringLiteral("buses"), QJsonArray{
		QJsonObject{{QStringLiteral("name"), QStringLiteral("Main")}, {QStringLiteral("channels"), QStringLiteral("1/2")}},
		QJsonObject{{QStringLiteral("name"), QStringLiteral("Phones")}, {QStringLiteral("channels"), QStringLiteral("3/4")}}}}};
	QVERIFY(ok(QStringLiteral("audio.io_setup"), {{QStringLiteral("outputs"), withBuses}}));
	const QJsonObject stored = audioio::storedEntry(key);
	const int depth = Engine::projectJournal()->undoDepth();
	struct WrongType { const char* label; QJsonValue value; };
	const WrongType wrong[] = {
		{"null", QJsonValue(QJsonValue::Null)},
		{"a string", QJsonValue(QStringLiteral("Phones"))},
		{"a number", QJsonValue(5)},
		{"an object", QJsonValue(QJsonObject{{QStringLiteral("name"), QStringLiteral("Main")}})}};
	for (const WrongType& one : wrong)
	{
		for (const QString& side : {QStringLiteral("outputs"), QStringLiteral("inputs")})
		{
			const ControlResult refused = run(QStringLiteral("audio.io_setup"),
				{{side, QJsonObject{{QStringLiteral("buses"), one.value}}}});
			QVERIFY2(audioio::storedEntry(key) == stored, one.label);  // first: the symptom is the erased buses
			QVERIFY2(!refused.ok, one.label);
			QCOMPARE(refused.errorKind, ControlErrorKind::InvalidArgs);
			QVERIFY2(refused.errorMessage.contains(QStringLiteral("buses")), qPrintable(refused.errorMessage));
			QCOMPARE(Engine::projectJournal()->undoDepth(), depth);
		}
	}
	const QJsonArray listed = run(QStringLiteral("audio.io_list")).result.value(QStringLiteral("outputs")).toObject()
		.value(QStringLiteral("buses")).toArray();
	QCOMPARE(listed.size(), 2);
	QCOMPARE(listed.at(0).toObject().value(QStringLiteral("name")).toString(), QStringLiteral("Main"));
	QCOMPARE(listed.at(1).toObject().value(QStringLiteral("name")).toString(), QStringLiteral("Phones"));
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QVERIFY(audioio::storedEntry(key) == before);
}
void HardwareIoTest::aMalformedSetupStoreIsNeverReplaced() {
	ConfigManager* config = ConfigManager::inst();
	const QString section = QStringLiteral("audioio");
	const QString attribute = QStringLiteral("setups");
	const QString stored = config->value(section, attribute);
	const QString key = audioio::currentDeviceKey();
	const QStringList unreadable{QStringLiteral("{\"Other device\": {\"outputs\": {"), QStringLiteral("[1, 2]")};
	for (const QString& text : unreadable)
	{
		config->setValue(section, attribute, text);
		QString error;
		const bool written = audioio::writeSetup(key, audioio::setupFor(key, 2), &error);
		audioio::restoreEntry(key, QJsonObject{});
		const QString after = config->value(section, attribute);
		config->setValue(section, attribute, stored);  // put back what the config held
		QVERIFY2(!written, qPrintable(text));
		QVERIFY2(!error.isEmpty(), qPrintable(text));
		QCOMPARE(after, text);
	}
}
void HardwareIoTest::aCorruptStoredBusNeverBecomesADestination() {
	// A hand-edited store (cluster new-p10-488): buses whose fields cannot be trusted - a start near
	// INT_MAX, whose start + width wraps past every range test, a negative start, a width of 0, and a
	// width that does not fit four outputs - beside one honest bus. The honest bus stays; the others lie
	// outside the outputs, so none of them may survive to name a route.
	ConfigManager* config = ConfigManager::inst();
	const QString section = QStringLiteral("audioio");
	const QString attribute = QStringLiteral("setups");
	const QString stored = config->value(section, attribute);
	const QString key = audioio::currentDeviceKey();
	const auto storeOutputs = [&](const QJsonObject& outputs) {
		const QJsonObject entry{{QStringLiteral("outputs"), outputs},
			{QStringLiteral("inputs"), QJsonObject{{QStringLiteral("channels"), 2}}}};
		config->setValue(section, attribute, QString::fromUtf8(QJsonDocument(QJsonObject{{key, entry}}).toJson(QJsonDocument::Compact)));
	};
	const auto busJson = [](const QString& name, int start, int width) {
		return QJsonObject{{QStringLiteral("name"), name}, {QStringLiteral("start"), start}, {QStringLiteral("width"), width}};
	};
	storeOutputs(QJsonObject{{QStringLiteral("channels"), 4}, {QStringLiteral("buses"), QJsonArray{
		busJson(QStringLiteral("Main"), 0, 2), busJson(QStringLiteral("Overflow"), std::numeric_limits<int>::max(), 2),
		busJson(QStringLiteral("Behind"), -4, 2), busJson(QStringLiteral("Nothing"), 2, 0), busJson(QStringLiteral("Past"), 3, 2)}}});
	const audioio::Setup setup = audioio::setupFor(key, 2);
	QCOMPARE(setup.outputs.channels, 4);
	QCOMPARE(static_cast<int>(setup.outputs.buses.size()), 1);
	QCOMPARE(setup.outputs.buses.at(0).name, QStringLiteral("Main"));
	audioio::Destination destination;
	QVERIFY(audioio::parseDestination(QStringLiteral("Main"), setup.outputs, &destination, nullptr)
		&& destination == (audioio::Destination{0, 2}));
	for (const QString& name : {QStringLiteral("Overflow"), QStringLiteral("Behind"), QStringLiteral("Nothing"), QStringLiteral("Past")})
	{
		QVERIFY2(!audioio::parseDestination(name, setup.outputs, &destination, nullptr),
			qPrintable(QStringLiteral("'%1' names a destination, but no bus of the interface lies on those channels").arg(name)));
	}
	for (const audioio::Bus& bus : setup.outputs.buses)
	{
		QVERIFY2(bus.start >= 0 && bus.width >= 1 && bus.start <= setup.outputs.channels - bus.width, qPrintable(bus.name));
	}
	// Every stored bus corrupt: none is left, so the default pairs come back on reading.
	storeOutputs(QJsonObject{{QStringLiteral("channels"), 4}, {QStringLiteral("buses"), QJsonArray{
		busJson(QStringLiteral("Overflow"), std::numeric_limits<int>::max(), 2)}}});
	const audioio::Setup defaults = audioio::setupFor(key, 2);
	QCOMPARE(static_cast<int>(defaults.outputs.buses.size()), 2);
	QCOMPARE(defaults.outputs.buses.at(0), (audioio::Bus{QStringLiteral("Out 1/2"), 0, 2}));
	QCOMPARE(defaults.outputs.buses.at(1), (audioio::Bus{QStringLiteral("Out 3/4"), 2, 2}));
	config->setValue(section, attribute, stored);  // put back what the config held
	// The write path (audio.io_setup -> writeSetup -> validSide) applies the same rule: the same corrupt
	// bus is refused before anything is stored, and the entry is left as it was.
	const QJsonObject before = audioio::storedEntry(key);
	audioio::Setup corrupt;
	corrupt.outputs.channels = 4;
	corrupt.outputs.buses = {{QStringLiteral("Overflow"), std::numeric_limits<int>::max(), 2}};
	corrupt.inputs.channels = 2;
	QString error;
	QVERIFY2(!audioio::writeSetup(key, corrupt, &error), "a bus that starts at INT_MAX was stored as valid");
	QVERIFY(!error.isEmpty());
	QCOMPARE(audioio::storedEntry(key), before);
	audioio::restoreEntry(key, before);
}
void HardwareIoTest::aStillMismatchedOutputCountAsksForARestart() {
	const QString key = audioio::currentDeviceKey();
	const QJsonObject before = audioio::storedEntry(key);
	const QJsonObject listed = run(QStringLiteral("audio.io_list")).result.value(QStringLiteral("outputs")).toObject();
	const int granted = listed.value(QStringLiteral("granted")).toInt();
	QVERIFY2(granted > 0, "the running device granted no outputs to compare against");

	QVERIFY(ok(QStringLiteral("audio.io_setup"), {{QStringLiteral("outputs"),
		QJsonObject{{QStringLiteral("channels"), granted == 4 ? 6 : 4}}}}));
	// The count now differs from what the running device granted, and it differs
	// whatever this next call does: it changes only the NAMES.
	const ControlResult renamed = run(QStringLiteral("audio.io_setup"), {{QStringLiteral("outputs"),
		QJsonObject{{QStringLiteral("names"), QJsonArray{QStringLiteral("Renamed L"), QStringLiteral("Renamed R")}}}}});
	QVERIFY2(renamed.ok, qPrintable(renamed.errorMessage));
	const QJsonObject outputs = renamed.result.value(QStringLiteral("outputs")).toObject();
	QCOMPARE(outputs.value(QStringLiteral("requested")).toInt(), granted == 4 ? 6 : 4);
	QCOMPARE(outputs.value(QStringLiteral("granted")).toInt(), granted);
	QVERIFY2(renamed.result.value(QStringLiteral("restart_required")).toBool(),
		"the configured count still differs from the running device's, so a restart is still required");
	// The honest report is the mismatch itself: this call changed no count, so the
	// names are what took effect now, while the count still waits for the next start.
	QCOMPARE(renamed.result.value(QStringLiteral("applied")).toString(), QStringLiteral("now"));

	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QVERIFY(audioio::storedEntry(key) == before);
}
