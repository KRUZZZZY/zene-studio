/*
 * ScriptMemoryBudget.h - the Lua allocator behind the script memory budget
 *                        (CODE-6).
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
 * WHY THIS IS ITS OWN FILE. ScriptEngine::ScriptWorker opens one Lua state per
 * run with lua_newstate() and this allocator (ScriptEngine.cpp), and the budget
 * it enforces is the one beside the instruction budget: the count hook bounds
 * how LONG a script may run, this bounds how MUCH it may hold. The machinery is
 * here rather than in ScriptEngine.cpp because ScriptEngine.cpp is a file the
 * 500-line ratchet already grandfathers at 880 lines - the budget's own code
 * must not be the reason that number moves (tests/file-length-gate.sh: a
 * grandfathered file may not grow, and a new file may not open over the limit).
 * The call site stays in ScriptEngine.cpp, where the state is opened.
 */

#ifndef LMMS_SCRIPT_MEMORY_BUDGET_H
#define LMMS_SCRIPT_MEMORY_BUDGET_H

#include <QString>

#include <cstdlib>
#include <cstddef>
#include <limits>

namespace lmms
{

/*! \brief The allocator's bookkeeping for one Lua state (CODE-6).
 *
 * One instance lives on the worker thread for the duration of one run and is
 * handed to lua_newstate() as the allocator's user data, so the count of live
 * bytes and the cap they are measured against belong to the state that owns
 * them: no global, no lock, and nothing a script can read, reset or widen.
 * `budget == 0` disables the cap (reachable from C++ only: the control
 * surface's script.set_memory_budget refuses anything outside the range
 * ScriptEngine declares).
 */
struct ScriptMemoryState
{
	quint64 live = 0;    //!< bytes the Lua state currently holds
	quint64 peak = 0;    //!< high-water mark of live
	quint64 budget = 0;  //!< the cap, in bytes; 0 disables it (C++ only)
	quint64 refused = 0; //!< allocations refused because they would cross it
	//! Allocations the SYSTEM refused - realloc returned null, or the request
	//! was a size no allocator may be asked for at all (above MaxObjectSize) -
	//! with the budget nowhere near reached. Kept apart from `refused` because
	//! the two have different causes and a client can only act on one of them:
	//! raising the budget does nothing for a request the machine cannot
	//! satisfy.
	quint64 failed = 0;

	//! The largest block C can represent (PTRDIFF_MAX), and so the largest size
	//! an allocator may be asked for. A request above it is not merely refused
	//! by the machine: handing it to realloc() is undefined, and GCC deletes the
	//! call outright, so the caller would be handed whatever the optimiser left
	//! behind - a pointer that is neither the block nor NULL - and no failure
	//! would be counted for it.
	static constexpr std::size_t MaxObjectSize =
		static_cast<std::size_t>(std::numeric_limits<std::ptrdiff_t>::max());

	/*! \brief Lua's allocator: counts live bytes and REFUSES what would cross
	 *  the budget.
	 *
	 * luaL_newstate() would install a bare realloc() with no accounting at all;
	 * this is the allocator lua_newstate() is given instead. Lua's contract for
	 * an allocator is realloc()'s - return NULL and the caller sees a memory
	 * error - which is exactly the behaviour a budget needs: a run that asks for
	 * more than the budget becomes a LUA_ERRMEM the run reports, instead of an
	 * allocation that keeps growing until the OOM killer takes the process.
	 *
	 * \a osize is only a real size when \a pointer is non-NULL: with a NULL
	 * pointer Lua passes the TYPE of the object being allocated (LUA_TSTRING and
	 * friends), which must not be subtracted from the live count.
	 */
	static void* allocate(void* userData, void* pointer, std::size_t osize, std::size_t nsize)
	{
		ScriptMemoryState* memory = static_cast<ScriptMemoryState*>(userData);
		if (memory == nullptr)
		{
			return std::realloc(pointer, nsize);
		}

		// The work is one call of resizeBlock(): the free path, the impossible
		// size, the budget and the machine, in that order.
		return resizeBlock(*memory, pointer, pointer != nullptr ? osize : 0, nsize);
	}

private:
	//! One call of the allocator, charged against \a memory. \a held is the size
	//! of the block \a pointer already stands for (0 when it is NULL).
	/*! Split out of allocate() rather than written inline in it: the accounting
	 *  is the half with the branches, and the complexity ratchet
	 *  (tests/complexity-gate.sh) measures the function it lives in - growing
	 *  allocate() itself is what the gate refuses. */
	static void* resizeBlock(ScriptMemoryState& memory, void* pointer, std::size_t held,
			std::size_t nsize)
	{
		if (nsize == 0)
		{
			// Lua freeing a block. Nothing is refused here: a budget that could
			// not shrink would leak the very memory it bounds.
			if (pointer != nullptr)
			{
				memory.live = memory.live > held ? memory.live - held : 0;
				std::free(pointer);
			}
			return nullptr;
		}

		if (nsize > MaxObjectSize)
		{
			// No budget can make this satisfiable and no allocator can be asked
			// for it, so it is a system allocation failure rather than a
			// refusal: counted as one, and refused here, before realloc() is
			// handed a size it is not defined to receive.
			++memory.failed;
			return nullptr;
		}

		if (nsize > held && exceedsBudget(memory, held, nsize))
		{
			// Refused. The block Lua already holds stays valid and stays
			// counted, so the failure leaves the state consistent for the
			// error path that unwinds it.
			++memory.refused;
			return nullptr;
		}

		void* block = std::realloc(pointer, nsize);
		if (block == nullptr)
		{
			// A real allocation failure rather than a budget refusal: the machine
			// said no with the budget nowhere near reached. Counted on its own
			// counter, NOT as a refusal - ScriptEngine's LUA_ERRMEM report reads
			// the two apart, so a script is no longer told its budget was
			// exhausted when the system was simply out of memory.
			++memory.failed;
			return nullptr;
		}
		memory.live = grownLive(memory.live, held, nsize);
		if (memory.live > memory.peak)
		{
			memory.peak = memory.live;
		}
		return block;
	}

