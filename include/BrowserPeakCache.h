/*
 * BrowserPeakCache.h - the waveform peak cache the browser reads through.
 *
 * WHAT WAS ALREADY HERE, AND WHY IT IS NOT THIS. src/gui/SampleThumbnail.cpp
 * holds a peak/thumbnail cache used by the clip view, and the question the
 * release contract asks is whether the browser can reuse it. It cannot, and the
 * reason is structural rather than a preference:
 *   - it lives in `lmms::gui` and its cache is private: the nested `Thumbnail`
 *     type, `m_thumbnailCache` and the static `s_sampleThumbnailCacheMap` are
 *     all under `private:` in include/SampleThumbnail.h, and the class exposes
 *     exactly one operation, `visualize(parameters, QPainter&)` - there is no
 *     accessor for peak DATA, so no caller can read peaks out of it at all;
 *   - its constructor takes `const Sample&` and dereferences
 *     `sample.buffer()`: reaching it means fully DECODING the file into a
 *     SampleBuffer, which is the cost a browser peak cache exists to avoid -
 *     the browser must answer for a file it has not loaded;
 *   - it is built for painting, so it carries one aggregation step
 *     (AggregationPerZoomStep = 10) tuned to the clip view's zoom levels.
 * What IS reused is the design, deliberately and by name: min/max peaks over
 * interleaved samples `(Peak{min, max})`, a zoom ladder for downsampling, a
 * cache keyed on (path, last modified), and a capacity of 32 entries.
 *
 * WHAT THIS IS. A streaming peak reader: it opens the file with libsndfile,
 * walks it in blocks, and keeps at most `BaseBuckets` min/max pairs per file -
 * about 16 KiB - so a 30-minute stereo file and a one-second blip cost the same.
 * Memory is bounded by `Capacity` files, least-recently-used first.
 *
 * Thread affinity: the control registry runs handlers on the UI thread and
 * nothing on the audio thread may allocate or lock, so this cache is
 * UI-thread-only by construction. It is not thread-safe and does not pretend
 * to be. Only computeFor() runs elsewhere: it reads a file into a private Entry
 * and touches no cache state, and the UI thread adopts the result (PeakJobs.h).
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

#ifndef LMMS_BROWSER_PEAK_CACHE_H
#define LMMS_BROWSER_PEAK_CACHE_H

#include <atomic>

#include <QByteArray>
#include <QFileInfo>
#include <QHash>
#include <QList>
#include <QString>

#include "lmms_export.h"

namespace lmms
{

//! One bucket of a waveform: the lowest and highest interleaved sample in it.
struct LMMS_EXPORT BrowserPeak
{
	float min = 0.0f;
	float max = 0.0f;
};

/*! The peak of the frames [\a firstFrame, \a lastFrame] of \a peaks - the buckets of
 *  a \a frames-frame file answered at \a bucketFrames frames per bucket.
 *
 *  Bucket i carries the frames [i * bucketFrames, (i + 1) * bucketFrames), and a span
 *  that starts past the last frame carries none of them, so a renderer that spread the
 *  buckets evenly over its own width would compress the file and draw a false silent
 *  tail whenever the frame count is not a multiple of the bucket count. Mapping each
 *  of its columns to the frames of the file and merging the buckets under them draws
 *  the whole duration at the whole width, whichever bucket count answered it.
 */
LMMS_EXPORT BrowserPeak browserPeakForFrameSpan(const QList<BrowserPeak>& peaks, qint64 frames,
	qint64 bucketFrames, qint64 firstFrame, qint64 lastFrame);

/*! The peak cache. One entry per file, at a fixed fine resolution, aggregated
 *  on read to whatever resolution the caller asked for.
 */
