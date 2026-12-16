/*
 * ChordProgressionTest.cpp - the catalogue, the chords a walk builds, and the
 *                            SEEDED generator's repeatability pair.
 *
 * THE TWO CLAIMS THIS FILE EXISTS FOR:
 *
 *   1. the chords of a progression are built from the SCALE's own tones and
 *      named by the vocabulary this product already has - "I-V-vi-IV" in C
 *      major is Major / Major / minor / Major, and that is asserted by name;
 *   2. the generator is SEEDED and REPEATABLE, so the repeatability pair
 *      holds: the same request with the same seed produces an IDENTICAL note
 *      list, and a different seed usually produces a DIFFERENT one - "usually"
 *      because the draws' space is finite and seeds therefore collide
 *      (degenerateDrawsCollideButStillRepeat measures a collision) - while
 *      `variation` 0 draws nothing at all and the seed decides nothing.
 *      seedUniquenessIsNotPromised reads the promise back out of the header,
 *      the command description and the two documents that state it.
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
 * You should have received a copy of the GNU General Public License along
 * with this program (see COPYING); if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include <QtTest>

#include <QFile>
#include <QString>
#include <QStringList>
#include <QVector>

#include <algorithm>
#include <limits>

#include "ChordProgression.h"

#ifndef ZENE_SOURCE_DIR
#error "ZENE_SOURCE_DIR must name the source root: the seed contract lives in the tree's own text"
#endif

using namespace lmms;
using namespace ChordProgression;

namespace
{

QString nameOf(const QString& progression, const QString& scale, int root, int octave = 4)
{
	Request request;
	request.progression = progression;
	request.scale = scale;
	request.root = root;
	request.octave = octave;
	// ONE PASS of the walk: `steps` defaults to 4 in the struct, which would
	// repeat a three-chord progression's first chord.
	if (const Entry* entry = find(progression))
	{
		request.steps = static_cast<int>(entry->degrees.size());
	}
	std::vector<ChordStep> chords;
	QString error;
	if (!chordsFor(request, &chords, &error)) { return QStringLiteral("<%1>").arg(error); }
	QStringList names;
	for (const ChordStep& step : chords) { names << step.name; }
	return names.join(QStringLiteral(","));
}

QString keysOf(const std::vector<NoteSpec>& notes)
{
	QStringList parts;
	for (const NoteSpec& note : notes)
	{
		parts << QStringLiteral("%1@%2:%3/v%4").arg(note.key).arg(note.pos)
			.arg(note.length).arg(note.velocity);
	}
	return parts.join(QStringLiteral(" "));
}

//! A short room at the last representable tick leaves exactly its first note.
void verifyOneNoteAt(const std::vector<NoteSpec>& notes, tick_t start, Pattern pattern)
{
	QVERIFY2(notes.size() == 1u,
		qPrintable(QStringLiteral("%1: %2").arg(patternName(pattern)).arg(keysOf(notes))));
	QCOMPARE(notes.front().pos, start);
	QCOMPARE(notes.front().length, 1);
}

//! A larger room at the last tick must still drop voices whose start would
//! pass the last tick rather than wrapping them to an earlier position.
void verifyNearMaxRoomDoesNotWrap(const std::vector<int>& keys, tick_t start, Pattern pattern)
{
	std::vector<NoteSpec> notes;
	layOutChord(keys, start, 1000, pattern, 100, &notes);
	QVERIFY2(!notes.empty(), qPrintable(patternName(pattern)));
	QCOMPARE(notes.front().pos, start);
	for (const NoteSpec& note : notes)
	{
		QVERIFY2(note.pos >= start && note.pos <= std::numeric_limits<tick_t>::max(),
			qPrintable(QStringLiteral("%1: %2").arg(patternName(pattern)).arg(keysOf(notes))));
		QVERIFY2(static_cast<qint64>(note.pos) + note.length
				<= static_cast<qint64>(std::numeric_limits<tick_t>::max()),
			qPrintable(QStringLiteral("%1: %2").arg(patternName(pattern)).arg(keysOf(notes))));
	}
}

/*! One place the seed's promise is stated as the CURRENT account, with the two
 *  sentences the seed-contract regression reads there: @a forbidden is the
 *  uniqueness promise that has to be gone (the draws' space is finite, so 32-bit
 *  seeds cannot inhabit it injectively), @a required the honest statement that
 *  took its place. */
