/*
 * MidiExportTimeSignatureTest.cpp - cluster new-p15-124: a time signature whose denominator
 * has no exact encoding in a Standard MIDI File must not be written as ANOTHER metre.
 *
 * The format states a metre as `FF 58 04 nn dd cc bb`, and `dd` is log2(denominator). A
 * denominator that is not a nonzero power of two has no such exponent: counting right shifts
 * turns 3 into 1 (3/2), 6 into 2 (6/4) and 0 into 0 (x/1), so the exported file named a metre
 * the session does not play, and no reader could tell. The writer's single event entry point
 * (`MidiFile::MIDITrack::addEvent`) refuses such an event - the same treatment it already
 * gives a zero tempo - so no caller can put a rounded metre into a file. Valid denominators
 * are untouched: every power of two keeps the exact exponent it always had.
 *
 *  1. an unsupported denominator writes no metre event at all - never a rounded one;
 *  2. a track mixing supported and unsupported metres keeps the supported ones, in order,
 *     with their exact exponents (2, 3 and 5) and their own delta times;
 *  3. `project.export_midi` for a session whose global metre has no encoding writes the file
 *     without stating 3/2 for it (the notes are still exported; the metre is absent);
 *  4. the same command still states a power-of-two denominator exactly (6/8 -> dd 3);
 *  5. a map that carries its own metre at tick 0 is the timeline's metre, so the unsupported
 *     global value is not part of the export at all.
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
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#include <QtTest>

#include <QByteArray>
#include <QFile>
#include <QJsonObject>
#include <QTemporaryDir>

#include <cstdint>
#include <vector>

#include "ControlRegistry.h"
#include "Engine.h"
#include "Song.h"
#include "../../../plugins/MidiExport/MidiFile.hpp"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! A metre meta event as the file carries it: FF 58 04 nn dd cc bb.
QByteArray metreBytes(int numerator, int exponent)
{
	const int payload[] = {0xFF, 0x58, 0x04, numerator, exponent, 24, 8};
	QByteArray bytes;
	for (int byte : payload) { bytes.append(static_cast<char>(byte)); }
	return bytes;
}

//! Appends the eight bytes of a metre event at file tick 0 (delta 0).
void appendMetreAtZero(std::vector<uint8_t>* out, int numerator, int exponent)
{
	const int payload[] = {0x00, 0xFF, 0x58, 0x04, numerator, exponent, 24, 8};
	for (int byte : payload) { out->push_back(static_cast<uint8_t>(byte)); }
}

//! Appends the nine bytes of a metre event 480 file ticks after the previous one (0x83 0x60).
void appendMetreAfter480(std::vector<uint8_t>* out, int numerator, int exponent)
{
	const int payload[] = {0x83, 0x60, 0xFF, 0x58, 0x04, numerator, exponent, 24, 8};
	for (int byte : payload) { out->push_back(static_cast<uint8_t>(byte)); }
}

QByteArray readAll(const QString& path)
{
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly)) { return QByteArray(); }
	return file.readAll();
}

} // namespace

class MidiExportTimeSignatureTest : public QObject
{
	Q_OBJECT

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
	}

	/*! The writer's one event entry point refuses a metre the format cannot state, so no
	 *  caller can put a rounded metre into a file. 3/3 would be written as 3/2, 5/6 as 5/4
	 *  and 0/0 as 0/1 by the right-shift count this replaces. */
	void unsupportedDenominatorsWriteNoMetreAtAll()
	{
		MidiFile::MIDITrack refused;
		refused.addTimeSignature(3, 3, 0);
		refused.addTimeSignature(5, 6, 0);
		refused.addTimeSignature(0, 0, 0);

		std::vector<uint8_t> bytes;
		refused.writeEventsToBuffer(bytes);
		QVERIFY2(bytes.empty(), "a denominator that is not a power of two was written as another metre");
	}

	/*! Supported metres are untouched: each keeps its exact exponent, its own delta time, and
	 *  an unsupported metre between them changes nothing. */
	void supportedDenominatorsKeepTheirExactExponent()
	{
		MidiFile::MIDITrack track;
		track.addTimeSignature(3, 4, 0);      // dd = 2
		track.addTimeSignature(4, 3, 240);    // refused: 3 is not a power of two
		track.addTimeSignature(7, 8, 480);    // dd = 3, 480 ticks later
		track.addTimeSignature(9, 32, 960);   // dd = 5, 480 ticks later

		std::vector<uint8_t> expected;
		appendMetreAtZero(&expected, 3, 2);
		appendMetreAfter480(&expected, 7, 3);
		appendMetreAfter480(&expected, 9, 5);

		std::vector<uint8_t> bytes;
		track.writeEventsToBuffer(bytes);
		QVERIFY2(bytes == expected, "a metre event was rounded into another metre, dropped or reordered");
	}

	/*! A session can hold a denominator the engine's own map refuses (MeterModel accepts
	 *  1..32). The exported conductor then states NO metre for it: the right-shift count would
	 *  name 3/2 for a 3/3 session, and no reader could tell. The notes are still exported -
	 *  only the metre that has no encoding is absent. */
	void anUnsupportedGlobalMetreIsNotWrittenAsAnotherMetre()
	{
		Engine::getSong()->getTimeSigModel().setNumerator(3);
		Engine::getSong()->getTimeSigModel().setDenominator(3);

		const QString path = m_dir.filePath(QStringLiteral("unsupported.mid"));
		const ControlResult result = run(QStringLiteral("project.export_midi"),
			{{QStringLiteral("path"), path}});
		QVERIFY2(result.ok, qPrintable(result.errorMessage));

		const QByteArray bytes = readAll(path);
		QVERIFY2(bytes.startsWith(QByteArray("MThd")), "the export wrote no Standard MIDI File");
		QVERIFY2(!bytes.contains(metreBytes(3, 1)), "the global 3/3 was written as 3/2");
	}

	/*! The refusal is about the VALUE, not about exporting: 6/8 is a power-of-two denominator
	 *  and is written with exponent 3, as it always was. */
	void aPowerOfTwoDenominatorStillExports()
	{
		Engine::getSong()->getTimeSigModel().setNumerator(6);
		Engine::getSong()->getTimeSigModel().setDenominator(8);

		const QString path = m_dir.filePath(QStringLiteral("supported.mid"));
		const ControlResult result = run(QStringLiteral("project.export_midi"),
			{{QStringLiteral("path"), path}});
		QVERIFY2(result.ok, qPrintable(result.errorMessage));

		const QByteArray bytes = readAll(path);
		QVERIFY2(bytes.contains(metreBytes(6, 3)), "the conductor did not state 6/8 (dd 3)");
	}

	/*! The global metre is written only when the map has none at tick 0. A map that names 5/4
	 *  there is the timeline's metre, so an unsupported GLOBAL value is not part of the export
	 *  and the export is not refused for it. */
	void aMapThatCarriesItsOwnMetreIsStillExported()
	{
		Engine::getSong()->getTimeSigModel().setNumerator(3);
		Engine::getSong()->getTimeSigModel().setDenominator(3);
		QVERIFY(run(QStringLiteral("transport.tempo_map_add"),
			{{QStringLiteral("tick"), 0}, {QStringLiteral("bpm"), 120},
				{QStringLiteral("numerator"), 5}, {QStringLiteral("denominator"), 4}}).ok);
		// tempo_map_add makes the map the timeline's authority unless told otherwise.
		QVERIFY(Engine::getSong()->tempoMap().map().active());

		const QString path = m_dir.filePath(QStringLiteral("map-metre.mid"));
		const ControlResult result = run(QStringLiteral("project.export_midi"),
			{{QStringLiteral("path"), path}});
		QVERIFY2(result.ok, qPrintable(result.errorMessage));

		const QByteArray bytes = readAll(path);
		QVERIFY2(bytes.contains(metreBytes(5, 2)), "the map's 5/4 (dd 2) was not written");
		QVERIFY2(!bytes.contains(metreBytes(3, 1)), "the global 3/3 was written as 3/2");
	}

private:
	QTemporaryDir m_dir;
};

QTEST_GUILESS_MAIN(MidiExportTimeSignatureTest)
#include "MidiExportTimeSignatureTest.moc"
