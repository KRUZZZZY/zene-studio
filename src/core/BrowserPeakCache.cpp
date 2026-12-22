/*
 * BrowserPeakCache.cpp - the streaming peak reader behind the browser's
 *                        waveform cache.
 *
 * The file is walked once, in blocks, and reduced to at most BaseBuckets
 * min/max pairs. Nothing is held beyond that: a 30-minute stereo file costs the
 * same ~16 KiB as a one-second blip, which is the property the clip view's
 * thumbnail cache gets from `zoomOut()` and this one gets from never storing
 * more than the ladder's top rung.
 *
 * The sample values are the interleaved floats libsndfile hands back (PCM is
 * normalised to -1..1), which is the same quantity SampleThumbnail aggregates -
 * see include/BrowserPeakCache.h for why that class's cache could not be reused.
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

#include "BrowserPeakCache.h"

#include <algorithm>
#include <limits>
#include <utility>

#include <QByteArray>
#include <QDataStream>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QVector>

#include "BrowserCatalog.h"

#include <sndfile.h>

namespace lmms
{

namespace
{

//! Frames read per pass. Big enough that the syscall overhead disappears,
//! small enough that the block is a few hundred KiB at most.
constexpr int kReadBlockFrames = 4096;

//! Fingerprint sampling: windows/runs spread over the file, each this long.
constexpr qint64 kFingerprintRuns = 8;
constexpr qint64 kFingerprintRunBytes = 4096;
constexpr qint64 kFingerprintMaxBytes = kFingerprintRuns * kFingerprintRunBytes;

/*! Reduces the base-resolution peaks to \a buckets output buckets, bucket i
 *  covering the frames [i * \a bucketFrames, (i + 1) * \a bucketFrames) that the
 *  answer reports for it - the two cannot disagree when the frame count is not a
 *  multiple of the bucket count, which an even split of the stored peaks got
 *  wrong.
 *
 *  A bucket whose span begins past the last frame covers no frame and is
 *  silence, the same {0, 0} peaksFromBounds gives a bucket no frame landed in.
 *  A span boundary that falls inside one stored peak gives that peak to both
 *  neighbours: it can widen a bucket by one stored peak (frames / BaseBuckets
 *  frames of a long file), but a frame in the bucket is never dropped.
 */
QList<BrowserPeak> aggregatePeaks(const QList<BrowserPeak>& base, qint64 frames,
	qint64 bucketFrames, int buckets)
{
	QList<BrowserPeak> out;
	if (base.isEmpty() || buckets <= 0) { return out; }
	const qint64 stored = base.size();
	out.reserve(buckets);
	for (int i = 0; i < buckets; ++i)
	{
		const qint64 firstFrame = static_cast<qint64>(i) * bucketFrames;
		BrowserPeak merged;
		if (firstFrame < frames)
		{
			const qint64 lastFrame = std::min(firstFrame + bucketFrames, frames) - 1;
			// The stored peak a frame belongs to, the same partition
			// bucketOf() used to store it.
			const int begin = static_cast<int>(std::clamp<qint64>(
				firstFrame * stored / frames, 0, stored - 1));
			const int end = static_cast<int>(std::clamp<qint64>(
				lastFrame * stored / frames, begin, stored - 1));
			merged = base.at(begin);
			for (int j = begin + 1; j <= end; ++j)
			{
				const BrowserPeak& peak = base.at(j);
				merged.min = std::min(merged.min, peak.min);
				merged.max = std::max(merged.max, peak.max);
			}
		}
		out.append(merged);
	}
	return out;
}

//! The bucket a frame belongs to, clamped into range: a file whose header
//! under-reports its length would otherwise index past the array.
int bucketOf(qint64 frame, qint64 frames, int buckets)
{
	if (frames <= 0) { return 0; }
	return std::clamp(static_cast<int>(frame * buckets / frames), 0, buckets - 1);
}