struct SeedPromise
{
	const char* file;
	const char* forbidden;
	const char* required;
};

//! @a line with its comment marker taken off - `//`, `/*`, a leading `*` - so
//! prose a source wraps inside a comment still reads as one run of words.
QString uncommented(QString line)
{
	line = line.trimmed();
	while (line.startsWith(QLatin1String("//")) || line.startsWith(QLatin1String("/*")))
	{
		line = line.mid(2).trimmed();
	}
	while (line.startsWith(QLatin1Char('*')) && !line.startsWith(QLatin1String("*/")))
	{
		line = line.mid(1).trimmed();
	}
	return line;
}

/*! The file's text as one run of prose, so a sentence is found whether the file
 *  wraps it or not: a `//!` comment, a markdown bullet and a C++ string literal
 *  all wrap their sentences differently. */
QString proseOf(const QString& text)
{
	QStringList lines;
	for (const QString& line : text.split(QLatin1Char('\n'))) { lines << uncommented(line); }
	return lines.join(QLatin1Char(' ')).simplified();
}

//! The repository file @a relative as prose, or an empty string when it cannot
//! be read.
QString sourceProse(const char* relative)
{
	QFile file(QStringLiteral(ZENE_SOURCE_DIR) + QLatin1Char('/') + QLatin1String(relative));
	if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) { return QString(); }
	return proseOf(QString::fromUtf8(file.readAll()));
}

const SeedPromise kSeedPromises[] = {
	{ "include/ChordProgression.h", "gives a different take, because",
		"uniqueness is NOT guaranteed" },
	{ "src/core/ControlCommandsChordWrite.cpp", "a different seed gives a different one",
		"uniqueness is NOT guaranteed" },
	{ "docs/CHORD-TRACK.md", "with a different seed is a different take",
		"uniqueness is NOT guaranteed" },
	{ "docs/RELEASE-NOTES-v0.3.0-alpha.md", "different seed gives a different one",
		"uniqueness is NOT guaranteed" },
	// The generated capability page carries the command's own description, so it
	// repeats the promise until the description stops making it.
	{ "docs/CAPABILITIES-0.3.0.md", "a different seed gives a different one",
		"uniqueness is NOT guaranteed" },
};

} // namespace


class ChordProgressionTest : public QObject
{
	Q_OBJECT
private slots:

	//! The catalogue is data, so it is checked as data: names are unique and
	//! non-empty, and every degree is inside a seven-tone scale.
	void theCatalogueIsWellFormed()
	{
		QVERIFY(catalogue().size() >= 4);
		QStringList names;
		for (const Entry& entry : catalogue())
		{
			QVERIFY(!entry.name.isEmpty());
			QVERIFY2(!names.contains(entry.name), qPrintable(entry.name + " appears twice"));
			names << entry.name;
			QVERIFY2(!entry.degrees.empty(), qPrintable(entry.name + " walks no degree"));
			QVERIFY(static_cast<int>(entry.degrees.size()) <= MaxDegreeCount);
			for (const int degree : entry.degrees)
			{
				QVERIFY2(degree >= 0 && degree < 7, qPrintable(QStringLiteral("%1 walks degree %2")
					.arg(entry.name).arg(degree)));
			}
		}
		QCOMPARE(progressionNames(), names);
		QVERIFY(find(QStringLiteral("I-V-vi-IV")) != nullptr);
		QVERIFY(find(QStringLiteral("no-such-progression")) == nullptr);
	}

