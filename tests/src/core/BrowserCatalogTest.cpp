/*
 * BrowserCatalogTest.cpp - the browser's engine half: the metadata probe, the
 *                          persisted tag store, the query and the waveform peak
 *                          cache.
 *
 * This is the ctest the release contract asks for on the ENGINE side. The
 * command surface has its own suite (ControlBrowserCommandsTest) and the A16
 * undo proof lives there, because a tag's inverse is a command.
 *
 * The load-bearing cases, in the order the class defines them:
 *   - metadata comes from the file: a byte-written RIFF/WAVE whose rate,
 *     channel count, frame count and embedded INAM title are asserted exactly;
 *   - the tag store round-trips through the FILE, proved by clearing the
 *     in-memory store and reloading (a cache that never persisted would pass a
 *     same-process read but fail this);
 *   - the peak cache answers the burst at the right bucket, and a second call
 *     is a HIT while a changed file is a MISS - the cache is observable, not
 *     merely assumed;
 *   - the query cases (name, tag and metadata matching, the walk's bounds) live in
 *     BrowserCatalogQueryTest.cpp, split out to stay under the file-length ratchet.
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

#include <algorithm>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QString>
#include <QTemporaryDir>

#ifdef Q_OS_UNIX
#include <csignal>
#include <sys/resource.h>
#endif

#include "BrowserCatalog.h"
#include "BrowserPeakCache.h"
#include "BrowserTestSupport.h"

using namespace lmms;
using namespace browserfixture;

namespace
{

//! 20000/32768, the amplitude the fixture's burst carries in the float domain.
constexpr double kBurstAmplitude = 20000.0 / 32768.0;

/*! The bucket the fixture's burst lands in at the resolutions the tests read.
 *  With the default 2048-frame fixture and 32 buckets (64 frames each) the burst
 *  is exactly bucket 16; at 16 buckets (128 frames each) it is exactly bucket 8. */
constexpr int kBurstBucket32 = 16;
constexpr int kBurstBucket16 = 8;

QString writeFixture(const QString& directory, const QString& name, const WaveSpec& spec)
{
	const QString path = QDir(directory).filePath(name);
	writeWave(path, spec);
	return path;
}

QStringList tagListOf(const QString& path)
{
	return BrowserTagStore::instance().tagsOf(path);
}

//! Whether \a answer's bucket \a index carries the fixture's single-frame burst:
//! one sample of the burst's amplitude beside the silence around it.
bool bucketCarriesBurst(const BrowserPeakCache::Answer& answer, int index)
{
	if (index < 0 || index >= answer.peaks.size()) { return false; }
	const BrowserPeak& peak = answer.peaks.at(index);
	// The fixture alternates the burst's sign with the frame parity, so a
	// bucket that holds only the burst is that amplitude on one side and the
	// silence around it on the other.
	return qAbs(std::max(qAbs(peak.min), qAbs(peak.max)) - kBurstAmplitude) < 0.001
		&& qAbs(std::min(qAbs(peak.min), qAbs(peak.max))) < 0.001;
}

//! Whether \a answer's bucket \a index is silence, which a span that holds no
//! frame of the file - or only silent ones - has to be.
bool bucketIsSilent(const BrowserPeakCache::Answer& answer, int index)
{
	return index >= 0 && index < answer.peaks.size()
		&& qAbs(answer.peaks.at(index).max) < 0.001
		&& qAbs(answer.peaks.at(index).min) < 0.001;
}

/*! Writes a FLAC file whose STREAMINFO header declares \a declaredFrames frames
 *  and which carries no audio frames at all.
 *
 *  This is the shape of a file that was cut short - a partial copy, an aborted
 *  download, a stream whose payload never arrived. The header is intact, so the
 *  file opens and reports a length, and the decode yields nothing for it.
 *
 *  RIFF/WAVE cannot express this: libsndfile recomputes a WAV's length from the
 *  bytes actually present, so a WAV that lies in its `data` chunk still reads
 *  exactly as many frames as it holds. FLAC stores the total sample count in the
 *  header, and trusts it - which is exactly why an incomplete read has to be
 *  caught here rather than papered over.
 */
