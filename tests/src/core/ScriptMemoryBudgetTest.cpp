/*
 * ScriptMemoryBudgetTest.cpp - CODE-6: the Lua memory budget beside the
 *                               instruction budget.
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
 * WHAT THIS PROVES, and how it could be wrong. The instruction budget is a
 * count hook: it bounds TIME. ScriptEngine.cpp:96 used to open its Lua state
 * with luaL_newstate(), whose allocator is plain realloc() with no accounting
 * at all, so nothing bounded SPACE: a script could allocate until the machine
 * started swapping or the OOM killer arrived. The budget added here is a second,
 * independent bound, and the test is a PAIR for that reason - the same script is
 * run twice, once under the shipping budget (it completes and its peak is
 * measured) and once under a budget it cannot fit in (the run is refused, typed,
 * with the refused-allocation count non-zero). A refusal on its own proves
 * nothing: "the script failed" is also what a broken sandbox, a missing library
 * or an engine that never started looks like.
 */

#include <QtTest>

#include <QJsonObject>
#include <QStringList>

#include <limits>

#include "ControlRegistry.h"
#include "Engine.h"
#include "ScriptEngine.h"
#include "ScriptMemoryBudget.h"

using namespace lmms;

namespace
{

//! A script that holds well over the 1 MiB budget under test, and well under
//! the shipping 64 MiB one: sixteen 64 KiB strings fill 1 MiB, and the loop
//! goes to two hundred times that. String.rep is a C function, so the loop
//! costs almost no VM instructions - if this were refused by the INSTRUCTION
//! budget the test would be measuring the wrong cap, which is why the negative
//! control below is the same source.
const char* const MemoryHogSource =
	"local held = {}\n"
	"for i = 1, 200 do held[i] = string.rep('x', 65536) end\n"
	"print('held ' .. tostring(#held) .. ' blocks')\n";

constexpr quint64 OneMiB = 1024ull * 1024ull;

//! A size no allocator may be asked for, read through a volatile so the request
//! reaches the allocator instead of being folded by the optimiser (a constant
//! that size is diagnosed by -Walloc-size-larger-than, which is the refusal
//! under test - and GCC deletes the realloc() call it cannot warn about, which
//! is the undefined behaviour the allocator has to answer for itself).
std::size_t impossibleSize()
{
	static volatile std::size_t impossible = std::numeric_limits<std::size_t>::max();
	return impossible;
}

} // namespace

class ScriptMemoryBudgetTest : public QObject
{
	Q_OBJECT
private slots:

	void initTestCase()
	{
		Engine::init(true);
		// The registry only dispatches handlers once the application says the
		// model is fully up (the ControlRegistryTest idiom).
		ControlRegistry::setReady(true);
		ScriptEngine::instance()->setMemoryBudget(ScriptEngine::DefaultMemoryBudgetBytes);
	}