//! The lowest and highest interleaved sample per bucket, over \a frames of
//! \a file, read in blocks. Split out of compute() so each function stays inside
//! this fork's per-method complexity target: the sweep is four loops deep as it
//! stands, and adding the header arithmetic to it measures over 10.
//!
//! Returns the number of frames actually read. A header that promises more
//! frames than the file holds reads short, and the caller must be able to tell:
//! the buckets the missing frames would have filled are still at their initial
//! +/-infinity, which peaksFromBounds would report as silence.
qint64 accumulatePeaks(SNDFILE* file, qint64 frames, int channels, QVector<float>* lowest,
	QVector<float>* highest, const std::atomic<bool>* cancel, std::atomic<double>* progress)
{
	const int buckets = static_cast<int>(lowest->size());
	QVector<float> block(kReadBlockFrames * channels);
	qint64 frame = 0;
	while (frame < frames)
	{
		if (cancel != nullptr && cancel->load()) { break; }
		const sf_count_t read = sf_readf_float(file, block.data(), kReadBlockFrames);
		if (read <= 0) { break; }
		for (sf_count_t i = 0; i < read; ++i)
		{
			const int bucket = bucketOf(frame + i, frames, buckets);
			for (int channel = 0; channel < channels; ++channel)
			{
				// The index is an int: the block is at most
				// kReadBlockFrames * channels frames, and Qt5's QVector::operator[]
				// takes an int while Qt6's takes a qsizetype.
				const float sample = block[static_cast<int>(i) * channels + channel];
				(*lowest)[bucket] = std::min((*lowest).at(bucket), sample);
				(*highest)[bucket] = std::max((*highest).at(bucket), sample);
			}
		}
		frame += read;
		if (progress != nullptr) { progress->store(static_cast<double>(frame) / static_cast<double>(frames)); }
	}
	return frame;
}

//! Writes \a message through \a error, which a caller may legitimately leave
//! null: peaksFor()'s error is an optional "tell me why", not a required out.
void setError(QString* error, const QString& message)
{
	if (error != nullptr) { *error = message; }
}

//! Up to \a kFingerprintRuns windows of \a kFingerprintRunBytes spread over a
//! \a size-byte file (the first window starts at 0). Empty when sampling fails.
QByteArray sampleContent(const QString& path, qint64 size)
{
	if (size < 0) { return {}; }
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly)) { return {}; }
	QByteArray sampled;
	sampled.reserve(static_cast<qsizetype>(std::min<qint64>(size, kFingerprintMaxBytes)));
	const qint64 runs = size == 0 ? 0 : std::min(kFingerprintRuns, (size + kFingerprintRunBytes - 1) / kFingerprintRunBytes);
	for (qint64 run = 0; run < runs; ++run)
	{
		const qint64 offset = runs <= 1 ? 0 : run * (size - kFingerprintRunBytes) / (runs - 1);
		const qint64 at = std::clamp(offset, qint64(0), std::max<qint64>(0, size - kFingerprintRunBytes));
		if (!file.seek(at)) { return {}; }
		const QByteArray block = file.read(kFingerprintRunBytes);
		if (block.isEmpty()) { return {}; }
		sampled += block;
	}
	return sampled;
}

//! The stored peaks. A bucket no frame landed in (a short file, a truncated
//! tail) is silence, not +/-infinity: the waveform is flat there.
QList<BrowserPeak> peaksFromBounds(const QVector<float>& lowest, const QVector<float>& highest)
{
	QList<BrowserPeak> out;
	out.reserve(lowest.size());
	for (int i = 0; i < lowest.size(); ++i)
	{
		if (lowest.at(i) <= highest.at(i)) { out.append(BrowserPeak{lowest.at(i), highest.at(i)}); }
		else { out.append(BrowserPeak{0.0f, 0.0f}); }
	}
	return out;
}

} // namespace

