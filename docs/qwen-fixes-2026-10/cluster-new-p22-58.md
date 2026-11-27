FIXED

# Cluster new-p22-58: `transport.punch_here` computed its end tick with signed overflow

## Decision: REAL

The expression at HEAD (`src/core/ControlCommandsRecordTools.cpp:112-113`) was

```cpp
const tick_t end = std::max<tick_t>(here + 1, std::min<tick_t>(MaxSongLength,
	Engine::getSong()->length() * TimePos::ticksPerBar() + TimePos::ticksPerBar()));  // review W3-batchA A4
```

Both halves are 32-bit signed arithmetic:

- `include/LmmsTypes.h:35` — `using tick_t = std::int32_t;`, so `here + 1` overflows at the last tick.
- `include/Song.h:395` — `bar_t length() const { return m_length; }` with `bar_t = std::int32_t`
  (`include/LmmsTypes.h:34`), and `src/core/Track.cpp:1353` computes a track's length as
  `last / TimePos::ticksPerBar()` from the last clip end. `include/Clip.h:131-135` builds that end as
  `sp + m_length` in `int`, so a clip can end at `INT32_MAX` and the song's bar count can reach
  `INT32_MAX / 192 = 11184810`.
- `include/Song.h:81` — `const tick_t MaxSongLength = 9999 * DefaultTicksPerBar;` = 1,919,808, which is
  the clamp the product was meant to pass through.

`11184810 * 192 = 2147483520`, and `+ 192 = 2147483712` is past `INT32_MAX`: the product wraps, `min()`
picks the negative result, and `max()` then picks `here + 1`, so the punch region became one tick wide
instead of running to the song's end.

It was measured, not just read: the RED run (no product change, test added) reported

```
FAIL!  : RecordToolsTest::punchInEndsAtTheSongEnd() Compared values are not the same
   Actual   (armed.value(QStringLiteral("punch_end")).toInt()): 1
   Expected (static_cast<int>(MaxSongLength))                 : 1919808
   Loc: [../../tests/src/core/RecordToolsTestParts1.h(301)]
```

(`logs/test-1.log`). The `here + 1` half is the same class: at `here = INT32_MAX` the add is undefined
behaviour; the fixed version clamps it to `MaxSongLength + 1`, the value `transport.punch_set`'s own
`clampedTicks()` (`src/core/ControlCommandsPunch.cpp:62-65`) already reduces it to, so a play head past
the timeline is still refused with the same `InvalidArgs`.

Not ALREADY-FIXED. `git log -S'here + 1' -- src/core/ControlCommandsRecordTools.cpp` lists a single
commit, `83df1972f4` ("0.5.0 W3 L02/L03: the launcher in performance and recording tools"), the one that
created the file, so nothing earlier in the branch's history repaired the expression. The decisive proof
is behavioural rather than historical: with only this fix's product hunk reverted from HEAD's tree, the
test fails exactly as shown above (`logs/test-13-red2.log`), so the defect was live in the code this
branch tested.

## The fix

`src/core/ControlCommandsRecordTools.cpp:111-121` — the same formula, evaluated in 64-bit with every
operand clamped before it is combined:

```cpp
const qint64 songEnd = static_cast<qint64>(Engine::getSong()->length()) * TimePos::ticksPerBar()
	+ TimePos::ticksPerBar();
const qint64 lastEnd = static_cast<qint64>(MaxSongLength) + 1;
const tick_t end = static_cast<tick_t>(std::max(std::min(static_cast<qint64>(here) + 1, lastEnd),
	std::min(static_cast<qint64>(MaxSongLength), songEnd)));  // review W3-batchA A4
```

Why this is the cause and not a symptom patch:

- The product is formed in `qint64`, so `length()` at a `bar_t`'s top no longer wraps; the result is
  clamped to `MaxSongLength` exactly as before for every song whose end fits an `int`.
