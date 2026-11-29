/*
 * ScriptEngine.cpp - LMMS Lua scripting API v0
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

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QThread>
#include <QVector>

#include <cstring>
#include <cstdlib>

extern "C"
{
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
}

#include "AutomatableModel.h"
#include "Clip.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "JournallingObject.h"
#include "MidiClip.h"
#include "Note.h"
#include "PatternStore.h"
#include "ProjectJournal.h"
#include "ScriptApiVersion.h"
#include "ScriptMemoryBudget.h"
#include "ScriptBindings.h"
#include "ScriptConsole.h"
#include "ScriptDawBindings.h"
#include "ScriptImport.h"
#include "Song.h"
#include "Track.h"
#include "TrackContainer.h"

namespace lmms
{

//! Instructions executed between two invocations of the count hook.
constexpr int ScriptHookStep = 1000;

/*! \brief Per-invocation state shared with the Lua count hook.
 *
 * Lives on the worker thread stack for the duration of one script run; the
 * hook reaches it through the Lua state's extra space.
 */
struct ScriptRunState
{
	quint64 instructions{0};
	quint64 budget{0};
	quint64 hookStep{ScriptHookStep};
};


/*! \brief Runs Lua on the dedicated script worker thread.
 *
 * The worker owns the lua_State for exactly one invocation: a fresh state per
 * script means no script can observe another script's globals and sandbox
 * configuration cannot drift.
 */
class ScriptEngine::ScriptWorker : public QObject
{
public:
	explicit ScriptWorker(ScriptEngine* engine) :
		m_engine(engine)
	{
	}

	ScriptEngine::RunResult run(const QString& source, const QString& chunkName,
					QString* error, const QString& importRoot = QString())
	{
		// CODE-6: the budget travels with the state it bounds. The allocator is
		// ScriptMemoryState::allocate (include/ScriptMemoryBudget.h) - the second
		// budget, beside the instruction hook below it.
		ScriptMemoryState memory;
		memory.budget = m_engine->memoryBudget();

		lua_State* L = lua_newstate(&ScriptMemoryState::allocate, &memory);
		if (L == nullptr)
		{
			*error = memory.stateRefusedMessage();
			m_engine->recordRunMemory(0, memory.peak, memory.refused);
			return ScriptEngine::RunResult::ScriptError;
		}

		ScriptBindings::beginRun();
		ScriptDawBindings::beginRun();
		*static_cast<ScriptWorker**>(lua_getextraspace(L)) = this;
		openSandbox(L);
		ScriptBindings::registerAll(L, m_engine);
		ScriptDawBindings::registerAll(L);
		// Q050-051: sibling `require` for script FILES only (root = entry dir).
		ScriptImport imports(importRoot); // outlives lua_close(): upvalue target
		if (!importRoot.isEmpty()) { imports.install(L); }

		m_state.instructions = 0;
		m_state.budget = m_engine->instructionBudget();
		m_state.hookStep = ScriptHookStep;
		lua_sethook(L, &ScriptWorker::instructionHook, LUA_MASKCOUNT,
				static_cast<int>(ScriptHookStep));

		const QByteArray code = source.toUtf8();
		const QByteArray name = chunkName.toUtf8();
		ScriptEngine::RunResult result = ScriptEngine::RunResult::Ok;

		int status = luaL_loadbuffer(L, code.constData(), static_cast<std::size_t>(code.size()),
						name.constData());
		if (status == LUA_OK)
		{
			status = lua_pcall(L, 0, 0, 0);
		}
		if (status != LUA_OK)
		{
			const char* message = lua_tostring(L, -1);
			const QString luaMessage = message != nullptr ? QString::fromUtf8(message)
					: QStringLiteral("unknown Lua error");
			if (status == LUA_ERRMEM)
			{
				// CODE-6: name the bound that actually bit - Lua's own text
				// ("not enough memory") says neither whether it was the script's
				// budget nor the machine. A refusal reads as a budget one; an
				// allocation the system refused is reported as that instead, so
				// a client is not told to raise a budget it never reached.
				*error = memory.memoryErrorMessage(luaMessage);
			}
			else
			{
				*error = luaMessage;
			}
			result = ScriptEngine::RunResult::ScriptError;
		}

		// Read the measurements BEFORE closing: lua_close() frees everything,
		// which is why a closed state cannot report what it held.
		const quint64 live = memory.live;
		const quint64 peak = memory.peak;
		const quint64 refusals = memory.refused;
		lua_close(L);
		m_engine->recordRunMemory(live, peak, refusals);
		return result;
	}

private:
	//! Sandbox setup (spec section 5): only string/table/math/utf8 survive.
	void openSandbox(lua_State* L)
	{
		static const luaL_Reg safeLibs[] = {
			{LUA_GNAME, luaopen_base},
			{LUA_TABLIBNAME, luaopen_table},
			{LUA_STRLIBNAME, luaopen_string},
			{LUA_MATHLIBNAME, luaopen_math},
			{LUA_UTF8LIBNAME, luaopen_utf8},
			{nullptr, nullptr},
		};
		for (const luaL_Reg* lib = safeLibs; lib->func != nullptr; ++lib)
		{
			luaL_requiref(L, lib->name, lib->func, 1);
			lua_pop(L, 1);
		}

		// os/io/package/debug and the dynamic-loading entry points are removed
		// outright; there is no way for a script to get them back.
		static const char* const removedGlobals[] = {
			"os", "io", "package", "debug", "require",
			"dofile", "loadfile", "load", "loadstring", "module",
			"collectgarbage",
		};
		for (const char* name : removedGlobals)
		{
			lua_pushnil(L);
			lua_setglobal(L, name);
		}

		// A restricted debug table keeps the spec's `debug.sethook(count)`
		// surface, but only the count hook and only downwards: a script can
		// lower its own budget, never disable or raise it.
		lua_newtable(L);
		lua_pushcfunction(L, &ScriptWorker::restrictedSetHook);
		lua_setfield(L, -2, "sethook");
		lua_pushcfunction(L, &ScriptWorker::traceback);
		lua_setfield(L, -2, "traceback");
		lua_setglobal(L, "debug");

		// print() is routed through LuaLog so script output is captured.
		lua_pushcfunction(L, &ScriptWorker::print);
		lua_setglobal(L, "print");
	}

