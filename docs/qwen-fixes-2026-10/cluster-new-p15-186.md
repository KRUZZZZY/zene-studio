FIXED

Cluster new-p15-186: "Invalid Lua string-list arguments can leak C++ memory"

## Verdict evidence

REAL, reproduced deterministically, fixed at the cause.

- `include/ScriptLuaQtTypes.h:85-97` (pre-fix): `Stack<QStringList>::get`
  constructed the owning `QStringList result` first, then converted elements
  into it one by one. `Stack<QString>::get` (`include/ScriptLuaQtTypes.h:61-66`)
  calls `luaL_checklstring`, whose failure raises a Lua error. Lua is built
  from C sources (`src/3rdparty/lua/CMakeLists.txt`, `C_STANDARD 99`), so the
  error is a `longjmp` out of the C++ frame (`src/3rdparty/lua/ldo.c` LUAI_THROW
  C branch; `src/3rdparty/lua/lauxlib.c:405` `luaL_checklstring` ->
  `luaL_error` -> `lua_error`): no destructor runs, and every buffer already
  converted into the list is stranded outside Lua's budgeted allocator.
- Measured this session: 200 `pcall` conversions of `{string.rep('x', 8192),
  true}` grew the process heap by 3,299,632 bytes (test-red-4.log), i.e. one
  stranded 8192-char (16 KiB UTF-16) QString per failed call.

## Fix

