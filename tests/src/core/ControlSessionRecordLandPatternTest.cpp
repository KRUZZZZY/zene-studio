/*
 * ControlSessionRecordLandPatternTest.cpp - landing refuses a MIDI launch whose
 *                                          pattern the PatternStore no longer holds
 *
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

/*! WHY THIS FILE EXISTS, and why it is its own binary.
 *
 *  session.arrangement_record_land copies a MIDI cell's notes out of the PatternStore column that
 *  cell names (copyPatternNotes). Two ways that column can be gone by the time the performance is
 *  landed:
 *
 *   - the pattern is EDITED AWAY while recording: deleting a pattern track drops its column from
 *     every PatternStore track and empties the session CELL that named it
 *     (SessionModel::patternRemoved), but the recorded EVENTS keep the id the launch played;
 *   - a RESTORED project kept a cell naming a pattern the store does not hold: only
 *     session.set_slot checks pattern ids, and SessionModel stays permissive on load.
 *
 *  Either way copyPatternNotes() copies nothing, and the pass used to land an EMPTY clip while
 *  reporting midi_pattern_copied. It must refuse before the recorder ring is consumed, and must
 *  still land that same performance unchanged once the column is back - and never refuse a stored
 *  pattern that simply has no notes yet (ControlSessionRecordLandTest proves that stays as it was).
 */

#include <QtTest>

#include <QJsonObject>

#include <cstddef>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "Clip.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "Note.h"
#include "PatternStore.h"
#include "SessionArrangementRecorder.h"
#include "SessionPlayback.h"
#include "SessionScheduler.h"
#include "Song.h"
#include "Track.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

SessionArrangementRecorder& recorder() { return Engine::getSong()->sessionScheduler().arrangementRecorder(); }

//! Events waiting in the ring.
size_t pending()
{
	SessionArrangementRecorder::Event events[SessionArrangementRecorder::Capacity];
	return recorder().snapshot(events, SessionArrangementRecorder::Capacity);
}

} // namespace

class ControlSessionRecordLandPatternTest : public QObject
{
	Q_OBJECT