	static ScriptWorker* workerFromState(lua_State* L)
	{
		return *static_cast<ScriptWorker**>(lua_getextraspace(L));
	}

	static void instructionHook(lua_State* L, lua_Debug* debug)
	{
		Q_UNUSED(debug);
		ScriptWorker* worker = workerFromState(L);
		if (worker == nullptr)
		{
			return;
		}
		ScriptRunState& state = worker->m_state;
		state.instructions += state.hookStep;
		if (state.instructions > state.budget)
		{
			// lua_pushfstring only understands %d, %I, %f, %p, %s, %U, %c and
			// %%; %llu is rejected as an invalid option ('%l').
			luaL_error(L, "instruction budget exceeded (%I instructions, budget %I)"
					" - script aborted",
					static_cast<lua_Integer>(state.instructions),
					static_cast<lua_Integer>(state.budget));
		}
	}

	static int restrictedSetHook(lua_State* L)
	{
		ScriptWorker* worker = workerFromState(L);
		const lua_Integer budget = luaL_checkinteger(L, 1);
		if (budget < 1)
		{
			return luaL_error(L, "debug.sethook: budget must be >= 1");
		}
		if (worker != nullptr && static_cast<quint64>(budget) < worker->m_state.budget)
		{
			worker->m_state.budget = static_cast<quint64>(budget);
		}
		return 0;
	}

	static int traceback(lua_State* L)
	{
		luaL_traceback(L, L, luaL_optstring(L, 1, ""), 1);
		return 1;
	}

	//! Converts one `print` argument, as a protected call's body.
	//!
	//! Trivially destructible locals only: the caller runs this under
	//! lua_pcall, so a raise from `__tostring` unwinds to that pcall and skips
	//! no C++ destructor here.
	static int tostringArgument(lua_State* L)
	{
		luaL_tolstring(L, 1, nullptr);
		return 1;
	}

