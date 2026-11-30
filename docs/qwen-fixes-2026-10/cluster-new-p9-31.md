FIXED

Cluster `new-p9-31` — "A zoom span at the maximum tick can overflow" (`src/gui/ControlCommandsArrangerView.cpp:166` historically).

## Decision and evidence

**REAL** at this branch's head (`34b5e30a2`), reproduced before the fix. The finding's line 166 is the
`std::max(begin + 1, ...)` of the `arrangement.zoom` span path, now `src/gui/ControlCommandsArrangerView.cpp:189-192`.

| # | Where | What it shows |
| --- | --- | --- |
| 1 | `include/LmmsTypes.h:35` | `using tick_t = std::int32_t;` - one past the maximum tick is not representable. |
| 2 | `src/gui/ControlCommandsArrangerView.cpp:187` (at this branch's head, before this fix) | `const tick_t end = std::max(begin + 1, args.value("end").toInt());` - the `+ 1` is a signed `int32` addition, so `start = 2147483647` overflows it (UB; on this build it wraps to `INT32_MIN`, `std::max` then keeps `2147483647`, and the "one tick wide" span collapses to zero). Now `:190-191`, in `long long`. |
| 3 | `src/core/ControlVocabulary.cpp:117-120` | `tickProperty()` is `integerProperty(0, 0x7fffffff)`: `arrangement.zoom`'s `start`/`end` may be `2147483647`, and `src/core/ControlRegistry.cpp:255-259` validates the arguments before the handler, so `{start: 2147483647, end: 2147483647}` is a well-formed request that reaches the overflow. |
| 4 | `src/gui/ControlCommandsArrangerView.cpp:109-114` | `fitSpan` divides the arranger's width by the span in bars (`:111`, `static_cast<double>(end - begin) / ticksPerBar`). A zero span divides by zero: `width / 0.0` is `+inf`, `static_cast<int>(std::floor(inf))` is UB, and the model took the minimum (4 px per bar) instead of the maximum. |
| 5 | RED run `logs/test-1-red.log` | `FAIL! : ... Actual (pastTheEnd.result.value("zoom").toInt()): 0`, `Expected (model->maxValue()): 200`, EXIT 1. The arranger went to its widest zoom OUT. |

The finding is not one of the "by design" facts in AGENTS.md, and no earlier commit on this branch widened this
sum: `git log --oneline -S 'begin + 1' -- src/gui/ControlCommandsArrangerView.cpp` (EXIT 0) lists a single commit,
`c762b651ce` ("wip(050 L04): audition, zoom and smart tools; zoom presets; modes in the Navigate menu"), which
introduced the expression and no later one changed it. So it is neither ALREADY-FIXED nor FALSE-POSITIVE.

## The fix (smallest change at the cause)

`src/gui/ControlCommandsArrangerView.cpp`:

- `:190-191` - the span's end is computed in `long long`: `std::max(static_cast<long long>(begin) + 1, static_cast<long long>(args.value("end").toInt()))`. No `tick_t` addition, so no overflow; an empty span at the last tick becomes `[2147483647, 2147483648)`.
- `:109` - `fitSpan(SongEditor*, tick_t begin, long long end)`: the end is carried one integer wider than a tick, so `end - begin` is at least one tick for every caller (`:192` the span path, `:203` the `fit` path, whose `fitRange` only returns with `end > begin`, `:102-103`). The comment at `:106-108` states the invariant. `begin` stays a `tick_t`: it is the value the scroll bar is set to (`:114`) and is schema-bounded to `0..2147483647`.

No header changed (`fitSpan` is file-local in an unnamed namespace), so no includer needs rebuilding beyond the
targets built below. No new command, no schema, id, `mutating` or reversibility change (the command stays
`NotMutating`, `src/core/ControlReversibilityTableCustomisation.cpp:144`). The handler runs on the UI/control
thread; the change is two integer locals and touches no audio-path code.

## Regression test

`tests/src/gui/ArrangerTimelineTest.cpp:211-215` declares it, `tests/src/gui/ArrangerTimelineTestParts1.h:384-429`
defines `aZoomSpanAtTheLastTickIsOneTickWide()`. It drives the registered `arrangement.zoom` through
`ControlRegistry::invoke`, which is the same entry point the zoom tool, the navigator and the ruler lanes use.

Test matrix (written before editing):

| Path | Case | Expected | Proven by |
| --- | --- | --- | --- |
| normal | an empty span away from the end (`start == end == 2 bars`) | one tick wide: the tightest zoom in, scrolled to its start | test, second block |
| normal | a 20-bar span away from the end | zooms in at all (the model moves above its minimum) | test, third block (`fitted > minValue`) |
| boundary / the bug | an empty span at the last tick (`start == end == 2147483647`) | succeeds, tightest zoom in (200), scrolled to the end | test, last block - the RED assertion |
| boundary | a 20-bar span ending exactly on the last tick | the same zoom as the same span away from the end | test, fourth block (`model->value() == fitted`) |
| failure (unchanged) | `end < start` | refused `InvalidArgs` by `spanProblem` (`:121-125`), reached before the span arithmetic; no behaviour change, so no new test | code reference |
| audio thread | not covered | the handler is a control-surface/UI-thread handler; nothing added runs on the audio path | code reference (`:107-114`, `:185-205`) |
| platform | not covered | `long long` and `std::max` are standard C++20; no Qt-6-only API, no new include, nothing POSIX | code reference |

## Commands and exit codes (all run in this session)

Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-31`, logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-31.r1/logs` (LOG below). Builds are `-j4`.

| Step | Command | Log | EXIT |
| --- | --- | --- | ---: |
| RED build | `cmake --build build --target ArrangerTimelineTest -j4` | `build-1-red.log` | 0 |
| RED run | `./ArrangerTimelineTest aZoomSpanAtTheLastTickIsOneTickWide` (from `build/tests`) | `test-1-red.log` | 1 |
| GREEN build | `cmake --build build --target ArrangerTimelineTest -j4` | `build-2-green.log` | 0 |
| GREEN run | `./ArrangerTimelineTest aZoomSpanAtTheLastTickIsOneTickWide` | `test-2-green.log` | 0 (3 passed) |
| family, first attempt | `ctest -R '^Arranger(Timeline\|ZoomBound)Test$' --output-on-failure` | `test-3-family.log` | 8 - `ArrangerZoomBoundTest (Not Run)`: that binary was not built in this tree yet |
| family build | `cmake --build build --target zene ArrangerZoomBoundTest ArrangerTimelineTest -j4` | `build-3-green-zene.log` | 0 |
| family run | `ctest -R '^Arranger(Timeline\|ZoomBound)Test$' --output-on-failure` | `test-4-family-green.log` | 0 (2/2 passed) |
| whole binary | `./ArrangerTimelineTest` | `test-5-timeline-all.log` | 0 (50 passed, 0 failed) |
| wider family build | `cmake --build build --target ArrangerTakePunchTest ArrangerFileDropTest ArrangerKeysNavigatorTest ArrangerClipboardKeysTest ArrangerOverlaysVideoLaneTest -j4` | `build-4-arranger-family.log` | 0 |
| wider family run | `ctest -R 'Arranger' --output-on-failure` | `test-6-arranger-family.log` | 0 (8/8 passed) |
| 4b patch out | `git diff -- src/gui/ControlCommandsArrangerView.cpp > LOG/fix.patch` | `fix.patch` | 0 |
| 4b revert | `git apply -R LOG/fix.patch` | - | 0 |
| 4b rebuild | `cmake --build build --target ArrangerTimelineTest -j4` | `build-5-reverted.log` | 0 |
| 4b RED | `./ArrangerTimelineTest aZoomSpanAtTheLastTickIsOneTickWide` | `test-7-red-reverted.log` | 1 (Actual 0, Expected 200) |
| 4b reapply | `git apply LOG/fix.patch` | - | 0 |
| 4b rebuild | `cmake --build build --target zene ArrangerTimelineTest -j4` | `build-6-reapplied.log` | 0 |
| 4b GREEN | `./ArrangerTimelineTest aZoomSpanAtTheLastTickIsOneTickWide` | `test-8-green-reapplied.log` | 0 (3 passed) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-1-feature-check.log` | 0 (`RESULT: PASS`) |
| GUI harness | `QT_QPA_PLATFORM=offscreen python3 LOG/gui-screenshot.py build/zene LOG/gui` | `gui-harness-1.log` | 0 (5 checks, all ok) |
| screenshot hash | `sha256sum gui/*.png` | `gui-sha256.txt` | 0 |

The 4b run is the proof the test catches the bug: the same binary, built with only the product hunks reverted,
fails exactly at `ArrangerTimelineTestParts1.h(426)` (`Actual 0`, `Expected 200`), and passes again once the
patch is back.

## Gates

`gate-1-feature-check.log`, unpiped EXIT 0:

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

Registration: no new file, and every changed file is already in a scope manifest
(`src/gui/ControlCommandsArrangerView.cpp` in `tests/fork-sources.txt:2376`,
`tests/src/gui/ArrangerTimelineTest.cpp` `:3216`, `tests/src/gui/ArrangerTimelineTestParts1.h` `:840`), so
`tests/fork-sources.txt` and `tests/upstream-modifications.txt` are unchanged and the fork-sources gate passes.
Both product files are fork-authored, not inherited: `git cat-file -e 4e677cb6c6ab:tests/src/gui/ArrangerTimelineTest.cpp`
and `... :src/gui/ControlCommandsArrangerView.cpp` both answer "exists on disk, but not in '4e677cb6c6ab'"
(EXIT 128), so no `tests/upstream-modifications.txt` entry is owed.

Completion check: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p9-31`
→ `submit-check-1.log`, unpiped EXIT 0, `RESULT: PASS - submit` (5 PASS rows, every ASK answered in the
Self-check below).

## GUI evidence

`window.screenshot` over the control socket, from this tree's `build/zene`, after the driver sent
`arrangement.zoom {start: 2147483647, end: 2147483647}` (the changed entry point) and checked the reply's
`zoom` is 200:

- `logs/gui/arranger-before-wide.png` (before the span, 4 px per bar), sha256 `313f78d4632ad225f3e9a007a2b68e65cde1add8a89b3d3e3e9cab3890e17fe6`
- `logs/gui/arranger-zoomed-last-tick.png` (after it: the tightest zoom, bars 25-26, scrolled to the end), sha256 `2affbfc01eddb5f74c1cff7dd9d5f5799e57be07e8b043b23ff21213a3ac275a`

## Other findings

- `fitRange`'s "song" case (`src/gui/ControlCommandsArrangerView.cpp:92`) computes `length * ticksPerBar` in
  `tick_t`; for a song longer than ~11.1 million bars that product would overflow before the guard at `:102`
  refuses the span. Unreachable from the control surface (`MaxSongLength` bounds a clip position and the song
  length is far below it), and outside this finding, so it is not changed here.
- Nothing else noticed in the touched code.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Yes, both runs this session:
  `test-7-red-reverted.log` EXIT 1 (`Actual 0`, `Expected 200`, at `ArrangerTimelineTestParts1.h(426)`) and
  `test-8-green-reapplied.log` EXIT 0 (3 passed). The same before the change: `test-1-red.log` EXIT 1.
- **The test is deterministic: no wall-clock timing, sleeps or races.** It injects the values (ticks `2 * Bar`,
  `4 * Bar`/`24 * Bar`, `2147483647`, and the span widths) and asserts on the zoom model and the scroll bar,
  which the handler sets synchronously on the calling thread (`fitSpan`, `:109-114`); the song-length signal
  that sizes the scroll bar is a direct, same-thread connection (`SongEditor.cpp:182-183`,
  `SongEditor::updateScrollBar`). No `QTest::qWait`, no sleep, no timer, no thread. `QCoreApplication::processEvents()`
  after building the song is the fixture's own idiom, not a wait for the assertion.
- **The fix is at the cause and complete.** Every caller of the widened function: the span path (`:189-192`)
  and the `fit` path (`:203`), both with `end > begin` (`fitRange` returns false otherwise, `:102-103`). Every
  other producer of a zoom span keeps its own "end > start" guard before invoking the command
  (`src/gui/ArrangerNavigator.cpp:386-388`, `src/gui/ArrangerRulerLanes.cpp:502-504`), and the zoom tool's
  `std::min`/`std::max` span (`src/gui/ArrangerOverlays.cpp:225-226`) now lands on a one-tick span instead of a
  zero one when both ends map to the same tick. The wider type is carried in `long long`; the only narrowing
  left is `static_cast<int>(begin)` at `:114`, where `begin` is a schema-bounded `tick_t`.
- **No collateral damage.** No project data, saved file, schema or limit changed: the zoom is interface state
  (`NotMutating`), and the widened sum only affects spans whose end would have been past the last tick, which
  the reversed-span check does not cover and which no other caller produces. A span that legitimately ends on
  the last tick keeps its own width (test, fourth block) and an oversized scroll position still clamps to the
  arranger's end (existing `oversizedScrollPositionsReachTheEndOfTheArranger`, passes in
  `test-5-timeline-all.log`).
- **Undo / realtime / commands.** No undo step is added or removed (the command is `NotMutating`), no control
  command was added (the snapshot's command set is untouched), and nothing added runs on the audio thread.
- **Sibling commands in the changed file (`arrangement.*`, 15 in the snapshot).** `zoom` is the only one that
  takes a tick span, and it is the one fixed. `scroll` already clamps an out-of-range position to the scroll
  bar's range (`src/gui/ArrangerNavigator.cpp:407-409`). `zoom_back`, `zoom_forward`, `zoom_toggle`, `get_state`,
  `modes`, `modifier_tools`, `navigator`, `ruler_lanes`, `select_clip`, `set_tool`, `next_transient` take no
  tick span; `fit_tracks` takes heights; `nudge`'s `amount` is schema-bounded (`1..1<<20`). None shares
  `fitSpan`.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable; the verdict is FIXED, with the RED runs above
  and the code references in the table at the top.