	void cleanupTestCase()
	{
		ScriptEngine::instance()->setMemoryBudget(ScriptEngine::DefaultMemoryBudgetBytes);
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! The budget is real, and it is a MEMORY budget: the same script that
	//! completes under the shipping cap is refused under a cap it cannot fit in.
	void aScriptThatExceedsTheMemoryBudgetIsRefused()
	{
		ScriptEngine* engine = ScriptEngine::instance();

		// --- the negative control: the shipping budget runs it -------------
		engine->setMemoryBudget(ScriptEngine::DefaultMemoryBudgetBytes);
		QString okError;
		const auto ran = engine->runString(QString::fromUtf8(MemoryHogSource), &okError);
		QVERIFY2(ran == ScriptEngine::RunResult::Ok, qPrintable(okError));
		const quint64 okPeak = engine->lastRunMemoryPeakBytes();
		QVERIFY2(okPeak > OneMiB,
			qPrintable(QStringLiteral("the control run peaked at %1 bytes, so it never held the "
				"memory this test is about").arg(okPeak)));
		QVERIFY2(okPeak < ScriptEngine::DefaultMemoryBudgetBytes,
			qPrintable(QStringLiteral("the control run peaked at %1 bytes, at or over the "
				"shipping budget %2 - the control is not inside the budget")
				.arg(okPeak).arg(ScriptEngine::DefaultMemoryBudgetBytes)));
		QCOMPARE(engine->lastRunMemoryRefusals(), quint64(0));

		// --- the budget under test: 1 MiB cannot hold it -------------------
		engine->setMemoryBudget(OneMiB);
		QString error;
		const auto refused = engine->runString(QString::fromUtf8(MemoryHogSource), &error);
		QCOMPARE(int(refused), int(ScriptEngine::RunResult::ScriptError));
		QVERIFY2(error.contains(QStringLiteral("memory budget exceeded")), qPrintable(error));
		QVERIFY2(!error.contains(QStringLiteral("instruction budget exceeded")),
			qPrintable(QStringLiteral("the instruction budget answered, not the memory budget: %1")
				.arg(error)));
		QVERIFY2(engine->lastRunMemoryRefusals() > 0,
			"the run was refused without a single refused allocation");
		QVERIFY2(engine->lastRunMemoryPeakBytes() <= OneMiB,
			qPrintable(QStringLiteral("the state peaked at %1 bytes, over the %2-byte budget")
				.arg(engine->lastRunMemoryPeakBytes()).arg(OneMiB)));

		// The run never reached its own print: the refusal happened inside the
		// allocation, which is what "the script was stopped, not merely failed
		// afterwards" means.
		QVERIFY2(!engine->takeLogMessages().contains(QStringLiteral("held 200 blocks")),
			"the script finished its loop and failed later");
	}

	//! A refused run leaves the engine usable: the worker thread, the apply
	//! side and the next Lua state are all still there (the failure is a Lua
	//! memory error, not a crash or a stalled worker).
	void theEngineStillRunsAfterARefusedRun()
	{
		ScriptEngine* engine = ScriptEngine::instance();
		engine->setMemoryBudget(OneMiB);
		QString refusedError;
		engine->runString(QString::fromUtf8(MemoryHogSource), &refusedError);

		engine->setMemoryBudget(ScriptEngine::DefaultMemoryBudgetBytes);
		QString error;
		QCOMPARE(int(engine->runString(QStringLiteral("print('still alive')"), &error)),
			int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));
		QVERIFY2(engine->takeLogMessages().contains(QStringLiteral("still alive")),
			"the engine did not survive the refused run");
	}

	//! The budget is drivable through the control surface, which is what makes
	//! it a 0.3.0 feature rather than a constant: the verb sets it, refuses
	//! values outside the declared range instead of clamping them, records the
	//! previous value for control.undo, and script.run reports both the budget
	//! and what the run measured against it.
	void theBudgetIsDrivableThroughTheControlSurface()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		ScriptEngine* engine = ScriptEngine::instance();
		engine->setMemoryBudget(ScriptEngine::DefaultMemoryBudgetBytes);

		const ControlCommand* verb = registry->command(QStringLiteral("script.set_memory_budget"));
		QVERIFY2(verb != nullptr, "script.set_memory_budget is not registered");
		QVERIFY2(verb->mutating, "setting a budget is a write and must be recorded as one");

