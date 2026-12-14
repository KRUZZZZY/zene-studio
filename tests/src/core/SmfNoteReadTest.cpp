/*
 * SmfNoteReadTest.cpp - the SMF note reader's own regression file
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
/*! readSmfNotes() (SmfNoteRead.h) is pure - bytes in, notes or a refusal out - so each cluster that found a
 *  reader bug gets its own slot here without an engine, a file on disk or a clock. This is the reader's OWN
 *  file because ClipImportFileTest (the import path the reader serves) is at the 500-line cap every test file
 *  is held to:
 *    - new-p14-314: closing the oldest open note of a pitch must not shuffle the notes queued behind it.
 *    - new-p16-230: the end-of-track marker must be zero length and the last event of its track.
 *    - new-p14-313: a still-open note must count against the note cap like a closed one.
 *    - new-p14-315: a format 2 file's independent sequences must not be merged onto one timeline.
 *    - new-p14-316: a note whose start or end does not fit the engine's tick must be refused, not returned.
 *    - new-p15-215-port: a format 0 file holds ONE multi-channel track, so a format 0 header declaring more must
 *      be refused instead of merged onto the one timeline (ported from cluster new-p15-215).
 */

#include <QList>
#include <QtTest>

#include "AllocationProbe.h"
#include "SmfNoteRead.h"

using namespace lmms;

namespace
{

void be16(QByteArray& out, int value)
{
	out.append(static_cast<char>((value >> 8) & 0xFF));
	out.append(static_cast<char>(value & 0xFF));
}

void be32(QByteArray& out, quint32 value)
{
	be16(out, static_cast<int>(value >> 16));
	be16(out, static_cast<int>(value & 0xFFFF));
}

QByteArray smf(const QByteArray& trackBody, int division = 96, int format = 0, int tracks = 1)
{
	QByteArray out("MThd", 4);
	be32(out, 6);
	be16(out, format);
	be16(out, tracks);
	be16(out, division);
	out.append("MTrk", 4);
	be32(out, static_cast<quint32>(trackBody.size()));
	out.append(trackBody);
	return out;
}

//! \a value as SMF's variable-length quantity: seven bits per byte, most significant group first, the high bit set on
//! every byte but the last.
QByteArray vlq(quint32 value)
{
	int groups = 1;
	while (groups < 4 && (value >> (7 * groups)) != 0) { ++groups; }
	QByteArray out;
	for (int i = groups - 1; i >= 0; --i)
	{
		const quint32 group = (value >> (7 * i)) & 0x7F;
		out.append(static_cast<char>(group | (i > 0 ? 0x80 : 0)));
	}
	return out;
}

//! \a count note-ons of one key and no note-off, as one track: the notes close at the track's end.
QByteArray unclosedNotes(int count)
{
	QByteArray body;
	for (int i = 0; i < count; ++i) { body.append("\x00\x90\x3C\x40", 4); }
	body.append("\x00\xFF\x2F\x00", 4);
	return smf(body);
}

//! One file of \a format holding \a tracks track bodies in the order given: the header declares as many tracks
//! as there are chunks, at division 96.
QByteArray smfOfTracks(const QList<QByteArray>& tracks, int format)
{
	QByteArray out("MThd", 4);
	be32(out, 6);
	be16(out, format);
	be16(out, static_cast<int>(tracks.size()));
	be16(out, 96);
	for (const QByteArray& body : tracks)
	{
		out.append("MTrk", 4);
		be32(out, static_cast<quint32>(body.size()));
		out.append(body);
	}
	return out;
}

//! One note of \a key from tick 0 to tick 48, as one track body: 24 LMMS ticks at division 96.
QByteArray oneNote(int key)
{
	QByteArray body;
	body.append("\x00\x90", 2);          // note on at tick 0
	body.append(static_cast<char>(key));
	body.append("\x40", 1);              // velocity
	body.append("\x30\x80", 2);          // +48 file ticks: note off
	body.append(static_cast<char>(key));
	body.append("\x00", 1);
	body.append("\x00\xFF\x2F\x00", 4);  // end of track
	return body;
}

} // namespace

