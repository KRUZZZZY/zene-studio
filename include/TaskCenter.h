/*
 * TaskCenter.h - the long jobs the interface runs in the background, in one list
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

#ifndef LMMS_TASK_CENTER_H
#define LMMS_TASK_CENTER_H

#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

#include <QJsonObject>
#include <QObject>
#include <QString>

#include "lmms_export.h"

namespace lmms
{

enum class TaskState
{
	Queued,
	Running,
	Done,
	Failed,
	Cancelled
};

//! One job as the task area shows it.
struct LMMS_EXPORT TaskInfo
{
	int id = 0;
	QString kind;           //!< render, convert, stem_split, mastering, index, video_audio, plugin_scan, browser_peak, stem_prepare
	QString title;          //!< what a person reads: "Render mix.wav"
	QString status;         //!< a line under the title: "Queued", "1200 files", a failure's reason
	double progress = -1.0; //!< 0..1, or -1 while the job cannot say
	TaskState state = TaskState::Running;
	bool cancellable = false;
	qint64 startedMs = 0;
	qint64 finishedMs = 0;

	bool active() const { return state == TaskState::Queued || state == TaskState::Running; }
};

//! What a job hands the task area when it starts.
struct TaskSpec
{
	QString kind;
	QString title;
	//! Stops the job; runs on the main thread. Empty when the job cannot be cancelled - the task then has no Cancel.
	std::function<void()> cancel;
	//! The job's progress now (0..1, or -1), read on the main thread when the list is read - for a job that keeps its
	//! progress in an atomic or behind its own status call, so its worker never reports anything. Optional.
	std::function<double()> probe;
	bool queued = false;  //!< waiting its turn: shown "Queued" until its first progress
};

//! Opaque identity for one task generation; copy it into every asynchronous report from that task.
class LMMS_EXPORT TaskToken
{
public:
	TaskToken() = default;

private:
	friend class TaskCenter;
	TaskToken(const void* owner, int localId, quint64 generation) :
		m_owner(owner), m_localId(localId), m_generation(generation) {}
	const void* m_owner = nullptr;
	int m_localId = 0;
	quint64 m_generation = 0;
};

/*! 0.5.0 UX decision (theme 24): the one place the interface's long jobs report to - renders and conversions in the
 *  render queue, stem splits, mastering runs, library indexing, video audio extraction, plug-in scans, waveform reads - so a person sees them in one
 *  non-modal list (the status bar's Tasks indicator, TaskIndicator.h) with their progress and, where the job supports
 *  it, Cancel. Short operations do not report: they stay synchronous.
 *
 *  Each begin() returns a token for its generation; progress and finish require that token, so an old worker cannot
 *  target a later job reusing the local id even when its report arrives after the replacement starts. Calls may come
 *  from any thread except the audio thread: off the main thread a call is posted to it (one posted
 *  event, the cost of the queued signal a job already emits), and the task list itself is only touched on the main
 *  thread. A job with a hot loop reports nothing from it: it keeps its progress in an
 *  atomic the task area reads through TaskSpec::probe. The list, cancel() and clearFinished() belong to the main thread.
 *  Session state only; at most MaxFinished ended tasks are kept. */
class LMMS_EXPORT TaskCenter : public QObject
{
	Q_OBJECT
public:
	static constexpr int MaxFinished = 20;

	static TaskCenter& instance();
	static QString stateName(TaskState state);
	static QJsonObject toJson(const TaskInfo& task);

	//! Start @a owner/@a localId (or queue it) and return the token required for reports from this generation.
	TaskToken begin(const void* owner, int localId, TaskSpec spec);
	//! It is @a fraction done (0..1, or -1 when it cannot say), with an optional status line; a queued job is running now.
	void progress(const TaskToken& token, double fraction, const QString& status = QString());
	//! It ended in @a state (Done, Failed or Cancelled), with @a status - a failure's reason - when there is one.
	void finish(const TaskToken& token, TaskState state, const QString& status = QString());
	//! @a owner is going away: its open tasks end as cancelled and none of the cancel or probe functions it handed in
	//! runs after this returns, on any thread - one that is already running finishes first.
	void forget(const void* owner);

