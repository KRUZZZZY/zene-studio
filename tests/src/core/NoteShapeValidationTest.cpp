/*
 * NoteShapeValidationTest.cpp - what the note-shape verbs REFUSE: a note that would end past
 *                               the song limit, malformed or unknown filter fields, an amount the
 *                               handler cannot hold, and the selection store after select_where.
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
 */

/*! Four inputs the note-shape verbs accepted and could not honour:
 *
 *  - note.add_many checked 'position >= 0' and 'length >= 1' one at a time, so a note could be
 *    written ending past MaxSongLength (the note.edit half is NoteEditRangeTest);
 *  - the filter's 'scale' and 'invert' were read with QJsonValue::toString()/toBool(), which turn
 *    a value of the WRONG type into "no scale filter" and "do not invert" - so a filter the
 *    caller meant to narrow matched every note, and 'action: remove' then removed them all;
 *  - 'amount' had no bound, and the handler narrowed it with toInt(), so a value outside int
 *    became 0 and the transform silently did nothing;
 *  - note.select_where set the notes' own selection flags but never wrote the selection INDEX
 *    store control::selectNotes owns, which note.select writes as well - so the two disagreed;
 *  - note.scale's preflight bounded the scaled positions only from ABOVE, so a clip whose
 *    earliest note sits before tick 0 let it write in-contract notes at a negative tick (the
 *    song's tick domain is 0..MaxSongLength - see the clipboard's fits(), the clip time scale's
 *    fitsTick() and note.randomize's jitteredPosition()).
 *
 *  The commands themselves (scale, ratchet, list, the actions) are NoteEditingCommandsTest.
 *
 *  The same limit is held from the other side by note.randomize's position roll, which
 *  used to clamp a note's START to MaxSongLength without looking at the note's LENGTH and
 *  so could write a note ENDING past it (cluster new-p8-32). */

#include <limits>

#include <QtTest>

#include <QJsonArray>
#include <QJsonObject>

#include <cmath>
#include <cstdint>

#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "Note.h"
#include "NoteRandom.h"
#include "Song.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

} // namespace

class NoteShapeValidationTest : public QObject
{
	Q_OBJECT

private:
	InstrumentTrack* m_track = nullptr;
	MidiClip* m_clip = nullptr;

	QString clip() const { return control::clipIdOf(m_clip); }

	//! Three notes at distinct keys, positions and velocities, so a filter that matches nothing
	//! is visibly different from one that matches everything.
	void freshClip()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		m_track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		m_clip = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(0)));
		m_clip->addNote(Note(TimePos(48), TimePos(0), 60, 100), false);
		m_clip->addNote(Note(TimePos(12), TimePos(48), 61, 40), false);
		m_clip->addNote(Note(TimePos(12), TimePos(96), 67, 160), false);
		m_clip->rearrangeAllNotes();
	}

	//! The error kind a transform_where raises; Ok (None) when it was accepted. An 'amount' left
	//! out entirely (an Undefined sentinel, not a JSON null) is the "not given" case.
	ControlErrorKind transform(const QJsonObject& filter, const char* action,
		const QJsonValue& amount = QJsonValue(QJsonValue::Undefined))
	{
		QJsonObject args{{QStringLiteral("clip"), clip()}, {QStringLiteral("filter"), filter},
			{QStringLiteral("action"), QLatin1String(action)}};
		if (!amount.isUndefined()) { args.insert(QStringLiteral("amount"), amount); }
		const ControlResult result = run(QStringLiteral("note.transform_where"), args);
		return result.ok ? ControlErrorKind::None : result.errorKind;
	}

	//! The ids of every note of the clip, in the clip's own order.
	QStringList noteIds()
	{
		QStringList ids;
		for (const Note* note : m_clip->notes()) { ids << control::noteIdOf(note); }
		return ids;
	}

	//! Every note's position and length, in the clip's own order - "nothing moved" as one value.
	QStringList noteShapes()
	{
		QStringList shapes;
		for (const Note* note : m_clip->notes())
		{
			shapes << QStringLiteral("%1+%2").arg(note->pos().getTicks()).arg(note->length().getTicks());
		}
		return shapes;
	}

	//! An entry note.add_many takes, with @a field set to @a value: the four fields an entry reads
	//! are filled in first, so the field under test is the only difference.
	static QJsonObject entryWith(const QString& field, const QJsonValue& value)
	{
		QJsonObject entry{{QStringLiteral("key"), 60}, {QStringLiteral("position"), 0},
			{QStringLiteral("length"), 120}, {QStringLiteral("velocity"), 100}};
		entry.insert(field, value);
		return entry;
	}

	//! The error kind one note.add_many of @a entries raises; None when it was accepted.
	ControlErrorKind addMany(const QJsonArray& entries)
	{
		const ControlResult result = run(QStringLiteral("note.add_many"),
			{{QStringLiteral("clip"), clip()}, {QStringLiteral("notes"), entries}});
		return result.ok ? ControlErrorKind::None : result.errorKind;
	}

	//! The velocity of the note at @a key, or -1 when the clip has none: the clip keeps its notes
	//! sorted by position, so an added note is not simply the last one.
	int volumeOfKey(int key) const
	{
		for (const Note* note : m_clip->notes())
		{
			if (note->key() == key) { return static_cast<int>(note->getVolume()); }
		}
		return -1;
	}