	/*! CLAIM 1: the chords are the SCALE's own, named by the pre-existing
	 *  vocabulary. I-V-vi-IV in C major is Major / Major / minor / Major, at
	 *  the roots C / G / A / F - the walk is the degrees and the quality is
	 *  derived, not tabulated. */
	void aWalkIsNamedFromTheScaleItWalks()
	{
		QCOMPARE(nameOf(QStringLiteral("I-V-vi-IV"), QStringLiteral("Major"), 0),
			QStringLiteral("Major,Major,minor,Major"));
		QCOMPARE(nameOf(QStringLiteral("ii-V-I"), QStringLiteral("Major"), 0),
			QStringLiteral("minor,Major,Major"));
		QCOMPARE(nameOf(QStringLiteral("I-IV-V-I"), QStringLiteral("Major"), 0),
			QStringLiteral("Major,Major,Major,Major"));
		// The SAME entry over another scale is that scale's walk: i-iv-v-i in
		// A minor is three minor triads and the tonic again.
		QCOMPARE(nameOf(QStringLiteral("i-iv-v-i"), QStringLiteral("Minor"), 9),
			QStringLiteral("minor,minor,minor,minor"));

		// And the roots and keys are the scale's own arithmetic.
		Request request;
		request.progression = QStringLiteral("I-V-vi-IV");
		request.scale = QStringLiteral("Major");
		request.root = 0;
		std::vector<ChordStep> chords;
		QString error;
		QVERIFY2(chordsFor(request, &chords, &error), qPrintable(error));
		QCOMPARE(static_cast<int>(chords.size()), 4);
		QCOMPARE(chords[0].degree, 0);
		QCOMPARE(chords[0].root, 0);
		QCOMPARE(chords[0].rootKey, 60);
		QCOMPARE(chords[1].degree, 4);
		QCOMPARE(chords[1].root, 7);
		QCOMPARE(chords[1].rootKey, 67);
		QCOMPARE(chords[2].degree, 5);
		QCOMPARE(chords[2].root, 9);
		QCOMPARE(chords[2].rootKey, 69);
		QCOMPARE(chords[3].degree, 3);
		QCOMPARE(chords[3].root, 5);
		QCOMPARE(chords[3].rootKey, 65);
		QCOMPARE(chords[0].keys.size(), 3u);
		QCOMPARE(chords[0].keys[0], 60);
		QCOMPARE(chords[0].keys[1], 64);
		QCOMPARE(chords[0].keys[2], 67);
	}

	//! The names a request must prove: a scale and a progression this engine
	//! does not have are refusals with the vocabulary's own counts in them.
	void theNamesAndBoundsAreRefused()
	{
		Request request;
		std::vector<ChordStep> chords;
		QString error;

		request.progression = QStringLiteral("nope");
		QVERIFY(!chordsFor(request, &chords, &error));
		QVERIFY(error.contains(QStringLiteral("no progression called")));

		request.progression = QStringLiteral("I-V-vi-IV");
		request.scale = QStringLiteral("nope");
		QVERIFY(!chordsFor(request, &chords, &error));
		QVERIFY(error.contains(QStringLiteral("not a scale")));

		request.scale = QStringLiteral("Major");
		request.steps = 0;
		QVERIFY(!chordsFor(request, &chords, &error));
		request.steps = MaxSteps + 1;
		QVERIFY(!chordsFor(request, &chords, &error));
		request.steps = 4;
		request.stepTicks = 0;
		QVERIFY(!chordsFor(request, &chords, &error));
		request.stepTicks = DefaultTicksPerBar;
		request.velocity = MaxVolume + 1;
		QVERIFY(!chordsFor(request, &chords, &error));
		request.velocity = DefaultVolume;
		request.variation = 2.0f;
		QVERIFY(!chordsFor(request, &chords, &error));
		request.variation = -1.0f;
		QVERIFY(!chordsFor(request, &chords, &error));
		// NaN is in NEITHER range, so the pair of comparisons alone lets it
		// through - and it would then reach std::lround().
		request.variation = std::numeric_limits<float>::quiet_NaN();
		QVERIFY2(!chordsFor(request, &chords, &error), "a NaN variation passed validation");
		QVERIFY(error.contains(QStringLiteral("variation")));
	}