class SmfNoteReadTest : public QObject
{
	Q_OBJECT

private slots:
	void closingOverlappingNotesOfOnePitchDoesNotShiftTheQueue()
	{
		// FIFO pairing first: the second note opens while the first still sounds, so the first note-off
		// must close the OLDEST of the two - whatever the close itself costs the queue.
		QByteArray body;
		body.append("\x00\x90\x3C\x64", 4);  // C4 on, velocity 100, at file tick 0
		body.append("\x0A\x90\x3C\x40", 4);   // +10 ticks: C4 on, velocity 64, overlapping the first
		body.append("\x0A\x80\x3C\x00", 4);   // +10: C4 off -> closes the first note
		body.append("\x0A\x90\x3C\x50", 4);   // +10: C4 on, velocity 80
		body.append("\x0A\x80\x3C\x00", 4);   // +10: C4 off -> closes the second note
		body.append("\x00\xFF\x2F\x00", 4);   // end of track
		const interchange::SmfNoteRead read = interchange::readSmfNotes(smf(body));
		QVERIFY2(read.ok, qPrintable(read.error));
		QCOMPARE(static_cast<int>(read.notes.size()), 3);
		// division 96 -> 48 ticks a quarter, so 10 file ticks are 5 LMMS ticks; the first note closes at
		// file tick 20 (10 LMMS ticks), the second and last are ended by the track's end at 40.
		QCOMPARE(read.notes[0].velocity, 100);
		QCOMPARE(read.notes[0].start, 0LL);
		QCOMPARE(read.notes[0].length, 10LL);
		QCOMPARE(read.notes[1].velocity, 64);
		QCOMPARE(read.notes[1].start, 5LL);
		QCOMPARE(read.notes[1].length, 15LL);
		QCOMPARE(read.notes[2].velocity, 80);
		QCOMPARE(read.notes[2].start, 15LL);
		QCOMPARE(read.notes[2].length, 5LL);
		QCOMPARE(read.endTick, 20LL);

		// The shape behind new-p14-314: 4000 notes of one pitch open at once, then every one of them
		// closed, each close at the FRONT of the queue its siblings are queued behind. What must stay
		// small is the count of queue element moves that costs (smfNoteQueueShiftCount(), a count and
		// never a clock): a queue that shuffles its whole tail per close moves every note behind the
		// closed one - millions of moves here - and reading such a track becomes quadratic.
		const int overlap = 4000;
		QByteArray deep;
		for (int i = 0; i < overlap; ++i) { deep.append("\x00\x90\x3C\x40", 4); }
		for (int i = 0; i < overlap; ++i) { deep.append("\x00\x80\x3C\x00", 4); }
		deep.append("\x00\xFF\x2F\x00", 4);
		const long long before = interchange::smfNoteQueueShiftCount();
		const interchange::SmfNoteRead many = interchange::readSmfNotes(smf(deep));
		const long long shifts = interchange::smfNoteQueueShiftCount() - before;
		QVERIFY2(many.ok, qPrintable(many.error));
		QCOMPARE(static_cast<int>(many.notes.size()), overlap);
		QVERIFY2(shifts <= 2LL * overlap, qPrintable(QStringLiteral(
			"closing %1 overlapping notes of one pitch moved %2 queue elements; the linear bound is %3")
			.arg(overlap).arg(shifts).arg(2LL * overlap)));
	}

	void anEndOfTrackEventMustBeZeroLengthAndTheLastEventOfItsTrack()
	{
		// A note behind the end-of-track marker (new-p16-230): the marker ends its track, so an event
		// past it belongs to no track the file can claim to hold - such a file is refused whole, not
		// silently read up to its marker.
		QByteArray afterMarker;
		afterMarker.append("\x00\x90\x3C\x40", 4);
		afterMarker.append("\x10\x80\x3C\x00", 4);
		afterMarker.append("\x00\xFF\x2F\x00", 4);  // end of track
		afterMarker.append("\x00\x90\x3C\x50", 4);  // a note past the marker
		const interchange::SmfNoteRead past = interchange::readSmfNotes(smf(afterMarker));
		QVERIFY2(!past.ok, "a note lying past the end-of-track marker was read");
		QVERIFY2(!past.error.isEmpty(), "the refusal of a note past the marker names no reason");

		// The marker is a meta event like any other: its length must be zero, so a marker carrying a
		// payload is malformed, not a marker.
		QByteArray longMarker;
		longMarker.append("\x00\x90\x3C\x40", 4);
		longMarker.append("\x10\x80\x3C\x00", 4);
		longMarker.append("\x00\xFF\x2F\x01\x00", 5);  // end of track with one payload byte
		QVERIFY2(!interchange::readSmfNotes(smf(longMarker)).ok, "an end-of-track marker with a payload was read");

		// A well-formed file is unaffected: one note, closed by its marker at the track's end.
		QByteArray good;
		good.append("\x00\x90\x3C\x40", 4);
		good.append("\x30\x80\x3C\x00", 4);  // +48 file ticks
		good.append("\x00\xFF\x2F\x00", 4);
		const interchange::SmfNoteRead read = interchange::readSmfNotes(smf(good));
		QVERIFY2(read.ok, qPrintable(read.error));
		QCOMPARE(static_cast<int>(read.notes.size()), 1);
		QCOMPARE(read.notes[0].start, 0LL);
		QCOMPARE(read.notes[0].length, 24LL);  // 48 file ticks at division 96
	}

