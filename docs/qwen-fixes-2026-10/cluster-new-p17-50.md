FIXED

# cluster new-p17-50 — BUG 3: oversized project latency overrides silently revert to automatic latency

**Verdict: FIXED** — `src/core/DeviceOptions.cpp` (`DeviceOptions::load`, the `latency-override` attribute).

## What was wrong (evidence seen this session)

`DeviceOptions::load()` read the attribute into an `int` and treated a failed read as "no override":

```cpp
// src/core/DeviceOptions.cpp:116-117 before the change
const int latency = element.attribute(kLatency).toInt(&ok);
latencyOverride = ok ? std::clamp(latency, -1, MaxLatencyOverride) : -1;
```

`QString::toInt` (Qt 6 docs, `qtcore/qstring.html`, "Returns 0 if the conversion fails") fails for a
decimal value above `INT_MAX`, so `2147483648` did not clamp — it fell into the failure branch and
became `-1`, the "use the device's reported latency" default. The documented contract says the
opposite: `include/DeviceOptions.h:88`

```
//! The largest latency override, in frames (plugin.options' bound; a file's larger value reads as this).
static constexpr int MaxLatencyOverride = 1 << 20;
```

and the command path bounds the same option to exactly that range
(`src/core/ControlCommandsDeviceParams.cpp:449`, `integerProperty(-1, 1 << 20)`), so a file's value
above it must read as the top of the range, not as the default.

Reproduced before the fix, on the reported value (`logs/test-1-red.log`):

```
FAIL!  : RealtimeSnapshotTest::aLatencyOverridePastTheRangeIsClampedNotDropped() Compared values are not the same
   Actual   (load(QStringLiteral("2147483648"))): -1
   Expected (DeviceOptions::MaxLatencyOverride) : 1048576
   Loc: [../../tests/src/core/RealtimeSnapshotTest.cpp(218)]
```

## The fix (smallest change at the cause)

`src/core/DeviceOptions.cpp`: the attribute is now read by `latencyOverrideOf()`, which

- parses in a wider type (`QString::toLongLong`) and clamps to `[-1, MaxLatencyOverride]`, so a value
  between `MaxLatencyOverride` and `INT_MAX` and one above `INT_MAX` both read as the top of the range;
- treats a run of digits too long for even that type as above the top by its length (`+…` → the top,
  `-…` → `-1`), so the header's "a file's larger value reads as this" holds for any width;
- keeps every other input exactly as before: text that is not a whole number (including a fraction and
  an empty attribute) is `-1`, and an absent attribute is `-1`.

The option stays a `SharedOption<int>` (`include/DeviceOptions.h:103`), so the audio-thread read is
the same relaxed atomic load as before; the new parsing only runs where `load()` already ran, on the
control thread.

## Regression test

`tests/src/core/RealtimeSnapshotTest.cpp` →
`aLatencyOverridePastTheRangeIsClampedNotDropped()` — the file that already owns `DeviceOptions`'
save/load round trip. It feeds the attribute value directly into `DeviceOptions::load` (no files, no
threads, no timing) and asserts the whole matrix in one place.

| Path | Case | Asserted | Before the fix |
|---|---|---|---|
| normal | `0`, `512`, `-1`, `1048576` | kept as saved | passes |
| failure (the bug) | `1048577`, `2147483648` | `MaxLatencyOverride` | **`2147483648` → -1** |
| failure, past the wider type | 30-digit positive | `MaxLatencyOverride` | **-1** (not reached: the first failure stops QtTest) |
| exhaustion / bottom | `-2`, `-2147483648`, 30-digit negative | `-1` | passes |
| not a number | `512.5`, `no latency`, empty attribute, absent attribute | `-1` | passes |
| reconfiguration | same element re-loaded with `256` | `256` (replaces, not sticky); `isDefault()` false for the clamped value | passes |
| audio thread | nothing added to a render path; the option is read by `Effect::compensatedLatencyFrames` through the already-atomic `SharedOption<int>` | — | unchanged |
| platform | `QString::toLongLong`, `QString::trimmed`, `std::clamp` — Qt 5.15 and MSVC clean, no new headers, no Qt-6-only API | — | — |

## Evidence (commands exactly as run; cwd = worktree unless stated; EXIT as printed by `echo $?`)

