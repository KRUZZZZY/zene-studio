/*
 * WaveformPeaksTest.cpp - the waveform lane's pure parts (Q050-523): bucket math, the pyramid against a
 * brute-force scan, the float32 layout, the handle directory rules and the LRU bounds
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

#include <random>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include <sndfile.h>

#include "SampleBuffer.h"
#include "TaskCenter.h"
#include "WaveformHandles.h"
#include "WaveformPeaks.h"
#include "WaveformPyramids.h"

using namespace lmms;
using namespace lmms::waveform;

namespace
{

//! Frames that end inside an entry at every level, so the partial last entries are exercised.
constexpr std::int64_t SyntheticFrames = 3 * 65536 + 12345;

std::shared_ptr<const SampleBuffer> synthetic(std::int64_t frames, unsigned seed)
{
	std::mt19937 random(seed);
	std::uniform_real_distribution<float> value(-1.0f, 1.0f);
	std::vector<SampleFrame> data(static_cast<std::size_t>(frames));
	for (auto& frame : data) { frame = SampleFrame(value(random), value(random)); }
	return std::make_shared<const SampleBuffer>(std::move(data), 44100);
}

FramePeak bruteForce(const SampleBuffer& buffer, std::int64_t begin, std::int64_t end)
{
	FramePeak peak;
	for (std::int64_t i = begin; i < end; ++i) { peak.addFrame(buffer.data()[i].left(), buffer.data()[i].right()); }
	return peak;
}

//! Writes interleaved 16-bit PCM; returns the frames as libsndfile will read them back (value / 32768).
std::vector<float> writeWav(const QString& path, int channels, std::int64_t frames)
{
	SF_INFO info{};
	info.samplerate = 48000;
	info.channels = channels;
	info.format = SF_FORMAT_WAV | SF_FORMAT_PCM_16;
	SNDFILE* file = sf_open(path.toLocal8Bit().constData(), SFM_WRITE, &info);
	std::vector<short> pcm(static_cast<std::size_t>(frames * channels));
	std::vector<float> expected;
	for (std::size_t i = 0; i < pcm.size(); ++i) { pcm[i] = static_cast<short>((i * 7919) % 65536 - 32768); }
	sf_writef_short(file, pcm.data(), frames);
	sf_close(file);
	for (std::int64_t f = 0; f < frames; ++f)
	{
		const std::size_t at = static_cast<std::size_t>(f * channels);
		expected.push_back(pcm[at] / 32768.0f);
		expected.push_back(pcm[at + (channels > 1 ? 1 : 0)] / 32768.0f);
	}
	return expected;
}

std::shared_ptr<const PeakPyramid> pyramidOf(std::int64_t frames)
{
	auto pyramid = std::make_shared<PeakPyramid>();
	BufferSource source(synthetic(frames, 7));
	pyramid->build(source, nullptr, nullptr);
	return pyramid;
}

} // namespace

class WaveformPeaksTest : public QObject
{
	Q_OBJECT
private slots:
	void rangesAreClampedAndBucketsNeverOutnumberFrames()
	{
		QCOMPARE(clampRange(1000, -50, 400).start, std::int64_t{0});
		QCOMPARE(clampRange(1000, 900, 5000).end, std::int64_t{1000});
		QVERIFY(clampRange(1000, 1200, 1300).empty());
		QVERIFY(clampRange(1000, 500, 400).empty());
		QCOMPARE(bucketCount({0, 4410}, 8192), 4410);   // fewer frames than buckets: one a frame
		QCOMPARE(bucketCount({0, 1000000}, 99999), MaxBuckets);
		QCOMPARE(bucketCount({0, 1000000}, 0), 1);
	}

	void bucketEdgesTileTheRangeWithWidthsOneFrameApart()
	{
		const Range range{1234, 1234 + 1000003};
		for (const int buckets : {1, 7, 2048, 8192})
		{
			QCOMPARE(bucketEdge(range, buckets, 0), range.start);
			QCOMPARE(bucketEdge(range, buckets, buckets), range.end);
			std::int64_t narrowest = range.length(), widest = 0;
			for (int i = 0; i < buckets; ++i)
			{
				const std::int64_t width = bucketEdge(range, buckets, i + 1) - bucketEdge(range, buckets, i);
				narrowest = std::min(narrowest, width);
				widest = std::max(widest, width);
			}
			QVERIFY(widest - narrowest <= 1);
			QVERIFY(narrowest >= 1);
		}
	}

	void thePyramidEqualsABruteForceScanForRandomRanges()
	{
		const auto buffer = synthetic(SyntheticFrames, 1);
		BufferSource source(buffer);
		PeakPyramid pyramid;
		QVERIFY(pyramid.build(source, nullptr, nullptr));
		QCOMPARE(pyramid.levelEntries(0), static_cast<int>((SyntheticFrames + 255) / 256));
		QCOMPARE(pyramid.levelEntries(2), 4);
		std::mt19937 random(42);
		std::uniform_int_distribution<std::int64_t> frame(0, SyntheticFrames);
		for (int trial = 0; trial < 400; ++trial)
		{
			std::int64_t a = frame(random), b = frame(random);
			if (trial % 5 == 0) { b = SyntheticFrames; }  // ranges that run into the partial last entries
			if (trial % 7 == 0) { a = (a / 4096) * 4096; } // and ranges that start on a level boundary
			if (a > b) { std::swap(a, b); }
			if (a == b) { continue; }
			FramePeak got;
			QVERIFY(pyramid.peakOf(source, a, b, &got));
			QVERIFY2(got == bruteForce(*buffer, a, b), qPrintable(QStringLiteral("range [%1, %2)").arg(a).arg(b)));
		}
	}

	void pyramidBucketsEqualScannedBuckets()
	{
		const auto buffer = synthetic(SyntheticFrames, 2);
		BufferSource source(buffer);
		PeakPyramid pyramid;
		QVERIFY(pyramid.build(source, nullptr, nullptr));
		std::mt19937 random(9);
		std::uniform_int_distribution<std::int64_t> frame(0, SyntheticFrames);
		std::uniform_int_distribution<int> bucketsOf(1, MaxBuckets);
		for (int trial = 0; trial < 40; ++trial)
		{
			std::int64_t a = frame(random), b = frame(random);
			if (a > b) { std::swap(a, b); }
			const Range range{a, b + 1};
			const int buckets = bucketCount(range, bucketsOf(random));
			std::vector<FramePeak> fromPyramid, fromScan;
			QVERIFY(pyramid.peaks(source, range, buckets, &fromPyramid));
			QVERIFY(peaksByScan(source, range, buckets, &fromScan));
			QVERIFY(fromPyramid == fromScan);
		}
	}

	void aCancelledBuildStops()
	{
		BufferSource source(synthetic(SyntheticFrames, 3));
		std::atomic<bool> cancel{true};
		PeakPyramid pyramid;
		QVERIFY(!pyramid.build(source, &cancel, nullptr));
	}

	void aFileReadsAsTheBufferWouldHoldIt()
	{
		QTemporaryDir dir;
		for (const int channels : {1, 2, 3})
		{
			const QString path = dir.filePath(QStringLiteral("f%1.wav").arg(channels));
			const std::vector<float> expected = writeWav(path, channels, 70000);
			FileSource file(path);
			QVERIFY(file.open());
			QCOMPARE(file.frames(), std::int64_t{70000});
			QCOMPARE(file.channels(), channels);
			std::vector<float> got(2 * 1000);
			QVERIFY(file.read(65000, 1000, got.data()));  // mono is dual-mono; more than two channels keep the first two
			QVERIFY(std::equal(got.begin(), got.end(), expected.begin() + 2 * 65000));
		}
		FileSource missing(dir.filePath(QStringLiteral("none.wav")));
		QVERIFY(!missing.open());
		QVERIFY(!missing.error().isEmpty());
	}

	void theWireLayoutIsLittleEndianFloat32InBucketChannelOrder()
	{
		FramePeak peak;
		peak.addFrame(1.0f, -0.5f);
		peak.addFrame(-1.0f, 0.25f);
		const std::vector<float> split = flattenPeaks({peak}, Channels::Split);
		QCOMPARE(split, (std::vector<float>{-1.0f, 1.0f, -0.5f, 0.25f}));
		QCOMPARE(flattenPeaks({peak}, Channels::Mix), (std::vector<float>{-0.375f, 0.25f}));
		const QByteArray bytes = toFloat32LE({1.0f, -2.0f});
		QCOMPARE(bytes, QByteArray::fromHex("0000803f000000c0"));
		QCOMPARE(fromFloat32LE(bytes), (std::vector<float>{1.0f, -2.0f}));
		QCOMPARE(pcmForChannels({0.5f, -0.25f, 1.0f, 1.0f}, Channels::Mix), (std::vector<float>{0.125f, 1.0f}));
	}

	void handlesLiveInAPrivateDirectoryAndRelease()
	{
		QTemporaryDir parent;
		HandleStore store(parent.path(), 4, 1000);
		HandleStore::Handle handle;
		QString error;
		QVERIFY(store.write(QByteArray(100, 'x'), &handle, &error));
		QVERIFY(HandleStore::wellFormed(handle.id));
		const QFileInfo dir(store.directory());
		QCOMPARE(dir.absolutePath(), QFileInfo(parent.path()).absoluteFilePath());
		QCOMPARE(QFileInfo(handle.path).absolutePath(), dir.absoluteFilePath());
		QCOMPARE(QFileInfo(handle.path).size(), qint64{100});
#ifndef _WIN32
		QCOMPARE(QFile::permissions(store.directory()) & (QFile::ReadGroup | QFile::ReadOther | QFile::WriteGroup
			| QFile::WriteOther | QFile::ExeGroup | QFile::ExeOther), QFile::Permissions());
#endif
		QVERIFY(store.release(handle.id, &error));
		QVERIFY(!QFile::exists(handle.path));
		QVERIFY(!store.release(handle.id, &error));                       // released already
		QVERIFY(!store.release(QStringLiteral("../../etc/passwd"), &error)); // no argument names a path
		QVERIFY(!HandleStore::wellFormed(QStringLiteral("0123456789ABCDEF0123456789abcdef")));
		const QString made = store.directory();
		store.clear();
		QVERIFY(!QFileInfo::exists(made));
	}

	void theStoreIsBoundedByCountAndBytes()
	{
		QTemporaryDir parent;
		HandleStore store(parent.path(), 3, 1000);
		QList<HandleStore::Handle> made;
		QString error;
		for (int i = 0; i < 4; ++i)
		{
			HandleStore::Handle handle;
			QVERIFY(store.write(QByteArray(100, 'a'), &handle, &error));
			made.append(handle);
		}
		QCOMPARE(store.count(), 3);
		QVERIFY(!QFile::exists(made[0].path));  // the oldest went first
		HandleStore::Handle big;
		QVERIFY(store.write(QByteArray(900, 'b'), &big, &error));
		QCOMPARE(store.count(), 2);              // bytes: the two oldest went, 100 + 900 is the cap exactly
		QCOMPARE(store.bytes(), qint64{1000});
		QVERIFY(!QFile::exists(made[2].path));
		QVERIFY(QFile::exists(made[3].path));
		QVERIFY(!store.write(QByteArray(1001, 'c'), &big, &error));  // over the cap alone
		QCOMPARE(QDir(store.directory()).entryList(QDir::Files).size(), 2);
	}

	void aDirectoryReplacedByALinkIsNotWrittenThrough()
	{
#ifndef _WIN32
		QTemporaryDir parent, elsewhere;
		HandleStore store(parent.path(), 4, 1000);
		HandleStore::Handle first, second;
		QString error;
		QVERIFY(store.write(QByteArray(10, 'a'), &first, &error));
		const QString dir = store.directory();
		QVERIFY(QDir(dir).removeRecursively());
		QVERIFY(QFile::link(elsewhere.path(), dir));
		QVERIFY(store.write(QByteArray(10, 'b'), &second, &error));
		QVERIFY(store.directory() != dir);
		QCOMPARE(QDir(elsewhere.path()).entryList(QDir::Files).size(), 0);
		store.clear();
		QVERIFY(QFileInfo(elsewhere.path()).isDir());  // the link's target survives the clear
		QFile::remove(dir);
#endif
	}

	void theLruKeepsItsByteCapAndEvictsTheLeastRecent()
	{
		const auto one = pyramidOf(100000);
		PyramidLru lru(one->bytes() * 2 + 10);
		lru.insert(QStringLiteral("a"), pyramidOf(100000));
		lru.insert(QStringLiteral("b"), pyramidOf(100000));
		QVERIFY(lru.find(QStringLiteral("a")) != nullptr);  // a is now the most recent
		lru.insert(QStringLiteral("c"), pyramidOf(100000));
		QVERIFY(lru.contains(QStringLiteral("a")) && lru.contains(QStringLiteral("c")));
		QVERIFY(!lru.contains(QStringLiteral("b")));
		QVERIFY(lru.bytes() <= lru.cap());
		lru.insert(QStringLiteral("huge"), pyramidOf(3000000));  // over the cap alone: kept, alone
		QCOMPARE(lru.count(), 1);
		QVERIFY(lru.contains(QStringLiteral("huge")));
	}

	void aBuildRunsAsATaskAndAStaleIdentityIsDropped()
	{
		auto& pyramids = WaveformPyramids::instance();
		auto buffer = synthetic(SyntheticFrames, 4);
		const auto factory = [buffer](QString*) -> std::unique_ptr<FrameSource> { return std::make_unique<BufferSource>(buffer); };
		const auto first = pyramids.lookup(QStringLiteral("k"), buffer, factory, QStringLiteral("t"));
		QVERIFY(!first.pyramid);
		QVERIFY(first.task > 0);
		QVERIFY(pyramids.waitForWorkerForTesting(10000));
		QTRY_VERIFY_WITH_TIMEOUT(pyramids.lookup(QStringLiteral("k"), buffer, factory, QStringLiteral("t")).pyramid != nullptr, 5000);
		bool listed = false;
		for (const TaskInfo& task : TaskCenter::instance().tasks()) { listed |= task.id == first.task && task.kind == QStringLiteral("waveform_pyramid"); }
		QVERIFY(listed);
		auto other = synthetic(1000, 5);  // the same key now names a different buffer: the cached pyramid is stale
		const auto stale = pyramids.lookup(QStringLiteral("k"), other, factory, QStringLiteral("t"));
		QVERIFY(!stale.pyramid);
		QVERIFY(pyramids.waitForWorkerForTesting(10000));
	}
};

QTEST_GUILESS_MAIN(WaveformPeaksTest)
#include "WaveformPeaksTest.moc"