	/*! \brief Appends every `print` argument to \a message, up to the cap.
	 *
	 * Each conversion is a protected call. `luaL_tolstring` runs the value's
	 * `__tostring`, which is script code and may raise - and a raise is a
	 * longjmp, which does not run the destructors of the C++ objects it jumps
	 * over, so an unprotected conversion would strand \a message's buffer for
	 * the life of the process. Protected, the raise comes back as a status
	 * instead, and the caller raises it again once \a message is gone.
	 *
	 * \return LUA_OK, or the failed status with the error object left on the
	 *         top of the stack.
	 */
	static int appendArguments(lua_State* L, QString& message, int count)
	{
		const qsizetype limit = ScriptConsole::CaptureBuffer::characterLimit();
		for (int i = 1; i <= count; ++i)
		{
			if (message.size() >= limit)
			{
				break;
			}
			lua_pushcfunction(L, &ScriptWorker::tostringArgument);
			lua_pushvalue(L, i);
			const int status = lua_pcall(L, 1, 1, 0);
			if (status != LUA_OK)
			{
				return status;
			}
			std::size_t length = 0;
			const char* text = lua_tolstring(L, -1, &length);
			if (i > 1 && message.size() < limit)
			{
				message += QLatin1Char('\t');
			}
			const auto room = static_cast<std::size_t>(limit - message.size());
			message += QString::fromUtf8(text,
				static_cast<int>(qMin<std::size_t>(length, room)));
			lua_pop(L, 1);
		}
		return LUA_OK;
	}

	static int print(lua_State* L)
	{
		ScriptWorker* worker = workerFromState(L);
		const int count = lua_gettop(L);
		int status = LUA_OK;
		{
			// The message owns a Qt allocation, so it must be destroyed before
			// the raise below: see appendArguments.
			QString message;
			status = appendArguments(L, message, count);
			if (status == LUA_OK && worker != nullptr)
			{
				worker->m_engine->logMessage(message);
			}
		}
		if (status != LUA_OK)
		{
			return lua_error(L);
		}
		return 0;
	}

	ScriptEngine* m_engine{nullptr};
	ScriptRunState m_state;
};


ScriptEngine* ScriptEngine::instance()
{
	static ScriptEngine engine;
	return &engine;
}


ScriptEngine::ScriptEngine(QObject* parent) :
	QObject(parent),
	m_workerThread(new QThread()),
	m_commands(),
	m_midiIn(1024),
	m_midiInReader(m_midiIn)
{
	m_workerThread->setObjectName(QStringLiteral("zene-lua-script-worker"));
	m_worker = new ScriptWorker(this);
	m_worker->moveToThread(m_workerThread);
	m_workerThread->start();
	m_projectDir = QDir::currentPath();
}


ScriptEngine::~ScriptEngine()
{
	if (m_workerThread != nullptr)
	{
		m_workerThread->quit();
		m_workerThread->wait();
		delete m_worker;
		delete m_workerThread;
	}
}


ScriptEngine::RunResult ScriptEngine::runFile(const QString& path, QString* error)
{
	QString source;
	if (!readScriptSource(path, MaxScriptSourceBytes, source, error))
	{
		return RunResult::ScriptError;
	}

	const QString version = parseVersionHeader(source);
	if (version.isEmpty())
	{
		if (error != nullptr)
		{
			*error = QStringLiteral("script '%1' has no '--! zene-api <major>.<minor>' header")
					.arg(path);
		}
		return RunResult::VersionError;
	}
	QString reason;
	if (!isCompatibleVersion(version, &reason))
	{
		if (error != nullptr)
		{
			*error = QStringLiteral("script '%1' requires zene-api %2: %3")
					.arg(path, version, reason);
		}
		return RunResult::VersionError;
	}

	return runOnWorker(source, path, error, QFileInfo(path).absolutePath());
}


ScriptEngine::RunResult ScriptEngine::runString(const QString& source, QString* error,
						const QString& chunkName)
{
	return runOnWorker(source, chunkName, error);
}


