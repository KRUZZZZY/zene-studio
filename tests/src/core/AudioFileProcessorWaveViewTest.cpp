/*
 * AudioFileProcessorWaveViewTest.cpp - leftward waveform marker drags keep offsets signed,
 * and a zero-frame sample has no frame ratio to divide by
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#include <QtTest>

#include <cmath>
#include <memory>
#include <vector>

#include "AudioFileProcessorWaveView.h"
#include "AutomatableModel.h"
#include "Engine.h"
#include "Sample.h"
#include "SampleBuffer.h"

using namespace lmms;
using namespace lmms::gui;

class AudioFileProcessorWaveViewTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()	{ Engine::init(true); }
	void cleanupTestCase() { Engine::destroy(); }

	void draggingStartMarkerLeftPreservesTheSignedFrameOffset()
	{
		constexpr int SampleRate = 44100;
		constexpr int FrameCount = 8'000'000;
		std::vector<SampleFrame> frames(FrameCount, SampleFrame{0.25f, 0.25f});
		const auto buffer = std::make_shared<const SampleBuffer>(std::move(frames), SampleRate);
		Sample sample(buffer);
		sample.setAllPointFrames(400'000, FrameCount, 4'000'000, FrameCount);

		FloatModel startModel(0.05f, 0.0f, 1.0f, 0.0000001f);
		FloatModel endModel(1.0f, 0.0f, 1.0f, 0.0000001f);
		FloatModel loopModel(0.5f, 0.0f, 1.0f, 0.0000001f);
		AudioFileProcessorWaveView::knob startKnob(nullptr);
		AudioFileProcessorWaveView::knob endKnob(nullptr);
		AudioFileProcessorWaveView::knob loopKnob(nullptr);
		startKnob.setModel(&startModel);
		endKnob.setModel(&endModel);
		loopKnob.setModel(&loopModel);

		AudioFileProcessorWaveView view(nullptr, 245, 75, &sample,
			&startKnob, &endKnob, &loopKnob);
		view.show();
		view.grab();

		const auto initialValue = startModel.value();
		const QPoint markerPosition(14, 37);
		const QPoint draggedPosition(13, 37);
		QTest::mousePress(&view, Qt::LeftButton, Qt::NoModifier, markerPosition);
		QTest::mouseMove(&view, draggedPosition);
		QTest::mouseRelease(&view, Qt::LeftButton, Qt::NoModifier, draggedPosition);

		const long expectedFrameOffset = static_cast<long>((-1.0 / view.width()) * FrameCount);
		const auto expectedValue = initialValue
			+ static_cast<float>(static_cast<double>(expectedFrameOffset) / sample.sampleSize());
		QVERIFY(startModel.value() < initialValue);
		QVERIFY(std::abs(startModel.value() - expectedValue) < 0.000001f);
	}

	// Cluster new-p9-572: an AudioFileProcessor with no sample holds SampleBuffer::emptyBuffer(),
	// so the view is built over a zero-frame sample. paintEvent divided the marker columns by the
	// empty visible range and converted the NaN to an int; UBSan's float-cast-overflow check (the
	// target carries it, with -fno-sanitize-recover) turns that undefined conversion into a failure.
	void emptySamplePaintsWithoutAFrameRatio()
	{
		Sample sample(SampleBuffer::emptyBuffer());
		QCOMPARE(sample.sampleSize(), std::size_t{0});

		FloatModel startModel(0.0f, 0.0f, 1.0f, 0.0000001f);
		FloatModel endModel(1.0f, 0.0f, 1.0f, 0.0000001f);
		FloatModel loopModel(0.5f, 0.0f, 1.0f, 0.0000001f);
		AudioFileProcessorWaveView::knob startKnob(nullptr);
		AudioFileProcessorWaveView::knob endKnob(nullptr);
		AudioFileProcessorWaveView::knob loopKnob(nullptr);
		startKnob.setModel(&startModel);
		endKnob.setModel(&endModel);
		loopKnob.setModel(&loopModel);

		AudioFileProcessorWaveView view(nullptr, 245, 75, &sample,
			&startKnob, &endKnob, &loopKnob);
		view.show();

		const auto painted = view.grab();
		QVERIFY(!painted.isNull());
		QCOMPARE(painted.size(), view.size());
		QCOMPARE(startModel.value(), 0.0f);
		QCOMPARE(endModel.value(), 1.0f);
		QCOMPARE(loopModel.value(), 0.5f);
	}

	// The same zero-frame sample in the drag path: slideSamplePointByFrames scaled the pixel offset
	// by sampleSize(), which is zero, and handed the NaN to the marker's model. fittedValue() does
	// not clamp NaN, so the model kept it.
	void draggingAMarkerOnAnEmptySampleKeepsTheModelFinite()
	{
		Sample sample(SampleBuffer::emptyBuffer());

		FloatModel startModel(0.0f, 0.0f, 1.0f, 0.0000001f);
		FloatModel endModel(1.0f, 0.0f, 1.0f, 0.0000001f);
		FloatModel loopModel(0.5f, 0.0f, 1.0f, 0.0000001f);
		AudioFileProcessorWaveView::knob startKnob(nullptr);
		AudioFileProcessorWaveView::knob endKnob(nullptr);
		AudioFileProcessorWaveView::knob loopKnob(nullptr);
		startKnob.setModel(&startModel);
		endKnob.setModel(&endModel);
		loopKnob.setModel(&loopModel);

		AudioFileProcessorWaveView view(nullptr, 245, 75, &sample,
			&startKnob, &endKnob, &loopKnob);
		view.show();
		view.grab();

		// The empty view keeps every marker column on the left edge, so this press is on the loop
		// marker and the move is a marker drag.
		QTest::mousePress(&view, Qt::LeftButton, Qt::NoModifier, QPoint(3, 37));
		QTest::mouseMove(&view, QPoint(9, 37));
		QTest::mouseRelease(&view, Qt::LeftButton, Qt::NoModifier, QPoint(9, 37));

		QVERIFY(std::isfinite(loopModel.value()));
		QCOMPARE(loopModel.value(), 0.5f);
	}

	// Reconfiguration: the empty state must not stick. Loading a sample into the Sample the view
	// points at and re-ranging the view has to paint again, through the same graph generation.
	void loadingASampleAfterAnEmptyOnePaintsAgain()
	{
		Sample sample(SampleBuffer::emptyBuffer());

		FloatModel startModel(0.0f, 0.0f, 1.0f, 0.0000001f);
		FloatModel endModel(1.0f, 0.0f, 1.0f, 0.0000001f);
		FloatModel loopModel(0.5f, 0.0f, 1.0f, 0.0000001f);
		AudioFileProcessorWaveView::knob startKnob(nullptr);
		AudioFileProcessorWaveView::knob endKnob(nullptr);
		AudioFileProcessorWaveView::knob loopKnob(nullptr);
		startKnob.setModel(&startModel);
		endKnob.setModel(&endModel);
		loopKnob.setModel(&loopModel);

		AudioFileProcessorWaveView view(nullptr, 245, 75, &sample,
			&startKnob, &endKnob, &loopKnob);
		view.show();
		view.grab();

		constexpr int SampleRate = 44100;
		std::vector<SampleFrame> frames(SampleRate, SampleFrame{0.5f, 0.5f});
		sample = Sample(std::make_shared<const SampleBuffer>(std::move(frames), SampleRate));

		view.updateSampleRange();
		view.update();

		const auto painted = view.grab();
		QVERIFY(!painted.isNull());
		QCOMPARE(painted.size(), view.size());
		QCOMPARE(sample.sampleSize(), std::size_t{SampleRate});
	}
};

QTEST_MAIN(AudioFileProcessorWaveViewTest)
#include "AudioFileProcessorWaveViewTest.moc"