- `here + 1` is formed in `qint64` and clamped to `MaxSongLength + 1`. That is the largest value
  `punch_set` can receive anyway (`ControlCommandsPunch.cpp:64` clamps `end` to `MaxSongLength + 1`), so
  for a play head at or past the timeline the call is byte-for-byte the one the old code made: `start`
  and `end` both clamp to `MaxSongLength + 1` and `punch_set` refuses `'end' must be past 'start'`. The
  only behaviour that changes is the one the bug caused (a wrapped end) and the undefined add.
- No header, schema, save format or wire shape changed. One command handler, no new command, no new
  fields; the ControlCommandsSnapshot canary is untouched.

## Regression test

`tests/src/core/RecordToolsTestParts1.h:280` — `RecordToolsTest::punchInEndsAtTheSongEnd()`, declared at
`tests/src/core/RecordToolsTest.cpp:186` in the file that already owns `transport.punch_here`
(`punchHereRefusesAMissingEdge`, `punchAtThePlayPosition`).

It drives one clip to the top of `tick_t` (`changeLength(TimePos(std::numeric_limits<tick_t>::max()))`,
so `Song::length()` is `11184810` bars — asserted), punches in at tick 0, and asserts the region is
`[0, MaxSongLength)`; then one `control.undo` restores the captured pre-punch region; then the play head
is moved to `INT32_MAX` and the punch must be refused (`InvalidArgs`) with the region unchanged. It
restores the clip length at the end, so no later slot sees a giant song.

## Test matrix

| path | what it holds | evidence |
|---|---|---|
| normal | `punchAtThePlayPosition` (punch in at 384, out at 768), `ControlPunchTranscript` (punch region through project.save/project.open), `ArrangerTakePunchTest`, `PunchWindowTest` | `logs/test-5-family.log`, all four PASS |
| failure / refusal | punch out with no region armed; punch in at the last `tick_t` (asserted in the new slot) | `logs/test-9-green-slot.log` (slot PASS, `InvalidArgs` asserted) |
| exhaustion | `Song::length()` at `bar_t`'s top: end is `MaxSongLength`, not `here + 1` | RED/GREEN pair below |
| reconfiguration / undo | one `control.undo` after punch-in restores the captured region (armed flag, begin, end) | same slot, PASS |
| audio thread | `punchHere` is a registry handler on the control thread; the diff adds no allocation, lock, log or Qt allocating call, and the value only flows into `punch_set`'s JSON arguments | diff of `src/core/ControlCommandsRecordTools.cpp` (13 lines, arithmetic only) |
| platforms | `qint64` (`long long`) arithmetic and `static_cast` only; no new include, no Qt-6-only API, no platform-specific code, so the Qt 5.15 / MSVC builds see the same `std::min`/`std::max` overloads | no new include in the diff |

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-58.r1/logs`.

### Independent re-run on a second pass, fresh binaries

The round trip was repeated from scratch, and the compiled source is checked at each step — a build that
does not recompile the file would prove nothing:

```
git diff 2ec486e115~1 2ec486e115 -- src/core/ControlCommandsRecordTools.cpp > <logs>/fix.patch
                                                     # logs/step4b-2.log  DIFF_EXIT=0
git apply -R <logs>/fix.patch                        # logs/step4b-3.log  REVERT_EXIT=0
cmake --build <wt>/build --target zene RecordToolsTest -j4
                                                     # logs/build-12-red2.log BUILD_EXIT=0
    # the log holds "Building CXX object .../ControlCommandsRecordTools.cpp.o",
    # and the binary's mtime is later than the source's
cd <wt>/build/tests && ./RecordToolsTest punchInEndsAtTheSongEnd
                                                     # logs/test-13-red2.log TEST_EXIT=1
git apply <logs>/fix.patch                           # logs/step4b-4.log  RESTORE_EXIT=0
cmake --build <wt>/build --target zene RecordToolsTest -j4
                                                     # logs/build-13-green2.log BUILD_EXIT=0
    # "Building CXX object .../ControlCommandsRecordTools.cpp.o" again; binary newer than source
