/*
 * MeterMeasureFileShortReadTest.cpp - cluster 5701: meter.measure_file must not
 *     report a measurement of the readable prefix of a file as the measurement
 *     of the whole file.
 *
 * A FLAC cut in half keeps a readable header (which promises N frames) but has no
 * bytes for the tail. libsndfile's reads then return fewer frames than asked;
 * the reader used to stop quietly and answer with the header's frame count. The
 * fixture is a byte truncation of a real file, so the test has no timing, no
 * threads and no disk race in it.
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
 * You should have received a copy of the GNU General Public License along
 * with this program (see COPYING); if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include <QtTest>

#include <cstdint>
#include <vector>

#include <sndfile.h>

#include <QDir>
#include <QFile>
#include <QString>
#include <QTemporaryDir>

#include "ControlMeterSupport.h"
#include "ControlRegistry.h"
#include "DeprecationHelper.h"

using namespace lmms;

namespace
{

constexpr int SampleRate = 44100;
constexpr sf_count_t FrameCount = SampleRate * 2;

//! A deterministic noise signal (a fixed LCG), so FLAC cannot compress it away and
//! the file is large enough that "half the bytes" is well inside the audio.
std::vector<short> makeNoise(int channels)
{
	std::vector<short> samples(static_cast<std::size_t>(FrameCount) * static_cast<std::size_t>(channels));
	std::uint32_t state = 12345u;
	for (short& sample : samples)
	{
		state = state * 1664525u + 1013904223u;
		sample = static_cast<short>((state >> 16) & 0x3fff) - 0x2000;
	}
	return samples;
}

bool writeFlac(const QString& path, int channels)
{
	SF_INFO info{};
	info.samplerate = SampleRate;
	info.channels = channels;
	info.format = SF_FORMAT_FLAC | SF_FORMAT_PCM_16;
	SNDFILE* file = sf_open(QFile::encodeName(path).constData(), SFM_WRITE, &info);
	if (file == nullptr) { return false; }
	const std::vector<short> samples = makeNoise(channels);
	const sf_count_t written = sf_writef_short(file, samples.data(), FrameCount);
	sf_close(file);
	return written == FrameCount;
}

//! Cuts \a path to its first half, bytes only. The header stays, so libsndfile
//! still opens it and still reports every frame the full file held.
bool truncateToHalf(const QString& path)
{
	QFile file(path);
	return file.open(QIODevice::ReadWrite) && file.resize(file.size() / 2);
}

} // namespace

class MeterMeasureFileShortReadTest : public QObject
{
	Q_OBJECT
private slots:
	void anIntactFileIsMeasuredWhole_data() { channelRows(); }
	void anIntactFileIsMeasuredWhole()
	{
		QFETCH(int, channels);
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString path = dir.filePath(QStringLiteral("whole.flac"));
		QVERIFY(writeFlac(path, channels));

		const ControlResult result = control::meterMeasureFile(path);
		QVERIFY2(result.ok, qPrintable(result.errorMessage));
		QCOMPARE(jsonInteger(result.result.value(QStringLiteral("frames"))), static_cast<qint64>(FrameCount));
	}

	void aTruncatedFileIsRefusedNotMeasured_data() { channelRows(); }
	void aTruncatedFileIsRefusedNotMeasured()
	{
		QFETCH(int, channels);
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString path = dir.filePath(QStringLiteral("short.flac"));
		QVERIFY(writeFlac(path, channels));
		QVERIFY(truncateToHalf(path));

		const ControlResult result = control::meterMeasureFile(path);
		QVERIFY2(!result.ok, "a half-read file was reported as a complete measurement");
		QCOMPARE(result.errorKind, ControlErrorKind::Refused);
		QVERIFY2(result.errorMessage.contains(QStringLiteral("frames")), qPrintable(result.errorMessage));
		QVERIFY(result.result.isEmpty());
	}

private:
	static void channelRows()
	{
		QTest::addColumn<int>("channels");
		QTest::newRow("mono") << 1;
		QTest::newRow("stereo") << 2;
	}
};

QTEST_GUILESS_MAIN(MeterMeasureFileShortReadTest)
#include "MeterMeasureFileShortReadTest.moc"
