FALSE-POSITIVE

# cluster new-p15-229 - "Clearing a chosen icon blanks Pattern track headers"

Finding: `src/gui/TrackIcons.cpp:47` - "`typeIconName()` has no `Track::Type::Pattern` case. Clearing a chosen icon
on a Pattern track therefore installs an empty `QIcon`." Claim checked: choose an icon for a Pattern track, then clear
it; the track's type glyph must come back.

## Verdict evidence (code)

The `Pattern` case is in the switch, at the exact function the finding names:

- `src/gui/TrackIcons.cpp:47` is the signature `const char* typeIconName(Track::Type type)`; its switch is `:49-55`.
- `src/gui/TrackIcons.cpp:52` - `case Track::Type::Pattern: return "pattern_track";` - between Sample (`:51`) and
  Automation (`:53`). `:54` is `default: return nullptr;`, which only types with no glyph of their own (a folder) reach.
- The glyph named is real: `data/themes/default/pattern_track.png` and `data/themes/classic/pattern_track.png`
  (`ShellIcons.cpp:212` also maps `pattern_track` for the chosen-icon set), and
  `src/gui/tracks/PatternTrackView.cpp:47` puts the same `pattern_track` glyph on a Pattern header at construction, so a
  restore matches what the view itself shows.
- The clearing path uses it: `src/gui/TrackIcons.cpp:74` (`if (shown->rfind(ChosenPrefix, 0) == 0)`) clears the record
  and `:78-79` sets `QIcon(embed::getIconPixmap(own))`. For `Track::Type::Pattern`, `own` is `"pattern_track"`, never
  null, so no empty `QIcon` is installed. The finding's premise ("therefore installs an empty `QIcon`") does not hold.
- Caller: `src/gui/tracks/TrackLabelButton.cpp:226` calls `applyTrackIcon` from `paintEvent`, so the header asks for its
  icon on every paint, not only when the property changes.

Lineage - the case was never missing on this branch:

- `git log -S 'case Track::Type::Pattern' --oneline -- src/gui/TrackIcons.cpp` prints exactly one commit,
  `cb056c3d59` ("0.5.0 W3 L13: track manager, track colours / visibility / icons, per-channel load"), which is the
  commit that created the file: `git show cb056c3d59:src/gui/TrackIcons.cpp` already contains the Pattern case.
- `git log -S 'typeIconName' --oneline -- src include` also prints only `cb056c3d59`: the function has no earlier home.
- The only later change, `cc54951256` (0.5.0 bug hunt), replaced the null check in the clear branch
  (`own != nullptr ? QIcon(...) : QIcon()`); it did not touch the switch.
- So this is not an already-fixed bug: there is no state of this branch in which `typeIconName` lacked the Pattern case.

## Behaviour check

New test `tests/src/gui/TrackIconsLevelBarTest.cpp:170`
`clearingAPatternTracksChosenIconShowsItsTypeGlyphAgain`: creates a Pattern track, applies a chosen shell icon
(`TrackLooks::instance().setIcon`), clears it with an empty name, and requires `applyTrackIcon` to leave the button
painting the same pixels as `embed::getIconPixmap("pattern_track")` (helper `sameGlyph`, `:91`). Deterministic: no
timers, threads or sleeps; the only event-loop call is the existing `QCoreApplication::processEvents()`.

To show the test discriminates, I built the code state the finding describes - the `case Track::Type::Pattern` line
deleted from `typeIconName` - and ran it: RED, `TEST_EXIT=8`, failing at `TrackIconsLevelBarTest.cpp:185` with the
test's own message ("clearing the chosen icon left the Pattern header blank instead of its pattern glyph"), totals
`8 passed, 1 failed`. I saved that deletion as a patch, reversed it with `git apply -R` (exit 0), rebuilt and reran:
GREEN, `TEST_EXIT=0`; the direct binary run reports `Totals: 9 passed, 0 failed`. No product code is changed by this
commit: `git diff -- src/` is empty and the commit carries only the test file and this report (working tree clean
afterwards). This is the step-4b procedure applied to the only product state that represents "without the fix", because
there is no fix to revert.

