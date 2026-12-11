/*
 * LibraryProjectsTestParts1.h - the hand-off manifest's length slot (cluster new-p22-23).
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

// Complete fixture method definitions; included once after the fixture declaration. This slot
// lives here because LibraryProjectsTest.cpp sits at the 500-code-line gate (tests/
// file-length-gate.sh): the hand-off family keeps its slots there and only this new one is here.

/*! HANDOFF.json's length is the song's length in bars, and the longest song the commands allow
 *  (MaxSongLength = 9999 bars, a clip ending on tick 1919808) must report 9999 - the bar count -
 *  and not the tick count, for both the reply and the written file. Song::length() is a bar_t
 *  (LmmsTypes.h), so no tick value reaches the manifest's int cast. */
void LibraryProjectsTest::aHandOffManifestReportsTheSongLengthInBars()
{
	const tick_t endTicks = 9999 * DefaultTicksPerBar;   // MaxSongLength, in ticks
	const ControlResult track = run(QStringLiteral("track.add"),
		{{QStringLiteral("type"), QStringLiteral("sample")}, {QStringLiteral("name"), QStringLiteral("Long")}});
	QVERIFY2(track.ok, qPrintable(track.errorMessage));
	const ControlResult clip = run(QStringLiteral("clip.add"),
		{{QStringLiteral("track"), track.result.value(QStringLiteral("track"))},
			{QStringLiteral("position"), endTicks - TimePos::ticksPerBar()},
			{QStringLiteral("length"), TimePos::ticksPerBar()}});
	QVERIFY2(clip.ok, qPrintable(clip.errorMessage));

	const int bars = static_cast<int>(endTicks / TimePos::ticksPerBar());
	QCOMPARE(Engine::getSong()->length(), static_cast<bar_t>(bars));   // the song really is that long
	QVERIFY2(bars != static_cast<int>(endTicks), "the fixture is a bar count, not a tick count");

	const QString dir = m_dir.filePath(QStringLiteral("bars"));
	const ControlResult done = run(QStringLiteral("project.handoff"), {{QStringLiteral("dir"), dir}});
	QVERIFY2(done.ok, qPrintable(done.errorMessage));
	QCOMPARE(done.result.value(QStringLiteral("length_bars")).toInt(), bars);
	QFile manifest(QDir(dir).filePath(QStringLiteral("HANDOFF.json")));
	QVERIFY(manifest.open(QIODevice::ReadOnly));
	const QJsonObject info = QJsonDocument::fromJson(manifest.readAll()).object();
	QCOMPARE(info.value(QStringLiteral("length_bars")).toDouble(), static_cast<double>(bars));
}
