/*
 * SlicerTSliceDetectionTest.cpp - regression for cluster new-p10-378: slice detection
 * normalizes by the peak magnitude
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

//! findSlices() tracked the greatest raw sample value (`maxMag = std::max(maxMag, singleChannel[i])`)
//! and then divided the whole sample by it. A raw maximum is not an amplitude: it is 0 for an
//! all-silent sample and for any sample that only ever goes negative but contains one silent frame.
//! The division then produces inf/NaN, the spectral flux built from those frames is NaN, every
//! `spectralFlux / prevFlux > 1 + threshold` comparison is false, and the one remaining slice point
//! (the end of the sample) is forced to 0 and then to 1 - sliceCount() 0 and a waveform whose first
//! slice point is the end of the sample. The fix normalizes by the peak magnitude and gives an
//! all-silent sample its one honest slice.
//!
//! The sample is a run of 512-frame blocks of a constant level: 512 is findSlices()'s FFT window, so
//! every window's spectral flux is exactly its DC magnitude difference, onsets fall on window
//! boundaries, and the expected points follow from the block levels rather than from a tuned signal. The plugin is a module, so
//! its sources are compiled into this test binary (the SlicerTZoomTest precedent) and the test drives
//! the shipping code, not a copy. The frames go in through loadSettings' "sampledata" - the state a
//! project without its sample file loads - so the test needs no access to private members.

#include <QtTest>

#include <cmath>
#include <vector>

#include <QDomDocument>

#include "Engine.h"
#include "InstrumentTrack.h"
#include "SampleBuffer.h"
#include "SampleFrame.h"
#include "SlicerT.h"
#include "Song.h"

using namespace lmms;

namespace
{

constexpr int FrameCount = 16384;
constexpr int BlockFrames = 512;

//! The level of block @a block (512 frames each) of the normal-path sample: a first block, a
//! quieter one at frame 1024 whose onset is nearer than findSlices()'s 0.05 s minimum distance and
//! is therefore dropped, silence, and then a louder block at frame 8192 whose onset is detected.
float blockLevel(int block)
{
	switch (block)
	{
		case 0:
		case 1: return 0.10f;
		case 2: return 0.02f;
		case 16:
		case 17: return 0.20f;
		default: return 0.f;
	}
}

//! The same sample at @a sign (1 or -1) on both channels. Sign -1 makes every sounding frame
//! negative and leaves the silent frames at -0.0f: a negative-only sample, whose raw maximum is 0.
std::vector<SampleFrame> blockFrames(float sign)
{
	std::vector<SampleFrame> frames(static_cast<std::size_t>(FrameCount));
	for (int i = 0; i < FrameCount; ++i)
	{
		const float value = sign * blockLevel(i / BlockFrames);
		frames[static_cast<std::size_t>(i)] = SampleFrame(value, value);
	}
	return frames;
}

QString describe(const std::vector<double>& points)
{
	QStringList values;
	for (double point : points) { values << QString::number(point, 'g', 10); }
	return QStringLiteral("slice points: [") + values.join(QStringLiteral(", ")) + QStringLiteral("]");
}

//! Every slice point the origin says it has, in order.
std::vector<double> slicePoints(const SlicerT& slicer)
{
	std::vector<double> points;
	for (int i = 0; i <= slicer.sliceCount(); ++i) { points.push_back(slicer.slicePoint(i)); }
	return points;
}

bool allFiniteAndInsideTheSample(const std::vector<double>& points)
{
	for (double point : points)
	{
		if (!std::isfinite(point) || point < 0.0 || point > 1.0) { return false; }
	}
	return true;
}

//! A SlicerT holding @a frames, loaded the way a project loads its embedded sample.
struct Fixture
{
	explicit Fixture(const std::vector<SampleFrame>& frames)
		: track(Engine::getSong())
		, slicer(&track)
	{
		QDomDocument document;
		QDomElement settings = document.createElement(QStringLiteral("slicert"));
		const SampleBuffer buffer(frames, static_cast<int>(Engine::audioEngine()->outputSampleRate()));
		settings.setAttribute(QStringLiteral("sampledata"), buffer.toBase64());
		slicer.loadSettings(settings);
	}

	InstrumentTrack track;
	SlicerT slicer;
};

} // namespace

class SlicerTSliceDetectionTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase() { lmms::Engine::init(true); }
	void cleanupTestCase() { lmms::Engine::destroy(); }

	//! Silence: the old raw maximum was 0 and every frame was divided by it (0/0). An all-silent
	//! sample has no onsets, so it is one slice that covers the whole sample.
	void silentSampleIsOneSlice()
	{
		Fixture fixture{std::vector<SampleFrame>(static_cast<std::size_t>(FrameCount))};
		fixture.slicer.findSlices();

		const std::vector<double> points = slicePoints(fixture.slicer);
		QVERIFY2(allFiniteAndInsideTheSample(points), qPrintable(describe(points)));
		QCOMPARE(fixture.slicer.sliceCount(), 1);
		QCOMPARE(points.size(), static_cast<std::size_t>(2));
		QCOMPARE(fixture.slicer.slicePoint(0), 0.0);
		QCOMPARE(fixture.slicer.slicePoint(1), 1.0);
	}

	//! The divide-by-zero case the finding names: a negative-only sample whose silent frames are the
	//! greatest raw value, exactly 0. Its positive twin is the same signal with the same magnitudes;
	//! both must detect the same onsets, and both must remain finite.
	void negativeSampleWithSilentFramesMatchesItsPositiveTwin()
	{
		Fixture positive{blockFrames(1.f)};
		Fixture negative{blockFrames(-1.f)};
		positive.slicer.findSlices();
		negative.slicer.findSlices();

		const std::vector<double> expected = slicePoints(positive.slicer);
		const std::vector<double> actual = slicePoints(negative.slicer);
		QVERIFY2(allFiniteAndInsideTheSample(actual), qPrintable(describe(actual)));
		QVERIFY2(allFiniteAndInsideTheSample(expected), qPrintable(describe(expected)));
		QCOMPARE(expected.size(), static_cast<std::size_t>(3));
		QCOMPARE(actual.size(), expected.size());
		for (std::size_t i = 0; i < expected.size(); ++i)
		{
			QVERIFY2(std::fabs(actual[i] - expected[i]) < 1e-9,
				qPrintable(describe(actual) + QStringLiteral(" vs ") + describe(expected)));
		}
	}

	//! The normal path, unchanged by the fix: a sample with a positive peak detects the onset it
	//! always detected, at the same index (frame 8192 is the louder block's start; the minimum
	//! distance drops the onset at 1024, and zero crossings never move these points).
	void loudSampleKeepsItsDetectedOnset()
	{
		Fixture fixture{blockFrames(1.f)};
		fixture.slicer.findSlices();

		const std::vector<double> points = slicePoints(fixture.slicer);
		QVERIFY2(allFiniteAndInsideTheSample(points), qPrintable(describe(points)));
		QCOMPARE(fixture.slicer.sliceCount(), 2);
		QCOMPARE(points.size(), static_cast<std::size_t>(3));
		QCOMPARE(fixture.slicer.slicePoint(0), 0.0);
		QVERIFY2(std::fabs(fixture.slicer.slicePoint(1) - 8192.5 / FrameCount) < 1e-9, qPrintable(describe(points)));
		QCOMPARE(fixture.slicer.slicePoint(2), 1.0);
	}
};

QTEST_MAIN(SlicerTSliceDetectionTest)

#include "SlicerTSliceDetectionTest.moc"