ScriptEngine::RunResult ScriptEngine::runOnWorker(const QString& source, const QString& chunkName,
							QString* error, const QString& importRoot)
{
	RunResult result = RunResult::ScriptError;
	QString message;
	bool wasRunning = false;
	if (!m_running.compare_exchange_strong(wasRunning, true))
	{
		if (error != nullptr)
		{
			*error = QStringLiteral("another script is already running");
		}
		return RunResult::Busy;
	}

	{
		QMutexLocker locker(&m_stateMutex);
		m_lastError.clear();
		m_logMessages.clear();
		m_logCapture.reset();
	}

	if (QThread::currentThread() == m_workerThread)
	{
		// Re-entrant invocation from the worker itself: run inline. No
		// apply-side pump exists, so flushCommandsForRead() applies inline too.
		result = m_worker->run(source, chunkName, &message, importRoot);
	}
	else
	{
		std::atomic<bool> finished{false};
		m_lastApplyThread.store(nullptr, std::memory_order_release);
		m_applyPumpActive.store(true, std::memory_order_release);

		const bool invoked = QMetaObject::invokeMethod(m_worker, [&]() {
			result = m_worker->run(source, chunkName, &message, importRoot);
			finished.store(true, std::memory_order_release);
		}, Qt::QueuedConnection);
		if (!invoked)
		{
			finished.store(true, std::memory_order_release);
			message = QStringLiteral("could not dispatch to the script worker thread");
			result = RunResult::ScriptError;
		}

		// The apply side owns engine state. While the script runs, serve its
		// flushCommandsForRead() requests here instead of letting the worker
		// mutate the engine (spec section 4 / section 10). The worker only
		// sets `finished` after the last request has been served.
		while (!finished.load(std::memory_order_acquire))
		{
			if (m_applyRequest.tryAcquire(1, 2))
			{
				applyCommands(ScriptCommandQueueCapacity);
				m_applyDone.release();
			}
		}
		m_applyPumpActive.store(false, std::memory_order_release);
	}

	if (m_autoApply.load(std::memory_order_relaxed))
	{
		processCommands();
	}

	{
		QMutexLocker locker(&m_stateMutex);
		m_lastError = message;
	}
	reportRunResult(result, message);
	m_running.store(false);

	if (error != nullptr)
	{
		*error = message;
	}
	return result;
}


int ScriptEngine::processCommands()
{
	const int before = static_cast<int>(m_commands.pending());
	applyCommands(ScriptCommandQueueCapacity);
	const int after = static_cast<int>(m_commands.pending());
	const int applied = before - after;
	if (applied > 0)
	{
		emit commandsApplied(applied);
	}
	return applied;
}


void ScriptEngine::applyCommands(std::size_t max)
{
	m_commands.drain([this](const ScriptCommand& command) {
		applyCommand(command);
	}, max);
}


/*! Two case bodies moved out of applyCommand().
 *
 *  applyCommand is a grandfathered entry in tests/complexity-baseline.tsv
 *  (CCN 29, tolerance 0) and the DAW-control ops add a guard and a case label
 *  to it; these two bodies (unchanged in behaviour) pay for both.
 */
void applyAddNote(const ScriptCommand& command)
{
	auto* clip = static_cast<MidiClip*>(command.object0);
	if (clip == nullptr)
	{
		return;
	}
	// quant_pos=false: quantization needs the GUI piano roll, and there is
	// no GUI in a headless build.
	clip->addNote(Note(TimePos(command.i2), TimePos(command.i1), command.i0,
			static_cast<volume_t>(command.i3),
			static_cast<panning_t>(command.f0)), false);
}

void applyRemoveNote(const ScriptCommand& command)
{
	auto* clip = static_cast<MidiClip*>(command.object0);
	if (clip == nullptr)
	{
		return;
	}
	const NoteVector& notes = clip->notes();
	if (command.i0 < 0 || command.i0 >= static_cast<int>(notes.size()))
	{
		return;
	}
	clip->removeNote(notes[command.i0]);
}