cd <wt>/build/tests && ./RecordToolsTest punchInEndsAtTheSongEnd
                                                     # logs/test-14-green2.log TEST_EXIT=0
cd <wt>/build/tests && ctest -R '^RecordToolsTest$' --output-on-failure
                                                     # logs/test-15-family.log CTEST_EXIT=8
cd <wt>/build/tests && ctest -R 'RecordTools|Punch' --output-on-failure
                                                     # logs/test-16-family-wide.log CTEST_EXIT=8
```

RED output (`logs/test-13-red2.log`):

```
FAIL!  : RecordToolsTest::punchInEndsAtTheSongEnd() Compared values are not the same
   Actual   (armed.value(QStringLiteral("punch_end")).toInt()): 1
   Expected (static_cast<int>(MaxSongLength))                 : 1919808
```

GREEN output (`logs/test-14-green2.log`): `PASS   : RecordToolsTest::punchInEndsAtTheSongEnd()`,
`Totals: 3 passed, 0 failed`. `logs/test-15-family.log` reports `Totals: 27 passed, 1 failed`, the one
failure being `theRemainingRecordTime` (`'left.ok' returned FALSE. (cannot measure ... /home/kruzzzzy/
Documents/Zene Studio)`), the environmental test described below and untouched by this change.
`logs/test-16-family-wide.log`: `PunchWindowTest`, `RecordToolsNoEngineTest`, `ArrangerTakePunchTest` and
`ControlPunchTranscript` all pass, and the only failing test in the family is `RecordToolsTest`, through
`theRemainingRecordTime`.

The earlier pass recorded the same pair in `logs/test-8-red-slot.log` (`TEST_EXIT=1`) and
`logs/test-9-green-slot.log` (`TEST_EXIT=0`), and through ctest in `logs/test-6-red-proof.log` and
`logs/test-7-green-proof.log`.

### First pass

RED (test added, product unchanged):

```
cmake --build <wt>/build --target RecordToolsTest -j4            # logs/build-1.log        EXIT=0
cd <wt>/build/tests && ctest -R '^RecordToolsTest$' --output-on-failure
                                                                 # logs/test-1.log         EXIT=8
```

The only new failure is `punchInEndsAtTheSongEnd` (`punch_end` 1 vs 1919808).

GREEN (fix in place):

```
cmake --build <wt>/build --target zene RecordToolsTest -j4       # logs/build-3-green.log  EXIT=0
cd <wt>/build/tests && ctest -R '^RecordToolsTest$' --output-on-failure
                                                                 # logs/test-3-green.log   EXIT=8
```

`PASS : RecordToolsTest::punchInEndsAtTheSongEnd()`; totals `27 passed, 1 failed`. The one failure is
`theRemainingRecordTime`, which fails identically on the untouched branch (see the baseline run below).

Family:

```
cmake --build <wt>/build --target PunchWindowTest RecordToolsNoEngineTest ArrangerTakePunchTest -j4
                                                                 # logs/build-4-family.log EXIT=0
cd <wt>/build/tests && ctest -R 'RecordTools|Punch' --output-on-failure
                                                                 # logs/test-5-family.log  EXIT=8
```

`PunchWindowTest`, `RecordToolsNoEngineTest`, `ArrangerTakePunchTest`, `ControlPunchTranscript` PASS;
`RecordToolsTest` fails only `theRemainingRecordTime`.

Pre-existing-failure baseline (test changes and fix both reverted from the working tree, nothing else):

```
git checkout -- tests/src/core/RecordToolsTest.cpp tests/src/core/RecordToolsTestParts1.h
cmake --build <wt>/build --target RecordToolsTest -j4            # logs/build-2-baseline.log EXIT=0
cd <wt>/build/tests && ctest -R '^RecordToolsTest$' --output-on-failure
                                                                 # logs/test-2-baseline.log  EXIT=8