		// Below the floor: refused, typed, and NOT clamped - a client that asked
		// for something impossible must not be handed a different experiment.
		const ControlResult tooSmall = registry->invoke(QStringLiteral("script.set_memory_budget"),
			QJsonObject{{QStringLiteral("bytes"), 4096}});
		QVERIFY2(!tooSmall.ok, "a budget below the floor was accepted");
		QCOMPARE(tooSmall.errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(controlErrorKindName(tooSmall.errorKind), QStringLiteral("invalid_args"));
		QCOMPARE(engine->memoryBudget(), ScriptEngine::DefaultMemoryBudgetBytes);

		// In range: accepted, reported, and the record names the previous value.
		const ControlResult set = registry->invoke(QStringLiteral("script.set_memory_budget"),
			QJsonObject{{QStringLiteral("bytes"), static_cast<int>(2 * OneMiB)}});
		QVERIFY2(set.ok, qPrintable(set.errorMessage));
		QCOMPARE(set.result.value(QStringLiteral("memory_budget")).toInt(), int(2 * OneMiB));
		QCOMPARE(engine->memoryBudget(), 2 * OneMiB);
		// The registry strips __transaction from the reply and records it, so the
		// inverse is read back from the record - the same reader control.transactions
		// publishes, which is what a client would use.
		const ControlRegistry::Transaction* recorded = registry->lastTransaction();
		QVERIFY2(recorded != nullptr, "the budget change recorded no transaction");
		QCOMPARE(recorded->command, QStringLiteral("script.set_memory_budget"));
		QCOMPARE(recorded->cls, QStringLiteral("snapshot"));
		QVERIFY2(recorded->reversible, "the budget change recorded no inverse");
		QCOMPARE(recorded->before.value(QStringLiteral("memory_budget")).toInt(),
			int(ScriptEngine::DefaultMemoryBudgetBytes));

		// script.run reports the budget in force and the run's own measurement.
		const ControlResult report = registry->invoke(QStringLiteral("script.run"),
			QJsonObject{{QStringLiteral("source"),
				QStringLiteral("local held = {} for i = 1, 32 do held[i] = string.rep('y', 4096) end")}});
		QVERIFY2(report.ok, qPrintable(report.errorMessage));
		QCOMPARE(report.result.value(QStringLiteral("memory_budget")).toInt(), int(2 * OneMiB));
		QVERIFY2(report.result.value(QStringLiteral("memory_peak_bytes")).toInt() > 0,
			"script.run reported no memory measurement");
		QCOMPARE(report.result.value(QStringLiteral("memory_refusals")).toInt(), 0);

		// And the same report shows the refusal when the budget is too small.
		QVERIFY(registry->invoke(QStringLiteral("script.set_memory_budget"),
			QJsonObject{{QStringLiteral("bytes"), static_cast<int>(OneMiB)}}).ok);
		const ControlResult refused = registry->invoke(QStringLiteral("script.run"),
			QJsonObject{{QStringLiteral("source"), QString::fromUtf8(MemoryHogSource)}});
		QVERIFY2(!refused.ok, "a script over the budget ran anyway");
		QVERIFY2(refused.errorMessage.contains(QStringLiteral("memory budget exceeded")),
			qPrintable(refused.errorMessage));

		engine->setMemoryBudget(ScriptEngine::DefaultMemoryBudgetBytes);
	}

	//! BUG 12: setting the budget to the value it already has changes nothing,
	//! so it records nothing. The reply says changed:false, but before the fix
	//! the call still wrote a reversible transaction whose inverse put back the
	//! same value, so the next control.undo spent its one step on that no-op and
	//! left the real change in place. The last record must still be the real one.
	void settingTheBudgetItAlreadyHasRecordsNoUndoStep()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		ScriptEngine* engine = ScriptEngine::instance();
		engine->setMemoryBudget(ScriptEngine::DefaultMemoryBudgetBytes);

		const ControlResult real = registry->invoke(QStringLiteral("script.set_memory_budget"),
			QJsonObject{{QStringLiteral("bytes"), static_cast<int>(2 * OneMiB)}});
		QVERIFY2(real.ok, qPrintable(real.errorMessage));
		QVERIFY(real.result.value(QStringLiteral("changed")).toBool());

		const ControlResult same = registry->invoke(QStringLiteral("script.set_memory_budget"),
			QJsonObject{{QStringLiteral("bytes"), static_cast<int>(2 * OneMiB)}});
		QVERIFY2(same.ok, qPrintable(same.errorMessage));
		QVERIFY2(!same.result.value(QStringLiteral("changed")).toBool(),
			"a repeated budget was reported as a change");
		QCOMPARE(engine->memoryBudget(), 2 * OneMiB);

		// control.undo reads lastTransaction(): it must still describe the real
		// change, whose before-state is the default cap, not the no-op.
		const ControlRegistry::Transaction* last = registry->lastTransaction();
		QVERIFY2(last != nullptr, "the real budget change recorded no transaction");
		QCOMPARE(last->command, QStringLiteral("script.set_memory_budget"));
		QCOMPARE(last->before.value(QStringLiteral("memory_budget")).toInt(),
			int(ScriptEngine::DefaultMemoryBudgetBytes));