	//! Every note a pattern emits stays inside the room it was given - the
	//! contract layOutChord's own header states. A step too short for the
	//! chord's tones therefore emits FEWER notes, never notes past the step:
	//! with stepTicks == 1 a triad arpeggiates as its single first tone.
	void aOneTickStepNeverPlacesANotePastIt()
	{
		const std::vector<int> keys{60, 64, 67};
		const Pattern patterns[] = { Pattern::ArpeggioUp, Pattern::ArpeggioDown,
			Pattern::Broken };
		for (const Pattern pattern : patterns)
		{
			std::vector<NoteSpec> notes;
			layOutChord(keys, 10, 1, pattern, 100, &notes);
			QVERIFY2(!notes.empty(), qPrintable(patternName(pattern)));
			for (const NoteSpec& note : notes)
			{
				QVERIFY2(note.pos >= 10 && note.pos < 11,
					qPrintable(QStringLiteral("%1: key %2 at %3 for %4")
						.arg(patternName(pattern)).arg(note.key).arg(note.pos).arg(note.length)));
				QVERIFY2(note.pos + note.length <= 11, qPrintable(patternName(pattern)));
			}
		}

		// The same rule through the walk, where the room is the STEP: four
		// one-tick steps must not all pile their tones onto tick 0.
		Request request;
		request.progression = QStringLiteral("ii-V-I");
		request.steps = 4;
		request.stepTicks = 1;
		request.pattern = Pattern::ArpeggioUp;
		std::vector<NoteSpec> notes;
		QString error;
		QVERIFY2(generateNotes(request, &notes, &error), qPrintable(error));
		for (const NoteSpec& note : notes)
		{
			QVERIFY2(note.pos + note.length <= 4, qPrintable(keysOf(notes)));
		}

		// The walk may end on INT32_MAX. Later arpeggio voices have no room
		// there, so their offsets must be discarded before adding them to start.
		request.steps = 1;
		request.stepTicks = 1;
		request.start = std::numeric_limits<tick_t>::max() - 1;
		notes.clear();
		QVERIFY2(generateNotes(request, &notes, &error), qPrintable(error));
		QCOMPARE(notes.size(), 1u);
		QCOMPARE(notes.front().pos, request.start);
		QCOMPARE(notes.front().length, 1);
	}

	//! The one-tick-at-the-last-tick rule for every pattern that steps
	//! through a chord's tones: later voices have no room, so they are
	//! dropped before their offset is added to a position at INT32_MAX-1.
	void aShortRoomAtTheLastTickDropsLaterVoices()
	{
		const std::vector<int> keys{60, 64, 67};
		const tick_t start = std::numeric_limits<tick_t>::max() - 1;
		const Pattern patterns[] = { Pattern::ArpeggioUp, Pattern::ArpeggioDown,
			Pattern::Broken };
		for (const Pattern pattern : patterns)
		{
			std::vector<NoteSpec> notes;
			layOutChord(keys, start, 1, pattern, 100, &notes);
			verifyOneNoteAt(notes, start, pattern);
			verifyNearMaxRoomDoesNotWrap(keys, start, pattern);
		}

		for (const Pattern pattern : patterns)
		{
			Request request;
			request.progression = QStringLiteral("ii-V-I");
			request.steps = 1;
			request.stepTicks = 1;
			request.start = start;
			request.pattern = pattern;
			std::vector<NoteSpec> notes;
			QString error;
			QVERIFY2(generateNotes(request, &notes, &error), qPrintable(error));
			verifyOneNoteAt(notes, start, pattern);
		}
	}

	//! The tick the walk starts at: a chord track holds no event before tick 0
	//! (ChordTrack::set refuses one), so a request that starts there could not
	//! be written as events at all - it is refused, the one rule both output
	//! paths can honour.
	void aNegativeStartIsRefused()
	{
		Request request;
		request.progression = QStringLiteral("I-V-vi-IV");
		request.steps = 4;
		request.stepTicks = 100;
		request.start = -100;
		std::vector<ChordStep> chords;
		QString error;
		QVERIFY2(!chordsFor(request, &chords, &error),
			"a walk starting before tick 0 was accepted");

		request.start = 0;
		QVERIFY2(chordsFor(request, &chords, &error), qPrintable(error));
	}