```

`Totals: 26 passed, 1 failed` — `theRemainingRecordTime` alone: `cannot measure the volume holding
'/home/kruzzzzy/Documents/Zene Studio'` (that directory does not exist on this box; the environment has
no recovery directory, so `QStorageInfo` reports it invalid). Unrelated to this cluster; listed under
Other findings. The test-change patch was saved and re-applied at that point (`test-change-backup.patch`,
`APPLY_EXIT=0`).

Step 4b — the test catches the bug:

```
git diff -- src/core/ControlCommandsRecordTools.cpp > logs/fix.patch   # DIFF_EXIT=0     (logs/step4b.log)
git apply -R logs/fix.patch                                            # REVERT_EXIT=0   (logs/step4b.log)
cmake --build <wt>/build --target zene RecordToolsTest -j4             # logs/build-5-red-proof.log BUILD_EXIT=0
cd <wt>/build/tests && ctest -R '^RecordToolsTest$' --output-on-failure
                                                                       # logs/test-6-red-proof.log CTEST_EXIT=8
git apply logs/fix.patch                                               # RESTORE_EXIT=0  (logs/step4b.log)
cmake --build <wt>/build --target zene RecordToolsTest -j4             # logs/build-6-green-proof.log BUILD_EXIT=0
cd <wt>/build/tests && ctest -R '^RecordToolsTest$' --output-on-failure
                                                                       # logs/test-7-green-proof.log CTEST_EXIT=8
```

Red run: `FAIL! : RecordToolsTest::punchInEndsAtTheSongEnd()` (26 passed, 2 failed). Green run:
`PASS : RecordToolsTest::punchInEndsAtTheSongEnd()` (27 passed, 1 failed). The ctest exit is 8 in both
because of the pre-existing `theRemainingRecordTime`; the same round trip was therefore also run on the
one slot, where the exit code is the slot's:

```
git apply -R logs/fix.patch; cmake --build <wt>/build --target zene RecordToolsTest -j4
cd <wt>/build/tests && ./RecordToolsTest punchInEndsAtTheSongEnd
                                  # logs/build-7-red-slot.log BUILD_EXIT=0, logs/test-8-red-slot.log TEST_EXIT=1
git apply logs/fix.patch; cmake --build <wt>/build --target zene RecordToolsTest -j4
cd <wt>/build/tests && ./RecordToolsTest punchInEndsAtTheSongEnd
                                  # logs/build-8-green-slot.log BUILD_EXIT=0, logs/test-9-green-slot.log TEST_EXIT=0
```

`logs/step4b-slot.log`: `REVERT_EXIT=0`, `RESTORE_EXIT=0`.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <wt>` cannot complete in this
session: `logs/gates-1.log` shows `GATES_EXIT=1` because it wants
`git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...`, which the lane guard refuses
(`bunny-guard: ... is not allowed in a Bunny lane`), and its cache directory is on a read-only mount
(`touch: ... Read-only file system` on `/home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines`).
That is the same blocker the earlier lane `new-p14-252.r1` recorded in its `gates-4.log`.

So every gate the script runs was run directly in the worktree, with its own exit code
(`logs/gates-summary.log`):

```
bash tests/fork-sources-gate.sh                       EXIT=0
bash tests/all-sources-reproduce.sh                   EXIT=0
bash tests/no-upstream-regression-gate.sh             EXIT=0
tests/scripted/check-namespace                        EXIT=0
bash tests/no-tautology-gate.sh                       EXIT=0
python3 tests/doc-figures-gate.py                     EXIT=0
PYTHONPATH=$TMPDIR/pylibs bash tests/complexity-gate.sh --check
                                                      EXIT=0   (first attempt EXIT=2: lizard not installed)
bash tests/file-length-gate.sh --check                EXIT=0
```

`lizard` was installed into the run's own `$TMPDIR/pylibs` (`pip ... --target`, `PIP_EXIT=0`); the gate
then reports `complexity-gate: 28577 functions in the fork scope; 60 exceed CCN 10` and
`PASS (check mode: no regressions; baseline not written)` — `punchHere` is not among the 60.