bool writeHeaderOnlyFlac(const QString& path, quint64 declaredFrames)
{
	const quint32 sampleRate = 48000;
	const quint8 channels = 1;
	const quint8 bitsPerSample = 16;

	QByteArray info;
	const auto push = [&info](quint32 value, int bytes)
	{
		for (int shift = (bytes - 1) * 8; shift >= 0; shift -= 8)
		{
			info.append(static_cast<char>((value >> shift) & 0xff));
		}
	};
	push(4096, 2);  // min block size
	push(4096, 2);  // max block size
	push(0, 3);     // min frame size (unknown)
	push(0, 3);     // max frame size (unknown)
	// Sample rate (20 bits), channels-1 (3), bits per sample - 1 (5) and the top
	// 4 bits of the 36-bit total sample count, packed across four bytes and then
	// the count's low 32 bits.
	info.append(static_cast<char>((sampleRate >> 12) & 0xff));
	info.append(static_cast<char>((sampleRate >> 4) & 0xff));
	info.append(static_cast<char>(((sampleRate & 0xf) << 4) | (((channels - 1) & 0x7) << 1)
		| (((bitsPerSample - 1) >> 4) & 0x1)));
	info.append(static_cast<char>((((bitsPerSample - 1) & 0xf) << 4) | ((declaredFrames >> 32) & 0xf)));
	push(static_cast<quint32>(declaredFrames & 0xffffffff), 4);
	info.append(QByteArray(16, '\0'));  // the MD5 of the unencoded audio
	if (info.size() != 34) { return false; }

	QByteArray out("fLaC", 4);
	out.append(static_cast<char>(0x80));  // last metadata block, type STREAMINFO
	// The block's length is a 24-bit big-endian count of the bytes that follow.
	for (int shift = 16; shift >= 0; shift -= 8)
	{
		out.append(static_cast<char>((info.size() >> shift) & 0xff));
	}
	out.append(info);

	QFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) { return false; }
	const bool written = file.write(out) == out.size();
	file.close();
	return written;
}

} // namespace

class BrowserCatalogTest : public QObject
{
	Q_OBJECT
private slots:

	void initTestCase()
	{
		QVERIFY2(m_dir.isValid(), "no temporary directory for the browser fixtures");
		m_wave = writeFixture(m_dir.path(), QStringLiteral("kick_48k.wav"), WaveSpec());
		writeText(QDir(m_dir.path()).filePath(QStringLiteral("notes.txt")),
			QStringLiteral("not audio"));
		QVERIFY2(QFileInfo::exists(m_wave), "the fixture wave was not written");
	}

	void cleanupTestCase()
	{
		// Leave the store pointed at a file inside the temporary tree, so nothing
		// outside it is read or written by the rest of this process.
		BrowserTagStore::instance().openAt(QDir(m_dir.path()).filePath(QStringLiteral("done.json")));
	}

#ifdef Q_OS_UNIX
	void textFixtureRejectsShortWrite()
	{
		constexpr rlim_t maxFileSize = 1;
		const QString path = QDir(m_dir.path()).filePath(QStringLiteral("partial.txt"));
		struct rlimit previousLimit{};
		struct sigaction previousAction{};
		struct sigaction ignoredAction{};
		ignoredAction.sa_handler = SIG_IGN;
		sigemptyset(&ignoredAction.sa_mask);

		const bool haveLimit = getrlimit(RLIMIT_FSIZE, &previousLimit) == 0;
		const bool haveSignalAction = haveLimit
			&& sigaction(SIGXFSZ, &ignoredAction, &previousAction) == 0;
		bool limitSet = false;
		bool writeSucceeded = false;
		if (haveSignalAction && previousLimit.rlim_max >= maxFileSize)
		{
			struct rlimit shortLimit = previousLimit;
			shortLimit.rlim_cur = maxFileSize;
			limitSet = setrlimit(RLIMIT_FSIZE, &shortLimit) == 0;
			if (limitSet)
			{
				writeSucceeded = writeText(path, QString(1024 * 1024, QLatin1Char('x')));
			}
		}

		const bool limitRestored = !limitSet || setrlimit(RLIMIT_FSIZE, &previousLimit) == 0;
		const bool signalRestored = !haveSignalAction
			|| sigaction(SIGXFSZ, &previousAction, nullptr) == 0;
		const qint64 partialSize = QFileInfo(path).size();

		QVERIFY(haveLimit);
		QVERIFY(haveSignalAction);
		QVERIFY(limitSet);
		QVERIFY(limitRestored);
		QVERIFY(signalRestored);
		QCOMPARE(partialSize, qint64(maxFileSize));
		QVERIFY(!writeSucceeded);
	}
#endif