`logs/` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-50.r1/logs`.

| Step | Command | EXIT |
|---|---|---|
| Build, test added (pre-fix product code) | `cmake --build build --target zene RealtimeSnapshotTest -j4 > logs/build-1-red.log 2>&1` | 0 |
| **RED** | `ctest -R '^RealtimeSnapshotTest$' --output-on-failure > logs/test-1-red.log 2>&1` (cwd `build/tests`) | **8** (`0% tests passed, 1 tests failed out of 1`; `Totals: 4 passed, 1 failed, 6 skipped`) |
| Build with the fix | `cmake --build build --target zene RealtimeSnapshotTest -j4 > logs/build-2-green.log 2>&1` | 0 |
| **GREEN** | `ctest -R '^RealtimeSnapshotTest$' --output-on-failure > logs/test-2-green.log 2>&1` (cwd `build/tests`) | **0** (`100% tests passed out of 1`) |
| GREEN, QtTest detail | `./RealtimeSnapshotTest aLatencyOverridePastTheRangeIsClampedNotDropped > logs/test-2b-green-qt.log 2>&1` (cwd `build/tests`) | 0 (`PASS`, `Totals: 3 passed, 0 failed`) |
| Build the rest of the family | `cmake --build build --target DeviceToolsTest DeviceToolsChainTest PartialLoadTest ProjectOpenIntegrityTest -j4 > logs/build-3-family.log 2>&1` | 0 |
| Family | `ctest -R '^(RealtimeSnapshotTest\|DeviceToolsTest\|DeviceToolsChainTest\|PartialLoadTest\|ProjectOpenIntegrityTest)$' --output-on-failure > logs/test-3-family-green.log 2>&1` (cwd `build/tests`) | 0 (`100% tests passed out of 5`) |
| Reverse proof: strip the fix | `git diff -- src/core/DeviceOptions.cpp > logs/fix.patch` then `git apply -R logs/fix.patch` | 0, 0 |
| Reverse proof: rebuild | `cmake --build build --target zene RealtimeSnapshotTest -j4 > logs/build-4-nofix.log 2>&1` | 0 |
| Reverse proof: **must fail** | `ctest -R '^RealtimeSnapshotTest$' --output-on-failure > logs/test-4-nofix-red.log 2>&1` (cwd `build/tests`) | **8** |
| Reverse proof: restore | `git apply logs/fix.patch` | 0 |
| Reverse proof: rebuild | `cmake --build build --target zene RealtimeSnapshotTest -j4 > logs/build-5-reapplied.log 2>&1` | 0 |
| Reverse proof: **must pass** | `ctest -R '^RealtimeSnapshotTest$' --output-on-failure > logs/test-5-reapplied-green.log 2>&1` (cwd `build/tests`) | **0** |
| Family, final state | `ctest -R '^(RealtimeSnapshotTest\|DeviceToolsTest\|DeviceToolsChainTest\|PartialLoadTest\|ProjectOpenIntegrityTest)$' --output-on-failure > logs/test-6-family-final.log 2>&1` (cwd `build/tests`) | 0 (`100% tests passed out of 5`) |

## Gates

`python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` could not print its table in
this lane: for a base commit with no cached listing it runs `git worktree add` / `git checkout
--detach` in its own cache tree, and the lane's git shim refuses both. Exact output
(`logs/gate-1-feature-check.log`):

```
bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2' is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12). ...
subprocess.CalledProcessError: Command '[...] checkout -q --detach 23cd3568...' returned non-zero exit status 97.
GATE_EXIT=1
```

It did get through the six script gates first: its own logs in `logs/feature-check/`
(`fork-sources.log`, `all-sources-reproduce.log`, `no-upstream-regression.log`, `check-namespace.log`,
`no-tautology.log`, `doc-figures.log`) each hold that gate's PASS output. The two ratchet rows are the
ones the wrapper cannot reach without the baseline cache.

Run one by one instead (same scripts the wrapper runs; cwd = worktree), each logged in `logs/`:

| Gate | Command | EXIT |
|---|---|---|
| fork-sources | `bash tests/fork-sources-gate.sh > logs/gate-2a-fork-sources.log 2>&1` | 0 (`PASS: every tracked source in scope is registered (2818 fork-NEW, 1214 inherited, 49 tooling)`) |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh > logs/gate-2b-all-sources.log 2>&1` | 0 (`REPRODUCES`) |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh > logs/gate-2c-no-upstream-regression.log 2>&1` | 0 (`PASS`) |
| check-namespace | `tests/scripted/check-namespace > logs/gate-2d-check-namespace.log 2>&1` | 0 (`0 errors`) |
| no-tautology | `bash tests/no-tautology-gate.sh > logs/gate-2e-no-tautology.log 2>&1` | 0 (`PASS`) |
| doc-figures | `python3 tests/doc-figures-gate.py > logs/gate-2f-doc-figures.log 2>&1` | 0 (`RESULT: PASS`) |
| complexity | `bash tests/complexity-gate.sh --check > logs/gate-2g-complexity.log 2>&1` | **2** — `complexity-gate: lizard is not installed — run: pip install lizard` (tool absent in this image, pre-existing, not caused by this change; see Self-check) |
| file-length | `bash tests/file-length-gate.sh --check > logs/gate-2h-file-length.log 2>&1` | 0 (`PASS (check mode: no regressions; baseline not written)`) |

No gate limit or baseline was touched, and no gate was re-anchored.

## Files committed

- `src/core/DeviceOptions.cpp` — the clamp (fork-NEW file, already in `tests/fork-sources.txt:2081`).
- `tests/src/core/RealtimeSnapshotTest.cpp` — the regression test (already in `tests/fork-sources.txt:2970`).
- `docs/qwen-fixes-2026-10/cluster-new-p17-50.md` — this report.

No new product file, so no `tests/fork-sources.txt` entry was needed; no inherited file changed, so no
`tests/upstream-modifications.txt` entry. No header changed (only the `.cpp`), so no declaration /
definition split; `zene` and the test binary that links it were rebuilt.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reverted
   (`git apply -R logs/fix.patch`, rebuild EXIT 0) → `ctest -R '^RealtimeSnapshotTest$'`
   **EXIT 8** (`logs/test-4-nofix-red.log`, the assertion quoted above). Restored (`git apply
   logs/fix.patch`, rebuild EXIT 0) → same command **EXIT 0** (`logs/test-5-reapplied-green.log`).
   The first RED run (test written, product code still original) was **EXIT 8** too
   (`logs/test-1-red.log`).
2. **The test is deterministic.** It has no threads, sleeps, files or clocks: it builds a `QDomElement`
   in memory, sets the attribute to a fixed string, calls `DeviceOptions::load()` and compares the
   resulting `int`. The only seam is the attribute value, injected directly; the class's existing
   `Engine::init` setup is unchanged and no other test state is touched.
3. **The fix is at the cause and complete.** `latency-override` is read in exactly one place — grep over
   the worktree finds the attribute name only at `src/core/DeviceOptions.cpp:44` (the key), `:139` (the
   read that now calls `latencyOverrideOf()`) and `:124` (the save); its only caller is `Effect::loadSettings`
   (`src/core/Effect.cpp:188`), which is how a project, a device-state document
   (`plugin.state_load` / `plugin.preset_load`) and a chain preset restore a device, so every path in
   goes through the clamp. The sibling path into the same option, the `plugin.options` command
   (`src/core/ControlCommandsDeviceParams.cpp:186`), is schema-bound to `[-1, 1 << 20]` at line 449
   before the handler runs, so it can never store a value outside the range the file path now clamps
   into — the two agree. The wider type the value flows into stays `int` inside
   `SharedOption<int>` (unchanged, atomic); `Effect::compensatedLatencyFrames()`
   (`include/Effect.h:309-315`) reads it as an `int` and falls back to `latencyFrames()`, and the clamp
   keeps the stored value inside the range that reader already handles.
4. **No collateral damage.** In-range values keep loading as before (`0`, `512`, `-1`, `1048576` are
   asserted), text that is not a whole number still reads as `-1`, an absent attribute still reads as
   the default, and only values *above* `INT_MAX` (and above the wider type) change, from "override
   dropped" to "clamped to the top of the range" — which is what the header documents and what a saved
   project can never contain (the save path writes a stored `int` inside `[0, MaxLatencyOverride]`,
   `src/core/DeviceOptions.cpp:124`). The command path cannot exceed the range (schema, above), so no
   legitimate caller is rejected. The device-options, effect and project-load tests still pass
   (`test-3-family` / `test-6-family-final`: 5/5, EXIT 0).
5. **ALREADY-FIXED / FALSE-POSITIVE reference:** not applicable — the verdict is FIXED, and the RED
   runs above are the proof that the old code dropped the override.

**The completion check's one FAIL, and why it is the wrapper, not this change:**
`submit_check.py` reports `FAIL  gates (feature_check.py)` because the wrapper aborts before printing any
row: with no cached baseline for base `23cd3568` it calls `git worktree add` / `git checkout --detach`
in its own cache tree, and the lane's git shim denies both (`bunny-guard: ... is not allowed in a Bunny
lane`, `returned non-zero exit status 97`, `logs/gate-1-feature-check.log`, `GATE_EXIT=1`). The same
eight scripts the wrapper runs, run one by one in this worktree after the change, are in the Gates
table above: seven exit 0, and the one that does not (complexity, exit 2) does so because `lizard` is
missing from the image, not because of an item in these files. I did not edit, re-anchor or bypass the
wrapper or the shim.

**Gate item I could not measure:** `tests/complexity-gate.sh --check` exits 2 in this image
(`lizard is not installed`), so the CCN of the new `latencyOverrideOf()` was checked by hand instead:
one `if`, one `for`, one `?:`, and three short exits — about 6, well under the target of 10 — and
`DeviceOptions::load()` loses a branch (its `?:` is gone), so its CCN falls rather than rises. No
`REGRESSION:` line was produced by either ratchet, and the file-length gate passes in check mode.

## Other findings

- `src/core/HardwareInsert.cpp:419-421` reads the hardware insert's own `latency` attribute with the
  same `toInt(&ok)` shape (`if (latencyOk) { loaded.latencyOverride = latency; }`). That option has no
  documented upper bound (`duration`-style frames, and the `hardwareinsert` command at
  `src/core/ControlCommandsHardwareInsert.cpp:81-91` only maps negatives to `-1`), so an absurd value
  there silently becomes "use the measured latency". Same class of defect, different option and
  different contract — not changed here.
- `python3 .../feature_check.py` cannot run in a lane with a cold base cache (the git shim denies
  `git worktree` / `git checkout --detach`); `tests/complexity-gate.sh` needs `lizard`, which is not
  installed in this image. Both are environment limits, reported rather than worked around.
