/*
 * SmfInterchangeRoundTripTest.cpp - the Standard MIDI File round trip that reads
 *                                   the FILE back and compares the MAP.
 *
 * Feature row 33 of docs/FEATURE-LIST-0.3.0.md. This is the proof the feature
 * list names explicitly: a map with tempo AND metre changes is exported, the
 * session's map is cleared, the FILE is imported, and what is then compared is
 * the MAP - event for event and as sampled step functions - against an oracle
 * built from what the test authored. The file's hash is reported by the export
 * and is deliberately NOT the comparison.
 *
 * Four claims, each measured:
 *
 *  1. THE ROUND TRIP: export -> read the file back -> clear the map -> import ->
 *     compare (a) the events on the wire, (b) the engine's own TempoMap object,
 *     (c) `Song::tempoAtTick` and the map's metre at every event tick and its
 *     neighbours, against the oracle.
 *  2. THE TICK-0 SEED: a map whose first event is later than tick 0 exports the
 *     step in force at tick 0, and importing that file leaves every sampled
 *     tempo and metre UNCHANGED - the seed says what the engine already
 *     answered, because an SMF has no global tempo before its first event.
 *  3. ONE UNDO: `control.undo` after an import restores the map that was there
 *     before it, because the tempo map is not inside the Song's checkpoint.
 *  4. A FOREIGN DIVISION (96 and 1000 ppq) is scaled onto LMMS'
 *     48-ticks-per-quarter grid with the rounded events reported, and a file
 *     that needs more ticks than the map holds is REFUSED rather than
 *     truncated.
 *
 * The other half - the surface, the file's own bytes and the typed refusals - is
 * tests/src/core/SmfInterchangeTest.cpp. Both are registered ctests and both
 * share tests/src/core/SmfInterchangeTestSupport.h.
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

#include <QtTest>

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QTemporaryDir>

#include <vector>

#include "ControlRegistry.h"
#include "Engine.h"
#include "ProjectJournal.h"
#include "Song.h"
#include "TempoMap.h"
#include "TimePos.h"

#include "SmfInterchangeTestSupport.h"

using namespace lmms;
using namespace smfsupport;

namespace
{

//! One event, field by field: an equality failure that prints only "FALSE" says
//! nothing about WHICH half of WHICH event drifted, and every field here is a
//! candidate for a writer/reader disagreement.
QString eventText(const TempoMapEvent& event)
{
	return QStringLiteral("{tick %1, has_tempo %2, bpm %3, has_signature %4, %5/%6}")
		.arg(static_cast<qint64>(event.tick)).arg(event.hasTempo).arg(event.tempo)
		.arg(event.hasTimeSignature).arg(event.numerator).arg(event.denominator);
}

//! The first event the two maps disagree on - or the ACTIVE flag, when every
//! event agrees. The failure message of the claim at the end of this file.
QString firstDifference(const TempoMap& live, const TempoMap& rebuilt)
{
	const std::span<const TempoMapEvent> authored = live.all();
	const std::span<const TempoMapEvent> other = rebuilt.all();
	if (authored.size() != other.size())
	{
		return QStringLiteral("the maps hold %1 and %2 events")
			.arg(static_cast<int>(authored.size())).arg(static_cast<int>(other.size()));
	}
	for (std::size_t i = 0; i < authored.size(); ++i)
	{
		if (!(authored[i] == other[i]))
		{
			return QStringLiteral("event %1: live %2 vs rebuilt %3")
				.arg(static_cast<int>(i)).arg(eventText(authored[i]), eventText(other[i]));
		}
	}
	return QStringLiteral("every event is equal, so the maps differ in active (%1 vs %2)")
		.arg(live.active()).arg(rebuilt.active());
}

//! A one-track file whose delta times accumulate PAST 2^32: seventeen maximum
//! four-byte deltas (0x0FFFFFFF each, 4,563,402,735 file ticks) and then the
//! tempo event that sits at the end of them. The reader used to accumulate in a
//! quint32, so that event was imported at 268,435,439 - near the very start of
//! the file, and 4,294,967,296 ticks before where the file put it.
QByteArray longTrackFile()
{
	QByteArray body;
	for (int index = 0; index < 17; index++)
	{
		appendVlq(body, 0x0FFFFFFF);
		// A note-off takes TWO data bytes (note, velocity); with one the walk
		// eats the next delta's first byte and the file is refused for an
		// unrelated reason.
		body.append(static_cast<char>(0x90));  // a note-off: skipped, not a conductor event
		body.append(static_cast<char>(0x3C));
		body.append(static_cast<char>(0x00));
	}
	appendVlq(body, 0);
	appendMeta(body, 0x51, QByteArray("\x07\xA1\x20", 3));  // 120 bpm at that tick
	return smfFileWithBody(body + bodyEndingWithEndOfTrack());
}

//! A one-track file whose track chunk ends IMMEDIATELY after a conductor event,
//! with no `FF 2F 00` behind it. The chunk length says where the track ends, so
//! the walk simply runs out of events and returns; nothing in it recorded that
//! the one event every track owes the format never arrived.
QByteArray trackWithoutEndOfTrack()
{
	QByteArray body;
	appendVlq(body, 0);
	appendMeta(body, 0x51, QByteArray("\x07\xA1\x20", 3));  // 120 bpm, and then nothing
	return smfFileWithBody(body);
}

//! A second MTrk chunk around \a body. plainFile() and smfFileWithBody() both
//! build a file with exactly one, and a claim about a header that declares and
//! carries two tracks needs a second one.
QByteArray trackChunk(const QByteArray& body)
{
	QByteArray chunk("MTrk", 4);
	const quint32 length = static_cast<quint32>(body.size());
	for (int shift : {24, 16, 8, 0}) { chunk.append(static_cast<char>((length >> shift) & 0xFF)); }
	return chunk + body;
}

//! A file carrying TWO tracks under the header's \a format: the first is
//! plainFile()'s own (4/4 and 120 bpm at tick 0), the second carries 90 bpm at
//! file tick 1920 (LMMS tick 192) and nothing else. Only a format that allows
//! more than one track describes it, which is what the cases below measure.
QByteArray twoTrackFile(int format)
{
	QByteArray bytes = plainFile(480, {{0, 120, 4, 4}});
	bytes[8] = static_cast<char>((format >> 8) & 0xFF);
	bytes[9] = static_cast<char>(format & 0xFF);
	bytes[10] = static_cast<char>(0x00);
	bytes[11] = static_cast<char>(0x02);  // the two tracks the file carries

	QByteArray second;
	appendVlq(second, 1920);
	appendMeta(second, 0x51, QByteArray("\x0A\x2C\x2B", 3));  // 666667 us: 90 bpm
	second.append(bodyEndingWithEndOfTrack());
	return bytes + trackChunk(second);
}

} // namespace

class SmfInterchangeRoundTripTest : public QObject
{
	Q_OBJECT
private slots:

	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
		QVERIFY(m_directory.isValid());
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! Every test starts from a project the map has never touched.
	void init()
	{
		Engine::getSong()->clearProject();
		Engine::projectJournal()->clearJournal();
		ControlRegistry::instance()->clearTransactions();
	}

	//! Claim 1: the required proof.
	void theRoundTripComparesTheMapAndNotTheHash()
	{
		const std::vector<PlainEvent> authored = {
			{0, 140, 4, 4},
			{3840, 0, 3, 4},     // LMMS tick 384: metre only
			{7680, 90, 0, 0},    // LMMS tick 768: tempo only
			{13440, 180, 7, 8}}; // LMMS tick 1344: both
		for (const PlainEvent& event : authored)
		{
			QJsonObject args{{QStringLiteral("tick"), static_cast<qint64>(event.lmmsTick())}};
			if (event.bpm > 0) { args.insert(QStringLiteral("bpm"), event.bpm); }
			if (event.numerator > 0)
			{
				args.insert(QStringLiteral("numerator"), event.numerator);
				args.insert(QStringLiteral("denominator"), event.denominator);
			}
			QVERIFY(run(QStringLiteral("transport.tempo_map_add"), args).ok);
		}
		const QJsonArray authoredState = mapEvents();
		QCOMPARE(authoredState.size(), 4);

		const QString file = path(m_directory, QStringLiteral("round-trip.mid"));
		const QJsonObject exported = run(QStringLiteral("interchange.smf_export"),
			{{QStringLiteral("path"), file}}).result;
		QCOMPARE(exported.value(QStringLiteral("seed_events")).toInt(), 0);
		QCOMPARE(exported.value(QStringLiteral("sha256")).toString().size(), 64);
		QCOMPARE(exported.value(QStringLiteral("event_count")).toInt(), 4);
		QCOMPARE(exported.value(QStringLiteral("last_tick")).toInt(), 1344);

		// (a) READ THE FILE BACK: the file's own conductor events, in LMMS
		// ticks, with no session state involved.
		const QJsonObject read = run(QStringLiteral("interchange.smf_read"),
			{{QStringLiteral("path"), file}}).result;
		QCOMPARE(read.value(QStringLiteral("format")).toInt(), 1);
		QCOMPARE(read.value(QStringLiteral("ticks_per_quarter")).toInt(), 480);
		QCOMPARE(read.value(QStringLiteral("rounded_events")).toInt(), 0);
		QCOMPARE(read.value(QStringLiteral("superseded_events")).toInt(), 0);
		QCOMPARE(read.value(QStringLiteral("capacity_events")).toInt(), 0);
		QCOMPARE(read.value(QStringLiteral("importable")).toBool(), true);
		QCOMPARE(read.value(QStringLiteral("event_count")).toVariant().toLongLong(), 4LL);
		QCOMPARE(digest(read.value(QStringLiteral("events")).toArray()), digest(authoredState));

		// (b) THE MAP: clear the session's map, import the file, compare the map
		// - not the file, not its hash.
		QVERIFY(run(QStringLiteral("transport.tempo_map_clear")).ok);
		QCOMPARE(mapEvents().size(), 0);
		const QJsonObject imported = run(QStringLiteral("interchange.smf_import"),
			{{QStringLiteral("path"), file}}).result;
		QCOMPARE(imported.value(QStringLiteral("active")).toBool(), true);
		QCOMPARE(digest(mapEvents()), digest(authoredState));

		// ... and the engine's OWN object, not just its JSON view.
		TempoMap rebuilt;
		for (const QJsonValue& value : authoredState)
		{
			const QJsonObject entry = value.toObject();
			TempoMapEvent event;
			event.tick = static_cast<tick_t>(
				entry.value(QStringLiteral("tick")).toVariant().toLongLong());
			event.hasTempo = entry.value(QStringLiteral("has_tempo")).toBool();
			event.tempo = entry.value(QStringLiteral("bpm")).toInt();
			event.hasTimeSignature = entry.value(QStringLiteral("has_time_signature")).toBool();
			event.numerator = entry.value(QStringLiteral("numerator")).toInt();
			event.denominator = entry.value(QStringLiteral("denominator")).toInt();
			QVERIFY(rebuilt.addEvent(event));
		}
		rebuilt.setActive(true);
		QVERIFY2(Engine::getSong()->tempoMap().map() == rebuilt,
			qPrintable(firstDifference(Engine::getSong()->tempoMap().map(), rebuilt)));

		// (c) Both step functions, on and around every event tick, against the
		// oracle that reads the AUTHORED events.
		const int globalTempo = static_cast<int>(Engine::getSong()->getTempo());
		const QString globalMeter = QStringLiteral("%1/%2")
			.arg(Engine::getSong()->getTimeSigModel().numeratorModel().value())
			.arg(Engine::getSong()->getTimeSigModel().denominatorModel().value());
		for (tick_t tick : {static_cast<tick_t>(0), static_cast<tick_t>(1),
				static_cast<tick_t>(383), static_cast<tick_t>(384), static_cast<tick_t>(385),
				static_cast<tick_t>(767), static_cast<tick_t>(768), static_cast<tick_t>(769),
				static_cast<tick_t>(1343), static_cast<tick_t>(1344), static_cast<tick_t>(1345),
				static_cast<tick_t>(1920), static_cast<tick_t>(10000)})
		{
			QCOMPARE(Engine::getSong()->tempoAtTick(tick),
				oracleTempoAt(authored, globalTempo, tick));
			QCOMPARE(meterAt(tick), oracleMeterAt(authored, globalMeter, tick));
		}
	}

	//! Claim 2: the tick-0 seed keeps a session's meaning.
	void aMapWithoutATickZeroEventIsSeeded()
	{
		QVERIFY(run(QStringLiteral("transport.tempo_map_add"),
			{{QStringLiteral("tick"), 384}, {QStringLiteral("bpm"), 90},
				{QStringLiteral("numerator"), 3}, {QStringLiteral("denominator"), 4}}).ok);

		// What the session answers BEFORE the export.
		Song* song = Engine::getSong();
		const int globalTempo = static_cast<int>(song->getTempo());
		std::vector<QPair<tick_t, int>> beforeTempo;
		std::vector<QPair<tick_t, QString>> beforeMeter;
		for (tick_t tick : {static_cast<tick_t>(0), static_cast<tick_t>(100),
				static_cast<tick_t>(383), static_cast<tick_t>(384), static_cast<tick_t>(1000)})
		{
			beforeTempo.push_back({tick, song->tempoAtTick(tick)});
			beforeMeter.push_back({tick, meterAt(tick)});
		}

		const QString file = path(m_directory, QStringLiteral("seeded.mid"));
		const QJsonObject exported = run(QStringLiteral("interchange.smf_export"),
			{{QStringLiteral("path"), file}}).result;
		// Both halves are seeded: the map names neither at tick 0.
		QCOMPARE(exported.value(QStringLiteral("seed_events")).toInt(), 2);
		QCOMPARE(exported.value(QStringLiteral("first_tick")).toInt(), 0);
		QCOMPARE(exported.value(QStringLiteral("event_count")).toInt(), 2);

		const QJsonObject read = run(QStringLiteral("interchange.smf_read"),
			{{QStringLiteral("path"), file}}).result;
		QCOMPARE(read.value(QStringLiteral("event_count")).toVariant().toLongLong(), 2LL);
		const QJsonObject seed = read.value(QStringLiteral("events")).toArray().at(0).toObject();
		QCOMPARE(seed.value(QStringLiteral("tick")).toVariant().toLongLong(), 0LL);
		QCOMPARE(seed.value(QStringLiteral("bpm")).toInt(), globalTempo);
		QCOMPARE(seed.value(QStringLiteral("has_time_signature")).toBool(), true);

		// Import it: every sampled answer must be the one the session gave
		// before, with the tick-0 event doing the work the global values did.
		QVERIFY(run(QStringLiteral("interchange.smf_import"),
			{{QStringLiteral("path"), file}}).ok);
		for (const QPair<tick_t, int>& sample : beforeTempo)
		{
			QCOMPARE(song->tempoAtTick(sample.first), sample.second);
		}
		for (const QPair<tick_t, QString>& sample : beforeMeter)
		{
			QCOMPARE(meterAt(sample.first), sample.second);
		}
	}

	//! Claim 3: the map captured before an import comes back on control.undo.
	void importIsOneUndoStep()
	{
		// The map the file will carry.
		QVERIFY(run(QStringLiteral("transport.tempo_map_add"),
			{{QStringLiteral("tick"), 0}, {QStringLiteral("bpm"), 90},
				{QStringLiteral("numerator"), 5}, {QStringLiteral("denominator"), 4}}).ok);
		const QString file = path(m_directory, QStringLiteral("undo.mid"));
		QVERIFY(run(QStringLiteral("interchange.smf_export"),
			{{QStringLiteral("path"), file}}).ok);
		const QJsonArray fromFile = mapEvents();
		QCOMPARE(fromFile.size(), 1);

		// A DIFFERENT map is what the session holds when the import lands.
		QVERIFY(run(QStringLiteral("transport.tempo_map_clear")).ok);
		QVERIFY(run(QStringLiteral("transport.tempo_map_add"),
			{{QStringLiteral("tick"), 192}, {QStringLiteral("bpm"), 140}}).ok);
		const QJsonArray before = mapEvents();
		QVERIFY(!digest(before).isEmpty());

		QVERIFY(run(QStringLiteral("interchange.smf_import"),
			{{QStringLiteral("path"), file}}).ok);
		QCOMPARE(digest(mapEvents()), digest(fromFile));

		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(digest(mapEvents()), digest(before));
	}

	//! Claim 4: a foreign division, and a file the map cannot hold.
	void aForeignDivisionIsScaledOntoTheLmmsGrid()
	{
		const QString exact = path(m_directory, QStringLiteral("ppq96.mid"));
		QVERIFY(writeFile(exact, plainFile(96, {{96, 90, 6, 8}})));  // one quarter note in
		const QJsonObject exactRead = run(QStringLiteral("interchange.smf_read"),
			{{QStringLiteral("path"), exact}}).result;
		QCOMPARE(exactRead.value(QStringLiteral("ticks_per_quarter")).toInt(), 96);
		QCOMPARE(exactRead.value(QStringLiteral("rounded_events")).toInt(), 0);
		QCOMPARE(exactRead.value(QStringLiteral("event_count")).toVariant().toLongLong(), 1LL);
		const QJsonObject exactEvent =
			exactRead.value(QStringLiteral("events")).toArray().at(0).toObject();
		QCOMPARE(exactEvent.value(QStringLiteral("tick")).toVariant().toLongLong(), 48LL);
		QCOMPARE(exactEvent.value(QStringLiteral("bpm")).toInt(), 90);
		QCOMPARE(exactEvent.value(QStringLiteral("numerator")).toInt(), 6);
		QCOMPARE(exactEvent.value(QStringLiteral("denominator")).toInt(), 8);

		// 1000 ppq: 1 tick in is 0.048 of a LMMS tick, so it rounds to tick 0
		// and the report SAYS it rounded rather than hiding it.
		const QString rounded = path(m_directory, QStringLiteral("ppq1000.mid"));
		QVERIFY(writeFile(rounded, plainFile(1000, {{1, 120, 0, 0}})));
		const QJsonObject roundedRead = run(QStringLiteral("interchange.smf_read"),
			{{QStringLiteral("path"), rounded}}).result;
		QCOMPARE(roundedRead.value(QStringLiteral("ticks_per_quarter")).toInt(), 1000);
		QCOMPARE(roundedRead.value(QStringLiteral("rounded_events")).toInt(), 1);
		QCOMPARE(roundedRead.value(QStringLiteral("events")).toArray().at(0).toObject()
			.value(QStringLiteral("tick")).toVariant().toLongLong(), 0LL);

		// A file needing more ticks than the map holds is reported as such
		// (capacity_events, importable false) and is NOT truncated into the map.
		std::vector<PlainEvent> many;
		for (int index = 0; index <= TempoMap::MaxEvents; index++)
		{
			many.push_back({static_cast<quint32>(index) * 480, 60 + index % 10, 0, 0});
		}
		const QString beyond = path(m_directory, QStringLiteral("beyond-capacity.mid"));
		QVERIFY(writeFile(beyond, plainFile(480, many)));
		const QJsonObject beyondRead = run(QStringLiteral("interchange.smf_read"),
			{{QStringLiteral("path"), beyond}}).result;
		QCOMPARE(beyondRead.value(QStringLiteral("event_count")).toVariant().toLongLong(),
			static_cast<qint64>(TempoMap::MaxEvents + 1));
		QCOMPARE(beyondRead.value(QStringLiteral("capacity_events")).toInt(), 1);
		QCOMPARE(beyondRead.value(QStringLiteral("importable")).toBool(), false);

		QVERIFY(run(QStringLiteral("transport.tempo_map_add"),
			{{QStringLiteral("tick"), 0}, {QStringLiteral("bpm"), 90}}).ok);
		const QJsonArray before = mapEvents();
		const ControlResult refused = run(QStringLiteral("interchange.smf_import"),
			{{QStringLiteral("path"), beyond}});
		QVERIFY2(!refused.ok, "the import of a file the map cannot hold was accepted");
		QCOMPARE(refused.errorKind, ControlErrorKind::Refused);
		QCOMPARE(digest(mapEvents()), digest(before));  // a refusal writes nothing
	}

	//! A zero numerator cannot name a number of beats per bar and is refused
	//! before it becomes a candidate time-signature event.
	void aZeroMeterNumeratorIsRefused()
	{
		QByteArray bytes = plainFile(480, {{0, 120, 4, 4}});
		const int signatureAt = bytes.indexOf(QByteArrayLiteral("\xFF\x58\x04"));
		QVERIFY(signatureAt > 0);
		// nn is payload byte 0: FF 58 04 nn dd cc bb.
		const int numeratorAt = signatureAt + 3;
		QCOMPARE(static_cast<int>(static_cast<unsigned char>(bytes[numeratorAt])), 4);
		bytes[numeratorAt] = 0;
		const QString file = path(m_directory, QStringLiteral("zero-numerator.mid"));
		QVERIFY(writeFile(file, bytes));

		const ControlResult read = run(QStringLiteral("interchange.smf_read"),
			{{QStringLiteral("path"), file}});
		QVERIFY2(!read.ok, "a time signature with zero beats per bar was accepted");
		QCOMPARE(read.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY2(read.errorMessage.contains(QStringLiteral("time signature")),
			qPrintable(read.errorMessage));

		const ControlResult imported = run(QStringLiteral("interchange.smf_import"),
			{{QStringLiteral("path"), file}});
		QVERIFY(!imported.ok);
		QCOMPARE(digest(mapEvents()), QString());
	}

	//! A dd this engine cannot hold is refused, not turned into a different
	//! metre. dd is log2(denominator) and the map holds a power of two up to 32,
	//! so dd is 0..5; masking the byte with 0x1F turned 32 into 0 - a silent 4/1
	//! that the map happily accepts - and let 31 shift into the sign bit, which
	//! is undefined. Both are refused with a reason, and nothing is imported.
	void aMeterExponentTheEngineCannotHoldIsRefused()
	{
		QByteArray bytes = plainFile(480, {{0, 120, 4, 4}});
		const int signatureAt = bytes.indexOf(QByteArrayLiteral("\xFF\x58\x04"));
		QVERIFY(signatureAt > 0);
		// dd is payload byte 1: FF 58 04 nn dd cc bb.
		const int exponentAt = signatureAt + 4;
		QCOMPARE(static_cast<int>(static_cast<unsigned char>(bytes[exponentAt])), 2);

		for (const unsigned char exponent : {static_cast<unsigned char>(32),
				static_cast<unsigned char>(6), static_cast<unsigned char>(31)})
		{
			bytes[exponentAt] = static_cast<char>(exponent);
			const QString file = path(m_directory,
				QStringLiteral("bad-dd-%1.mid").arg(exponent));
			QVERIFY(writeFile(file, bytes));
			const ControlResult read = run(QStringLiteral("interchange.smf_read"),
				{{QStringLiteral("path"), file}});
			QVERIFY2(!read.ok,
				qPrintable(QStringLiteral("dd %1 was accepted").arg(exponent)));
			QCOMPARE(read.errorKind, ControlErrorKind::InvalidArgs);
			QVERIFY2(read.errorMessage.contains(QStringLiteral("time signature")),
				qPrintable(read.errorMessage));
			const ControlResult imported = run(QStringLiteral("interchange.smf_import"),
				{{QStringLiteral("path"), file}});
			QVERIFY(!imported.ok);
			QCOMPARE(digest(mapEvents()), QString());  // a refusal imports nothing
		}

		// The control: dd 2 is a denominator of 4, and it reads back.
		bytes[exponentAt] = static_cast<char>(2);
		const QString good = path(m_directory, QStringLiteral("good-dd.mid"));
		QVERIFY(writeFile(good, bytes));
		QVERIFY2(run(QStringLiteral("interchange.smf_import"),
			{{QStringLiteral("path"), good}}).ok, "dd 2 is a metre the engine holds");
		QCOMPARE(mapEvents().at(0).toObject().value(QStringLiteral("denominator")).toInt(), 4);
	}

	//! An end-of-track event ends the track: the format gives it a length of
	//! zero and puts nothing after it. The reader accepted a payload on it and
	//! returned from the track at once, so bytes the file carried after its
	//! declared end were never looked at and the track was called valid.
	void aMalformedEndOfTrackIsRefused()
	{
		// (a) EOT with a payload: length 1, one byte after it.
		QByteArray withPayload;
		appendVlq(withPayload, 0);
		appendMeta(withPayload, 0x2F, QByteArrayLiteral("\x00"));
		const QString fat = path(m_directory, QStringLiteral("fat-eot.mid"));
		QVERIFY(writeFile(fat, smfFileWithBody(withPayload)));
		const ControlResult fatRead = run(QStringLiteral("interchange.smf_read"),
			{{QStringLiteral("path"), fat}});
		QVERIFY2(!fatRead.ok, "an end-of-track event with a payload was accepted");
		QCOMPARE(fatRead.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY2(fatRead.errorMessage.contains(QStringLiteral("end-of-track")),
			qPrintable(fatRead.errorMessage));

		// (b) A well-formed EOT with a whole further event behind it: the track
		// does not end where the track's first end-of-track says it does.
		QByteArray withTrailer = bodyEndingWithEndOfTrack();
		appendVlq(withTrailer, 0);
		appendMeta(withTrailer, 0x51, QByteArray("\x07\xA1\x20", 3));
		const QString trailing = path(m_directory, QStringLiteral("trailing-after-eot.mid"));
		QVERIFY(writeFile(trailing, smfFileWithBody(withTrailer)));
		const ControlResult trailingRead = run(QStringLiteral("interchange.smf_read"),
			{{QStringLiteral("path"), trailing}});
		QVERIFY2(!trailingRead.ok, "a track continuing past its end-of-track was accepted");
		QCOMPARE(trailingRead.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY2(trailingRead.errorMessage.contains(QStringLiteral("end-of-track")),
			qPrintable(trailingRead.errorMessage));

		// The control: the same body without the trailer is a valid file.
		const QString exact = path(m_directory, QStringLiteral("exact-eot.mid"));
		QVERIFY(writeFile(exact, smfFileWithBody(bodyEndingWithEndOfTrack())));
		QVERIFY2(run(QStringLiteral("interchange.smf_read"),
			{{QStringLiteral("path"), exact}}).ok, "a track that ends at its EOT is read");
	}

	//! An MThd chunk longer than the six header fields names extension bytes the
	//! file has to carry; parseHeader() skipped past them and threw the result
	//! away, so a chunk that declares an extension it does not contain parsed as
	//! if it had none and the file was accepted. The declaration is the file's
	//! own statement of where the tracks begin, so a skip that cannot reach them
	//! is a truncated header, refused like any other.
	void aTruncatedHeaderExtensionIsRefused()
	{
		QByteArray bytes = plainFile(480, {{0, 120, 4, 4}});
		QVERIFY(bytes.size() > 16);
		// The header chunk's length field claims 256 bytes; the file carries the
		// six header fields and then an MTrk, so the extension is not there.
		bytes[4] = static_cast<char>(0x00);
		bytes[5] = static_cast<char>(0x00);
		bytes[6] = static_cast<char>(0x01);
		bytes[7] = static_cast<char>(0x00);
		const QString file = path(m_directory, QStringLiteral("long-header.mid"));
		QVERIFY(writeFile(file, bytes));
		const ControlResult read = run(QStringLiteral("interchange.smf_read"),
			{{QStringLiteral("path"), file}});
		QVERIFY2(!read.ok, "a header extension the file does not carry was accepted");
		QCOMPARE(read.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY2(read.errorMessage.contains(QStringLiteral("MThd")),
			qPrintable(read.errorMessage));
		const ControlResult imported = run(QStringLiteral("interchange.smf_import"),
			{{QStringLiteral("path"), file}});
		QVERIFY(!imported.ok);
		QCOMPARE(digest(mapEvents()), QString());  // a refusal imports nothing

		// The control: the same file with an honest six-byte header is read.
		QByteArray honest = plainFile(480, {{0, 120, 4, 4}});
		honest[4] = static_cast<char>(0x00);
		honest[5] = static_cast<char>(0x00);
		honest[6] = static_cast<char>(0x00);
		honest[7] = static_cast<char>(0x06);
		const QString good = path(m_directory, QStringLiteral("six-byte-header.mid"));
		QVERIFY(writeFile(good, honest));
		QVERIFY2(run(QStringLiteral("interchange.smf_read"),
			{{QStringLiteral("path"), good}}).ok, "a six-byte MThd chunk is read");
	}

	//! The import path is documented as accepting formats 0 and 1 only. A
	//! format 2 file is not that: its tracks are independent sequences, each
	//! with its own tick origin and its own tempo, and there is no single
	//! timeline to merge them onto. parseHeader() recorded the format and never
	//! checked it, so mergeCandidates() folded every track into one map and
	//! the first tempo at tick zero silently became the tempo of all of them.
	//! An unknown format is the same story with less information: nothing says
	//! what the tracks mean. Both are refused here rather than merged.
	void aFormatTheReaderCannotMergeIsRefused()
	{
		for (int format : {2, 7})
		{
			QByteArray bytes = plainFile(480, {{0, 120, 4, 4}});
			bytes[8] = static_cast<char>((format >> 8) & 0xFF);
			bytes[9] = static_cast<char>(format & 0xFF);
			const QString file = path(m_directory,
				QStringLiteral("format-%1.mid").arg(format));
			QVERIFY(writeFile(file, bytes));
			const ControlResult read = run(QStringLiteral("interchange.smf_read"),
				{{QStringLiteral("path"), file}});
			QVERIFY2(!read.ok,
				qPrintable(QStringLiteral("SMF format %1 was accepted").arg(format)));
			QCOMPARE(read.errorKind, ControlErrorKind::InvalidArgs);
			QVERIFY2(read.errorMessage.contains(QStringLiteral("format")),
				qPrintable(read.errorMessage));
			const ControlResult imported = run(QStringLiteral("interchange.smf_import"),
				{{QStringLiteral("path"), file}});
			QVERIFY(!imported.ok);
			QCOMPARE(digest(mapEvents()), QString());  // a refusal imports nothing
		}

		// The control: format 1 is the multi-track format this reader merges.
		QByteArray one = plainFile(480, {{0, 120, 4, 4}});
		one[9] = static_cast<char>(0x01);
		const QString good = path(m_directory, QStringLiteral("format-1.mid"));
		QVERIFY(writeFile(good, one));
		QVERIFY2(run(QStringLiteral("interchange.smf_read"),
			{{QStringLiteral("path"), good}}).ok, "an SMF format 1 file is read");
	}

	//! The header's trackCount is the file's own statement of how many MTrk
	//! chunks follow, and parseHeader() recorded it without ever comparing it
	//! to what readTracks() found. A file that declares two tracks and carries
	//! one therefore succeeded with a conductor map built from half the file
	//! and nothing said a track was missing. This reader refuses malformed
	//! structures rather than importing what it can see, and a count that does
	//! not match is one of them.
	void aFileWithFewerTracksThanItDeclaresIsRefused()
	{
		// Format 1: a format 0 header may not declare two tracks at all any
		// more (aFormatZeroFileWithTwoTracksIsRefused), so the count comparison
		// is measured on the format that is allowed to carry several.
		QByteArray bytes = plainFile(480, {{0, 120, 4, 4}});
		bytes[9] = static_cast<char>(0x01);
		bytes[10] = static_cast<char>(0x00);
		bytes[11] = static_cast<char>(0x02);  // declares two tracks, carries one
		const QString file = path(m_directory, QStringLiteral("short-tracks.mid"));
		QVERIFY(writeFile(file, bytes));
		const ControlResult read = run(QStringLiteral("interchange.smf_read"),
			{{QStringLiteral("path"), file}});
		QVERIFY2(!read.ok, "a file carrying fewer tracks than it declares was accepted");
		QCOMPARE(read.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY2(read.errorMessage.contains(QStringLiteral("track")),
			qPrintable(read.errorMessage));
		const ControlResult imported = run(QStringLiteral("interchange.smf_import"),
			{{QStringLiteral("path"), file}});
		QVERIFY(!imported.ok);
		QCOMPARE(digest(mapEvents()), QString());  // a refusal imports nothing

		// The control: the same format-1 file declaring the one track it carries.
		QByteArray honest = plainFile(480, {{0, 120, 4, 4}});
		honest[9] = static_cast<char>(0x01);
		const QString good = path(m_directory, QStringLiteral("matching-tracks.mid"));
		QVERIFY(writeFile(good, honest));
		QVERIFY2(run(QStringLiteral("interchange.smf_read"),
			{{QStringLiteral("path"), good}}).ok, "a matching track count is read");
	}

	//! Format 0 is ONE track by the format's own definition: a single
	//! multi-channel sequence in one time base. Format 1 is the multi-track
	//! format, whose tracks share a tick origin and play together. This reader
	//! merges every track onto one timeline, so a file that declares format 0
	//! and carries two tracks was accepted and their tempo events were folded
	//! into one map as if the header had said the two sequences play together -
	//! a claim the header does not make. The declaration is refused instead,
	//! like the format 2 and unknown formats before it.
	void aFormatZeroFileWithTwoTracksIsRefused()
	{
		const QString file = path(m_directory, QStringLiteral("format-0-two-tracks.mid"));
		QVERIFY(writeFile(file, twoTrackFile(0)));
		const ControlResult read = run(QStringLiteral("interchange.smf_read"),
			{{QStringLiteral("path"), file}});
		QVERIFY2(!read.ok, "a format 0 file declaring two tracks was accepted");
		QCOMPARE(read.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY2(read.errorMessage.contains(QStringLiteral("format 0")),
			qPrintable(read.errorMessage));
		QVERIFY2(read.errorMessage.contains(QStringLiteral("one track")),
			qPrintable(read.errorMessage));

		const ControlResult imported = run(QStringLiteral("interchange.smf_import"),
			{{QStringLiteral("path"), file}});
		QVERIFY(!imported.ok);
		QCOMPARE(digest(mapEvents()), QString());  // a refusal imports nothing
	}

	//! The control for the case above: the SAME two tracks under format 1, the
	//! multi-track format, are read and merged. The rule is format 0's own
	//! one-track definition, not a new limit on how many tracks are read.
	void twoTracksUnderFormatOneAreStillMerged()
	{
		const QString file = path(m_directory, QStringLiteral("format-1-two-tracks.mid"));
		QVERIFY(writeFile(file, twoTrackFile(1)));
		const ControlResult read = run(QStringLiteral("interchange.smf_read"),
			{{QStringLiteral("path"), file}});
		QVERIFY2(read.ok, qPrintable(read.errorMessage));
		QCOMPARE(read.result.value(QStringLiteral("track_count")).toInt(), 2);
		const QJsonArray events = read.result.value(QStringLiteral("events")).toArray();
		QCOMPARE(events.size(), 2);
		const QJsonObject second = events.at(1).toObject();
		QCOMPARE(second.value(QStringLiteral("tick")).toVariant().toLongLong(), 192LL);
		QCOMPARE(second.value(QStringLiteral("bpm")).toInt(), 90);
	}

	//! And the other control: a format 0 file that declares and carries the one
	//! track the format gives it is still read, tempo and metre included.
	void aFormatZeroFileWithOneTrackIsRead()
	{
		const QString file = path(m_directory, QStringLiteral("format-0-one-track.mid"));
		QVERIFY(writeFile(file, plainFile(480, {{0, 120, 4, 4}})));
		const ControlResult read = run(QStringLiteral("interchange.smf_read"),
			{{QStringLiteral("path"), file}});
		QVERIFY2(read.ok, qPrintable(read.errorMessage));
		QCOMPARE(read.result.value(QStringLiteral("format")).toInt(), 0);
		QCOMPARE(read.result.value(QStringLiteral("events")).toArray().size(), 1);
	}

	//! End of file is the only clean end of a chunk list. readTracks() treated
	//! one to three remaining bytes as one, so a file whose last chunk header
	//! was cut short - a stray byte, or the first three bytes of an MTrk header
	//! - parsed successfully and the malformed tail was dropped without a word.
	//! A tail that is not nothing cannot be read as nothing, so it is reported
	//! as the truncated chunk header it is.
	void aTruncatedTrailingChunkHeaderIsRefused()
	{
		for (int tail : {1, 3})
		{
			QByteArray bytes = plainFile(480, {{0, 120, 4, 4}});
			for (int i = 0; i < tail; ++i) { bytes.append(static_cast<char>("MTr"[i])); }
			const QString file = path(m_directory,
				QStringLiteral("trailing-%1.mid").arg(tail));
			QVERIFY(writeFile(file, bytes));
			const ControlResult read = run(QStringLiteral("interchange.smf_read"),
				{{QStringLiteral("path"), file}});
			QVERIFY2(!read.ok,
				qPrintable(QStringLiteral("a %1-byte partial chunk header was accepted").arg(tail)));
			QCOMPARE(read.errorKind, ControlErrorKind::InvalidArgs);
			QVERIFY2(read.errorMessage.contains(QStringLiteral("chunk header")),
				qPrintable(read.errorMessage));
			const ControlResult imported = run(QStringLiteral("interchange.smf_import"),
				{{QStringLiteral("path"), file}});
			QVERIFY(!imported.ok);
			QCOMPARE(digest(mapEvents()), QString());  // a refusal imports nothing
		}

		// The control: the same file with nothing after its last track.
		QByteArray honest = plainFile(480, {{0, 120, 4, 4}});
		const QString good = path(m_directory, QStringLiteral("clean-tail.mid"));
		QVERIFY(writeFile(good, honest));
		QVERIFY2(run(QStringLiteral("interchange.smf_read"),
			{{QStringLiteral("path"), good}}).ok, "a file ending exactly at its last track is read");
	}

	//! Every track ends with an end-of-track meta event; it is how the format
	//! says the sequence is over. readTrack() returned success when its walk ran
	//! out of bytes, and nothing recorded whether the event had arrived - so a
	//! chunk truncated immediately after a complete tempo event imported as a
	//! valid conductor track, with the file's silence past the event read as
	//! "the track ended here". A track the format itself describes wrongly is
	//! refused, as an end-of-track event with a payload already is.
	void aTrackWithoutAnEndOfTrackEventIsRefused()
	{
		const QString file = path(m_directory, QStringLiteral("no-eot.mid"));
		QVERIFY(writeFile(file, trackWithoutEndOfTrack()));
		const ControlResult read = run(QStringLiteral("interchange.smf_read"),
			{{QStringLiteral("path"), file}});
		QVERIFY2(!read.ok, "a track that never ends was accepted");
		QCOMPARE(read.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY2(read.errorMessage.contains(QStringLiteral("end-of-track")),
			qPrintable(read.errorMessage));
		const ControlResult imported = run(QStringLiteral("interchange.smf_import"),
			{{QStringLiteral("path"), file}});
		QVERIFY(!imported.ok);
		QCOMPARE(digest(mapEvents()), QString());  // a refusal imports nothing
	}

	//! A track whose accumulated time runs past 2^32 file ticks is refused. The
	//! accumulator was a quint32, so an event beyond it wrapped back to near the
	//! start of the file and was imported at a position the file does not name -
	//! silently, with the report showing a small plausible tick.
	void aTrackTimeBeyondTheReadersRangeIsRefused()
	{
		const QString file = path(m_directory, QStringLiteral("past-2^32.mid"));
		QVERIFY(writeFile(file, longTrackFile()));
		const ControlResult read = run(QStringLiteral("interchange.smf_read"),
			{{QStringLiteral("path"), file}});
		QVERIFY2(!read.ok, "a time past the reader's range was accepted");
		QCOMPARE(read.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY(!read.errorMessage.isEmpty());
		const ControlResult imported = run(QStringLiteral("interchange.smf_import"),
			{{QStringLiteral("path"), file}});
		QVERIFY(!imported.ok);
		QCOMPARE(digest(mapEvents()), QString());  // a refusal imports nothing
	}

	//! The conversion to LMMS' 48-ticks-per-quarter grid is done in qint64 but
	//! the result is cast straight to tick_t, which is a signed 32-bit count. A
	//! file whose division lets the scaled quotient pass 2^31 therefore wrapped
	//! to a small nonnegative tick that later validation happily accepted, and
	//! the event landed near the start of the map instead of where it was. A
	//! tick the map cannot represent is refused before the cast, not wrapped
	//! into one it can.
	void aTickTooWideForTheMapIsRefusedInsteadOfWrapping()
	{
		// 89,478,486 * 48 = 4,294,967,328 = 2^32 + 32, so the quotient is one
		// tick too wide and narrows to exactly 32: the most convincing wrong
		// answer this cast can produce. It still fits a four-byte VLQ, so the
		// file reaches the conversion rather than being refused as a malformed
		// delta first.
		QByteArray bytes = plainFile(1, {{89478486u, 120, 4, 4}});
		const QString file = path(m_directory, QStringLiteral("wrapping-tick.mid"));
		QVERIFY(writeFile(file, bytes));
		const ControlResult read = run(QStringLiteral("interchange.smf_read"),
			{{QStringLiteral("path"), file}});
		QVERIFY2(!read.ok, "a tick too wide for the map was accepted, wrapped to another tick");
		QCOMPARE(read.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY2(read.errorMessage.contains(QStringLiteral("tick")),
			qPrintable(read.errorMessage));
		const ControlResult imported = run(QStringLiteral("interchange.smf_import"),
			{{QStringLiteral("path"), file}});
		QVERIFY(!imported.ok);
		QCOMPARE(digest(mapEvents()), QString());  // a refusal imports nothing

		// The control: the same file at a tick the map can hold.
		QByteArray honest = plainFile(1, {{1024u, 120, 4, 4}});
		const QString good = path(m_directory, QStringLiteral("fitting-tick.mid"));
		QVERIFY(writeFile(good, honest));
		QVERIFY2(run(QStringLiteral("interchange.smf_read"),
			{{QStringLiteral("path"), good}}).ok, "a representable tick is read");
	}

	//! A tempo meta event whose payload is not the format's three bytes is
	//! malformed: FF 51 names microseconds-per-quarter in exactly three bytes,
	//! and a payload of any other length does not name a tempo this reader can
	//! place. The reader recorded the event only when the length was exactly 3
	//! and let every other length fall through as an unknown meta event, so a
	//! file with a two-byte tempo and a valid end-of-track read as valid with
	//! the tempo silently dropped - importing it lost the file's tempo change.
	void aTempoEventWithAWrongPayloadLengthIsRefused()
	{
		for (const int payloadLength : {0, 2, 4})
		{
			QByteArray body;
			appendVlq(body, 0);
			QByteArray payload;
			for (int i = 0; i < payloadLength; ++i) { payload.append(static_cast<char>(0x07)); }
			appendMeta(body, 0x51, payload);
			body += bodyEndingWithEndOfTrack();
			const QString file = path(m_directory,
				 QStringLiteral("bad-tempo-length-%1.mid").arg(payloadLength));
			QVERIFY(writeFile(file, smfFileWithBody(body)));
			const ControlResult read = run(QStringLiteral("interchange.smf_read"),
				{{QStringLiteral("path"), file}});
			QVERIFY2(!read.ok,
				qPrintable(QStringLiteral("an FF 51 with %1 payload bytes was accepted").arg(payloadLength)));
			QCOMPARE(read.errorKind, ControlErrorKind::InvalidArgs);
			QVERIFY2(read.errorMessage.contains(QStringLiteral("tempo")),
				qPrintable(read.errorMessage));
			const ControlResult imported = run(QStringLiteral("interchange.smf_import"),
				{{QStringLiteral("path"), file}});
			QVERIFY(!imported.ok);
			QCOMPARE(digest(mapEvents()), QString());  // a refusal imports nothing
		}

		// The control: the same event with the format's three bytes is read.
		QByteArray good;
		appendVlq(good, 0);
		appendMeta(good, 0x51, QByteArray("\x07\xA1\x20", 3));  // 120 bpm
		good += bodyEndingWithEndOfTrack();
		const QString exact = path(m_directory, QStringLiteral("exact-tempo-length.mid"));
		QVERIFY(writeFile(exact, smfFileWithBody(good)));
		const ControlResult goodRead = run(QStringLiteral("interchange.smf_read"),
			{{QStringLiteral("path"), exact}});
		QVERIFY2(goodRead.ok, "a three-byte tempo event is refused");
		QCOMPARE(goodRead.result.value(QStringLiteral("event_count")).toVariant().toLongLong(), 1LL);
	}

	//! A time signature meta event whose payload is not the format's four bytes is
	//! malformed: FF 58 names nn/dd/cc/bb in exactly four bytes, and a payload of
	//! any other length does not name a metre this reader can place. The reader
	//! recorded the event whenever the length was at least two and let shorter
	//! or longer payloads fall through (silently dropping extra bytes or reading
	//! past the payload), so a file with a two-byte time signature still
	//! imported as 4/4. Require exactly four bytes, like the tempo event above.
	void aTimeSignatureEventWithAWrongPayloadLengthIsRefused()
	{
		for (const int payloadLength : {0, 1, 2, 3, 5})
		{
			QByteArray body;
			appendVlq(body, 0);
			QByteArray payload;
			for (int i = 0; i < payloadLength; ++i) { payload.append(static_cast<char>(0x04)); }
			appendMeta(body, 0x58, payload);
			body += bodyEndingWithEndOfTrack();
			const QString file = path(m_directory,
				QStringLiteral("bad-time-signature-length-%1.mid").arg(payloadLength));
			QVERIFY(writeFile(file, smfFileWithBody(body)));
			const ControlResult read = run(QStringLiteral("interchange.smf_read"),
				{{QStringLiteral("path"), file}});
			QVERIFY2(!read.ok,
				qPrintable(QStringLiteral("an FF 58 with %1 payload bytes was accepted").arg(payloadLength)));
			QCOMPARE(read.errorKind, ControlErrorKind::InvalidArgs);
			QVERIFY2(read.errorMessage.contains(QStringLiteral("time signature")),
				qPrintable(read.errorMessage));
			const ControlResult imported = run(QStringLiteral("interchange.smf_import"),
				{{QStringLiteral("path"), file}});
			QVERIFY(!imported.ok);
			QCOMPARE(digest(mapEvents()), QString());  // a refusal imports nothing
		}

		// The control: the same event with the format's four bytes is read.
		QByteArray good;
		appendVlq(good, 0);
		appendMeta(good, 0x58, QByteArray("\x04\x02\x18\x08", 4));  // 4/4
		good += bodyEndingWithEndOfTrack();
		const QString exact = path(m_directory, QStringLiteral("exact-time-signature-length.mid"));
		QVERIFY(writeFile(exact, smfFileWithBody(good)));
		const ControlResult goodRead = run(QStringLiteral("interchange.smf_read"),
			{{QStringLiteral("path"), exact}});
		QVERIFY2(goodRead.ok, "a four-byte time signature event is refused");
		QCOMPARE(goodRead.result.value(QStringLiteral("event_count")).toVariant().toLongLong(), 1LL);
	}

private:
	QTemporaryDir m_directory;
};

QTEST_GUILESS_MAIN(SmfInterchangeRoundTripTest)
#include "SmfInterchangeRoundTripTest.moc"
