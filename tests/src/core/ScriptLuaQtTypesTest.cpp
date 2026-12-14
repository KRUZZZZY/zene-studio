/*
 * ScriptLuaQtTypesTest.cpp - luabridge::Stack<QStringList>::get must not strand
 * the list it was building when a Lua error longjmps out of the conversion.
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

#include <QtTest>

#ifdef __GLIBC__
#include <malloc.h>
#endif

#include <QStringList>

//! glibc's malloc counter (mallinfo2, glibc 2.33) is what makes a stranded
//! QString buffer measurable from inside the process: a buffer whose
//! destructor never ran stays in `uordblks`/`hblkhd`. No other allocator the
//! tests run on exposes such a number, so the leak half of this regression is
//! glibc-only; the behaviour half (conversions and the type error) holds
//! everywhere. This is the counter ScriptStabilisationTest uses for the
//! print() twin of this bug.
#if defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 33))
#define LMMS_TEST_HAVE_MALLOC_COUNTER 1
#endif

#include "ScriptLuaQtTypes.h"

extern "C"
{
#include <lualib.h>
}

namespace
{

/*! \brief Bytes the process's allocator holds in use right now.
 *
 *  A block whose destructor never ran is still counted here: `uordblks` is the
 *  heap space malloc handed out and never took back, `hblkhd` the same for
 *  mmapped blocks. Returns -1 where no such counter exists (see
 *  LMMS_TEST_HAVE_MALLOC_COUNTER).
 */
long long heapInUseBytes()
{
#ifdef LMMS_TEST_HAVE_MALLOC_COUNTER
	const struct mallinfo2 info = mallinfo2();
	return static_cast<long long>(info.uordblks) + static_cast<long long>(info.hblkhd);
#else
	return -1;
#endif
}

//! The C function the scripts call: the one conversion under test, and nothing
//! else. It reports the converted list's size so the scripts can pin the
//! results without a second binding.
int consumeStringList(lua_State* L)
{
	const QStringList values = luabridge::Stack<QStringList>::get(L, 1);
	lua_pushinteger(L, static_cast<lua_Integer>(values.size()));
	return 1;
}

//! Run \a source on \a L; true when it completed. On failure the Lua error
//! message, when there is one, lands in \a error and the stack is restored to
//! its entry height either way.
bool runScript(lua_State* L, const char* source, QString* error = nullptr)
{
	const int base = lua_gettop(L);
	if (luaL_dostring(L, source) == LUA_OK)
	{
		lua_settop(L, base);
		return true;
	}
	if (error != nullptr && lua_gettop(L) > base)
	{
		*error = QString::fromUtf8(lua_tostring(L, -1));
	}
	lua_settop(L, base);
	return false;
}

//! Characters in the long first element of every failing conversion.
constexpr int kFailingElementChars = 8192;
//! Failing conversions driven inside one measurement window.
constexpr int kFailingConversions = 200;
/*! Heap growth one window may leave behind. One stranded element is already
 *  16 KiB (8192 UTF-16 code units), so a window that keeps even eight of them
 *  crosses 128 KiB; the limit leaves the allocator's own bookkeeping room
 *  below the ~3.2 MiB a leak of all 200 conversions costs. */
constexpr long long kGrowthLimitBytes = 128 * 1024;

//! The conversions that must keep working exactly as they did before the fix,
//! and the type error a bad element must still raise. Every expectation is a
//! Lua assert, so the whole battery is one guarded run.
constexpr const char* kBehaviourScript = R"(
assert(consume({'a', 'b'}) == 2, 'two strings')
assert(consume({'a', 42}) == 2, 'a number element is accepted')
local coerced = {'a', 42}
assert(consume(coerced) == 2)
assert(tostring(coerced[2]) == '42', 'the number element converts to its string form')
assert(consume({}) == 0, 'an empty table is an empty list')
assert(consume('not-a-table') == 0, 'a non-table is an empty list')
assert(consume(42) == 0, 'a non-table is an empty list')
local ok, err = pcall(consume, {'x', true})
assert(not ok, 'a boolean element must fail the conversion')
assert(string.find(tostring(err), 'string expected', 1, true), tostring(err))
assert(consume({'after-error'}) == 1, 'the stack stays usable after a failed conversion')
)";

