FIXED — cluster new-p9-488: a track checkpoint keeps its old colour and height when the element names neither

**Verdict: FIXED** — `Track::loadTrack()` applied `color` only when the attribute was present and `trackheight` only when the value was at least `MINIMAL_TRACK_HEIGHT`, so re-loading the checkpoint of a track that had neither kept the colour and height the live object already carried. Both fields are now reset on absence from the same `TRACK_RESTORE_SCHEMA` table the sibling fields (`folder`, `visible`, `autolanes`, `mixlink`) already use. The regression test fails on the original code (`EXIT=8`) and passes with the fix (`EXIT=0`); the reverse-and-replay proof is below.

## Evidence

- **The contract (pre-existing).** `src/core/Track.cpp:73-88` states the rule for this very element: "Reset-on-absence is derived from this table - absent => the default the entry names ... a journal checkpoint restores by RE-LOADING the element, so state that survived its own absence could never be taken back off", and the four attribute-valued siblings apply it through `element.attribute(name, trackRestoreDefault(name))` at `src/core/Track.cpp:1030-1049` (at `HEAD`).
- **The defect.** At `HEAD`, `src/core/Track.cpp:877-880` was

  ```cpp
  if (element.hasAttribute("color"))
  {
      setColor(QColor{element.attribute("color")});
  }
  ```

  and `src/core/Track.cpp:1009-1013` was

  ```cpp
  int storedHeight = element.attribute( "trackheight" ).toInt();
  if( storedHeight >= MINIMAL_TRACK_HEIGHT )
  {
      m_height = storedHeight;
  }
  ```

  Neither field had an "absent" branch, so `restoreState()` → `SerializingObject::restoreState` → `Track::loadSettings` → `Track::loadTrack(element, false)` (`src/core/Track.cpp:838`, `include/Track.h:154`) left the object's previous colour (`include/Track.h:626`) and height (`include/Track.h:539`) in place. The save side writes both only when they are not default (`src/core/Track.cpp:698-706`), which is exactly why a checkpoint of a track saved before the first colour/resize names neither attribute.
- **The fix (two load sites, one table).** `TRACK_RESTORE_SCHEMA` gains the two rows at `src/core/Track.cpp:100-103`:

  ```cpp
  { "trackheight", "-1" }, // absent => never resized: the constructor's own value, which getHeight() reports as DEFAULT_TRACK_HEIGHT
  { "color", "" }, // absent => no colour of its own
  ```

  The colour site is now `src/core/Track.cpp:881-900`: one read through `element.attribute("color", trackRestoreDefault("color"))`, apply when non-empty, otherwise clear (`setColor(std::nullopt)`) — skipped for `presetMode`, and skipped when `m_color` is already empty so a fresh load emits no `colorChanged()`. The height site is now `src/core/Track.cpp:1029-1039`: `m_height = element.attribute("trackheight", trackRestoreDefault("trackheight")).toInt()`, so the absent default is the constructor's own `-1` (`src/core/Track.cpp:325`), which `getHeight()` reports as `DEFAULT_TRACK_HEIGHT` (`include/Track.h:465-470`) and `saveTrack()` therefore writes no attribute for — a re-save of such a track gains no byte.
- **Callers and siblings checked.**
  - `Track::loadSettings`/`restoreState` callers: project open (`TrackContainer` load), `Track::create(QDomElement, ...)` (`src/core/Track.cpp:614-638`), `Track::clone()`, the drag/copy payload restores (e.g. `tests/src/core/TrackFolderTest.cpp:1246`) and the journal checkpoint restore — all non-preset, and all now take the reset; a fresh object gains nothing visible because its fields already hold the defaults.
  - Presets keep their old behaviour: `saveTrack()` writes `color` into a preset element (`src/core/Track.cpp:703-706` runs before the `presetMode` return), so a preset that names a colour still applies it (`src/core/Track.cpp:891-894`), and a preset that names none still leaves the target's colour alone — the same exception `Cluster 5412` records for the frozen take (`src/core/Track.cpp:870-879`). `trackheight` is read after the `presetMode` early return, as before.
  - Readers of the same two attributes: `src/core/Track.cpp` is the only reader of a `<track>` element's `color` (the only other match is `src/core/SessionClip.cpp:292`, a session clip's own element) and nothing else reads a track `trackheight` from XML, so there is no second path into the same fields to keep consistent.
  - `trackRestoreDefault()` (`src/core/Track.cpp:114-125`) is the single place defaults live; both new rows go through it, so a future missing row still fails loudly as its comment says.
