/*
 * ScriptClock.cpp - scheduled Lua evaluation: the grid, the poll and the
 *                   bounded fire behind the `livecode.*` group (board card #708).
 *
 * See include/ScriptClock.h for where this sits and what it deliberately does
 * not touch. The rules every function here keeps: the audio thread is never on
 * this object's path; pollOnce observes and queues and never runs Lua; at most
 * one hook fire is in progress at a time, started through
 * ScriptEngine::startRun with its per-fire budget passed as an argument; and the
 * fires owed to the schedules go in rotation.
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.
 */

#include "ScriptClock.h"

#include <algorithm>
#include <limits>

#include <QJsonArray>
#include <QTimer>

#include "Engine.h"
#include "ScriptEngine.h"
#include "Song.h"
#include "TimePos.h"

extern "C"
{
#include <lauxlib.h>
#include <lua.h>
}

namespace lmms
{

namespace
{

//! The three hooks, spelled the way livecode.schedule's schema spells them.
const char* const HookBar = "bar";
const char* const HookBeat = "beat";
const char* const HookTransport = "transport";

//! How many of a failure's Lua log lines are folded into lastError, so the
//! read-back shows what the script said without the record growing forever.
constexpr int MaxFoldedLogLines = 4;

//! A failed fire's message: the typed error, then the first few log lines the
//! script printed before it failed (capped, so one bad fire cannot grow the
//! schedule record without bound).
QString foldLogs(const QString& error, const QStringList& logs)
{
	if (logs.isEmpty()) { return error; }
	return error + QStringLiteral(" [log: ")
		+ logs.mid(0, MaxFoldedLogLines).join(QStringLiteral(" | ")) + QLatin1Char(']');
}

bool knownHook(const QString& hook)
{
	return hook == QLatin1String(HookBar) || hook == QLatin1String(HookBeat)
		|| hook == QLatin1String(HookTransport);
}

//! The typed name for a failed fire. The budget case is recognised by the
//! engine's own message (ScriptEngine.cpp: "instruction budget exceeded
//! (... instructions, budget ...)"), so the bound a runaway hit is readable
//! from livecode.get_state without re-running anything.
QString errorKindFor(const QString& error)
{
	return error.contains(QLatin1String("instruction budget exceeded"))
		? QStringLiteral("budget")
		: QStringLiteral("script");
}

//! Store the first boundary strictly after a pos, or saturate at qint64's
//! maximum and report that no later position can be represented. The interval
//! index is FLOOR division: C++'s `/` truncates toward zero, which for a
//! negative position names the interval AFTER the one the tick falls in, so a
//! tick just below a boundary skipped it (-1 with a 192 stride lost the bar
//! line at 0). Negative positions are otherwise first class here - consume()
//! already measures its distance across the sign in unsigned arithmetic.
bool nextBoundaryAfter(qint64 pos, qint64 stride, qint64* next)
{
	const qint64 truncated = pos / stride;
	const qint64 quotient = (pos % stride != 0 && pos < 0) ? truncated - 1 : truncated;
	if (quotient >= std::numeric_limits<qint64>::max() / stride)
	{
		*next = std::numeric_limits<qint64>::max();
		return false;
	}
	*next = (quotient + 1) * stride;
	return true;
}

} // namespace


// ---------------------------------------------------------------------------
// ScriptClockGrid - the pure detector
// ---------------------------------------------------------------------------

int ScriptClockGrid::consume(qint64 pos, qint64 stride, qint64* next, bool* hasNext,
	int* coalesced)
{
	if (stride <= 0 || !*hasNext || pos < *next) { return 0; }
	const quint64 distance = static_cast<quint64>(pos) - static_cast<quint64>(*next);
	const quint64 intervals = distance / static_cast<quint64>(stride);
	if (intervals >= CrossCap)
	{
		const quint64 excess = intervals - (CrossCap - 1);
		const quint64 remaining = static_cast<quint64>(std::numeric_limits<int>::max() - *coalesced);
		*coalesced += static_cast<int>(std::min(excess, remaining));
		*hasNext = nextBoundaryAfter(pos, stride, next);
		return CrossCap;
	}

	const int crossed = static_cast<int>(intervals) + 1;
	const qint64 maxStride = std::numeric_limits<qint64>::max() / crossed;
	if (stride > maxStride || *next > std::numeric_limits<qint64>::max() - stride * crossed)
	{
		*next = std::numeric_limits<qint64>::max();
		*hasNext = false;
	}
	else
	{
		*next += stride * crossed;
	}
	return crossed;
}

void ScriptClockGrid::regrid(qint64 pos, qint64 ticksPerBar, qint64 ticksPerBeat)
{
	m_ticksPerBar = ticksPerBar;
	m_ticksPerBeat = ticksPerBeat;
	m_hasNextBar = nextBoundaryAfter(pos, ticksPerBar, &m_nextBar);
	m_hasNextBeat = nextBoundaryAfter(pos, ticksPerBeat, &m_nextBeat);
}

void ScriptClockGrid::prime(bool playing, qint64 pos, qint64 ticksPerBar, qint64 ticksPerBeat)
{
	if (ticksPerBar <= 0 || ticksPerBeat <= 0) { return; }
	m_playing = playing;
	m_pos = pos;
	if (!playing) { m_nextBar = 0; m_nextBeat = 0; return; }
	regrid(pos, ticksPerBar, ticksPerBeat);
}

ScriptTickEvents ScriptClockGrid::advance(bool playing, qint64 pos, qint64 ticksPerBar,
	qint64 ticksPerBeat)
{
	ScriptTickEvents events;
	if (ticksPerBar <= 0 || ticksPerBeat <= 0) { return events; }

	if (playing != m_playing)
	{
		events.playEdge = playing;
		events.stopEdge = !playing;
	}
	if (!playing)
	{
		m_playing = false;
		m_pos = pos;
		m_nextBar = 0;
		m_nextBeat = 0;
		m_hasNextBar = false;
		m_hasNextBeat = false;
		return events;
	}
	// First observation, a seek backwards, or a meter change: re-anchor where
	// playback IS. Nothing crossed a boundary, so nothing fires.
	if (!m_playing || pos < m_pos || ticksPerBar != m_ticksPerBar
		|| ticksPerBeat != m_ticksPerBeat)
	{
		events.regrids = 1;
		regrid(pos, ticksPerBar, ticksPerBeat);
		m_playing = true;
		m_pos = pos;
		return events;
	}
	events.bars = consume(pos, ticksPerBar, &m_nextBar, &m_hasNextBar, &events.coalesced);
	events.beats = consume(pos, ticksPerBeat, &m_nextBeat, &m_hasNextBeat, &events.coalesced);
	m_pos = pos;
	return events;
}


// ---------------------------------------------------------------------------
// ScriptClock - registry, poll and bounded fire
// ---------------------------------------------------------------------------

ScriptClock& ScriptClock::instance()
{
	// Deliberately never destroyed: command handlers, the timer's lambda and
	// a test may reach this for the whole life of the process.
	static ScriptClock* s_instance = new ScriptClock();
	return *s_instance;
}

ScriptClock::ScriptClock() = default;

bool ScriptClock::parses(const QString& source, QString* error)
{
	// A scratch state, opened for luaL_loadbuffer only: the parser compiles
	// the chunk and never runs it, so no sandbox is needed (nothing executes)
	// and the engine's own state, worker and budgets are not involved. The
	// source is capped by the caller (SourceByteCap), which bounds what the
	// parser may hold.
	lua_State* state = luaL_newstate();
	if (state == nullptr)
	{
		*error = QStringLiteral("could not open a Lua state to check the source with");
		return false;
	}
	const QByteArray bytes = source.toUtf8();
	const int status = luaL_loadbuffer(state, bytes.constData(), static_cast<std::size_t>(bytes.size()),
		"=(livecode)");
	if (status != LUA_OK)
	{
		const char* message = lua_tostring(state, -1);
		*error = QStringLiteral("the source does not compile: %1")
			.arg(message != nullptr ? QString::fromUtf8(message) : QStringLiteral("parse error"));
	}
	lua_close(state);
	return status == LUA_OK;
}

void ScriptClock::primeGrid()
{
	Song* song = Engine::getSong();
	if (song == nullptr) { return; }
	const TimeSig timeSig(song->getTimeSigModel());
	m_grid.prime(song->isPlaying(), static_cast<qint64>(song->getPlayPos().getTicks()),
		song->ticksPerBar(), std::max<qint64>(1, TimePos().ticksPerBeat(timeSig)));
}

void ScriptClock::syncTimer()
{
	if (m_timer == nullptr)
	{
		if (m_schedules.empty()) { return; }
		m_timer = new QTimer();
		m_timer->setInterval(PollMs);
		QObject::connect(m_timer, &QTimer::timeout, [this]() { pollOnce(); });
		// Anchor the grid to the transport as it is BEFORE the first poll:
		// adding a schedule to a song that is already rolling must not read as
		// a play edge, and a timer resuming after an empty period must not
		// fire boundaries the song crossed while nothing was scheduled.
		primeGrid();
		m_timer->start();
		return;
	}
	if (m_schedules.empty()) { m_timer->stop(); }
	else if (!m_timer->isActive()) { primeGrid(); m_timer->start(); }
}

bool ScriptClock::setSchedule(const QString& id, const QString& source, const QString& hook,
	int budget, QString* error)
{
	if (id.isEmpty())
	{
		*error = QStringLiteral("a schedule id must not be empty");
		return false;
	}
	if (!knownHook(hook))
	{
		*error = QStringLiteral("unknown hook '%1': expected bar, beat or transport").arg(hook);
		return false;
	}
	if (source.isEmpty())
	{
		*error = QStringLiteral("the source is empty: there is nothing to evaluate on the hook");
		return false;
	}
	// The cap is in BYTES - the transaction records and the compile check carry
	// the UTF-8 encoding - so count the encoded size, not the UTF-16 units.
	const int sourceBytes = source.toUtf8().size();
	if (sourceBytes > SourceByteCap)
	{
		*error = QStringLiteral("the source is %1 bytes; a scheduled script is capped at %2")
			.arg(sourceBytes).arg(SourceByteCap);
		return false;
	}
	if (!parses(source, error)) { return false; }

	for (ScriptSchedule& entry : m_schedules)
	{
		if (entry.id != id) { continue; }
		// A live edit: the definition moves, the slot's counters stay, so a
		// caller watching fires does not lose them to an edit.
		entry.source = source;
		entry.hook = hook;
		entry.budget = budget;
		syncTimer();
		return true;
	}
	if (m_schedules.size() >= static_cast<std::size_t>(MaxScheduleCount))
	{
		*error = QStringLiteral("the maximum number of scheduled scripts (%1) has been reached")
			.arg(MaxScheduleCount);
		return false;
	}
	ScriptSchedule entry;
	entry.id = id;
	entry.source = source;
	entry.hook = hook;
	entry.budget = budget;
	m_schedules.push_back(entry);
	syncTimer();
	return true;
}

bool ScriptClock::removeSchedule(const QString& id, QString* error)
{
	for (std::size_t index = 0; index < m_schedules.size(); ++index)
	{
		if (m_schedules[index].id != id) { continue; }
		if (m_inFlight && m_inFlightId == id) { ScriptEngine::instance()->cancelAsyncRun(); }
		m_schedules.erase(m_schedules.begin() + static_cast<std::ptrdiff_t>(index));
		syncTimer();
		return true;
	}
	*error = QStringLiteral("no scheduled script '%1'").arg(id);
	return false;
}

bool ScriptClock::hasSchedule(const QString& id) const
{
	for (const ScriptSchedule& entry : m_schedules)
	{
		if (entry.id == id) { return true; }
	}
	return false;
}

QJsonObject ScriptClock::scheduleState(const QString& id) const
{
	for (const ScriptSchedule& entry : m_schedules)
	{
		if (entry.id != id) { continue; }
		QJsonObject out;
		out.insert(QStringLiteral("id"), entry.id);
		out.insert(QStringLiteral("hook"), entry.hook);
		out.insert(QStringLiteral("budget"), entry.budget);
		out.insert(QStringLiteral("source"), entry.source);
		out.insert(QStringLiteral("source_bytes"), entry.source.toUtf8().size());
		return out;
	}
	return QJsonObject();
}

QString ScriptClock::newScheduleId()
{
	QString id;
	do
	{
		id = QStringLiteral("lc-%1").arg(m_nextId++);
	}
	while (hasSchedule(id));
	return id;
}

void ScriptClock::queueHook(const QString& hook, int count)
{
	for (ScriptSchedule& entry : m_schedules)
	{
		if (entry.hook != hook) { continue; }
		const int queued = std::min(count, MaxPendingFires - entry.pending);
		entry.pending += queued;
		entry.pollBudgetSkips += static_cast<quint64>(count - queued);
	}
}

std::vector<std::size_t> ScriptClock::dispatchOrder() const
{
	std::vector<std::size_t> order;
	order.reserve(m_schedules.size());
	for (const char* hook : {HookTransport, HookBar, HookBeat})
	{
		const QString name = QString::fromLatin1(hook);
		for (std::size_t index = 0; index < m_schedules.size(); ++index)
		{
			if (m_schedules[index].hook == name) { order.push_back(index); }
		}
	}
	return order;
}

void ScriptClock::startNextFire(qint64 pos)
{
	if (m_inFlight) { return; }
	const std::vector<std::size_t> order = dispatchOrder();
	const std::size_t total = order.size();
	if (total == 0) { return; }
	for (std::size_t step = 0; step < total; ++step)
	{
		const std::size_t slot = (m_cursor + step) % total;
		ScriptSchedule& entry = m_schedules[order[slot]];
		if (entry.pending == 0) { continue; }
		// Busy: the fire stays owed and the cursor stays, so the next attempt
		// offers the same schedule again.
		if (!startFire(entry, pos)) { return; }
		// The cursor moves after EVERY start, so a heavy schedule takes one turn.
		m_cursor = (slot + 1) % total;
		return;
	}
}

bool ScriptClock::startFire(ScriptSchedule& entry, qint64 pos)
{
	const QString id = entry.id;
	const bool started = ScriptEngine::instance()->startRun(entry.source,
		QStringLiteral("=(livecode:%1)").arg(id), static_cast<quint64>(entry.budget),
		[this, id, pos](const ScriptEngine::AsyncRunResult& result) { onFireDone(id, pos, result); });
	if (!started)
	{
		m_busySkips++;
		return false;
	}
	entry.pending--;
	m_inFlight = true;
	m_inFlightId = id;
	return true;
}

void ScriptClock::onFireDone(const QString& id, qint64 pos, const ScriptEngine::AsyncRunResult& result)
{
	m_inFlight = false;
	m_inFlightId.clear();
	// The schedule may have been removed or edited while the fire ran: find it
	// by id, and record nothing when it is gone.
	for (ScriptSchedule& entry : m_schedules)
	{
		if (entry.id != id) { continue; }
		entry.lastFirePos = pos;
		entry.fires++;
		if (result.result == ScriptEngine::RunResult::Ok) { break; }
		entry.errors++;
		// Classify the raw error BEFORE folding in script-controlled log lines:
		// user log text must not masquerade as an engine failure kind.
		entry.lastError = foldLogs(result.error, result.logs);
		entry.lastErrorKind = errorKindFor(result.error);
		if (entry.lastErrorKind == QLatin1String("budget")) { entry.budgetExceeded++; }
		break;
	}
	startNextFire(m_pos);
}

void ScriptClock::shutdown()
{
	if (m_timer != nullptr) { m_timer->stop(); }
	for (ScriptSchedule& entry : m_schedules) { entry.pending = 0; }
	if (!m_inFlight) { return; }
	// Only now is the engine reached: instance() would otherwise construct it.
	ScriptEngine* engine = ScriptEngine::instance();
	engine->cancelAsyncRun();
	engine->waitForAsyncRun();
}

void ScriptClock::pollOnce()
{
	Song* song = Engine::getSong();
	if (song == nullptr) { return; }
	const bool playing = song->isPlaying();
	const qint64 pos = static_cast<qint64>(song->getPlayPos().getTicks());
	const qint64 ticksPerBar = song->ticksPerBar();
	const TimeSig timeSig(song->getTimeSigModel());
	const qint64 ticksPerBeat = std::max<qint64>(1,
		TimePos().ticksPerBeat(timeSig));
	const ScriptTickEvents events = m_grid.advance(playing, pos, ticksPerBar, ticksPerBeat);

	m_playing = playing;
	m_pos = pos;
	m_ticksPerBar = ticksPerBar;
	m_ticksPerBeat = ticksPerBeat;
	m_regrids += static_cast<quint64>(events.regrids);
	m_coalesced += static_cast<quint64>(events.coalesced);
	if (m_schedules.empty()) { return; }

	if (events.playEdge || events.stopEdge)
	{
		queueHook(QString::fromLatin1(HookTransport),
			(events.playEdge ? 1 : 0) + (events.stopEdge ? 1 : 0));
	}
	if (events.bars > 0) { queueHook(QString::fromLatin1(HookBar), events.bars); }
	if (events.beats > 0) { queueHook(QString::fromLatin1(HookBeat), events.beats); }
	startNextFire(pos);
}

QJsonObject ScriptClock::stateJson() const
{
	QJsonObject out;
	out.insert(QStringLiteral("poll_ms"), PollMs);
	out.insert(QStringLiteral("playing"), m_playing);
	out.insert(QStringLiteral("position_ticks"), m_pos);
	out.insert(QStringLiteral("ticks_per_bar"), m_ticksPerBar);
	out.insert(QStringLiteral("ticks_per_beat"), m_ticksPerBeat);
	out.insert(QStringLiteral("next_bar_ticks"), m_grid.nextBar());
	out.insert(QStringLiteral("next_beat_ticks"), m_grid.nextBeat());
	out.insert(QStringLiteral("count"), static_cast<qint64>(m_schedules.size()));
	out.insert(QStringLiteral("in_flight"), m_inFlight);
	out.insert(QStringLiteral("in_flight_id"), m_inFlightId);

	QJsonArray schedules;
	quint64 fires = 0;
	quint64 errors = 0;
	quint64 budgetExceeded = 0;
	for (const ScriptSchedule& entry : m_schedules)
	{
		QJsonObject one;
		one.insert(QStringLiteral("id"), entry.id);
		one.insert(QStringLiteral("hook"), entry.hook);
		one.insert(QStringLiteral("budget"), entry.budget);
		one.insert(QStringLiteral("source_bytes"), entry.source.toUtf8().size());
		one.insert(QStringLiteral("fires"), static_cast<qint64>(entry.fires));
		one.insert(QStringLiteral("errors"), static_cast<qint64>(entry.errors));
		one.insert(QStringLiteral("budget_exceeded"), static_cast<qint64>(entry.budgetExceeded));
		one.insert(QStringLiteral("poll_budget_skips"), static_cast<qint64>(entry.pollBudgetSkips));
		one.insert(QStringLiteral("pending_fires"), entry.pending);
		one.insert(QStringLiteral("last_fire_ticks"), entry.lastFirePos);
		one.insert(QStringLiteral("last_error"), entry.lastError);
		one.insert(QStringLiteral("last_error_kind"), entry.lastErrorKind);
		schedules.append(one);
		fires += entry.fires;
		errors += entry.errors;
		budgetExceeded += entry.budgetExceeded;
	}
	out.insert(QStringLiteral("schedules"), schedules);

	QJsonObject counters;
	counters.insert(QStringLiteral("fires"), static_cast<qint64>(fires));
	counters.insert(QStringLiteral("errors"), static_cast<qint64>(errors));
	counters.insert(QStringLiteral("budget_exceeded"), static_cast<qint64>(budgetExceeded));
	counters.insert(QStringLiteral("busy_skips"), static_cast<qint64>(m_busySkips));
	counters.insert(QStringLiteral("regrids"), static_cast<qint64>(m_regrids));
	counters.insert(QStringLiteral("coalesced"), static_cast<qint64>(m_coalesced));
	out.insert(QStringLiteral("counters"), counters);
	return out;
}

} // namespace lmms
