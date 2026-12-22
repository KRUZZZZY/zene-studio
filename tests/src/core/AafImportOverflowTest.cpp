/*
 * AafImportOverflowTest.cpp - the AAF builder's placement arithmetic is checked
 *                             (src/core/AafImportBuild.cpp).
 *
 * A position the shift wraps around int64, or a length whose tick count int64
 * cannot hold, is counted as beyond the song and never accepted at an
 * unrelated place. Kept apart from AafImportTest so that file stays inside the
 * new-file cap. The reader test failedEmbeddedExtractionCountsAsMissingMediaClips
 * (new-p8-258) lives here for the same reason.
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

#include <QFile>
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

const QString Fixture = QStringLiteral(LMMS_TEST_DATA_DIR "/aaf/PR_WAV_Internal.aaf");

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

	//! A clip on embedded essence that could not be extracted IS missing media: the read loss report must
	//! count it, exactly as the model's missing-media list does. A dry run (embedded media that would be
	//! extracted) and a successful extraction must not be counted. The failure is forced deterministically:
	//! the extraction directory sits under an existing file, so creating it fails and nothing is extracted.
	void failedEmbeddedExtractionCountsAsMissingMediaClips()
	{
#if __has_include(<libaaf.h>)
		if (!aafImportAvailable()) { return; }
		const QString blocker = m_dir.filePath(QStringLiteral("extract-blocker"));
		QFile blockerFile(blocker);
		QVERIFY(blockerFile.open(QIODevice::WriteOnly));
		QVERIFY(blockerFile.write("not a directory") > 0);
		blockerFile.close();

		QString error;
		AafModel failed;
		AafLossReport failedLoss;
		AafReadOptions extracting;
		extracting.extract = true;
		extracting.extractDir = blocker + QStringLiteral("/media");
		QVERIFY2(readAaf(Fixture, extracting, &failed, &failedLoss, &error), qPrintable(error));
		QCOMPARE(failed.media.size(), 1);
		QVERIFY(failed.media.at(0).embedded);
		QVERIFY(failed.media.at(0).missing);  // precondition: the extraction really failed
		QVERIFY(failed.media.at(0).path.isEmpty());
		QCOMPARE(failed.clipCount(), 1);
		QVERIFY(failed.tracks.at(0).clips.at(0).sourcePath.isEmpty());
		QCOMPARE(failedLoss.missingMediaClips, 1);
		QCOMPARE(failedLoss.toJson().value(QStringLiteral("missing_media_clips")).toInt(), 1);
		QCOMPARE(failed.missingMedia().size(), 1);

		// A dry run extracts nothing, yet its embedded media is not missing - it would be extracted.
		AafModel dry;
		AafLossReport dryLoss;
		QVERIFY2(readAaf(Fixture, AafReadOptions{}, &dry, &dryLoss, &error), qPrintable(error));
		QCOMPARE(dry.media.size(), 1);
		QVERIFY(dry.media.at(0).embedded);
		QVERIFY(!dry.media.at(0).missing);
		QVERIFY(dry.tracks.at(0).clips.at(0).sourcePath.isEmpty());
		QCOMPARE(dryLoss.missingMediaClips, 0);

		// A successful extraction leaves nothing missing either.
		AafModel extracted;
		AafLossReport extractedLoss;
		AafReadOptions good;
		good.extract = true;
		good.extractDir = m_dir.filePath(QStringLiteral("extracted-media"));
		QVERIFY2(readAaf(Fixture, good, &extracted, &extractedLoss, &error), qPrintable(error));
		QCOMPARE(extracted.media.size(), 1);
		QVERIFY(!extracted.media.at(0).missing);
		QVERIFY(!extracted.tracks.at(0).clips.at(0).sourcePath.isEmpty());
		QCOMPARE(extractedLoss.missingMediaClips, 0);
#endif
	}

private:
	QTemporaryDir m_dir;
	QString m_wave;
};

QTEST_GUILESS_MAIN(AafImportOverflowTest)
#include "AafImportOverflowTest.moc"