`include/ScriptLuaQtTypes.h` (`Stack<QStringList>::get`): validate every
element before any owning container exists. The index is absolutised with
`lua_absindex` first; the walk uses the same `lua_rawlen`/`lua_rawgeti`
semantics as before and accepts exactly what `luaL_checklstring` accepts -
`LUA_TSTRING` and `LUA_TNUMBER` (`src/3rdparty/lua/lapi.c:405-423`) - checked
with `lua_type` only, never `lua_tolstring`, so a rejected call does not
mutate the caller's table. A bad element raises `luaL_typeerror(L, -1,
"string")` with the offending element still on top of the stack: the same
message and the same stack state as the old failure path. Only then does the
original building loop run (it can no longer fail on element type). The
non-table-returns-empty behaviour (`lua_istable` guard) is unchanged, as is
`Stack<QStringList>::push` (no owning temporaries).

Siblings checked, unchanged by design: `Stack<QString>::get` (safe alone -
constructs its QString only after the check returns), the push side, and the
two push-side `QStringList` callers (`src/core/ScriptDawBindings.cpp:444`,
`src/core/ScriptBindings.cpp:1100`). No currently registered binding takes a
`QStringList` parameter (searched the Script* TUs), so the defect was latent
in the Stack specialisation's contract; the regression test drives it through
a direct harness, as the scouting brief prescribed.

## Test

`tests/src/core/ScriptLuaQtTypesTest.cpp` (new; registered in
`tests/CMakeLists.txt`, `tests/fork-sources.txt`, `tests/all-sources.txt`).
One slot, `invalidStringListElementStrandsNoBuffer`, with a C function that
calls `luabridge::Stack<QStringList>::get` directly:

- Behaviour battery (Lua asserts): `{'a','b'}` converts; `{'a', 42}` still
  coerces the number; `{}` and non-tables still return an empty list; a bad
  element still fails the `pcall` with a "string expected" error; the stack
  stays usable afterwards.
- Leak half: glibc `mallinfo2` heap counter (the pattern from
  `tests/src/core/ScriptStabilisationTest.cpp:161`, since this build is
  non-ASan: `WANT_DEBUG_ASAN:BOOL=OFF`, so the LSan route the scout proposed
  cannot run here). Two warm-up windows, Lua garbage collected before each
  reading, then 200 failing conversions must grow the heap by less than
  128 KiB. No clocks, no sleeps, no races. Off glibc the behaviour battery
  still runs; the counter half is compiled out.

## Procedure evidence (logs in .../runs/new-p15-186.r1/logs)

- RED first: `ctest -R ScriptLuaQtTypesTest` -> EXIT=8 (test-red-4.log):
  behaviour battery passed; growth 3,299,632 bytes vs 128 KiB limit FAIL.
- Fix rebuilt (`cmake --build build -j4 --target ScriptLuaQtTypesTest zene`,
  build-8.log EXIT=0), then `ctest -R ScriptLuaQtTypesTest` -> EXIT=0
  (test-green-1.log).
- 4b negative control: `git diff -- include/ScriptLuaQtTypes.h > fix.patch`
  (DIFF_EXIT=0), `git apply -R fix.patch` (REVERSE_EXIT=0), rebuild
  (BUILD_EXIT=0), `ctest -R ScriptLuaQtTypesTest` -> EXIT=8
  (test-4b-red.log, same 3,299,632 bytes), `git apply fix.patch`
  (APPLY_EXIT=0), rebuild (build-10.log BUILD_EXIT=0),
  `ctest -R 'ScriptLuaQtTypesTest|ScriptBindingsTest|ScriptStabilisationTest'`
  -> EXIT=0 (test-green-2.log: all 3 passed).
- Wider family: `ScriptDawBindingTest`, `ScriptDawRemovalUndoTest`,
  `ScriptDawModelRegistrationTest`, `ScriptMemoryBudgetTest`,
  `ScriptCommandBridgeTest` all passed (test-family-2.log).
  `ScriptEngineTest::testInstrumentParameterReadWrite` failed there for a
  pre-existing, unrelated reason: the `tripleoscillator` plugin module is not
  built in this tree (`"The plugin \"tripleoscillator\" wasn't found"`,
  ScriptEngineTest.cpp:645), documented in
  docs/qwen-fixes-2026-10/cluster-new-p12-228.md:84 and
  cluster-new-p14-284.md:81. It does not involve this header.
- Gates: `feature_check.py` first run EXIT=1 (all-sources sort order /
  untracked new file); after staging the new test and re-emitting
  `tests/all-sources.txt` in its recipe's derived order, second run EXIT=0,
  all 8 PASS (gates-2.log).

## Impact

Pure Lua-stack conversion layer: no audio-thread, undo, command-queue or
saved-project involvement. The extra pass is O(n) stack reads with no
allocation on the success path; every previously accepted input converts
identically, and previously rejected inputs raise the identical error.

## Self-check

Completion check (`submit_check.py`, submit-check-1.log): RESULT: PASS -
submit, EXIT=0. Its five ASK items, answered with this session's evidence:

1. *Test fails without the fix, passes with it.* Reverted:
   `git apply -R fix.patch` (REVERSE_EXIT=0), rebuild (BUILD_EXIT=0),
   `ctest -R ScriptLuaQtTypesTest` -> EXIT=8 (test-4b-red.log): heap growth
   3,299,632 bytes vs the 131,072 limit. Re-applied: `git apply fix.patch`
   (APPLY_EXIT=0), rebuild, same ctest -> EXIT=0 (test-green-2.log).
2. *Deterministic.* No clocks, sleeps or races: the leak half measures glibc
   `mallinfo2` heap bytes across a fixed count (200) of fixed-size (8192-char)
   failing conversions, after two warm-up windows and explicit
   `lua_gc(LUA_GCCOLLECT)` before each reading; the seam is the direct
   `Stack<QStringList>::get` harness plus the allocator counter. The RED
   growth figure was byte-identical across two independent runs
   (test-red-4.log, test-4b-red.log: both 3,299,632 bytes).
3. *Fix at the cause, siblings consistent.* The change is confined to
   `Stack<QStringList>::get` in `include/ScriptLuaQtTypes.h`: validation uses
   `lua_type` only (never `lua_tolstring`, so caller tables are not mutated on
   the failure path) and accepts exactly `LUA_TSTRING`/`LUA_TNUMBER` per
   `src/3rdparty/lua/lapi.c:405-423`; the index is absolutised up front. The
   building loop, the non-table-returns-empty guard, `Stack<QStringList>::push`,
   `Stack<QString>::get`, and both push-side `QStringList` callers
   (`src/core/ScriptDawBindings.cpp:444`, `src/core/ScriptBindings.cpp:1100`)
   are untouched. A C++-exception "fix" was rejected: direct `Stack::get`
   callers sit inside C `lua_pcall` frames where a foreign exception is UB.
4. *No collateral damage.* No saved-data or project format is involved (pure
   Lua-stack conversion). Every previously accepted input converts
   identically - pinned by the behaviour battery (`{'a','b'}`, `{'a', 42}`
   coercion, `{}`, non-tables) - and previously rejected inputs raise the
   identical error (`luaL_typeerror(L, -1, "string")` with the element on
   top). No limit was added; the validation pass is O(n) stack reads with no
   allocation. The wider script family passed (test-family-2.log); the one
   red slot there, `ScriptEngineTest::testInstrumentParameterReadWrite`,
   fails on the missing `tripleoscillator` plugin module in this tree
   (ScriptEngineTest.cpp:645), a pre-existing environment failure documented
   in cluster-new-p12-228.md:84 and cluster-new-p14-284.md:81, unrelated to
   this header.
5. *ALREADY-FIXED / FALSE-POSITIVE evidence.* Not applicable: the verdict is
   FIXED (first line of this report), on the evidence above.

## Other findings

- `src/3rdparty/luabridge/LuaBridge/List.h` `Stack<std::list<T>>::get` has the
  identical build-then-throw shape. No `std::list` binding was found in the
  Script* translation units, and the file is vendored third-party; flagged
  for separate assessment, not touched here.