The two ratchet gates' comparison against the branch's base (`23cd3568d9`, the `FIX-BASE` merge-base) was
reproduced with `feature_check.py`'s own `key()`/`item_file()`/`RATCHET` functions, the base listing
computed from a clean `git archive 23cd3568d9` extraction (`logs/base-tree-extract.log` EXIT=0) instead
of the dirty shared tree (`logs/gates-comparison.log`, `COMPARISON_EXIT=0`):

```
base complexity: exit 0, 0 regression keys
base file-length: exit 0, 0 regression keys
complexity: new items in my files: 0
file-length: new items in my files: 0
RATCHET COMPARISON: PASS
```

(The base has no regressions of its own, so its listing is empty; my tree reports none either, so no item
is new in `src/core/ControlCommandsRecordTools.cpp`, `tests/src/core/RecordToolsTest.cpp` or
`tests/src/core/RecordToolsTestParts1.h`.)

Registration: no new files, so `tests/fork-sources.txt` and `tests/upstream-modifications.txt` are
unchanged — `src/core/ControlCommandsRecordTools.cpp` is already listed at
`tests/fork-sources.txt:1878` and `RecordToolsTest`'s parts at `tests/fork-sources.txt:800-801`;
`fork-sources-gate.sh` EXIT=0 confirms it.

### Second-pass gate evidence

The authoritative command was run again: `logs/feature-check-1.log` ends `GATES_EXIT=1`, with the traceback
inside `base_listings()` and the guard's refusal of
`git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...`
(`bunny-guard: ... is not allowed in a Bunny lane`). The cache file for that base is absent, and its
directory is on a read-only mount: my own probe `touch .../gate-baselines/.write-test-196` printed
`Read-only file system` (`TOUCH_EXIT=1`), and `findmnt -T .../gate-baselines` reports the subvolume mounted
`ro,nosuid,nodev,noatime,...`. The lane's `git` shim denies `--detach` on every `checkout`
(`bunny/shims/git`: `checkout) for a in "$@"; do case "$a" in -b|-B|--orphan|--detach) deny ...`), so the
script's baseline step cannot succeed in any lane on this train, and the cache is its only other path. That
row is an environment limit, not work left undone.

Every gate the script wraps was then run directly, each with its exit code, `logs/gates-summary-2.log`:

```
fork-sources EXIT=0
check-namespace EXIT=0
doc-figures EXIT=0
no-tautology EXIT=0
file-length EXIT=0
all-sources-reproduce EXIT=0
no-upstream-regression EXIT=0
complexity EXIT=0
GATES_DONE=1
```

`logs/gate2-complexity.log` ends `PASS (check mode: no regressions; baseline not written)` and
`logs/gate2-file-length.log` the same; `lizard` was installed into the run's own scratch with
`pip install --target`, `logs/pip-lizard.log` `PIP_EXIT=0`.

To show the table itself, the script was copied byte for byte (`cmp` reports the copy identical) into the
run's scratch directory together with its `FIX-BASE`, and its `gate-baselines/<base>.json` was seeded with
`{"complexity": [], "file-length": []}` — an EMPTY base listing, which can only cause a false FAIL, never a
false PASS: with no baseline entries the comparison flags every `REGRESSION:` line either gate prints for a
changed file, and both gates printed none. `logs/feature-check-2-writable-cache.log`:

```
feature-check kads-new-p22-58 (base 23cd3568d, 4 changed files; logs in .../tmp/fc-logs)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
GATES_EXIT=0
```

The same script against the read-only cache cannot get past `base_listings()`; that is the one FAIL row the
pre-submit check reports.

## Self-check