private slots:
	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::getSong()->clearProject();
		Engine::destroy();
	}

	//! Luna cluster 4816: note.add_many validated position and length one at a time, so their
	//! SUM - the note's end - was never checked and a note could be written past MaxSongLength.
	void addManyRefusesANoteThatEndsPastTheSongLimit()
	{
		freshClip();
		const QStringList before = noteIds();
		const auto entry = [](int position, int length) {
			return QJsonObject{{QStringLiteral("key"), 60}, {QStringLiteral("position"), position},
				{QStringLiteral("length"), length}};
		};

		// (a) each value on its own is a legal int, the sum is not inside the song.
		QCOMPARE(run(QStringLiteral("note.add_many"), {{QStringLiteral("clip"), clip()},
			{QStringLiteral("notes"), QJsonArray{entry(MaxSongLength, 100)}}}).errorKind, ControlErrorKind::InvalidArgs);
		// (b) the sum overflows the signed 32-bit tick range outright.
		QCOMPARE(run(QStringLiteral("note.add_many"), {{QStringLiteral("clip"), clip()},
			{QStringLiteral("notes"), QJsonArray{entry(2147483600, 100)}}}).errorKind, ControlErrorKind::InvalidArgs);
		// ...and nothing was added: the whole list is checked before the first note is.
		QCOMPARE(noteIds(), before);

		// (c) the limit itself stays reachable: ending exactly at MaxSongLength is accepted.
		QVERIFY2(run(QStringLiteral("note.add_many"), {{QStringLiteral("clip"), clip()},
			{QStringLiteral("notes"), QJsonArray{entry(MaxSongLength - 48, 48)}}}).ok,
			"a note ending exactly at the song limit must still be addable");
		const Note* added = m_clip->notes().back();
		QCOMPARE(added->pos().getTicks() + added->length().getTicks(), static_cast<int>(MaxSongLength));
	}

	//! Luna finding new-p18-2 (BUG 8): an entry field the entry does not read was dropped, so
	//! {key, position, length, velocitiy} was accepted and the note added at the default velocity.
	//! note.add refuses a field it does not take (its objectSchema has additionalProperties false);
	//! an add_many entry has to refuse one too, and add nothing.
	void addManyRefusesAnUnknownEntryField()
	{
		freshClip();
		const QStringList before = noteIds();

		// (a) the finding's entry: refused, and no note added at the default velocity.
		QCOMPARE(addMany(QJsonArray{entryWith(QStringLiteral("velocitiy"), 20)}), ControlErrorKind::InvalidArgs);
		QCOMPARE(noteIds(), before);

		// (b) the check is on the key, not on one spelling: another name for a field an entry
		//     already carries, and fields of the note that an entry does not carry at all.
		for (const char* field : {"keys", "pos", "lengths", "vel", "velocities", "pan", "selected", "clip"})
		{
			QVERIFY2(addMany(QJsonArray{entryWith(QLatin1String(field), 1)}) == ControlErrorKind::InvalidArgs, field);
		}
		// ...one bad entry refuses the whole batch, as a bad value does.
		QCOMPARE(addMany(QJsonArray{entryWith(QStringLiteral("key"), 62), entryWith(QStringLiteral("velocitiy"), 20)}),
			ControlErrorKind::InvalidArgs);
		QCOMPARE(noteIds(), before);

		// (c) the four fields an entry reads are accepted, with 'velocity' given and left out.
		QCOMPARE(addMany(QJsonArray{entryWith(QStringLiteral("key"), 64)}), ControlErrorKind::None);
		QCOMPARE(volumeOfKey(64), 100);
		QCOMPARE(addMany(QJsonArray{QJsonObject{{QStringLiteral("key"), 65}, {QStringLiteral("position"), 0},
			{QStringLiteral("length"), 120}}}), ControlErrorKind::None);
		QCOMPARE(volumeOfKey(65), static_cast<int>(DefaultVolume));
		QCOMPARE(noteIds().size(), before.size() + 2);
	}

	void scaleRefusesANoteEndingPastTheSongLimit()
	{
		freshClip();
		m_clip->addNote(Note(TimePos(500000), TimePos(1000000), 72), false);
		Note* note = m_clip->notes().back();

		const ControlResult result = run(QStringLiteral("note.scale"), {{QStringLiteral("clip"), clip()},
			{QStringLiteral("time_factor"), 1.0}, {QStringLiteral("length_factor"), 2.0}});
		QCOMPARE(result.errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(note->pos().getTicks(), 1000000);
		QCOMPARE(note->length().getTicks(), 500000);
	}

	void scaleRefusesARoundedNoteEndPastTheSongLimit()
	{
		freshClip();
		const int position = 2 * MaxSongLength / 3 - 1;
		m_clip->addNote(Note(TimePos(3), TimePos(position), 72), false);
		Note* note = m_clip->notes().back();

		const ControlResult result = run(QStringLiteral("note.scale"), {{QStringLiteral("clip"), clip()},
			{QStringLiteral("time_factor"), 1.5}, {QStringLiteral("length_factor"), 0.5}});
		QCOMPARE(result.errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(note->pos().getTicks(), position);
		QCOMPARE(note->length().getTicks(), 3);
	}

	//! Luna cluster new-p23-11: scaledFits() bounded a scaled note position only from ABOVE
	//! (scaledPosition <= MaxSongLength), so the preflight never asked whether the note it is
	//! about to write starts at or after tick 0 - the other half of the song's tick domain that
	//! note.add_many, the clipboard's fits(), the clip time scale's fitsTick() and note.randomize
	//! all enforce. A clip that already carries a note before tick 0 makes that pivot the scale's
	//! origin, and a HALF-TIME scale then writes the clip's in-contract notes before tick 0:
	//! here the note at 0 was written at -500 while the command reported success.
	void scaleRefusesANoteThatWouldLandBeforeTickZero()
	{
		freshClip();
		m_clip->addNote(Note(TimePos(48), TimePos(-1000), 72, 100), false);
		m_clip->rearrangeAllNotes();
		const QStringList before = noteShapes();

		const ControlResult result = run(QStringLiteral("note.scale"), {{QStringLiteral("clip"), clip()},
			{QStringLiteral("time_factor"), 0.5}});
		// The shapes are in the message because a scale that goes ahead writes them BEFORE tick 0.
		QVERIFY2(result.errorKind == ControlErrorKind::InvalidArgs,
			qPrintable(QStringLiteral("note.scale accepted a scale out of the song: %1, was %2")
				.arg(noteShapes().join(QLatin1Char(',')), before.join(QLatin1Char(',')))));
		// ...and nothing was moved: the preflight runs before the checkpoint and before any write.
		QCOMPARE(noteShapes(), before);

		// The bound itself stays reachable: scaling about a pivot at tick 0 keeps the note at 0
		// where it is, so the refusal is on the negative result, not on the scale.
		freshClip();
		QVERIFY2(run(QStringLiteral("note.scale"), {{QStringLiteral("clip"), clip()},
			{QStringLiteral("time_factor"), 0.5}}).ok, "a scale inside the song must still be accepted");
		const Note* atZero = m_clip->notes().front();
		QCOMPARE(atZero->pos().getTicks(), 0);
		QCOMPARE(static_cast<int>(atZero->length().getTicks()), 24);
	}

	//! Luna finding new-p8-32 (BUG 5): the position roll clamped a note's START to MaxSongLength
	//! and never looked at the note's LENGTH, so a legal note already ending at the song limit was
	//! rolled past it - a note ending outside the song, which note.edit, note.resize, note.add_many
	//! and note.repeat all refuse to write. The roll now stops at the room the note's own length
	//! leaves, per note, rather than refusing the call.
	void randomizeKeepsANoteEndingInsideTheSongLimit()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		m_track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		m_clip = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(0)));
		constexpr double kJitter = 1024.0;
		const int limit = static_cast<int>(MaxSongLength);
		const int start = limit - 10;  // a legal note: position + length is exactly the limit
		Note* const atLimit = m_clip->addNote(Note(TimePos(10), TimePos(start), 60), false);
		Note* const withRoom = m_clip->addNote(Note(TimePos(48), TimePos(192), 64), false);
		QCOMPARE(atLimit->endPos().getTicks(), static_cast<tick_t>(limit));

		// The offset the handler's roll maps its unit to (ControlCommandsNoteRandom.cpp:104-108; the
		// timing salt is 2, line 95), read back from the engine's own seeded roll, so the case below
		// is the draw the handler makes and not a guess at one.
		const auto offsetOf = [&](std::uint32_t seed, int key, int pos, int length) {
			const double unit = NoteRandom::rollUnit(seed, key, pos, length, 2u);
			return static_cast<int>(std::llround(2.0 * kJitter * unit - kJitter));
		};
		// A seed whose draw asks for a LATER start than the note at the limit has room for, and
		// whose draw for the other note is a move.
		std::uint32_t seed = 0;
		for (std::uint32_t candidate = 1; candidate <= 64 && seed == 0; ++candidate)
		{
			if (offsetOf(candidate, 60, start, 10) > 0 && offsetOf(candidate, 64, 192, 48) != 0)
			{
				seed = candidate;
			}
		}
		QVERIFY2(seed != 0, "no seed in 1..64 rolled the fixture's notes; the case cannot be shown");

		const ControlResult rolled = run(QStringLiteral("note.randomize"), {{QStringLiteral("clip"), clip()},
			{QStringLiteral("velocity_jitter"), 0.1}, {QStringLiteral("position_jitter"), kJitter},
			{QStringLiteral("seed"), static_cast<double>(seed)}});
		QVERIFY2(rolled.ok, qPrintable(rolled.errorMessage));

		// (a) The note already ending at the limit: its draw wanted it later, so its start is held
		//     at the room its length leaves and its end stays inside the song.
		QVERIFY2(atLimit->endPos().getTicks() <= static_cast<tick_t>(limit),
			"note.randomize wrote a note whose end is past the song limit");
		QCOMPARE(atLimit->pos().getTicks(), static_cast<tick_t>(start));
		// (b) The note below it has room, and the SAME call rolled it: the limit is the room a
		//     note's own length leaves, not a refusal of the call or of every note near the end.
		QCOMPARE(withRoom->pos().getTicks(), static_cast<tick_t>(192 + offsetOf(seed, 64, 192, 48)));
	}

	//! Luna cluster 2873: filter.scale and filter.invert were read through toString()/toBool(),
	//! which read a value of the wrong type as the empty choice - so a malformed filter matched
	//! every note and 'action: remove' removed all of them.
	void aMalformedFilterFieldIsRefusedNotIgnored()
	{
		freshClip();
		const QStringList before = noteIds();

		// (a) a non-string scale is not "no scale filter"; it is a value the caller got wrong.
		QCOMPARE(transform({{QStringLiteral("scale"), 42}}, "remove"), ControlErrorKind::InvalidArgs);
		QCOMPARE(transform({{QStringLiteral("scale"), true}}, "remove"), ControlErrorKind::InvalidArgs);
		// (b) neither is a non-boolean invert.
		QCOMPARE(transform({{QStringLiteral("key_max"), 61}, {QStringLiteral("invert"), 1}}, "remove"),
			ControlErrorKind::InvalidArgs);
		// (c) and the notes are all still there: a refused filter removed nothing.
		QCOMPARE(noteIds(), before);

		// (d) the well-formed filter of the same shape still works - the check is on the type,
		//     not on the field being present. key_max 61 matches BOTH notes below it (60 and
		//     61), so only the note above survives.
		QCOMPARE(transform({{QStringLiteral("key_max"), 61}}, "remove"), ControlErrorKind::None);
		const QStringList survivors{before.at(2)};
		QCOMPARE(noteIds(), survivors);
	}

	//! Luna finding new-p10-52 (BUG 17): readBound read an explicit JSON null like an omitted bound, so
	//! {key_min: null} left the key range open and, with no other bound, matched every note - 'action:
	//! remove' then removed them all. A null is a value the caller got wrong; an open side is what an
	//! omitted property means. The scale channel had the same null-as-absent read.
	void anExplicitNullFilterValueIsRefusedNotReadAsOpen()
	{
		freshClip();
		const QStringList before = noteIds();
		const QJsonValue null(QJsonValue::Null);

		// (a) a null bound on its own is refused - it used to match all three notes and remove them.
		QCOMPARE(transform({{QStringLiteral("key_min"), null}}, "remove"), ControlErrorKind::InvalidArgs);
		QCOMPARE(noteIds(), before);
		// (b) beside a real bound it is refused too, not taken for an open side of the range.
		QCOMPARE(transform({{QStringLiteral("key_max"), 61}, {QStringLiteral("velocity_min"), null}}, "remove"),
			ControlErrorKind::InvalidArgs);
		QCOMPARE(noteIds(), before);
		// (c) a null scale is not "no scale filter": it used to widen the filter to every note.
		QCOMPARE(transform({{QStringLiteral("scale"), null}}, "remove"), ControlErrorKind::InvalidArgs);
		QCOMPARE(noteIds(), before);
		// (d) select_where reads the same filter, so it refuses the null too and leaves the selection alone.
		const ControlResult selected = run(QStringLiteral("note.select_where"), {{QStringLiteral("clip"), clip()},
			{QStringLiteral("filter"), QJsonObject{{QStringLiteral("key_min"), null}}}});
		QVERIFY(!selected.ok);
		QCOMPARE(selected.errorKind, ControlErrorKind::InvalidArgs);
		// (e) an OMITTED bound is still open: key_max 61 with no key_min matches the two low notes,
		//     so only the note above survives.
		QCOMPARE(transform({{QStringLiteral("key_max"), 61}}, "remove"), ControlErrorKind::None);
		QCOMPARE(noteIds(), QStringList{before.at(2)});
	}

	//! Luna cluster new-p8-37: an unknown filter key such as key_mni was ignored, leaving an empty
	//! filter that matched every note and let action: remove erase the clip.
	void anUnknownFilterKeyIsRefusedWithoutRemovingNotes()
	{
		freshClip();
		const QStringList before = noteIds();

		QCOMPARE(transform({{QStringLiteral("key_mni"), 60}}, "remove"), ControlErrorKind::InvalidArgs);
		QCOMPARE(noteIds(), before);
	}

	//! Luna cluster new-p15-15: a range whose minimum is above its maximum matches no note, and
	//! 'invert' then made the filter match EVERY note, so action: remove erased the clip. Such a
	//! range is refused, by transform_where and select_where alike, and nothing is changed.
	void anEmptyFilterRangeIsRefusedEvenWhenInverted()
	{
		freshClip();
		const QStringList before = noteIds();

		// (a) the finding's filter: key 80..40, inverted, removing - refused, no note removed.
		QCOMPARE(transform({{QStringLiteral("key_min"), 80}, {QStringLiteral("key_max"), 40},
			{QStringLiteral("invert"), true}}, "remove"), ControlErrorKind::InvalidArgs);
		QCOMPARE(noteIds(), before);
		// A reversed pair must be checked before readBound clamps both values to INT_MAX.
		QCOMPARE(transform({{QStringLiteral("key_min"), 2147483648.0}, {QStringLiteral("key_max"), 2147483647.0},
			{QStringLiteral("invert"), true}}, "remove"), ControlErrorKind::InvalidArgs);
		QCOMPARE(noteIds(), before);
		// (b) the same contradiction in each other range.
		QCOMPARE(transform({{QStringLiteral("velocity_min"), 150}, {QStringLiteral("velocity_max"), 50},
			{QStringLiteral("invert"), true}}, "remove"), ControlErrorKind::InvalidArgs);
		QCOMPARE(transform({{QStringLiteral("position_min"), 100}, {QStringLiteral("position_max"), 10},
			{QStringLiteral("invert"), true}}, "remove"), ControlErrorKind::InvalidArgs);
		QCOMPARE(transform({{QStringLiteral("length_min"), 50}, {QStringLiteral("length_max"), 5},
			{QStringLiteral("invert"), true}}, "remove"), ControlErrorKind::InvalidArgs);
		// (c) an open side sits at the range's open bound, so a lone bound beyond it is empty too.
		QCOMPARE(transform({{QStringLiteral("key_min"), 200}, {QStringLiteral("invert"), true}}, "remove"),
			ControlErrorKind::InvalidArgs);
		QCOMPARE(transform({{QStringLiteral("key_max"), -5}, {QStringLiteral("invert"), true}}, "remove"),
			ControlErrorKind::InvalidArgs);
		QCOMPARE(noteIds(), before);
		// select_where reads the same filter, so it refuses the same contradiction.
		const ControlResult selected = run(QStringLiteral("note.select_where"), {{QStringLiteral("clip"), clip()},
			{QStringLiteral("filter"), QJsonObject{{QStringLiteral("key_min"), 80}, {QStringLiteral("key_max"), 40},
				{QStringLiteral("invert"), true}}}});
		QVERIFY(!selected.ok);
		QCOMPARE(selected.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY(std::none_of(m_clip->notes().cbegin(), m_clip->notes().cend(), [](const Note* note) { return note->selected(); }));

		// (d) an equal bound is one value, not an empty range: key 61..61, inverted and removing,
		//     takes the two notes that are NOT at 61 and leaves the one that is.
		QCOMPARE(transform({{QStringLiteral("key_min"), 61}, {QStringLiteral("key_max"), 61},
			{QStringLiteral("invert"), true}}, "remove"), ControlErrorKind::None);
		QCOMPARE(noteIds(), QStringList{before.at(1)});
	}

	//! Luna finding new-p19-9 (BUG 13): readBound held a bound to being a whole number with
	//! v != std::floor(v), and std::floor of +/-infinity is +/-infinity - so an infinite bound passed
	//! that test, std::clamp then turned it into the range's endpoint, and the filter was accepted as
	//! an extreme bound the caller never asked for: 'action: remove' deleted every note. A non-finite
	//! bound is refused, as the non-finite 'amount' of a device randomise already is.
	void aNonFiniteFilterBoundIsRefusedNotClamped()
	{
		const double infinity = std::numeric_limits<double>::infinity();
		// The OUTWARD side of each range: before the fix each one was clamped to the endpoint it
		// names, so the filter matched every note of the clip.
		const QVector<QPair<QString, QJsonValue>> outward{
			{QStringLiteral("key_min"), -infinity}, {QStringLiteral("key_max"), infinity},
			{QStringLiteral("velocity_min"), -infinity}, {QStringLiteral("velocity_max"), infinity},
			{QStringLiteral("position_min"), -infinity}, {QStringLiteral("position_max"), infinity},
			{QStringLiteral("length_min"), -infinity}, {QStringLiteral("length_max"), infinity}};

		// (a) transform_where refuses every one of them, and removes no note.
		for (const auto& bound : outward)
		{
			freshClip();
			const QStringList before = noteIds();
			const QJsonObject filter{{bound.first, bound.second}};
			QVERIFY2(transform(filter, "remove") == ControlErrorKind::InvalidArgs,
				qPrintable(QStringLiteral("%1: a non-finite bound is refused, not clamped").arg(bound.first)));
			QCOMPARE(noteIds(), before);
		}

		// (b) select_where reads the same filter through filterFrom, so it refuses them too.
		freshClip();
		const ControlResult selected = run(QStringLiteral("note.select_where"), {{QStringLiteral("clip"), clip()},
			{QStringLiteral("filter"), QJsonObject{{QStringLiteral("key_max"), infinity}}}});
		QVERIFY(!selected.ok);
		QCOMPARE(selected.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY(std::none_of(m_clip->notes().cbegin(), m_clip->notes().cend(), [](const Note* note) { return note->selected(); }));

		// (c) a FINITE bound beyond the type's range is still held to the endpoint, as before: key_max
		//     1e300 matches every note and 'remove' takes all three. Only non-finite values are refused.
		freshClip();
		QCOMPARE(transform({{QStringLiteral("key_max"), 1.0e300}}, "remove"), ControlErrorKind::None);
		QVERIFY(m_clip->notes().empty());

		// (d) NaN was refused by the old test as well (no comparison with NaN holds) and stays refused.
		QCOMPARE(transform({{QStringLiteral("key_max"), std::numeric_limits<double>::quiet_NaN()}}, "remove"),
			ControlErrorKind::InvalidArgs);
	}

	//! Luna cluster 2877: 'amount' carried no bound, so a value outside int was narrowed to 0
	//! by toInt() and the transform silently did nothing.
	void aTransformAmountMustBeAWholeNumberTheHandlerCanHold()
	{
		freshClip();

		// (a) a value past the schema integer does not silently become a zero transpose.
		QCOMPARE(transform({}, "transpose", 2147483648.0), ControlErrorKind::InvalidArgs);
		// (b) a fractional amount is not a semitone count either.
		QCOMPARE(transform({}, "transpose", 2.5), ControlErrorKind::InvalidArgs);
		QCOMPARE(transform({}, "velocity_offset", 2.5), ControlErrorKind::InvalidArgs);
		// ...and no note moved.
		QCOMPARE(m_clip->notes()[0]->key(), 60);
		QCOMPARE(m_clip->notes()[0]->getVolume(), 100);

		// (c) a legal amount still transposes - the refusal is on the value, not the verb.
		QCOMPARE(transform({}, "transpose", 12), ControlErrorKind::None);
		QCOMPARE(m_clip->notes()[0]->key(), 72);
	}

	//! Luna cluster new-p16-23 (BUG 6): readBound clamps a filter bound with
	//! static_cast<T>(std::clamp(v, double(lowest), double(max))). The finding says
	//! double(max) can round up to 2147483648.0, so clamping and casting back is
	//! out of range. That is true for float, not double: a double has a 53-bit
	//! significand, so every int32/uint8 value is exact, including INT_MAX
	//! (2147483647.0) and INT_MIN (-2147483648.0). The clamp bound IS INT_MAX, so
	//! a bound of 2147483648.0 or larger clamps to INT_MAX and casts back in
	//! range - under UBSan float-cast-overflow too. The types readBound is
	//! instantiated with are only int (key), volume_t (velocity) and tick_t
	//! (position, length), so no out-of-range conversion occurs. This slot
	//! pins the clamp-not-reject contract at the INT_MAX boundary for every
	//! bound type, so a future change that rejects or overflows breaks it.
	void aHugeFilterBoundClampsToTheTypeMaximumAndStillMatches()
	{
		// (a) key_max just past INT_MAX clamps to INT_MAX, so every note matches
		//     (keys are 60, 61, 67) and remove takes them all.
		freshClip();
		QCOMPARE(transform({{QStringLiteral("key_max"), 2147483648.0}}, "remove"), ControlErrorKind::None);
		QVERIFY(noteIds().isEmpty());

		// (b) the same at 1e300: still clamped to INT_MAX, not an UB cast.
		freshClip();
		QCOMPARE(transform({{QStringLiteral("key_max"), 1e300}}, "remove"), ControlErrorKind::None);
		QVERIFY(noteIds().isEmpty());

		// (c) key_min past INT_MAX alone clamps to INT_MAX, which is above the
		//     default maxKey (127), so the range is empty and refused intact.
		freshClip();
		const QStringList beforeC = noteIds();
		QCOMPARE(transform({{QStringLiteral("key_min"), 2147483648.0}}, "remove"), ControlErrorKind::InvalidArgs);
		QCOMPARE(noteIds(), beforeC);

		// (d) below INT_MIN clamps to INT_MIN, which is below the default minKey
		//     (0), so the range is empty and refused intact - the mirror of (c).
		freshClip();
		const QStringList beforeD = noteIds();
		QCOMPARE(transform({{QStringLiteral("key_max"), -2147483649.0}}, "remove"), ControlErrorKind::InvalidArgs);
		QCOMPARE(noteIds(), beforeD);

		// (e) velocity is volume_t (uint8_t, max 255): 1e300 clamps to 255 and
		//     matches every note (velocities 100, 40, 160).
		freshClip();
		QCOMPARE(transform({{QStringLiteral("velocity_max"), 1e300}}, "remove"), ControlErrorKind::None);
		QVERIFY(noteIds().isEmpty());

		// (f) a velocity min of 256 clamps to 255, above the default maxVelocity
		//     (MaxVolume = 200), so the range is empty and refused intact.
		freshClip();
		const QStringList beforeF = noteIds();
		QCOMPARE(transform({{QStringLiteral("velocity_min"), 256.0}}, "remove"), ControlErrorKind::InvalidArgs);
		QCOMPARE(noteIds(), beforeF);

		// (g) position and length are tick_t (int32_t): past INT_MAX clamps and
		//     matches.
		freshClip();
		QCOMPARE(transform({{QStringLiteral("position_max"), 2147483648.0},
			{QStringLiteral("length_max"), 1e300}}, "remove"), ControlErrorKind::None);
		QVERIFY(noteIds().isEmpty());

		// (h) a lone position min past INT_MAX clamps to INT_MAX, the default
		//     maxPos, so the range is [INT_MAX, INT_MAX] - not empty, matches
		//     nothing, takes no notes and is not an error.
		freshClip();
		const QStringList beforeH = noteIds();
		QCOMPARE(transform({{QStringLiteral("position_min"), 2147483648.0}}, "remove"), ControlErrorKind::None);
		QCOMPARE(noteIds(), beforeH);

		// (i) select_where reads the same bounds through filterFrom, so the
		//     huge key_max selects everything there too.
		freshClip();
		const ControlResult selected = run(QStringLiteral("note.select_where"), {{QStringLiteral("clip"), clip()},
			{QStringLiteral("filter"), QJsonObject{{QStringLiteral("key_max"), 2147483648.0}}}});
		QVERIFY2(selected.ok, qPrintable(selected.errorMessage));
		QCOMPARE(selected.result.value(QStringLiteral("matched")).toInt(), 3);
		QVERIFY(std::all_of(m_clip->notes().cbegin(), m_clip->notes().cend(),
			[](const Note* note) { return note->selected(); }));
	}

	//! Luna cluster 3898: note.select_where wrote the notes' selection flags but not the
	//! selection index store control::selectNotes owns, which note.select writes as well - so
	//! the store still reported the selection note.select had made before.
	void select_whereWritesTheSelectionStoreToo()
	{
		freshClip();
		QVERIFY2(run(QStringLiteral("note.select"), {{QStringLiteral("clip"), clip()},
			{QStringLiteral("notes"), QJsonArray{noteIds().at(2)}}}).ok, "note.select refused");
		QVERIFY(!m_clip->notes()[0]->selected());

		// select_where replaces the selection with the notes matching key_max 61.
		QVERIFY2(run(QStringLiteral("note.select_where"), {{QStringLiteral("clip"), clip()},
			{QStringLiteral("filter"), QJsonObject{{QStringLiteral("key_max"), 61}}}}).ok,
			"note.select_where refused");

		// The store is the one note.select reports as its previous selection, and it must now
		// hold the two notes select_where chose - not the one that was selected before.
		const ControlResult cleared = run(QStringLiteral("note.select"),
			{{QStringLiteral("clip"), clip()}, {QStringLiteral("notes"), QJsonArray{}}});
		QVERIFY2(cleared.ok, qPrintable(cleared.errorMessage));
		QCOMPARE(cleared.result.value(QStringLiteral("previous_notes")).toArray().size(), 2);

		// A second select_where then reports the right previous selection too.
		QVERIFY2(run(QStringLiteral("note.select_where"), {{QStringLiteral("clip"), clip()},
			{QStringLiteral("filter"), QJsonObject{{QStringLiteral("key_min"), 61}}}}).ok,
			"the second note.select_where refused");
		const ControlResult readBack = run(QStringLiteral("note.select"),
			{{QStringLiteral("clip"), clip()}, {QStringLiteral("notes"), QJsonArray{}}});
		QCOMPARE(readBack.result.value(QStringLiteral("previous_notes")).toArray().size(), 2);
	}

	//! Luna cluster new-p8-38: matching one member of a note group selects the other members too.
	void select_whereBringsAlongGroupMates()
	{
		freshClip();
		NoteConditions grouped;
		grouped.group = 7;
		m_clip->notes()[0]->setConditions(grouped);
		m_clip->notes()[1]->setConditions(grouped);

		const ControlResult selected = run(QStringLiteral("note.select_where"), {{QStringLiteral("clip"), clip()},
			{QStringLiteral("filter"), QJsonObject{{QStringLiteral("key_max"), 60}}}});
		QVERIFY2(selected.ok, qPrintable(selected.errorMessage));
		QCOMPARE(selected.result.value(QStringLiteral("matched")).toInt(), 1);
		QVERIFY(m_clip->notes()[0]->selected());
		QVERIFY(m_clip->notes()[1]->selected());
		QVERIFY(!m_clip->notes()[2]->selected());
		const QVector<int> expectedIndices{0, 1};
		QCOMPARE(control::selectedNoteIndices(clip(), *m_clip), expectedIndices);
		QJsonArray expectedSelected{noteIds().at(0), noteIds().at(1)};
		QCOMPARE(selected.result.value(QStringLiteral("selected")).toArray(), expectedSelected);
	}

	//! cluster new-p8-39: with additive:true the retained previous selection is part of
	//! the resulting selection, so the reply's 'selected' must list it as well as the
	//! filter hits - in clip order, without duplicates.
	void select_whereAdditiveReportsTheWholeResultingSelection()
	{
		freshClip();
		const QStringList ids = noteIds();  // keys 60, 61, 67 in clip order
		m_clip->notes()[2]->setSelected(true);

		const ControlResult result = run(QStringLiteral("note.select_where"), {{QStringLiteral("clip"), clip()},
			{QStringLiteral("filter"), QJsonObject{{QStringLiteral("key_max"), 60}}}, {QStringLiteral("additive"), true}});
		QVERIFY2(result.ok, qPrintable(result.errorMessage));
		QCOMPARE(result.result.value(QStringLiteral("matched")).toInt(), 1);
		QCOMPARE(result.result.value(QStringLiteral("previous")).toArray(), QJsonArray{ids.at(2)});
		QCOMPARE(result.result.value(QStringLiteral("selected")).toArray(), (QJsonArray{ids.at(0), ids.at(2)}));
		QVERIFY(m_clip->notes()[0]->selected());
		QVERIFY(!m_clip->notes()[1]->selected());
		QVERIFY(m_clip->notes()[2]->selected());
		QCOMPARE(control::selectedNoteIndices(clip(), *m_clip), (QVector<int>{0, 2}));

		// An additive hit on an already-selected note adds no duplicate, and an
		// additive call that matches nothing still reports the retained selection.
		const ControlResult overlap = run(QStringLiteral("note.select_where"), {{QStringLiteral("clip"), clip()},
			{QStringLiteral("filter"), QJsonObject{{QStringLiteral("key_min"), 67}}}, {QStringLiteral("additive"), true}});
		QVERIFY2(overlap.ok, qPrintable(overlap.errorMessage));
		QCOMPARE(overlap.result.value(QStringLiteral("selected")).toArray(), (QJsonArray{ids.at(0), ids.at(2)}));
		const ControlResult none = run(QStringLiteral("note.select_where"), {{QStringLiteral("clip"), clip()},
			{QStringLiteral("filter"), QJsonObject{{QStringLiteral("key_min"), 100}}}, {QStringLiteral("additive"), true}});
		QVERIFY2(none.ok, qPrintable(none.errorMessage));
		QCOMPARE(none.result.value(QStringLiteral("matched")).toInt(), 0);
		QCOMPARE(none.result.value(QStringLiteral("selected")).toArray(), (QJsonArray{ids.at(0), ids.at(2)}));

		// Without additive the previous selection is replaced, not reported.
		const ControlResult replaced = run(QStringLiteral("note.select_where"), {{QStringLiteral("clip"), clip()},
			{QStringLiteral("filter"), QJsonObject{{QStringLiteral("key_min"), 100}}}});
		QVERIFY2(replaced.ok, qPrintable(replaced.errorMessage));
		QCOMPARE(replaced.result.value(QStringLiteral("previous")).toArray(), (QJsonArray{ids.at(0), ids.at(2)}));
		QVERIFY(replaced.result.value(QStringLiteral("selected")).toArray().isEmpty());
		QVERIFY(std::none_of(m_clip->notes().cbegin(), m_clip->notes().cend(), [](const Note* note) { return note->selected(); }));
	}
};

QTEST_MAIN(NoteShapeValidationTest)
#include "NoteShapeValidationTest.moc"
