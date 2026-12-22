/*
 * WaveformPyramids.cpp - the bounded cache of peak pyramids and the jobs that build them (Q050-523)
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

#include "WaveformPyramids.h"

#include <utility>

#include <QCoreApplication>
#include <QMetaObject>

namespace lmms::waveform
{

std::shared_ptr<const PeakPyramid> PyramidLru::find(const QString& key)
{
	const auto found = m_entries.constFind(key);
	if (found == m_entries.constEnd()) { return nullptr; }
	m_recent.removeOne(key);
	m_recent.append(key);
	return *found;
}

void PyramidLru::insert(const QString& key, std::shared_ptr<const PeakPyramid> pyramid)
{
	remove(key);
	m_bytes += pyramid->bytes();
	m_entries.insert(key, std::move(pyramid));
	m_recent.append(key);
	while (m_bytes > m_cap && m_recent.size() > 1) { remove(m_recent.front()); }
}

void PyramidLru::remove(const QString& key)
{
	const auto found = m_entries.constFind(key);
	if (found == m_entries.constEnd()) { return; }
	m_bytes -= (*found)->bytes();
	m_entries.erase(found);
	m_recent.removeOne(key);
}

struct WaveformPyramids::Job
{
	QString key;
	SourceFactory factory;
	std::weak_ptr<const void> identity;
	TaskToken token;
	int id = -1;
	std::atomic<bool> cancel{false};
	std::atomic<bool> claimed{false};  //!< the worker or a cancel of a queued job, whichever came first
	std::atomic<double> progress{0.0};
};

WaveformPyramids& WaveformPyramids::instance()
{
	// Never destroyed: joining the worker during static destruction is not safe (PeakJobs' rule).
	static auto* pyramids = new WaveformPyramids();
	return *pyramids;
}

WaveformPyramids::WaveformPyramids()
{
	m_pool.setMaxThreadCount(1);
	if (QCoreApplication::instance() == nullptr) { return; }
	connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this, [this] {
		for (const std::shared_ptr<Job>& job : std::as_const(m_jobs)) { job->cancel.store(true); }
		m_pool.waitForDone();
	});
}

bool WaveformPyramids::fresh(const QString& key, const std::shared_ptr<const void>& identity) const
{
	if (!identity) { return true; }
	const std::weak_ptr<const void> held = m_identities.value(key);
	return !held.expired() && !held.owner_before(identity) && !identity.owner_before(held);
}

std::shared_ptr<const PeakPyramid> WaveformPyramids::peek(const QString& key, const std::shared_ptr<const void>& identity)
{
	if (m_cache.contains(key) && !fresh(key, identity)) { m_cache.remove(key); }
	return m_cache.find(key);
}

WaveformPyramids::Lookup WaveformPyramids::lookup(const QString& key, const std::shared_ptr<const void>& identity,
	SourceFactory factory, const QString& title)
{
	if (auto pyramid = peek(key, identity)) { return {pyramid, -1, QString()}; }
	if (const auto failed = m_failures.constFind(key); failed != m_failures.constEnd()) { return {nullptr, -1, *failed}; }
	if (const auto running = m_jobs.constFind(key); running != m_jobs.constEnd()) { return {nullptr, (*running)->id, QString()}; }

	auto job = std::make_shared<Job>();
	job->key = key;
	job->factory = std::move(factory);
	job->identity = identity;
	const int local = m_nextLocal++;
	job->token = TaskCenter::instance().begin(this, local, {QStringLiteral("waveform_pyramid"), title,
		[this, job] { cancelJob(job); }, [job] { return job->progress.load(); }, true});
	job->id = TaskCenter::instance().idOf(this, local);
	m_jobs.insert(key, job);
	m_pool.start([this, job] { runOnWorker(job); });
	return {nullptr, job->id, QString()};
}

void WaveformPyramids::cancelJob(const std::shared_ptr<Job>& job)
{
	job->cancel.store(true);
	// Queued: the worker will skip it, so nobody else would ever close it. Running: its report closes it.
	if (!job->claimed.exchange(true)) { close(job, TaskState::Cancelled, QString()); }
}

void WaveformPyramids::runOnWorker(const std::shared_ptr<Job>& job)
{
	if (job->claimed.exchange(true)) { return; }
	TaskCenter::instance().progress(job->token, 0.0);
	QString error;
	auto pyramid = std::make_shared<PeakPyramid>();
	std::unique_ptr<FrameSource> source = job->factory(&error);
	const bool built = source != nullptr && pyramid->build(*source, &job->cancel, &job->progress);
	if (source != nullptr && !built) { error = source->error(); }
	source.reset();
	QMetaObject::invokeMethod(this, [this, job, pyramid, built, error] {
		if (built) { adopt(job, pyramid); }
		else { fail(job, error); }
	}, Qt::QueuedConnection);
}

void WaveformPyramids::adopt(const std::shared_ptr<Job>& job, std::shared_ptr<const PeakPyramid> pyramid)
{
	// Decided on the thread that publishes: a cancel that came in after the read still wins.
	if (job->cancel.load()) { close(job, TaskState::Cancelled, QString()); return; }
	m_cache.insert(job->key, std::move(pyramid));
	if (!job->identity.expired()) { m_identities.insert(job->key, job->identity); }
	for (auto it = m_identities.begin(); it != m_identities.end();)
	{
		it = m_cache.contains(it.key()) ? std::next(it) : m_identities.erase(it);  // evicted keys keep no identity
	}
	close(job, TaskState::Done, QString());
}

void WaveformPyramids::fail(const std::shared_ptr<Job>& job, const QString& error)
{
	if (job->cancel.load()) { close(job, TaskState::Cancelled, QString()); return; }
	m_failures.insert(job->key, error.isEmpty() ? QStringLiteral("the pyramid build failed") : error);
	close(job, TaskState::Failed, error);
}

void WaveformPyramids::close(const std::shared_ptr<Job>& job, TaskState state, const QString& status)
{
	if (m_jobs.value(job->key) == job) { m_jobs.remove(job->key); }
	TaskCenter::instance().finish(job->token, state, status);
}

} // namespace lmms::waveform
