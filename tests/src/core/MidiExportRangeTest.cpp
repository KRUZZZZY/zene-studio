/*
 * MidiExportRangeTest.cpp - cluster new-p9-274: long MIDI delta times and positions
 *                             are refused, not written wrapped or as five-byte VLQs.
 *
 * A Standard MIDI File delta time is a variable-length quantity of at most four bytes
 * (0x0FFFFFFF), and a position is a 32-bit tick (at most 0xFFFFFFFF). The export
 * writer used to emit a fifth byte for a wider gap and to scale LMMS ticks in 32 bits,
 * so a long position wrapped into a different, smaller one and the export succeeded.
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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with
 * this program; if not, see <https://www.gnu.org/licenses/>.
 */

#include <QtTest>

#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QTemporaryDir>

#include <vector>

#include "ControlProjectAssets.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "MidiPort.h"
#include "Note.h"
#include "Song.h"
#include "TimePos.h"
#include "../../../plugins/MidiExport/MidiFile.hpp"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

quint32 readVlq(const QByteArray& b, int& o)
{
	quint32 v = 0;
	uchar c;
	do { c = uchar(b[o++]); v = (v << 7) | (c & 0x7F); } while (c & 0x80);
	return v;
}

} // namespace

class MidiExportRangeTest : public QObject
{
	Q_OBJECT

	InstrumentTrack* addTrack(const QString& name, int tick)
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		track->setName(name);
		track->midiPort()->setOutputChannel(1);
		track->midiPort()->setOutputProgram(1);
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		clip->addNote(Note(TimePos(24), TimePos(tick), 60, 100), false);
		clip->rearrangeAllNotes();
		return track;
	}

	bool exportRefusedAndCleaned(const QString& name)
	{
		const QString path = m_dir.filePath(name);
		QString tempPath;
		control::setControlExportMidiTempPathHook([&](const QString& p) { tempPath = p; });
		const ControlResult result = run(QStringLiteral("project.export_midi"), {{QStringLiteral("path"), path}});
		control::setControlExportMidiTempPathHook(nullptr);
		if (result.ok) { qWarning() << "the export was not refused for" << name; }
		return !result.ok && !tempPath.isEmpty() && !QFileInfo::exists(path) && !QFileInfo::exists(tempPath);
	}

