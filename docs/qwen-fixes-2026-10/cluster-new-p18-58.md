FIXED

# Cluster new-p18-58: an invalid `<edittrack>` id became track id 0

## Verdict: REAL, fixed at the cause

The VCA-group edit-set loader converted a project-supplied `track` attribute
with `QString::toInt()` and never looked at the conversion's success flag.
`toInt()` answers 0 for a missing, empty, non-numeric or overflowing value, and
0 is a **real** stable track id, so a damaged `<edittrack>` silently put the
project's first track into the group's edit set.

The code before the fix (base commit `3f0657056`, `src/core/Mixer.cpp:3168-3172`):

```cpp
if( memberDom.nodeName() == QString( "edittrack" ) )
{
    group->addEditTrack( memberDom.attribute( "track" ).toInt() );
    continue;
}
```

Three facts make that a defect rather than a default:

| fact | evidence |
|---|---|
| `toInt()` reports failure only through its `ok` argument, which was not passed, and returns 0 on failure | Qt 6 docs, `QString::toLongLong`/`toInt`: "Returns 0 if the conversion fails. If ok is not nullptr, failure is reported by setting *ok to false" (`https://doc.qt.io/qt-6/qstring.html#toInt`) |
| 0 is a live track id, not a sentinel: the project's id counter starts at 0 | `src/core/ProjectIds.cpp:206` `ProjectIds::allocate()` returns `s_next`; `src/core/ProjectIds.cpp:218-220` `ProjectIds::reset()` sets `s_next = 0` |
| the edit-set insert accepts 0: it refuses only negative ids and duplicates | `src/core/VcaGroup.cpp:188-201` `if (trackId < 0 || hasEditTrack(trackId)) { return false; }` |

Reproduced in this session before any product change
(`logs/test-1-red-ctest-vcagrouptest.log`, EXIT=8):

```
VCA_EVIDENCE edittrack_load children=5 loaded_edit_set=0,4821,
FAIL!  : VcaGroupTest::malformedEditTrackIdDoesNotBecomeTrackZero() '!loaded->hasEditTrack(0)' returned FALSE. (a malformed <edittrack> attribute became track id 0, a live track)
   Loc: [../../tests/src/core/VcaGroupTest.cpp(1273)]
Totals: 21 passed, 1 failed, 0 skipped, 0 blacklisted, 673ms
```

The element the application itself wrote (`track="4821"`) is still in the set;
the five malformed children all collapsed to `0`.

## The fix

`src/core/Mixer.cpp:151-169` adds a checked conversion next to the existing
`parseProjectChannelIndex`:

```cpp
bool parseProjectTrackId(const QString& text, int& trackId)
{
	trackId = -1;
	bool ok = false;
	const qlonglong value = text.toLongLong(&ok);
	if (!ok || value < 0 || value > std::numeric_limits<int>::max())
	{
		return false;
	}
	trackId = static_cast<int>(value);
	return true;
}
```

and `src/core/Mixer.cpp:3187-3201` uses it, dropping an element that names no
track id:

```cpp
if( memberDom.nodeName() == QString( "edittrack" ) )
{
    int editTrack = -1;
    if( parseProjectTrackId( memberDom.attribute( "track" ), editTrack ) )
    {
        group->addEditTrack( editTrack );
    }
    continue;
}
```

The read is WIDE for the same reason the channel indices are: a number that
does not fit an `int` must not become 0 either (`track="4294967296"`). A
negative value names no track (`ProjectIds` never hands one out) and is refused
by the same check; `VcaGroup::addEditTrack`'s own `trackId < 0` guard stays as
the second line of defence for the command paths.

## The regression test

`tests/src/core/VcaGroupTest.cpp` (the existing test file for the area):

* `tests/src/core/VcaGroupTest.cpp:1242` `malformedEditTrackIdDoesNotBecomeTrackZero`
  — saves a live group holding `track="4821"`, appends the five malformed
  `<edittrack>` shapes, reloads, and requires the edit set to be exactly
  `{4821}` (the `hasEditTrack(0)` assertion is the one that fails without the
  fix).
* `tests/src/core/VcaGroupTest.cpp:1281` `editTrackZeroStillLoadsWhenTheFileNamesIt`
  — the collateral guard: `track="0"` written by the application must still
  load. It passes before and after the fix, which is the point: the guard is on
  the conversion, not on the value.
* helpers `appendEditTrack` (`:381`) and the injected shapes
  `kMalformedEditTracks` (`:396`).

### Test matrix