	//! The probe reads the FILE. Every number here is in the fixture's own
	//! header, and the title is the embedded `LIST`/`INFO` tag.
	void metadataComesFromTheFile()
	{
		QString why;
		const BrowserMetadata probe = probeAudioMetadata(m_wave, &why);
		QVERIFY2(probe.valid, qPrintable(why));
		QCOMPARE(probe.sampleRate, 48000);
		QCOMPARE(probe.channels, 2);
		QCOMPARE(probe.frames, qint64(2048));
		QCOMPARE(probe.format, QStringLiteral("wav"));
		QCOMPARE(probe.encoding, QStringLiteral("pcm_16"));
		QCOMPARE(probe.durationSeconds, 2048.0 / 48000.0);
		QCOMPARE(probe.title, QStringLiteral("Kick Drum"));
		// The numeric facts are part of what a query may match on.
		QVERIFY(probe.searchableText().contains(QStringLiteral("48000")));
		QVERIFY(probe.searchableText().contains(QStringLiteral("kick drum")));
	}

	//! A file libsndfile cannot read is a typed result, not an empty success.
	void metadataRefusesWhatItCannotRead()
	{
		QString why;
		const BrowserMetadata probe = probeAudioMetadata(m_dir.path() + "/notes.txt", &why);
		QCOMPARE(probe.valid, false);
		QVERIFY2(!probe.error.isEmpty(), "an unreadable file reported no reason");
		QCOMPARE(probe.error, why);
		QVERIFY(probeAudioMetadata(m_dir.path() + "/absent.wav").valid == false);
	}

	//! The tag store persists to its file: clearing the in-memory store and
	//! reloading proves the write reached the disk, which a same-process read
	//! could not.
	void tagStoreRoundTripsThroughItsFile()
	{
		BrowserTagStore& store = BrowserTagStore::instance();
		const QString path = QDir(m_dir.path()).filePath(QStringLiteral("browser-tags.json"));
		QVERIFY(store.openAt(path));
		store.clear();
		QVERIFY(store.save());
		QVERIFY2(QFileInfo::exists(path), "the store was not written");

		QString why;
		QVERIFY2(store.add(m_wave, QStringLiteral("Bass"), &why), qPrintable(why));
		QVERIFY2(store.add(m_wave, QStringLiteral("loop")), "the second tag was refused");
		// Case-insensitively unique: "bass" is already there.
		QCOMPARE(store.add(m_wave, QStringLiteral("bass")), false);
		QCOMPARE(store.entryCount(), 1);
		QCOMPARE(tagListOf(m_wave).size(), 2);
		QCOMPARE(store.allTags().size(), 2);
		QCOMPARE(store.filesWithTag(QStringLiteral("BASS")), 1);

		store.clear();
		QCOMPARE(store.entryCount(), 0);
		QVERIFY2(store.load(), qPrintable(store.lastError()));
		QCOMPARE(tagListOf(m_wave), QStringList({QStringLiteral("Bass"), QStringLiteral("loop")}));

		// Removal drops the entry once its last tag is gone, and removing a tag
		// that is not there is a refusal rather than a no-op success.
		QVERIFY(store.remove(m_wave, QStringLiteral("loop"), &why));
		QCOMPARE(tagListOf(m_wave).size(), 1);
		QVERIFY(store.remove(m_wave, QStringLiteral("Bass"), &why));
		QCOMPARE(store.entryCount(), 0);
		QCOMPARE(store.remove(m_wave, QStringLiteral("Bass"), &why), false);
		QVERIFY(!why.isEmpty());
	}

