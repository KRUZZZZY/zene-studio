/*
 * ClipJoinRippleTest.cpp - joining MIDI clips, ripple on move and on insert, MIDI mappings made over the socket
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

/*! 0.5.0 W2 gaps found by the row audit (research/reviews/audit-rows-1.md): clip.join glues MIDI
 *  clips (ED-031), ripple moves what follows a moved or repeated clip (ED-043), and controller.map /
 *  unmap make and remove a MIDI mapping without learn (WF-124) - each one undo step. */

#include <QtTest>

#include <QJsonArray>

#include <limits>

#include "ArrangementEdits.h"
#include "ControlAutomationSupport.h"
#include "ControlDeviceSupport.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "ControllerConnection.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "MidiController.h"
#include "ProjectMarkers.h"
#include "ProjectJournal.h"
#include "Song.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

QList<int> startsOf(const Track* track)
{
	QList<int> out;
	for (const Clip* clip : track->getClips()) { out << clip->startPosition().getTicks(); }
	std::sort(out.begin(), out.end());
	return out;
}

//! The clip-local tick of @a clip's note at @a key, or -1 when the clip has none.
int notePositionAt(const MidiClip* clip, int key)
{
	for (const Note* note : clip->notes())
	{
		if (note->key() == key) { return static_cast<int>(note->pos().getTicks()); }
	}
	return -1;
}

} // namespace

class ClipJoinRippleTest : public QObject
{
	Q_OBJECT

private:
	InstrumentTrack* m_track = nullptr;

	MidiClip* clipAt(int position, int length, int key)
	{
		auto* clip = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(position)));
		clip->addNote(Note(TimePos(12), TimePos(0), key), false);
		clip->setAutoResize(false);
		clip->changeLength(TimePos(length));
		return clip;
	}

