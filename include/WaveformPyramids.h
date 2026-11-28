/*
 * WaveformPyramids.h - the bounded cache of peak pyramids and the jobs that build them (Q050-523)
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

#ifndef LMMS_WAVEFORM_PYRAMIDS_H
#define LMMS_WAVEFORM_PYRAMIDS_H

#include <atomic>
#include <functional>
#include <memory>

#include <QHash>
#include <QList>
#include <QObject>
#include <QString>
#include <QThreadPool>

#include "TaskCenter.h"
#include "WaveformPeaks.h"
#include "lmms_export.h"

namespace lmms::waveform
{

/*! Pyramids by key, least recently used evicted first once their bytes pass the cap. The most
 *  recently inserted pyramid is always kept, even alone over the cap, so a request can be answered
 *  from what it just built. Pure: unit-tested with a small cap. */
class LMMS_EXPORT PyramidLru
{
public:
	explicit PyramidLru(std::size_t capBytes) : m_cap(capBytes) {}

	//! The pyramid for @a key, marked most recently used; null when absent.
	std::shared_ptr<const PeakPyramid> find(const QString& key);
	void insert(const QString& key, std::shared_ptr<const PeakPyramid> pyramid);
	void remove(const QString& key);
	bool contains(const QString& key) const { return m_entries.contains(key); }
	int count() const { return static_cast<int>(m_entries.size()); }
	std::size_t bytes() const { return m_bytes; }
	std::size_t cap() const { return m_cap; }

private:
	std::size_t m_cap;
	std::size_t m_bytes = 0;
	QHash<QString, std::shared_ptr<const PeakPyramid>> m_entries;
	QList<QString> m_recent;  //!< most recently used last
};

/*! The instance's pyramids, and the background jobs that build them. A build reads every frame of
 *  the source once (a 10 minute stereo file: measured in docs, tens to hundreds of ms), so it runs on
 *  one worker thread and shows in task.list (kind waveform_pyramid, cancellable); the control thread
 *  only looks the result up. Like PeakJobs, the job table and the cache belong to the main thread and
 *  a finished pyramid is adopted there, so neither needs a lock. The worker reads only its own
 *  FrameSource (an immutable SampleBuffer it holds a reference to, or a file it opened itself). */
class LMMS_EXPORT WaveformPyramids : public QObject
{
	Q_OBJECT
public:
	//! Bytes of pyramids kept: 64 MiB is about 24 ten-minute stereo sources at 2.6 MB each.
	static constexpr std::size_t CapBytes = std::size_t{64} * 1024 * 1024;

	//! Makes the frame source a job reads; runs on the worker. Null (with @a error) when it cannot.
	using SourceFactory = std::function<std::unique_ptr<FrameSource>(QString* error)>;

	struct Lookup
	{
		std::shared_ptr<const PeakPyramid> pyramid;  //!< set when built
		int task = -1;                               //!< else the task building it
		QString failure;                             //!< else why the last build of this key failed
	};

	static WaveformPyramids& instance();

	/*! The pyramid for @a key; when there is none, the job building it (started now if none runs).
	 *  @a identity, when set, is the object the key stands for (a clip's buffer): a cached pyramid
	 *  whose identity has gone or differs is stale and dropped. */
	Lookup lookup(const QString& key, const std::shared_ptr<const void>& identity, SourceFactory factory, const QString& title);
	//! The pyramid for @a key when one is built and fresh; never starts a build.
	std::shared_ptr<const PeakPyramid> peek(const QString& key, const std::shared_ptr<const void>& identity);

	PyramidLru& cache() { return m_cache; }
	//! Test seam: wait for the worker to go idle without turning the event loop.
	bool waitForWorkerForTesting(int timeoutMs) { return m_pool.waitForDone(timeoutMs); }

private:
	struct Job;

	WaveformPyramids();
	bool fresh(const QString& key, const std::shared_ptr<const void>& identity) const;
	void runOnWorker(const std::shared_ptr<Job>& job);
	void cancelJob(const std::shared_ptr<Job>& job);
	//! Main thread: a built pyramid enters the cache, unless the job was cancelled meanwhile.
	void adopt(const std::shared_ptr<Job>& job, std::shared_ptr<const PeakPyramid> pyramid);
	//! Main thread: a failed build is remembered for its key, unless the job was cancelled meanwhile.
	void fail(const std::shared_ptr<Job>& job, const QString& error);
	void close(const std::shared_ptr<Job>& job, TaskState state, const QString& status);

	QThreadPool m_pool;
	PyramidLru m_cache{CapBytes};
	QHash<QString, std::weak_ptr<const void>> m_identities;
	QHash<QString, std::shared_ptr<Job>> m_jobs;  //!< by key
	QHash<QString, QString> m_failures;          //!< by key: a failed build is not retried in a loop
	int m_nextLocal = 1;
};

} // namespace lmms::waveform

#endif // LMMS_WAVEFORM_PYRAMIDS_H