	Song* m_song = nullptr;
	Track* m_first = nullptr;

private slots:
	void initTestCase()
	{
		Engine::init(true);
		// The dummy device is stopped (the sibling test's idiom) so the periods this file
		// drives are the ONLY producers on the ring, and every count below is deterministic.
		Engine::audioEngine()->audioDev()->stopProcessing();
		ControlRegistry::setReady(true);
		m_song = Engine::getSong();
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! Two instrument columns, one pattern column, a 4x2 grid, a MIDI cell in (0,0) and an armed ring.
	void init()
	{
		m_song->clearProject();
		m_first = Track::create(Track::Type::Instrument, m_song);
		QVERIFY(Track::create(Track::Type::Instrument, m_song) != nullptr);
		QVERIFY(Track::create(Track::Type::Pattern, m_song) != nullptr);
		QVERIFY(run(QStringLiteral("session.set_grid"),
			{{QStringLiteral("tracks"), 4}, {QStringLiteral("scenes"), 2}}).ok);
		QVERIFY(run(QStringLiteral("session.set_slot"),
			{{QStringLiteral("track"), 0}, {QStringLiteral("scene"), 0},
				{QStringLiteral("type"), QStringLiteral("midi")}, {QStringLiteral("pattern"), 0},
				{QStringLiteral("name"), QStringLiteral("Verse")}}).ok);
		SessionArrangementRecorder::Event ignored;
		while (recorder().pop(ignored)) {}
		recorder().setArmed(true);
	}

	void cleanup() { recorder().setArmed(false); }

	//! CLUSTER new-p15-29: a recorded launch NAMES the pattern it played, and a later pattern edit
	//! can take that column away - the taped pair still names it. copyPatternNotes copies nothing
	//! out of such a column, so the pass used to land an EMPTY clip while reporting
	//! midi_pattern_copied. It must refuse before the ring is consumed instead, and land the same
	//! performance once the column is back.
	void aRecordedLaunchWhosePatternWasRemovedIsRefusedWithoutConsuming()
	{
		// Two patterns: a second pattern track makes column 1 exist, and the cell names it.
		Track* second = Track::create(Track::Type::Pattern, m_song);
		QVERIFY(second != nullptr);
		auto* sourceTrack = dynamic_cast<InstrumentTrack*>(
			Track::create(Track::Type::Instrument, Engine::patternStore()));
		QVERIFY(sourceTrack != nullptr);
		Engine::patternStore()->createClipsForPattern(0);
		Engine::patternStore()->createClipsForPattern(1);
		auto* source = dynamic_cast<MidiClip*>(sourceTrack->getClip(1));
		QVERIFY(source != nullptr);
		source->addNote(Note(TimePos(24), TimePos(0), 74, 100), false);
		QVERIFY(run(QStringLiteral("session.set_slot"),
			{{QStringLiteral("track"), 0}, {QStringLiteral("scene"), 0},
				{QStringLiteral("type"), QStringLiteral("midi")}, {QStringLiteral("pattern"), 1}}).ok);

		// Perform the cell: the launch is taped with the pattern it PLAYED (1).
		SessionScheduler& scheduler = m_song->sessionScheduler();
		publishSessionSlotContent(scheduler, m_song->sessionModel());
		QVERIFY(scheduler.requestLaunch(0, 0, LaunchMode::Trigger, LaunchQuantisation::None));
		SessionClockContext ctx;
		ctx.ticksPerBar = 192;
		ctx.framesPerTick = 1.0f;
		ctx.transportRunning = true;
		scheduler.processAudio(ctx, 16);
		ctx.positionTicks = 96;
		QVERIFY(scheduler.requestStop(0, 0, LaunchMode::Trigger, LaunchQuantisation::None));
		scheduler.processAudio(ctx, 16);
		const size_t before = pending();
		QCOMPARE(before, size_t{2});

		// The pattern edit: the column the launch named is gone, the taped pair still names it.
		delete second;
		QCOMPARE(Engine::patternStore()->numOfPatterns(), 1);

		const ControlResult refused = run(QStringLiteral("session.arrangement_record_land"));
		QVERIFY2(!refused.ok, "an empty clip was landed from a pattern the store does not hold");
		QCOMPARE(refused.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY2(refused.errorMessage.contains(QStringLiteral("pattern 1")), qPrintable(refused.errorMessage));
		QVERIFY2(refused.errorMessage.contains(QStringLiteral("nothing was consumed")),
			qPrintable(refused.errorMessage));
		QCOMPARE(pending(), before);                      // the whole performance is still there
		QCOMPARE(m_first->getClips().size(), size_t{0});  // and no empty clip was made

		// Put the column back and the SAME performance lands - with the notes it now holds.
		Track* restored = Track::create(Track::Type::Pattern, m_song);
		QVERIFY(restored != nullptr);
		Engine::patternStore()->createClipsForPattern(1);
		auto* column = dynamic_cast<MidiClip*>(sourceTrack->getClip(1));
		QVERIFY(column != nullptr);
		column->addNote(Note(TimePos(48), TimePos(24), 67, 101), false);
		const ControlResult landed = run(QStringLiteral("session.arrangement_record_land"));
		QVERIFY2(landed.ok, qPrintable(landed.errorMessage));
		QCOMPARE(landed.result.value(QStringLiteral("clips")).toInt(), 1);
		QCOMPARE(m_first->getClips().size(), size_t{1});
		auto* copied = dynamic_cast<MidiClip*>(m_first->getClips().front());
		QVERIFY(copied != nullptr);
		QCOMPARE(copied->notes().size(), size_t{1});
		QCOMPARE(copied->notes().front()->key(), 67);
	}

	//! CLUSTER new-p15-29, the restored-project half: only session.set_slot checks that a pattern
	//! exists. A saved session cell is restored through ClipSlot::setPatternReference, which does
	//! not (SessionModel stays permissive on load), so a cell can name a column the store does not
	//! hold. Landing it copies nothing; the pass must refuse rather than land an empty clip.
	void aCellNamingAPatternTheStoreLacksIsRefusedWithoutConsuming()
	{
		m_song->sessionModel().slot(0, 0).setPatternReference(9);
		QVERIFY(recorder().recordStart(0, 0, 96));
		QVERIFY(recorder().recordStop(0, 0, 288));
		const size_t before = pending();
		QCOMPARE(before, size_t{2});

		const ControlResult refused = run(QStringLiteral("session.arrangement_record_land"));
		QVERIFY2(!refused.ok, "an empty clip was landed from a pattern the store does not hold");
		QCOMPARE(refused.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY2(refused.errorMessage.contains(QStringLiteral("pattern 9")), qPrintable(refused.errorMessage));
		QCOMPARE(pending(), before);
		QCOMPARE(m_first->getClips().size(), size_t{0});
		// The project's own cell is left exactly as it was: refused, not rewritten.
		QCOMPARE(m_song->sessionModel().slot(0, 0).patternId(), 9);
	}
};

QTEST_MAIN(ControlSessionRecordLandPatternTest)
#include "ControlSessionRecordLandPatternTest.moc"