	//! Tags are normalized before persistence, and whitespace cannot become a
	//! tag that disappears on the next load.
	void tagInputIsTrimmedAndWhitespaceOnlyTagsAreRefused()
	{
		BrowserTagStore& store = BrowserTagStore::instance();
		const QString path = QDir(m_dir.path()).filePath(QStringLiteral("whitespace-tags.json"));
		QVERIFY(store.openAt(path));
		store.clear();
		QVERIFY(store.save());

		QString why;
		QVERIFY2(!store.add(m_wave, QStringLiteral(" \t\n "), &why),
			"a whitespace-only tag was accepted");
		QVERIFY2(!why.isEmpty(), "refusing an empty tag reported no reason");
		QCOMPARE(store.entryCount(), 0);
		QVERIFY2(store.load(), qPrintable(store.lastError()));
		QVERIFY(store.tagsOf(m_wave).isEmpty());

		QVERIFY2(store.add(m_wave, QStringLiteral("  cymbal  "), &why), qPrintable(why));
		QCOMPARE(store.tagsOf(m_wave), QStringList({QStringLiteral("cymbal")}));
		store.clear();
		QVERIFY2(store.load(), qPrintable(store.lastError()));
		QCOMPARE(store.tagsOf(m_wave), QStringList({QStringLiteral("cymbal")}));
	}

	//! A store that cannot be parsed is refused loudly: silently starting from an
	//! empty library would destroy the one on disk at the next save.
	void unreadableStoreIsReported()
	{
		BrowserTagStore& store = BrowserTagStore::instance();
		const QString path = QDir(m_dir.path()).filePath(QStringLiteral("broken.json"));
		writeText(path, QStringLiteral("this is not JSON"));
		QCOMPARE(store.openAt(path), false);
		QVERIFY2(!store.lastError().isEmpty(), "a broken store reported no reason");
		QCOMPARE(store.entryCount(), 0);
		QVERIFY(store.openAt(QDir(m_dir.path()).filePath(QStringLiteral("browser-tags.json"))));
	}

	//! The peaks of the fixture: silence everywhere except bucket 10, which
	//! carries both a negative minimum and a positive maximum.
	void peaksLandInTheRightBucket()
	{
		BrowserPeakCache& cache = BrowserPeakCache::instance();
		cache.clear();
		BrowserPeakCache::Answer answer;
		QString why;
		QVERIFY2(cache.peaksFor(m_wave, 32, &answer, &why), qPrintable(why));

		QCOMPARE(answer.cached, false);
		QCOMPARE(answer.buckets, 32);
		QCOMPARE(answer.bucketFrames, qint64(64));
		QCOMPARE(answer.frames, qint64(2048));
		QCOMPARE(answer.channels, 2);
		QCOMPARE(answer.sampleRate, 48000);
		QCOMPARE(answer.peaks.size(), 32);

		const BrowserPeak burst = answer.peaks.at(kBurstBucket32);
		QVERIFY2(qAbs(burst.max - kBurstAmplitude) < 0.001, qPrintable(QString::number(burst.max)));
		QVERIFY2(qAbs(burst.min + kBurstAmplitude) < 0.001, qPrintable(QString::number(burst.min)));
		// The neighbours are the silence the fixture puts around the burst: 64
		// frames before it and 960 after it.
		QCOMPARE(answer.peaks.at(kBurstBucket32 - 1).max, 0.0f);
		QCOMPARE(answer.peaks.at(kBurstBucket32 - 1).min, 0.0f);
		QCOMPARE(answer.peaks.at(kBurstBucket32 + 1).max, 0.0f);
		QCOMPARE(answer.peaks.at(kBurstBucket32 + 1).min, 0.0f);
		QCOMPARE(answer.peaks.at(0).max, 0.0f);
		QCOMPARE(answer.peaks.at(answer.buckets - 1).min, 0.0f);
	}