//! Each iteration fails on the boolean second element, after the first has
//! already been converted into the list being built.
constexpr const char* kFailingConversionScript = R"(
for i = 1, 200 do
	local ok = pcall(consume, {string.rep('x', 8192), true})
	assert(not ok, 'the bad element must fail every time')
end
)";

} // namespace

class ScriptLuaQtTypesTest : public QObject
{
	Q_OBJECT
private slots:
	/*! Cluster new-p15-186: Stack<QStringList>::get built the owning
	 *  QStringList first and converted elements into it, so a bad element's
	 *  Lua error (a longjmp, because Lua is built as C) ran no destructor and
	 *  stranded every buffer already converted - outside Lua's memory
	 *  budget, so no budget refusal ever named it. The conversion now
	 *  validates every element before anything owning a buffer exists.
	 *
	 *  Both halves are asserted, because a "fix" that swallowed the error
	 *  would pass the second one alone: the bad element must still fail the
	 *  call with the same type error, and the heap must not grow by the
	 *  lists that were being built when it did. */
	void invalidStringListElementStrandsNoBuffer()
	{
		lua_State* L = luaL_newstate();
		QVERIFY(L != nullptr);
		luaL_openlibs(L);
		lua_pushcfunction(L, &consumeStringList);
		lua_setglobal(L, "consume");

		// (a) the conversions themselves, unchanged: strings, a coerced
		// number, the empty and non-table cases, and the type error.
		QString scriptError;
		QVERIFY2(runScript(L, kBehaviourScript, &scriptError),
			qPrintable(QStringLiteral("the behaviour battery failed: %1").arg(scriptError)));
		QCOMPARE(lua_gettop(L), 0);

		// (b) the storage: two warm-up windows first - the first conversions
		// grow the allocator arena and intern the error strings, which is
		// bookkeeping, not the leak being measured - then one measured
		// window, with the Lua garbage collected before each reading so
		// only blocks no owner can free remain.
		QVERIFY2(runScript(L, kFailingConversionScript), "a warm-up window failed");
		QVERIFY2(runScript(L, kFailingConversionScript), "a warm-up window failed");
		lua_gc(L, LUA_GCCOLLECT, 0);
		lua_gc(L, LUA_GCCOLLECT, 0);
		const long long before = heapInUseBytes();

		QVERIFY2(runScript(L, kFailingConversionScript),
			"the measured window failed before it could be measured");
		lua_gc(L, LUA_GCCOLLECT, 0);
		lua_gc(L, LUA_GCCOLLECT, 0);
		const long long after = heapInUseBytes();
		lua_close(L);

		// (c) the growth: the leak half needs the glibc counter; without it
		// the behaviour battery above is still the whole contract here.
#ifdef LMMS_TEST_HAVE_MALLOC_COUNTER
		QVERIFY2(before >= 0 && after >= 0, "the heap counter must answer on glibc");
		const long long growth = after - before;
		qInfo("heap growth across %d failing conversions: %lld bytes (limit %lld)",
			kFailingConversions, growth, kGrowthLimitBytes);
		QVERIFY2(growth < kGrowthLimitBytes,
			qPrintable(QStringLiteral("%1 failing conversions grew the heap by %2 bytes "
				"(limit %3); each abandoned list owns a %4-character buffer that must not "
				"outlive the error").arg(kFailingConversions).arg(growth)
				.arg(kGrowthLimitBytes).arg(kFailingElementChars)));
#endif
	}
};

QTEST_GUILESS_MAIN(ScriptLuaQtTypesTest)
#include "ScriptLuaQtTypesTest.moc"
