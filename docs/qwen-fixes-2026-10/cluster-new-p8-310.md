FALSE-POSITIVE

# Cluster new-p8-310: "Selection fit can silently fit the whole song"

## Verdict: the premise is false in this tree - the selection fit is already refused when nothing is selected

The finding says `fitRange` ignores `selectionSpan`'s return value, and that when the helper fails
"its outputs are unchanged", so `begin`/`end` still describe the whole song and
`arrangement.zoom {"fit":"selection"}` zooms to the song. The second premise does not hold here:
`selectionSpan` always writes both out-parameters. With nothing selected it writes
`begin = tick_t::max(), end = 0` (`src/gui/ArrangerZoom.cpp:86-87`), which trips the guard on the very
next line (`src/gui/ControlCommandsArrangerView.cpp:102-103`); the handler answers a typed `Refused`
before `fitSpan` is reached (`:195-199`). I measured that on `build/zene` this session:
`{"id":1,"ok":false,"error":{"kind":"refused","message":"nothing to fit: the selection is empty"}}`,
and the zoom stayed at 151 (the next reply's `previous_zoom` is 151).

The GUI path is guarded too, by a test that already exists:
`GrooveMenuTest::aMessageOverTheMainWindowLandsInsideIt`
(`tests/src/gui/GrooveMenuTest.cpp:273-285`) triggers the real Navigate > Fit Selection action in a
fresh project and requires exactly one refusal float. It passes (EXIT=0). With the finding's described
root cause injected, the same test fails (EXIT=8) and the socket probe reproduces the reported
symptom (EXIT=1) - see "Negative control" below.

No product or test file changed: the behaviour the finding describes is absent, and the tree already
has a guard that detects it.

## Code evidence

| Step | Location | Code |
| --- | --- | --- |
| The whole-song span is only the default | `src/gui/ControlCommandsArrangerView.cpp:92-93` | `*begin = 0; *end = max(1, song->length()) * ticksPerBar();` |
| The selection branch overwrites both ends | `src/gui/ControlCommandsArrangerView.cpp:101` | `else if (fit == "selection") { gui::arrangerzoom::selectionSpan(editor, begin, end); }` |
| Nothing selected: the helper writes an empty span, not the old one | `src/gui/ArrangerZoom.cpp:86-87`, `:95` | `*begin = std::numeric_limits<tick_t>::max(); *end = 0; ... return *end > *begin;` |
| A time range writes the range and answers true | `src/gui/ArrangerZoom.cpp:118-124` | `if (range.active()) { *begin = range.start(); *end = range.end(); return true; }` / `return selectedClipsSpan(editor, begin, end);` |
| The guard refuses that empty span | `src/gui/ControlCommandsArrangerView.cpp:102-103` | `if (*end <= *begin) { *error = "nothing to fit: the %1 is empty" } return *end > *begin;` |
| The refusal is typed and precedes any zoom or scroll | `src/gui/ControlCommandsArrangerView.cpp:195-199` | `if (!fitRange(...)) { return ControlResult::failure(ControlErrorKind::Refused, error); } fitSpan(...);` |
| The other reader of `selectionSpan` tests the bool | `src/gui/ControlCommandsArrangerView.cpp:141` | `if (anchor == "selection" && selectionSpan(...)) { ... } return keyboardAnchor(editor);` |
| `keyboardAnchor` tests it as well | `src/gui/ArrangerZoom.cpp:139` | `if (selectionSpan(editor, &begin, &end)) { return begin + (end - begin) / 2; }` |
| Contract of the helper | `include/ArrangerZoom.h:57-58` | `//! The selected span: the arranger's time range, else the selected clips; false when nothing is selected.` |
| Existing GUI guard for the refusal | `tests/src/gui/GrooveMenuTest.cpp:273-285` | `fit->trigger(); ... QVERIFY2(shown.size() == 1, "Fit Selection with nothing selected showed no refusal");` |

`fitRange` has one caller (`ControlCommandsArrangerView.cpp:195`; an fff search for `fitRange` finds
only the definition at `:89` and that call). Its three branches are consistent: `song` always spans at
least one bar, and `loop` writes both ends directly, so the same `*end <= *begin` guard covers an
empty loop; only the `selection` branch goes through the helper, and the helper always writes.

## History: the premise never held on this branch

`git show bcac7c05ce^:src/gui/ControlCommandsArrangerView.cpp` is the revision before the selection
branch was rewired from `selectedClipsSpan` to `selectionSpan`. It already has the same guard at its
line 100, and `git show bcac7c05ce^:src/gui/ArrangerZoom.cpp` shows `selectedClipsSpan` writing
`begin = max, end = 0` at its lines 51-63. `git log -S'nothing to fit' -- src/gui/ControlCommandsArrangerView.cpp`
attributes the guard to `21f1965ff7`, the commit that added the fit command. So there is no revision
of this branch in which a failed selection left the whole-song span in place.

## Measured evidence

`build/zene` (`HEAD` of `bugs/qwen-new-p8-310`), driven over the control socket by
`logs/probe_fit_selection.py` (starts the real binary through the repo's shared
`tests/control_socket_harness.py`, waits for `control.ping` `engine_ready`, then sends one request at a
time and reads the matching reply):

| Request (fresh project, no range, no selected clip) | Answer |
| --- | --- |
| `arrangement.zoom {"fit":"selection"}` | `{"id":1,"ok":false,"error":{"kind":"refused","message":"nothing to fit: the selection is empty"}}` |
| `arrangement.zoom {"fit":"song"}` | `{"id":2,"ok":true,"result":{"pixels_per_bar":400,"previous_zoom":151,"zoom":200}}` (positive control: the command works) |
| `range.set {"start":192,"end":768}` | `{"id":3,"ok":true,"result":{"active":true,"start":192,"end":768,...}}` |
| `arrangement.zoom {"fit":"selection"}` | `{"id":4,"ok":true,"result":{"pixels_per_bar":247,"previous_zoom":200,"zoom":179}}` (the selection path still fits a real range) |

The refused request moved nothing: the fit-song reply that follows it reports `previous_zoom: 151`, the
zoom the fresh project started at.

## Negative control: the tree detects the described defect

I edited `fitRange` to the finding's described root cause - keep the whole-song span when
`selectionSpan` answers false:

```cpp
else if (fit == QStringLiteral("selection"))
{
	tick_t selectedBegin = *begin;
	tick_t selectedEnd = *end;
	if (gui::arrangerzoom::selectionSpan(editor, &selectedBegin, &selectedEnd))
	{
		*begin = selectedBegin;
		*end = selectedEnd;
	}
}
```

With that built (EXIT=0): the probe answered `{"id":1,"ok":true,...,"pixels_per_bar":400,
"previous_zoom":151,"zoom":200}` for the fresh selection fit - the silent whole-song fit the finding
describes - and exited 1; the existing guard failed with
`FAIL! : GrooveMenuTest::aMessageOverTheMainWindowLandsInsideIt() 'shown.size() == 1' returned FALSE.
(Fit Selection with nothing selected showed no refusal)`, ctest EXIT=8 (Totals: 27 passed, 1 failed).

The patch was then reversed (`git apply -R`, EXIT=0), the tree rebuilt, and both checks passed again
(EXIT=0). `git status --short` was empty after the reversal and
`sha256(src/gui/ControlCommandsArrangerView.cpp) = 920e9ecf8b1ce4c84f846c533e3387105a26108446cf772c5726dc238a26dd18`,
the committed file's hash.

## Commands and exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-310.r1/logs/`. Builds ran from the
worktree root; ctest runs ran from `build/tests`.

| # | Command | Log | EXIT |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target zene GrooveMenuTest -j4` | `build-1-baseline.log` | 0 |
| 2 | `cd build/tests && ctest -R '^GrooveMenuTest$' --output-on-failure` | `test-1-baseline-groovemenu.log` | 0 (1/1 passed) |
| 3 | `QT_QPA_PLATFORM=offscreen python3 "$TMPDIR/probe_fit_selection.py" build/zene` | `probe-1-baseline.log` | 0 (refusal measured) |
| 4 | `git diff -- src/gui/ControlCommandsArrangerView.cpp > logs/negctl-inject.patch` | `negctl-inject.patch` | 0 |
| 5 | `cmake --build build --target zene GrooveMenuTest -j4` (injected defect) | `build-2-negctl.log` | 0 |
| 6 | `cd build/tests && ctest -R '^GrooveMenuTest$' --output-on-failure` (injected defect) | `test-2-negctl-groovemenu.log` | **8** (1 failed: `aMessageOverTheMainWindowLandsInsideIt`) |
| 7 | `QT_QPA_PLATFORM=offscreen python3 "$TMPDIR/probe_fit_selection.py" build/zene` (injected defect) | `probe-2-negctl.log` | **1** (`ok:true`, whole-song fit) |
| 8 | `git apply -R logs/negctl-inject.patch` | - | 0 (`git status --short` empty afterwards) |
| 9 | `cmake --build build --target zene GrooveMenuTest -j4` (restored) | `build-3-restored.log` | 0 |
| 10 | `cd build/tests && ctest -R '^GrooveMenuTest$' --output-on-failure` (restored) | `test-3-restored-groovemenu.log` | 0 (1/1 passed) |
| 11 | `QT_QPA_PLATFORM=offscreen python3 "$TMPDIR/probe_fit_selection.py" build/zene` (restored) | `probe-3-restored.log` | 0 (refusal measured again) |
| 12 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-1-feature-check.log` | 0 (`RESULT: PASS`, every row PASS; 0 changed files at that point) |

The probe script is kept beside its logs as `logs/probe_fit_selection.py` (the runs above used the
identical copy in `$TMPDIR`).

Gate table (`gate-1-feature-check.log`):

```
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

- `docs/qwen-fixes-2026-10/cluster-new-p8-310.md` (this report only). No product, test, registration or
  snapshot file changed.

## Self-check

1. **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
   There is no product change to revert. Instead I injected the finding's exact root cause and measured
   the tree's existing oracle against it: `test-2-negctl-groovemenu.log`, EXIT=8,
   `FAIL! : GrooveMenuTest::aMessageOverTheMainWindowLandsInsideIt() 'shown.size() == 1' returned FALSE.
   (Fit Selection with nothing selected showed no refusal)`, and `probe-2-negctl.log`, EXIT=1
   (`ok:true`, `zoom: 200`, `pixels_per_bar: 400`). Restored: `test-3-restored-groovemenu.log` EXIT=0
   and `probe-3-restored.log` EXIT=0. `git status --short` empty after step 8.
2. **The test is deterministic: no wall-clock timing, sleeps or races.** The probe sends one JSON line
   and blocks for the reply whose `id` matches, with a bounded socket timeout; readiness is a
   condition (`control.ping` answering `engine_ready: true`), not a delay. The QTest guard is
   synchronous (`QAction::trigger()`, then it reads the `TextFloat` children). I added no sleeps and no
   timing assertions.
3. **The fix is at the cause and complete: every caller and sibling checked.** No fix. `fitRange`
   (`src/gui/ControlCommandsArrangerView.cpp:89`) has one caller (`:195`). Its `song` branch always
   spans at least a bar (`:92-93`), its `loop` branch writes both ends directly (`:94-99`) and is
   covered by the same guard, and its `selection` branch goes through a helper that always writes
   (`src/gui/ArrangerZoom.cpp:118-124`). `selectionSpan`'s other readers already test its bool:
   `zoomAnchor` (`:141`) and `keyboardAnchor` (`ArrangerZoom.cpp:139`). `fit_tracks` and the other
   `arrangement.*` commands are not on this path.
4. **No collateral damage.** No product file, command schema, save format, undo step or limit changed;
   old projects load exactly as before because nothing in the save/load path changed. Nothing here runs
   on the audio thread. The only refusal involved is the pre-existing `*end <= *begin` guard, which
   applies to an empty span only and leaves every non-empty fit untouched (fit song and a real range
   fit were both measured as successes).
5. **If ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract.** The helper
   always writes both ends (`src/gui/ArrangerZoom.cpp:86-87`, `:118-124`); the guard on the next line
   refuses the empty span (`src/gui/ControlCommandsArrangerView.cpp:102-103`); the handler answers a
   typed `Refused` before `fitSpan` (`:195-199`); the header states the helper's contract
   (`include/ArrangerZoom.h:57-58`); the GUI guard exists at `tests/src/gui/GrooveMenuTest.cpp:273-285`.
   Measured refusal: `probe-1-baseline.log` and `probe-3-restored.log`.

## Other findings

- The same claim has been filed and closed before: `docs/qwen-fixes-2026-10/cluster-gui-1105-menu-navigate-fit-selection.md`
  and `docs/qwen-fixes-2026-10/cluster-gui-1114-menu-navigate-fit-selection.md` both report FALSE-POSITIVE for
  "Fit Selection silently uses the whole song". This is a triage duplicate.
- I did not re-verify those reports' explanation of the patrol's "no notice" symptom (refusal notices
  being logged instead of floated in an unattended instance). My own measurement covers the command
  answer (typed refusal) and the GUI float (the existing `GrooveMenuTest` case), not the unattended
  launch mode.
