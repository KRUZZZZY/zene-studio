ALREADY-FIXED

# Cluster 5182 - "Malformed phase text silently resets phase to zero"

## Verdict

The defect was real, and it is already fixed on this branch. Commit `0616bc86eb` ("fix(modulation): a malformed phase
attribute silently reset phase to zero", body: "Luna cluster 5182") is an ancestor of HEAD `23cd3568d9`, and its
regression test `ModulationLayerTest::aMalformedPhaseIsRefused` is present and passes. I did not take that on trust:
this session I reverted only the conversion-success check, rebuilt, and watched that test fail (`ctest` EXIT 8), then
restored it, rebuilt, and watched it pass (EXIT 0).

The historical line 103 was `source.phase = static_cast<float>(element.attribute("phase").toDouble());` inside
`readSource`, followed by `validSource`, which accepts phase 0 (`src/core/ModulationLayer.cpp:417` rejects only
`< 0` and `>= 1`). `QString::toDouble` returns 0 for `"bad"`, so the block loaded as a legal phase nobody authored.

## What the code reads now (file:line at HEAD)

- `src/core/ModulationLayer.cpp:116-124` - `floatAttribute()` calls `toDouble(&ok)` and returns false when the
  conversion failed (`:121`); an absent attribute still gets its fallback (`:118`).
- `:147-152` - `readSourcePhase()` reads `phase` through it. Its comment states the reason: "a phase that read as 0
  is a legal phase nobody authored".
- `:230-233` - `loadModulator()` refuses the whole modulator when `readSourcePhase()` returns false:
  `if (!readSourcePhase(node, &source) || !readSourceFlags(node, &source)) { return false; }`.
- `:163-175` - `readSource()` no longer reads `phase` at all.
- `:582-599` - `loadSettings()` returns false when nothing loaded and clears the layer, so the project block degrades
  to the EMPTY layer.
- Contract: `docs/MODULATION.md:162-168` - "A corrupt or empty block loads as an EMPTY layer ... as a malformed
  phase does". The behaviour the finding asked for is the documented behaviour.

Proof it is on this branch:

```
$ git log -1 --format='%H %s' 0616bc86eb
0616bc86eb23db3174b9071440fd263d71b1401f fix(modulation): a malformed phase attribute silently reset phase to zero
$ git merge-base --is-ancestor 0616bc86eb HEAD; echo EXIT=$?
EXIT=0
$ git rev-parse HEAD
23cd3568d9a36b46186ada831ed4f536e29749f2
```

The follow-up commits that hardened the same reader kept the call: `8ecf385421` (booleans), `b85f94a76e` and
`038fe08e23` (route addresses, file-length compression). `src/core/ModulationLayer.cpp:233` above is at HEAD.

The regression test is `tests/src/core/ModulationLayerTest.cpp:404-430`, `aMalformedPhaseIsRefused`, registered in
`tests/CMakeLists.txt:656`. It asserts `loadSettings(root) == false` and `modulatorCount() == 0` for
`phase="bad"` (`:419-420`), and that an absent phase still loads with its default of 0 (`:422-429`).

## The test catches the bug (RED / GREEN this session)

`revert-phase-check.patch` (in the log folder) is the product diff that puts the pre-fix behaviour back: it removes
only the `toDouble(&ok)` success test from `floatAttribute` (`:119-121`). Nothing else changes. RED and GREEN are a
real reverse/apply pair, run from the worktree root and `build/tests`:

| Step | Command | Log | EXIT |
| --- | --- | --- | --- |
| baseline build | `cmake --build build --target ModulationLayerTest -- -j4` | `build-1-baseline.log` | 0 |
| baseline run | `ctest -R '^ModulationLayerTest$' --output-on-failure` | `test-1-baseline.log` | 0 (1/1 passed) |
| RED: revert the check | `git apply .../logs/revert-phase-check.patch` | `test-6-red-replay.log` | 0 |
| RED: rebuild | `cmake --build build --target ModulationLayerTest -- -j4` | `build-5-red-replay.log` | 0 |
| RED: run | `ctest -R '^ModulationLayerTest$' --output-on-failure` | `test-6-red-replay.log` | 8 |
| restore | `git apply -R .../logs/revert-phase-check.patch` (`git status --porcelain` empty) | - | 0 |
| GREEN: rebuild | `cmake --build build --target zene ModulationLayerTest -- -j4` | `build-6-green-replay.log` | 0 |
| GREEN: run | `ctest -R '^ModulationLayerTest$' --output-on-failure` | `test-7-green-replay.log` | 0 |

The RED run names the test and the reason (`test-6-red-replay.log`):

```
FAIL!  : ModulationLayerTest::aMalformedPhaseIsRefused() Compared values are not the same
   Actual   (layer.loadSettings(root)): 1
   Expected (false)                   : 0
   Loc: [../../tests/src/core/ModulationLayerTest.cpp(419)]
```

An independent first RED (same patch content, produced by editing the file and capturing `git diff`) is in
`build-2-red.log` / `test-2-red.log` with the same EXIT 8 and the same failure line.

## Test matrix (before editing, as step 3 asks)

| Path | What covers it | Result |
| --- | --- | --- |
| Normal path: absent `phase` keeps its default | `aMalformedPhaseIsRefused` second half, `:422-429` | passes green, still passes with the check reverted |
| Normal path: a written phase round-trips | `theLayerPersistsAndReloads`, `ModulationLayerProjectRoundTripTest` | pass |
| Failure path: `phase="bad"` refuses the block | `aMalformedPhaseIsRefused`, `:413-420` | RED 8 without the check, GREEN 0 with it |
| Whole-block refusal path: nothing loads, layer empty | `aCorruptBlockLoadsAsAnEmptyLayer`, `loadSettings` `:594-598` | passes |
| Exhaustion / limits | no limit, allocation or counter is involved; `MaxModulators` untouched | n/a |
| Reconfiguration: reload after a refused block | `loadSettings` starts with `clear()` (`:584`); round-trip test | passes |
| Audio-thread constraints | the reader is control-thread only; `theAudioPathAllocatesNothing` in the same binary | passes |
| Supported platforms | no platform API, no Qt-6-only call in the affected code; the test is an existing target | built and ran with GCC 16.2.1 / Qt 6.12 here |

Family run, from `build/tests` (`Modulat` matches all modulation tests):

- first attempt (`test-4-family.log`, EXIT 8): five passed, three "Not Run" because their binaries were not built
  in this lane's tree - `ModulationRateTest`, `ModulatorToolsTest`, `ModulatorPanelTest`.
- built them (`build-4-family-targets.log`, EXIT 0), reran (`test-5-family-8.log`): **8/8 passed, EXIT 0**.

## Gates

```
$ python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
bunny-guard: 'git -C .../qwen/gate-baselines/tree checkout -q --detach 23cd3568d9...' is not allowed in a Bunny lane
...
subprocess.CalledProcessError: Command '[...]' returned non-zero exit status 97.        EXIT=1
```

`feature_check.py` cannot finish in this lane: before it prints its table it computes a base listing by running
`git -C <cache>/tree checkout -q --detach 23cd3568d9...`, which this session's git guard refuses (exit 97), and the
cache directory itself is read-only here (`touch .../gate-baselines/.probe-5182` ->
"Read-only file system"). I did not bypass the guard, did not edit the gate and did not invent a cache entry.
Instead I ran the eight gates it wraps, one by one, in this worktree:

| Gate | Command | Log | EXIT |
| --- | --- | --- | --- |
| fork-sources | `bash tests/fork-sources-gate.sh` | `gate-1-fork-sources.log` | 0 |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | `gate-2-all-sources.log` | 0 |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | `gate-3-no-upstream.log` | 0 |
| check-namespace | `tests/scripted/check-namespace` | `gate-4-namespace.log` | 0 |
| no-tautology | `bash tests/no-tautology-gate.sh` | `gate-5-no-tautology.log` | 0 |
| doc-figures | `python3 tests/doc-figures-gate.py` | `gate-6-doc-figures.log` | 0 |
| complexity (ratchet) | `bash tests/complexity-gate.sh --check` | `gate-7-complexity.log` | 2 (red on the train on purpose) |
| file-length (ratchet) | `bash tests/file-length-gate.sh --check` | `gate-8-file-length.log` | 0 |

The ratchet rows are judged against items in files the branch changed. This commit changes one Markdown file and no
source file, so neither ratchet has an item of mine to compare; the complexity exit 2 is the train's existing red
list. The same environmental block is recorded in `docs/qwen-fixes-2026-10/cluster-new-p21-30.md`.

I also checked whether a baseline could be taken from the cache tree that is already detached at the base commit,
`git -C .../gate-baselines/tree rev-parse HEAD` -> `23cd3568d9` (the base). It cannot: the tree is dirty with 250
entries, 169 of them under `src/`, `include/`, `plugins/` or `tests/` (`git -C .../tree status --porcelain | wc -l`,
and the same command filtered to those paths). A listing computed from it would not be the base listing, and the
cache directory is read-only, so I did not fabricate one.

The pre-submit check (`submit-1.log`, `submit-2.log`) shows the effect and nothing else:

```
PRE-SUBMIT CHECK for 5182
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-5182.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  FAIL  gates (feature_check.py)
RESULT: FAIL - 1 item(s) to fix before submitting            EXIT=1
```

That single FAIL is the wrapper's blocked baseline step above, not a red product gate.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Yes, and I ran
  both halves this session: `git apply revert-phase-check.patch` (EXIT 0), rebuild (EXIT 0),
  `ctest -R '^ModulationLayerTest$'` -> **EXIT 8** with `aMalformedPhaseIsRefused` failing at
  `tests/src/core/ModulationLayerTest.cpp:419`; `git apply -R` (EXIT 0, clean tree), rebuild (EXIT 0), ctest ->
  **EXIT 0**. Logs `build-5-red-replay.log`, `test-6-red-replay.log`, `build-6-green-replay.log`,
  `test-7-green-replay.log`.
- **The test is deterministic.** It builds a `QDomDocument` in memory, calls `loadSettings`, and compares values.
  No sleeps, no wall-clock time, no threads, no files, no audio device.
- **The fix is at the cause and complete: every caller and sibling checked.** The phase is read only by
  `readSourcePhase` (`:149`), whose only caller is `loadModulator` (`:233`); its only caller is `loadSettings`
  (`:593`), the project-open path. The command surface (`modulator.add`, `modulator.set_source`) goes through
  `layer.validSource` with numeric arguments (`src/core/ControlCommandsModulator.cpp:231,363`), not through this
  reader. Siblings in the same reader: `unipolar`/`active`/`pervoice` use `boolAttribute` (`:156-160`) and refuse a
  malformed value; a route's `channel`/`chain`/`effect`/`track` use `intAttribute` (`b85f94a76e`); `rate` (`:168`)
  is still read unchecked, but `validSource` refuses rate 0 (`:406-416`), so a malformed rate cannot load silently -
  unlike phase, where 0 is legal. `trigger` (`:173`) is still unchecked; it is out of this cluster and already
  listed in `docs/qwen-fixes-2026-10/cluster-5184.md`.
- **No collateral damage.** No product, header, format or limit changed by this commit - only this report. The
  writer emits the phase as a number (`saveSource`, `:62`), so every project the engine wrote still loads; the
  absent-phase half of the test pins the default, and the round-trip tests (`theLayerPersistsAndReloads`,
  `ModulationLayerProjectRoundTripTest`) pass. No check was added, so no other caller can be rejected by it.
- **ALREADY-FIXED: the code (file:line) and the contract that show it.** `src/core/ModulationLayer.cpp:149-152`
  (checked reader), `:233` (refusal), `:417` (phase 0 is legal, which is why the check was needed),
  `docs/MODULATION.md:162-168` (corrupt block loads as EMPTY, "as a malformed phase does"), test
  `tests/src/core/ModulationLayerTest.cpp:404-430`, and commit `0616bc86eb` ancestor-of-HEAD (exit 0).
- **Sibling commands in the command files you changed.** No command, registry or reversibility file is changed by
  this commit; `git show --stat` for it lists this report only. `modulator.*` is untouched, so the
  `ControlCommandsSnapshot` canary is unchanged.
- **Realtime, undo, commands.** Nothing added on the audio thread (the reader runs while a project opens); no undo
  step and no control command is added or changed.
- **Gates.** All six simple gates exit 0 in this worktree; the file-length ratchet exits 0; the complexity ratchet
  exits 2 because it is red on the train on purpose and lists no item in a file this branch changed (this branch
  changes one Markdown file). `submit_check.py`'s single `gates (feature_check.py)` row is FAIL for the blocked
  baseline step quoted above - the wrapper cannot check out its base commit (guard exit 97) and cannot write the
  missing cache entry (read-only file system). No product gate is red.

## Other findings

- `readSource` still reads `rate` with an unchecked `toDouble()` (`src/core/ModulationLayer.cpp:168`). It is not the
  same defect because `validSource` refuses a rate of 0 (`:406-416`); a malformed rate is rejected, not repaired.
- `trigger` (`:173`) still uses unchecked `toInt()`; cluster 5184 already lists it. Not fixed here.
- `feature_check.py` is unusable as installed in this lane for any base commit with no cached listing: it needs
  `git checkout --detach` (guard exit 97) and a writable `gate-baselines` (read-only here). Harness-side issue.