void ScriptEngine::applyCommand(const ScriptCommand& command)
{
	m_lastApplyThread.store(QThread::currentThread(), std::memory_order_release);
	// The DAW-control ops (mixer channel, effect chain, effect) are dispatched
	// in their own translation unit, so this switch grows by one type and no
	// case labels: src/core/ScriptDawEdit.cpp.
	if (ScriptDawBindings::applyQueuedCommand(command))
	{
		return;
	}
	switch (command.type)
	{
	case ScriptCommand::Type::AddPatternTrack:
		Engine::getSong()->addPatternTrack();
		break;

	case ScriptCommand::Type::AddInstrumentTrack:
		Track::create(Track::Type::Instrument, Engine::patternStore());
		break;

	case ScriptCommand::Type::AddNote:
		applyAddNote(command);
		break;

	case ScriptCommand::Type::RemoveNote:
		applyRemoveNote(command);
		break;

	case ScriptCommand::Type::ClearNotes:
		if (auto* clip = static_cast<MidiClip*>(command.object0))
		{
			clip->clearNotes();
		}
		break;

	case ScriptCommand::Type::SetClipName:
		if (auto* clip = static_cast<Clip*>(command.object0))
		{
			clip->setName(QString::fromUtf8(command.text));
		}
		break;

	case ScriptCommand::Type::SetClipLength:
		if (auto* clip = static_cast<Clip*>(command.object0))
		{
			clip->changeLength(TimePos(command.i0));
		}
		break;

	case ScriptCommand::Type::SetTempo:
		Engine::getSong()->setTempo(command.i0);
		break;

	case ScriptCommand::Type::SetMasterVolume:
		// The enqueue side fills i0 (see LuaSong::setMasterVolume); f0 is
		// unused for this command and reading it always applied 0.
		Engine::getSong()->setMasterVolume(command.i0);
		break;

	case ScriptCommand::Type::SetTrackName:
		if (auto* track = static_cast<Track*>(command.object0))
		{
			track->setName(QString::fromUtf8(command.text));
		}
		break;

	case ScriptCommand::Type::SetTrackVolume:
		if (auto* track = dynamic_cast<InstrumentTrack*>(static_cast<Track*>(command.object0)))
		{
			track->setVolume(static_cast<int>(command.f0));
		}
		break;

	case ScriptCommand::Type::SetModelValue:
		if (auto* model = static_cast<AutomatableModel*>(command.object0))
		{
			model->setValue(command.f0);
		}
		break;

	case ScriptCommand::Type::Play:
		Engine::getSong()->playSong();
		break;

	case ScriptCommand::Type::Stop:
		Engine::getSong()->stop();
		break;

	case ScriptCommand::Type::AddCheckPoint:
		if (auto* object = static_cast<JournallingObject*>(command.object0))
		{
			object->addJournalCheckPoint();
		}
		break;

	case ScriptCommand::Type::EmitMidiNote:
		logMessage(QStringLiteral("MIDI out: %1 ch%2 key%3 vel%4")
				.arg(command.i3 != 0 ? QStringLiteral("note-on") : QStringLiteral("note-off"))
				.arg(command.i2)
				.arg(command.i0)
				.arg(command.i1));
		break;

	// Handled before the switch (ScriptDawBindings::applyQueuedCommand). The
	// label is here so a future command type cannot be added to the enum
	// without this switch being revisited: -Wswitch makes an unhandled
	// enumerator a -Werror failure, and that is the point.
	case ScriptCommand::Type::DawEdit:
		break;
	}
}


int ScriptEngine::pendingCommandCount() const
{
	return static_cast<int>(m_commands.pending());
}


quint64 ScriptEngine::droppedCommandCount() const
{
	return m_commands.dropped();
}


bool ScriptEngine::audioThreadTick()
{
	// Audio-thread safe: two relaxed atomic reads, no allocation, no lock.
	return m_commands.pending() != 0;
}


void ScriptEngine::setAutoApply(bool enabled)
{
	m_autoApply.store(enabled, std::memory_order_relaxed);
}


bool ScriptEngine::autoApply() const
{
	return m_autoApply.load(std::memory_order_relaxed);
}


void ScriptEngine::setProjectDir(const QString& dir)
{
	QMutexLocker locker(&m_stateMutex);
	m_projectDir = QDir(dir).absolutePath();
}


QString ScriptEngine::projectDir() const
{
	QMutexLocker locker(&m_stateMutex);
	return m_projectDir;
}


void ScriptEngine::setInstructionBudget(quint64 instructions)
{
	m_instructionBudget.store(instructions, std::memory_order_relaxed);
}


quint64 ScriptEngine::instructionBudget() const
{
	return m_instructionBudget.load(std::memory_order_relaxed);
}


QThread* ScriptEngine::workerThread() const
{
	return m_workerThread;
}


QThread* ScriptEngine::lastApplyThread() const
{
	return m_lastApplyThread.load(std::memory_order_acquire);
}


QStringList ScriptEngine::takeLogMessages()
{
	QMutexLocker locker(&m_stateMutex);
	const QStringList messages = m_logMessages;
	m_logMessages.clear();
	return messages;
}


QStringList ScriptEngine::logMessages() const
{
	QMutexLocker locker(&m_stateMutex);
	return m_logMessages;
}


bool ScriptEngine::lastRunFailed() const
{
	QMutexLocker locker(&m_stateMutex);
	return !m_lastError.isEmpty();
}