BrowserPeak browserPeakForFrameSpan(const QList<BrowserPeak>& peaks, qint64 frames,
	qint64 bucketFrames, qint64 firstFrame, qint64 lastFrame)
{
	BrowserPeak merged;
	if (peaks.isEmpty() || frames <= 0 || bucketFrames <= 0) { return merged; }
	// The frames are clamped into the file, so a column of a renderer that is
	// wider than the file still reads a bucket that carries a frame of it.
	const qint64 first = std::clamp<qint64>(firstFrame, 0, frames - 1);
	const qint64 last = std::clamp<qint64>(lastFrame, first, frames - 1);
	const int stored = peaks.size();
	const int begin = static_cast<int>(std::clamp<qint64>(first / bucketFrames, 0, stored - 1));
	const int end = static_cast<int>(std::clamp<qint64>(last / bucketFrames, begin, stored - 1));
	merged = peaks.at(begin);
	for (int i = begin + 1; i <= end; ++i)
	{
		merged.min = std::min(merged.min, peaks.at(i).min);
		merged.max = std::max(merged.max, peaks.at(i).max);
	}
	return merged;
}

BrowserPeakCache& BrowserPeakCache::instance()
{
	static BrowserPeakCache cache;
	return cache;
}

bool BrowserPeakCache::computeFor(const QString& path, const std::atomic<bool>* cancel,
	std::atomic<double>* progress, Entry* entry, QString* error)
{
	SF_INFO info{};
	const QByteArray encoded = QFile::encodeName(path);
	SNDFILE* file = sf_open(encoded.constData(), SFM_READ, &info);
	if (file == nullptr)
	{
		setError(error, QString::fromUtf8(sf_strerror(nullptr)));
		return false;
	}
	if (info.frames <= 0 || info.channels <= 0)
	{
		// A peak map is placed against the file's length; a stream whose length
		// is not in its header cannot be mapped, and guessing one would draw a
		// waveform that is not the file's.
		setError(error, QStringLiteral("%1 carries no usable length in its header "
			"(frames=%2, channels=%3)").arg(path).arg(info.frames).arg(info.channels));
		sf_close(file);
		return false;
	}

	const qint64 frames = static_cast<qint64>(info.frames);
	const int channels = info.channels;
	const int buckets = static_cast<int>(std::min<qint64>(BaseBuckets, frames));

	QVector<float> lowest(buckets, std::numeric_limits<float>::infinity());
	QVector<float> highest(buckets, -std::numeric_limits<float>::infinity());
	const qint64 read = accumulatePeaks(file, frames, channels, &lowest, &highest, cancel, progress);
	sf_close(file);
	if (cancel != nullptr && cancel->load())
	{
		setError(error, QStringLiteral("the analysis of %1 was cancelled").arg(path));
		return false;
	}
	if (read < frames)
	{
		// The header promised more frames than the file could give. The buckets
		// the missing frames would have filled are untouched, and peaksFromBounds
		// would turn that into a flat line presented as the file's own silence -
		// so an incomplete read is a refusal, not a shorter waveform.
		setError(error, QStringLiteral("%1 decoded only %2 of the %3 frames its header "
			"declares").arg(path).arg(read).arg(frames));
		return false;
	}

	entry->path = path;
	entry->sampleRate = info.samplerate;
	entry->channels = channels;
	entry->frames = frames;
	entry->baseBuckets = buckets;
	entry->peaks = peaksFromBounds(lowest, highest);
	return true;
}

QByteArray BrowserPeakCache::fingerprintFor(const QFileInfo& info)
{
	const qint64 size = info.size();
	QByteArray fingerprint;
	QDataStream stream(&fingerprint, QIODevice::WriteOnly);
	stream << info.metadataChangeTime().toMSecsSinceEpoch() << size;
	stream << sampleContent(info.absoluteFilePath(), size);
	return fingerprint.isEmpty() ? QByteArray{} : fingerprint;
}