| path | case | evidence |
|---|---|---|
| normal | a saved `<edittrack track="4821"/>` survives the load | `loaded_edit_set=4821,` in `test-3-green-direct-vcagrouptest.log` |
| normal | `track="0"` (a real id) still loads | `test-3` `explicit_track_zero=loaded`, `22 passed` |
| failure | `<edittrack/>`, `track=""`, `track="bad"`, `track="-5"`, `track="4294967296"` are all dropped | `test-1` (RED) vs `test-3` (GREEN) evidence lines |
| exhaustion | not applicable: the loader allocates nothing per element and the edit set has no capacity limit; `VcaGroup::addEditTrack` only refuses negatives and duplicates | `src/core/VcaGroup.cpp:188-201` |
| reconfiguration | the test builds a live group, saves the mixer, mutates the document and reloads it — `Mixer::loadSettings` starts with `clear()`, so this is the reload path | `tests/src/core/VcaGroupTest.cpp:1242-1278` |
| audio thread | the loader is control-thread code; no allocation, lock, wait or log was added, and no audio-path function changed. `VcaGroupTest::theVcaMultiplyOnTheAudioPathAllocatesNothing` still passes in the family run | `test-6-family-ctest.log` (all 22 VcaGroupTest cases passed) |
| undo / commands | untouched: no control command added, no undo path changed | `git diff --stat` lists 3 files: Mixer.cpp, VcaGroupTest.cpp, upstream-modifications.txt |
| platform | `QString::toLongLong`, `std::numeric_limits`, `QDomElement` — all Qt 5 and Qt 6 APIs, no Qt-6-only call | `src/core/Mixer.cpp:158-169` |

Determinism: the test injects the attribute values itself into a `QDomDocument`
and drives `Mixer::loadSettings` synchronously; no timers, sleeps, threads or
wall-clock reads. `initTestCase` stops the dummy audio device, as the rest of
this suite already does.

## Siblings and callers checked (rule 3)

Only two places turn an `<edittrack>` element into an edit-set entry, and only
one of them parses text:

| site | state |
|---|---|
| `src/core/Mixer.cpp:3187` (this loader) | fixed: checked wide conversion |
| `src/core/Mixer.cpp:2869-2873` (the writer) | writes `editDom.setAttribute("track", editTrack)` from an `int` member, so a saved file can only carry a plain non-negative id |
| `src/core/ControlCommandsVcaEditSet.cpp:117-150` (`vca.track_add`) | takes a live track through `control::resolveTrack` (`:125`) and inserts `track->id()`; no text conversion, schema-validated arguments (`ControlRegistry.cpp:251`) |
| `src/core/ControlCommandsVca.cpp:108-124` (`restoreGroup`, journal restore) | replays ids recorded from `group->editTracks()`; no text conversion |
| `src/core/VcaGroup.cpp:188-201` (`addEditTrack`) | keeps its `trackId < 0` / duplicate refusal; the loader now never reaches it with an unparsed value |
| `src/core/Mixer.cpp:3206-3233` (the `<member channel>` sibling) | already guarded by `parseProjectChannelIndex` (cluster new-p10-248-port-port); deliberately not touched |

## Commands and exit codes (this session, logs in `logs/`)

Builds and tests were run from the worktree and `build/tests`:

