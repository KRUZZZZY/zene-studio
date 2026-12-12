/*
 * RecordToolsTest.cpp - comp edges and comp groups, metronome options, punch here, remaining record time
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

void RecordToolsTest::initTestCase() {
	ConfigManager* const config = ConfigManager::inst();
	const QString storedLevel = config->value(QStringLiteral("metronome"), QStringLiteral("level"), QStringLiteral("1"));
	config->setValue(QStringLiteral("metronome"), QStringLiteral("level"), QStringLiteral("invalid"));
	Engine::init(true);
	ControlRegistry::setReady(true);
	m_levelLoadedFromInvalidConfig = metronomeoptions::options().level;
	config->setValue(QStringLiteral("metronome"), QStringLiteral("level"), storedLevel);
}
void RecordToolsTest::cleanupTestCase() {
	ControlRegistry::setReady(false);
	Engine::destroy();
}
void RecordToolsTest::cleanup() {
	run(QStringLiteral("record.disarm_all"));
}
void RecordToolsTest::invalidStoredLevelUsesDefault() {
	QCOMPARE(m_levelLoadedFromInvalidConfig, 1.f);
}
void RecordToolsTest::metronomeClickUsesPreparedVoice() {
	metronomeoptions::setOptions({1.0f, true, false, 0});
	PlayHandle* const click = metronomeoptions::click(false, 0);
	QVERIFY(click != nullptr);
	const auto* const sampleVoice = dynamic_cast<const SamplePlayHandle*>(click);
	QVERIFY(sampleVoice != nullptr);
	QVERIFY(sampleVoice->isPooledVoice());
}
void RecordToolsTest::aCompEdgeMoves() {
	SampleTrack* track = twoTakeTrack();
	const QString id = control::trackIdOf(track);
	QVERIFY(run(QStringLiteral("comp.move_edge"), {{QStringLiteral("track"), id}, {QStringLiteral("tick"), 200}, {QStringLiteral("to"), 240}}).ok);
	const std::vector<TakeLaneSegment>& segments = track->takeLanes().segments();
	QCOMPARE(segments.size(), std::size_t{2});
	QCOMPARE(segments[0].endTick, 240);
	QCOMPARE(segments[0].sourceOffset, 0);  // lane 0 carries on in time
	// Moving it back left: lane 1 would have to start before its own take does (at 192) - refused.
	QCOMPARE(run(QStringLiteral("comp.move_edge"), {{QStringLiteral("track"), id}, {QStringLiteral("tick"), 240}, {QStringLiteral("to"), 100}}).errorKind,
		ControlErrorKind::Refused);
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QCOMPARE(track->takeLanes().segments()[0].endTick, 192);
}
void RecordToolsTest::anEdgeMoveRefusesAcrossAGapInTheGrowingLane() {
	auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
	const QString id = control::trackIdOf(track);
	for (int i = 0; i < 2; ++i) { run(QStringLiteral("comp.lane_add"), {{QStringLiteral("track"), id}}); }
	addTake(track, 0, 0, 240);  // lane 0: two takes with a GAP over [240, 300)
	addTake(track, 0, 300, 180);
	addTake(track, 1, 192, 288);
	TakeLaneModel& model = track->takeLanes();
	model.selectSegment(0, 192, 0, 0);
	model.selectSegment(192, 480, 1, 0);
	// Growing lane 0 over [192, 350): both ends sit inside one of its takes, the gap does not.
	QCOMPARE(run(QStringLiteral("comp.move_edge"), {{QStringLiteral("track"), id}, {QStringLiteral("tick"), 192},
		{QStringLiteral("to"), 350}}).errorKind, ControlErrorKind::Refused);
	QCOMPARE(model.segments()[0].endTick, 192);  // nothing changed
	// A range inside the first take is still covered, so the move is still allowed.
	QVERIFY(run(QStringLiteral("comp.move_edge"), {{QStringLiteral("track"), id}, {QStringLiteral("tick"), 192},
		{QStringLiteral("to"), 240}}).ok);
	QCOMPARE(model.segments()[0].endTick, 240);
}
void RecordToolsTest::aSlippedTakeKeepsItsSlipAcrossAnEdgeMove() {
	SampleTrack* track = twoTakeTrack();
	const QString id = control::trackIdOf(track);
	QVERIFY(run(QStringLiteral("comp.select"), {{QStringLiteral("track"), id}, {QStringLiteral("begin"), 0}, {QStringLiteral("end"), 192},
		{QStringLiteral("lane"), 0}, {QStringLiteral("srcpos"), 24}}).ok);
	QVERIFY(run(QStringLiteral("comp.move_edge"), {{QStringLiteral("track"), id}, {QStringLiteral("tick"), 192}, {QStringLiteral("to"), 240}}).ok);
	const std::vector<TakeLaneSegment>& segments = track->takeLanes().segments();
	QCOMPARE(segments.size(), std::size_t{2});
	QCOMPARE(segments[0].endTick, 240);
	QCOMPARE(segments[0].sourceOffset, 24);
	// Lane 0's take ends at 384: grown to 370 it would read up to 369 + 24 - past its end.
	QCOMPARE(run(QStringLiteral("comp.move_edge"), {{QStringLiteral("track"), id}, {QStringLiteral("tick"), 240}, {QStringLiteral("to"), 370}}).errorKind,
		ControlErrorKind::Refused);
	QCOMPARE(segments[0].endTick, 240);
}
void RecordToolsTest::oneCompChoiceOnSeveralTracks() {
	SampleTrack* kick = twoTakeTrack();
	SampleTrack* snare = twoTakeTrack();
	const QJsonArray tracks{control::trackIdOf(kick), control::trackIdOf(snare)};
	QVERIFY(run(QStringLiteral("comp.select_group"), {{QStringLiteral("tracks"), tracks}, {QStringLiteral("begin"), 0},
		{QStringLiteral("end"), 384}, {QStringLiteral("lane"), 1}}).ok);
	QCOMPARE(kick->takeLanes().segments().size(), std::size_t{1});
	QCOMPARE(snare->takeLanes().segments().front().laneIndex, 1);
	QVERIFY(run(QStringLiteral("control.undo")).ok);  // both, one step
	QCOMPARE(kick->takeLanes().segments().size(), std::size_t{2});
	QCOMPARE(snare->takeLanes().segments().size(), std::size_t{2});
	QCOMPARE(run(QStringLiteral("comp.select_group"), {{QStringLiteral("tracks"), tracks}, {QStringLiteral("begin"), 0},
		{QStringLiteral("end"), 384}, {QStringLiteral("lane"), 5}}).errorKind, ControlErrorKind::Refused);
}
void RecordToolsTest::aGroupedChoiceNamesOneSource() {
	// 'kick' is named by id, 'snare' only by the group's edit set.
	SampleTrack* kick = twoTakeTrack();
	SampleTrack* snare = twoTakeTrack();
	VcaGroup* kit = Engine::mixer()->createVcaGroup(QStringLiteral("Kit"));
	QVERIFY(kit != nullptr);
	QVERIFY(kit->addEditTrack(snare->id()));
	const int depth = run(QStringLiteral("control.undo_depth")).result.value(QStringLiteral("depth")).toInt();
	const QJsonArray tracks{control::trackIdOf(kick)};
	const QJsonObject choice{{QStringLiteral("begin"), 0}, {QStringLiteral("end"), 384}, {QStringLiteral("lane"), 0}};
	// Both sources named: refused before either track is read, so no composite moves and no undo step appears.
	QJsonObject bothArgs = choice;
	bothArgs.insert(QStringLiteral("tracks"), tracks);
	bothArgs.insert(QStringLiteral("group"), kit->id());
	const ControlResult both = run(QStringLiteral("comp.select_group"), bothArgs);
	QCOMPARE(both.errorKind, ControlErrorKind::InvalidArgs);
	QCOMPARE(kick->takeLanes().segments().size(), std::size_t{2});
	QCOMPARE(snare->takeLanes().segments().size(), std::size_t{2});
	QCOMPARE(run(QStringLiteral("control.undo_depth")).result.value(QStringLiteral("depth")).toInt(), depth);
	// Each source on its own still names exactly its own set, as ONE undo step.
	QJsonObject byGroup = choice;
	byGroup.insert(QStringLiteral("group"), kit->id());
	QVERIFY2(run(QStringLiteral("comp.select_group"), byGroup).ok, "the group alone was refused");
	QCOMPARE(snare->takeLanes().segments().size(), std::size_t{1});
	QCOMPARE(kick->takeLanes().segments().size(), std::size_t{2});  // the group does not reach it
	QCOMPARE(run(QStringLiteral("control.undo_depth")).result.value(QStringLiteral("depth")).toInt(), depth + 1);
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QCOMPARE(snare->takeLanes().segments().size(), std::size_t{2});
	QJsonObject byTracks = choice;
	byTracks.insert(QStringLiteral("tracks"), tracks);
	QVERIFY2(run(QStringLiteral("comp.select_group"), byTracks).ok, "the explicit tracks alone were refused");
	QCOMPARE(kick->takeLanes().segments().size(), std::size_t{1});
	QCOMPARE(snare->takeLanes().segments().size(), std::size_t{2});
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QCOMPARE(kick->takeLanes().segments().size(), std::size_t{2});
	// An explicitly EMPTY 'tracks' names nothing, so 'group' is still the one source.
	QJsonObject emptyTracks = byGroup;
	emptyTracks.insert(QStringLiteral("tracks"), QJsonArray());
	QVERIFY2(run(QStringLiteral("comp.select_group"), emptyTracks).ok, "an empty 'tracks' beside 'group' was refused");
	QCOMPARE(snare->takeLanes().segments().size(), std::size_t{1});
	QCOMPARE(kick->takeLanes().segments().size(), std::size_t{2});
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QCOMPARE(snare->takeLanes().segments().size(), std::size_t{2});
}
void RecordToolsTest::aLoopedTakeBecomesPasses() {
	auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
	Clip* take = track->createClip(TimePos(192));
	take->changeLength(TimePos(192 * 3));  // three passes of a one-bar loop
	Engine::getSong()->getTimeline(Song::PlayMode::Song).setLoopPoints(TimePos(192), TimePos(384));
	const ControlResult split = run(QStringLiteral("comp.split_passes"), {{QStringLiteral("clip"), control::clipIdOf(take)}});
	QVERIFY2(split.ok, qPrintable(split.errorMessage));
	QCOMPARE(split.result.value(QStringLiteral("passes")).toInt(), 3);
	QCOMPARE(track->getClips().size(), std::size_t{3});
	for (const Clip* clip : track->getClips()) { QCOMPARE(clip->startPosition().getTicks(), tick_t{192}); }
	QCOMPARE(track->takeLanes().laneCount(), 3);
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QCOMPARE(track->getClips().size(), std::size_t{1});
}
void RecordToolsTest::splittingPassesRefusesAClipCompingCannotHold() {
	auto* track = dynamic_cast<AutomationTrack*>(Track::create(Track::Type::Automation, Engine::getSong()));
	Clip* clip = track->createClip(TimePos(192));
	clip->changeLength(TimePos(192 * 3));
	Engine::getSong()->getTimeline(Song::PlayMode::Song).setLoopPoints(TimePos(192), TimePos(384));
	const ControlResult split = run(QStringLiteral("comp.split_passes"), {{QStringLiteral("clip"), control::clipIdOf(clip)}});
	QCOMPARE(split.errorKind, ControlErrorKind::Refused);
	QCOMPARE(track->getClips().size(), std::size_t{1});
	QCOMPARE(track->getClips()[0]->startPosition().getTicks(), tick_t{192});
	QCOMPARE(track->takeLanes().laneCount(), 0);
}
void RecordToolsTest::splittingPassesCompsOnlyWhatTheLastPassCovers() {
	auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
	Clip* take = track->createClip(TimePos(192));
	take->changeLength(TimePos(192 * 3 + 96));  // three full passes and half of a fourth
	Engine::getSong()->getTimeline(Song::PlayMode::Song).setLoopPoints(TimePos(192), TimePos(384));
	const ControlResult split = run(QStringLiteral("comp.split_passes"), {{QStringLiteral("clip"), control::clipIdOf(take)}});
	QVERIFY2(split.ok, qPrintable(split.errorMessage));
	QCOMPARE(split.result.value(QStringLiteral("passes")).toInt(), 4);
	const std::vector<TakeLaneSegment>& segments = track->takeLanes().segments();
	QCOMPARE(segments.size(), std::size_t{1});
	// The last take is 96 ticks, so the composite ends at 192 + 96, not at the loop's end 384.
	QCOMPARE(segments[0].endTick, 288);
	for (const QJsonValue& entry : control::resolvedState(track))
	{
		QCOMPARE(entry.toObject().value(QStringLiteral("status")).toString(), QStringLiteral("bound"));
	}
}
void RecordToolsTest::splittingPassesRecordsItsBeforeStateAndInverse() {
	auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
	Clip* take = track->createClip(TimePos(192));
	take->changeLength(TimePos(192 * 3));
	Engine::getSong()->getTimeline(Song::PlayMode::Song).setLoopPoints(TimePos(192), TimePos(384));
	QVERIFY(run(QStringLiteral("comp.split_passes"), {{QStringLiteral("clip"), control::clipIdOf(take)}}).ok);
	const QJsonObject record = lastRecord();
	QCOMPARE(record.value(QStringLiteral("command")).toString(), QStringLiteral("comp.split_passes"));
	QVERIFY(record.value(QStringLiteral("reversible")).toBool());
	QVERIFY(record.value(QStringLiteral("before")).toObject().contains(QStringLiteral("composite")));
	QCOMPARE(record.value(QStringLiteral("inverse")).toObject().value(QStringLiteral("op")).toString(), QStringLiteral("control.undo"));
}
void RecordToolsTest::splittingPassesRefusesWhenTheTrackHasTooFewLaneNumbers() {
	auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
	Clip* take = track->createClip(TimePos(192));
	take->changeLength(TimePos(192 * 3));  // three passes, but only two lane numbers are left
	Engine::getSong()->getTimeline(Song::PlayMode::Song).setLoopPoints(TimePos(192), TimePos(384));
	QDomDocument doc;
	QDomElement lanes = doc.createElement(QStringLiteral("takelanes"));
	lanes.setAttribute(QStringLiteral("nextlane"), std::numeric_limits<int>::max() - 2);
	track->takeLanes().loadSettings(lanes);
	const ControlResult split = run(QStringLiteral("comp.split_passes"), {{QStringLiteral("clip"), control::clipIdOf(take)}});
	QCOMPARE(split.errorKind, ControlErrorKind::Refused);
	QCOMPARE(track->getClips().size(), std::size_t{1});
	QCOMPARE(take->length().getTicks(), tick_t{192 * 3});
	QCOMPARE(track->takeLanes().laneCount(), 0);
	QCOMPARE(track->takeLanes().segments().size(), std::size_t{0});
}
void RecordToolsTest::splittingPassesUsesTheLastLaneNumbersTheTrackHas() {
	auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
	Clip* take = track->createClip(TimePos(192));
	take->changeLength(TimePos(192 * 2));  // two passes
	Engine::getSong()->getTimeline(Song::PlayMode::Song).setLoopPoints(TimePos(192), TimePos(384));
	QDomDocument doc;
	QDomElement lanes = doc.createElement(QStringLiteral("takelanes"));
	lanes.setAttribute(QStringLiteral("nextlane"), std::numeric_limits<int>::max() - 2);
	track->takeLanes().loadSettings(lanes);
	const ControlResult split = run(QStringLiteral("comp.split_passes"), {{QStringLiteral("clip"), control::clipIdOf(take)}});
	QVERIFY2(split.ok, qPrintable(split.errorMessage));
	QCOMPARE(split.result.value(QStringLiteral("passes")).toInt(), 2);
	QCOMPARE(track->getClips().size(), std::size_t{2});
	QCOMPARE(track->takeLanes().laneCount(), 2);
	QVERIFY(track->takeLanes().hasLane(std::numeric_limits<int>::max() - 2));
	QVERIFY(track->takeLanes().hasLane(std::numeric_limits<int>::max() - 1));
	QCOMPARE(take->laneIndex(), std::numeric_limits<int>::max() - 2);
	for (const Clip* clip : track->getClips())
	{
		if (clip != take) { QCOMPARE(clip->laneIndex(), std::numeric_limits<int>::max() - 1); }
	}
	QCOMPARE(track->takeLanes().segments().size(), std::size_t{1});
	QCOMPARE(track->takeLanes().segments()[0].laneIndex, std::numeric_limits<int>::max() - 1);
}
void RecordToolsTest::aMovedEdgeRecordsItsBeforeStateAndInverse() {
	SampleTrack* track = twoTakeTrack();
	const QString id = control::trackIdOf(track);
	QVERIFY(run(QStringLiteral("comp.move_edge"), {{QStringLiteral("track"), id}, {QStringLiteral("tick"), 200},
		{QStringLiteral("to"), 240}}).ok);
	const QJsonObject record = lastRecord();
	QCOMPARE(record.value(QStringLiteral("command")).toString(), QStringLiteral("comp.move_edge"));
	QVERIFY(record.value(QStringLiteral("reversible")).toBool());
	const QJsonObject before = record.value(QStringLiteral("before")).toObject().value(QStringLiteral("composite")).toObject();
	QCOMPARE(before.value(QStringLiteral("segments")).toArray().at(0).toObject().value(QStringLiteral("end")).toInt(), 192);
	QCOMPARE(record.value(QStringLiteral("inverse")).toObject().value(QStringLiteral("op")).toString(), QStringLiteral("control.undo"));
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QCOMPARE(track->takeLanes().segments()[0].endTick, 192);
}
void RecordToolsTest::aGroupedChoiceRecordsEveryTrackItWrote() {
	SampleTrack* kick = twoTakeTrack();
	SampleTrack* snare = twoTakeTrack();
	const QJsonArray tracks{control::trackIdOf(kick), control::trackIdOf(snare)};
	QVERIFY(run(QStringLiteral("comp.select_group"), {{QStringLiteral("tracks"), tracks}, {QStringLiteral("begin"), 0},
		{QStringLiteral("end"), 384}, {QStringLiteral("lane"), 1}}).ok);
	const QJsonObject record = lastRecord();
	QCOMPARE(record.value(QStringLiteral("command")).toString(), QStringLiteral("comp.select_group"));
	QVERIFY(record.value(QStringLiteral("reversible")).toBool());
	const QJsonArray before = record.value(QStringLiteral("before")).toObject().value(QStringLiteral("tracks")).toArray();
	QCOMPARE(before.size(), 2);
	for (const QJsonValue& entry : before)
	{
		const QJsonObject composite = entry.toObject().value(QStringLiteral("composite")).toObject();
		QCOMPARE(composite.value(QStringLiteral("segments")).toArray().size(), 2);
		QCOMPARE(composite.value(QStringLiteral("segments")).toArray().at(0).toObject().value(QStringLiteral("lane")).toInt(), 0);
	}
	QCOMPARE(record.value(QStringLiteral("inverse")).toObject().value(QStringLiteral("op")).toString(), QStringLiteral("control.undo"));
}
void RecordToolsTest::theMetronomesOptions() {
	QVERIFY(run(QStringLiteral("transport.metronome_options"), {{QStringLiteral("level"), 0.5}, {QStringLiteral("sound"), QStringLiteral("rim")},
		{QStringLiteral("record_only"), true}}).ok);
	QCOMPARE(metronomeoptions::options().level, 0.5f);
	QVERIFY(!metronomeoptions::sounds(false, false));  // not recording: silent
	QVERIFY(metronomeoptions::sounds(true, false));    // a count-in clicks anyway
	QVERIFY(metronomeoptions::sounds(false, true));
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QCOMPARE(metronomeoptions::options().level, 1.f);
	QVERIFY(metronomeoptions::sounds(false, false));
	QCOMPARE(run(QStringLiteral("transport.metronome_options"), {{QStringLiteral("level"), 3.0}}).errorKind, ControlErrorKind::InvalidArgs);
	QCOMPARE(run(QStringLiteral("transport.metronome_options"), {{QStringLiteral("level"), 2.00000001}}).errorKind,
		ControlErrorKind::InvalidArgs);
}
void RecordToolsTest::aNonFiniteMetronomeLevelIsRefused() {
	QVERIFY(run(QStringLiteral("transport.metronome_options"), {{QStringLiteral("level"), 0.5}}).ok);
	QCOMPARE(metronomeoptions::options().level, 0.5f);
	// NaN is neither below 0 nor above 2, so the range check passed it and the call answered success
	// having stored a level the caller never asked for. It is not a level: refused like any other
	// value outside 0..2, and the stored one is left as it was.
	QCOMPARE(run(QStringLiteral("transport.metronome_options"),
		{{QStringLiteral("level"), std::numeric_limits<double>::quiet_NaN()}}).errorKind, ControlErrorKind::InvalidArgs);
	QCOMPARE(metronomeoptions::options().level, 0.5f);
	// Both infinities are outside 0..2 and were already refused; they stay refused.
	QCOMPARE(run(QStringLiteral("transport.metronome_options"),
		{{QStringLiteral("level"), std::numeric_limits<double>::infinity()}}).errorKind, ControlErrorKind::InvalidArgs);
	QCOMPARE(run(QStringLiteral("transport.metronome_options"),
		{{QStringLiteral("level"), -std::numeric_limits<double>::infinity()}}).errorKind, ControlErrorKind::InvalidArgs);
	QCOMPARE(metronomeoptions::options().level, 0.5f);
	// A refused call records no undo step: one undo of the next real change is back at this level.
	QVERIFY(run(QStringLiteral("transport.metronome_options"), {{QStringLiteral("level"), 0.25}}).ok);
	QCOMPARE(metronomeoptions::options().level, 0.25f);
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QCOMPARE(metronomeoptions::options().level, 0.5f);
}
void RecordToolsTest::punchHereRefusesAMissingEdge() {
	const QJsonObject before = run(QStringLiteral("transport.punch_get_state")).result;
	const ControlResult missing = run(QStringLiteral("transport.punch_here"), {});
	QCOMPARE(missing.errorKind, ControlErrorKind::InvalidArgs);
	// Nothing was armed, and nothing moved.
	const QJsonObject after = run(QStringLiteral("transport.punch_get_state")).result;
	QCOMPARE(after.value(QStringLiteral("punch_armed")), before.value(QStringLiteral("punch_armed")));
	QCOMPARE(after.value(QStringLiteral("punch_begin")), before.value(QStringLiteral("punch_begin")));
	QCOMPARE(after.value(QStringLiteral("punch_end")), before.value(QStringLiteral("punch_end")));
}
void RecordToolsTest::punchAtThePlayPosition() {
	Song* song = Engine::getSong();
	song->setPlayPos(384);  // the play head of the current mode, the one punch_here reads (review W3-batchA A1)
	QCOMPARE(run(QStringLiteral("transport.punch_here"), {{QStringLiteral("edge"), QStringLiteral("out")}}).errorKind, ControlErrorKind::Refused);
	QVERIFY(run(QStringLiteral("transport.punch_here"), {{QStringLiteral("edge"), QStringLiteral("in")}}).ok);
	song->setPlayPos(768);
	QVERIFY(run(QStringLiteral("transport.punch_here"), {{QStringLiteral("edge"), QStringLiteral("out")}}).ok);
	const QJsonObject punch = run(QStringLiteral("transport.punch_get_state")).result;
	QCOMPARE(punch.value(QStringLiteral("punch_begin")).toInt(), 384);
	QCOMPARE(punch.value(QStringLiteral("punch_end")).toInt(), 768);
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QCOMPARE(run(QStringLiteral("transport.punch_get_state")).result.value(QStringLiteral("punch_begin")).toInt(), 384);
}
void RecordToolsTest::punchInEndsAtTheSongEnd() {
	Song* song = Engine::getSong();
	const QJsonObject before = run(QStringLiteral("transport.punch_get_state")).result;

	// A clip ending at the last tick a tick_t holds: the song's bar count is then the largest
	// one a bar_t can carry, and that count times a bar plus a bar does not fit an int.
	auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
	QVERIFY(track != nullptr);
	Clip* const clip = track->createClip(TimePos(0));
	QVERIFY(clip != nullptr);
	clip->changeLength(TimePos(std::numeric_limits<tick_t>::max()));
	QCOMPARE(song->length(), std::numeric_limits<tick_t>::max() / TimePos::ticksPerBar());

	song->setPlayPos(0);  // the play head of the current mode, the one punch_here reads
	const ControlResult punched = run(QStringLiteral("transport.punch_here"), {{QStringLiteral("edge"), QStringLiteral("in")}});
	QVERIFY2(punched.ok, qPrintable(punched.errorMessage));
	const QJsonObject armed = run(QStringLiteral("transport.punch_get_state")).result;
	QVERIFY(armed.value(QStringLiteral("punch_armed")).toBool());
	QCOMPARE(armed.value(QStringLiteral("punch_begin")).toInt(), 0);
	// The song's end is a bar past its last bar, far past the timeline: the region ends at
	// the timeline's last tick, not one tick past the play position.
	QCOMPARE(armed.value(QStringLiteral("punch_end")).toInt(), static_cast<int>(MaxSongLength));

	// One honest step: undo puts the region that was there before the punch back.
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	const QJsonObject undone = run(QStringLiteral("transport.punch_get_state")).result;
	QCOMPARE(undone.value(QStringLiteral("punch_armed")), before.value(QStringLiteral("punch_armed")));
	QCOMPARE(undone.value(QStringLiteral("punch_begin")), before.value(QStringLiteral("punch_begin")));
	QCOMPARE(undone.value(QStringLiteral("punch_end")), before.value(QStringLiteral("punch_end")));

	// The last tick a tick_t holds: 'here + 1' does not fit it. A region cannot start past the
	// timeline, so the punch is refused and arms nothing - it must not wrap into one.
	song->setPlayPos(std::numeric_limits<tick_t>::max());
	QCOMPARE(run(QStringLiteral("transport.punch_here"), {{QStringLiteral("edge"), QStringLiteral("in")}}).errorKind,
		ControlErrorKind::InvalidArgs);
	const QJsonObject refused = run(QStringLiteral("transport.punch_get_state")).result;
	QCOMPARE(refused.value(QStringLiteral("punch_armed")), undone.value(QStringLiteral("punch_armed")));
	QCOMPARE(refused.value(QStringLiteral("punch_end")), undone.value(QStringLiteral("punch_end")));

	// Leave the song as the other tests found it: this clip no longer reaches the end.
	clip->changeLength(TimePos(0));
}
void RecordToolsTest::aRouteTakesTheMasterOrAChannel() {
	QVERIFY(run(QStringLiteral("record.route_source"), {{QStringLiteral("route"), 0}, {QStringLiteral("source"), QStringLiteral("master")},
		{QStringLiteral("side"), QStringLiteral("right")}}).ok);
	QVERIFY(recordertaps::tapped(0));
	QCOMPARE(run(QStringLiteral("record.route_source"), {{QStringLiteral("route"), 0}}).result.value(QStringLiteral("side")).toString(), QStringLiteral("right"));
	QVERIFY(run(QStringLiteral("record.route_source"), {{QStringLiteral("route"), 0}, {QStringLiteral("source"), QStringLiteral("channel")},
		{QStringLiteral("channel"), control::channelIdOf(Engine::mixer()->mixerChannel(0))}, {QStringLiteral("tap"), QStringLiteral("pre_fader")}}).ok);
	QCOMPARE(recordertaps::get(0).source, recordertaps::Source::Channel);
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QCOMPARE(recordertaps::get(0).source, recordertaps::Source::Master);
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QVERIFY(!recordertaps::tapped(0));  // back on the input
	QCOMPARE(run(QStringLiteral("record.route_source"), {{QStringLiteral("route"), 999}}).errorKind, ControlErrorKind::InvalidArgs);
}
void RecordToolsTest::theRemainingRecordTime() {
	QTemporaryDir recovery;
	QVERIFY(recovery.isValid());
	ConfigManager* const config = ConfigManager::inst();
	const QString previousDir = config->workingDir();
	const auto restore = qScopeGuard([config, previousDir] { config->setWorkingDir(previousDir); });
	config->setWorkingDir(recovery.path());
	const ControlResult left = run(QStringLiteral("record.remaining"));
	QVERIFY2(left.ok, qPrintable(left.errorMessage));
	QVERIFY(left.result.value(QStringLiteral("seconds")).toDouble() >= 0.0);
	QCOMPARE(left.result.value(QStringLiteral("armed_routes")).toInt(), 0);
	QCOMPARE(left.result.value(QStringLiteral("directory")).toString(), recovery.path());
}
void RecordToolsTest::theRemainingTimeMeasuresWhereTheArmedRoutesWrite() {
	QTemporaryDir takes;
	QVERIFY2(takes.isValid(), "could not make a take directory");
	const QString take = takes.filePath(QStringLiteral("route0.wav"));
	QVERIFY2(run(QStringLiteral("record.arm_track"), {{QStringLiteral("route"), 0},
		{QStringLiteral("file"), take}}).ok, "record.arm_track refused");

	const ControlResult left = run(QStringLiteral("record.remaining"));
	QVERIFY2(left.ok, qPrintable(left.errorMessage));
	QCOMPARE(left.result.value(QStringLiteral("armed_routes")).toInt(), 1);
	QCOMPARE(left.result.value(QStringLiteral("directory")).toString(), takes.path());
	QVERIFY2(run(QStringLiteral("record.disarm_track"), {{QStringLiteral("route"), 0}}).ok,
		"record.disarm_track refused");
}
void RecordToolsTest::anUnmeasurableVolumeIsRefused() {
	QTemporaryDir takes;
	QVERIFY2(takes.isValid(), "could not make a take directory");
	QVERIFY2(run(QStringLiteral("record.arm_track"), {{QStringLiteral("route"), 0},
		{QStringLiteral("file"), takes.filePath(QStringLiteral("route0.wav"))}}).ok, "record.arm_track refused");
	// The seam goes off again even when an assertion below fails, so the reading of this host's own
	// volume is what the next test asks for.
	const auto clearSeam = qScopeGuard([] { control::setVolumeReadingForTest(false, true, 0); });
	const double rate = static_cast<double>(Engine::audioEngine()->outputSampleRate());

	// State 1: the volume is VALID - its mount exists - but it is not ready to work (an ejected
	// volume, a stale network mount): the platform reports -1 free bytes for it.
	control::setVolumeReadingForTest(true, false, -1);
	const ControlResult notReady = run(QStringLiteral("record.remaining"));
	QCOMPARE(notReady.errorKind, ControlErrorKind::Refused);
	QVERIFY2(notReady.errorMessage.contains(takes.path()), qPrintable(notReady.errorMessage));
	QVERIFY2(notReady.result.value(QStringLiteral("seconds")).toDouble() >= 0.0, "a refusal reported negative seconds");

	// State 2: ready, but the free-space reading itself is the -1 that means "cannot measure": the
	// same refusal, and again no negative time in the reply.
	control::setVolumeReadingForTest(true, true, -1);
	const ControlResult negative = run(QStringLiteral("record.remaining"));
	QCOMPARE(negative.errorKind, ControlErrorKind::Refused);
	QVERIFY2(negative.result.value(QStringLiteral("free_bytes")).toDouble() >= 0.0,
		qPrintable(QStringLiteral("a refusal reported %1 free bytes")
			.arg(negative.result.value(QStringLiteral("free_bytes")).toDouble())));

	// State 3: a full volume is measurable - zero bytes is a reading, not a failure - so it is
	// answered, with no time left on it.
	control::setVolumeReadingForTest(true, true, 0);
	const ControlResult full = run(QStringLiteral("record.remaining"));
	QVERIFY2(full.ok, qPrintable(full.errorMessage));
	QCOMPARE(full.result.value(QStringLiteral("free_bytes")).toDouble(), 0.0);
	QCOMPARE(full.result.value(QStringLiteral("seconds")).toDouble(), 0.0);

	// State 4: the seam off - the take directory's own volume is measured and answered as before.
	control::setVolumeReadingForTest(false, true, 0);
	const ControlResult measured = run(QStringLiteral("record.remaining"));
	QVERIFY2(measured.ok, qPrintable(measured.errorMessage));
	QCOMPARE(measured.result.value(QStringLiteral("directory")).toString(), takes.path());
	const double free = measured.result.value(QStringLiteral("free_bytes")).toDouble();
	const double expected = free / (rate * 3.0);
	QVERIFY(free > 0.0);
	QVERIFY2(qAbs(measured.result.value(QStringLiteral("seconds")).toDouble() - expected) <= 1e-9 * qMax(1.0, expected),
		qPrintable(QStringLiteral("one armed route writes at its own rate, expected %1 seconds").arg(expected)));
	QVERIFY(run(QStringLiteral("record.disarm_track"), {{QStringLiteral("route"), 0}}).ok);
}
void RecordToolsTest::armedRoutesOnOneVolumeShareItsFreeSpace() {
	QTemporaryDir takes;
	QVERIFY2(takes.isValid(), "could not make a take directory");
	QVERIFY(QDir().mkpath(takes.filePath(QStringLiteral("first"))));
	QVERIFY(QDir().mkpath(takes.filePath(QStringLiteral("second"))));
	QVERIFY2(run(QStringLiteral("record.arm_track"), {{QStringLiteral("route"), 0},
		{QStringLiteral("file"), takes.filePath(QStringLiteral("first/route0.wav"))}}).ok, "record.arm_track 0 refused");
	QVERIFY2(run(QStringLiteral("record.arm_track"), {{QStringLiteral("route"), 1},
		{QStringLiteral("file"), takes.filePath(QStringLiteral("second/route1.wav"))}}).ok, "record.arm_track 1 refused");

	const ControlResult left = run(QStringLiteral("record.remaining"));
	QVERIFY2(left.ok, qPrintable(left.errorMessage));
	QCOMPARE(left.result.value(QStringLiteral("armed_routes")).toInt(), 2);
	QVERIFY(left.result.value(QStringLiteral("directory")).toString().startsWith(takes.path()));
	const double free = left.result.value(QStringLiteral("free_bytes")).toDouble();
	const double rate = static_cast<double>(Engine::audioEngine()->outputSampleRate());
	QVERIFY(free > 0.0);
	// Both routes write 24-bit mono into the same pool: the volume lasts free / (2 routes * 3 bytes * rate).
	const double expected = free / (rate * 3.0 * 2.0);
	const double seconds = left.result.value(QStringLiteral("seconds")).toDouble();
	QVERIFY2(qAbs(seconds - expected) <= 1e-9 * qMax(1.0, expected),
		qPrintable(QStringLiteral("seconds %1, expected %2 for two routes on one volume").arg(seconds).arg(expected)));

	QVERIFY(run(QStringLiteral("record.disarm_track"), {{QStringLiteral("route"), 0}}).ok);
	QVERIFY(run(QStringLiteral("record.disarm_track"), {{QStringLiteral("route"), 1}}).ok);
}
void RecordToolsTest::armedRoutesOnIndependentMountsDoNotShare() {
	const QString tmpPath = QStringLiteral("/tmp");
	const QString shmPath = QStringLiteral("/dev/shm");
	struct stat stTmp, stShm;
	if (::stat(tmpPath.toUtf8().constData(), &stTmp) != 0
		|| ::stat(shmPath.toUtf8().constData(), &stShm) != 0)
	{
		QSKIP("required mount points are not available on this host");
	}
	const QStorageInfo tmpStorage(tmpPath);
	const QStorageInfo shmStorage(shmPath);
	if (!tmpStorage.isValid() || !shmStorage.isValid())
	{
		QSKIP("required volumes cannot be measured on this host");
	}
	if (stTmp.st_dev == stShm.st_dev)
	{
		QSKIP("host does not provide two independent mounts sharing a device label");
	}
	// The two mounts are expected to advertise the same device label for this test's premise.
	if (tmpStorage.device() != shmStorage.device())
	{
		QSKIP("host mounts do not share a device label");
	}

	QTemporaryDir tmpTakes(QStringLiteral("/tmp/zt-XXXXXX"));
	if (!tmpTakes.isValid()) { QSKIP("cannot make a take directory under /tmp"); }
	QVERIFY(QDir().mkpath(tmpTakes.filePath(QStringLiteral("d"))));
	QTemporaryDir shmTakes(shmPath + QStringLiteral("/zene-takes-XXXXXX"));
	if (!shmTakes.isValid()) { QSKIP("cannot make a take directory under /dev/shm"); }
	QVERIFY(QDir().mkpath(shmTakes.filePath(QStringLiteral("d"))));

	QVERIFY2(run(QStringLiteral("record.arm_track"), {{QStringLiteral("route"), 0},
		{QStringLiteral("file"), tmpTakes.filePath(QStringLiteral("d/route0.wav"))}}).ok, "arm 0 refused");
	QVERIFY2(run(QStringLiteral("record.arm_track"), {{QStringLiteral("route"), 1},
		{QStringLiteral("file"), shmTakes.filePath(QStringLiteral("d/route1.wav"))}}).ok, "arm 1 refused");

	const ControlResult left = run(QStringLiteral("record.remaining"));
	QVERIFY2(left.ok, qPrintable(left.errorMessage));
	QCOMPARE(left.result.value(QStringLiteral("armed_routes")).toInt(), 2);
	const QString dir = left.result.value(QStringLiteral("directory")).toString();
	QVERIFY2(dir.startsWith(tmpTakes.path()) || dir.startsWith(shmTakes.path()),
		qPrintable(QStringLiteral("directory %1 is neither of the two take directories").arg(dir)));
	// The free bytes the answer quotes are the ones of the volume it names.
	const double free = left.result.value(QStringLiteral("free_bytes")).toDouble();
	const double measured = static_cast<double>(QStorageInfo(dir).bytesAvailable());
	QVERIFY2(qAbs(free - measured) <= qMax(1048576.0, measured * 0.05),
		qPrintable(QStringLiteral("free_bytes %1, measured %2 on %3").arg(free).arg(measured).arg(dir)));
	// Each mount has a route of its own, so the winning volume's free bytes last ONE route's
	// writing rate; pooling the two mounts into one budget would halve the answer.
	const double rate = static_cast<double>(Engine::audioEngine()->outputSampleRate());
	const double expected = free / (rate * 3.0);
	const double seconds = left.result.value(QStringLiteral("seconds")).toDouble();
	QVERIFY2(qAbs(seconds - expected) <= 1e-9 * qMax(1.0, expected),
		qPrintable(QStringLiteral("seconds %1, expected %2 for one route a mount").arg(seconds).arg(expected)));

	QVERIFY(run(QStringLiteral("record.disarm_track"), {{QStringLiteral("route"), 0}}).ok);
	QVERIFY(run(QStringLiteral("record.disarm_track"), {{QStringLiteral("route"), 1}}).ok);
}
void RecordToolsTest::armedRoutesOnSameFilesystemCoalesce() {
	QTemporaryDir takes;
	QVERIFY2(takes.isValid(), "could not make a take directory");
	QVERIFY(QDir().mkpath(takes.filePath(QStringLiteral("d"))));

	const QString linkPath = takes.path() + QStringLiteral("/link");
	QVERIFY2(QFile::link(takes.path(), linkPath), "could not create a link to the take directory");

	struct stat stReal, stLink;
	QVERIFY2(::stat(takes.path().toUtf8().constData(), &stReal) == 0, "stat(real) failed");
	QVERIFY2(::stat(linkPath.toUtf8().constData(), &stLink) == 0, "stat(link) failed");
	QVERIFY2(stReal.st_dev == stLink.st_dev, "link does not share the underlying filesystem");

	QVERIFY2(run(QStringLiteral("record.arm_track"), {{QStringLiteral("route"), 0},
		{QStringLiteral("file"), takes.filePath(QStringLiteral("d/route0.wav"))}}).ok, "arm 0 refused");
	QVERIFY2(run(QStringLiteral("record.arm_track"), {{QStringLiteral("route"), 1},
		{QStringLiteral("file"), linkPath + QStringLiteral("/d/route1.wav")}}).ok, "arm 1 refused");

	const ControlResult left = run(QStringLiteral("record.remaining"));
	QVERIFY2(left.ok, qPrintable(left.errorMessage));
	QCOMPARE(left.result.value(QStringLiteral("armed_routes")).toInt(), 2);
	// One filesystem, two routes: its free bytes last two routes' writing rate.
	const double free = left.result.value(QStringLiteral("free_bytes")).toDouble();
	const double measured = static_cast<double>(QStorageInfo(takes.path()).bytesAvailable());
	QVERIFY2(qAbs(free - measured) <= qMax(1048576.0, measured * 0.05),
		qPrintable(QStringLiteral("free_bytes %1, measured %2").arg(free).arg(measured)));
	const double rate = static_cast<double>(Engine::audioEngine()->outputSampleRate());
	const double expected = free / (rate * 3.0 * 2.0);
	const double seconds = left.result.value(QStringLiteral("seconds")).toDouble();
	QVERIFY2(qAbs(seconds - expected) <= 1e-9 * qMax(1.0, expected),
		qPrintable(QStringLiteral("seconds %1, expected %2 for two routes on one filesystem").arg(seconds).arg(expected)));

	QVERIFY(run(QStringLiteral("record.disarm_track"), {{QStringLiteral("route"), 0}}).ok);
	QVERIFY(run(QStringLiteral("record.disarm_track"), {{QStringLiteral("route"), 1}}).ok);
}
