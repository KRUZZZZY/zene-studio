/*
 * ExportWavDitherTest.cpp - does the TPDF dither reach a real WAV, and does the
 *                           default still write exactly the pre-change bytes?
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

// Definitions split from ExportWavDitherTest.cpp to keep the test focused and maintainable.

	//! cluster 3145: the interleaved writer (surround / writeInterleaved) used to
	//! add the dither and then TRUNCATE, which quantises every sub-LSB offset back
	//! out: digital silence stayed exactly zero and a +0.3 LSB input averaged
	//! ~0.045 LSB instead of 0.3. It must round like the SampleFrame path.
void ExportWavDitherTest::theInterleavedWriterKeepsTheDitherAtSilenceAndSubLsbLevels()
	{
		constexpr std::size_t frames = 8192;
		const std::vector<float> silence(frames, 0.0f);
		const double level = 0.3; // LSB
		const std::vector<float> subLsb(frames,
			static_cast<float>(level * ExportDither::lsbForBitDepth(16)));

		const std::vector<std::int16_t> zeroOut = writeInterleavedDithered(silence, "il-silence.wav");
		const std::vector<std::int16_t> lowOut = writeInterleavedDithered(subLsb, "il-sublsb.wav");
		QCOMPARE(zeroOut.size(), frames * 2);
		QCOMPARE(lowOut.size(), frames * 2);

		std::size_t nonZero = 0;
		double zeroSum = 0.0;
		for (const std::int16_t v : zeroOut) { nonZero += v != 0 ? 1 : 0; zeroSum += v; }
		double lowSum = 0.0;
		for (const std::int16_t v : lowOut) { lowSum += v; }
		const double zeroMean = zeroSum / static_cast<double>(zeroOut.size());
		const double lowMean = lowSum / static_cast<double>(lowOut.size());
		evidence("interleaved silence: non-zero samples", static_cast<double>(nonZero), zeroMean);
		evidence("interleaved +0.3 LSB: mean (want 0.3)", lowMean);

		// Rounding a TPDF offset on [-1, 1) LSB is non-zero for |d| >= 0.5: 25% of samples.
		QVERIFY2(nonZero > zeroOut.size() / 8, "TPDF dither vanished at digital silence");
		QVERIFY2(std::abs(zeroMean) < 0.05, "the silence error is biased");
		QVERIFY2(std::abs(lowMean - level) < 0.05, "the sub-LSB error is signal-dependent / biased");

		// Same seed, same draw order, same quantiser: the interleaved writer must
		// write exactly the bytes the SampleFrame writer writes.
		const QString viaFrames = writeWav(subLsb, true, OutputSettings::BitDepth::Depth16Bit, "il-ref.wav");
		QCOMPARE(readWavS16(viaFrames), lowOut);
	}

	//! Stereo 16-bit TPDF export of \p signal through writeInterleaved(); returns the samples read back.
std::vector<std::int16_t> ExportWavDitherTest::writeInterleavedDithered(const std::vector<float>& signal, const QString& name)
	{
		OutputSettings settings(44100, 160, OutputSettings::BitDepth::Depth16Bit,
			OutputSettings::StereoMode::Stereo);
		settings.setDither(true);
		ExportRenderSettings::setDither(true);
		const QString path = QDir(m_dir.path()).filePath(name);
		bool successful = false;
		{
			std::unique_ptr<AudioFileDevice> device(AudioFileWave::getInst(path, settings,
				DEFAULT_CHANNELS, Engine::audioEngine(), successful));
			if (device == nullptr || !successful) { return {}; }
			std::vector<float> interleaved;
			for (const float s : signal) { interleaved.push_back(s); interleaved.push_back(s); }
			device->writeInterleaved(interleaved.data(), static_cast<f_cnt_t>(signal.size()));
		}
		return readWavS16(path);
	}
