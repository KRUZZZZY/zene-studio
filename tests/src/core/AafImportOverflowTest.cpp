/*
 * AafImportOverflowTest.cpp - the AAF builder's placement arithmetic is checked
 *                             (src/core/AafImportBuild.cpp).
 *
 * A position the shift wraps around int64, or a length whose tick count int64
 * cannot hold, is counted as beyond the song and never accepted at an
 * unrelated place. Kept apart from AafImportTest so that file stays inside the
 * new-file cap.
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

#include <QTemporaryDir>

#include <limits>
#include <vector>

#include "AafImport.h"
#include "BrowserTestSupport.h"
#include "Engine.h"
#include "ProjectMarkers.h"
#include "Song.h"

using namespace lmms;
using namespace lmms::interchange;

namespace
{

constexpr qint64 Max = std::numeric_limits<qint64>::max();
constexpr qint64 Min = std::numeric_limits<qint64>::min();

//! One track with one clip at @a position, @a length frames long, at @a sampleRate.
AafModel overflowModel(const QString& wave, int sampleRate, qint64 position, qint64 length)
{
	AafClip clip;
	clip.name = QStringLiteral("extreme");
	clip.sourcePath = wave;
	clip.positionFrames = position;
	clip.lengthFrames = length;
	AafTrack track;
	track.number = 1;
	track.clips = {clip};
	AafModel model;
	model.sampleRate = sampleRate;
	model.tracks = {track};
	return model;
}

} // namespace

class AafImportOverflowTest : public QObject
{
	Q_OBJECT
private slots:
	void initTestCase()
	{
		Engine::init(true);
		QVERIFY(m_dir.isValid());
		browserfixture::WaveSpec spec;
		spec.sampleRate = 48000;
		spec.channels = 1;
		spec.frames = 96000;
		m_wave = m_dir.filePath(QStringLiteral("dialogue.wav"));
		QVERIFY(browserfixture::writeWave(m_wave, spec));
	}

	void cleanupTestCase() { Engine::destroy(); }

	void init()
	{
		Engine::getSong()->clearProject();
		ProjectMarkers::instance().clear();
		Engine::getSong()->setTempo(120);
	}

	//! INT64_MIN - INT64_MAX wraps to 1, which used to land the clip and the marker at tick 0.
	void aShiftThatWrapsIsRefusedNotPlaced()
	{
		AafBuildOptions options;
		options.shiftFrames = Max;
		AafModel model = overflowModel(m_wave, 48000, Min, 48000);
		model.markers = {AafMarker{Min, QStringLiteral("Wrapped"), QString()}};
		std::vector<int> made;
		const AafBuildReport report = buildAafSession(Engine::getSong(), model, options, &made);
		QCOMPARE(report.clips, 0);
		QCOMPARE(report.beyondSongLength, 1);
		QCOMPARE(report.markers, 0);
		QCOMPARE(report.markersBeyondSongLength, 1);
		QVERIFY(ProjectMarkers::instance().markers().isEmpty());
	}

	//! A length of more ticks than int64 holds (one frame per second): not squeezed into a one-tick clip.
	void aLengthInt64CannotHoldIsRefused()
	{
		std::vector<int> made;
		const AafBuildReport report
			= buildAafSession(Engine::getSong(), overflowModel(m_wave, 1, 1, Max / 2), AafBuildOptions{}, &made);
		QCOMPARE(report.clips, 0);
		QCOMPARE(report.beyondSongLength, 1);
	}

	void aSmallAafStillLands()
	{
		std::vector<int> made;
		const AafBuildReport report
			= buildAafSession(Engine::getSong(), overflowModel(m_wave, 48000, 48000, 48000), AafBuildOptions{}, &made);
		QCOMPARE(report.clips, 1);
		QCOMPARE(report.beyondSongLength, 0);
	}

private:
	QTemporaryDir m_dir;
	QString m_wave;
};

QTEST_GUILESS_MAIN(AafImportOverflowTest)
#include "AafImportOverflowTest.moc"