	void openNotesAreCountedAgainstTheNoteCapBeforeTheyAreMaterialised()
	{
		// The note cap (SmfNoteMaxCount) bounds what one file can make the reader hold. Notes still open
		// at a track's end only reach the output list when the track closes them, so counting only what
		// was CLOSED let a file of unclosed note-ons hold a queue as deep as the cap and then some, and
		// was refused only after every one of them was materialised. The over-cap file and the at-cap
		// file differ by one note; the reader must refuse the first before paying the allocations the
		// second pays to hold its notes, so the allocation counts (never a clock) must clearly differ.
		const QByteArray atCap = unclosedNotes(interchange::SmfNoteMaxCount);
		const QByteArray overCap = unclosedNotes(interchange::SmfNoteMaxCount + 1);

		lmms::test::resetAllocationCount();
		lmms::test::tlCountAllocations = true;
		const interchange::SmfNoteRead over = interchange::readSmfNotes(overCap);
		lmms::test::tlCountAllocations = false;
		const auto overAllocs = lmms::test::tlAllocationCount;

		lmms::test::resetAllocationCount();
		lmms::test::tlCountAllocations = true;
		const interchange::SmfNoteRead cap = interchange::readSmfNotes(atCap);
		lmms::test::tlCountAllocations = false;
		const auto capAllocs = lmms::test::tlAllocationCount;

		QVERIFY2(!over.ok, qPrintable(over.error));
		QVERIFY2(cap.ok, qPrintable(cap.error));
		QCOMPARE(static_cast<int>(cap.notes.size()), interchange::SmfNoteMaxCount);
		constexpr std::uint64_t Noise = 6;  // the real difference is a full output list's own growth
		QVERIFY2(overAllocs + Noise < capAllocs, qPrintable(QStringLiteral(
			"reading the cap plus one allocated %1 times, against %2 for exactly the cap: the still-open notes were counted only after they were materialised")
			.arg(overAllocs).arg(capAllocs)));
	}

	void aNotePastTheEnginesTickRangeIsRefused()
	{
		// new-p14-316: division 1 makes one file tick 48 LMMS ticks, so the largest delta the format allows
		// (0x0FFFFFFF) converts to 12,884,901,840 - past the 32-bit tick the arranger holds a position in.
		// The reader answered ok and left the narrowing to whoever placed the note.
		QByteArray far;
		far.append(vlq(0x0FFFFFFF));        // the note-on comes this many file ticks in
		far.append("\x90\x3C\x40", 3);      // C4 on
		far.append("\x00\x80\x3C\x00", 4);  // C4 off at the same file tick
		far.append("\x00\xFF\x2F\x00", 4);  // end of track
		const interchange::SmfNoteRead past = interchange::readSmfNotes(smf(far, 1));
		QVERIFY2(!past.ok, "a note starting at 12,884,901,840 LMMS ticks was read as a success");
		QVERIFY2(!past.error.isEmpty(), "the refusal of a note past the engine's tick range names no reason");
		QVERIFY2(past.notes.empty(), "a refused file still handed its notes back");

		// The END of a note is a tick the arranger holds too, and a still-open note is closed at its track's
		// end: 44,739,242 file ticks at division 1 are 2,147,483,616 LMMS ticks, inside int32, and the note
		// runs to the end-of-track marker one file tick later - 2,147,483,664. The start fits and the end does
		// not, so it is the end that has to refuse this one.
		QByteArray endsPast;
		endsPast.append(vlq(44739242));
		endsPast.append("\x90\x3C\x40", 3);      // C4 on
		endsPast.append("\x01\xFF\x2F\x00", 4);  // +1 file tick: end of track, which closes the note
		const interchange::SmfNoteRead endsFar = interchange::readSmfNotes(smf(endsPast, 1));
		QVERIFY2(!endsFar.ok, "a note ending at 2,147,483,664 LMMS ticks was read as a success");
		QVERIFY2(!endsFar.error.isEmpty(), "the refusal of a note ending past the engine's tick range names no reason");

		// Nothing legible is refused for being far into its FILE: the same 0x0FFFFFFF delta at division 480 is
		// 26,843,546 LMMS ticks, a position the arranger holds, and the note reads exactly.
		QByteArray big;
		big.append(vlq(0x0FFFFFFF));
		big.append("\x90\x3C\x40", 3);
		big.append("\x00\xFF\x2F\x00", 4);
		const interchange::SmfNoteRead fine = interchange::readSmfNotes(smf(big, 480));
		QVERIFY2(fine.ok, qPrintable(fine.error));
		QCOMPARE(static_cast<int>(fine.notes.size()), 1);
		QCOMPARE(fine.notes[0].start, 26843546LL);
		QCOMPARE(fine.endTick, 26843547LL);
	}