## Commands and exit codes

All runs from the worktree or `build/tests` as stated; logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-229.r1/logs`.

| # | Command | EXIT | Log | Result |
|---|---|---|---|---|
| 1 | `cmake --build build --target TrackIconsLevelBarTest -j4` | 0 | build-1.log | baseline binary built |
| 2 | `ctest -R '^TrackIconsLevelBarTest$' --output-on-failure` (cwd `build/tests`) | 0 | test-1-baseline.log | 1/1 passed, 10.25 s |
| 3 | build (row 1 form) with the new test, no product change | 0 | build-2-test-added.log | `BUILD_EXIT=0` |
| 4 | `ctest -R '^TrackIconsLevelBarTest$' --output-on-failure` | 0 | build-2-test-added.log | `TEST_EXIT=0`, 1/1 passed, 10.77 s - the reported sequence already works |
| 5 | RED: delete `case Track::Type::Pattern` from `typeIconName`, rebuild, `ctest -R '^TrackIconsLevelBarTest$'` | build 0 / test 8 | build-3-mutant-nopattern.log | **RED** `TEST_EXIT=8`: FAIL at `TrackIconsLevelBarTest.cpp(185)`, `Totals: 8 passed, 1 failed` |
| 6 | `git diff -- src/gui/TrackIcons.cpp > logs/mutant-no-pattern.patch` | 0 | mutant-no-pattern.patch (12 lines) | the deletion saved |
| 7 | `git apply -R logs/mutant-no-pattern.patch` | 0 | - | case restored; `git diff --stat -- src/gui/TrackIcons.cpp` prints nothing |
| 8 | `cmake --build build --target TrackIconsLevelBarTest -j4` | 0 | build-4-restored.log | recompiles `gui/TrackIcons.cpp`, `BUILD_EXIT=0` |
| 9 | `ctest -R '^TrackIconsLevelBarTest$' --output-on-failure` | 0 | test-2-restored.log | **GREEN** `TEST_EXIT=0`, 1/1 passed, 10.15 s |
| 10 | `./TrackIconsLevelBarTest` (cwd `build/tests`) | 0 | test-3-direct-binary.log | `Totals: 9 passed, 0 failed`, `BINARY_EXIT=0` |
| 11 | `FEATURE_CHECK_LOG_DIR=<logs>/gates-1 python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | gate-feature-check-1.log | `RESULT: PASS`, 8/8 rows PASS |
| 12 | `git log -S 'case Track::Type::Pattern' --oneline -- src/gui/TrackIcons.cpp` | 0 | - | one commit: `cb056c3d59` |

Gate table (row 11):

```
feature-check kads-new-p15-229 (base 005dcb217, 1 changed files; logs in .../logs/gates-1)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
GATE_EXIT=0
```

## Test matrix (step 3)

| path | case | covered by |
|---|---|---|
| normal | Pattern: choose, then clear, glyph returns | new test, `TrackIconsLevelBarTest.cpp:170` (PASS, row 10) |
| normal, sibling | Sample: choose, then clear; `shown` is empty and the icon is not null (`:146-151`); this file compares pixels only for the unknown-name case (`:143-144`) | existing test `aChosenIconReplaces...`, `:119-153` (PASS) |
| failure | an unknown stored name shows the type glyph, never a blank header | existing test `:138-144` (PASS) |
| reconfiguration | choose again after a clear | existing test `:146-151` (PASS) |
| exhaustion | none: this path has no counts, pools or allocations to exhaust | - |
| no glyph of its own | a folder type shows none after clearing | existing test `:156-167` (PASS) |
| audio thread | none: `applyTrackIcon` runs in `QToolButton::paintEvent` (GUI thread); no render/process code is in reach | - |
| supported platforms | only `QIcon`/`QToolButton`/`embed::getIconPixmap`/`QString`/`std::string`, already used by the file; the new test uses `QVERIFY`/`QVERIFY2` and no Qt-6-only API | builds with `-j4` locally; MSVC/Qt 5 not run here |