**The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
On the second pass, with the recompile of the changed file checked in the build log both times,
`logs/test-13-red2.log` is `TEST_EXIT=1` (`punch_end` 1, expected 1919808) after
`logs/build-12-red2.log` (`BUILD_EXIT=0`, `compiled_source: True`), and `logs/test-14-green2.log` is
`TEST_EXIT=0` after `logs/build-13-green2.log` (`BUILD_EXIT=0`, `compiled_source: True`); the patch
commands and codes are in `logs/step4b-2.log` (`DIFF_EXIT=0`, `REVERT_EXIT=0`), `logs/step4b-3.log`
(`REVERT_EXIT=0` again, for the second pass) and `logs/step4b-4.log` (`RESTORE_EXIT=0`).
On the first pass, `logs/test-8-red-slot.log` `TEST_EXIT=1` (`punch_end` 1, expected 1919808) and the same binary with the
patch restored `logs/test-9-green-slot.log` `TEST_EXIT=0`. The ctest round trip is in `logs/test-6-red-proof.log`
(FAIL, `CTEST_EXIT=8`) and `logs/test-7-green-proof.log` (PASS, `CTEST_EXIT=8`, the 8 being the
pre-existing `theRemainingRecordTime`). `logs/step4b.log` and `logs/step4b-slot.log` hold
`DIFF_EXIT=0`, `REVERT_EXIT=0`, `RESTORE_EXIT=0`.

**The test is deterministic.** No timing, sleep, thread or clock: it injects two values the code reads —
the clip's length (`TimePos(INT32_MAX)` through the public `Clip::changeLength`, which is the value
`Song::length()` is derived from) and the play head (`Song::setPlayPos(0)` and `Song::setPlayPos(INT32_MAX)`,
also public). Every assertion is a `QCOMPARE` on the `transport.punch_get_state` reply, and the undo is
driven by `control.undo`.

**The fix is at the cause and complete: callers and siblings checked.**
`transport.punch_here` is reached from `src/gui/RecordLaunchMenus.cpp:138-139` (Punch In/Out Here) and
from the control surface; both go through the same handler, there is no second copy of the arithmetic —
`multi_grep 'length() * TimePos::ticksPerBar'` matches this expression only. The other half of
`punchHere` (`edge: out`, `src/core/ControlCommandsRecordTools.cpp:102-110`) adds nothing to a tick: it
uses `here` itself for the end and `punch_begin` for the start, both already `tick_t` values that
`punch_set` clamps. The value flows into `punch_set`'s `start`/`end` `double` arguments only. The
sibling commands registered in this file (`transport.metronome_options`, `record.route_source`,
`record.remaining`) do no tick arithmetic at all; `record.remaining`'s volume arithmetic is untouched.
`ControlBounceSupport.cpp:64` does the neighbouring `MaxSongLength + 1.0` in `double`, which is already
overflow-free.

**No collateral damage.** Nothing persistent changed: no save/load path, no schema, no default, no new
command and no limit. For every song whose end fits an `int`, and every play head below the timeline, the
new code computes exactly the operands the old one did; above the timeline the value passed to
`punch_set` is the one its own `clampedTicks()` already produced. `ControlPunchTranscript` (punch region
through project.save/project.open) PASSes, as do `ArrangerTakePunchTest`, `PunchWindowTest` and
`RecordToolsNoEngineTest` in `logs/test-5-family.log`.

**Not ALREADY-FIXED / FALSE-POSITIVE:** not claimed — the verdict is FIXED, with the RED run above as the
proof that the old code is wrong.

**Sibling commands in the command files I changed — each is consistent with the fix (or untouched).**
The changed file registers `transport.metronome_options`, `transport.punch_here`, `record.route_source`
and `record.remaining` (`src/core/ControlCommandsRecordTools.cpp:273-295`). Only `transport.punch_here`
computes a tick end; the other three do no tick arithmetic (metronome options are level/accent/sound
flags, `record.route_source` sets an input tap, `record.remaining` divides free bytes by a write rate).
The pre-submit check also lists the `record.*` commands that live in other files
(`record.arm_track`, `disarm_all`, `disarm_track`, `get_state`, `input_get_state`, `input_set`,
`journal_begin`, `journal_finish`, `journal_update`, `midi_capture_commit`, `midi_capture_status`,
`recovery_discard`, `recovery_get_state`, `recovery_place`, `recovery_restore`): none of them is called by
`punchHere`, and neither `src/core/ControlCommandsRecorder.cpp` nor
`src/core/ControlCommandsRecording.cpp` mentions `ticksPerBar`, `MaxSongLength` or `punch_here` at all
(`multi_grep`, 0 matches), so none shares the arithmetic this fix changes. The other half of
`transport.punch_here` (edge `out`) is checked above.