- **Wider-value/edge cases tried.** An element that names both still applies both (the control assertions in the test); an element with neither resets both; `getHeight()` reads `DEFAULT_TRACK_HEIGHT` for the reset value; no save-format byte changes (`saveTrack`'s conditions are untouched); no command was added, so `ControlCommandsSnapshot` is untouched, and undo of the first colour/resize now has a checkpoint that can take the value back off (one honest step — no new transaction).

## Regression test

`TrackFolderTest::colourAndHeightResetOnAbsence` at [`tests/src/core/TrackFolderTest.cpp:308`](../../tests/src/core/TrackFolderTest.cpp), placed beside the existing sibling test `everyFolderFieldResetsOnAbsence` (`:266`). It colours a live instrument track `#3366cc` and sets its height to 96, loads a `<track>` element that names neither (the checkpoint form: `type`, `name`, and the `instrumenttrack` child), and requires `!track->color().has_value()` and `getHeight() == DEFAULT_TRACK_HEIGHT`; then it adds `color`/`trackheight` to the same element, loads again, and requires `#cc4477` and 72 — the control that separates a reset from an unconditional clear.

Deterministic: a hand-built `QDomElement` and two synchronous `loadSettings()` calls; no clock, no sleeps, no threads, no file I/O.

## Commands and exit codes

Run from the worktree root unless the command says otherwise. `LOGS` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-488.r1/logs`.

| Step | Exact command | Exit | Log / result |
|---|---|---:|---|
| RED build (test added, product code original) | `cmake --build build --target TrackFolderTest -j4 > LOGS/build-1-red.log 2>&1; echo BUILD_EXIT=$?` | 0 | build-1-red.log |
| **RED** test | `cd build/tests && ctest -R '^TrackFolderTest$' --output-on-failure > LOGS/test-1-red.log 2>&1; echo TEST_EXIT=$?` | **8** | `FAIL! : TrackFolderTest::colourAndHeightResetOnAbsence() '!track->color().has_value()' returned FALSE.` — Totals 43 passed, 1 failed |
| GREEN build (fix in `src/core/Track.cpp`) | `cmake --build build --target zene TrackFolderTest -j4 > LOGS/build-2-green.log 2>&1; echo BUILD_EXIT=$?` | 0 | build-2-green.log |
| **GREEN** test | `cd build/tests && ctest -R '^TrackFolderTest$' --output-on-failure > LOGS/test-2-green.log 2>&1; echo TEST_EXIT=$?` | **0** | `100% tests passed out of 1` |
| Family build | `cmake --build build --target AutomationLaneChildrenTest CustomAccessTest StableTrackIdsTest TrackPresetCommandsTest TrackKeyNamesLoadTest HybridTrackRoundTripTest UnclaimedElementsTest ProjectStateTest DataFileSaveIntegrityTest -j4 > LOGS/build-3-family.log 2>&1; echo BUILD_EXIT=$?` | 0 | build-3-family.log |
| Family run | `cd build/tests && ctest -R '^(TrackFolderTest\|AutomationLaneChildrenTest\|CustomAccessTest\|StableTrackIdsTest\|TrackPresetCommandsTest\|TrackKeyNamesLoadTest\|HybridTrackRoundTripTest\|UnclaimedElementsTest\|ProjectStateTest\|DataFileSaveIntegrityTest)$' --output-on-failure > LOGS/test-3-family.log 2>&1; echo TEST_EXIT=$?` | **0** | 10/10 passed |
| 4b: save the product diff | `git diff -- src/core/Track.cpp > LOGS/fix.patch; echo DIFF_EXIT=$?` | 0 | fix.patch |
| 4b: reverse it | `git apply -R LOGS/fix.patch; echo REVERSE_EXIT=$?` | 0 | `git diff --stat` then shows only the test file |
| 4b: rebuild without the fix | `cmake --build build --target TrackFolderTest -j4 > LOGS/build-4-reverse.log 2>&1; echo BUILD_EXIT=$?` | 0 | build-4-reverse.log |
| 4b: **must FAIL** | `cd build/tests && ctest -R '^TrackFolderTest$' --output-on-failure > LOGS/test-4-reverse.log 2>&1; echo TEST_EXIT=$?` | **8** | Same assertion as RED: `'!track->color().has_value()' returned FALSE` |
| 4b: re-apply it | `git apply LOGS/fix.patch; echo APPLY_EXIT=$?` | 0 | fix applied |
| 4b: rebuild with the fix | `cmake --build build --target zene TrackFolderTest -j4 > LOGS/build-5-reapply.log 2>&1; echo BUILD_EXIT=$?` | 0 | build-5-reapply.log |
| 4b: **must PASS** | `cd build/tests && ctest -R '^TrackFolderTest$' --output-on-failure > LOGS/test-5-reapply.log 2>&1; echo TEST_EXIT=$?` | **0** | `100% tests passed out of 1` |
| S4 write-refusal gate (reads `Track.cpp` as text) | `cmake --build build --target WriteRefusalGateTest -j4 > LOGS/build-6-gate.log 2>&1; echo BUILD_EXIT=$?` then `cd build/tests && ctest -R '^WriteRefusalGateTest$' --output-on-failure > LOGS/test-6-gate.log 2>&1; echo TEST_EXIT=$?` | 0 / **0** | 1/1 passed |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-488 > LOGS/gates-1.log 2>&1; echo GATES_EXIT=$?` | **0** | see table below |

```
feature-check kads-new-p9-488 (base 34b5e30a2, 3 changed files)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

## Files committed

- `src/core/Track.cpp` — the two schema rows and the two reset-on-absence load sites.
- `tests/src/core/TrackFolderTest.cpp` — `colourAndHeightResetOnAbsence`.
- `tests/upstream-modifications.txt` — one line per file above, with the reason, appended at the end (file still ends with a newline).
- `docs/qwen-fixes-2026-10/cluster-new-p9-488.md` — this report.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** `git apply -R LOGS/fix.patch` (`REVERSE_EXIT=0`) → `cmake --build build --target TrackFolderTest` (`BUILD_EXIT=0`) → `ctest -R '^TrackFolderTest$'` → **EXIT=8**, `FAIL! : TrackFolderTest::colourAndHeightResetOnAbsence()`. `git apply LOGS/fix.patch` (`APPLY_EXIT=0`) → rebuild (`BUILD_EXIT=0`) → ctest → **EXIT=0**, `100% tests passed`. The same failure appeared before the fix was written (`LOGS/test-1-red.log`, EXIT=8).
2. **Deterministic.** No wall-clock timing, sleeps, threads or file I/O: the test builds one `QDomElement` by hand and calls `Track::loadSettings()` twice on one live track, asserting the colour optional, the colour name and `getHeight()` immediately after each call. No random or time-derived input.
3. **At the cause and complete.** The reset is in `Track::loadTrack`, the one function every restore path (project open, `Track::create(QDomElement,...)`, clone, drag/copy payload, journal checkpoint) goes through, and its defaults come from the existing `TRACK_RESTORE_SCHEMA` table. The siblings were checked: `folder`/`visible`/`autolanes`/`mixlink` already reset this way and are untouched; the preset path keeps its documented exception for `color` and its existing early return for `trackheight`; no other file reads a `<track>` element's `color` or `trackheight`, so nothing else needed the same change.
4. **No collateral damage.** Saving is untouched (`src/core/Track.cpp:698-706`): a track whose height is unset still writes no `trackheight`, and a track with no colour still writes no `color`, so re-saved projects keep their bytes. A project file that names a colour or a height loads exactly as before; a fresh track (every project-open path) already holds both defaults, so the resets change nothing visible there and emit no signal (the `m_color.has_value()` guard). No limit or check was added, so no other caller can be newly rejected. The only input whose behaviour moves is a `trackheight` present but below `MINIMAL_TRACK_HEIGHT` — a value this build never writes — and `getHeight()` still reports `DEFAULT_TRACK_HEIGHT` for it.
5. **Verdict evidence.** REAL, not already-fixed: at `HEAD` the loader had no absent branch at `src/core/Track.cpp:877-880` (colour) and `:1009-1013` (height), and the unmodified code failed the new test with `'!track->color().has_value()' returned FALSE` (`LOGS/test-1-red.log`, EXIT=8) — the colour the object already carried survived a load that named none.

## Other findings

- `src/core/SessionClip.cpp:292` reads its own element's `color` with no reset-on-absence either (unrelated object, different finding; untouched here — not investigated further).
- `Track::setColor` (`src/core/Track.cpp:1760-1764`) emits `colorChanged()` even when the value is unchanged, unlike `Clip::setColor` (`src/core/Clip.cpp:883-889`), which returns early. Left as is: changing it would alter the signal contract of every caller, which is outside this bug; the load site avoids the redundant emission locally instead.

**Commit note.** In the commit body the two backticked attribute names were expanded by the shell before git saw them, so the first paragraph reads "applied  only when the attribute was present". The subject, the diff and this report carry the exact fields (`color`, `trackheight`); no code is affected. The message was left as committed rather than amended, because amending rewrites history.