private slots:
	void initTestCase()
	{
		#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);  // the build's tripleoscillator, for the track-form parameter below
#endif
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::getSong()->clearProject();
		Engine::destroy();
	}

	void init()
	{
		Engine::getSong()->clearProject();
		m_track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	}

	void cleanup() { run(QStringLiteral("arrangement.modes"), {{QStringLiteral("ripple"), QStringLiteral("off")}}); }

	void joiningGluesTheNotesIntoTheFirstClip()
	{
		MidiClip* a = clipAt(0, 96, 60);
		MidiClip* b = clipAt(192, 96, 64);
		const ControlResult joined = run(QStringLiteral("clip.join"), {{QStringLiteral("clips"),
			QJsonArray{control::clipIdOf(b), control::clipIdOf(a)}}});
		QVERIFY2(joined.ok, qPrintable(joined.errorMessage));
		QCOMPARE(m_track->getClips().size(), std::size_t{1});
		QCOMPARE(static_cast<int>(a->length().getTicks()), 288);
		QCOMPARE(a->notes().size(), std::size_t{2});
		QCOMPARE(static_cast<int>(a->notes().back()->pos().getTicks()), 192);  // at its song position
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(m_track->getClips().size(), std::size_t{2});
		QCOMPARE(run(QStringLiteral("clip.join"), {{QStringLiteral("clips"), QJsonArray{control::clipIdOf(m_track->getClips().front())}}}).errorKind,
			ControlErrorKind::InvalidArgs);
	}

	//! The join's contract is that the EARLIEST clip keeps its id, and the join positions the notes from
	//! startPosition + startTimeOffset. A slipped clip (position 0, content from 200) is not the earliest
	//! by that measure, so the clip at 100 survives - sorting by startPosition alone picked the slipped one
	//! and then refused the join, because the survivor's note would have moved to a negative clip tick.
	void joiningPicksTheEarliestClipInSongTimeNotInPositionOrder()
	{
		MidiClip* slipped = clipAt(0, 96, 60);            // its content starts at song tick 200
		slipped->setStartTimeOffset(TimePos(200));
		MidiClip* early = clipAt(100, 96, 64);            // its content starts at song tick 100
		early->setStartTimeOffset(TimePos(0));
		const QString earlyId = control::clipIdOf(early);

		const ControlResult joined = run(QStringLiteral("clip.join"), {{QStringLiteral("clips"),
			QJsonArray{control::clipIdOf(slipped), control::clipIdOf(early)}}});
		QVERIFY2(joined.ok, qPrintable(joined.errorMessage));
		QCOMPARE(joined.result.value(QStringLiteral("clip")).toString(), earlyId);  // earliest keeps its id
		QCOMPARE(m_track->getClips().size(), std::size_t{1});
		QCOMPARE(dynamic_cast<MidiClip*>(m_track->getClips().front()), early);
		QCOMPARE(notePositionAt(early, 64), 0);     // its own note at 0, unmoved
		QCOMPARE(notePositionAt(early, 60), 100);   // at song tick 200, less the origin 100
		QCOMPARE(static_cast<int>(early->length().getTicks()), 96);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(m_track->getClips().size(), std::size_t{2});  // one undo step
	}

	//! Two clips at the SAME arrangement position differ only by their start-time offsets: the one whose
	//! content starts earlier (offset 0) is the earliest, whatever order the clips were named in. Sorting by
	//! startPosition left them a tie, and the input order decided which id survived.
	void joiningTwoClipsAtOnePositionPicksTheEarlierOffset()
	{
		MidiClip* atZero = clipAt(0, 96, 64);   // its content starts at song tick 0
		MidiClip* slipped = clipAt(0, 96, 60);  // and this one at song tick 48
		slipped->setStartTimeOffset(TimePos(48));
		const QString atZeroId = control::clipIdOf(atZero);

		const ControlResult joined = run(QStringLiteral("clip.join"), {{QStringLiteral("clips"),
			QJsonArray{control::clipIdOf(slipped), control::clipIdOf(atZero)}}});
		QVERIFY2(joined.ok, qPrintable(joined.errorMessage));
		QCOMPARE(joined.result.value(QStringLiteral("clip")).toString(), atZeroId);  // earliest keeps its id
		QCOMPARE(m_track->getClips().size(), std::size_t{1});
		QCOMPARE(dynamic_cast<MidiClip*>(m_track->getClips().front()), atZero);
		QCOMPARE(notePositionAt(atZero, 64), 0);   // its own note at 0, unmoved
		QCOMPARE(notePositionAt(atZero, 60), 48);  // at song tick 48, less the origin 0
	}

	//! A MIDI clip's controller lanes are in CLIP time, so a time scale has to move them
	//! with the notes: a CC point at tick 100 next to a note at tick 100 stays next to it.
	void scalingAMidiClipScalesItsControllerPointsToo()
	{
		MidiClip* a = clipAt(0, 192, 60);
		a->addNote(Note(TimePos(12), TimePos(100), 60), false);  // length 12, at tick 100
		const QJsonObject set{{QStringLiteral("clip"), control::clipIdOf(a)}, {QStringLiteral("lane"), QStringLiteral("cc:7")},
			{QStringLiteral("points"), QJsonArray{{QJsonObject{{QStringLiteral("tick"), 100}, {QStringLiteral("value"), 64}}}}}};
		QVERIFY(run(QStringLiteral("clip.controllers_set"), set).ok);
		QCOMPARE(a->notes().size(), std::size_t{2});

		QVERIFY(run(QStringLiteral("clip.time_scale"), {{QStringLiteral("clip"), control::clipIdOf(a)}, {QStringLiteral("factor"), 2}}).ok);
		QCOMPARE(a->notes().size(), std::size_t{2});
		QCOMPARE(static_cast<int>(a->notes().back()->pos().getTicks()), 200);  // the note at tick 100 moved to 200
		const ControllerLane* lane = a->controllers().lane(ControllerKind::ControlChange, 7);
		QVERIFY(lane != nullptr);
		QCOMPARE(lane->points.size(), std::size_t{1});
		QCOMPARE(static_cast<int>(lane->points.front().tick), 200);  // and its point moved with it
	}

	//! A note whose start scales past the largest tick is refused whole: nothing moves, nothing is checkpointed.
	void scalingRefusesANotePastTheLargestTick()
	{
		MidiClip* a = clipAt(0, 192, 60);
		const int top = std::numeric_limits<tick_t>::max();
		a->addNote(Note(TimePos(12), TimePos(top - 100), 62), false);
		const ControlResult scaled = run(QStringLiteral("clip.time_scale"),
			{{QStringLiteral("clip"), control::clipIdOf(a)}, {QStringLiteral("factor"), 2}});
		QVERIFY(!scaled.ok);
		QCOMPARE(scaled.errorKind, ControlErrorKind::Refused);
		QCOMPARE(a->notes().size(), std::size_t{2});
		QCOMPARE(static_cast<int>(a->notes().back()->pos().getTicks()), top - 100);
		QCOMPARE(static_cast<int>(a->length().getTicks()), 192);
	}

	//! A note whose length scales past the largest tick used to clamp silently to a length of 1 (the wrap of the
	//! narrowing cast). It is refused whole now.
	void scalingRefusesANoteLengthPastTheLargestTick()
	{
		MidiClip* a = clipAt(0, 192, 60);
		a->addNote(Note(TimePos(1 << 30), TimePos(10), 62), false);
		const ControlResult scaled = run(QStringLiteral("clip.time_scale"),
			{{QStringLiteral("clip"), control::clipIdOf(a)}, {QStringLiteral("factor"), 4}});
		QVERIFY(!scaled.ok);
		QCOMPARE(scaled.errorKind, ControlErrorKind::Refused);
		QCOMPARE(a->notes().size(), std::size_t{2});
		QCOMPARE(static_cast<int>(a->notes().back()->length().getTicks()), 1 << 30);
		QCOMPARE(static_cast<int>(a->length().getTicks()), 192);
	}

	//! A clip whose length scales past the largest tick is refused whole.
	void scalingRefusesAClipLengthPastTheLargestTick()
	{
		MidiClip* a = clipAt(0, 1 << 30, 60);
		const ControlResult scaled = run(QStringLiteral("clip.time_scale"),
			{{QStringLiteral("clip"), control::clipIdOf(a)}, {QStringLiteral("factor"), 4}});
		QVERIFY(!scaled.ok);
		QCOMPARE(scaled.errorKind, ControlErrorKind::Refused);
		QCOMPARE(static_cast<int>(a->length().getTicks()), 1 << 30);
		QCOMPARE(a->notes().size(), std::size_t{1});
		QCOMPARE(static_cast<int>(a->notes().front()->pos().getTicks()), 0);  // clipAt's note, untouched
	}

	//! A controller point near the top of the tick range scaled by 2 used to wrap negative in
	//! the narrowing cast; the scale is now refused whole, and the point stays where it was.
	void scalingRefusesAControllerPointPastTheLargestTick()
	{
		MidiClip* a = clipAt(0, 192, 60);
		const int top = std::numeric_limits<tick_t>::max();
		const QJsonObject set{{QStringLiteral("clip"), control::clipIdOf(a)}, {QStringLiteral("lane"), QStringLiteral("cc:7")},
			{QStringLiteral("points"), QJsonArray{{QJsonObject{{QStringLiteral("tick"), top}, {QStringLiteral("value"), 64}}}}}};
		QVERIFY(run(QStringLiteral("clip.controllers_set"), set).ok);

		const ControlResult scaled = run(QStringLiteral("clip.time_scale"),
			{{QStringLiteral("clip"), control::clipIdOf(a)}, {QStringLiteral("factor"), 2}});
		QVERIFY(!scaled.ok);
		QCOMPARE(scaled.errorKind, ControlErrorKind::Refused);
		const ControllerLane* lane = a->controllers().lane(ControllerKind::ControlChange, 7);
		QVERIFY(lane != nullptr);
		QCOMPARE(lane->points.size(), std::size_t{1});
		QCOMPARE(static_cast<int>(lane->points.front().tick), top);
		QCOMPARE(static_cast<int>(a->length().getTicks()), 192);
	}

	//! A join from a non-zero origin: the later clip starts near the top of the range and its note is moved by the
	//! song delta. The old order (from + pos - origin) overflowed in its middle term even though the result fits;
	//! this pins the moved positions at that origin (see the UBSan note in the report: the values agree under wrap).
	void joiningFromANonZeroOriginKeepsEveryNoteAtItsSongPosition()
	{
		const int top = std::numeric_limits<tick_t>::max();
		MidiClip* a = clipAt(1000, 96, 60);
		MidiClip* b = clipAt(top - 500, 96, 64);
		b->addNote(Note(TimePos(12), TimePos(800), 62), false);
		const ControlResult joined = run(QStringLiteral("clip.join"), {{QStringLiteral("clips"),
			QJsonArray{control::clipIdOf(a), control::clipIdOf(b)}}});
		QVERIFY2(joined.ok, qPrintable(joined.errorMessage));
		QCOMPARE(m_track->getClips().size(), std::size_t{1});
		const auto positionOf = [a](int key) {
			for (const Note* note : a->notes())
			{
				if (note->key() == key) { return static_cast<int>(note->pos().getTicks()); }
			}
			return -1;
		};
		QCOMPARE(positionOf(60), 0);               // the first clip's own note, unmoved
		QCOMPARE(positionOf(64), top - 1500);      // its song start top-500, less the origin 1000
		QCOMPARE(positionOf(62), top - 700);       // pos 800 on top of that start: top-500+800-1000
	}

	//! A later clip's note that the join moves past the largest tick used to wrap in tick_t; the join is refused
	//! before anything moves.
	void joiningRefusesANotePastTheLargestTick()
	{
		MidiClip* a = clipAt(0, 96, 60);
		MidiClip* b = clipAt(192, 96, 64);
		const int top = std::numeric_limits<tick_t>::max();
		b->addNote(Note(TimePos(12), TimePos(top - 100), 62), false);  // moved by 192: past the largest tick

		const ControlResult joined = run(QStringLiteral("clip.join"), {{QStringLiteral("clips"),
			QJsonArray{control::clipIdOf(a), control::clipIdOf(b)}}});
		QVERIFY(!joined.ok);
		QCOMPARE(joined.errorKind, ControlErrorKind::Refused);
		QCOMPARE(m_track->getClips().size(), std::size_t{2});
		QCOMPARE(a->notes().size(), std::size_t{1});
		QCOMPARE(b->notes().size(), std::size_t{2});
		QCOMPARE(static_cast<int>(b->notes().back()->pos().getTicks()), top - 100);
	}

	//! A note whose moved START is representable but whose moved END is not: the preflight checked only the
	//! start, so the join stored a note whose Note::endPos() wrapped through int. It is refused whole now,
	//! with the project and the journal untouched.
	void joiningRefusesANoteEndPastTheLargestTick()
	{
		MidiClip* a = clipAt(0, 96, 60);
		MidiClip* b = clipAt(192, 96, 64);
		const int top = std::numeric_limits<tick_t>::max();
		b->addNote(Note(TimePos(12), TimePos(top - 200), 62), false);  // moved by 192: start top-8, end top+4
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		const int depthBefore = journal->undoDepth();

		const ControlResult joined = run(QStringLiteral("clip.join"), {{QStringLiteral("clips"),
			QJsonArray{control::clipIdOf(a), control::clipIdOf(b)}}});
		QVERIFY(!joined.ok);
		QCOMPARE(joined.errorKind, ControlErrorKind::Refused);
		QCOMPARE(journal->undoDepth(), depthBefore);
		QCOMPARE(m_track->getClips().size(), std::size_t{2});
		QCOMPARE(a->notes().size(), std::size_t{1});
		QCOMPARE(b->notes().size(), std::size_t{2});
		QCOMPARE(static_cast<int>(b->notes().back()->pos().getTicks()), top - 200);
		QCOMPARE(static_cast<int>(b->notes().back()->length().getTicks()), 12);
	}

	//! A later clip's controller point that the join moves past the largest tick used to wrap
	//! in the signed add; the join is refused before anything moves.
	void joiningRefusesAControllerPointPastTheLargestTick()
	{
		MidiClip* a = clipAt(0, 96, 60);
		MidiClip* b = clipAt(192, 96, 64);
		const int nearTop = std::numeric_limits<tick_t>::max() - 100;
		const QJsonObject set{{QStringLiteral("clip"), control::clipIdOf(b)}, {QStringLiteral("lane"), QStringLiteral("cc:11")},
			{QStringLiteral("points"), QJsonArray{{QJsonObject{{QStringLiteral("tick"), nearTop}, {QStringLiteral("value"), 90}}}}}};
		QVERIFY(run(QStringLiteral("clip.controllers_set"), set).ok);

		const ControlResult joined = run(QStringLiteral("clip.join"), {{QStringLiteral("clips"),
			QJsonArray{control::clipIdOf(a), control::clipIdOf(b)}}});
		QVERIFY(!joined.ok);
		QCOMPARE(joined.errorKind, ControlErrorKind::Refused);
		QCOMPARE(m_track->getClips().size(), std::size_t{2});
		QVERIFY(a->controllers().lane(ControllerKind::ControlChange, 11) == nullptr);
		QCOMPARE(b->notes().size(), std::size_t{1});
	}

	//! ED-031 joins the NOTES of the later clips into the first; their controller lanes are
	//! their content too, and the clip that carried them is deleted - so they must come too.
	void joiningKeepsTheOtherClipsControllerLanes()
	{
		MidiClip* a = clipAt(0, 96, 60);
		MidiClip* b = clipAt(192, 96, 64);
		const QJsonObject first{{QStringLiteral("tick"), 0}, {QStringLiteral("value"), 20}};
		const QJsonObject second{{QStringLiteral("tick"), 24}, {QStringLiteral("value"), 90}};
		const QJsonObject set{{QStringLiteral("clip"), control::clipIdOf(b)}, {QStringLiteral("lane"), QStringLiteral("cc:11")},
			{QStringLiteral("points"), QJsonArray{first, second}}};
		QVERIFY(run(QStringLiteral("clip.controllers_set"), set).ok);

		QVERIFY(run(QStringLiteral("clip.join"), {{QStringLiteral("clips"),
			QJsonArray{control::clipIdOf(a), control::clipIdOf(b)}}}).ok);
		QCOMPARE(m_track->getClips().size(), std::size_t{1});
		const ControllerLane* lane = a->controllers().lane(ControllerKind::ControlChange, 11);
		QVERIFY2(lane != nullptr, "the joined clip dropped the deleted clip's controller lane");
		QCOMPARE(lane->points.size(), std::size_t{2});
		// b started 192 later in song time, and the first clip starts at 0: the points move by
		// the same delta the notes moved by (192), so tick 24 lands at 216.
		QCOMPARE(static_cast<int>(lane->points.front().tick), 192);
		QCOMPARE(static_cast<int>(lane->points.back().tick), 216);
		QCOMPARE(a->notes().back()->pos().getTicks(), 192);
	}

	void rippleCarriesWhatFollowsAMove()
	{
		MidiClip* a = clipAt(0, 96, 60);
		clipAt(96, 96, 62);
		clipAt(192, 96, 64);
		QVERIFY(run(QStringLiteral("arrangement.modes"), {{QStringLiteral("ripple"), QStringLiteral("track")}}).ok);
		QVERIFY(run(QStringLiteral("clip.move"), {{QStringLiteral("clip"), control::clipIdOf(a)}, {QStringLiteral("position"), 48}}).ok);
		QCOMPARE(startsOf(m_track), (QList<int>{48, 144, 240}));  // the two after it moved by the same 48
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(startsOf(m_track), (QList<int>{0, 96, 192}));
		// Overlap free: the move lands on the next clip, which the default (trim) would cut.
		QVERIFY(run(QStringLiteral("arrangement.modes"), {{QStringLiteral("ripple"), QStringLiteral("off")}, {QStringLiteral("overlap"), QStringLiteral("free")}}).ok);
		QVERIFY(run(QStringLiteral("clip.move"), {{QStringLiteral("clip"), control::clipIdOf(m_track->getClips().front())},
			{QStringLiteral("position"), 24}}).ok);
		QVERIFY(startsOf(m_track).contains(96) && startsOf(m_track).contains(192));  // without ripple nothing else moves
	}

	void rippleMakesRoomForRepeats()
	{
		MidiClip* a = clipAt(0, 96, 60);
		clipAt(96, 96, 62);
		QVERIFY(run(QStringLiteral("arrangement.modes"), {{QStringLiteral("ripple"), QStringLiteral("track")}}).ok);
		QVERIFY(run(QStringLiteral("clip.repeat"), {{QStringLiteral("clip"), control::clipIdOf(a)}, {QStringLiteral("count"), 2}}).ok);
		QCOMPARE(startsOf(m_track), (QList<int>{0, 96, 192, 288}));  // the follower moved 192 later
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(startsOf(m_track), (QList<int>{0, 96}));
	}

	void edgeSnapKeepsDistancesWithinTickRange()
	{
		QVERIFY(ProjectMarkers::instance().add(0, QStringLiteral("zero"), QString()) > 0);
		constexpr tick_t length = 1;
		constexpr tick_t tolerance = 4;
		const tick_t maximum = std::numeric_limits<tick_t>::max();
		const tick_t minimum = std::numeric_limits<tick_t>::min();

		const arrangement::SnapHit nearMaximum = arrangement::snapToEdgesHit(maximum, length, nullptr, tolerance);
		QCOMPARE(nearMaximum.start, maximum);
		QVERIFY(nearMaximum.kind == arrangement::SnapHit::Kind::None);
		const arrangement::SnapHit nearMinimum = arrangement::snapToEdgesHit(minimum, length, nullptr, tolerance);
		QCOMPARE(nearMinimum.start, minimum);
		QVERIFY(nearMinimum.kind == arrangement::SnapHit::Kind::None);
	}

	void aMappingIsMadeAndRemovedOverTheSocket()
	{
		// The track's volume, by the name the mapping list shows (instrument and effect parameters can
		// also be given the automation way, track + parameter).
		const QString target = m_track->volumeModel()->fullDisplayName();
		const ControlResult mapped = run(QStringLiteral("controller.map"), {{QStringLiteral("target"), target},
			{QStringLiteral("channel"), 2}, {QStringLiteral("controller"), 7}});
		QVERIFY2(mapped.ok, qPrintable(mapped.errorMessage));
		const ControllerConnection* connection = m_track->volumeModel()->controllerConnection();
		QVERIFY(connection != nullptr);
		auto* midi = dynamic_cast<MidiController*>(const_cast<ControllerConnection*>(connection)->getController());
		QVERIFY(midi != nullptr);
		QCOMPARE(midi->midiPort().inputChannel(), 2);
		QCOMPARE(midi->midiPort().inputController(), 7);
		const QJsonArray controls = run(QStringLiteral("controller.surface_state")).result.value(QStringLiteral("controls")).toArray();
		QCOMPARE(controls.size(), 1);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(m_track->volumeModel()->controllerConnection() == nullptr);
		QVERIFY(run(QStringLiteral("control.redo")).ok);
		QVERIFY(m_track->volumeModel()->controllerConnection() != nullptr);
		const QString name = controls.first().toObject().value(QStringLiteral("control")).toString();
		QVERIFY(run(QStringLiteral("controller.unmap"), {{QStringLiteral("target"), name}}).ok);
		QVERIFY(m_track->volumeModel()->controllerConnection() == nullptr);
		QCOMPARE(run(QStringLiteral("controller.unmap"), {{QStringLiteral("target"), name}}).errorKind, ControlErrorKind::NotFound);
	}

	//! Both address forms at once: 'target' must not be silently dropped next to track + parameter.
	void mappingWithBothAddressFormsIsRefused()
	{
		QVERIFY(m_track->loadInstrument(QStringLiteral("tripleoscillator")) != nullptr);
		const QString track = control::trackIdOf(m_track);
		const QJsonArray parameters = run(QStringLiteral("automation.get_state"), {{QStringLiteral("track"), track}}).result
			.value(QStringLiteral("tracks")).toArray().first().toObject().value(QStringLiteral("parameters")).toArray();
		QVERIFY(!parameters.isEmpty());
		const QString parameter = parameters.first().toObject().value(QStringLiteral("id")).toString();
		ControlTarget resolved;
		control::AutomationParameter found;
		ControlResult resolveError;
		QVERIFY2(control::resolveAutomationParameter({{QStringLiteral("track"), track}, {QStringLiteral("parameter"), parameter}},
			&resolved, &found, &resolveError), qPrintable(resolveError.errorMessage));
		AutomatableModel* parameterModel = found.model;
		const QString volume = m_track->volumeModel()->fullDisplayName();
		const int depth = run(QStringLiteral("control.undo_depth")).result.value(QStringLiteral("depth")).toInt();

		// The track form names an instrument parameter; 'target' names the track volume. Before the
		// fix this mapped the instrument parameter and dropped 'target' without a word.
		const ControlResult both = run(QStringLiteral("controller.map"), {{QStringLiteral("track"), track},
			{QStringLiteral("parameter"), parameter}, {QStringLiteral("target"), volume},
			{QStringLiteral("channel"), 2}, {QStringLiteral("controller"), 7}});
		QVERIFY(!both.ok);
		QCOMPARE(both.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY2(both.errorMessage.contains(QStringLiteral("target")) && both.errorMessage.contains(QStringLiteral("track")),
			qPrintable(both.errorMessage));
		QVERIFY(m_track->volumeModel()->controllerConnection() == nullptr);
		QCOMPARE(run(QStringLiteral("controller.surface_state")).result.value(QStringLiteral("controls")).toArray().size(), 0);

		// A 'target' that names nothing is refused too, not ignored next to a valid track form.
		const ControlResult bogus = run(QStringLiteral("controller.map"), {{QStringLiteral("track"), track},
			{QStringLiteral("parameter"), parameter}, {QStringLiteral("target"), QStringLiteral("no such parameter")},
			{QStringLiteral("controller"), 7}});
		QCOMPARE(bogus.errorKind, ControlErrorKind::InvalidArgs);

		// controller.unmap shares the addressing, so it refuses the pair the same way.
		QCOMPARE(run(QStringLiteral("controller.unmap"), {{QStringLiteral("track"), track},
			{QStringLiteral("parameter"), parameter}, {QStringLiteral("target"), volume}}).errorKind,
			ControlErrorKind::InvalidArgs);
		QCOMPARE(run(QStringLiteral("control.undo_depth")).result.value(QStringLiteral("depth")).toInt(), depth);

		// Each form alone still maps, exactly as before.
		QVERIFY2(run(QStringLiteral("controller.map"), {{QStringLiteral("track"), track},
			{QStringLiteral("parameter"), parameter}, {QStringLiteral("controller"), 9}}).ok, "track + parameter alone");
		QCOMPARE(run(QStringLiteral("controller.surface_state")).result.value(QStringLiteral("controls")).toArray().size(), 1);
		QVERIFY(parameterModel->controllerConnection() != nullptr);
		QVERIFY2(run(QStringLiteral("controller.unmap"), {{QStringLiteral("track"), track},
			{QStringLiteral("parameter"), parameter}}).ok, "track + parameter unmaps alone");
		QVERIFY(parameterModel->controllerConnection() == nullptr);
		QVERIFY2(run(QStringLiteral("controller.map"), {{QStringLiteral("target"), volume},
			{QStringLiteral("controller"), 11}}).ok, "'target' alone");
		QVERIFY(m_track->volumeModel()->controllerConnection() != nullptr);
		QVERIFY(run(QStringLiteral("controller.unmap"), {{QStringLiteral("target"), volume}}).ok);
	}
};

QTEST_MAIN(ClipJoinRippleTest)
#include "ClipJoinRippleTest.moc"
