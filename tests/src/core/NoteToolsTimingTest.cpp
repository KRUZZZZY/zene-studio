/*
 * NoteToolsTimingTest.cpp - a note a tool GENERATES keeps no original timing of the note it came from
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
 * License along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 */
/*! Cluster new-p12-28: note.repeat, note.flam and note.arpeggiate build their notes from an existing
 *  note's whole state, so each generated note carried the SOURCE's pre-quantise timing
 *  (Note::m_unquantisedPos / m_unquantisedLength, what note.restore_timing puts back and what "qpos"
 *  / "qlen" save) - and note.restore_timing then moved the copy back to where its source sat before
 *  that source's first quantise. A generated note has no timing of its own to put back: note.ratchet's
 *  copies forget it (src/core/ControlCommandsNoteShape.cpp:165) and so does a note.slice's right half
 *  (src/core/ControlCommandsNoteClipboard.cpp:153). These three cases pin that contract for the tools
 *  that were missing it. They live here rather than in NoteToolsTest.cpp because that file is at its
 *  file-length ratchet (tests/file-length-baseline.tsv, gate 7) and may not grow. */

#include <QtTest>

#include <algorithm>
#include <vector>

#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "Note.h"
#include "Song.h"
#include "Track.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

} // namespace

class NoteToolsTimingTest : public QObject
{
	Q_OBJECT

private:
	InstrumentTrack* m_track = nullptr;

	//! An empty clip on the fixture track (its notes are added by the test).
	MidiClip* emptyClip() { return dynamic_cast<MidiClip*>(m_track->createClip(TimePos(0))); }

	//! A note at @a at ticks that keeps the timing it had before a quantise: tick 0.
	Note* quantisedNote(MidiClip* clip, int key, int at, int length = 24)
	{
		Note* note = clip->addNote(Note(TimePos(length), TimePos(0), key), false);
		note->rememberTiming();  // the pre-quantise timing: position 0
		note->setPos(TimePos(at));  // ...and the quantise moved it here
		return note;
	}

	QJsonObject self(const MidiClip* clip) const { return {{QStringLiteral("clip"), control::clipIdOf(clip)}}; }

private slots:
	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
		m_track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void aRepeatCopyKeepsNoTimingOfItsSource()
	{
		MidiClip* clip = emptyClip();
		Note* source = quantisedNote(clip, 60, 48);
		QJsonObject args = self(clip);
		args.insert(QStringLiteral("count"), 2);
		args.insert(QStringLiteral("interval"), 48);
		QVERIFY2(run(QStringLiteral("note.repeat"), args).ok, "note.repeat refused");
		QCOMPARE(clip->notes().size(), std::size_t{3});
		std::vector<Note*> copies;
		for (Note* note : clip->notes()) { if (note != source) { copies.push_back(note); } }
		QCOMPARE(copies.size(), std::size_t{2});
		for (const Note* copy : copies)
		{
			QVERIFY2(!copy->hasUnquantisedTiming(), "a repeat copy kept its source's pre-quantise timing");
		}
		QVERIFY2(run(QStringLiteral("note.restore_timing"), self(clip)).ok, "note.restore_timing refused");
		QCOMPARE(source->pos().getTicks(), tick_t{0});  // the source keeps its own
		QCOMPARE(copies[0]->pos().getTicks(), tick_t{96});  // the copies do not follow it back
		QCOMPARE(copies[1]->pos().getTicks(), tick_t{144});
	}

	void aFlamGraceNoteKeepsNoTimingOfItsSource()
	{
		MidiClip* clip = emptyClip();
		Note* source = quantisedNote(clip, 60, 48);
		QVERIFY2(run(QStringLiteral("note.flam"), self(clip)).ok, "note.flam refused");
		QCOMPARE(clip->notes().size(), std::size_t{2});
		Note* grace = clip->notes().front();  // 3 ticks before the source, the default offset
		QCOMPARE(grace->pos().getTicks(), tick_t{45});
		QVERIFY(grace != source);
		QVERIFY2(!grace->hasUnquantisedTiming(), "the grace note kept its source's pre-quantise timing");
		QVERIFY2(run(QStringLiteral("note.restore_timing"), self(clip)).ok, "note.restore_timing refused");
		QCOMPARE(grace->pos().getTicks(), tick_t{45});  // the grace note stays where the flam put it
		QCOMPARE(source->pos().getTicks(), tick_t{0});
	}

	//! Cluster new-p22-43-port: 'updown' over exactly three notes must keep the middle
	//! voice. The updown order is [60, 64, 67, 64] (no repeated endpoints), so eight
	//! 12-tick steps sound 60, 64, 67, 64, 60, 64, 67, 64 - the middle voice is present.
	//! Lives here because NoteToolsTest.cpp is at its file-length ratchet (above).
	void updownArpeggiateOfThreeNotesKeepsTheMiddleVoice()
	{
		MidiClip* clip = emptyClip();
		for (const int key : {60, 64, 67}) { clip->addNote(Note(TimePos(96), TimePos(0), key), false); }
		QJsonObject args = self(clip);
		args.insert(QStringLiteral("rate"), 12);
		args.insert(QStringLiteral("pattern"), QStringLiteral("updown"));
		QVERIFY2(run(QStringLiteral("note.arpeggiate"), args).ok, "note.arpeggiate updown refused");
		QCOMPARE(clip->notes().size(), std::size_t{8});  // 96 ticks at 12 a step
		const QList<int> want{60, 64, 67, 64, 60, 64, 67, 64};
		for (qsizetype i = 0; i < want.size(); ++i)
		{
			QCOMPARE(clip->notes()[i]->key(), want[i]);
			QCOMPARE(clip->notes()[i]->pos().getTicks(), tick_t{static_cast<int>(i * 12)});
		}
		// One undo step puts the three-note chord back.
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(clip->notes().size(), std::size_t{3});
		QList<int> keys;
		for (const Note* note : clip->notes()) { keys << note->key(); }
		std::sort(keys.begin(), keys.end());
		QCOMPARE(keys, (QList<int>{60, 64, 67}));
	}

	void anArpeggioStepKeepsNoTimingOfItsChord()
	{
		MidiClip* clip = emptyClip();
		quantisedNote(clip, 60, 24, 48);
		quantisedNote(clip, 64, 24, 48);
		QJsonObject args = self(clip);
		args.insert(QStringLiteral("rate"), 12);
		QVERIFY2(run(QStringLiteral("note.arpeggiate"), args).ok, "note.arpeggiate refused");
		QCOMPARE(clip->notes().size(), std::size_t{4});
		for (const Note* step : clip->notes())
		{
			QVERIFY2(!step->hasUnquantisedTiming(), "an arpeggio step kept its chord member's pre-quantise timing");
		}
		const ControlResult restored = run(QStringLiteral("note.restore_timing"), self(clip));
		QVERIFY2(restored.ok, qPrintable(restored.errorMessage));
		QCOMPARE(restored.result.value(QStringLiteral("restored")).toInt(), 0);  // nothing of its own to put back
	}
};

QTEST_MAIN(NoteToolsTimingTest)
#include "NoteToolsTimingTest.moc"