		engine->setMemoryBudget(ScriptEngine::DefaultMemoryBudgetBytes);
	}

	//! Port of new-p15-187: the budget check computed `live + (nsize - held)` and
	//! compared that sum against the budget. The sum is unsigned, so a near-max
	//! live count plus an admitted request wrapped it below the budget, the check
	//! passed and the system allocator was handed an allocation the budget exists
	//! to refuse; the live accounting update wrapped the same way. The existing
	//! MaxObjectSize guard already refuses requests above PTRDIFF_MAX, so the wrap
	//! is driven through the state's live count with a request below that limit,
	//! and through the uncapped state whose counter the same update saturates.
	void aLiveCountNearMaxDoesNotWrapPastTheBudget()
	{
		// Control: a request that fits is still admitted, so the assertions
		// below are about the wrap and not about refusing everything.
		ScriptMemoryState fits;
		fits.budget = OneMiB;
		void* const block = ScriptMemoryState::allocate(&fits, nullptr, 0, 4096);
		QVERIFY2(block != nullptr, "a 4 KiB request under a 1 MiB budget was refused");
		QCOMPARE(fits.live, quint64(4096));
		QCOMPARE(fits.refused, quint64(0));
		ScriptMemoryState::allocate(&fits, block, 4096, 0);

		// Budgeted: near UINT64_MAX live plus 1024 wraps to 512, under 1 MiB.
		ScriptMemoryState state;
		state.budget = OneMiB;
		const quint64 nearMax = std::numeric_limits<quint64>::max() - 511;
		state.live = nearMax;
		void* const wrapped = ScriptMemoryState::allocate(&state, nullptr, 0, 1024);
		QVERIFY2(wrapped == nullptr, "the wrapping request returned a block");
		QCOMPARE(state.refused, quint64(1));
		QCOMPARE(state.failed, quint64(0));
		QCOMPARE(state.live, nearMax);

		// Uncapped (budget == 0): the accounting update must saturate instead of
		// wrapping live back to a small number and reopening the budget.
		ScriptMemoryState uncapped;
		uncapped.live = nearMax;
		void* const grown = ScriptMemoryState::allocate(&uncapped, nullptr, 0, 1024);
		QVERIFY2(grown != nullptr, "an uncapped 1 KiB request was refused");
		QCOMPARE(uncapped.live, std::numeric_limits<quint64>::max());
		ScriptMemoryState::allocate(&uncapped, grown, 1024, 0);
	}

	//! A budget refusal and a system allocation failure reach the run as the
	//! SAME LUA_ERRMEM with different causes, and only one of them is fixed by
	//! raising the budget. The allocator counted both as `refused` and every
	//! LUA_ERRMEM was reported as "memory budget exceeded", so a machine that
	//! simply could not allocate was told its budget was exhausted.
	void aSystemAllocationFailureIsNotReportedAsBudgetExhaustion()
	{
		// Cap disabled, so only the SYSTEM can refuse below: nothing here is
		// anywhere near a budget, which is precisely what the shared counter hid.
		ScriptMemoryState system;
		system.budget = 0;
		// A size no allocator can satisfy, so realloc returns null
		// deterministically without asking the machine to actually run dry.
		// Volatile, because a constant that size is diagnosed at compile time
		// rather than handed to realloc, which is the refusal under test.
		static volatile std::size_t impossible = std::numeric_limits<std::size_t>::max();
		QVERIFY(ScriptMemoryState::allocate(&system, nullptr, 0,
			static_cast<std::size_t>(impossible)) == nullptr);
		QCOMPARE(system.failed, quint64(1));
		QVERIFY2(system.refused == 0,
			"a system allocation failure was counted as a budget refusal");

		const QString message = system.memoryErrorMessage(QStringLiteral("not enough memory"));
		QVERIFY2(!message.contains(QStringLiteral("memory budget exceeded")), qPrintable(message));
		QVERIFY2(message.contains(QStringLiteral("system allocation failure")), qPrintable(message));

		// ... and the budget wording a client keys on is unchanged when the
		// budget really is the bound that bit: this is a guard against the fix
		// going too far and blaming the machine for a budget refusal.
		ScriptMemoryState budgeted;
		budgeted.budget = OneMiB;
		QVERIFY(ScriptMemoryState::allocate(&budgeted, nullptr, 0,
			static_cast<std::size_t>(OneMiB) + 1) == nullptr);
		QCOMPARE(budgeted.refused, quint64(1));
		QVERIFY(budgeted.memoryErrorMessage(QStringLiteral("not enough memory"))
			.contains(QStringLiteral("memory budget exceeded")));
	}

	//! A size no allocator may be asked for is refused by the allocator itself,
	//! deterministically: above PTRDIFF_MAX, realloc()'s answer is undefined -
	//! GCC deletes the call and hands back whatever the optimiser left behind -
	//! so the accounting above it has to state this outcome instead of
	//! inheriting it from the optimiser. It is a system allocation failure and
	//! not a budget refusal even with a budget in force: no budget can make four
	//! exabytes fit, so a client is not told to raise a budget it never reached.
	void anImpossibleSizeIsRefusedAsASystemFailure()
	{
		ScriptMemoryState budgeted;
		budgeted.budget = OneMiB;
		QVERIFY2(ScriptMemoryState::allocate(&budgeted, nullptr, 0, impossibleSize()) == nullptr,
			"a size above PTRDIFF_MAX was not refused");
		QCOMPARE(budgeted.failed, quint64(1));
		QCOMPARE(budgeted.refused, quint64(0));
		QCOMPARE(budgeted.live, quint64(0));
		QVERIFY2(!budgeted.memoryErrorMessage(QStringLiteral("not enough memory"))
				.contains(QStringLiteral("memory budget exceeded")),
			"an impossible size was reported as budget exhaustion");

		// The same function's other door: a block the state already holds, asked
		// to grow to an impossible size. A refusal is not a free - the block
		// stays counted. Asserted here rather than in a method of its own: with
		// no budget in force the refusal is what realloc() does anyway when the
		// optimiser keeps the call, so on its own it does not tell the two
		// implementations apart.
		ScriptMemoryState held;
		char* const block = static_cast<char*>(ScriptMemoryState::allocate(&held, nullptr, 0, 64));
		QVERIFY2(block != nullptr, "a 64-byte block was refused");
		QVERIFY2(ScriptMemoryState::allocate(&held, block, 64, impossibleSize()) == nullptr,
			"growing a held block to an impossible size was not refused");
		QCOMPARE(held.live, quint64(64));
		ScriptMemoryState::allocate(&held, block, 64, 0);
	}

	//! The state-creation door misreported the same distinction the run door
	//! was fixed for: when lua_newstate() failed because the SYSTEM refused
	//! its one small allocation, stateRefusedMessage() still said the state
	//! could not be created "within the N-byte memory budget" and pointed at
	//! script.set_memory_budget - advice that cannot help a machine that
	//! simply could not allocate. A budget refusal keeps the old wording.
	void aSystemFailureCreatingAStateIsNotReportedAsBudgetExhaustion()
	{
		ScriptMemoryState system;
		system.budget = OneMiB;
		QVERIFY(ScriptMemoryState::allocate(&system, nullptr, 0, impossibleSize()) == nullptr);
		QCOMPARE(system.failed, quint64(1));
		QCOMPARE(system.refused, quint64(0));
		const QString systemMessage = system.stateRefusedMessage();
		QVERIFY2(!systemMessage.contains(QStringLiteral("could not create a Lua state within")),
			qPrintable(systemMessage));
		QVERIFY2(systemMessage.contains(QStringLiteral("system allocation failure")),
			qPrintable(systemMessage));

		// The budget wording a client keys on is unchanged when the budget
		// really refused the allocation lua_newstate() asked for.
		ScriptMemoryState budgeted;
		budgeted.budget = 1024;
		QVERIFY(ScriptMemoryState::allocate(&budgeted, nullptr, 0,
			static_cast<std::size_t>(OneMiB) + 1) == nullptr);
		QCOMPARE(budgeted.refused, quint64(1));
		QCOMPARE(budgeted.failed, quint64(0));
		const QString budgetMessage = budgeted.stateRefusedMessage();
		QVERIFY2(budgetMessage.contains(
				QStringLiteral("could not create a Lua state within the 1024-byte memory budget")),
			qPrintable(budgetMessage));
		QVERIFY2(!budgetMessage.contains(QStringLiteral("system allocation failure")),
			qPrintable(budgetMessage));
	}
};

QTEST_GUILESS_MAIN(ScriptMemoryBudgetTest)
#include "ScriptMemoryBudgetTest.moc"