	/*! A frame's peak lands in the bucket the answer reports for that frame:
	 *  bucket i covers frames [i * bucketFrames, (i + 1) * bucketFrames), so the
	 *  two numbers cannot disagree when the frame count is not a multiple of the
	 *  bucket count.
	 *
	 *  The five-frame file is smaller than BaseBuckets, so each stored peak is
	 *  exactly one frame and the assertion is about the aggregation alone. At
	 *  two buckets it reports three frames per bucket: frames 0-2 and 3-4. Its
	 *  only peak is at frame 2, the last frame of bucket 0 - an even split of
	 *  the stored peaks would put it in bucket 1 instead. The last case is
	 *  longer than BaseBuckets, where one stored peak holds more than one frame.
	 */
	void coarseBucketsCoverTheFramesTheyReport()
	{
		WaveSpec spec;
		spec.frames = 5;
		spec.channels = 1;
		spec.burstStartFrame = 2;
		spec.burstFrames = 1;
		const QString path = writeFixture(m_dir.path(), QStringLiteral("five-frames.wav"), spec);
		QVERIFY2(QFileInfo::exists(path), "the five-frame fixture was not written");

		BrowserPeakCache& cache = BrowserPeakCache::instance();
		cache.clear();
		BrowserPeakCache::Answer answer;
		QString why;

		QVERIFY2(cache.peaksFor(path, 2, &answer, &why), qPrintable(why));
		QCOMPARE(answer.frames, qint64(5));
		QCOMPARE(answer.buckets, 2);
		QCOMPARE(answer.bucketFrames, qint64(3));
		QCOMPARE(answer.peaks.size(), 2);
		QVERIFY2(bucketCarriesBurst(answer, 0), "frame 2 is one of the frames 0-2 the "
			"answer reports for bucket 0, so its peak belongs to bucket 0");
		QVERIFY2(bucketIsSilent(answer, 1), "bucket 0's report covers frame 2, so the "
			"silence of frames 3-4 leaves bucket 1 silent");

		// Four buckets of two frames: frame 2 opens bucket 1, and the fourth
		// span begins at frame 6, past the last frame of the file.
		QVERIFY2(cache.peaksFor(path, 4, &answer, &why), qPrintable(why));
		QCOMPARE(answer.buckets, 4);
		QCOMPARE(answer.bucketFrames, qint64(2));
		QCOMPARE(answer.peaks.size(), 4);
		QVERIFY2(bucketIsSilent(answer, 0), "frames 0-1 are silence");
		QVERIFY2(bucketCarriesBurst(answer, 1), "frame 2 is the first frame of the "
			"frames 2-3 the answer reports for bucket 1");
		QVERIFY2(bucketIsSilent(answer, 3), "bucket 3's report begins at frame 6, past "
			"the end of the file, so it covers no frame and is silence");

		// A file longer than BaseBuckets stores more than one frame per peak. At
		// three buckets of 684 frames, frame 683 is still bucket 0.
		WaveSpec longer;
		longer.frames = 2050;
		longer.channels = 1;
		longer.burstStartFrame = 683;
		longer.burstFrames = 1;
		const QString longPath = writeFixture(m_dir.path(), QStringLiteral("long-frame.wav"), longer);
		QVERIFY2(QFileInfo::exists(longPath), "the long fixture was not written");
		cache.clear();
		QVERIFY2(cache.peaksFor(longPath, 3, &answer, &why), qPrintable(why));
		QCOMPARE(answer.frames, qint64(2050));
		QCOMPARE(answer.buckets, 3);
		QCOMPARE(answer.bucketFrames, qint64(684));
		QVERIFY2(bucketCarriesBurst(answer, 0), "frame 683 is the last frame of the "
			"frames 0-683 the answer reports for bucket 0");
		cache.forget(longPath);
		cache.forget(path);
	}

