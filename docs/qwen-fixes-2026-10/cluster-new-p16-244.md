FIXED

# Cluster new-p16-244: a negative BPM was stored as an event at the song's tempo

## Finding

Luna BUG 8 (historical `src/gui/TempoMapPanel.cpp:270-276`): the helper documents only `0` as the
"use the tempo in force" sentinel but treats every non-positive BPM that way, so `addEvent(tick, -1)`
adds a valid event at the song's current tempo instead of refusing the invalid BPM.

## Decision: REAL, and it reproduced before the change

- The helper is `TempoMapPanel::addEvent` (`src/gui/TempoMapPanel.cpp:345`); the sentinel test was
  `src/gui/TempoMapPanel.cpp:356` before the fix:

  ```cpp
  const int tempo = bpm > 0 ? bpm : map.tempoAtTick(tick, song->getTempo());
  ```

  `bpm > 0` is false for `-1`, so the negative value was replaced by the map/song tempo and the call
  proceeded to `transport.tempo_map_add` with a valid tempo. Nothing was refused.
- The documented contract names `0` alone: `include/TempoMapPanel.h:55-57` — "Adds an event at
  @a tick with @a bpm (0: the tempo the map has in force there, else the song's)".
- The command the helper dispatches already bounds `bpm`: `src/core/ControlCommandsTransportMap.cpp:317`
  declares `integerProperty(MinTempo, MaxTempo)`, `include/Song.h:78,80` make that 10..999, and
  `src/core/ControlRegistry.cpp:251` runs `validateArgs` before the handler, whose message is
  "`<arg>: <value> is below the minimum <min>`" (`src/core/ControlSchema.cpp:88-92`). So every
  out-of-range tempo — `0` is the panel's sentinel, `1..9` the command's — was already refused, except
  the negatives the helper swallowed.
- Measured, not argued: `test-01-red.log`, ctest **EXIT=8**,
  `FAIL! : TempoMapPanelTest::aNegativeTempoIsRefused() '!panel.addEvent(2 * 192, -1)' returned FALSE.`
  The reply proves an event was stored: the broken call returned `true` and the follow-up
  `event_count` check never ran.

## The fix

`src/gui/TempoMapPanel.cpp:356-360` (one condition, plus the comment that records why):

```cpp
// 0 - and only 0 - is the "the tempo the map has in force there" sentinel. Every other value is
// the event's own tempo, negative ones included: the command refuses a tempo outside the
// engine's range, so a negative one is reported rather than quietly stored at the song's
// tempo (cluster new-p16-244).
const int tempo = bpm == 0 ? map.tempoAtTick(tick, song->getTempo()) : bpm;
```

- Rejecting at the command rather than with a second check in the panel keeps ONE validation layer:
  a negative BPM now takes exactly the path `bpm = 5` already took — the reply is a typed
  `InvalidArgs` refusal and the panel puts its message in `m_summary` (`src/gui/TempoMapPanel.cpp:367`).
  A hand-written second check would have to restate `MinTempo..MaxTempo` and could drift from it.
- `bpm == 0` is unchanged, so "Add at playhead" (the only product caller, which passes `0`,
  `src/gui/TempoMapPanel.cpp:247`) behaves exactly as before, and so does every positive value.
- No header change: `include/TempoMapPanel.h:55-57` documents the behaviour this fix restores. No
  control command was added, so `tools/mcp-zene-control/zene_control/commands_snapshot.json` is
  untouched and the snapshot canary still matches.

## Round 2 (review send-back): the refusal is now in the picture

Round 1 was sent back as **test-proves-nothing**: "The screenshot captures a valid populated panel
without driving or showing the changed negative-BPM behavior … Capture the panel after the existing
in-process test invokes addEvent with a negative BPM, showing the refusal message and unchanged event
state."

- The product fix is unchanged (commit `64f07bab92`): `src/gui/TempoMapPanel.cpp:356-360`.
- Only the regression test grew the capture, `tests/src/gui/TempoMapPanelTest.cpp:256-266`: right after
  `addEvent(2 * 192, -1)` returned false and the map still held one event, the test renders the panel
  it just drove and saves `<ZENE_SHOT_DIR>/tempo-map-negative-bpm-refused.png`; without
  `ZENE_SHOT_DIR` it writes into a `QTemporaryDir` it discards, so the train's run takes the same code
  path.
- The artifact, its sha256 and the exact command are in **GUI proof** below; it shows
  `bpm: -1 is below the minimum 10` on the summary line and the table still holding its one row.
- Red/green was re-run this round from that test (log names in the round-2 table below): **EXIT=8**
  with the product hunk reversed, **EXIT=0** restored. With the fix reversed the capture is never
  reached — the `QVERIFY(!panel.addEvent(2 * 192, -1))` above it fails — so a picture of the refusal
  cannot be produced without the fix.

## Tests

`tests/src/gui/TempoMapPanelTest.cpp:236-266` — `aNegativeTempoIsRefused`, plus a `summaryLabel()`
helper (`:61-70`) that finds the panel's own summary line. It asserts, in order: a map with one
120 BPM event at tick 0; `addEvent(2*192, -1)` returns false; the table and `transport.tempo_map_get`
still hold one event; the summary now carries the refusal ("below the minimum"); then it renders the
panel to the review's PNG (`:256-266`); then `addEvent(2*192, 9)`
(a tempo under the engine's floor) is refused the same way and stores nothing; `addEvent(2*192, 0)`
still takes the mapped tempo (120) and adds a row; `addEvent(4*192, 90)` still stores its own tempo.
No wall clock, no sleeps, no threads: every value is an input and every observation a synchronous
return value.

Test matrix for this area:

| Path | Covered by | Result |
| --- | --- | --- |
| Normal (0 sentinel, explicit tempo, metre in force) | `thePanelEditsTheMapThroughTheCommands`, `theAddAtPlayheadKeepsTheMappedMetreAndTempo`, new test's positive branches | PASS |
| Failure (negative BPM; below-floor BPM) | `aNegativeTempoIsRefused` (new) | PASS with the fix, FAIL without it |
| Exhaustion (map at `TempoMap::MaxEvents`) | `TempoMapTest` (`tests/src/core/TempoMapTest.cpp:587-601`), `SmfInterchangeTest`; the panel path is the command's own refusal | PASS, untouched |
| Reconfiguration (map active/off, map tempo vs song tempo) | `thePanelEditsTheMapThroughTheCommands` (Active box), `theAddAtPlayheadKeepsTheMappedMetreAndTempo` | PASS, untouched |
| Audio thread | `addEvent` is called only from the "Add at playhead" button's lambda (`src/gui/TempoMapPanel.cpp:246-248`) and from tests; the change is one integer comparison, adds no allocation, lock, wait, I/O or log | by inspection |
| Supported platforms | plain `int` comparison in existing code; no new header, no Qt API, no Qt-6-only call, no `std::filesystem` | builds here (Qt 6, GCC) |

## Callers and siblings

- `TempoMapPanel::addEvent` has one product caller: the "Add at playhead" button
  (`src/gui/TempoMapPanel.cpp:246-248`), which passes `0` — unchanged. Everything else is the tests.
- The other path into `transport.tempo_map_add` from this panel is `toggleRamp`
  (`src/gui/TempoMapPanel.cpp:372-394`), which sends the event's own `bpm` straight from
  `transport.tempo_map_get` (always inside 10..999, or absent) and never calls `addEvent` — it cannot
  produce a negative tempo.
- The third is the "Add..." `CommandForm` (`src/gui/TempoMapPanel.cpp:228-235`), whose fields are the
  command's own schema (`bpm` pre-filled with `song->getTempo()`); a value outside 10..999 is refused
  by the form's field and by the command. Unchanged.
- `tick` is the sibling value in the same helper and was left alone deliberately: it is forwarded
  unfiltered, and `tickProperty()` (0..0x7fffffff) refuses a negative tick at the command — the
  behaviour the fix now gives `bpm` as well.
- `include/TempoMapPanel.h` was not changed, so no target beyond `zene` and the test needed a rebuild
  for a header; both were rebuilt for the source change (table below).

## Commands and exit codes

Logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-244.r1/logs/` (index:
`commands-and-exits.md`). ctest runs from `build/tests`.

| Step | Command | EXIT | Result / log |
| --- | --- | --- | --- |
| RED build | `cmake --build build --target TempoMapPanelTest -j4` | 0 (see note) | `build-01-red.log`, ends `[100%] Built target TempoMapPanelTest` |
| RED | `ctest -R '^TempoMapPanelTest$' --output-on-failure` | **8** | `FAIL! : TempoMapPanelTest::aNegativeTempoIsRefused() '!panel.addEvent(2 * 192, -1)' returned FALSE` (`test-01-red.log`) |
| GREEN build | `cmake --build build --target zene TempoMapPanelTest -j4` | 0 (see note) | `build-02-green.log`, `[100%] Built target zene`, `[100%] Built target TempoMapPanelTest` |
| GREEN | `ctest -R '^TempoMapPanelTest$' --output-on-failure` | **0** | `100% tests passed out of 1` (`test-02-green.log`) |
| GREEN count | `ctest -V -R '^TempoMapPanelTest$'` | **0** | `Totals: 10 passed, 0 failed, 0 skipped, 0 blacklisted`, `PASS : TempoMapPanelTest::aNegativeTempoIsRefused()` (`test-03-count.log`) |
| Family build | `cmake --build build --target ControlTempoMapCommandsTest TempoMapPersistenceTest TempoMapTest TapTempoTest BrowserTempoKeyGuiTest -j4` | 0 (see note) | `build-03-family.log` |
| Family | `ctest -R '^(TempoMapPanelTest\|ControlTempoMapCommandsTest\|TempoMapPersistenceTest\|TempoMapTest\|TapTempoTest\|BrowserTempoKeyGuiTest\|ControlTempoMapPersistence)$' --output-on-failure` | **0** | 7/7 passed (`test-04-family.log`) |
| 4b: patch | `git diff -- src/gui/TempoMapPanel.cpp > .../logs/fix.patch` | **0** | `fix.patch` = the one product hunk |
| 4b: unfix | `git apply -R .../logs/fix.patch` | **0** | product code back to `bpm > 0` |
| 4b: unfixed build | `cmake --build build --target zene TempoMapPanelTest -j4` | 0 (see note) | `build-04-4b-unfixed.log` |
| 4b: unfixed run | `ctest -R '^TempoMapPanelTest$' --output-on-failure` | **8** | same `FAIL!` line, `Totals: 9 passed, 1 failed` (`test-05-4b-unfixed.log`) |
| 4b: refix | `git apply .../logs/fix.patch` | **0** | |
| 4b: fixed build | `cmake --build build --target zene TempoMapPanelTest -j4` | 0 (see note) | `build-05-4b-fixed.log` |
| 4b: fixed run | `ctest -R '^TempoMapPanelTest$' --output-on-failure` | **0** | `100% tests passed out of 1` (`test-06-4b-fixed.log`) |
| Verify build | `cmake --build build --target zene TempoMapPanelTest -j4` (exit appended into the log) | **0** | `build-06-verify.log`, last line `EXIT=0` |
| Verify run | `ctest -R '^TempoMapPanelTest$' --output-on-failure` (exit appended) | **0** | `test-07-verify.log`, last line `EXIT=0` |
| Gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | `RESULT: PASS`, all eight rows PASS (`gate-2-feature-check.log`; identical earlier run `gate-1-feature-check.log`) |
| GUI harness | `QT_QPA_PLATFORM=offscreen python3 logs/gui-shot-new-p16-244.py <worktree>/build/zene logs/ui` | **0** | `gui-shot-1.log`: 5 PASS lines |

Note on the build rows marked "0 (see note)": those `cmake --build` invocations were started as
background jobs whose command line ended in `echo EXIT=$?`, so the build's own code was not written
into the log. Each log's last line is the `[100%] Built target ...` proof that the build finished, and
the test run immediately after each build either failed on the new case (unfixed builds — a stale or
absent binary cannot fail there) or passed (fixed builds). The same two-target build was re-run once
with the exit code appended into the log (`build-06-verify.log`, `EXIT=0`), so the exact code for this
command is recorded as well.

### Round 2 commands (this review round; logs in `.../runs/new-p16-244.r2/logs/`)

Every one of these writes its exit code into its own log (`EXIT=` as the last line).

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| Build the changed test | `cmake --build build --target TempoMapPanelTest -j4` | **0** | `build-02-shot.log` (the first attempt, `build-01-shot.log`, failed to compile on `QPixmap::save(name, QLatin1String)` — EXIT=2 — and was fixed to a `const char*` format) |
| GREEN with the capture | `cd build/tests && ZENE_SHOT_DIR=<logs>/ui ctest -R '^TempoMapPanelTest$' --output-on-failure` | **0** | `test-01-shot.log`; writes the PNG |
| 4b: patch | `git diff 34b5e30a24 -- src/gui/TempoMapPanel.cpp > .../logs/fix.patch` | **0** | product hunk only, 17 lines |
| 4b: unfix | `git apply -R .../logs/fix.patch` | **0** | |
| 4b: unfixed build | `cmake --build build --target zene TempoMapPanelTest -j4` | **0** | `build-03-4b-unfixed.log` |
| 4b: unfixed run | `cd build/tests && ZENE_SHOT_DIR=<logs>/ui ctest -R '^TempoMapPanelTest$' --output-on-failure` | **8** | `test-02-4b-unfixed.log`: `FAIL! : TempoMapPanelTest::aNegativeTempoIsRefused() '!panel.addEvent(2 * 192, -1)' returned FALSE` |
| 4b: refix | `git apply .../logs/fix.patch` | **0** | |
| 4b: fixed build | `cmake --build build --target zene TempoMapPanelTest -j4` | **0** | `build-04-4b-fixed.log` |
| 4b: fixed run | `cd build/tests && ZENE_SHOT_DIR=<logs>/ui ctest -R '^TempoMapPanelTest$' --output-on-failure` | **0** | `test-03-4b-fixed.log`; rewrites the PNG |
| Plain family run (no `ZENE_SHOT_DIR`, the train's path) | `cd build/tests && ctest -R '^(TempoMapPanelTest\|ControlTempoMapCommandsTest\|TempoMapPersistenceTest\|TempoMapTest\|TapTempoTest\|BrowserTempoKeyGuiTest\|ControlTempoMapPersistence)$' --output-on-failure` | **0** | `test-04-family-plain.log`, 7/7 passed |
| GUI harness (real app) | `QT_QPA_PLATFORM=offscreen python3 <logs>/gui-shot-new-p16-244.py <worktree>/build/zene <logs>/ui` | **0** | `gui-shot-1.log`, 5 PASS lines |
| Gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | `gate-1-feature-check.log`: eight PASS rows, `RESULT: PASS`, last line `EXIT=0` |

### Gates, verbatim

```
feature-check kads-new-p16-244 (base 34b5e30a2, 2 changed files; logs in .../build/feature-check)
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

Re-run on the committed tree (this report included, so "3 changed files"): `gate-3-feature-check-postcommit.log`,
same eight PASS rows, `RESULT: PASS`, `EXIT=0`. Round 2 re-ran it again with the capture in the test
("4 changed files"): `.../runs/new-p16-244.r2/logs/gate-1-feature-check.log`, eight PASS rows,
`RESULT: PASS`, `EXIT=0`.

## GUI proof

Both images sit in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-244.r2/logs/ui/` (this round's
log folder; the second is byte-identical to round 1's copy).

### The refusal itself, captured by the test that drives it (round 2: the artifact review asked for)

`ui/tempo-map-negative-bpm-refused.png` — 682 x 360, 21802 bytes, sha256
`00c18fa8af3cd440303896433b5f3587eb3d51951cc72edba7fa9f1e4f906739`.

It is produced by the regression test itself, not by a separate driver: in
`TempoMapPanelTest::aNegativeTempoIsRefused`, immediately after `panel.addEvent(2 * 192, -1)` returned
false and the map was still one event, the test renders the panel it just drove
(`panel.show()`, `QCoreApplication::processEvents()`, `panel.grab()`) to
`<ZENE_SHOT_DIR>/tempo-map-negative-bpm-refused.png` (`tests/src/gui/TempoMapPanelTest.cpp:256-266`,
path chosen by `refusalShotPath()`, `:72-79`). Without `ZENE_SHOT_DIR` the same code writes into a
`QTemporaryDir` it discards, so the train's plain `ctest` run takes the same path and asserts the same
things (`test-04-family-plain.log`, 7/7 passed).

The image shows the state the test asserted: the summary line carrying the command's refusal
`bpm: -1 is below the minimum 10`, the table still holding its one row (bar 1, 1.1.1, 120 BPM), and
Remove / Ramp to Next still off because no row is selected. A picture of the refusal cannot exist
without the fix: with the product hunk reverted the call returns true and the test fails at that
`QVERIFY` before it reaches the render (`test-02-4b-unfixed.log`).

Command and exit code (recorded in the log, last line `EXIT=0`):

```
cd <worktree>/build/tests && ZENE_SHOT_DIR=<logs>/ui ctest -R '^TempoMapPanelTest$' --output-on-failure
```

### The panel in the real application (the GUI harness, unchanged by this cluster)

`ui/tempo-map-panel-new-p16-244.png` — 703 x 360, 26205 bytes, sha256
`9dbc47ec6bbdddee9ae5b936fbc7a45b8da5c5cd30cf8d6362b7edf62e947f7b` (re-run this round; the file is
byte-identical to round 1's — `sha256sum` of both gives the same hash). The driver
(`logs/gui-shot-new-p16-244.py`, scratch, not committed) starts the real `build/zene` headless over `--control-socket`, stores one mapped event
(`transport.tempo_map_add`, 3/4 at 120 BPM from tick 0), opens the panel with `window.tempo_map` — the
command the Edit > Tempo Map menu item runs, which constructs `gui::TempoMapPanel`
(`src/gui/ControlCommandsShell.cpp:278-287`) — checks `rows == 1` and
`transport.tempo_map_get.event_count == 1`, then captures the panel with
`window.screenshot {"window": "active"}`. It proves the entry point still opens, fills its table and
renders in the shipped application; the refusal above is the picture of the changed behaviour.

Limitation, stated rather than papered over: the control socket has no command that presses a Qt
widget, and no user-facing control passes a negative BPM to `addEvent` (the "Add at playhead" button
passes `0`), so the refusal is driven in-process by the ctest and captured there.

## Self-check

Answers to the five items `submit_check.py` asks, in order:

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
   RED without the fix: `test-01-red.log`, ctest **EXIT=8**,
   `FAIL! : TempoMapPanelTest::aNegativeTempoIsRefused() '!panel.addEvent(2 * 192, -1)' returned FALSE.`
   Step 4b repeated it from the committed test against the reverted product code: `git apply -R
   fix.patch` **EXIT=0**, rebuild **EXIT=0** (`build-04-4b-unfixed.log`), ctest **EXIT=8** with the same
   line (`test-05-4b-unfixed.log`); `git apply fix.patch` **EXIT=0**, rebuild **EXIT=0**
   (`build-05-4b-fixed.log`), ctest **EXIT=0** (`test-06-4b-fixed.log`). `fix.patch` carries only
   `src/gui/TempoMapPanel.cpp`, so the test file was present in every run. Round 2 repeated 4b from the
   test as it now stands (capture included): `git diff 34b5e30a24 -- src/gui/TempoMapPanel.cpp >
   .../r2/logs/fix.patch` **EXIT=0**, `git apply -R` **EXIT=0**, rebuild **EXIT=0**
   (`build-03-4b-unfixed.log`), ctest **EXIT=8** with the same `FAIL!` line
   (`test-02-4b-unfixed.log`); `git apply` **EXIT=0**, rebuild **EXIT=0** (`build-04-4b-fixed.log`),
   ctest **EXIT=0** (`test-03-4b-fixed.log`).
2. **The test is deterministic.** No wall clock, sleeps, threads or process timing. Inputs are fixed
   integers (tick, bpm) and fixed command replies; the seam is the panel's own return value plus
   `transport.tempo_map_get` and the summary label's text, all synchronous on the test thread.
3. **The fix is at the cause and complete.** The cause is the sentinel test at
   `src/gui/TempoMapPanel.cpp:356` (now `:360`). All three paths into `transport.tempo_map_add` from
   this panel were checked (Add at playhead → `addEvent(…, 0)`; the Add... form → the command's own
   schema; `toggleRamp` → a mapped in-range `bpm`), and the sibling argument `tick` keeps its own
   command-side refusal. No other caller of `addEvent` exists outside the tests.
4. **No collateral damage.** `bpm == 0` and every positive `bpm` behave exactly as before (the new
   test asserts both), so old projects and saved maps load and render as they did; no limit or check
   was added, so no caller can newly be refused — the only values whose behaviour changes are negative
   ones, which now get the same typed refusal as `1..9`. Nothing on disk or in the save format changed.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED, and item 1 is
   the run showing the defect was live on this branch before the change.

Also checked, as the brief requires:

- **Realtime**: `addEvent` is GUI-thread code (a button lambda and tests); the diff adds an integer
  comparison. Nothing allocates, frees, locks, waits, logs or emits on the audio path, and no file
  under `src/core/Song*`, `*Record*`, `*Undo*`, `*Transport*`, `Take*` or `AudioEngine*` changed.
- **Undo and commands**: no command was added or changed (`transport.tempo_map_add` untouched), so the
  commands snapshot canary and the reversibility table are unchanged; one `addEvent` is still one
  `transport.tempo_map_add`, i.e. one undo step, and a refused call writes nothing at all.
- **Registration**: no new file — `src/gui/TempoMapPanel.cpp` is already in `tests/fork-sources.txt`
  (`:2467`), `include/TempoMapPanel.h` (`:1484`), and `tests/src/gui/TempoMapPanelTest.cpp` is already
  registered in `tests/CMakeLists.txt:1579` and `tests/all-sources.txt`. Neither list changed.
- **GUI proof of the changed behaviour**: the artifact is rendered by the regression test itself
  (`tests/src/gui/TempoMapPanelTest.cpp:256-266`), one statement after the refused `addEvent` and its
  state assertions, so it can only show the state those assertions just proved; its sha256 and the
  command are in **GUI proof**. The socket harness run (`gui-shot-1.log`, EXIT=0) separately shows the
  panel still opens in the real application and lists the map's event.

## Other findings

- The control socket's `window.screenshot` can only target the main window or `QApplication::activeWindow()`
  (`src/gui/ControlCommandsShell.cpp:413-418`), so a child dialog such as the tempo map panel cannot be
  named directly from a socket driver; that is why the refusal's picture is taken by the test that
  drives the call. A "press this widget" command would be a new control command, which a bug fix must
  not add.
- `src/gui/TempoMapPanel.cpp` shows a tempo cell as "-" for an event without a tempo (`cell()` at
  `:57`) while the summary counts events only; cosmetic, unrelated to this defect, left alone.
