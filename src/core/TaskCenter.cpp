/*
 * TaskCenter.cpp - the long jobs the interface runs in the background, in one list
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

#include "TaskCenter.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include <QCoreApplication>
#include <QDateTime>
#include <QStringList>
#include <QThread>

namespace lmms
{

namespace
{

qint64 now() { return QDateTime::currentMSecsSinceEpoch(); }

//! The fraction the task area keeps: 0..1, or -1 when the reporter cannot say. A NaN or an infinity says nothing -
//! the list is rendered by converting the value to an int (TaskIndicator.cpp showProgress), which a NaN makes undefined.
double progressFraction(double value)
{
	if (!std::isfinite(value)) { return -1.0; }
	return value < 0.0 ? -1.0 : std::min(value, 1.0);
}

std::mutex& affinityMutex()
{
	static std::mutex mutex;
	return mutex;
}

bool& affinityCorrectionQueued()
{
	static bool queued = false;  //!< guarded by affinityMutex()
	return queued;
}

//! Queue the move onto a thread that may perform it: the application thread pulls an affinity-less centre, and a
//! centre on a worker is pushed by that worker. Qt allows moveToThread only from the object's own thread, except
//! that an object with no affinity may be pulled to the current (application) thread.
void queueMoveToApplicationThread(TaskCenter* center, QCoreApplication* app, QThread* appThread)
{
	affinityCorrectionQueued() = true;
	const auto clearQueued = [] {
		std::lock_guard lock(affinityMutex());
		affinityCorrectionQueued() = false;
	};
	if (center->thread() == nullptr)
	{
		const bool posted = QMetaObject::invokeMethod(app,
			[center, appThread, clearQueued] {
				if (center->thread() == nullptr) { center->moveToThread(appThread); }
				clearQueued();
				// Deliver what was queued before the application existed, now that the centre lives here.
				QMetaObject::invokeMethod(center, "flushPending", Qt::QueuedConnection);
			},
			Qt::QueuedConnection);
		if (!posted) { clearQueued(); }
		return;
	}
	const bool posted = QMetaObject::invokeMethod(center,
		[center, appThread, clearQueued] {
			if (center->thread() == QThread::currentThread()) { center->moveToThread(appThread); }
			clearQueued();
		},
		Qt::QueuedConnection);
	if (!posted) { clearQueued(); }
}

//! Hand @a center to the application thread when it already exists, correcting a centre first made before it did.
void moveToApplicationThread(TaskCenter* center)
{
	QCoreApplication* const app = QCoreApplication::instance();
	if (app == nullptr) { return; }
	QThread* const appThread = app->thread();
	if (center->thread() == appThread) { return; }
	std::lock_guard lock(affinityMutex());
	const QThread* const affinity = center->thread();
	const QThread* const current = QThread::currentThread();
	if (affinity == current || (affinity == nullptr && current == appThread))
	{
		// Synchronous even when a correction is already queued: that queued move then finds the centre
		// already home and does nothing, while this caller can rely on the affinity from here on.
		center->moveToThread(appThread);  // a push from its own thread, or a pull of an affinity-less object
		// Work queued before this move (a begin made before the application existed) has no report behind it to
		// wake the application thread: deliver it, in order, from the application's own loop.
		QMetaObject::invokeMethod(center, "flushPending", Qt::QueuedConnection);
		return;
	}
	if (affinity == appThread || affinityCorrectionQueued()) { return; }
	queueMoveToApplicationThread(center, app, appThread);
}

} // namespace

TaskCenter& TaskCenter::instance()
{
	// Made on first use and handed to the application thread, wherever that use was: its slots run there. Made
	// before any application existed it is left with no affinity at all, so the application thread can pull it
	// later instead of its maker - whose event loop may never run - keeping it. Every call reconsiders the move.
	static TaskCenter* center = [] {
		auto* made = new TaskCenter;
		if (QCoreApplication* const app = QCoreApplication::instance())
		{
			if (made->thread() != app->thread()) { made->moveToThread(app->thread()); }
		}
		else
		{
			made->moveToThread(nullptr);
		}
		return made;
	}();
	moveToApplicationThread(center);
	return *center;
}

QString TaskCenter::stateName(TaskState state)
{
	static const QStringList names{QStringLiteral("queued"), QStringLiteral("running"), QStringLiteral("done"),
		QStringLiteral("failed"), QStringLiteral("cancelled")};
	return names.value(static_cast<int>(state));
}

QJsonObject TaskCenter::toJson(const TaskInfo& task)
{
	return {{QStringLiteral("id"), task.id}, {QStringLiteral("kind"), task.kind}, {QStringLiteral("title"), task.title},
		{QStringLiteral("status"), task.status}, {QStringLiteral("progress"), task.progress},
		{QStringLiteral("state"), stateName(task.state)}, {QStringLiteral("cancellable"), task.cancellable && task.active()},
		{QStringLiteral("started_ms"), static_cast<double>(task.startedMs)},
		{QStringLiteral("finished_ms"), static_cast<double>(task.finishedMs)}};
}

void TaskCenter::onMainThread(std::function<void()> work)
{
	QCoreApplication* const app = QCoreApplication::instance();
	QThread* const target = app != nullptr ? app->thread() : thread();
	if (target != nullptr && QThread::currentThread() == target)
	{
		flushPending();  // older posted work first: nothing may overtake a begin queued before this call
		work();
		return;
	}
	// One queue for every poster, in call order. Posting each operation separately (to the centre, or straight
	// to the application while its affinity is still a worker's) let a later progress overtake an earlier begin
	// that was still waiting for its thread, and the progress was then lost as belonging to no task.
	bool queueFlush = false;
	{
		std::lock_guard lock(m_pendingMutex);
		m_pending.push_back(std::move(work));
		if (app != nullptr && !m_flushQueued) { m_flushQueued = true; queueFlush = true; }
	}
	if (!queueFlush) { return; }
	moveToApplicationThread(this);
	if (!QMetaObject::invokeMethod(app, [this] { flushPending(); }, Qt::QueuedConnection))
	{
		std::lock_guard lock(m_pendingMutex);
		m_flushQueued = false;
	}
}

void TaskCenter::flushPending()
{
	{
		std::lock_guard lock(m_pendingMutex);
		if (m_flushing) { return; }  // the flush already running will pick up anything queued meanwhile
		m_flushing = true;
	}
	for (;;)
	{
		std::deque<std::function<void()>> batch;
		{
			std::lock_guard lock(m_pendingMutex);
			batch.swap(m_pending);
		}
		if (batch.empty())
		{
			std::lock_guard lock(m_pendingMutex);
			if (!m_pending.empty()) { continue; }
			m_flushing = false;
			m_flushQueued = false;
			return;
		}
		for (const auto& operation : batch) { operation(); }
	}
}

TaskCenter::Entry* TaskCenter::findActive(const void* owner, int localId)
{
	const auto it = std::find_if(m_entries.begin(), m_entries.end(), [owner, localId](const Entry& e) {
		return e.owner == owner && e.localId == localId && e.info.active();
	});
	return it != m_entries.end() ? &*it : nullptr;
}

TaskCenter::Entry* TaskCenter::findActive(const void* owner, int localId, quint64 generation)
{
	const auto it = std::find_if(m_entries.begin(), m_entries.end(), [owner, localId, generation](const Entry& e) {
		return e.owner == owner && e.localId == localId && e.generation == generation && e.info.active();
	});
	return it != m_entries.end() ? &*it : nullptr;
}

quint64 TaskCenter::currentGeneration(const void* owner, int localId) const
{
	std::lock_guard lock(m_generationMutex);
	const auto ownerIt = m_generations.find(owner);
	if (ownerIt == m_generations.end()) { return 0; }
	const auto taskIt = ownerIt->second.find(localId);
	return taskIt != ownerIt->second.end() ? taskIt->second : 0;
}

void TaskCenter::clearGeneration(const void* owner, int localId, quint64 generation)
{
	std::lock_guard lock(m_generationMutex);
	auto ownerIt = m_generations.find(owner);
	if (ownerIt == m_generations.end()) { return; }
	auto taskIt = ownerIt->second.find(localId);
	if (taskIt == ownerIt->second.end() || taskIt->second != generation) { return; }
	ownerIt->second.erase(taskIt);
	if (ownerIt->second.empty()) { m_generations.erase(ownerIt); }
}

void TaskCenter::retireCallbacks(const void* owner)
{
	std::shared_ptr<CallbackGate> gate;
	{
		const std::lock_guard lock(m_generationMutex);
		const auto gateIt = m_gates.find(owner);
		if (gateIt == m_gates.end()) { return; }
		gate = gateIt->second;
	}
	if (gate == nullptr) { return; }
	// Retired while holding it: this waits for a callback of this owner that is running right now - any generation of
	// it, and one that ended its own task inside itself - and no later one starts. The gate is taken outside
	// m_generationMutex: that callback may report back to this center, which takes that mutex. Until it is taken out of
	// the map, a begin() racing this forget() reuses it, and that task's callbacks do not run - the safe direction.
	{
		const std::lock_guard<std::recursive_mutex> lock(gate->mutex);
		gate->retired = true;
	}
	const std::lock_guard lock(m_generationMutex);
	const auto gateIt = m_gates.find(owner);
	if (gateIt != m_gates.end() && gateIt->second == gate) { m_gates.erase(gateIt); }
}

TaskToken TaskCenter::begin(const void* owner, int localId, TaskSpec spec)
{
	std::shared_ptr<CallbackGate> gate;
	quint64 generation;
	{
		std::lock_guard lock(m_generationMutex);
		std::shared_ptr<CallbackGate>& slot = m_gates[owner];
		if (slot == nullptr) { slot = std::make_shared<CallbackGate>(); }
		gate = slot;
		generation = m_nextGeneration++;
		m_generations[owner][localId] = generation;
	}
	onMainThread([this, owner, localId, generation, gate, spec = std::move(spec)]() mutable {
		doBegin(owner, localId, generation, std::move(gate), std::move(spec));
	});
	return TaskToken(owner, localId, generation);
}

void TaskCenter::doBegin(const void* owner, int localId, quint64 generation, std::shared_ptr<CallbackGate> gate,
	TaskSpec spec)
{
	if (generation != currentGeneration(owner, localId)) { return; }  // a newer begin() for this id has been called
	if (Entry* stale = findActive(owner, localId))
	{
		const quint64 staleGeneration = stale->generation;
		doFinish(owner, localId, staleGeneration, TaskState::Cancelled, QString());  // a stale one
	}
	if (generation != currentGeneration(owner, localId)) { return; }
	Entry entry;
	entry.owner = owner;
	entry.localId = localId;
	entry.generation = generation;
	entry.gate = std::move(gate);
	entry.info.id = m_nextId++;
	entry.info.kind = spec.kind;
	entry.info.title = spec.title;
	entry.info.state = spec.queued ? TaskState::Queued : TaskState::Running;
	entry.info.status = spec.queued ? tr("Queued") : QString();
	entry.info.cancellable = static_cast<bool>(spec.cancel);
	entry.info.startedMs = now();
	entry.cancel = std::move(spec.cancel);
	entry.probe = std::move(spec.probe);
	m_entries.push_back(std::move(entry));
	emit changed();
}

void TaskCenter::progress(const TaskToken& token, double fraction, const QString& status)
{
	onMainThread([this, token, fraction, status] {
		Entry* entry = findActive(token.m_owner, token.m_localId, token.m_generation);
		if (entry == nullptr) { return; }
		entry->info.state = TaskState::Running;
		entry->info.progress = progressFraction(fraction);
		entry->info.status = status;
		emit changed();
	});
}

void TaskCenter::finish(const TaskToken& token, TaskState state, const QString& status)
{
	onMainThread([this, token, state, status] {
		doFinish(token.m_owner, token.m_localId, token.m_generation, state, status);
	});
}

void TaskCenter::doFinish(const void* owner, int localId, quint64 generation, TaskState state, const QString& status)
{
	Entry* entry = findActive(owner, localId, generation);
	if (entry == nullptr) { return; }
	entry->info.state = state == TaskState::Queued || state == TaskState::Running ? TaskState::Done : state;
	entry->info.status = status;
	if (entry->info.state == TaskState::Done) { entry->info.progress = 1.0; }
	entry->info.finishedMs = now();
	entry->cancel = nullptr;  // the job's own objects may be gone from here on
	entry->probe = nullptr;
	entry->gate.reset();
	clearGeneration(owner, localId, generation);
	trimFinished();
	emit changed();
}

void TaskCenter::forget(const void* owner)
{
	// Retired here, on whatever thread the owner is destroyed on: the queued cleanup below has not run yet, so until
	// it does the entry still exists - and the callbacks it holds must not be callable any more.
	retireCallbacks(owner);
	onMainThread([this, owner] { doForget(owner); });
}

void TaskCenter::doForget(const void* owner)
{
	std::vector<std::pair<int, quint64>> open;
	for (const Entry& e : m_entries)
	{
		if (e.owner == owner && e.info.active()) { open.emplace_back(e.localId, e.generation); }
	}
	for (const auto& [localId, generation] : open)
	{
		doFinish(owner, localId, generation, TaskState::Cancelled, QString());
	}
}

std::vector<TaskInfo> TaskCenter::tasks() const
{
	std::vector<TaskInfo> out;
	out.reserve(m_entries.size());
	for (const Entry& e : m_entries)
	{
		out.push_back(e.info);
		if (e.info.state != TaskState::Running || e.gate == nullptr) { continue; }
		// Copies: the probe may report its own end inside the call, which drops this entry's probe and its gate.
		const std::function<double()> probe = e.probe;
		const std::shared_ptr<CallbackGate> gate = e.gate;
		// Read under its gate: a forget() on another thread waits here for a probe that is running, and a probe it has
		// already retired is not called at all - its owner is being destroyed.
		const std::lock_guard<std::recursive_mutex> lock(gate->mutex);
		if (gate->retired)
		{
			out.back().cancellable = false;  // a task whose owner is going away cannot be stopped through the list
			continue;
		}
		if (probe) { out.back().progress = progressFraction(probe()); }
	}
	return out;
}

int TaskCenter::activeCount() const
{
	return static_cast<int>(std::count_if(m_entries.begin(), m_entries.end(), [](const Entry& e) { return e.info.active(); }));
}

int TaskCenter::idOf(const void* owner, int localId) const
{
	const Entry* entry = const_cast<TaskCenter*>(this)->findActive(owner, localId);  // a read: nothing is changed
	return entry != nullptr ? entry->info.id : -1;
}

bool TaskCenter::cancel(int id)
{
	const auto it = std::find_if(m_entries.begin(), m_entries.end(), [id](const Entry& e) { return e.info.id == id; });
	if (it == m_entries.end() || !it->info.active() || !it->cancel || it->gate == nullptr) { return false; }
	it->info.status = tr("Cancelling...");
	const std::function<void()> stop = it->cancel;  // a copy: the job may report its end, and so trim the list, inside it
	const std::shared_ptr<CallbackGate> gate = it->gate;
	emit changed();
	// Under the gate its owner is destroyed behind: forget() waits for this, and a callback it has retired never runs.
	const std::lock_guard<std::recursive_mutex> lock(gate->mutex);
	if (gate->retired) { return false; }
	stop();
	return true;
}

int TaskCenter::clearFinished()
{
	const auto before = m_entries.size();
	m_entries.erase(std::remove_if(m_entries.begin(), m_entries.end(), [](const Entry& e) { return !e.info.active(); }),
		m_entries.end());
	const int removed = static_cast<int>(before - m_entries.size());
	if (removed > 0) { emit changed(); }
	return removed;
}

int TaskCenter::callbacksKeptForTesting(const void* owner) const
{
	std::shared_ptr<CallbackGate> gate;
	{
		const std::lock_guard lock(m_generationMutex);
		const auto gateIt = m_gates.find(owner);
		if (gateIt == m_gates.end()) { return 0; }
		gate = gateIt->second;
	}
	if (gate == nullptr) { return 0; }
	const std::lock_guard<std::recursive_mutex> lock(gate->mutex);
	return gate->retired ? 0 : 1;
}

void TaskCenter::trimFinished()
{
	auto finished = static_cast<int>(std::count_if(m_entries.begin(), m_entries.end(), [](const Entry& e) { return !e.info.active(); }));
	for (auto it = m_entries.begin(); it != m_entries.end() && finished > MaxFinished;)
	{
		if (it->info.active()) { ++it; continue; }
		it = m_entries.erase(it);
		--finished;
	}
}

} // namespace lmms
