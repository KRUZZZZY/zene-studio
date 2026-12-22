/*
 * DeviceToolsTest.cpp - rack splits, parameter search, aliases, randomise and blend (the chain-side tests: DeviceToolsChainTest.cpp)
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

void DeviceToolsTest::initTestCase() {
#ifdef LMMS_TEST_PLUGIN_DIR
	qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
	Engine::init(true);
	Engine::audioEngine()->audioDev()->stopProcessing();  // the test reads and writes channel buffers itself
	while (Engine::mixer()->numChannels() <= 3) { Engine::mixer()->createChannel(); }
	ControlRegistry::setReady(true);
}
void DeviceToolsTest::cleanupTestCase() {
	ControlRegistry::setReady(false);
	Engine::destroy();
}
void DeviceToolsTest::bandsSplitAndSumFlat() {
	RackSplitFilter low;
	RackSplitFilter high;
	low.configure(bandsAt(1000.f), 0, 2, kRate);
	high.configure(bandsAt(1000.f), 1, 2, kRate);
	QVERIFY(low.active() && high.active());
	QVERIFY(bandPeak(low, 100.0, 8820) > 0.95f);
	QVERIFY(bandPeak(low, 10000.0, 8820) < 0.02f);   // 24 dB / octave: about -80 dB a decade up
	QVERIFY(bandPeak(high, 10000.0, 8820) > 0.95f);
	QVERIFY(bandPeak(high, 100.0, 8820) < 0.02f);
	// Low plus high at the crossover itself: an all-pass, so the level is the input's.
	RackSplitFilter a;
	RackSplitFilter b;
	a.configure(bandsAt(1000.f), 0, 2, kRate);
	b.configure(bandsAt(1000.f), 1, 2, kRate);
	const int frames = 8820;
	std::vector<float> one(static_cast<std::size_t>(frames) * 2);
	for (int f = 0; f < frames; ++f) { one[2 * f] = one[2 * f + 1] = static_cast<float>(std::sin(kTwoPi * 1000.0 * f / kRate)); }
	std::vector<float> two = one;
	a.process(one.data(), frames);
	b.process(two.data(), frames);
	float peak = 0.f;
	for (int f = frames / 2; f < frames; ++f) { peak = std::max(peak, std::abs(one[2 * f] + two[2 * f])); }
	QVERIFY2(std::abs(peak - 1.f) < 0.02f, qPrintable(QString::number(peak)));
}
void DeviceToolsTest::midSideAndLeftRightAddBack() {
	RackSplit split;
	split.mode = RackSplitMode::MidSide;
	RackSplitFilter mid;
	RackSplitFilter side;
	RackSplitFilter third;
	mid.configure(split, 0, 3, kRate);
	side.configure(split, 1, 3, kRate);
	third.configure(split, 2, 3, kRate);
	float m[2] = {1.f, 0.5f};
	float s[2] = {1.f, 0.5f};
	float t[2] = {1.f, 0.5f};
	mid.process(m, 1);
	side.process(s, 1);
	third.process(t, 1);
	QCOMPARE(m[0], 0.75f);
	QCOMPARE(s[1], -0.25f);
	QCOMPARE(m[0] + s[0], 1.f);
	QCOMPARE(m[1] + s[1], 0.5f);
	QCOMPARE(t[0], 0.f);  // a third chain gets silence
	split.mode = RackSplitMode::LeftRight;
	RackSplitFilter right;
	right.configure(split, 1, 2, kRate);
	float r[2] = {1.f, 0.5f};
	right.process(r, 1);
	QCOMPARE(r[0], 0.f);
	QCOMPARE(r[1], 0.5f);
}
void DeviceToolsTest::aRackSplitIsSetSavedAndUndone() {
	const QJsonObject bands{{QStringLiteral("channel"), ch(2)}, {QStringLiteral("mode"), QStringLiteral("mid_side")}};
	QCOMPARE(run(QStringLiteral("rack.split"), bands).errorKind, ControlErrorKind::Refused);  // one chain
	QVERIFY(run(QStringLiteral("rack.add_chain"), {{QStringLiteral("channel"), ch(2)}}).ok);
	const ControlResult made = run(QStringLiteral("rack.split"), bands);
	QVERIFY2(made.ok, qPrintable(made.errorMessage));
	QVERIFY(made.result.value(QStringLiteral("applies")).toBool());
	Rack& rack = channel(2)->m_rack;
	QCOMPARE(rack.split().mode, RackSplitMode::MidSide);
	// Two empty chains fed the mid and the side sum to the input.
	const auto frames = static_cast<f_cnt_t>(Engine::audioEngine()->framesPerPeriod());
	std::vector<SampleFrame> block(frames, SampleFrame(0.8f, -0.2f));
	SampleFrame* data[1] = {block.data()};
	AudioBus bus{data, 1, frames};
	bus.quietChannels().set(0, false);
	bus.quietChannels().set(1, false);
	rack.processAudioBuffer(bus);
	QVERIFY(std::abs(block[frames / 2][0] - 0.8f) < 1e-5f);
	QVERIFY(std::abs(block[frames / 2][1] + 0.2f) < 1e-5f);
	QDomDocument doc;
	QDomElement element = doc.createElement(QStringLiteral("mixerchannel"));
	rack.saveSettings(doc, element);
	QCOMPARE(element.firstChildElement(QStringLiteral("rack")).attribute(QStringLiteral("split")), QStringLiteral("mid_side"));
	QVERIFY(run(QStringLiteral("rack.split"), {{QStringLiteral("channel"), ch(2)}, {QStringLiteral("mode"), QStringLiteral("bands")},
		{QStringLiteral("crossovers"), QJsonArray{25000}}}).errorKind == ControlErrorKind::InvalidArgs);
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QCOMPARE(rack.split().mode, RackSplitMode::None);
	QDomElement plain = doc.createElement(QStringLiteral("mixerchannel"));
	rack.saveSettings(doc, plain);
	QVERIFY(!plain.firstChildElement(QStringLiteral("rack")).hasAttribute(QStringLiteral("split")));
}
void DeviceToolsTest::reapplyingAnUnchangedRackSplitDoesNotAddUndoStep() {
	Rack& rack = channel(2)->m_rack;
	if (rack.chainCount() < 2)
	{
		QVERIFY(run(QStringLiteral("rack.add_chain"), {{QStringLiteral("channel"), ch(2)}}).ok);
	}
	ProjectJournal* journal = Engine::projectJournal();
	QVERIFY(journal != nullptr);
	const QJsonObject split{{QStringLiteral("channel"), ch(2)}, {QStringLiteral("mode"), QStringLiteral("bands")},
		{QStringLiteral("crossovers"), QJsonArray{1000}}};
	const int depthBefore = journal->undoDepth();
	const ControlResult first = run(QStringLiteral("rack.split"), split);
	QVERIFY2(first.ok, qPrintable(first.errorMessage));
	QCOMPARE(journal->undoDepth(), depthBefore + 1);
	const ControlResult repeated = run(QStringLiteral("rack.split"), split);
	QVERIFY2(repeated.ok, qPrintable(repeated.errorMessage));
	const bool noExtraStep = journal->undoDepth() == depthBefore + 1;
	if (!noExtraStep) { QVERIFY(run(QStringLiteral("control.undo")).ok); }
	const ControlResult reverted = run(QStringLiteral("control.undo"));
	QVERIFY2(reverted.ok, qPrintable(reverted.errorMessage));
	QCOMPARE(journal->undoDepth(), depthBefore);
	QCOMPARE(rack.split().mode, RackSplitMode::None);
	QVERIFY(noExtraStep);
}
void DeviceToolsTest::aNonArrayCrossoverIsRefusedBeforeTheHandler() {
	const int index = Engine::mixer()->createChannel();
	Rack& rack = channel(index)->m_rack;
	QVERIFY(rack.addChain() >= 0);  // bands would apply below if a non-array were read as "no crossovers"
	const QJsonArray notArrays{QJsonValue(440.0), QJsonValue(QStringLiteral("440")), QJsonValue(true),
		QJsonValue(QJsonValue::Null), QJsonValue(QJsonObject{{QStringLiteral("hz"), 440}})};
	for (const QJsonValue& value : notArrays)
	{
		const ControlResult refused = run(QStringLiteral("rack.split"), {{QStringLiteral("channel"), ch(index)},
			{QStringLiteral("mode"), QStringLiteral("bands")}, {QStringLiteral("crossovers"), value}});
		QCOMPARE(refused.errorKind, ControlErrorKind::InvalidArgs);
		// The registry's schema says "array" for 'crossovers', so the refusal is that check, not a handler test.
		QVERIFY2(refused.errorMessage.startsWith(QStringLiteral("crossovers: expected array")),
			qPrintable(refused.errorMessage));
		QCOMPARE(rack.split().mode, RackSplitMode::None);  // nothing was applied on the way to the refusal
	}
	// An empty array is the legitimate "no crossovers", and a list of frequencies still applies.
	QVERIFY2(run(QStringLiteral("rack.split"), {{QStringLiteral("channel"), ch(index)},
		{QStringLiteral("mode"), QStringLiteral("bands")}, {QStringLiteral("crossovers"), QJsonArray{}}}).ok, "an empty list");
	const ControlResult made = run(QStringLiteral("rack.split"), {{QStringLiteral("channel"), ch(index)},
		{QStringLiteral("mode"), QStringLiteral("bands")}, {QStringLiteral("crossovers"), QJsonArray{1000.0}}});
	QVERIFY2(made.ok, qPrintable(made.errorMessage));
	QCOMPARE(rack.split().mode, RackSplitMode::Bands);
	QCOMPARE(rack.split().crossoverCount, 1);
}
void DeviceToolsTest::anOverlongCrossoverCountIsClampedAndSavedSafely() {
	RackSplit split;
	split.mode = RackSplitMode::Bands;
	for (int k = 0; k < RackSplit::MaxBands - 1; ++k) { split.crossovers[static_cast<std::size_t>(k)] = 100.f * (k + 1); }
	split.crossoverCount = RackSplit::MaxBands;  // one more than the array holds: no sixth frequency
	const int index = Engine::mixer()->createChannel();
	Rack& rack = channel(index)->m_rack;
	QVERIFY(rack.addChain() >= 0);
	rack.setSplit(split);
	QVERIFY(rack.split().crossoverCount <= RackSplit::MaxBands - 1);
	// Saving a raw split of that shape writes no more than the array holds either.
	QDomDocument raw;
	QDomElement rawRack = raw.createElement(QStringLiteral("rack"));
	split.save(rawRack);
	QVERIFY(rawRack.attribute(QStringLiteral("crossovers")).split(QLatin1Char(',')).size() <= RackSplit::MaxBands - 1);
	// The rack's own save carries the stored count's frequencies, nothing past them.
	QDomDocument doc;
	QDomElement element = doc.createElement(QStringLiteral("mixerchannel"));
	rack.saveSettings(doc, element);
	QCOMPARE(element.firstChildElement(QStringLiteral("rack")).attribute(QStringLiteral("crossovers")).split(QLatin1Char(',')).size(),
		rack.split().crossoverCount);
}
void DeviceToolsTest::aliasTruncationPreservesUnicodeCodePoints() {
	const QString key = QStringLiteral("parameter");
	const QString alias = QString(63, QLatin1Char('a')) + QStringLiteral("😀");
	DeviceOptions options;
	options.setAlias(key, alias);
	QCOMPARE(options.alias(key), alias);

	QDomDocument doc;
	QDomElement element = doc.createElement(QStringLiteral("effect"));
	options.save(element);
	DeviceOptions loaded;
	loaded.load(element);
	QCOMPARE(loaded.alias(key), alias);
}
void DeviceToolsTest::aParameterIsFoundAndRenamed() {
	const QString amp = loadByName(ch(1), QStringLiteral("amplifier"));
	if (amp.isEmpty()) { QSKIP("this build has no amplifier module"); }
	const QJsonObject device{{QStringLiteral("target"), ch(1)}, {QStringLiteral("plugin"), amp}};
	QJsonObject rename = device;
	rename.insert(QStringLiteral("name"), QStringLiteral("Volume"));
	rename.insert(QStringLiteral("alias"), QStringLiteral("Drive"));
	QVERIFY(run(QStringLiteral("plugin.param_rename"), rename).ok);
	Effect* effect = effectOn(1);
	const QString key = parameteraliases::keysOf(effect, {volumeOf(effect)}).value(0);
	QVERIFY2(key.startsWith(QStringLiteral("id:")), qPrintable(key));
	QCOMPARE(effect->deviceOptions().alias(key), QStringLiteral("Drive"));  // W6: by the parameter's key...
	QVERIFY(effect->deviceOptions().alias(QStringLiteral("Volume")).isEmpty());  // ...not its translated name
	const ControlResult found = run(QStringLiteral("plugin.param_search"), {{QStringLiteral("query"), QStringLiteral("driv")},
		{QStringLiteral("target"), ch(1)}});
	QCOMPARE(found.result.value(QStringLiteral("count")).toInt(), 1);
	QCOMPARE(found.result.value(QStringLiteral("parameters")).toArray().first().toObject().value(QStringLiteral("name")).toString(),
		QStringLiteral("Volume"));
	QVERIFY(setParameter(ch(1), amp, QStringLiteral("Volume"), 120.0));  // still addressed by its own name
	QDomDocument doc;
	QDomElement element = doc.createElement(QStringLiteral("effect"));
	effect->saveSettings(doc, element);
	QVERIFY(element.attribute(QStringLiteral("aliases")).contains(QStringLiteral("Drive")));
	QVERIFY(!element.hasAttribute(QStringLiteral("folded")));
	DeviceOptions back;
	back.load(element);
	QCOMPARE(back.alias(key), QStringLiteral("Drive"));
	QVERIFY(run(QStringLiteral("control.undo")).ok);  // the parameter write
	QVERIFY(run(QStringLiteral("control.undo")).ok);  // the rename
	QVERIFY(effect->deviceOptions().aliases().isEmpty());
	rename.insert(QStringLiteral("name"), QStringLiteral("No such knob"));
	QCOMPARE(run(QStringLiteral("plugin.param_rename"), rename).errorKind, ControlErrorKind::NotFound);
}
void DeviceToolsTest::anAliasFollowsTheParameterNotItsName() {
	Effect* effect = effectOn(1);
	if (effect == nullptr) { QSKIP("this build has no amplifier module"); }
	AutomatableModel* volume = volumeOf(effect);
	QVERIFY(volume != nullptr);
	QVERIFY(run(QStringLiteral("plugin.param_rename"), {{QStringLiteral("target"), ch(1)},
		{QStringLiteral("plugin"), control::effectIdOf(effect)}, {QStringLiteral("name"), QStringLiteral("Volume")},
		{QStringLiteral("alias"), QStringLiteral("Drive")}}).ok);
	volume->setDisplayName(QStringLiteral("Lautstaerke"));  // the same knob, named in another language
	const ControlResult found = run(QStringLiteral("plugin.param_search"), {{QStringLiteral("query"), QStringLiteral("driv")},
		{QStringLiteral("target"), ch(1)}});
	QCOMPARE(found.result.value(QStringLiteral("count")).toInt(), 1);
	QCOMPARE(found.result.value(QStringLiteral("parameters")).toArray().first().toObject().value(QStringLiteral("name")).toString(),
		QStringLiteral("Lautstaerke"));
	QCOMPARE(parameteraliases::shownNamesOf(effect, {volume}).value(0), QStringLiteral("Drive"));
	volume->setDisplayName(QStringLiteral("Volume"));
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QVERIFY(effect->deviceOptions().isDefault());

	QDomDocument doc;
	QDomElement saved = doc.createElement(QStringLiteral("effect"));
	saved.setAttribute(QStringLiteral("aliases"), QStringLiteral("{\"Volume\":\"Level\",\"Pegel\":\"Gain trim\"}"));
	effect->deviceOptions().load(saved);  // as a project saved before W6 reads back
	QCOMPARE(parameteraliases::aliasesOf(effect, {volume}, effect->deviceOptions()).value(0), QStringLiteral("Level"));
	QVERIFY(parameteraliases::adoptLegacyAliases(effect, &effect->deviceOptions()));
	const QString key = parameteraliases::keysOf(effect, {volume}).value(0);
	QCOMPARE(effect->deviceOptions().alias(key), QStringLiteral("Level"));
	QVERIFY(effect->deviceOptions().alias(QStringLiteral("Volume")).isEmpty());
	QCOMPARE(effect->deviceOptions().alias(QStringLiteral("Pegel")), QStringLiteral("Gain trim"));  // no such parameter: kept
	QVERIFY(!parameteraliases::adoptLegacyAliases(effect, &effect->deviceOptions()));  // nothing left to move
	const QJsonObject reported = parameteraliases::toJson(effect, effect->deviceOptions());
	QCOMPARE(reported.value(QStringLiteral("Volume")).toString(), QStringLiteral("Level"));  // the wire still names it
	QCOMPARE(reported.value(QStringLiteral("Pegel")).toString(), QStringLiteral("Gain trim"));
	effect->deviceOptions() = DeviceOptions();
}
void DeviceToolsTest::aLegacyAliasSurvivesWhenItsStableKeyIsAlreadyOccupied() {
	AliasCollisionEffect effect(nullptr);
	DeviceOptions options;
	const QString name = effect.m_second.displayName();
	const QString key = parameteraliases::keysOf(&effect, {&effect.m_second}).value(0);
	options.setAlias(name, QStringLiteral("Legacy"));
	options.setAlias(key, QStringLiteral("Current"));

	parameteraliases::adoptLegacyAliases(&effect, &options);
	QCOMPARE(options.alias(key), QStringLiteral("Current"));
	QCOMPARE(options.alias(name), QStringLiteral("Legacy"));
}
void DeviceToolsTest::aLegacyAliasSurvivesWhenItsValueCannotBeStoredUnderItsKey() {
	AliasCollisionEffect effect(nullptr);
	DeviceOptions options;
	const QString key = parameteraliases::keysOf(&effect, {&effect.m_second}).value(0);
	options.setAlias(effect.m_second.displayName(), key);

	parameteraliases::adoptLegacyAliases(&effect, &options);
	QVERIFY(options.alias(key).isEmpty());
	QCOMPARE(options.alias(effect.m_second.displayName()), key);
}
void DeviceToolsTest::generatedKeysNeverCollideWithALiteralParameterKey() {
	AliasCollisionEffect effect(nullptr);
	const QList<AutomatableModel*> all{&effect.m_first, &effect.m_second, &effect.m_third};
	const QStringList keys = parameteraliases::keysOf(&effect, all);
	QCOMPARE(keys.size(), 3);
	QCOMPARE(keys.at(0), QStringLiteral("id:gain"));
	QCOMPARE(keys.at(1), QStringLiteral("id:gain#2"));
	QVERIFY2(keys.at(2) != keys.at(1), qPrintable(keys.at(2)));  // the port literally named "gain#2"
	QCOMPARE(QSet<QString>(keys.cbegin(), keys.cend()).size(), 3);  // all three distinct

	DeviceOptions options;  // renaming one must not show on another
	parameteraliases::setAlias(&effect, &effect.m_second, QStringLiteral("Level"), &options);
	const QStringList aliases = parameteraliases::aliasesOf(&effect, all, options);
	QCOMPARE(aliases.at(1), QStringLiteral("Level"));
	QVERIFY(aliases.at(0).isEmpty());
	QVERIFY2(aliases.at(2).isEmpty(), qPrintable(aliases.at(2)));
}
void DeviceToolsTest::twoParametersWithTheSameDisplayNameBothKeepTheirAlias() {
	AliasCollisionEffect effect(nullptr);
	effect.m_first.setDisplayName(QStringLiteral("Gain"));
	effect.m_second.setDisplayName(QStringLiteral("Gain"));
	const QList<AutomatableModel*> all{&effect.m_first, &effect.m_second};
	DeviceOptions options;
	parameteraliases::setAlias(&effect, &effect.m_first, QStringLiteral("Level"), &options);
	parameteraliases::setAlias(&effect, &effect.m_second, QStringLiteral("Drive"), &options);

	const QStringList aliases = parameteraliases::aliasesOf(&effect, all, options);
	QCOMPARE(aliases.at(0), QStringLiteral("Level"));
	QCOMPARE(aliases.at(1), QStringLiteral("Drive"));

	// Both aliases are in the report. The first one keeps the display name; the second is
	// reported under its own stable key, because "Gain" already names the first.
	const QJsonObject reported = parameteraliases::toJson(&effect, options);
	const QStringList keys = parameteraliases::keysOf(&effect, all);
	QSet<QString> values;
	for (auto it = reported.begin(); it != reported.end(); ++it) { values.insert(it.value().toString()); }
	QCOMPARE(values.size(), 2);
	QVERIFY2(values.contains(QStringLiteral("Level")), qPrintable(QString::fromLatin1(QJsonDocument(reported).toJson(QJsonDocument::Compact))));
	QVERIFY(values.contains(QStringLiteral("Drive")));
	QVERIFY2(reported.contains(keys.at(0)) || reported.contains(QStringLiteral("Gain")),
		"the first parameter's alias is reported under neither its display name nor its key");
	QVERIFY2(reported.contains(keys.at(1)),
		"the second parameter's alias is lost: neither its display name nor its key is in the report");
}
void DeviceToolsTest::aDisplayNameEqualToAnotherStableKeyDoesNotOverwriteIt() {
	AliasCollisionEffect effect(nullptr);
	effect.m_first.setDisplayName(QStringLiteral("Gain"));
	effect.m_second.setDisplayName(QStringLiteral("Gain"));
	const QList<AutomatableModel*> all{&effect.m_first, &effect.m_second, &effect.m_third};
	effect.m_third.setDisplayName(parameteraliases::keysOf(&effect, all).at(1));
	DeviceOptions options;
	parameteraliases::setAlias(&effect, &effect.m_first, QStringLiteral("Level"), &options);
	parameteraliases::setAlias(&effect, &effect.m_second, QStringLiteral("Drive"), &options);
	parameteraliases::setAlias(&effect, &effect.m_third, QStringLiteral("Third"), &options);

	// All three aliases are in the report, each exactly once.
	const QJsonObject reported = parameteraliases::toJson(&effect, options);
	QStringList values; for (auto it = reported.begin(); it != reported.end(); ++it) { values << it.value().toString(); } values.sort();
	QCOMPARE(values, QStringList({QStringLiteral("Drive"), QStringLiteral("Level"), QStringLiteral("Third")}));
}
void DeviceToolsTest::settingsAreRandomisedAndBlended() {
	Effect* effect = effectOn(1);
	if (effect == nullptr) { QSKIP("this build has no amplifier module"); }
	const QString amp = control::effectIdOf(effect);
	const QJsonObject device{{QStringLiteral("target"), ch(1)}, {QStringLiteral("plugin"), amp}};
	QVERIFY(setParameter(ch(1), amp, QStringLiteral("Volume"), 100.0));
	QCOMPARE(run(QStringLiteral("plugin.blend"), device).errorKind, ControlErrorKind::Refused);  // nothing stored
	QJsonObject random = device;
	random.insert(QStringLiteral("amount"), 1.0);
	random.insert(QStringLiteral("seed"), 7);
	const ControlResult shaken = run(QStringLiteral("plugin.randomise"), random);
	QVERIFY2(shaken.ok, qPrintable(shaken.errorMessage));
	const double volume = parameterValue(ch(1), amp, QStringLiteral("Volume"));
	QVERIFY(volume >= 0.0 && volume <= 200.0 && std::abs(volume - 100.0) > 1e-3);
	QVERIFY(effect->isEnabled());  // the device's own switch stays
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QCOMPARE(parameterValue(ch(1), amp, QStringLiteral("Volume")), 100.0);
	QJsonObject store = device;
	store.insert(QStringLiteral("action"), QStringLiteral("store"));
	store.insert(QStringLiteral("slot"), QStringLiteral("a"));
	QVERIFY(run(QStringLiteral("plugin.ab"), store).ok);
	QVERIFY(setParameter(ch(1), amp, QStringLiteral("Volume"), 50.0));
	store.insert(QStringLiteral("slot"), QStringLiteral("b"));
	QVERIFY(run(QStringLiteral("plugin.ab"), store).ok);
	QJsonObject half = device;
	half.insert(QStringLiteral("amount"), 0.5);
	QVERIFY(run(QStringLiteral("plugin.blend"), half).ok);
	QVERIFY(std::abs(parameterValue(ch(1), amp, QStringLiteral("Volume")) - 75.0) < 1e-3);
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QVERIFY(std::abs(parameterValue(ch(1), amp, QStringLiteral("Volume")) - 50.0) < 1e-3);
}
void DeviceToolsTest::randomiseKeepsLargeSeeds() {
	Effect* effect = effectOn(1);
	if (effect == nullptr) { QSKIP("this build has no amplifier module"); }
	const QString amp = control::effectIdOf(effect);
	QJsonObject random{{QStringLiteral("target"), ch(1)}, {QStringLiteral("plugin"), amp},
		{QStringLiteral("amount"), 1.0}, {QStringLiteral("seed"), static_cast<qint64>(2147483648LL)}};
	const ControlResult large = run(QStringLiteral("plugin.randomise"), random);
	QVERIFY2(large.ok, qPrintable(large.errorMessage));
	const double largeValue = parameterValue(ch(1), amp, QStringLiteral("Volume"));
	QVERIFY(run(QStringLiteral("control.undo")).ok);

	random.insert(QStringLiteral("seed"), 0);
	const ControlResult zero = run(QStringLiteral("plugin.randomise"), random);
	QVERIFY2(zero.ok, qPrintable(zero.errorMessage));
	const double zeroValue = parameterValue(ch(1), amp, QStringLiteral("Volume"));
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QVERIFY(std::abs(largeValue - zeroValue) > 1e-6);

	random.insert(QStringLiteral("seed"), static_cast<qint64>(4294967296LL));
	QCOMPARE(run(QStringLiteral("plugin.randomise"), random).errorKind, ControlErrorKind::InvalidArgs);
}
void DeviceToolsTest::aNonFiniteSeedIsRefusedBeforeItIsRead() {
	const QString amp = loadByName(ch(1), QStringLiteral("amplifier"));
	if (amp.isEmpty()) { QSKIP("this build has no amplifier module"); }
	QVERIFY(setParameter(ch(1), amp, QStringLiteral("Volume"), 100.0));
	const QJsonObject device{{QStringLiteral("target"), ch(1)}, {QStringLiteral("plugin"), amp},
		{QStringLiteral("amount"), 1.0}};
	const double nan = std::numeric_limits<double>::quiet_NaN();
	const double infinity = std::numeric_limits<double>::infinity();
	for (const double seed : {nan, infinity, -infinity})
	{
		QJsonObject random = device;
		random.insert(QStringLiteral("seed"), seed);
		QCOMPARE(run(QStringLiteral("plugin.randomise"), random).errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(parameterValue(ch(1), amp, QStringLiteral("Volume")), 100.0);
	}
	channel(1)->m_fxChain.clear();
}
void DeviceToolsTest::aNonFiniteParameterValueIsRefusedBeforeItIsStored() {
	NonFiniteParameterEffect* effect = new NonFiniteParameterEffect(&channel(1)->m_fxChain);
	channel(1)->m_fxChain.appendEffect(effect);
	const QString device = control::effectIdOf(effect);
	const QJsonObject where{{QStringLiteral("target"), ch(1)}, {QStringLiteral("plugin"), device},
		{QStringLiteral("name"), QStringLiteral("Volume")}};
	// new-p22-48: the schema's "number" type is isDouble(), which a NaN passes, so the type check is not the
	// gate - the handler's range check is. NaN fails BOTH comparisons of an outside-range test, so that form
	// accepted it and stored it; the inside-range form refuses it, and the infinities stay refused as before.
	for (const double value : {std::numeric_limits<double>::quiet_NaN(),
		 std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()})
	{
		QJsonObject call = where;
		call.insert(QStringLiteral("value"), value);
		QCOMPARE(run(QStringLiteral("plugin.param_set"), call).errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(parameterValue(ch(1), device, QStringLiteral("Volume")), 100.0);
	}
	// Inside the range is still accepted, so a refusal above is the value's and not the command's.
	QVERIFY(setParameter(ch(1), device, QStringLiteral("Volume"), 40.0));
	QCOMPARE(parameterValue(ch(1), device, QStringLiteral("Volume")), 40.0);
	channel(1)->m_fxChain.clear();
}
void DeviceToolsTest::aRandomiseThatChangesNothingIsAnEmptyUndoStep() {
	const QString amp = loadByName(ch(3), QStringLiteral("amplifier"));
	if (amp.isEmpty()) { QSKIP("this build has no amplifier module"); }
	const QJsonObject device{{QStringLiteral("target"), ch(3)}, {QStringLiteral("plugin"), amp}};
	QVERIFY(setParameter(ch(3), amp, QStringLiteral("Volume"), 120.0));
	QJsonObject still = device;
	still.insert(QStringLiteral("amount"), 0.0);
	const ControlResult none = run(QStringLiteral("plugin.randomise"), still);
	QVERIFY2(none.ok, qPrintable(none.errorMessage));
	QCOMPARE(none.result.value(QStringLiteral("changed")).toInt(), 0);
	QCOMPARE(parameterValue(ch(3), amp, QStringLiteral("Volume")), 120.0);
	QVERIFY(run(QStringLiteral("control.undo")).ok);  // undoes the Volume write: the no-op took no step of its own
	QCOMPARE(parameterValue(ch(3), amp, QStringLiteral("Volume")), 100.0);
	channel(3)->m_fxChain.clear();
}
void DeviceToolsTest::aRepeatedSaveKeyKeepsTheFirstModelsValueThroughTheDeviceSave() {
	RepeatedSaveKeyEffect effect(nullptr);
	effect.m_first.setValue(0.3f);
	effect.m_second.setValue(0.7f);
	QDomDocument doc;
	QDomElement saved = doc.createElement(QStringLiteral("effect"));
	effect.saveSettings(doc, saved);

	RepeatedSaveKeyEffect restored(nullptr);
	restored.loadSettings(saved);
	QCOMPARE(restored.m_first.value(), 0.3f);
	QCOMPARE(restored.m_second.value(), 0.f);  // not registered, so not loaded
}
void DeviceToolsTest::crossoversAboveNyquistStillSumFlatAtLowOutputRate() {
	// 32 kHz output: Nyquist is 16 kHz, so the accepted 20 kHz maximum lies above it.
	constexpr double rate = 32000.0;
	RackSplit split;
	split.mode = RackSplitMode::Bands;
	split.crossovers = {15000.f, RackSplit::MaxCrossoverHz};
	split.crossoverCount = 2;
	const int frames = 6400;
	for (const double hz : {500.0, 4000.0, 9000.0})
	{
		std::vector<float> sum(static_cast<std::size_t>(frames) * 2, 0.f);
		for (int position = 0; position < 3; ++position)
		{
			RackSplitFilter filter;
			filter.configure(split, position, 3, static_cast<float>(rate));
			std::vector<float> block(static_cast<std::size_t>(frames) * 2);
			for (int f = 0; f < frames; ++f) { block[2 * f] = block[2 * f + 1] = static_cast<float>(std::sin(kTwoPi * hz * f / rate)); }
			filter.process(block.data(), frames);
			for (std::size_t i = 0; i < block.size(); ++i)
			{
				QVERIFY(std::isfinite(block[i]));
				sum[i] += block[i];
			}
		}
		// RMS, not the sampled peak: the bands' phase shift moves the sine's crest between samples.
		double energy = 0.0;
		for (int f = frames / 2; f < frames; ++f) { energy += static_cast<double>(sum[2 * f]) * sum[2 * f]; }
		const double rms = std::sqrt(energy / (frames - frames / 2)) * std::sqrt(2.0);
		QVERIFY2(std::abs(rms - 1.0) < 0.02, qPrintable(QString::number(hz) + QStringLiteral(" Hz: ") + QString::number(rms)));
	}
}
void DeviceToolsTest::bandsSumFlatThroughEveryCrossover() {
	// cluster 5258: the band above a crossover carries the phase of a Linkwitz-Riley high-pass, so a
	// lower band is aligned with ONE all-pass section per crossover above it - that section IS the
	// low-pass plus high-pass sum there (two sections of Q = 1/sqrt(2) added together are a single
	// second-order all-pass, RackSplit.cpp's addStage). Two sections would double that phase and
	// unbalance the sum, none would leave the higher bands' phase uncancelled. Both a missing and a
	// doubled section move the summed level away from the input's, which is what this walks.
	//
	// The Nyquist test above probes only frequencies below its two crossovers; here the crossovers
	// sit inside the probed range, so each all-pass's phase swing is measured.
	struct Case
	{
		int bands;
		std::vector<float> crossovers;
	};
	const Case cases[] = {{3, {300.f, 3000.f}}, {4, {200.f, 900.f, 4000.f}}, {6, {150.f, 500.f, 1500.f, 4000.f, 10000.f}}};
	constexpr int frames = 8820;
	for (const Case& probe : cases)
	{
		RackSplit split;
		split.mode = RackSplitMode::Bands;
		split.crossoverCount = static_cast<int>(probe.crossovers.size());
		for (std::size_t k = 0; k < probe.crossovers.size(); ++k) { split.crossovers[k] = probe.crossovers[k]; }
		// A geometric sweep from 40 Hz to 14 kHz, so every crossover's phase swing is probed. Each
		// probe sits on the 10 Hz grid: the half-block it is measured over is 4410 samples, exactly a
		// whole number of cycles of any multiple of 10 Hz at 44.1 kHz, so the level is measured
		// without the leak a partial cycle would put into it.
		double last = 0.0;
		for (int step = 0; step < 40; ++step)
		{
			const double hz = std::round(40.0 * std::pow(14000.0 / 40.0, step / 39.0) / 10.0) * 10.0;
			if (hz == last) { continue; }
			last = hz;
			std::vector<float> sum(static_cast<std::size_t>(frames) * 2, 0.f);
			for (int position = 0; position < probe.bands; ++position)
			{
				RackSplitFilter filter;
				filter.configure(split, position, probe.bands, kRate);
				QVERIFY2(filter.active(), qPrintable(QStringLiteral("%1 bands, band %2 is silent").arg(probe.bands).arg(position)));
				std::vector<float> block(static_cast<std::size_t>(frames) * 2);
				for (int f = 0; f < frames; ++f) { block[2 * f] = block[2 * f + 1] = static_cast<float>(std::sin(kTwoPi * hz * f / kRate)); }
				filter.process(block.data(), frames);
				for (std::size_t i = 0; i < block.size(); ++i) { sum[i] += block[i]; }
			}
			// RMS of the second half (steady state): the all-passes rotate the sum's phase, which moves
			// the sine's crest between samples, so the sampled peak would not measure its level.
			double energy = 0.0;
			for (int f = frames / 2; f < frames; ++f) { energy += static_cast<double>(sum[2 * f]) * sum[2 * f]; }
			const double rms = std::sqrt(energy / (frames - frames / 2)) * std::sqrt(2.0);
			QVERIFY2(std::abs(rms - 1.0) < 0.005,
				qPrintable(QStringLiteral("%1 bands, %2 Hz: the bands sum to %3, not 1").arg(probe.bands).arg(hz).arg(rms)));
		}
	}
}