	//! The cache is observable: the second call is a hit, and a file whose size
	//! changed is a miss whose answer is the new audio. A cache that always
	//! recomputed, or always answered from a stale entry, fails here.
	void theCacheHitsAndIsInvalidated()
	{
		BrowserPeakCache& cache = BrowserPeakCache::instance();
		cache.clear();
		// The counters are cumulative for the process, and an earlier slot has
		// already read this file, so the assertions are on the DELTAS.
		const int missesBefore = cache.missCount();
		const int hitsBefore = cache.hitCount();
		BrowserPeakCache::Answer answer;
		QString why;
		QVERIFY2(cache.peaksFor(m_wave, 32, &answer, &why), qPrintable(why));
		QCOMPARE(answer.cached, false);
		QCOMPARE(cache.missCount() - missesBefore, 1);
		QCOMPARE(cache.hitCount() - hitsBefore, 0);

		QVERIFY2(cache.peaksFor(m_wave, 32, &answer, &why), qPrintable(why));
		QCOMPARE(answer.cached, true);
		QCOMPARE(cache.hitCount() - hitsBefore, 1);
		QCOMPARE(cache.entryCount(), 1);

		// A coarser request is answered from the same entry, by aggregation.
		QVERIFY2(cache.peaksFor(m_wave, 16, &answer, &why), qPrintable(why));
		QCOMPARE(answer.cached, true);
		QCOMPARE(answer.buckets, 16);
		QCOMPARE(answer.bucketFrames, qint64(128));
		QVERIFY(qAbs(answer.peaks.at(kBurstBucket16).max - kBurstAmplitude) < 0.001);
		QCOMPARE(answer.peaks.at(kBurstBucket16 - 1).max, 0.0f);
		QCOMPARE(answer.peaks.at(kBurstBucket16 + 1).max, 0.0f);

		// The file changes underneath the cache (a different length, so the
		// invalidation does not depend on timestamp granularity).
		WaveSpec longer;
		longer.frames = 4096;
		QVERIFY(writeWave(m_wave, longer));
		QVERIFY2(cache.peaksFor(m_wave, 32, &answer, &why), qPrintable(why));
		QCOMPARE(answer.cached, false);
		QCOMPARE(answer.frames, qint64(4096));
		QCOMPARE(answer.bucketFrames, qint64(128));
		QCOMPARE(answer.peaks.at(kBurstBucket32 - 1).max, 0.0f);

		// With twice the frames the same 64-frame burst is exactly bucket 8.
		QVERIFY(qAbs(answer.peaks.at(kBurstBucket32 / 2).max - kBurstAmplitude) < 0.001);
		QCOMPARE(answer.peaks.at(kBurstBucket32 / 2 + 1).max, 0.0f);
		QVERIFY(writeWave(m_wave, WaveSpec()));
	}

	//! A same-size replacement whose modification time is restored must not be
	//! answered from the old entry: the peaks are the new (silent) audio.
	void aSameSizeReplacementWithRestoredTimeIsReanalysed()
	{
		BrowserPeakCache& cache = BrowserPeakCache::instance();
		cache.clear();
		BrowserPeakCache::Answer answer;
		QString why;
		QVERIFY2(cache.peaksFor(m_wave, 32, &answer, &why), qPrintable(why));
		QVERIFY(qAbs(answer.peaks.at(kBurstBucket32).max - kBurstAmplitude) < 0.001);
		QVERIFY(cache.isCurrent(m_wave));

		const QFileInfo before(m_wave);
		const QDateTime recorded = before.lastModified();
		const qint64 recordedSize = before.size();
		WaveSpec silent;
		silent.burstAmplitude = 0;
		QVERIFY(browserfixture::writeWave(m_wave, silent));
		QCOMPARE(QFileInfo(m_wave).size(), recordedSize);
		QFile replacement(m_wave);
		QVERIFY(replacement.open(QIODevice::ReadWrite));
		QVERIFY(replacement.setFileTime(recorded, QFileDevice::FileModificationTime));
		replacement.close();
		QCOMPARE(QFileInfo(m_wave).lastModified(), recorded);

		QVERIFY2(!cache.isCurrent(m_wave), "a same-size replacement with restored mtime still looks current");
		QVERIFY2(cache.peaksFor(m_wave, 32, &answer, &why), qPrintable(why));
		QCOMPARE(answer.cached, false);
		QVERIFY2(qAbs(answer.peaks.at(kBurstBucket32).max) < 0.001, "the burst of the replaced file is still served");
		QVERIFY(writeWave(m_wave, WaveSpec()));
	}

	//! A file with no audio in it is a refusal with a reason, never a flat line
	//! that claims to be the audio.
	void peaksAreRefusedForNonAudio()
	{
		BrowserPeakCache::Answer answer;
		QString why;
		QCOMPARE(BrowserPeakCache::instance().peaksFor(m_dir.path() + "/notes.txt", 30, &answer, &why),
			false);
		QVERIFY2(!why.isEmpty(), "a refused peak map carried no reason");
		QCOMPARE(BrowserPeakCache::instance().peaksFor(m_dir.path() + "/absent.wav", 30, &answer, &why),
			false);
		QVERIFY(!why.isEmpty());
	}