| # | command | EXIT | log |
|---|---|---|---|
| 1 | `cmake --build build --target VcaGroupTest -j4` (test added, product unchanged) | 0 | `build-1-red-vcagrouptest.log` |
| 2 | `ctest -R '^VcaGroupTest$' --output-on-failure` | **8** (RED) | `test-1-red-ctest-vcagrouptest.log` |
| 3 | `cmake --build build --target zene VcaGroupTest -j4` (with the fix) | 0 | `build-2-green-zene-vcagrouptest.log` |
| 4 | `ctest -R '^VcaGroupTest$' --output-on-failure` | **0** (GREEN) | `test-2-green-ctest-vcagrouptest.log` |
| 5 | `./VcaGroupTest` (direct, for the evidence lines) | 0 | `test-3-green-direct-vcagrouptest.log` |
| 6 | `git diff -- src/core/Mixer.cpp > logs/fix.patch` | 0 | `fix.patch` |
| 7 | `git apply -R logs/fix.patch` | 0 | — |
| 8 | `cmake --build build --target VcaGroupTest -j4` | 0 | `build-3-4b-reverted.log` |
| 9 | `./VcaGroupTest` (fix reverted) | **1** (must fail) | `test-4-4b-reverted-must-fail.log` |
| 10 | `git apply logs/fix.patch` | 0 | — |
| 11 | `cmake --build build --target zene VcaGroupTest -j4` | 0 | `build-4-4b-reapplied.log` |
| 12 | `./VcaGroupTest` (fix reapplied) | **0** (must pass) | `test-5-4b-reapplied-must-pass.log` |
| 13 | `cmake --build build --target VcaRefreshAtomicityTest ControlVcaCommandsTest ControlVcaEditGroupsTest ControlVcaNestTest ControlVcaLockedEditsTest MixerRoutingBackwardCompatTest StableTrackIdsTest VcaGroupTest -j4` | 0 | `build-5-family-targets.log` |
| 14 | `ctest -R '^(VcaGroupTest\|VcaRefreshAtomicityTest\|ControlVcaCommandsTest\|ControlVcaEditGroupsTest\|ControlVcaNestTest\|ControlVcaLockedEditsTest\|MixerRoutingBackwardCompatTest\|StableTrackIdsTest)$' --output-on-failure` | **0** (8/8 passed) | `test-6-family-ctest.log` |
| 15 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | `gates-1-feature-check.log` |
| 16 | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p18-58` | **0** (`RESULT: PASS - submit`, all five checks PASS) | `check-2-submit.log` |

Command 16 ran on commit `e3e2b35cc8`, whose product code and tests are
byte-identical to this commit's (`src/core/Mixer.cpp` sha256
`c482d7f6…8fd5110`, `tests/src/core/VcaGroupTest.cpp` sha256
`c0739efa…ebca3e`); the commit that carries this line changes documentation
only, and the check was re-run on it (`check-3-submit.log`).

Step 4b, condensed from the table: with the product patch reversed the test
failed (`test-4-4b-reverted-must-fail.log`, EXIT=1,
`loaded_edit_set=0,4821,`), and with it reapplied the test passed
(`test-5-4b-reapplied-must-pass.log`, EXIT=0, `loaded_edit_set=4821,`,
`22 passed, 0 failed`).

Note on round 1: the previous session's edits were never committed and the
worktree was reset to `3f0657056` at the start of this one (verified: `git
status --short` empty and `parseProjectTrackId` absent from `Mixer.cpp`). Every
number above was measured again in this session; the round-1 log folder is not
relied upon.

## Gates

`feature_check.py` output (`gates-1-feature-check.log`), unpiped exit code 0:

```
feature-check kads-new-p18-58 (base 3f0657056, 3 changed files; logs in .../build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

## Registration

`src/core/Mixer.cpp` is inherited code, so the change is declared in
`tests/upstream-modifications.txt:6245` (with a reason, file still ends with a
newline). No new product file was added, so `tests/fork-sources.txt` is
unchanged; the test lives in the existing `VcaGroupTest` target.

## Self-check

* **The regression test FAILS with your product change reverted and PASSES with
  it (exit codes).** Reverted: `git apply -R logs/fix.patch` (EXIT=0), rebuild
  (EXIT=0), `./VcaGroupTest` → EXIT=1 with
  `FAIL!  : VcaGroupTest::malformedEditTrackIdDoesNotBecomeTrackZero()
  '!loaded->hasEditTrack(0)' returned FALSE` (`test-4-4b-reverted-must-fail.log`).
  Reapplied: `git apply logs/fix.patch` (EXIT=0), rebuild (EXIT=0),
  `./VcaGroupTest` → EXIT=0, `22 passed, 0 failed, 0 skipped`
  (`test-5-4b-reapplied-must-pass.log`). The same pair at ctest level is
  `test-1-red-ctest-vcagrouptest.log` (EXIT=8) and
  `test-2-green-ctest-vcagrouptest.log` (EXIT=0).
* **The test is deterministic.** It injects the attribute values itself
  (`kMalformedEditTracks`, `tests/src/core/VcaGroupTest.cpp:396`), builds the
  document with `QDomDocument`, and calls `Mixer::loadSettings` synchronously.
  No sleep, timer, thread or wall-clock read; the only shared state is the
  process-wide `Mixer` the whole suite already uses, and `loadSettings` starts
  with `clear()`.
* **The fix is at the cause and complete.** The only text-to-track-id
  conversion in the loader is the one replaced (`src/core/Mixer.cpp:3187-3201`);
  the writer emits plain ints; the command path resolves a live `Track`
  (`src/core/ControlCommandsVcaEditSet.cpp:117-150`); the journal restore
  replays recorded ids (`src/core/ControlCommandsVca.cpp:108-124`);
  `VcaGroup::addEditTrack` keeps its negative/duplicate refusal.
* **No collateral damage.** A saved project can only carry an `int` id written
  by `src/core/Mixer.cpp:2869-2873`, and every non-negative `int` parses, so no
  saved membership is dropped; `track="0"` is covered by
  `editTrackZeroStillLoadsWhenTheFileNamesIt`. Old projects without
  `<vcagroup>` never reach this code
  (`VcaGroupTest::legacyProjectLoadsAndRendersUnchanged` still passes in
  `test-6-family-ctest.log`). Nothing on the audio path changed, no control
  command or undo step was added, and the ControlCommandsSnapshot canary is
  untouched.
* **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is
  FIXED, and the pre-fix code is quoted above from `git show
  3f0657056:src/core/Mixer.cpp:3168-3172` (saved as
  `logs/base-Mixer.cpp.txt`).

## Other findings (not fixed here)

1. `src/core/Mixer.cpp:3174-3179` reads the group-level `locked`, `parent` and
   `suspended` attributes with unchecked `toInt()`/string defaults. A malformed
   `parent` becomes `VcaGroup::NoParent`'s neighbour rather than a group id, and
   a malformed `suspended` reads as false. Same pattern as this finding, but not
   a track id and not this cluster's report.
2. Many `Mixer*` ctest targets (`MixerAbRegressionTest`, `MixerConcurrencyTest`,
   `PdcMixerTest`, `MixerStripTest`, ...) are not built in this worktree, so a
   `ctest -R 'Mixer'` run reports them as "Not Run". The family run above is
   therefore limited to the eight VCA / mixer-loader targets that are built.
