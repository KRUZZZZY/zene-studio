FALSE-POSITIVE

# Cluster new-p10-372 - A tab can remain selected when its panel is no longer open

Verdict: FALSE-POSITIVE. Worktree
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-372`, branch
`bugs/qwen-new-p10-372`. No product code changed and no test changed: the observation test below was
temporary and is reverted (its patch `logs/scratch-test.patch` reverse-applied, EXIT=0).

The finding's line 188 is still the guard it names.

## Half of the finding is true: the bar keeps its index

- `src/gui/shell/ShellRegionTabs.cpp:188` - `sync()` sets the bar's current tab only when the open
  panel is one of the tabs: `if (const int index = ids.indexOf(open); index >= 0) { m_bar->setCurrentIndex(index); }`.
  When `openIn()` is empty (region closed) or names a floating panel (excluded by
  `panelsIn`, `:141-151`), the previous index stays; `currentId()` (`:160-163`) then names a panel that
  is not open. `rebuild()` does not help: the first `addTab` makes tab 0 current (probe below).

## ... but the strip cannot show it

- The strip is a child of the region host: `src/gui/shell/Shell.cpp:230-231`
  (`new ShellRegionTabs(this, region, host)`, `host->layout()->addWidget(tabs)`).
- `Shell::apply()` hides every side host no panel was placed into: `src/gui/shell/Shell.cpp:336-340`,
  `host->setVisible(used.contains(host))` at `:339`. A floating panel is skipped from `used` at `:332`,
  and `hostFor()` (`:319`) returns no host at all for a closed region. `openIn()` is defined as "empty
  when the region is closed" (`include/ShellLayout.h:101-102`), so both states the finding names leave
  the host - and with it the strip - hidden.
- That gives the invariant, not just an observation: a region host is on screen only when `apply()`
  placed a docked, offered, non-centre panel into it (`:330-340`), and for a side host that is exactly
  the panel `openIn(region)` returns (`hostFor`, `:319`), so the open panel is always one of `ids`
  whenever the strip is on screen, and the guard at `ShellRegionTabs.cpp:188` always finds it and sets
  the index. The two writes happen in the same call - `host->setVisible` at `:339`, the tab sync at
  `:346` - with no event loop in between, so the strip is never painted with the old index.
- Observed this session with a temporary test (`logs/scratch-test.patch`, run output in
  `logs/scratch-observe-2.log`, EXIT=0). Closing the open bottom panel through the strip's own Hide
  button, then floating the open one through `Shell::detachPanel`:

  ```
  CLOSED open='' stripVisible=0 barVisible=0 hostVisible=0 index=1 currentId='detail'
  STALE_INDEX_AFTER_CLOSE=1
  FLOATED open='mixer' stripVisible=0 hostVisible=0 index=0 currentId='detail'
  REOPENED open='detail' stripVisible=1 hostVisible=1 index=1 currentId='detail'
  ```

  The stale index is real (`index=1` with `open=''`), but the strip and its bar are not visible
  (`stripVisible=0`, `barVisible=0`, `hostVisible=0`). The only way back on screen - the footer switch,
  the documented route (`include/ShellRegionTabs.h:51`) - goes through `Shell::apply()` again, which
  shows the host and then syncs the tabs (`Shell.cpp:346`); the last line shows the strip back with the
  selection of the panel that is open now. So there is no stale selection on screen, in either state.
- `sync()` has no other caller that can show the strip: `Shell::apply` (`Shell.cpp:346`),
  `ShellRegionTabs::choose` after its toggle (`:205-211`) and the list menu's action (`:234-237`).

## The finding's own fix is a no-op in Qt

"Set the current index to `-1`" cannot clear a `QTabBar`: the setter ignores an index that is not a
tab. Probe compiled and run against the Qt this build uses (6.12.0), `logs/scratch/probe.cpp`,
`logs/probe-run.log`:

```
start=1
after_minus1=1          <- setCurrentIndex(-1) on a 3-tab bar leaves the current tab
fresh_first_add=0       <- a fresh bar makes its first tab current, so rebuild() leaves tab 0
fresh_second_add=0
```

Qt documents `currentIndex` as `-1` only "if there is no current tab", which with tabs present Qt
never produces; an empty bar is the only state that reports `-1`. So the suggested change would leave
the index exactly where it is.

## Commands run (exit codes as observed)

- `g++ -std=c++20 -fPIC scratch/probe.cpp -o scratch/probe $(pkg-config --cflags --libs Qt6Widgets)` ->
  COMPILE_EXIT=0; `QT_QPA_PLATFORM=offscreen ./scratch/probe` -> RUN_EXIT=0 (`logs/scratch/probe-build.log`,
  `logs/scratch/probe-run.log`).
- `cmake --build build --target ShellHomesTest -j4` -> EXIT=0 (`logs/build-1.log`, with the observation
  test).
- `cd build/tests && QT_QPA_PLATFORM=offscreen ./ShellHomesTest scratchStaleTabObservation` -> EXIT=0
  (`logs/scratch-observe.log`).
- Extended observation test: build EXIT=0 (`logs/build-2.log`; a first foreground attempt was cut off by
  the 300 s command cap before producing output, the rerun as a background process completed 0), run
  EXIT=0 (`logs/scratch-observe-2.log`).
- `git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/new-p10-372.r1/logs/scratch-test.patch` ->
  EXIT=0 (tree clean again).
- `cmake --build build --target ShellHomesTest -j4` -> EXIT=0 (`logs/build-3.log`).
- `cd build/tests && ctest -R ShellHomesTest --output-on-failure` -> EXIT=0,
  `1/1 Test #480: ShellHomesTest ... Passed` (`logs/test-1.log`).
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` -> EXIT=0, all
  eight rows PASS (`logs/gates-1.log`).
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p10-372` ->
  EXIT=0, every row PASS and `RESULT: PASS - submit`, including its own re-run of the gates on this
  commit (`logs/submit-check-2.log`).