	//! The error out-parameter is optional: a caller that does not want a reason
	//! passes null, and every refusal path must return false rather than write
	//! through it.
	void peaksSurviveANullErrorOutput()
	{
		BrowserPeakCache& cache = BrowserPeakCache::instance();
		cache.clear();
		BrowserPeakCache::Answer answer;
		// A file libsndfile cannot read, a file that does not exist, and a path
		// that is a directory: three different refusals, none of them carrying a
		// reason to write.
		QCOMPARE(cache.peaksFor(m_dir.path() + "/notes.txt", 30, &answer, nullptr), false);
		QCOMPARE(cache.peaksFor(m_dir.path() + "/absent.wav", 30, &answer, nullptr), false);
		QCOMPARE(cache.peaksFor(m_dir.path(), 30, &answer, nullptr), false);
		// A caller that wants no answer gets false, and it says nothing.
		QCOMPARE(cache.peaksFor(m_dir.path() + "/absent.wav", 30, nullptr, nullptr), false);
		// The happy path still works with a null error out-parameter.
		QVERIFY(cache.peaksFor(m_wave, 32, &answer, nullptr));
		QCOMPARE(answer.peaks.size(), 32);
	}

	//! A file whose header promises more frames than it holds must be a refusal,
	//! not a peak map whose unread tail is silence.
	void peaksAreRefusedWhenTheFileIsShorterThanItsHeader()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		// The header claims 160 frames; the file carries a header and no audio
		// frames at all, so any frame libsndfile hands back is short of the promise.
		const QString path = QDir(dir.path()).filePath(QStringLiteral("short.flac"));
		QVERIFY2(writeHeaderOnlyFlac(path, 160), "the truncated fixture was not written");

		BrowserPeakCache& cache = BrowserPeakCache::instance();
		cache.clear();
		BrowserPeakCache::Answer answer;
		QString why;
		QCOMPARE(cache.peaksFor(path, 32, &answer, &why), false);
		QVERIFY2(!why.isEmpty(), "an incomplete read reported no reason");
		// A refused file is not cached as an entry that later reads as silence.
		cache.forget(path);
	}

	//! A file nested below the depth limit is one the walk never reaches. The
	//! answer has to SAY that: an omitted deep file reported as a complete result
	//! is a caller told its search of the library found everything there was.
	void reachingTheDepthLimitIsReportedAsTruncation()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());

		// kMaxDepth is 8, so a file 9 directories below the root is out of reach
		// while one 8 down is still found. Both are asserted, so this proves the
		// limit is where it is rather than merely that something was skipped.
		QString shallow = dir.path();
		QString deep = dir.path();
		for (int i = 0; i < 8; ++i)
		{
			shallow = QDir(shallow).filePath(QStringLiteral("d%1").arg(i));
			QVERIFY(QDir().mkpath(shallow));
			const QString deeper = QDir(deep).filePath(QStringLiteral("d%1").arg(i));
			QVERIFY(QDir().mkpath(deeper));
			deep = deeper;
		}
		QVERIFY(QDir().mkpath(QDir(deep).filePath(QStringLiteral("beyond"))));
		deep = QDir(deep).filePath(QStringLiteral("beyond"));
		WaveSpec spec;
		spec.title = QStringLiteral("Deep Kit");
		QVERIFY(writeWave(QDir(shallow).filePath(QStringLiteral("kit_at_limit.wav")), spec));
		QVERIFY(writeWave(QDir(deep).filePath(QStringLiteral("kit_too_deep.wav")), spec));

		BrowserQuery query;
		query.path = dir.path();
		query.text = QStringLiteral("kit");
		const BrowserQueryResult result = runBrowserQuery(query);
		QCOMPARE(result.matched, 1);
		QCOMPARE(result.items.size(), 1);
		QVERIFY(result.items.first().path.endsWith(QStringLiteral("kit_at_limit.wav")));
		QVERIFY2(result.truncated, "a file below the depth limit was skipped "
			"without the answer saying the walk was incomplete");
	}

private:
	QTemporaryDir m_dir;
	QString m_wave;
};

QTEST_GUILESS_MAIN(BrowserCatalogTest)
#include "BrowserCatalogTest.moc"