private slots:
	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
		Engine::init(true);
		ControlRegistry::setReady(true);
		QVERIFY(m_dir.isValid());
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
		control::setControlExportMidiTempPathHook(nullptr);
	}

	/*! A VLQ past 0x0FFFFFFF needs a fifth byte, which the format has no encoding for.
	 *  writeVarLength must refuse it before appending ANY byte (return 0, output untouched),
	 *  instead of emitting the five-byte quantity. The widest legal value is four bytes. */
	void aVlqPastFourBytesIsRefusedBeforeAnyByteIsAppended()
	{
		std::vector<uint8_t> out{0xAA};
		QCOMPARE(MidiFile::writeVarLength(uint32_t(0x10000000u), out), 0);
		QCOMPARE(out.size(), std::size_t(1));
		QCOMPARE(int(out[0]), 0xAA);
		std::vector<uint8_t> widest;
		QCOMPARE(MidiFile::writeVarLength(uint32_t(0x0FFFFFFFu), widest), 4);
		QCOMPARE(widest.size(), std::size_t(4));
		QCOMPARE(int(widest[0]), 0xFF);
		QCOMPARE(int(widest[3]), 0x7F);
	}

	/*! A delta time is a variable-length quantity of at most FOUR bytes: 0x0FFFFFFF file
	 *  ticks is the widest gap between two events of one track. A wider gap has no encoding,
	 *  so the track is refused whole. The widest gap the format CAN carry is still written,
	 *  and its delta is exactly four bytes. */
	void aGapTheFormatCannotCarryIsRefusedNotWrittenAsFiveBytes()
	{
		constexpr quint64 widestGap = 0x0FFFFFFF;
		MidiFile::MIDITrack tooWide;
		tooWide.addProgramChange(0, 0);
		tooWide.addNoteTicks(62, 100, widestGap + 1, widestGap + 25);
		std::vector<uint8_t> refused{0xAA};
		QVERIFY2(!tooWide.writeToBuffer(refused), "a five-byte delta time was written");
		QCOMPARE(refused.size(), std::size_t(1));
		QCOMPARE(int(refused[0]), 0xAA);

		MidiFile::MIDITrack widest;
		widest.addProgramChange(0, 0);
		widest.addNoteTicks(60, 100, widestGap, widestGap + 24);
		std::vector<uint8_t> bytes;
		QVERIFY(widest.writeToBuffer(bytes));
		const QByteArray body(reinterpret_cast<const char*>(bytes.data()), int(bytes.size()));
		int at = 8 + 3; // past the MTrk header and the program change (delta 0, then C0 00)
		QCOMPARE(quint64(readVlq(body, at)), widestGap);
		QCOMPARE(at, 8 + 3 + 4); // four bytes: the most a delta time may be
	}

	/*! The format's tick domain is 32 bits: no event may sit past 0xFFFFFFFF file ticks.
	 *  Every gap here is legal on its own; the track as a whole is not, so it is refused
	 *  rather than written at a wrapped position. */
	void aPositionPastTheFileTickDomainIsRefused()
	{
		constexpr quint64 widestGap = 0x0FFFFFFF;
		MidiFile::MIDITrack inside;
		for (int k = 0; k < 16; ++k) { inside.addProgramChange(0, widestGap * quint64(k)); }
		std::vector<uint8_t> bytes;
		QVERIFY2(inside.writeToBuffer(bytes), "the widest positions the format can carry were refused");

		quint64 pastTick = widestGap * 17;
		MidiFile::MIDITrack past = inside;
		past.addProgramChange(0, pastTick);
		std::vector<uint8_t> out{0xAA};
		QVERIFY2(!past.writeToBuffer(out), "a position past the 32-bit tick domain was written");
		QCOMPARE(out.size(), std::size_t(1));
	}

	/*! A negative position (a tick below zero scaled into file ticks) is not a position the
	 *  format has: it is refused, never written as the huge unsigned tick it reads as. */
	void aNegativeTickIsRefusedNotWritten()
	{
		volatile int minusTen = -10;
		const quint64 negative = quint64(qint64(minusTen) * 10);
		MidiFile::MIDITrack note;
		note.addNoteTicks(60, 100, negative - 240, negative);
		std::vector<uint8_t> refused{0xAA};
		QVERIFY2(!note.writeToBuffer(refused), "a negative note position was written");
		QCOMPARE(refused.size(), std::size_t(1));

		MidiFile::MIDITrack program;
		program.addProgramChange(0, negative);
		std::vector<uint8_t> refusedProgram{0xAA};
		QVERIFY2(!program.writeToBuffer(refusedProgram), "a negative event position was written");
		QCOMPARE(refusedProgram.size(), std::size_t(1));
	}

	/*! A note whose file tick passes the format's 32-bit tick domain is refused. Scaling in
	 *  32 bits WRAPPED the position: 429,496,730 LMMS ticks times ten is 4,294,967,300, which
	 *  is 4 in a uint32 - the export SUCCEEDED with the note written at file tick 4. */
	void aLongNotePositionIsRefusedNotWrapped()
	{
		addTrack(QStringLiteral("Long"), 429496730);
		QVERIFY2(exportRefusedAndCleaned(QStringLiteral("long-position.mid")),
			"the export was not refused for a note past the 32-bit tick domain");
	}

	/*! The conductor track is written through the same scale, so a tempo event past the tick
	 *  domain is refused there too. Its tick wrapped to file tick 4 before the fix. */
	void aTempoEventPastTheFileTickDomainIsRefused()
	{
		const ControlResult added = run(QStringLiteral("transport.tempo_map_add"),
			{{QStringLiteral("tick"), 429496730}, {QStringLiteral("bpm"), 140}});
		QVERIFY2(added.ok, qPrintable(added.errorMessage));
		QVERIFY2(exportRefusedAndCleaned(QStringLiteral("long-tempo.mid")),
			"the export was not refused for a tempo event past the 32-bit tick domain");
	}

private:
	QTemporaryDir m_dir;
};

QTEST_GUILESS_MAIN(MidiExportRangeTest)
#include "MidiExportRangeTest.moc"