	/*! A tick is an int32 and the walk's last position is
	 *  `start + (steps - 1) * stepTicks`, so a walk that FITS is one whose
	 *  whole extent fits a tick. Both step_ticks and tick reach MaxSchemaInteger
	 *  at the control layer, so `start = 0, stepTicks = INT32_MAX, steps = 3`
	 *  is a request every bound accepts and only the extent refuses. */
	void aWalkThatDoesNotFitInATickIsRefused()
	{
		Request request;
		request.progression = QStringLiteral("I-V-vi-IV");
		request.steps = 3;
		request.stepTicks = std::numeric_limits<tick_t>::max();
		request.start = 0;
		std::vector<ChordStep> chords;
		QString error;
		QVERIFY2(!chordsFor(request, &chords, &error),
			"a walk whose steps overflow a tick was accepted");

		// Neither output path may emit the overflowing positions either.
		std::vector<NoteSpec> notes;
		QVERIFY(!generateNotes(request, &notes, &error));
		std::vector<ChordEvent> events;
		QVERIFY(!trackEventsFor(request, &events, &error));

		// The last chord's ROOM is part of the walk: a walk whose last chord
		// STARTS on the final tick still runs past it (each step's room ends at
		// the next nominal position, start + (index + 1) * stepTicks).
		request.stepTicks = 1024;
		request.start = std::numeric_limits<tick_t>::max() - 2048;
		QVERIFY2(!chordsFor(request, &chords, &error),
			"a walk whose last step runs past the final tick was accepted");

		// The walk that ends ON the last tick is still a walk.
		request.start = std::numeric_limits<tick_t>::max() - 3 * 1024;
		QVERIFY2(chordsFor(request, &chords, &error), qPrintable(error));
		QVERIFY2(generateNotes(request, &notes, &error), qPrintable(error));
		for (const NoteSpec& note : notes) { QVERIFY(note.pos >= 0); }
	}

	/*! CLAIM 2, first half: the SAME REQUEST AND SEED IS THE SAME TAKE, note
	 *  for note - positions, lengths, keys and velocities. */
	void theSameSeedIsTheSameTake()
	{
		Request request;
		request.progression = QStringLiteral("I-V-vi-IV");
		request.scale = QStringLiteral("Major");
		request.root = 0;
		request.steps = 4;
		request.stepTicks = 192;
		request.seed = 7;
		request.variation = 0.5f;

		std::vector<NoteSpec> first;
		std::vector<NoteSpec> second;
		QString error;
		QVERIFY2(generateNotes(request, &first, &error), qPrintable(error));
		QVERIFY2(generateNotes(request, &second, &error), qPrintable(error));
		QCOMPARE(static_cast<int>(first.size()), 12);
		QCOMPARE(keysOf(first), keysOf(second));

		// ... and it is a WHOLE VALUE, so the equality above is not two empty
		// vectors agreeing.
		QVERIFY(!keysOf(first).isEmpty());
	}

	/*! CLAIM 2, second half: THESE TWO SEEDS produce different takes, because
	 *  every drawn choice has more than one outcome at `variation` 0.5 (a
	 *  voicing, a position and a velocity per chord). Not a promise about every
	 *  pair: the draws' space is finite and `degenerateDrawsCollideButStillRepeat`
	 *  measures a pair that shares a take. */
	void aDifferentSeedIsADifferentTake()
	{
		Request request;
		request.progression = QStringLiteral("I-V-vi-IV");
		request.scale = QStringLiteral("Major");
		request.root = 0;
		request.steps = 4;
		request.stepTicks = 192;
		request.variation = 0.5f;

		request.seed = 7;
		std::vector<NoteSpec> first;
		QString error;
		QVERIFY2(generateNotes(request, &first, &error), qPrintable(error));
		request.seed = 8;
		std::vector<NoteSpec> second;
		QVERIFY2(generateNotes(request, &second, &error), qPrintable(error));

		QVERIFY2(keysOf(first) != keysOf(second),
			qPrintable(QStringLiteral("two seeds produced the same take: %1").arg(keysOf(first))));
	}