RED: none. The reported symptom (a stale selection visible in the strip) does not occur, so there is no
failing assertion to write: the observation test returns `stripVisible=0` on the unfixed code, which is
the evidence, not a regression claim. A test asserting the hidden bar's stale index would enshrine the
latent state rather than a defect - see Other findings.

## Self-check

1. **Regression test fails without the product change, passes with it.** Not applicable: no product
   change, and no failing assertion exists for the reported symptom. The temporary observation test ran
   on the unfixed code and observed `open='' stripVisible=0 barVisible=0 hostVisible=0 index=1` and
   `open='mixer' stripVisible=0 hostVisible=0 index=0` (EXIT=0, `logs/scratch-observe-2.log`), and the
   family it belongs to passes unfixed (`ctest -R ShellHomesTest` EXIT=0, `logs/test-1.log`).
2. **Deterministic: no wall-clock timing, sleeps or races.** The observation test had no waits, sleeps or
   timers: it drove the strip's Hide button with `QTest::mouseClick` and called `Shell::detachPanel` /
   `Shell::togglePanel` directly, then read `isVisible()`, `currentIndex()` and `currentId()` from the
   same event loop. The Qt probe is a straight-line program with no event loop waits. Nothing is
   committed, so no test of mine can become flaky in the suite.
3. **Fix at the cause and complete.** No fix. The analysis covers both states the finding names (closed
   and floating), both `sync()` paths that matter (`Shell::apply`, `choose`), and the sibling reader of
   the bar's index (`currentId()` at `:160-163`, its only product caller the Hide button at `:122-124`).
   All are consistent with the observed behaviour: nothing is shown in those states.
4. **No collateral damage: old projects and saved data load as before.** Nothing in the tree changed
   except this report: `git status --short` is empty; layouts, `shell.layout`/`shell.personal`
   persistence and `ShellLayout::save()/restore()` are untouched; no limit or check was added.
5. **FALSE-POSITIVE evidence.** `src/gui/shell/Shell.cpp:339` hides the region host whenever no panel is
   docked in it, `Shell.cpp:230-231` makes the strip a child of that host, `Shell.cpp:346` syncs the tabs
   after the host is shown, and `src/gui/shell/ShellRegionTabs.cpp:188` is the guard the finding names;
   `include/ShellRegionTabs.h:46` states the intended contract ("the open one current") and `:51` names
   the footer switch as the way back to a closed region. The runtime lines above show the contract holds
   whenever the strip is on screen.

## Other findings

- Latent, not user-visible: `currentId()` (`src/gui/shell/ShellRegionTabs.cpp:160-163`) keeps naming the
  last tab while the region is closed (`index=1 currentId='detail'` with `open=''`) and can name the
  wrong panel after the open one floats (observed `currentId='detail'` while the model said `mixer`).
  The Hide button (`:122-124`) is the only product reader and it lives inside the hidden strip, so no
  click can reach it in that state. Not fixed here: it is outside the finding's reported behaviour, and
  the straightforward fix (current index `-1`) is a Qt no-op; a real one would have to hide the strip or
  derive `currentId()` from the model, which changes how the strip is read.
- `shell.chromeState` (`ShellRegionTabs.cpp:248-260`) reports a floating panel's region as `open` with
  that panel missing from `tabs`, which is how the float state above reads; that matches the intended
  "a floating panel leaves the tabs" behaviour (`tests/src/gui/ShellHomesTest.cpp:310-318`), so it is
  left alone.

Commit: this report only.