	//! Whether growing a block from \a held to \a nsize bytes would cross the
	//! budget (requires \a nsize > \a held, as resizeBlock() checks). The
	//! growth is compared against what is LEFT of the budget, never added to
	//! \a live first: `live + growth` wraps for a near-UINT64_MAX live count,
	//! and a wrapped sum can fall below the budget and hand an oversized
	//! allocation to the system allocator. A disabled budget refuses nothing;
	//! a state already over a lowered budget refuses any growth, because there
	//! is nothing left to grow into.
	static bool exceedsBudget(const ScriptMemoryState& memory, std::size_t held,
			std::size_t nsize)
	{
		if (memory.budget == 0)
		{
			return false;
		}
		if (memory.live > memory.budget)
		{
			return true;
		}
		return nsize - held > memory.budget - memory.live;
	}

	//! The live count after \a held grows to \a nsize, saturated instead of
	//! wrapped: an allocation that pushed the count past the largest quint64
	//! must not wrap back to a small number and reopen the budget. With the
	//! budget enabled exceedsBudget() makes that unreachable; `budget == 0`
	//! disables the cap (C++ only), so the arithmetic is guarded.
	static quint64 grownLive(quint64 live, std::size_t held, std::size_t nsize)
	{
		const quint64 base = live > held ? live - held : 0;
		const quint64 room = std::numeric_limits<quint64>::max() - base;
		return nsize > room ? std::numeric_limits<quint64>::max() : base + nsize;
	}

public:

	//! Why a run failed with LUA_ERRMEM, in words: which bound was hit, what was
	//! measured against it, and how many allocations were refused. Lua's own
	//! text ("not enough memory") says none of that, and the instruction
	//! budget's message is this tree's precedent for naming the limit.
	QString budgetExceededMessage(const QString& luaMessage) const
	{
		return QStringLiteral("memory budget exceeded (%1 bytes live, peak %2, budget %3, "
			"%4 refused allocation(s)) - script aborted: %5")
			.arg(live).arg(peak).arg(budget).arg(refused).arg(luaMessage);
	}

	//! Why a run failed with LUA_ERRMEM, naming the bound that actually bit.
	/*! A budget refusal and a system allocation failure are the same Lua error
	 *  with different causes, and only one of them is fixed by raising the
	 *  budget - so the report says which one happened instead of always
	 *  blaming the budget. A refusal still leads with the budget sentence, so
	 *  the wording a client keys on is unchanged for the budget case. */
	QString memoryErrorMessage(const QString& luaMessage) const
	{
		if (refused == 0 && failed > 0)
		{
			return QStringLiteral("system allocation failure, not a memory budget exhaustion "
				"(%1 bytes live, peak %2, budget %3, %4 system allocation failure(s), 0 refused "
				"allocation(s)) - the machine could not satisfy the allocation; raising the script "
				"memory budget will not help - script aborted: %5")
				.arg(live).arg(peak).arg(budget).arg(failed).arg(luaMessage);
		}
		return budgetExceededMessage(luaMessage);
	}

	//! Why a state could not be opened at all, naming the bound that actually
	//! bit: "could not create a Lua state" alone cannot tell a client whether
	//! the machine refused the allocation or the budget did, and only one of
	//! those is fixed by raising the budget - the same distinction
	//! memoryErrorMessage() makes for a run that fails part-way through.
	QString stateRefusedMessage() const
	{
		if (refused == 0 && failed > 0)
		{
			return QStringLiteral("could not create a Lua state: a system allocation failure "
				"(%1 bytes live, peak %2, budget %3, %4 system allocation failure(s)) - "
				"the machine could not satisfy the allocation; raising the script "
				"memory budget will not help")
				.arg(live).arg(peak).arg(budget).arg(failed);
		}
		return QStringLiteral("could not create a Lua state within the %1-byte memory budget "
			"(the budget is set with script.set_memory_budget)").arg(budget);
	}
};

} // namespace lmms

#endif // LMMS_SCRIPT_MEMORY_BUDGET_H