bool BrowserPeakCache::entryFor(const QString& path, Entry* entry, bool* cached, QString* error)
{
	const QString key = browserCanonicalKey(path);
	const QFileInfo info(key);
	if (!info.exists()) { setError(error, QStringLiteral("%1 does not exist").arg(key)); return false; }
	if (!info.isFile()) { setError(error, QStringLiteral("%1 is not a file").arg(key)); return false; }

	const qint64 modified = info.lastModified().toMSecsSinceEpoch();
	const qint64 size = info.size();
	const QByteArray fingerprint = fingerprintFor(info);
	const auto found = m_entries.constFind(key);
	if (!fingerprint.isEmpty() && found != m_entries.constEnd() && found->modifiedMs == modified
		&& found->sizeBytes == size && found->fingerprint == fingerprint)
	{
		*entry = *found;
		*cached = true;
		++m_hits;
		touch(key);
		return true;
	}

	Entry fresh;
	fresh.modifiedMs = modified;
	fresh.sizeBytes = size;
	fresh.fingerprint = fingerprint;
	if (!computeFor(key, nullptr, nullptr, &fresh, error)) { return false; }
	adopt(fresh);
	*entry = fresh;
	*cached = false;
	return true;
}

void BrowserPeakCache::adopt(Entry entry)
{
	const QString key = entry.path;
	++m_misses;
	m_entries.insert(key, std::move(entry));
	touch(key);
	evictIfFull();
}

bool BrowserPeakCache::isCurrent(const QString& path) const
{
	const QString key = browserCanonicalKey(path);
	const QFileInfo info(key);
	const auto found = m_entries.constFind(key);
	if (found == m_entries.constEnd() || !info.isFile()) { return false; }
	const QByteArray fingerprint = fingerprintFor(info);
	// An empty fingerprint means the file could not be sampled: not current, so
	// the caller recomputes instead of trusting the entry.
	return !fingerprint.isEmpty() && found->modifiedMs == info.lastModified().toMSecsSinceEpoch()
		&& found->sizeBytes == info.size() && found->fingerprint == fingerprint;
}

bool BrowserPeakCache::peaksFor(const QString& path, int buckets, Answer* answer, QString* error)
{
	Entry entry;
	bool cached = false;
	if (answer == nullptr) { return false; }
	if (!entryFor(path, &entry, &cached, error)) { return false; }

	const int wanted = std::clamp(buckets, 1, std::max(entry.baseBuckets, 1));
	// One number for both the report and the aggregation: this is what makes the
	// answer's bucket spans the spans it was actually aggregated with.
	const qint64 bucketFrames = std::max<qint64>(1, (entry.frames + wanted - 1) / wanted);
	answer->cached = cached;
	answer->buckets = wanted;
	answer->bucketFrames = bucketFrames;
	answer->sampleRate = entry.sampleRate;
	answer->channels = entry.channels;
	answer->frames = entry.frames;
	answer->peaks = aggregatePeaks(entry.peaks, entry.frames, bucketFrames, wanted);
	return true;
}

int BrowserPeakCache::entryCount() const
{
	return m_entries.size();
}

int BrowserPeakCache::hitCount() const
{
	return m_hits;
}

int BrowserPeakCache::missCount() const
{
	return m_misses;
}

void BrowserPeakCache::clear()
{
	m_entries.clear();
	m_recent.clear();
}

void BrowserPeakCache::forget(const QString& path)
{
	const QString key = browserCanonicalKey(path);
	m_entries.remove(key);
	m_recent.removeAll(key);
}

void BrowserPeakCache::touch(const QString& path)
{
	m_recent.removeAll(path);
	m_recent.append(path);
}

void BrowserPeakCache::evictIfFull()
{
	// Least recently used first, and never the entry that was just touched: the
	// list holds the newest at the back, so `size() > 1` guards the case of a
	// capacity below one.
	while (m_entries.size() > Capacity && m_recent.size() > 1)
	{
		m_entries.remove(m_recent.takeFirst());
	}
}

} // namespace lmms