QString ScriptEngine::lastError() const
{
	QMutexLocker locker(&m_stateMutex);
	return m_lastError;
}


bool ScriptEngine::enqueue(const ScriptCommand& command)
{
	return m_commands.push(command);
}


bool ScriptEngine::enqueue(const ScriptCommand& first, const ScriptCommand& second)
{
	return m_commands.push(first, second);
}


void ScriptEngine::flushCommandsForRead()
{
	// Engine state is only ever mutated by the apply side (spec section 4 /
	// section 10). A read on the worker thread must therefore never apply the
	// queue itself; while a script runs, runOnWorker() pumps apply requests on
	// the apply-side thread and this waits for it to drain. Off the worker (or
	// in the re-entrant inline case, where no pump exists) the caller is the
	// apply side and may apply directly.
	if (QThread::currentThread() == m_workerThread &&
			m_applyPumpActive.load(std::memory_order_acquire))
	{
		if (m_commands.pending() == 0)
		{
			return;
		}
		m_applyRequest.release();
		m_applyDone.acquire();
		return;
	}
	applyCommands(ScriptCommandQueueCapacity);
}


void ScriptEngine::reportRunResult(RunResult result, const QString& message)
{
	if (result == RunResult::Ok || message.isEmpty())
	{
		return;
	}
	// A script that died must say so on the console as well as in the returned
	// error: an author debugging by prints would otherwise see the output stop
	// with no reason. Console only - m_lastError already carries the verdict for
	// programmatic callers.
	logMessage(message);
}


QString ScriptEngine::resolveProjectPath(const QString& path, bool forWrite, QString* error) const
{
	const QString root = QDir(projectDir()).canonicalPath();
	if (root.isEmpty())
	{
		if (error != nullptr)
		{
			*error = QStringLiteral("sandbox root does not exist");
		}
		return QString();
	}

	QString candidate = QDir(root).absoluteFilePath(path);
	if (QFileInfo(candidate).isAbsolute() && !candidate.startsWith(root))
	{
		if (error != nullptr)
		{
			*error = QStringLiteral("path '%1' escapes the project directory").arg(path);
		}
		return QString();
	}

	// Canonicalize the deepest existing ancestor so symlinks cannot be used to
	// step outside the sandbox.
	const QString realProbe = QFileInfo(deepestExistingAncestor(candidate, root)).canonicalFilePath();
	if (realProbe != root && !realProbe.startsWith(root + QLatin1Char('/')))
	{
		if (error != nullptr)
		{
			*error = QStringLiteral("path '%1' escapes the project directory").arg(path);
		}
		return QString();
	}
	if (!forWrite && !QFileInfo::exists(candidate))
	{
		if (error != nullptr)
		{
			*error = QStringLiteral("file '%1' does not exist in the project directory").arg(path);
		}
		return QString();
	}
	return candidate;
}


void ScriptEngine::pushMidiInEvent(int channel, int key, int velocity, bool noteOn)
{
	const ScriptMidiEvent event{channel, key, velocity, noteOn ? 1 : 0};
	countDroppedMidiInEvent(m_midiIn.write(&event, 1));
}


bool ScriptEngine::popMidiInEvent(ScriptMidiEvent* event)
{
	auto sequence = m_midiInReader.read_max(1);
	if (sequence.size() == 0)
	{
		return false;
	}
	if (event != nullptr)
	{
		*event = sequence[0];
	}
	return true;
}


int ScriptEngine::midiInPending() const
{
	return static_cast<int>(m_midiInReader.read_space());
}


int ScriptEngine::patternCount() const
{
	return Engine::patternStore()->numOfPatterns();
}


int ScriptEngine::patternTrackCount() const
{
	return static_cast<int>(Engine::patternStore()->tracks().size());
}


Track* ScriptEngine::trackAt(int trackIndex) const
{
	const TrackContainer::TrackList& tracks = Engine::patternStore()->tracks();
	if (trackIndex < 0 || trackIndex >= static_cast<int>(tracks.size()))
	{
		return nullptr;
	}
	return tracks[trackIndex];
}


MidiClip* ScriptEngine::patternClipAt(int patternIndex, int trackIndex) const
{
	Track* track = trackAt(trackIndex);
	if (track == nullptr || patternIndex < 0)
	{
		return nullptr;
	}
	return dynamic_cast<MidiClip*>(track->getClip(patternIndex));
}

} // namespace lmms
