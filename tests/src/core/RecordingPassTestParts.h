/*
 * RecordingPassTestParts.h - included by RecordingPassTest.cpp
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

void RecordingPassTest::theOptionsAreSetAndUndone()
{
	const ControlResult set = run(QStringLiteral("transport.record_options"), {{QStringLiteral("count_in_bars"), 1},
		{QStringLiteral("pre_roll_bars"), 1}, {QStringLiteral("mode"), QStringLiteral("replace")}});
	QVERIFY2(set.ok, qPrintable(set.errorMessage));
	QCOMPARE(recordoptions::options().countInBars, 1);
	QVERIFY(recordoptions::options().mode == recordoptions::Mode::Replace);
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QCOMPARE(recordoptions::options().countInBars, 0);
	QCOMPARE(run(QStringLiteral("transport.record_options"), {{QStringLiteral("count_in_bars"), 9}}).errorKind,
		ControlErrorKind::InvalidArgs);
}

void RecordingPassTest::aCountInStartsEarlyAndClicksOnlyThroughIt()
{
	Song* song = Engine::getSong();
	const tick_t bar = song->ticksPerBar();
	recordoptions::setOptions({1, 1, recordoptions::Mode::Overdub});
	song->setPlayPos(4 * bar, Song::PlayMode::Song);
	QCOMPARE(recordoptions::beginPass(song), 4 * bar);  // where Stop returns to
	QCOMPARE(song->getPlayPos(Song::PlayMode::Song).getTicks(), 2 * bar);  // two bars early
	QVERIFY(recordoptions::countingIn(2 * bar));
	QVERIFY(recordoptions::countingIn(3 * bar - 1));
	QVERIFY(!recordoptions::countingIn(3 * bar));  // the pre-roll bar is not clicked
	recordoptions::endPass(song);
	QVERIFY(!recordoptions::countingIn(2 * bar));
	recordoptions::setOptions({});
}

//! Cluster new-p16-182: seek-back wide + clamped to [0, start]: INT_MAX seeks back 12 bars
//! (4+8 at 32/1) clicking 4; INT_MIN (C++ setter only) clamps to 0 no window; near-zero alike.
void RecordingPassTest::aCountInSeekAtTheTickLimitsDoesNotOverflow()
{
	Song* song = Engine::getSong(); MeterModel& meter = song->getTimeSigModel();
	recordoptions::setOptions({4, 8, recordoptions::Mode::Overdub});
	meter.setNumerator(32); meter.setDenominator(1);
	const auto restore = qScopeGuard([&] { recordoptions::endPass(song); recordoptions::setOptions({}); meter.setNumerator(4); meter.setDenominator(4); song->setPlayPos(0, Song::PlayMode::Song); });
	const tick_t top = std::numeric_limits<tick_t>::max();
	QCOMPARE(song->ticksPerBar(), 6144);
	song->setPlayPos(top, Song::PlayMode::Song); QCOMPARE(recordoptions::beginPass(song), top);
	QCOMPARE(song->getPlayPos(Song::PlayMode::Song).getTicks(), top - 12 * 6144);
	QVERIFY(recordoptions::countingIn(top - 12 * 6144) && recordoptions::countingIn(top - 8 * 6144 - 1));
	QVERIFY(!recordoptions::countingIn(top - 8 * 6144)); recordoptions::endPass(song);
	song->setPlayPos(std::numeric_limits<tick_t>::min(), Song::PlayMode::Song);
	QCOMPARE(recordoptions::beginPass(song), std::numeric_limits<tick_t>::min());
	QCOMPARE(song->getPlayPos(Song::PlayMode::Song).getTicks(), tick_t{0}); QVERIFY(!recordoptions::countingIn(0));
	recordoptions::endPass(song); song->setPlayPos(1000, Song::PlayMode::Song);
	QCOMPARE(recordoptions::beginPass(song), tick_t{1000});
	QCOMPARE(song->getPlayPos(Song::PlayMode::Song).getTicks(), tick_t{0});
	QVERIFY(recordoptions::countingIn(0) && recordoptions::countingIn(999));
	QVERIFY(!recordoptions::countingIn(1000)); recordoptions::endPass(song);
}

void RecordingPassTest::cyclingMovesASegmentToTheNextTake()
{
	const QString track = run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("sample")}}).result
		.value(QStringLiteral("track")).toString();
	QVERIFY(run(QStringLiteral("comp.lane_add"), {{QStringLiteral("track"), track}}).ok);
	QVERIFY(run(QStringLiteral("comp.lane_add"), {{QStringLiteral("track"), track}}).ok);
	const ControlResult selected = run(QStringLiteral("comp.select"), {{QStringLiteral("track"), track}, {QStringLiteral("begin"), 0},
		{QStringLiteral("end"), 192}, {QStringLiteral("lane"), 0}});
	QVERIFY2(selected.ok, qPrintable(selected.errorMessage));
	const ControlResult cycled = run(QStringLiteral("comp.cycle"), {{QStringLiteral("track"), track}, {QStringLiteral("tick"), 10}});
	QVERIFY2(cycled.ok, qPrintable(cycled.errorMessage));
	QCOMPARE(cycled.result.value(QStringLiteral("lane")).toInt(), 1);
	QCOMPARE(run(QStringLiteral("comp.cycle"), {{QStringLiteral("track"), track}, {QStringLiteral("tick"), 10}}).result
		.value(QStringLiteral("lane")).toInt(), 0);  // wraps round
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QCOMPARE(run(QStringLiteral("comp.cycle"), {{QStringLiteral("track"), track}, {QStringLiteral("tick"), 10},
		{QStringLiteral("direction"), QStringLiteral("previous")}}).result.value(QStringLiteral("lane")).toInt(), 0);
	QCOMPARE(run(QStringLiteral("comp.cycle"), {{QStringLiteral("track"), track}, {QStringLiteral("tick"), 5000}}).errorKind,
		ControlErrorKind::NotFound);  // no segment there
}

//! Theme 7 (owner decision): Replace erases overlapped NOTES only, at any pitch; Overdub erases nothing.
void RecordingPassTest::replaceErasesOverlappedNotesOnly()
{
	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
	Note* chord = clip->addNote(Note(TimePos(48), TimePos(0), 60), false);    // [0, 48): overlapped
	Note* pad = clip->addNote(Note(TimePos(48), TimePos(24), 72), false);     // [24, 72): overlapped, another pitch
	Note* later = clip->addNote(Note(TimePos(48), TimePos(96), 48), false);   // [96, 144): clear of it
	clip->setControllerPoints(ControllerKind::ControlChange, 1, {{0, 10}, {40, 90}, {120, 30}});
	const std::vector<int> beforePass{chord->id(), pad->id(), later->id()};
	const int laterId = later->id();
	Note* ofThePass = clip->addNote(Note(TimePos(24), TimePos(36), 64), false);  // played in this pass
	const int passId = ofThePass->id();
	const Note recorded(TimePos(30), TimePos(30), 65);  // [30, 60)

	recordoptions::setOptions({0, 0, recordoptions::Mode::Overdub});
	QCOMPARE(recordoptions::replaceOverlapped(clip, recorded, beforePass), 0);
	QCOMPARE(static_cast<int>(clip->notes().size()), 4);

	recordoptions::setOptions({0, 0, recordoptions::Mode::Replace});
	QCOMPARE(recordoptions::replaceOverlapped(clip, recorded, beforePass), 2);
	QCOMPARE(static_cast<int>(clip->notes().size()), 2);
	QList<int> kept;
	for (const Note* note : clip->notes()) { kept << note->id(); }
	QVERIFY(kept.contains(laterId) && kept.contains(passId));
	const ControllerLane* lane = clip->controllers().lane(ControllerKind::ControlChange, 1);
	QVERIFY(lane != nullptr);
	QCOMPARE(static_cast<int>(lane->points.size()), 3);  // the controller lane is untouched

	const QJsonObject reply = run(QStringLiteral("transport.record_options")).result;
	QCOMPARE(reply.value(QStringLiteral("replace_erases")).toString(), QStringLiteral("overlapped_notes_any_pitch"));
	QVERIFY(reply.value(QStringLiteral("replace_keeps")).toArray().contains(QStringLiteral("automation")));
	QVERIFY(reply.value(QStringLiteral("mode_scope")).toString().contains(QStringLiteral("Controllers and automation are kept")));
	recordoptions::setOptions({});
	delete track;
}

//! new-p14-239: Replace checks the before-pass ids with work linear in (ids + clip notes) per call, not in
//! ids * clip notes; the erase is still exactly the overlapped before-pass notes, a note from the pass stays.
void RecordingPassTest::replaceOnABigClipExaminesIdsLinearlyPerCall()
{
	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
	constexpr int count = 400;
	std::vector<int> beforePass;
	for (int i = 0; i < count; ++i)
	{
		beforePass.push_back(clip->addNote(Note(TimePos(10), TimePos(i * 20), 60), false)->id());
	}
	const int passId = clip->addNote(Note(TimePos(10), TimePos(0), 61), false)->id();  // played in this pass

	recordoptions::setOptions({0, 0, recordoptions::Mode::Replace});
	// One recorded note per existing note; each overlaps exactly one of them.
	int removed = 0;
	const std::uint64_t before = recordoptions::beforePassIdsExamined();
	for (int i = 0; i < count; ++i)
	{
		removed += recordoptions::replaceOverlapped(clip, Note(TimePos(10), TimePos(i * 20 + 5), 70), beforePass);
	}
	const std::uint64_t delta = recordoptions::beforePassIdsExamined() - before;
	QCOMPARE(removed, count);
	QCOMPARE(static_cast<int>(clip->notes().size()), 1);
	QCOMPARE(clip->notes().front()->id(), passId);
	// Each call may look at every id once and every clip note once: 400 calls * (400 + 401).
	const std::uint64_t bound = static_cast<std::uint64_t>(count) * (count + count + 1);
	QVERIFY2(delta <= bound, qPrintable(QStringLiteral("before-pass ids examined: %1, bound %2")
		.arg(delta).arg(bound)));
	QCOMPARE(recordoptions::replaceOverlapped(clip, Note(TimePos(10), TimePos(0), 70), beforePass), 0);

	recordoptions::setOptions({0, 0, recordoptions::Mode::Overdub});
	QCOMPARE(recordoptions::replaceOverlapped(clip, Note(TimePos(10), TimePos(0), 70), beforePass), 0);
	QCOMPARE(recordoptions::replaceOverlapped(nullptr, Note(TimePos(10), TimePos(0), 70), beforePass), 0);
	recordoptions::setOptions({});
	delete track;
}