	/*! And the seed's REACH is stated rather than implied: with `variation` 0
	 *  nothing is drawn, so two seeds produce the SAME take - the progression
	 *  itself, exactly on the grid. */
	void withNoVariationTheSeedDecidesNothing()
	{
		Request request;
		request.progression = QStringLiteral("I-V-vi-IV");
		request.scale = QStringLiteral("Major");
		request.steps = 4;
		request.variation = 0.0f;

		request.seed = 1;
		std::vector<NoteSpec> first;
		QString error;
		QVERIFY2(generateNotes(request, &first, &error), qPrintable(error));
		request.seed = 2;
		std::vector<NoteSpec> second;
		QVERIFY2(generateNotes(request, &second, &error), qPrintable(error));
		QCOMPARE(keysOf(first), keysOf(second));

		// The unvaried take is the progression itself: three tones per chord,
		// one chord per step, all of them on the grid, all at one velocity.
		QCOMPARE(static_cast<int>(first.size()), 12);
		for (const NoteSpec& note : first)
		{
			QCOMPARE(note.length, DefaultTicksPerBar);
			QCOMPARE(note.velocity, static_cast<int>(DefaultVolume));
			QCOMPARE(note.pos % DefaultTicksPerBar, 0);
		}
	}

	/*! The seed's promise has a FINITE side, which is why uniqueness cannot be
	 *  promised: one block chord on a one-tick step at `variation` 0.01 rounds
	 *  both jitters to zero and leaves the voicing - three outcomes - so a
	 *  collision among eight seeds is certain, while the same seed still
	 *  reproduces its own take. */
	void degenerateDrawsCollideButStillRepeat()
	{
		Request request;
		request.progression = QStringLiteral("I-V-vi-IV");
		request.scale = QStringLiteral("Major");
		request.root = 0;
		request.steps = 1;
		request.stepTicks = 1;
		request.pattern = Pattern::Block;
		request.variation = 0.01f;

		QStringList takes;
		for (quint32 seed = 0; seed < 8; ++seed)
		{
			request.seed = seed;
			std::vector<NoteSpec> notes;
			QString error;
			QVERIFY2(generateNotes(request, &notes, &error), qPrintable(error));
			QVERIFY2(!notes.empty(), "a one-tick block chord produced no notes");
			takes << keysOf(notes);
		}

		// The same seed twice is the same take: reproducibility still holds.
		std::vector<NoteSpec> again;
		QString error;
		request.seed = 0;
		QVERIFY2(generateNotes(request, &again, &error), qPrintable(error));
		QCOMPARE(keysOf(again), takes.at(0));

		// Eight seeds do NOT make eight takes: the space they draw from is
		// smaller. Both halves are asserted, so this is not "all are equal".
		QStringList distinct;
		for (const QString& take : takes)
		{
			if (!distinct.contains(take)) { distinct << take; }
		}
		QVERIFY2(distinct.size() < takes.size(),
			qPrintable(QStringLiteral("no two of %1 seeds produced the same take")
				.arg(static_cast<int>(takes.size()))));
		QVERIFY2(distinct.size() > 1, "every seed produced the same take");
	}

	/*! BUG 4 (cluster new-p16-315): the header promised that a different seed
	 *  gives a different take, which the finite draws above cannot keep. Every
	 *  place that states the seed's contract as the current account must say what
	 *  IS guaranteed (reproducibility) instead of promising uniqueness, so the
	 *  promise is read back from the tree the way the docs gates read their pages
	 *  (automation-docs-agree.py reads rather than renders them). */
	void seedUniquenessIsNotPromised()
	{
		for (const SeedPromise& promise : kSeedPromises)
		{
			const QString prose = sourceProse(promise.file);
			QVERIFY2(!prose.isEmpty(), promise.file);
			QVERIFY2(!prose.contains(QLatin1String(promise.forbidden)),
				qPrintable(QStringLiteral("%1 still promises uniqueness: '%2'")
					.arg(QString::fromLatin1(promise.file),
						QString::fromLatin1(promise.forbidden))));
			QVERIFY2(prose.contains(QLatin1String(promise.required)),
				qPrintable(QStringLiteral("%1 does not state that uniqueness is not "
					"guaranteed ('%2')").arg(QString::fromLatin1(promise.file),
					QString::fromLatin1(promise.required))));
		}
	}

