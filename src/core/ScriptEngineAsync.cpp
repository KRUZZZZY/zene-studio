/*
 * ScriptEngineAsync.cpp - asynchronous script runs for the Lua engine: start a
 *                         run on the worker and return at once (livecode hooks).
 *
 * THREAD CONTRACT. A synchronous run (ScriptEngine::runOnWorker) parks the
 * calling thread in a pump loop for the whole run and serves the worker's
 * command-apply requests there. startRun() does not park anyone: the engine's
 * thread (the one that owns the ScriptEngine object, the UI thread in the
 * application) keeps running its event loop while the script executes on the
 * worker. Command applies the worker requests (flushCommandsForRead) are posted
 * to the engine's thread as queued calls and applied there, and the end-of-run
 * work (auto-apply, the last-error record, the console report, the caller's
 * callback) runs there too, as one more queued call. The audio thread is not
 * on any of these paths.
 *
 * KNOWN LIMIT. Unlike a synchronous run, bindings that READ engine objects on
 * the worker (for example ScriptBindings.cpp LuaBoolModel::value) are not
 * protected by a parked control thread for the run's duration: the UI thread
 * may edit those objects while the script reads them. The reads stay bounded by
 * the run's instruction budget and by cancelAsyncRun(), but they are not
 * serialised against UI edits the way a synchronous script.run's are.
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

#include "ScriptEngine.h"

#include <QCoreApplication>
#include <QMetaObject>
#include <QMutexLocker>
#include <QThread>

namespace lmms
{

bool ScriptEngine::startRun(const QString& source, const QString& chunkName, quint64 budget,
				AsyncRunCallback done)
{
	bool wasRunning = false;
	if (!m_running.compare_exchange_strong(wasRunning, true))
	{
		return false;
	}
	{
		QMutexLocker locker(&m_stateMutex);
		m_lastError.clear();
		m_logMessages.clear();
		m_logCapture.reset();
	}

	// The cancel flag is cleared BEFORE the run is marked as async, so a stale
	// cancel can never be read as part of this run (see runCancelled()).
	m_cancelRun.store(false);
	m_asyncActive.store(true);
	m_asyncRun.store(true, std::memory_order_release);
	m_applyPumpActive.store(true, std::memory_order_release);
	m_lastApplyThread.store(nullptr, std::memory_order_release);
	// Budget 0 stays 0: the worker reads the engine budget at run start and the
	// run gets no scoped copy, the way a schedule without a budget always ran.
	const quint64 runBudget = budget;

	if (m_asyncContext == nullptr)
	{
		// The run is posted to a plain QObject that lives in the worker thread
		// (ScriptWorker is incomplete in this file). moveToThread is valid
		// before that thread's event loop has started, so nothing waits here.
		m_asyncContext = new QObject();
		m_asyncContext->moveToThread(m_workerThread);
	}
	const bool posted = QMetaObject::invokeMethod(m_asyncContext,
		[this, source, chunkName, runBudget, done]()
		{
			AsyncRunResult out;
			out.result = runInWorker(source, chunkName, &out.error, runBudget);
			out.instructions = lastRunInstructions();
			m_applyPumpActive.store(false, std::memory_order_release);
			m_asyncRun.store(false, std::memory_order_release);
			m_cancelRun.store(false);
			QMetaObject::invokeMethod(this, [this, out, done]() { finishAsyncRun(out, done); },
				Qt::QueuedConnection);
		}, Qt::QueuedConnection);
	if (!posted)
	{
		m_applyPumpActive.store(false, std::memory_order_release);
		m_asyncRun.store(false, std::memory_order_release);
		m_asyncActive.store(false);
		m_running.store(false);
	}
	return posted;
}


void ScriptEngine::finishAsyncRun(AsyncRunResult result, const AsyncRunCallback& done)
{
	// A cancelled run may have left an apply call's release behind: the queued
	// call ran before this one (FIFO), and the worker is finished, so the
	// semaphore is drained here and cannot leak into the next run.
	m_applyDone.tryAcquire(m_applyDone.available());
	if (m_autoApply.load(std::memory_order_relaxed))
	{
		processCommands();
	}
	{
		QMutexLocker locker(&m_stateMutex);
		m_lastError = result.error;
	}
	reportRunResult(result.result, result.error);
	result.logs = takeLogMessages();
	m_running.store(false);
	m_asyncActive.store(false, std::memory_order_release);
	if (done)
	{
		done(result);
	}
}


void ScriptEngine::cancelAsyncRun()
{
	if (m_asyncRun.load(std::memory_order_acquire))
	{
		m_cancelRun.store(true);
	}
}


void ScriptEngine::waitForAsyncRun()
{
	while (m_asyncActive.load(std::memory_order_acquire))
	{
		QCoreApplication::sendPostedEvents(this, QEvent::MetaCall);
		QThread::yieldCurrentThread();
	}
}


void ScriptEngine::requestApply()
{
	if (!m_asyncRun.load(std::memory_order_acquire))
	{
		m_applyRequest.release();
		return;
	}
	const bool posted = QMetaObject::invokeMethod(this, [this]()
	{
		applyCommands(ScriptCommandQueueCapacity);
		m_applyDone.release();
	}, Qt::QueuedConnection);
	if (!posted)
	{
		m_applyDone.release();
	}
}


void ScriptEngine::awaitApply()
{
	if (!m_asyncRun.load(std::memory_order_acquire))
	{
		m_applyDone.acquire();
		return;
	}
	// A cancelled run never waits for an engine thread that is shutting down.
	while (!m_applyDone.tryAcquire(1, 5))
	{
		if (m_cancelRun.load())
		{
			return;
		}
	}
}


void ScriptEngine::shutdownAsync()
{
	// No event delivery is possible in the destructor: ask the run to stop and
	// wait for the worker to leave it.
	cancelAsyncRun();
	while (m_asyncRun.load(std::memory_order_acquire))
	{
		QThread::yieldCurrentThread();
	}
	// The context lives in the worker thread: let that thread delete it (Qt
	// destroys a deferred-delete object when its thread finishes).
	if (m_asyncContext != nullptr) { m_asyncContext->deleteLater(); }
}


// Scoped budgets. The scope is opened and closed on the worker, inside the run
// it belongs to, so a synchronous script.run and an asynchronous hook fire get
// the same treatment and the control thread never rewrites the engine budget
// while another run may be reading it.
ScriptEngine::BudgetScope::BudgetScope(ScriptEngine* engine, quint64 budget, quint64* enforced)
	: m_engine(engine)
{
	if (budget != 0) { engine->m_scopedBudget.store(budget, std::memory_order_relaxed); }
	engine->m_budgetScoped.store(budget != 0, std::memory_order_release);
	*enforced = budget != 0 ? budget : engine->instructionBudget();
}


ScriptEngine::BudgetScope::~BudgetScope()
{
	const bool scoped = m_engine->m_budgetScoped.exchange(false, std::memory_order_acq_rel);
	// m_asyncRun is still set while an async run unwinds (startRun clears it
	// after the run returns), so only a synchronous run is counted here.
	if (scoped && !m_engine->m_asyncRun.load(std::memory_order_acquire))
	{
		m_engine->m_syncScopeSerial.fetch_add(1, std::memory_order_release);
	}
}


quint64 ScriptEngine::scriptInstructionBudget() const
{
	return m_budgetScoped.load(std::memory_order_acquire)
		? m_scopedBudget.load(std::memory_order_relaxed) : instructionBudget();
}


void ScriptEngine::setScriptInstructionBudget(quint64 instructions)
{
	if (m_budgetScoped.load(std::memory_order_acquire))
	{
		m_scopedBudget.store(instructions, std::memory_order_relaxed);
		return;
	}
	setInstructionBudget(instructions);
}

} // namespace lmms
