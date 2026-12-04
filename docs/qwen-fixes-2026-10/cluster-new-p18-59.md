FIXED

# cluster new-p18-59: an invalid VCA parent attribute attached to group zero

## Verdict

**REAL.** `Mixer::loadSettings` read the `<vcagroup parent="...">` attribute with
`QString::toInt()` and ignored whether the conversion succeeded
(`src/core/Mixer.cpp:3153` before this change). `QString::toInt()` answers 0 for a
value it cannot convert, and 0 is a real group id: `VcaGroup::NoParent` is -1
precisely because "group ids start at 0, so 0 is a group, not 'none'"
(`include/VcaGroup.h:150-151`). So a present but non-numeric `parent` nested the
group under group 0, and `vcaGroupGain` (`src/core/MixerGroups.cpp:39-55`)
multiplied group 0's fader into that group's members. The fix reads the attribute
only when it parses and otherwise keeps `VcaGroup::NoParent`
(`src/core/Mixer.cpp:3153-3162`).

## Evidence (file:line)

- **The bug (before the fix):** `group->setParentId( groupDom.attribute( "parent",
  QString::number( VcaGroup::NoParent ) ).toInt() );` - attribute present and
  non-numeric gives `toInt() == 0` with `ok == false`, and the failure value was
  stored as if it were a group id. Line 3153 of the pre-fix file; the same code
  with the fix in place is `src/core/Mixer.cpp:3153-3162`.
- **0 is a group id, not "none":** `include/VcaGroup.h:150-151`
  (`static constexpr int NoParent = -1;` and the comment on the line above it).
- **How a parent is consumed:** `vcaGroupGain()` walks `parentId()` and multiplies
  each ancestor's gain into the group's published gain
  (`src/core/MixerGroups.cpp:39-55`); `Mixer::refreshGroups` applies it to every
  member channel (`src/core/Mixer.cpp:1304-1326`).
- **The intended contract:** `vca.set_parent` resolves the parent to an existing
  group and refuses an unknown one, then refuses a loop
  (`src/core/ControlCommandsVcaNest.cpp:126-140`). The file writer only ever
  records a parent the model held, and only when it is not `NoParent`
  (`src/core/Mixer.cpp:2835`). A saved project therefore never contains
  `parent="bad"`, and an unparseable value can only come from a malformed file -
  where the safe reading is "no parent".
- **The fix:** parse first, commit only on success -
  `bool parentParsed = false; ... .toInt( &parentParsed ); group->setParentId(
  parentParsed ? parentId : VcaGroup::NoParent );` (`src/core/Mixer.cpp:3153-3162`).

## Test matrix (`tests/src/core/VcaGroupTest.cpp:992-1054`, `invalidParentAttributeLoadsAsNoParent`)

| Case | What it checks | Result (log) |
|---|---|---|
| Normal path - the value the application writes | Save a group nested in group 0 (`parent="0"`), load it: `parentId() == 0` and the member's published gain is group 0's fader (0.5) | PASS in `test-3.log`, `test-7.log`; also PASS in the RED run `test-6.log` (this is the collateral guard, not the bug) |
| Failure - present but not a number | `parent="bad"`: `parentId() == VcaGroup::NoParent`, the member's gain stays 1.0 (group 0's fader does not reach it), and group 0's own member still publishes 0.5 | FAIL before the fix (`test-6.log`: `parent="bad" loaded as parent 0`), PASS after (`test-7.log`) |
| Failure - number wider than an int | `parent="99999999999"`: `NoParent`, not 0 | PASS in `test-7.log` |
| Absence / default | attribute removed: `NoParent` and unity gain | PASS in `test-7.log` |
| Reconfiguration | Four consecutive `loadSettings` calls on the same mixer (valid, bad, huge, absent) each start from the loader's own `clearVcaGroups`, so no state leaks between them | PASS in `test-7.log` |
| Exhaustion / queue dimension | None: the loader runs on the control thread and no limit or queue is involved | Not a test dimension |
| Audio-thread constraint | The change is a load-time control-thread branch; the audio path (`vcaGroupGain`/`refreshGroups`) is untouched. `theVcaMultiplyOnTheAudioPathAllocatesNothing` | PASS in `test-1.log`, `test-3.log`, `test-7.log` |
| Supported-platform build | `QString::toInt(bool*)` is Qt 5.15 and Qt 6 API; no platform-specific code added. Only the linux build was run here | Partly verified (linux build + test only) |
| Old projects | `legacyProjectLoadsAndRendersUnchanged` (no `<vcagroup>` at all) and `groupingSurvivesSaveAndReload` | PASS in `test-1.log`, `test-3.log`, `test-7.log` |