	//! The patterns lay the same chord out differently, and every note stays
	//! inside its own step: block is simultaneous, the arpeggios walk the tones.
	void thePatternsLayAChordOut()
	{
		Request request;
		request.progression = QStringLiteral("ii-V-I");
		request.scale = QStringLiteral("Major");
		request.steps = 1;
		request.stepTicks = 96;
		std::vector<NoteSpec> notes;
		QString error;

		request.pattern = Pattern::Block;
		QVERIFY(generateNotes(request, &notes, &error));
		QCOMPARE(static_cast<int>(notes.size()), 3);
		for (const NoteSpec& note : notes)
		{
			QCOMPARE(note.pos, 0);
			QCOMPARE(note.length, 96);
		}

		request.pattern = Pattern::ArpeggioUp;
		QVERIFY(generateNotes(request, &notes, &error));
		QCOMPARE(static_cast<int>(notes.size()), 3);
		QCOMPARE(notes[0].pos, 0);
		QCOMPARE(notes[1].pos, 32);
		QCOMPARE(notes[2].pos, 64);
		QCOMPARE(notes[0].length, 32);
		QVERIFY2(notes[0].key < notes[1].key && notes[1].key < notes[2].key,
			qPrintable(keysOf(notes)));

		request.pattern = Pattern::ArpeggioDown;
		QVERIFY(generateNotes(request, &notes, &error));
		QCOMPARE(notes[0].pos, 0);
		QVERIFY2(notes[0].key > notes[1].key && notes[1].key > notes[2].key,
			qPrintable(keysOf(notes)));

		// Broken: the root held for the whole step, the tones above it in the
		// slots that follow.
		request.pattern = Pattern::Broken;
		QVERIFY(generateNotes(request, &notes, &error));
		QCOMPARE(static_cast<int>(notes.size()), 3);
		QVERIFY2(keysOf(notes).startsWith(QStringLiteral("62@0")), qPrintable(keysOf(notes)));
		QCOMPARE(notes[0].length, 96);
		QCOMPARE(notes[1].pos, 32);
		QCOMPARE(notes[2].pos, 64);
	}

	/*! The broken pattern holds the chord's ROOT for the whole step, and an
	 *  inversion is what makes that different from "the LOWEST tone": the
	 *  seeded voicing lifts the root an octave and keeps the result ascending,
	 *  so a layout that holds the first tone of what it was handed holds the
	 *  third or the fifth instead. The held note is found by its LENGTH (it is
	 *  the whole step, the other two are one slot each) and asserted by PITCH
	 *  CLASS, and the seeds below really do draw inversions - otherwise a held
	 *  keys[0] would be no bug at all. */
	void aSeededInversionHoldsTheChordRoot()
	{
		Request request;
		request.progression = QStringLiteral("I-V-vi-IV");
		request.scale = QStringLiteral("Major");
		request.root = 0;
		request.steps = 1;
		request.stepTicks = 96;
		request.pattern = Pattern::Broken;
		request.variation = 1.0f;

		std::vector<ChordStep> chords;
		QString error;
		QVERIFY2(chordsFor(request, &chords, &error), qPrintable(error));
		QCOMPARE(static_cast<int>(chords.size()), 1);
		const int rootKey = chords.front().rootKey;
		const int rootClass = chords.front().root;
		QCOMPARE(rootKey % 12, rootClass);

		int inverted = 0;
		for (uint32_t seed = 0; seed < 64; ++seed)
		{
			request.seed = seed;
			std::vector<NoteSpec> notes;
			QVERIFY2(generateNotes(request, &notes, &error), qPrintable(error));
			QCOMPARE(static_cast<int>(notes.size()), 3);

			// Which voicing this seed drew: the chord's tones are one per note,
			// so the LOWEST key is the root's key only in root position. A held
			// keys[0] cannot change this fact - it changes a LENGTH, not a key.
			int lowest = notes.front().key;
			for (const NoteSpec& note : notes) { lowest = std::min(lowest, note.key); }
			if (lowest != rootKey) { ++inverted; }

			const NoteSpec* held = &notes.front();
			for (const NoteSpec& note : notes)
			{
				if (note.length > held->length) { held = &note; }
			}
			QVERIFY2(held->key % 12 == rootClass,
				qPrintable(QStringLiteral("seed %1 holds key %2 (pitch class %3) for the whole "
					"step, and the chord's root is %4 (pitch class %5): %6")
					.arg(seed).arg(held->key).arg(held->key % 12)
					.arg(rootKey).arg(rootClass).arg(keysOf(notes))));
		}
		QVERIFY2(inverted > 0, "no seed drew an inversion, so a held keys[0] was never the bug");
	}