class LMMS_EXPORT BrowserPeakCache
{
public:
	//! Files kept at once - the same bound the clip view's thumbnail cache has.
	static constexpr int Capacity = 32;
	/*! Peaks stored per file. 2048 buckets is ~16 KiB per entry, is finer than
	 *  any browser row is wide, and is the ceiling a caller may ask for: the
	 *  command's schema refuses a larger `buckets` rather than silently
	 *  answering a coarser waveform than was asked for. */
	static constexpr int BaseBuckets = 2048;

	//! What one cached file carries. `peaks` always holds `baseBuckets` pairs.
	struct Entry
	{
		QString path;
		qint64 modifiedMs = 0;
		qint64 sizeBytes = 0;
		//! Content fingerprint: a sample of the file bytes plus its metadata-change
		//! time, so a same-size replacement with a restored mtime is not a hit.
		QByteArray fingerprint;
		int sampleRate = 0;
		int channels = 0;
		qint64 frames = 0;
		int baseBuckets = 0;
		QList<BrowserPeak> peaks;
	};

	//! What one peaksFor() call resolved to.
	struct Answer
	{
		//! True when the entry came out of the cache rather than off the disk.
		bool cached = false;
		//! The resolution actually answered: the request, clamped to the base.
		int buckets = 0;
		//! Frames per answered bucket (at least 1): bucket i holds the frames
		//! [i * bucketFrames, (i + 1) * bucketFrames), the last span ending at
		//! the file's own length. A span that begins past the last frame covers
		//! no frame and its bucket is silence.
		qint64 bucketFrames = 1;
		int sampleRate = 0;
		int channels = 0;
		qint64 frames = 0;
		QList<BrowserPeak> peaks;
	};

	static BrowserPeakCache& instance();

	/*! Peaks for \a path at \a buckets resolution.
	 *
	 * False with \a error set when the file cannot be read (a directory, a
	 * format libsndfile does not know, a decode error) - a typed refusal, never
	 * an empty success. On success \a answer also reports whether the data came
	 * from the cache, which is what makes the cache observable over the socket.
	 * \a error may be null for a caller that wants the verdict and no reason.
	 */
	bool peaksFor(const QString& path, int buckets, Answer* answer, QString* error);

	/*! Q050-010: reads \a path into \a entry without touching the cache, so any thread may
	 *  call it. It stops between read blocks once \a cancel is true (false, with \a error
	 *  naming the cancel), and keeps \a progress at the fraction read. Either may be null. */
	static bool computeFor(const QString& path, const std::atomic<bool>* cancel,
		std::atomic<double>* progress, Entry* entry, QString* error);
	//! Q050-010: takes a computeFor() result into the cache; UI thread only.
	void adopt(Entry entry);
	//! Q050-010: whether peaksFor(\a path) would answer from the cache right now. No statistic moves.
	bool isCurrent(const QString& path) const;

	//! How many files are held.
	int entryCount() const;
	//! Requests answered from the cache, and requests that had to open the file.
	int hitCount() const;
	int missCount() const;
	//! Drops every entry, without touching the statistics.
	void clear();
	//! Drops one entry (the file changed under us, or a test wants a cold cache).
	void forget(const QString& path);

	//! Fingerprint of the file named by \a info: sampled content bytes and the
	//! metadata-change time. Empty when the file cannot be sampled (the caller
	//! then computes fresh peaks rather than trusting a cached entry). Shared by
	//! the peak cache, the background PeakJobs worker and the PNG thumbnail path.
	static QByteArray fingerprintFor(const QFileInfo& info);

private:
	BrowserPeakCache() = default;

	//! The cache entry for \a path, reading the file when it is absent or stale.
	bool entryFor(const QString& path, Entry* entry, bool* cached, QString* error);
	//! Drops the least recently used entry when the cache is full.
	void evictIfFull();
	//! Marks \a path as most recently used.
	void touch(const QString& path);

	QHash<QString, Entry> m_entries;
	//! Most-recently-used last; the eviction victim is the front.
	QList<QString> m_recent;
	int m_hits = 0;
	int m_misses = 0;
};

} // namespace lmms

#endif // LMMS_BROWSER_PEAK_CACHE_H