## Commands and exit codes

All paths are absolute; every command was run with its output redirected to
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-59.r1/logs/` and the exit
code appended unpiped.

- **RED (test first, product code unchanged):**
  `cmake --build build --target VcaGroupTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?`
  - `EXIT=0` (`build-1.log`, last line).
  `cd build/tests && ctest -R '^VcaGroupTest$' --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?`
  - `EXIT=8` (`test-1.log`): `FAIL! : VcaGroupTest::invalidParentAttributeLoadsAsNoParent() 'mixer->vcaGroup(1)->parentId() == VcaGroup::NoParent' returned FALSE. (parent="bad" loaded as parent 0)`,
    `Totals: 20 passed, 1 failed`, `1 tests failed out of 1`.
- **GREEN:**
  `cmake --build build --target zene VcaGroupTest -j4 > .../logs/build-2.log 2>&1; echo EXIT=$?`
  - `EXIT=0`; the log shows `Building CXX object src/CMakeFiles/lmmsobjs.dir/core/Mixer.cpp.o`,
    `Linking CXX executable ../zene` and `Linking CXX executable VcaGroupTest`.
  `cd build/tests && ctest -R '^VcaGroupTest$' --output-on-failure > .../logs/test-2.log 2>&1; echo EXIT=$?`
  - `EXIT=0`: `1/1 Test #272: VcaGroupTest ... Passed`, `100% tests passed`.
  `cd build/tests && ./VcaGroupTest invalidParentAttributeLoadsAsNoParent > .../logs/test-3.log 2>&1; echo EXIT=$?`
  - `EXIT=0`: `PASS : VcaGroupTest::invalidParentAttributeLoadsAsNoParent()`,
    `VCA_EVIDENCE parent_load valid_0=0 bad=NoParent huge=NoParent absent=NoParent gain_after_bad=1`.
- **Step 4b (prove the test catches the bug, product hunk only):**
  1. `git diff -- src/core/Mixer.cpp > .../logs/fix.patch` - `EXIT=0` (22 lines, `4b.log`).
  2. `git apply -R .../logs/fix.patch` - `EXIT=0` (`4b.log`); `git diff --stat -- src/core/Mixer.cpp` then printed nothing.
  3. `cmake --build build --target zene VcaGroupTest -j4 > .../logs/build-4.log 2>&1; echo EXIT=$?` - `EXIT=0`.
  4. `cd build/tests && ./VcaGroupTest invalidParentAttributeLoadsAsNoParent > .../logs/test-6.log 2>&1; echo EXIT=$?` - **`EXIT=1`**:
     `FAIL! : ... 'mixer->vcaGroup(1)->parentId() == VcaGroup::NoParent' returned FALSE. (parent="bad" loaded as parent 0)`, `Totals: 2 passed, 1 failed`.
  5. `git apply .../logs/fix.patch` - `EXIT=0` (`4b.log`); `git diff --stat` showed `src/core/Mixer.cpp | 11 ++++++++++-`.
  6. `cmake --build build --target zene VcaGroupTest -j4 > .../logs/build-5.log 2>&1; echo EXIT=$?` - `EXIT=0` (Mixer.cpp recompiled, `zene` and `VcaGroupTest` relinked).
  7. `cd build/tests && ./VcaGroupTest invalidParentAttributeLoadsAsNoParent > .../logs/test-7.log 2>&1; echo EXIT=$?` - **`EXIT=0`**, `Totals: 3 passed, 0 failed`.