	//! Every task, oldest first, with each running one's probe read.
	std::vector<TaskInfo> tasks() const;
	int activeCount() const;
	//! The id of @a owner's open task @a localId (main thread), or -1 when it has none.
	int idOf(const void* owner, int localId) const;
	//! Ask task @a id to stop; false when there is no such task, it has ended, or it cannot be cancelled.
	bool cancel(int id);
	//! Forget every ended task; how many were removed.
	int clearFinished();

	//! Testing seam (cluster new-p9-464): 1 while a forget() on another thread would still have to wait for this
	//! owner's callbacks - one that is running right now, or that a later report could start - and 0 once every one
	//! of them is retired. Read-only.
	int callbacksKeptForTesting(const void* owner) const;

signals:
	//! A task began, moved or ended (always emitted on the main thread).
	void changed();

private slots:
	//! Run every queued operation, oldest first, on the main (application) thread.
	void flushPending();

private:
	/*! All of one owner's callbacks and the lock that retires them - one gate per OWNER, not one per task or per
	 *  generation. So a begin() that replaces the generation of a local id, and a callback that ends its own task
	 *  from inside itself, leave the callbacks behind a gate that forget() still finds and waits on.
	 *  The main thread holds it while it runs that owner's cancel or probe; a thread that forgets the owner holds it
	 *  while it retires them. So a callback that was running when its owner died finishes before forget() returns, and
	 *  no later one starts - the capture it holds is freed by then. Recursive: a callback may report to this center,
	 *  end its own task, or forget its own owner from inside itself. */
	struct CallbackGate
	{
		std::recursive_mutex mutex;
		bool retired = false;
	};

	struct Entry
	{
		TaskInfo info;
		const void* owner = nullptr;
		int localId = 0;
		quint64 generation = 0;
		std::shared_ptr<CallbackGate> gate;
		std::function<void()> cancel;
		std::function<double()> probe;
	};

	TaskCenter() = default;
	//! @a work here, now, on the main thread; posted to it from any other.
	void onMainThread(std::function<void()> work);
	Entry* findActive(const void* owner, int localId);
	Entry* findActive(const void* owner, int localId, quint64 generation);
	quint64 currentGeneration(const void* owner, int localId) const;
	void clearGeneration(const void* owner, int localId, quint64 generation);
	//! Retire every callback of @a owner's open generations, now, on the calling thread: none of them starts afterwards.
	void retireCallbacks(const void* owner);
	void doBegin(const void* owner, int localId, quint64 generation, std::shared_ptr<CallbackGate> gate, TaskSpec spec);
	void doFinish(const void* owner, int localId, quint64 generation, TaskState state, const QString& status);
	void doForget(const void* owner);
	void trimFinished();

	std::vector<Entry> m_entries;
	//! Operations posted from other threads, in call order, until the application thread runs them. One queue
	//! for every poster, so a begin made before the application existed still precedes the progress reported
	//! after it started; queueing each operation separately could let the later one overtake the earlier.
	std::deque<std::function<void()>> m_pending;
	std::mutex m_pendingMutex;
	bool m_flushQueued = false;  //!< guarded by m_pendingMutex: a flush is already posted to the application thread
	bool m_flushing = false;     //!< guarded by m_pendingMutex: a flush is running (nested flushes leave work to it)
	int m_nextId = 1;
	//! Guards m_generations and m_gates: begin(), forget() and a report may touch them on any thread.
	mutable std::mutex m_generationMutex;
	std::unordered_map<const void*, std::unordered_map<int, quint64>> m_generations;
	//! The owner's one gate, kept from its first begin() until a forget() retires it - nothing else may drop it.
	std::unordered_map<const void*, std::shared_ptr<CallbackGate>> m_gates;
	quint64 m_nextGeneration = 1;
};

} // namespace lmms

#endif // LMMS_TASK_CENTER_H
