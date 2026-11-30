ALREADY-FIXED

# Cluster new-p10-260: loading more than 64 mixer snapshots no longer loses the extras silently

## Verdict and evidence

ALREADY-FIXED on this branch. The finding describes the loader stopping at
`MaxSnapshots` without reporting the entries it ignored. That was true of the
old loop bound, but the branch already carries the fix in commit
`08a5c2bde0` ("fix(core): report an over-limit mixer-snapshot load
(new-p10-260)"). The current loader walks every `<snapshot>` child, counts the
distinct entries it cannot keep, and reports them once:

- `src/core/MixerSnapshots.cpp:269-273` - the loop no longer stops at the cap;
  it counts each distinct over-limit snapshot in `dropped`.
- `src/core/MixerSnapshots.cpp:281-289` - when `dropped > 0` it emits
  `qWarning("MixerSnapshots: the project holds more than the %d snapshots this
  project can carry; %d of them were left out of this load and will not be
  saved again.", MaxSnapshots, dropped)`.

The cap itself is the intended contract, not the defect: `store()` refuses a
65th distinct snapshot (`src/core/MixerSnapshots.cpp:206`) and the command path
reports that refusal. The sibling project section for markers is the
established precedent: keep the first `MaxMarkers` and warn how many were left
out (`src/core/ProjectMarkers.cpp`, marker loader). The load path now matches
that contract and makes the loss non-silent instead of loading a partial
collection without a word.

## Regression test

`tests/src/core/ProjectStateTest.cpp:298`, `overLimitSnapshotLoadIsReported`.
It builds a `<mixer-snapshots>` element with `MaxSnapshots + 1` distinct
snapshots, installs a Qt message handler around `MixerSnapshots::load()`, and
asserts that the first 64 load, the 65th does not, and a warning naming
`MixerSnapshots` and `left out` is emitted. A `ClearSnapshotsOnExit` guard
(`tests/src/core/ProjectStateTest.cpp:91-95`) empties the singleton even when an
assertion returns early, so the test cannot pollute the following tests.

Deterministic: no clock, sleep, thread or race; the 65 entries are injected
into the `QDomElement` and the warning is captured synchronously through
`qInstallMessageHandler`.

## Test matrix

| Path | Coverage |
|---|---|
| Normal load (0-64) | existing `aSnapshotSurvivesTheProjectFile` and `duplicateSnapshotNamesKeepTheFirstDefinition` still pass |
| Failure / over-limit (65) | `overLimitSnapshotLoadIsReported`: first 64 kept, 65th dropped, warning emitted |
| Exhaustion | `store()` still refuses the 65th (`src/core/MixerSnapshots.cpp:206`); unchanged |
| Reconfiguration | duplicate names still collapse to the first definition; unchanged |
| Audio thread | `load()` runs on the project-load (UI) thread; no process/render code changed; no allocation, lock, wait or log added to an audio path |
| Platforms | plain Qt `qWarning` and `QDomElement`; no platform-specific API |

## Commands and exit codes (this session; logs in the run log folder)

| Command | EXIT | Log |
|---|---:|---|
| `cmake --build build --target zene ProjectStateTest -j4` (current tree) | 0 | `build-101-verify.log` |
| `cd build/tests && ctest -R '^ProjectStateTest$' --output-on-failure` | **0** | `test-101-verify.log` |
| `git apply -R logs/fix.patch` (revert the product fix only) | 0 | — |
| `cmake --build build --target zene ProjectStateTest -j4` (reverted) | 0 | `build-102-red-reverted.log` |
| `cd build/tests && ctest -R '^ProjectStateTest$' --output-on-failure` | **8** | `test-102-red-reverted.log` |
| `git apply logs/fix.patch` (restore) | 0 | — |
| `cmake --build build --target zene ProjectStateTest -j4` (restored) | 0 | `build-103-green-restored.log` |
| `cd build/tests && ctest -R '^ProjectStateTest$' --output-on-failure` | **0** | `test-103-green-restored.log` |
| `cmake --build build --target MixerConcurrencyTest ProjectSectionTest -j4` | 0 | `build-104-family.log` |
| `cd build/tests && ctest -R '^(ProjectStateTest\|MixerConcurrencyTest\|ProjectSectionTest)$' --output-on-failure` | **0** | `test-105-family.log` |
| `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | `gate-101-feature.log` |

`logs/fix.patch` is the product diff of `src/core/MixerSnapshots.cpp` since the
fix base (`git diff 34b5e30a24..HEAD -- src/core/MixerSnapshots.cpp`); it was
compared byte for byte with the existing `fix.patch` (`cmp` exit 0) before the
revert.

The RED run, verbatim from `test-102-red-reverted.log:14-15`:

```
FAIL!  : ProjectStateTest::overLimitSnapshotLoadIsReported() 'reported.contains(QStringLiteral("MixerSnapshots"))' returned FALSE. ()
   Loc: [../../tests/src/core/ProjectStateTest.cpp(320)]
```

The GREEN run reports `100% tests passed out of 1`, and the family run reports
`100% tests passed` for `ProjectStateTest`, `MixerConcurrencyTest` and
`ProjectSectionTest`.

## Self-check

1. **Regression test fails with the product change reverted and passes with
   it.** `test-102-red-reverted.log` EXIT 8 (product hunk reverted with
   `git apply -R`, `zene` and `ProjectStateTest` rebuilt, assertion at
   `ProjectStateTest.cpp:320` fails); `test-103-green-restored.log` EXIT 0
   (hunk re-applied, rebuilt). Both builds EXIT 0.
2. **Deterministic.** The test injects the 65 `QDomElement` snapshots itself and
   captures the warning synchronously with `qInstallMessageHandler`; no clock,
   sleep, thread or race is involved.
3. **Fix at the cause and complete.** The cause was the loop bound in `load()`;
   it now visits every child and reports the distinct entries it cannot keep.
   `load()` is dispatched by the `ProjectSection` load path with no error
   channel, hence the `qWarning` used by the marker loader precedent. The store
   side (`store()` at `src/core/MixerSnapshots.cpp:206` and its command caller)
   already refused the 65th entry and is unchanged, so load and store agree.
4. **No collateral damage.** Projects with 0-64 snapshots load exactly as
   before; duplicate names still collapse to the first definition; `store()`,
   `restore()`, recall and the command family are unchanged; no command was
   added, so the `ControlCommandsSnapshot` canary and undo are untouched. No
   other caller is rejected because the cap and `store()` behaviour did not
   change.
5. **ALREADY-FIXED evidence.** `src/core/MixerSnapshots.cpp:262-289` (current
   tree, commit `08a5c2bde0` on this branch) walks all children, counts
   `dropped` and emits the warning at lines 281-289; `store()` enforces the same
   cap at line 206. The test at `tests/src/core/ProjectStateTest.cpp:298`
   proves the behaviour (EXIT 8 reverted, EXIT 0 restored, this session).

## Other findings

None.