- **Family (`ctest -R`):**
  `cmake --build build --target ControlVcaCommandsTest ControlVcaNestTest ControlVcaEditGroupsTest ControlVcaLockedEditsTest VcaRefreshAtomicityTest MixingRoutingTest MixerRoutingBackwardCompatTest VcaStripLifetimeTest VcaStripViewTest -j4 > .../logs/build-3.log 2>&1; echo EXIT=$?` - `EXIT=0`.
  `cd build/tests && ctest -R '^(VcaGroupTest|ControlVcaCommandsTest|ControlVcaNestTest|ControlVcaEditGroupsTest|ControlVcaLockedEditsTest|VcaRefreshAtomicityTest|MixingRoutingTest|MixerRoutingBackwardCompatTest|VcaStripLifetimeTest|VcaStripViewTest)$' --output-on-failure > .../logs/test-5.log 2>&1; echo EXIT=$?` - `EXIT=0`, `100% tests passed out of 10`.
- **Gates:** the prescribed command
  `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
  cannot run in this lane: its base-listing cache for `23cd3568d9` is missing, so it
  does `git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9`, and the lane's
  git guard refuses `checkout --detach` (`feature-check-shared.log`, `EXIT=1`,
  `... returned non-zero exit status 97`). The cache directory is also read-only for
  this session (`OSError: [Errno 30] Read-only file system`), and `lizard` was not
  installed for the system python (installed into a scratch venv under `$TMPDIR`
  instead; `venv.log`, `pip EXIT=0`). To still get an honest table, the same
  `feature_check.py` was run from a writable scratch `ROOT` (`$TMPDIR/fc`, a copy of
  the script plus `FIX-BASE`), with the base listing computed by the gate's own
  scripts in a clean `git archive 23cd3568d9` tree:
  - `git -C <worktree> archive 23cd3568d9 | tar -x -C $TMPDIR/base-23cd3568d9` - `archive EXIT=0` (`base-listing.log`).
  - `bash tests/complexity-gate.sh --check` and `bash tests/file-length-gate.sh --check`
    in that extracted tree - `EXIT=0` / `EXIT=0` (`base-complexity.log`,
    `base-file-length.log`; both PASS, no `REGRESSION:` lines, so the base listing is
    empty, exactly as the cache would record it).
  - `PATH=$TMPDIR/gatevenv/bin:$PATH python3 $TMPDIR/fc/feature_check.py <worktree> > .../logs/feature-check-1.log 2>&1; echo EXIT=$?`
    - `EXIT=0`, `RESULT: PASS`, all eight gates PASS (`fork-sources`,
    `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`,
    `no-tautology`, `doc-figures`, `complexity`, `file-length` = "no new item in your
    files"), header `base 23cd3568d, 3 changed files`.

## Self-check

**1. The regression test FAILS with the product change reverted and PASSES with it.**
`test-6.log` (product hunk reversed with `git apply -R`, `EXIT=0`; rebuilt,
`build-4.log` `EXIT=0`): `EXIT=1`, the assertion at
`tests/src/core/VcaGroupTest.cpp:1033` reports `parent="bad" loaded as parent 0`.
`test-7.log` (hunk restored with `git apply`, `EXIT=0`; rebuilt, `build-5.log`
`EXIT=0`): `EXIT=0`, `Totals: 3 passed, 0 failed`. Both runs are the test executable
itself, so no ctest pass-through hides the slot.

**2. The test is deterministic.** It builds the fixture with the product's own
`Mixer::saveSettings`, then injects fixed attribute strings (`"bad"`,
`"99999999999"`, removed) into the saved element and calls
`Mixer::loadSettings` four times. There is no clock, sleep, thread, file I/O or
`rand` in the slot; gains are compared bit-exactly (`bitEqual`) against 0.5 and
1.0, which are exact in binary.

**3. The fix is at the cause and complete.** Every read of the `parent` attribute
in the tree is this one line (the writer is `src/core/Mixer.cpp:2835`; the command
path is `src/core/ControlCommandsVcaNest.cpp:126-140`, which resolves and
loop-checks a parent before it is stored, so it needs no change). The other
attributes of the same `<vcagroup>` loader were checked for the same class of
error: `id` (`:3136`, absent is the only special case; a non-numeric id lands on
an already-taken slot and `createVcaGroup` assigns the lowest free id with a
`qWarning`, the behaviour covered by `duplicateGroupIdsPreserveLaterGroup`),
`locked`, `links` and `suspended` are read as strings or as `toInt() != 0`, where
a failed conversion equals the documented default, so none of them can silently
select a real object. `setParentId` itself stays a plain setter: the command path
has already validated its argument, and clamping inside the setter would change
that path. `VcaGroup.h` was not touched, so no header rebuild was needed beyond
`Mixer.cpp` and the targets that link it.

**4. No collateral damage.** The file's own value still round-trips: the valid
`parent="0"` case loads as group 0 and scales the member by 0.5 (asserted in the
same test, and it also passes in the RED run, which shows the test is not simply
rejecting every parent). An absent attribute behaves as before (`NoParent`), and
projects written before the nesting feature have no `parent` at all
(`legacyProjectLoadsAndRendersUnchanged`, `groupingSurvivesSaveAndReload`, both
PASS in `test-1.log` and `test-7.log`; the reload there is byte-identical). The
check rejects nothing a legitimate caller writes, because the writer only emits
an int.

**5. Things I could not do in this environment (recorded, not hidden).**

- The prescribed gate command fails here on the lane guard and the read-only
  cache, described above; the equivalent run of the same script from a writable
  `ROOT` is `feature-check-1.log`, `EXIT=0`, `RESULT: PASS`. `submit_check.py`'s
  own `gates (feature_check.py)` row runs the shared script and therefore fails
  with the same guard output, before and after the commit. The final post-commit
  run is `submit-check-3.log`: `PASS commits on the branch`, `PASS working tree
  clean`, `PASS report`, `PASS tests added or changed`, `FAIL gates
  (feature_check.py)` - `RESULT: FAIL - 1 item(s) to fix before submitting` - and
  the gate detail is the same `git ... checkout ... --detach ...` line refused with
  `exit status 97` from `feature-check-shared.log`. I could not remove that blocker
  from inside this lane: the cache directory is mounted read-only for the session
  (`OSError: [Errno 30] Read-only file system`) and `git checkout --detach` in the
  cache worktree is refused by the guard (exit 97).
- Only the linux build and test were run. No Qt 5.15/MSVC/macOS build was made in
  this session.
- Local TSan does not run on this box; the change has no concurrency dimension
  (load-time, control thread), so no race is introduced or reasoned about beyond
  that.

## Other findings

- **Not fixed, outside this finding:** `<vcagroup id="bad">` (present, non-numeric)
  also converts to 0. The `createVcaGroup` duplicate-id fallback keeps the group's
  contents (covered by `duplicateGroupIdsPreserveLaterGroup`), but the group is
  renumbered to the lowest free id rather than keeping the file's identity. It is a
  different attribute and a different contract; leaving it alone keeps this diff to
  the reported bug.
- **Not fixed, outside this finding:** a numeric `parent` that names a group which
  does not exist, or one that closes a loop, is still stored as written by the
  loader. `vcaGroupGain` and `wouldLoop` already stop at an unknown or repeated
  group (`src/core/MixerGroups.cpp:39-65`), so it is harmless at runtime, but the
  loader does not normalise it the way `vca.set_parent` would.
- **`ControlMixingStripFeatures` fails in this build tree** (`test-4.log`): every
  console-strip assertion reports `this build has no console module`. That is a
  build-configuration gap unrelated to this change - the test never touches a VCA
  group, and its failure messages are all about the missing Console module. I ran
  it only after the fix, so I am not claiming it also failed before it.