The regression target and its dependencies exist: the `TrackIconsLevelBarTest` target is built
(`build/tests/TrackIconsLevelBarTest`, `tests/CMakeLists.txt:1566`), the file is registered in `tests/fork-sources.txt:3346`,
and the theme glyphs are in `data/themes/{default,classic}/pattern_track.png`.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** There is no product change: the
  reported defect is absent, so the equivalent of "reverted" is the code state the finding describes, with the
  `case Track::Type::Pattern` line deleted. Row 5: build 0, `TEST_EXIT=8` (FAIL at test line 185). Row 7 reverses the
  deletion (`git apply -R`, exit 0, `git diff` on the product file empty); rows 8-10: build 0, `TEST_EXIT=0`,
  `Totals: 9 passed, 0 failed`. Row 4 additionally shows the test passing against the untouched tree.
- **The test is deterministic.** No wall-clock timing, sleeps or threads. It builds a Pattern track with
  `Track::create(Track::Type::Pattern, Engine::getSong())`, drives `TrackLooks::instance().setIcon` (which fires the
  change hook synchronously) and compares `QIcon` pixels at 24x24 through `sameGlyph`; the only event-loop call is the
  file's existing `QCoreApplication::processEvents()`.
- **The fix is at the cause and complete.** No fix was needed. Siblings of the case the finding names were checked:
  Sample (`TrackIcons.cpp:51`) and Automation (`:53`) have the same shape and their views set the same glyphs
  (`SampleTrackView.cpp:73`, `AutomationTrackView.cpp:45`); Instrument is the caller's logo path
  (`TrackLabelButton.cpp:226`, `:231-251`); a folder has no glyph by design and is covered by the existing test
  (`:156-167`); the only caller of `applyTrackIcon` is `TrackLabelButton.cpp:226`. No header was changed.
- **No collateral damage.** Product files are untouched (`git diff -- src/` empty), so saved projects, `TrackLooks`
  data and the icon fallbacks behave exactly as before; the new test adds no limit or check to product code.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code or contract.** `src/gui/TrackIcons.cpp:52` holds the
  `Track::Type::Pattern` case the finding says is missing; `:74-79` is the restore path that consumes it; `:47` is the
  function the finding cites, and its switch spans `:49-55`. Pickaxe: the case arrived with the file in `cb056c3d59`
  and has never been removed, so the defect described never existed on this branch.
- **GUI harness / screenshot.** Not applicable: this commit changes no file under `src/gui` (only the test file and this
  report), so there is no changed GUI entry point to drive. The phenomenon is asserted headless in the GUI test above.
- **Unverified.** The full `ctest` tree was not run; only the `TrackIconsLevelBarTest` family
  (`ctest -R '^TrackIconsLevelBarTest$'`). MSVC and Qt 5 builds were not run here. `feature_check.py` was run with
  `FEATURE_CHECK_LOG_DIR` pointed into this run's log folder (its gate logs only), otherwise unchanged.

## Other findings

- `typeIconName` (`src/gui/TrackIcons.cpp:49-55`) has no case for `Track::Type::Event`, `Video` or `HiddenAutomation`
  (`include/Track.h` enum). Event and Video have no UI path (`src/core/DawProjectSession.cpp:35` says so); I did not
  verify whether a HiddenAutomation header can carry a chosen icon, so I did not touch it. Out of this finding's scope.
- The finding's line 47 is `typeIconName`'s signature, not the switch; the case it says is missing sits five lines
  further down at `:52`. Nothing to fix, recorded so the next patrol does not re-file it.
