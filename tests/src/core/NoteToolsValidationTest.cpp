/*
 * NoteToolsValidationTest.cpp - degenerate input the note tools must refuse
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
/*! Regressions for note-tool input the happy-path cases in NoteToolsTest do not
 *  reach, each a refusal the handler must give BEFORE it touches the clip:
 *  - Luna cluster new-p15-17: note.arpeggiate must not delete a chord whose
 *    members all have zero or negative length (there is no run to play over it);
 *  - Luna cluster new-p17-15: note.flam must refuse a NaN 'velocity' ratio (NaN
 *    compares false against BOTH bounds of 0.05..1.0 and used to slip through
 *    into std::lround).
 *  They live here rather than in NoteToolsTest.cpp because the file-length gate
 *  (tests/file-length-gate.sh) holds that file at its 489-line base. */

#include <QtTest>

#include <limits>

#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "Note.h"
#include "ProjectJournal.h"
#include "Song.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The furthest tick any note in @a clip reaches (its position plus its length),
//! summed in 64 bits as the note-limit checks elsewhere do.
qint64 largestNoteEnd(const MidiClip* clip)
{
	qint64 end = 0;
	for (const Note* note : clip->notes())
	{
		const qint64 noteEnd = static_cast<qint64>(note->pos().getTicks())
			+ static_cast<qint64>(note->length().getTicks());
		if (noteEnd > end) { end = noteEnd; }
	}
	return end;
}

//! The largest grid note.generate's schema takes (steps 128, step 3072 ticks), with
//! every step a pulse so that the FIRST and the LAST step each get a note.
QJsonObject largestGenerateArgs()
{
	return {{QStringLiteral("steps"), 128}, {QStringLiteral("step"), 3072},
		{QStringLiteral("pulses"), 128}, {QStringLiteral("key"), 60}};
}

//! The largestGenerateArgs() grid aimed at @a clip, with 'kind' when it is not empty.
QJsonObject largestGenerateRequest(const MidiClip* clip, const QString& kind = QString())
{
	QJsonObject args{{QStringLiteral("clip"), control::clipIdOf(clip)}};
	const QJsonObject grid = largestGenerateArgs();
	for (auto it = grid.constBegin(); it != grid.constEnd(); ++it) { args.insert(it.key(), it.value()); }
	if (!kind.isEmpty()) { args.insert(QStringLiteral("kind"), kind); }
	return args;
}

} // namespace

class NoteToolsValidationTest : public QObject
{
	Q_OBJECT

private:
	InstrumentTrack* m_track = nullptr;

