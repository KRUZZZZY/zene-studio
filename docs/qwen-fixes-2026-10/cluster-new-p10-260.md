FIXED

# Cluster new-p10-260: loading more than 64 mixer snapshots dropped the extras without a word

## Verdict and evidence

REAL. The loader stopped iterating at `MaxSnapshots` and never told anyone, so a
project with 65 snapshots came back with 64 and the next save wrote only those
(`src/core/MixerSnapshots.cpp:262-263` before the fix):

```cpp
for (QDomElement child = element.firstChildElement(QStringLiteral("snapshot"));
    !child.isNull() && static_cast<int>(m_snapshots.size()) < MaxSnapshots; child = ...)
```

The store path already refuses a 65th snapshot with a `refused` result
(`src/core/ControlCommandsMixerSnapshots.cpp:138-142`), so the cap itself is the
intended contract; the defect is that the load path discarded later entries
silently instead of reporting the over-limit collection. The sibling project
section for markers is the established precedent: it keeps the first
`MaxMarkers` and emits a `qWarning` naming how many were left out and that they
will not be saved again (`src/core/ProjectMarkers.cpp:185-218`).

## Fix

`src/core/MixerSnapshots.cpp:259-290` now walks every `<snapshot>` child. It
still keeps the first 64 distinct names (duplicate names continue to collapse
to the first definition) but counts every distinct snapshot it cannot keep and
reports them once with the same wording as the marker loader:

```cpp
if (dropped > 0)
{
    qWarning("MixerSnapshots: the project holds more than the %d snapshots this "
        "project can carry; %d of them were left out of this load and will not "
        "be saved again.", MaxSnapshots, dropped);
}
```

This is the smallest change at the cause: normal projects (0-64 snapshots) load
exactly as before, duplicate-name handling is unchanged, `store()` still
enforces the cap, and the only behaviour change is the warning that makes the
loss non-silent. No command, undo path or audio-path code was touched.

## Regression test

`tests/src/core/ProjectStateTest.cpp:296-322`, `overLimitSnapshotLoadIsReported`.
It builds a `<mixer-snapshots>` element with 65 distinct snapshots, installs a
Qt message handler around `MixerSnapshots::load()`, and asserts that the first
64 load, the 65th does not, and a warning naming `MixerSnapshots` and the
`left out` count is emitted. A `ClearSnapshotsOnExit` guard (line 94) empties the
singleton even when an assertion returns early, so the test cannot pollute the
following tests. The handler is installed and restored with no assertion in
between.

Deterministic: no timing, sleeps or races; the warning is captured
synchronously through `qInstallMessageHandler`.

## Test matrix

| Path | Coverage |
|---|---|
| Normal load (0-64) | existing `aSnapshotSurvivesTheProjectFile` and `duplicateSnapshotNamesKeepTheFirstDefinition` still pass |
| Failure / over-limit (65) | new `overLimitSnapshotLoadIsReported`: first 64 kept, 65th dropped, warning emitted |
| Exhaustion | `store()` still refuses the 65th (`ProjectStateTest::aSnapshotRecallsTheMix` family); unchanged |
| Reconfiguration | duplicate names still collapse to the first definition; unchanged |
| Audio thread | `load()` runs on the project-load (UI) thread; no process/render code changed; no allocation, lock, wait or log added to an audio path |
| Platforms | plain Qt `qWarning` and `QDomElement`; no platform-specific API |

## Commands and exit codes (all logs in the run log folder)

| Command | EXIT | Log |
|---|---:|---|
| `cmake --build build --target zene ProjectStateTest -j4` (test added, product not fixed) | 0 | `build-1.log` |
| `ctest -R '^ProjectStateTest$' --output-on-failure` | 8 | `test-1-red.log` (first run also exposed test pollution, fixed in the test) |
| `cmake --build build --target ProjectStateTest -j4` | 0 | `build-2-red.log` |
| `cd build/tests && ctest -R '^ProjectStateTest$' --output-on-failure` | **8** | `test-2-red.log` |
| `cmake --build build --target zene ProjectStateTest -j4` (fix applied) | 0 | `build-3-green.log` |
| `cd build/tests && ctest -R '^ProjectStateTest$' --output-on-failure` | **0** | `test-3-green.log` |
| `git diff -- src/core/MixerSnapshots.cpp > logs/fix.patch` | 0 | `fix.patch` |
| `git apply -R logs/fix.patch` | 0 | — |
| `cmake --build build --target zene ProjectStateTest -j4` | 0 | `build-4-red-reverted.log` |
| `cd build/tests && ctest -R '^ProjectStateTest$' --output-on-failure` | **8** | `test-4-red-reverted.log` |
| `git apply logs/fix.patch` | 0 | — |
| `cmake --build build --target zene ProjectStateTest -j4` | 0 | `build-5-green-restored.log` |
| `cd build/tests && ctest -R '^ProjectStateTest$' --output-on-failure` | **0** | `test-5-green-restored.log` |
| `cmake --build build --target MixerConcurrencyTest ProjectSectionTest -j4` | 0 | `build-6-family.log` |
| `cd build/tests && ctest -R '^(ProjectStateTest\|MixerConcurrencyTest\|ProjectSectionTest)$' --output-on-failure` | **0** | `test-7-family.log` |
| `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | `gate-1-feature.log` |

The RED line, verbatim from `test-2-red.log` and `test-4-red-reverted.log`:

```
FAIL!  : ProjectStateTest::overLimitSnapshotLoadIsReported() 'reported.contains(QStringLiteral("MixerSnapshots"))' returned FALSE. ()
```

The GREEN runs report `100% tests passed, 0 tests failed out of 1` and the
family run reports `100% tests passed, 0 tests failed out of 3`.

## Self-check

1. **Regression test fails without the product change and passes with it.**
   `test-4-red-reverted.log` EXIT 8 (fix reverted with `git apply -R`, rebuilt),
   `test-5-green-restored.log` EXIT 0 (fix re-applied, rebuilt). The failing
   assertion is the warning check quoted above.
2. **Deterministic.** The test injects a 65-entry `QDomElement` and captures the
   warning synchronously with `qInstallMessageHandler`; no clock, sleep, thread
   or race is involved.
3. **Cause and completeness.** The cause was the loop bound in `load()`; it now
   walks all children and reports distinct entries it cannot keep. Every caller
   of `load()` is the `ProjectSection` dispatch in `SongSections.cpp:191-197`
   (no error channel, hence the `qWarning` precedent); the only sibling with
   the same cap is `ProjectMarkers::load()` and the wording/behaviour matches
   it. `store()` and `restore()` are unchanged, and the command family
   (`ControlCommandsMixerSnapshots.cpp`) still reports the cap on store.
4. **No collateral damage.** Projects with 0-64 snapshots load byte-for-byte as
   before; duplicates still collapse to the first definition; the store cap is
   unchanged; no other caller is rejected. No command was added, so the
   `ControlCommandsSnapshot` canary is untouched, and undo is unchanged.
5. **Verdict evidence.** REAL is shown by `src/core/MixerSnapshots.cpp:262-263`
   (old loop bound, no warning) against the store contract at
   `src/core/ControlCommandsMixerSnapshots.cpp:138-142` and the marker
   precedent at `src/core/ProjectMarkers.cpp:185-218`.

## Other findings

None.