	void formatTwoSequencesAreRefusedRatherThanMergedOntoOneTimeline()
	{
		// new-p14-315: a format 2 file is a set of INDEPENDENT sequences, each with its own tick
		// origin - they do not play together. The reader places every track of a file on one
		// timeline, so two sequences that both begin at tick 0 came back as two notes sounding
		// together: a chord the file never played. Such a file has no single timeline to read.
		const QList<QByteArray> sequences{oneNote(60), oneNote(64)};
		const interchange::SmfNoteRead independent = interchange::readSmfNotes(smfOfTracks(sequences, 2));
		QVERIFY2(!independent.ok, "a format 2 file's independent sequences were merged onto one timeline");
		QVERIFY2(!independent.error.isEmpty(), "the refusal of a format 2 file names no reason");
		QVERIFY2(independent.error.contains(QStringLiteral("format 2")), qPrintable(independent.error));
		QVERIFY2(independent.notes.empty(), "a refused format 2 file still handed back notes");

		// The control: the same two tracks in format 1 DO share a tick origin - that is the format
		// whose tracks the reader merges - so they still read as two notes at tick 0.
		const interchange::SmfNoteRead merged = interchange::readSmfNotes(smfOfTracks(sequences, 1));
		QVERIFY2(merged.ok, qPrintable(merged.error));
		QCOMPARE(static_cast<int>(merged.notes.size()), 2);
		QCOMPARE(merged.notes[0].key, 60);
		QCOMPARE(merged.notes[0].start, 0LL);
		QCOMPARE(merged.notes[0].length, 24LL);
		QCOMPARE(merged.notes[1].key, 64);
		QCOMPARE(merged.notes[1].start, 0LL);
		QCOMPARE(merged.endTick, 24LL);
	}

	void aFormatZeroFileMustHoldExactlyOneTrack()
	{
		// new-p15-215-port: format 0 exists for ONE multi-channel track - every channel's events in a
		// single track - so a format 0 header declaring two tracks describes a structure the format
		// does not define. Both tracks were read and merged onto one timeline anyway, which
		// reported a chord the file never played. Such a file is refused in the header, before any
		// track is read.
		const QList<QByteArray> twoTracks{oneNote(60), oneNote(64)};
		const interchange::SmfNoteRead malformed = interchange::readSmfNotes(smfOfTracks(twoTracks, 0));
		QVERIFY2(!malformed.ok, "a format 0 file declaring two tracks was accepted and its tracks merged");
		QVERIFY2(!malformed.error.isEmpty(), "the refusal of a two-track format 0 file names no reason");
		QVERIFY2(malformed.error.contains(QStringLiteral("format 0")), qPrintable(malformed.error));
		QVERIFY2(malformed.notes.empty(), "a refused format 0 file still handed back notes");

		// The same two tracks are legitimate in format 1, whose tracks share a tick origin and are
		// merged by design: the refusal is the format 0 header's track count, not the number of MTrk
		// chunks a file may carry.
		const interchange::SmfNoteRead merged = interchange::readSmfNotes(smfOfTracks(twoTracks, 1));
		QVERIFY2(merged.ok, qPrintable(merged.error));
		QCOMPARE(static_cast<int>(merged.notes.size()), 2);

		// And a well-formed format 0 file, one track, still reads exactly as before.
		const interchange::SmfNoteRead single = interchange::readSmfNotes(smf(oneNote(60)));
		QVERIFY2(single.ok, qPrintable(single.error));
		QCOMPARE(static_cast<int>(single.notes.size()), 1);
		QCOMPARE(single.notes[0].key, 60);
		QCOMPARE(single.notes[0].length, 24LL);
	}
};

QTEST_GUILESS_MAIN(SmfNoteReadTest)
#include "SmfNoteReadTest.moc"