	/*! The same claim at the TOP of the keyboard, where the inversion has nowhere
	 *  to go: C9's root is key 120 and an inversion would move it to 132, past
	 *  the last MIDI key, so the voicing drops it. The broken pattern must still
	 *  hold a real root - the root's own key - and keep the tones the voicing has
	 *  left, one slot each: two notes instead of three would mean a non-root
	 *  tone was held instead. */
	void anInversionAtTheTopOfTheKeyboardStillHoldsTheRoot()
	{
		Request request;
		request.octave = 9;
		request.steps = 1;
		request.stepTicks = 96;
		request.pattern = Pattern::Broken;
		request.variation = 1.0f;
		request.seed = 0;
		std::vector<ChordStep> chords;
		std::vector<NoteSpec> notes;
		QString error;
		QVERIFY2(chordsFor(request, &chords, &error), qPrintable(error));
		QCOMPARE(chords.front().rootKey, 120);
		QVERIFY2(generateNotes(request, &notes, &error), qPrintable(error));
		QCOMPARE(static_cast<int>(notes.size()), 3);
		QCOMPARE(notes.front().key, 120);
		QVERIFY(notes.front().length > notes.back().length);
		QCOMPARE(notes[1].key, 124);
		QCOMPARE(notes[2].key, 127);
	}

	//! layOutChord is the ONE definition both generators use, so it is asserted
	//! on its own: no note ever runs past the room it is given.
	void layOutChordRespectsItsRoom()
	{
		const std::vector<int> keys{60, 64, 67};
		std::vector<NoteSpec> notes;
		layOutChord(keys, 10, 20, Pattern::Block, 100, &notes);
		QCOMPARE(static_cast<int>(notes.size()), 3);
		for (const NoteSpec& note : notes)
		{
			QCOMPARE(note.pos, 10);
			QCOMPARE(note.length, 20);
		}

		notes.clear();
		layOutChord(keys, 10, 20, Pattern::ArpeggioUp, 100, &notes);
		QCOMPARE(static_cast<int>(notes.size()), 3);
		// One slot per tone: 20 / 3 == 6 ticks each, so the tones start 10, 16
		// and 22 - and every one of them still ends inside the room (30).
		QCOMPARE(notes[0].pos, 10);
		QCOMPARE(notes[1].pos, 16);
		QCOMPARE(notes[2].pos, 22);
		for (const NoteSpec& note : notes)
		{
			QVERIFY2(note.pos + note.length <= 30, qPrintable(keysOf(notes)));
		}

		notes.clear();
		layOutChord({}, 0, 96, Pattern::Block, 100, &notes);
		QVERIFY2(notes.empty(), "an empty chord produced notes");

		notes.clear();
		layOutChord(keys, 10, 0, Pattern::Block, 100, &notes);
		QVERIFY2(notes.empty(), "a zero-room chord produced notes");
	}

	//! The progression as TRACK events: the same walk, with the vocabulary's
	//! names and the octave each root actually sounds in.
	void theWalkBecomesTrackEvents()
	{
		Request request;
		request.progression = QStringLiteral("I-V-vi-IV");
		request.scale = QStringLiteral("Major");
		request.steps = 4;
		request.stepTicks = 192;
		std::vector<ChordEvent> events;
		QString error;
		QVERIFY2(trackEventsFor(request, &events, &error), qPrintable(error));
		QCOMPARE(static_cast<int>(events.size()), 4);
		QCOMPARE(events[0].pos, 0);
		QCOMPARE(events[0].chord, QStringLiteral("Major"));
		QCOMPARE(events[0].root, 0);
		QCOMPARE(events[0].octave, 4);
		QCOMPARE(events[0].length, 192);
		QCOMPARE(events[0].scale, QStringLiteral("Major"));
		QCOMPARE(events[1].pos, 192);
		QCOMPARE(events[1].root, 7);
		QCOMPARE(events[1].chord, QStringLiteral("Major"));
		QCOMPARE(events[2].root, 9);
		QCOMPARE(events[2].chord, QStringLiteral("minor"));
		QCOMPARE(events[3].root, 5);
	}
};

QTEST_GUILESS_MAIN(ChordProgressionTest)
#include "ChordProgressionTest.moc"