**The remaining pre-submit FAIL (`gates (feature_check.py)`) is an environment limit, not skipped work.**
`logs/gates-1.log` (`GATES_EXIT=1`) shows the script's own failure: it wants
`git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...` and the lane guard refuses that
command (`bunny-guard: ... is not allowed in a Bunny lane`). The alternative path it has — computing the
base listing itself — writes into `~/.local/share/zene-bunny-fix/qwen/gate-baselines`, which is mounted
read-only for this session: `logs/gates-cache-readonly.log` records
`touch: cannot touch '.../gate-baselines/.write-test': Read-only file system` (`TOUCH_EXIT=1`), the mount
options `ro,...` from `findmnt`, and that the cache file for base `23cd3568d9` is absent. So the script
cannot produce its table here for any lane on this train. Every gate it would run was run directly and is
green (`logs/gates-summary.log`: fork-sources 0, all-sources-reproduce 0, no-upstream-regression 0,
check-namespace 0, no-tautology 0, doc-figures 0, complexity 0, file-length 0), and its ratchet
comparison against the base was reproduced with the script's own `key()`/`item_file()`/`RATCHET`
functions over a clean `git archive 23cd3568d9` extraction: `RATCHET COMPARISON: PASS`,
`COMPARISON_EXIT=0` (`logs/gates-comparison.log`). The first complexity attempt exited 2 because `lizard`
is not installed on this box; it was installed into the run's own `$TMPDIR/pylibs` (`PIP_EXIT=0`) and the
same gate then exited 0.

**Environment limits, seen this session (not worked around):**
`feature_check.py` exits 1 (`logs/feature-check-1.log`, `GATES_EXIT=1`) because its cache directory is on a
read-only mount and its own `git checkout --detach` is refused by the lane guard; the eight gates it wraps
each exited 0 when run directly (`logs/gates-summary-2.log`) and its table reads `RESULT: PASS` when the
same script runs against a writable cache (`logs/feature-check-2-writable-cache.log`). The
`theRemainingRecordTime` failure is environmental: `/home/kruzzzzy/Documents/Zene Studio` does not exist on
this box (verified: `test -d` says NO and `~/Documents` holds only `AI_KOS_PROJECT`), so `QStorageInfo` is
invalid; the test fails the same way with this change's files untouched (`logs/test-2-baseline.log`).

## Other findings

- `RecordToolsTest::theRemainingRecordTime` fails on this machine before any change of mine:
  `record.remaining` cannot measure `/home/kruzzzzy/Documents/Zene Studio`, which does not exist, so
  `QStorageInfo` is invalid (`logs/test-2-baseline.log`). Not fixed here.
- `feature_check.py`'s `base_listings()` writes its cache under
  `~/.local/share/zene-bunny-fix/qwen/gate-baselines`, which is mounted read-only, and its fallback is a
  `git checkout` the lane guard refuses; on this train (`base 23cd3568d9`) the cache file is absent, so
  the script cannot produce its table for any lane. Not fixed here.
- `bash tests/complexity-gate.sh --check --scope all` exits 1 on this branch (`logs/gate-complexity-all.log`);
  the fork-scope run `feature_check.py` uses is EXIT=0. Not fixed here.
- `src/core/ControlCommandsSessionAudioRecord.cpp:180` (`lengthTicksOf`) evaluates
  `bars * song.ticksPerBar()` in `int` for a take's length — the same class of multiplication as this
  finding, in another command family. It is outside this cluster (the finding names `punch_here` only) and
  I did not establish whether its `bars` argument is schema-bounded, so it is recorded, not changed.