	MidiClip* clipWith(std::initializer_list<std::pair<int, int>> keysAt, int length = 24)
	{
		auto* clip = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(0)));
		for (const auto& [key, at] : keysAt) { clip->addNote(Note(TimePos(length), TimePos(at), key), false); }
		return clip;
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

	//! Luna cluster new-p15-17: exceedsArpeggioOutputLimit() started each chord's
	//! length at zero, so a chord whose members all have zero or negative length
	//! counted as ZERO output notes and passed the limit check; arpeggiate() then
	//! removed every member while its generation loop (`at < length`) never ran -
	//! the chord was deleted and nothing replaced it. A chord with no positive
	//! length to play over is refused typed, before the clip is touched.
	void arpeggiatingAChordWithNoPositiveLengthIsRefusedAndKeepsIt()
	{
		// Zero length (Note::setLength is the public writer; the saved-project
		// loader clamps to >= 1, so this state arrives through the API, not a file).
		MidiClip* clip = clipWith({{60, 0}, {64, 0}}, 0);  // a chord of zero-length notes
		QCOMPARE(clip->notes().size(), std::size_t{2});
		QJsonObject args = self(clip);
		args.insert(QStringLiteral("rate"), 12);
		const ControlResult refused = run(QStringLiteral("note.arpeggiate"), args);
		QCOMPARE(clip->notes().size(), std::size_t{2});  // the chord was NOT deleted
		QCOMPARE(refused.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY2(refused.errorMessage.contains(QStringLiteral("length")),
			"the refusal must say the chord has no length to play over");

		// Negative lengths are the same non-span: the longest member is still <= 0.
		MidiClip* negative = clipWith({{60, 0}, {64, 0}}, -24);
		QJsonObject negativeArgs = self(negative);
		negativeArgs.insert(QStringLiteral("rate"), 12);
		QCOMPARE(run(QStringLiteral("note.arpeggiate"), negativeArgs).errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(negative->notes().size(), std::size_t{2});  // no note removed or added

		// A nonpositive chord beside a playable one: nothing runs at all.
		MidiClip* twoChords = clipWith({{60, 0}, {64, 0}}, 48);
		twoChords->notes()[1]->setPos(TimePos(24));
		twoChords->notes()[1]->setLength(TimePos(0));
		QJsonObject twoArgs = self(twoChords);
		twoArgs.insert(QStringLiteral("rate"), 12);
		QCOMPARE(run(QStringLiteral("note.arpeggiate"), twoArgs).errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(twoChords->notes().size(), std::size_t{2});  // the playable chord is untouched too

		// No collateral: a chord whose longest member is positive still becomes a run,
		// even when another member of the same chord is zero-length.
		MidiClip* mixed = clipWith({{60, 0}, {64, 0}}, 48);
		mixed->notes()[1]->setLength(TimePos(0));
		QJsonObject mixedArgs = self(mixed);
		mixedArgs.insert(QStringLiteral("rate"), 12);
		QVERIFY2(run(QStringLiteral("note.arpeggiate"), mixedArgs).ok,
			"a chord with a positive-length member must still arpeggiate");
		QCOMPARE(mixed->notes().size(), std::size_t{4});  // 48 ticks at 12 a step
	}

	//! Luna cluster new-p17-15: flam()'s range check compared the ratio with `<`
	//! and `>`, and BOTH comparisons are false for NaN - so a NaN velocity passed
	//! and the grace notes were written at std::lround(volume * NaN), an
	//! implementation-dependent value, while the command reported success.
	//! Non-finite ratios are refused typed, the way note.randomize refuses
	//! non-finite jitter (ControlCommandsNoteRandom.cpp:212).
	void aFlamVelocityRatioThatIsNotFiniteIsRefused()
	{
		MidiClip* clip = clipWith({{60, 24}});
		QJsonObject args = self(clip);
		args.insert(QStringLiteral("velocity"), std::numeric_limits<double>::quiet_NaN());
		const ControlResult refused = run(QStringLiteral("note.flam"), args);
		QVERIFY2(!refused.ok, "NaN velocity was accepted as a successful flam");
		QCOMPARE(refused.errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(clip->notes().size(), std::size_t{1});  // no grace note at a garbage velocity
	}

	//! A flam grace note is the source note at a fraction of its volume, and the
	//! ratio's floor is 0.05. A sounding source (volume 1) times 0.05 used to round
	//! to 0 - a silent grace note - while the command still answered ok. Driven
	//! through the same invoke path as the GUI Flam menu, with no timing.
	void aFlamGraceNoteAtTheMinimumRatioStaysAudible()
	{
		// The note whose start is at `tick`, or nullptr. Looked up by position so that a
		// missing or misplaced grace note fails the test instead of passing vacuously.
		const auto noteAt = [](MidiClip* c, int tick) -> const Note*
		{
			for (const Note* note : c->notes()) { if (note->pos().getTicks() == tick) { return note; } }
			return nullptr;
		};

		MidiClip* clip = clipWith({{60, 24}});
		clip->notes()[0]->setVolume(volume_t{1});
		QJsonObject args = self(clip);
		args.insert(QStringLiteral("velocity"), 0.05);
		QVERIFY2(run(QStringLiteral("note.flam"), args).ok, "note.flam must accept the 0.05 floor");
		QCOMPARE(clip->notes().size(), std::size_t{2});
		const Note* grace = noteAt(clip, 21);
		QVERIFY2(grace != nullptr, "the grace note must sit at tick 21");
		QCOMPARE(grace->length().getTicks(), tick_t{3});
		QVERIFY2(grace->getVolume() >= 1, "a flam grace note must sound, but it rounded to 0");

		// Negative control: a silent source keeps a silent grace note.
		MidiClip* silent = clipWith({{60, 24}});
		silent->notes()[0]->setVolume(volume_t{0});
		QJsonObject silentArgs = self(silent);
		silentArgs.insert(QStringLiteral("velocity"), 0.05);
		QVERIFY(run(QStringLiteral("note.flam"), silentArgs).ok);
		QCOMPARE(silent->notes().size(), std::size_t{2});
		const Note* silentGrace = noteAt(silent, 21);
		QVERIFY2(silentGrace != nullptr, "the silent-source grace note must sit at tick 21");
		QCOMPARE(silentGrace->getVolume(), volume_t{0});

		// Normal path unchanged: volume 100 at the default ratio 0.6 gives 60.
		MidiClip* normal = clipWith({{60, 24}});
		normal->notes()[0]->setVolume(volume_t{100});
		QVERIFY(run(QStringLiteral("note.flam"), self(normal)).ok);
		QCOMPARE(normal->notes().size(), std::size_t{2});
		const Note* normalGrace = noteAt(normal, 21);
		QVERIFY2(normalGrace != nullptr, "the normal-path grace note must sit at tick 21");
		QCOMPARE(normalGrace->getVolume(), volume_t{60});

		// One undo step removes the grace note and restores the single source at volume 1.
		MidiClip* undone = clipWith({{60, 24}});
		undone->notes()[0]->setVolume(volume_t{1});
		QJsonObject undoneArgs = self(undone);
		undoneArgs.insert(QStringLiteral("velocity"), 0.05);
		QVERIFY(run(QStringLiteral("note.flam"), undoneArgs).ok);
		QCOMPARE(undone->notes().size(), std::size_t{2});
		const Note* undoneGrace = noteAt(undone, 21);
		QVERIFY2(undoneGrace != nullptr, "the grace note must exist before the undo");
		QVERIFY2(undoneGrace->getVolume() >= 1, "the grace note must sound before the undo");
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(undone->notes().size(), std::size_t{1});
		QCOMPARE(undone->notes()[0]->getVolume(), volume_t{1});
	}

	//! note.glue is the note editor's Glue in one step; notes that do not meet are left alone.
	void gluesNotesThatMeetOnOneKey()
	{
		MidiClip* clip = clipWith({{60, 0}, {60, 12}, {60, 20}, {60, 40}, {64, 0}}, 12);
		ProjectJournal* journal = Engine::projectJournal();
		const int depthBefore = journal->undoDepth();
		const ControlResult glued = run(QStringLiteral("note.glue"), self(clip));
		QVERIFY2(glued.ok, qPrintable(glued.errorMessage));
		QCOMPARE(glued.result.value(QStringLiteral("removed")).toArray().size(), 2);  // 12 touches, 20 overlaps; 40 does not meet
		QCOMPARE(glued.result.value(QStringLiteral("notes")).toArray().size(), 1);
		QCOMPARE(clip->notes().size(), std::size_t{3});
		const auto length = [clip](int key, tick_t pos) {
			for (const Note* note : clip->notes())
			{
				if (note->key() == key && note->pos().getTicks() == pos) { return note->length().getTicks(); }
			}
			return tick_t{-1};
		};
		QCOMPARE(length(60, 0), tick_t{32});
		QCOMPARE(length(60, 40), tick_t{12});
		QCOMPARE(length(64, 0), tick_t{12});
		QCOMPARE(journal->undoDepth(), depthBefore + 1);

		QCOMPARE(run(QStringLiteral("note.glue"), self(clip)).result.value(QStringLiteral("removed")).toArray().size(), 0);
		QCOMPARE(journal->undoDepth(), depthBefore + 1);  // nothing met, so no step
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(clip->notes().size(), std::size_t{5});
	}

	//! Luna cluster new-p8-25 reports that note.generate writes past MaxSongLength
	//! ("steps: 128, step: 3072 ends at 393216, past the song limit in builds where
	//! that limit is lower"). It cannot: generate() writes absolute ticks from the
	//! clip's start only - every note sits at i * step for i < steps, and each is
	//! `step` ticks long (src/core/ControlCommandsNoteTools.cpp:453-463) - while both
	//! numbers are bounded by the command's own schema, steps 1..128 and step 1..3072
	//! (src/core/ControlCommandsNoteTools.cpp:506,508), and the song limit is the
	//! compile-time constant 9999 * 192 = 1919808 (include/Song.h:81,
	//! include/TimePos.h:39). The largest legal request therefore ends at
	//! 128 * 3072 = 393216 ticks, 1526592 ticks inside the song. This test pins that
	//! bound: widening either schema number without a limit check fails it.
	void theLargestGenerateRequestEndsInsideTheSongLimit()
	{
		QCOMPARE(static_cast<qint64>(MaxSongLength), qint64{9999} * 192);
		MidiClip* euclid = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(0)));
		const ControlResult made = run(QStringLiteral("note.generate"), largestGenerateRequest(euclid));
		QVERIFY2(made.ok, qPrintable(made.errorMessage));
		QCOMPARE(euclid->notes().size(), std::size_t{128});  // every step carries a pulse
		QCOMPARE(largestNoteEnd(euclid), qint64{128} * 3072);
		QVERIFY2(largestNoteEnd(euclid) <= static_cast<qint64>(MaxSongLength),
			"the largest legal note.generate must end inside the song limit");
		qInfo("note.generate's largest grid ends at %s ticks; the song limit is %s ticks",
			qPrintable(QString::number(largestNoteEnd(euclid))), qPrintable(QString::number(MaxSongLength)));
	}

	//! The other branch of the same grid: 'kind' random draws one of the same `steps`
	//! positions, so with every step a pulse it reaches the same last tick whatever
	//! the seed - and stays inside the song for the same reason.
	void theLargestRandomGenerateRequestEndsInsideTheSongLimit()
	{
		MidiClip* clip = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(0)));
		const ControlResult made = run(QStringLiteral("note.generate"),
			largestGenerateRequest(clip, QStringLiteral("random")));
		QVERIFY2(made.ok, qPrintable(made.errorMessage));
		QCOMPARE(clip->notes().size(), std::size_t{128});
		QCOMPARE(largestNoteEnd(clip), qint64{128} * 3072);
		QVERIFY(largestNoteEnd(clip) <= static_cast<qint64>(MaxSongLength));
	}

	//! One step past either grid number is refused by the schema before generate()
	//! runs, so 128 * 3072 really is the furthest note the command can place.
	void aGenerateGridBeyondTheSchemaIsRefused()
	{
		MidiClip* clip = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(0)));
		QJsonObject args = largestGenerateRequest(clip);
		args.insert(QStringLiteral("steps"), 129);
		QCOMPARE(run(QStringLiteral("note.generate"), args).errorKind, ControlErrorKind::InvalidArgs);
		args.insert(QStringLiteral("steps"), 128);
		args.insert(QStringLiteral("step"), 3073);
		QCOMPARE(run(QStringLiteral("note.generate"), args).errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(clip->notes().size(), std::size_t{0});  // neither request touched the clip
	}

	//! Luna cluster new-p9-53-port: rotate() formed the span (length - offset), the
	//! wrapped position ((relative + amount) % span + span) % span and the split
	//! point (offset + span - rotated) entirely in tick_t (int32). A clip's length
	//! and start offset are unbounded tick_t values: Clip::changeLength and
	//! Clip::setStartTimeOffset validate nothing (src/core/Clip.cpp:318-325,
	//! :404-407) and MidiClip::loadSettings reads `len`/`off` with toInt()
	//! (src/tracks/MidiClip.cpp:564,576), so a span (length - offset) or a
	//! relative position (pos - offset) can exceed tick_t's range even though the
	//! rotated result is an ordinary tick. The notes below stay loadable -
	//! pos in [0, MaxSongLength-1], pos + len <= MaxSongLength, the clamp
	//! Note::loadSettings enforces (src/core/Note.cpp:677-681) - so the journal
	//! round-trip is faithful, and every amount is inside the command's schema
	//! (+-192*256). Each case pins the mathematical result inside
	//! [offset, offset + span), with the note's duration preserved.
	void rotatingInsideAHugeSpanStaysInRange()
	{
		const tick_t big = std::numeric_limits<tick_t>::max();
		const tick_t tiny = std::numeric_limits<tick_t>::min();
		struct Case { tick_t offset; tick_t length; tick_t pos; tick_t dur; int amount; tick_t expectPos; };
		// span = INT_MAX: the `+ span` of the double-modulo overflows tick_t whenever
		// the remainder is positive (31000 + INT_MAX wraps), so the old code parked
		// the note at 29998 instead of 31000.
		// span = INT_MAX + 1000000: length - offset itself overflows tick_t and the
		// old std::max(1, ...) collapsed the span to 1, silently rotating nothing.
		// offset = INT_MIN: relative (pos - offset) overflows tick_t outright.
		// The last two are the no-collateral controls: `- span` never overflows when
		// the remainder is negative and the span fits, and a small span is unchanged.
		const Case cases[] = {
			{0, big, 1000, 50, 30000, tick_t{31000}},
			{-1000000, big, 1000, 50, -49000, tick_t{-48000}},
			{tiny, big, 1000, 50, -49000, tick_t{-48000}},
			{0, big, 1000, 50, -30000, big - 29000},  // - remainder: even the old code got this right
			{20, 100, 70, 10, 20, tick_t{90}},
		};
		for (const Case& c : cases)
		{
			auto* clip = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(0)));
			QVERIFY(clip != nullptr);
			clip->setAutoResize(false);
			clip->changeLength(TimePos(c.length));
			clip->setStartTimeOffset(TimePos(c.offset));
			clip->addNote(Note(TimePos(c.dur), TimePos(c.pos), 60), false);
			QJsonObject args = self(clip);
			args.insert(QStringLiteral("amount"), c.amount);
			const ControlResult rotated = run(QStringLiteral("note.rotate"), args);
			QVERIFY2(rotated.ok, qPrintable(rotated.errorMessage));
			QCOMPARE(clip->notes().size(), std::size_t{1});
			QCOMPARE(clip->notes()[0]->pos().getTicks(), c.expectPos);
			QCOMPARE(clip->notes()[0]->length().getTicks(), c.dur);
			const qint64 lo = c.offset;
			const qint64 span = static_cast<qint64>(c.length) - c.offset;
			QVERIFY2(static_cast<qint64>(clip->notes()[0]->pos().getTicks()) >= lo
					&& static_cast<qint64>(clip->notes()[0]->pos().getTicks()) < lo + span,
				"every rotated note must stay inside [offset, offset + span)");
			// Leave the song as the other tests found it: this clip no longer reaches the end.
			clip->changeLength(TimePos(TimePos::ticksPerBar()));
		}
	}

	//! The huge-span rotation above is one undoable step like any other - and with a
	//! loadable note (pos + amount inside MaxSongLength) the journal restores it
	//! exactly.
	void undoingAHugeSpanRotationRestoresTheNote()
	{
		const tick_t big = std::numeric_limits<tick_t>::max();
		auto* clip = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		clip->setAutoResize(false);
		clip->changeLength(TimePos(big));
		clip->addNote(Note(TimePos(50), TimePos(1000), 60), false);
		QJsonObject args = self(clip);
		args.insert(QStringLiteral("amount"), 30000);
		QVERIFY(run(QStringLiteral("note.rotate"), args).ok);
		QCOMPARE(clip->notes().size(), std::size_t{1});
		QCOMPARE(clip->notes()[0]->pos().getTicks(), tick_t{31000});
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(clip->notes().size(), std::size_t{1});
		QCOMPARE(clip->notes()[0]->pos().getTicks(), tick_t{1000});
		QCOMPARE(clip->notes()[0]->length().getTicks(), tick_t{50});
		clip->changeLength(TimePos(TimePos::ticksPerBar()));
	}
};

QTEST_MAIN(NoteToolsValidationTest)
#include "NoteToolsValidationTest.moc"
