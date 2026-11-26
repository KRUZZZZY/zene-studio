/*
 * SampleBufferResampleTest.cpp - a whole buffer at another rate keeps its length and pitch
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

#include <QtTest>

#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <numbers>
#include <stdexcept>
#include <vector>

#include "DrumSynth.h"
#include "SampleBufferResample.h"

using namespace lmms;


namespace
{

std::vector<std::int16_t> renderDrumSynth(const QString& path, const char* level)
{
	const QByteArray settings = QStringLiteral(
		"[General]\nVersion=DrumSynth v2.0\nLevel=%1\nStretch=100\nTuning=0\nFilter=0\n"
		"FilterEnv=0,0 100,0\n\n[Tone]\nOn=1\nLevel=100\nF1=440\nF2=440\n"
		"Droop=0\nPhase=0\nEnvelope=0,100 1200,0\n")
		.arg(QLatin1String(level)).toUtf8();
	{
		QFile file(path);
		if (!file.open(QIODevice::WriteOnly) || file.write(settings) != settings.size()) { return {}; }
	}

	std::int16_t* samples = nullptr;
	const int frames = DrumSynth{}.GetDSFileSamples(path, samples, 1, 44100);
	const std::unique_ptr<std::int16_t[]> ownedSamples(samples);
	if (frames <= 0 || !ownedSamples) { return {}; }
	return {ownedSamples.get(), ownedSamples.get() + frames};
}

} // namespace


//! Engine audit E27: stem separation resamples a source to 44.1 kHz instead of refusing it, so
//! the resample must keep the audio's length in time and its pitch.
class SampleBufferResampleTest : public QObject
{
	Q_OBJECT

private slots:
	void aToneKeepsItsLengthAndPitch()
	{
		constexpr int InRate = 48000;
		constexpr int OutRate = 44100;
		constexpr double Hz = 1000.0;
		std::vector<SampleFrame> data(InRate / 2);  // half a second
		for (std::size_t i = 0; i < data.size(); ++i)
		{
			const auto v = static_cast<float>(std::sin(2.0 * std::numbers::pi * Hz * static_cast<double>(i) / InRate));
			data[i] = SampleFrame(v, v);
		}
		const auto input = std::make_shared<const SampleBuffer>(std::move(data), InRate);
		const auto output = resampleBuffer(input, OutRate);
		QCOMPARE(static_cast<int>(output->sampleRate()), OutRate);
		QVERIFY(std::abs(static_cast<int>(output->size()) - OutRate / 2) <= 1);
		// Pitch: count rising zero crossings over the settled middle - 1000 Hz for 0.25 s is 250.
		int crossings = 0;
		const std::size_t from = output->size() / 4;
		const std::size_t to = from + OutRate / 4;
		for (std::size_t i = from + 1; i < to; ++i)
		{
			if (output->data()[i - 1][0] < 0.0f && output->data()[i][0] >= 0.0f) { ++crossings; }
		}
		QVERIFY2(std::abs(crossings - 250) <= 1, qPrintable(QString::number(crossings)));
	}

	void aBufferAlreadyAtTheRateIsReturnedAsIs()
	{
		const auto input = std::make_shared<const SampleBuffer>(std::vector<SampleFrame>(100), 44100);
		QCOMPARE(resampleBuffer(input, 44100).get(), input.get());
	}

	//! Luna cluster 5285: the zero TARGET rate was rejected but a zero SOURCE rate was not,
	//! so the output/input ratio was an infinity and the output length an enormous (and
	//! meaningless) allocation request. A buffer that cannot state its rate is passed through
	//! untouched, exactly as the target-rate guard already does.
	void aBufferWithNoSourceRateIsPassedThroughUnchanged()
	{
		const auto input = std::make_shared<const SampleBuffer>(std::vector<SampleFrame>(4096), 0);
		QCOMPARE(input->sampleRate(), 0U);
		// Without the guard this divides by zero below and asks for a huge allocation.
		QCOMPARE(resampleBuffer(input, 44100).get(), input.get());
	}

	//! A zero TARGET rate is an invalid request, not a request to keep the input as it is. The
	//! resampler must report failure with nullptr, which callers already treat as "use the source".
	void zeroTargetRateIsRejected()
	{
		const auto input = std::make_shared<const SampleBuffer>(std::vector<SampleFrame>(4096), 44100);
		const auto output = resampleBuffer(input, 0);
		QVERIFY(output == nullptr);
		QVERIFY(output.get() != input.get());
	}

	//! Luna cluster new-p16-204: the target rate was checked only for zero, so a huge one sized the
	//! output by `frames * rate / sourceRate` (3 MB for four frames at the type's maximum) and then
	//! made the converter throw its "SRC ratio outside [1/256, 256] range" error. The `int` rate a
	//! SampleBuffer takes cannot represent it either, so it is an unusable rate and passes through.
	void aTargetRateNoBufferCanStoreIsPassedThroughUnchanged()
	{
		const auto input = std::make_shared<const SampleBuffer>(std::vector<SampleFrame>(4), 44100);
		std::shared_ptr<const SampleBuffer> output;
		try
		{
			output = resampleBuffer(input, std::numeric_limits<sample_rate_t>::max());
		}
		catch (const std::exception& error)
		{
			QFAIL(qPrintable(QStringLiteral("resampleBuffer threw on an extreme target rate: %1")
				.arg(QLatin1String(error.what()))));
		}
		QCOMPARE(output.get(), input.get());
	}

	//! The same guard, pinned without depending on the sign of the narrowing cast: 3000000000 Hz is
	//! above INT_MAX, so the `int` rate a SampleBuffer takes cannot represent it, yet it is only 1.5x
	//! the 2 GHz source, so the ratio is well inside the converter's window and only the storage
	//! bound can reject the request. Before the guard this resampled and returned a buffer at a rate
	//! it can hold only because its member is unsigned.
	void aTargetRateAboveIntMaxInsideTheRatioWindowIsPassedThrough()
	{
		constexpr auto SourceRate = static_cast<sample_rate_t>(2000000000);
		constexpr auto TargetRate = static_cast<sample_rate_t>(3000000000);
		static_assert(TargetRate > static_cast<sample_rate_t>(std::numeric_limits<int>::max()),
			"the case only pins the storage bound when the target rate is above INT_MAX");
		const auto input = std::make_shared<const SampleBuffer>(
			std::vector<SampleFrame>(16), static_cast<int>(SourceRate));
		std::shared_ptr<const SampleBuffer> output;
		try
		{
			output = resampleBuffer(input, TargetRate);
		}
		catch (const std::exception& error)
		{
			QFAIL(qPrintable(QStringLiteral("resampleBuffer threw at a 1.5x ratio: %1")
				.arg(QLatin1String(error.what()))));
		}
		QCOMPARE(output.get(), input.get());
	}

	void aResampledBufferDoesNotPointBackToTheUntransformedSourceFile()
	{
		const auto input = std::make_shared<const SampleBuffer>(
			std::vector<SampleFrame>(4096), 48000, QStringLiteral("source.wav"));
		const auto output = resampleBuffer(input, 44100);
		QVERIFY(output.get() != input.get());
		QVERIFY(output->audioFile().isEmpty());
	}

	void aNonfiniteDrumSynthLevelUsesTheDefaultGain()
	{
		QTemporaryDir directory;
		QVERIFY(directory.isValid());
		const auto expected = renderDrumSynth(directory.filePath(QStringLiteral("default.ds")), "0");
		const auto actual = renderDrumSynth(directory.filePath(QStringLiteral("nan.ds")), "nan");
		QVERIFY(!expected.empty());
		QVERIFY(std::any_of(expected.begin(), expected.end(), [](std::int16_t sample) { return sample != 0; }));
		QVERIFY(actual == expected);
	}

	void negativeDrumSynthDistortionRateDoesNotHang()
	{
		QTemporaryDir tempDir;
		QVERIFY(tempDir.isValid());
		QFile file(tempDir.filePath(QStringLiteral("invalid-rate.ds")));
		QVERIFY(file.open(QIODevice::WriteOnly));
		const QByteArray fixture = R"([General]
Version=DrumSynth v2.0
Stretch=100
[Distortion]
On=1
Bits=0
Rate=-1
)";
		QCOMPARE(file.write(fixture), static_cast<qint64>(fixture.size()));
		file.close();

		QProcess renderer;
		renderer.start(QCoreApplication::applicationFilePath(),
			{QStringLiteral("--render-drumsynth"), file.fileName()});
		QVERIFY(renderer.waitForStarted(5000));
		const bool completed = renderer.waitForFinished(3000);
		if (!completed)
		{
			renderer.kill();
			QVERIFY(renderer.waitForFinished(5000));
		}
		QVERIFY2(completed, "DrumSynth rendering stalled on Rate=-1");
		QCOMPARE(renderer.exitStatus(), QProcess::NormalExit);
		QCOMPARE(renderer.exitCode(), 0);
	}
};

int main(int argc, char* argv[])
{
	QCoreApplication app(argc, argv);
	if (app.arguments().size() == 3 && app.arguments().at(1) == QStringLiteral("--render-drumsynth"))
	{
		std::int16_t* wave = nullptr;
		DrumSynth drumSynth;
		const int samples = drumSynth.GetDSFileSamples(app.arguments().at(2), wave, 1, 44100);
		delete[] wave;
		return samples > 0 ? 0 : 1;
	}

	SampleBufferResampleTest test;
	return QTest::qExec(&test, argc, argv);
}
#include "SampleBufferResampleTest.moc"
