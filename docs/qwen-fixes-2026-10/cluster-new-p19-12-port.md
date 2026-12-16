ALREADY-FIXED

# Cluster new-p19-12-port — remote knob outputs can send MIDI channel-mode messages

## Verdict: ALREADY-FIXED on this branch; the remaining p19-12 port delta is completed here

This is the port of cluster new-p19-12 (`f80147e689`, "keep the eight remote knob
CCs below the channel-mode range"). Its behaviour fix is already on this branch
through the independent duplicate fix `24b035c650` (cluster new-p18-89):

- `git merge-base --is-ancestor 24b035c650… HEAD` — EXIT 0 (this session).
- `git merge-base --is-ancestor f80147e689… HEAD` — EXIT 1 (this session): the
  p19-12 commit itself never merged; its effect did, via p18-89.

Round 2 closed this report-only and was sent back ("proof fits the claim: no
artifact shows a test naming a test file this branch added or changed"). This
round completes the port delta on this branch instead:

- `tests/src/core/MidiSurfaceInputTest.cpp` (existing ctest target, so no new
  target / CMake reconfigure is needed) now also carries the assertions from
  `f80147e689`'s `RemoteControlsTest.cpp` that the pre-existing slot lacked
  (details under "Regression test" below).
- `include/RemoteControls.h:63` gains f80147e689's missing
  `static_assert(MaxFirstCc + Knobs <= 120, …)`, completing its header delta.

## Code evidence (current tree, this session)

- `include/RemoteControls.h:56-63` — `Knobs = 8`, `LastOrdinaryCc = 119`,
  `MaxFirstCc = LastOrdinaryCc - (Knobs - 1)` = 112, plus the new
  `static_assert` at `:63`: CC 120-127 are MIDI's channel-mode messages, so a
  knob page ends at CC 119 (112 + 7).
- `src/core/RemoteControls.cpp:94` — the sole writer of the page base (besides
  the safe default `m_firstCc = 16` at `include/RemoteControls.h:92`):
  `remote->m_firstCc = std::clamp(firstCc, 0, MaxFirstCc);`
- `src/core/RemoteControls.cpp:163-174` — the **output** path named in the
  finding, `sendPage()`, sends `m_firstCc + knob` for `knob` 0..7 as
  `MidiControlChange`. With the clamp above the highest CC it can emit is
  112 + 7 = 119, never 120 (All Sound Off) … 127 (Poly Mode On). `sendPage`
  is called only from `setTarget` (`:109`) and `setPage` (`:136`), both
  reading the same member.
- `src/core/RemoteControls.cpp:152-161` — the mirror input path, `decode()`,
  reads the same clamped `m_firstCc`, so a channel-mode CC is not decoded as
  a knob turn either.
- `src/core/ControlCommandsRemote.cpp:112` — the `remote.connect` schema is
  `integerProperty(0, RemoteControls::MaxFirstCc)`, so the command refuses
  `first_cc` 113..127 with `invalid_args` before the handler (`:49-55`, the
  sole caller of `RemoteControls::connect`) runs; the description at
  `:104-109` states "0 to 112: the page ends at CC 119, because 120-127 are
  the channel-mode messages".
- Sibling surfaces checked: `sendPage` is the only knob-feedback output site
  and `m_firstCc` has no other writer. Sibling commands in
  `ControlCommandsRemote.cpp` — `remote.disconnect` (no `first_cc`),
  `remote.target` (target/follow only, then `sendPage` with the clamped
  base), `remote.page` (page index only), `remote.state` (reports the
  clamped `first_cc`) — none carries its own CC range.

## Regression test (changed on this branch)

`tests/src/core/MidiSurfaceInputTest.cpp:133-194`
`remoteKnobsStayOffTheChannelModeControllers`, extended this round with the
`f80147e689` `RemoteControlsTest.cpp` assertions that were missing. In order:

- **Exhaustive refusal (new):** loop `firstCc = MaxFirstCc + 1 … 120`, i.e.
  *every* `first_cc` 113..120, is `InvalidArgs` (`:139-143`), plus 127 (`:144-145`)
  and the pre-existing −1, with nothing connected (`instance() == nullptr`).
  113 is included because 113 + 7 = 120 already puts the eighth knob on
  All Sound Off.
- Highest valid page 112 accepted/reported (`:152-154`); default 16 and
  mid-range 20 unchanged (`:173-175`); reconfiguring works.
- **Refused reconnect (new):** after the working 112 page is established,
  `remote.connect first_cc 120` is `InvalidArgs` and `first_cc` is still 112
  (`:155-158`) — the schema refuses before the handler, so the working knobs
  are not torn down.
- **Direct `processInEvent`/`eventsIn()` (new):** on the 112 page, a raw
  `MidiControlChange` CC 120 leaves `eventsIn()` unchanged and CC 119
  increments it by one (`:162-169`), called directly on the MIDI-thread seam
  with no drain/timer/wait (the counter increments synchronously in
  `processInEvent`, `include/MidiSurfaceInput.h:69-75`).
- **Low bound (new):** `remote.connect first_cc 0` succeeds and reports 0
  (`:170-172`).
- Direct C++ path (pre-existing, kept): `RemoteControls::connect(…, 120|127)`
  clamps to 112, 112/20 unchanged, −5 clamps to 0 (`:176-181`) — this clamp
  is what bounds the `sendPage()` output range.
- Input boundary via `drainPending()` (pre-existing, kept): CC 112 = knob 0,
  CC 119 = knob 7, CC 120/123/127 ignored (`:184-193`).

## Test matrix

| Path | Evidence |
| --- | --- |
| normal | `first_cc` 0 (low bound, new), 16 (default), 20 and 112 accepted unchanged (`MidiSurfaceInputTest.cpp:152-154,170-175`); `DeviceCopyTest`/`DevicePanelTest` (their `remote.connect first_cc 20` cases) pass |
| failure | every `first_cc` 113..120 (exhaustive, new) plus 127 and −1 → `InvalidArgs`, nothing connected (`:139-149`) |
| exhaustion | boundary page 112..119 is the maximum: 112 accepted, 119 is the last knob, 120 refused (`:152-154,166-168`) |
| reconfiguration | refused reconnect at 120 leaves the working 112 page untouched (new, `:155-158`); then 0, default 16 and 20 reconnects reconfigure (`:170-175`) |
| audio thread | no runtime code added on any realtime path: the test additions only drive `processInEvent`/`eventsIn()` synchronously; the product addition is a compile-time `static_assert` in the header. The ancestral bound is a constant plus one `std::clamp` in `connect()` on the UI thread; no allocation, lock, wait or log added |
| supported platforms | `static_assert` and `std::clamp` are plain C++20; no Qt-6-only API. Verified on this Linux/Qt 6.12 box only; no Qt 5/MSVC/macOS run claimed |

## Commands and exit codes (copied from the logs)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p19-12-port.r3/logs`.
Builds `-j4`; ctest run from `build/tests`; no piped exit codes.

| # | Command | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `git merge-base --is-ancestor 24b035c650… HEAD` / `… f80147e689… HEAD` | 0 / 1 | session output |
| 2 | `cmake --build build --target MidiSurfaceInputTest -j4` (test + header edited) | 0 | `build-1-green.log` |
| 3 | `ctest -R '^MidiSurfaceInputTest$' --output-on-failure` | 0 | `test-1-green.log` (1/1 passed) |
| 4 | RED probe: temporarily revert the ancestral clamp (`127 - Knobs + 1`) and schema (`integerProperty(0, 120)`); `git diff -- src/core/RemoteControls.cpp src/core/ControlCommandsRemote.cpp > probe-revert.patch` | 0 | `probe-revert.patch` |
| 5 | `cmake --build build --target MidiSurfaceInputTest -j4` (probe applied) | 0 | `build-2-red.log` |
| 6 | `ctest -R '^MidiSurfaceInputTest$' --output-on-failure` (probe applied) | **8** | `test-2-red.log` — `FAIL! remoteKnobsStayOffTheChannelModeControllers … Actual (errorKind): 0 Expected (InvalidArgs): 3 Loc: MidiSurfaceInputTest.cpp(141)` (first exhaustive-loop value, 113, wrongly accepted) |
| 7 | `git apply -R probe-revert.patch` | 0 | `git status` afterwards shows only `include/RemoteControls.h` and the test file modified |
| 8 | `git diff -- include/RemoteControls.h > fix.patch` (the product file changed this round) | 0 | `fix.patch` (the `static_assert` line) |
| 9 | `cmake --build build --target zene MidiSurfaceInputTest DeviceCopyTest -j4` (restored; header changed, so includers rebuilt) | 0 | `build-3-green.log` |
| 10 | `ctest -R '^MidiSurfaceInputTest$' --output-on-failure` (restored) | 0 | `test-3-green.log` |
| 11 | `ctest -R '^(MidiSurfaceInputTest\|DeviceCopyTest)$' --output-on-failure` | 0 | `test-4-family.log` (2/2 passed) |
| 12 | `cmake --build build --target DevicePanelTest -j4` + `ctest -R '^DevicePanelTest$' --output-on-failure` | 0 / 0 | `build-5-devicepanel.log`, `test-5-devicepanel.log` |
| 13 | `python3 …/qwen/feature_check.py <worktree>` (pre-commit) | 0 | `gate-1-pre.log` (8 PASS, `RESULT: PASS`) |

Note on rows 4-6 vs row 8: the runtime RED proof reverts the ancestral
clamp/schema hunks (the behaviour-bearing product change, landed by
`24b035c650`), exactly as the round-3 diagnostic prescribes. The only product
hunk added this round is the header `static_assert` (row 8), a compile-time
invariant — reverting it alone cannot change a runtime test outcome, and no
such claim is made for it.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with
  it (exit codes).** With the clamp/schema reverted to the pre-fix 120 bound
  (row 4, EXIT 0), rebuilt (row 5, EXIT 0), the branch-changed
  `MidiSurfaceInputTest` FAILS with EXIT 8 at the new exhaustive loop
  (`MidiSurfaceInputTest.cpp(141)`, row 6). Restored with
  `git apply -R probe-revert.patch` (EXIT 0, row 7), rebuilt including
  `zene` (row 9, EXIT 0), the same test PASSes (EXIT 0, row 10) and the
  family passes (EXIT 0, rows 11-12).
- **The test is deterministic: no wall-clock timing, sleeps or races.** All
  inputs are injected literals (`first_cc` 113..120, 127, −1, 112, 120, 0, 16,
  20; CCs 119/120). The new direct checks read `eventsIn()` after calling
  `processInEvent` synchronously (`:162-169`); the kept checks use the
  synchronous `drainPending()` seam (`include/MidiSurfaceInput.h:103`)
  instead of the 15 ms timer. Engine is `Engine::init(true)` torn down by
  `EngineForOneSlot` on every exit path.
- **The fix is at the cause and complete: every caller and sibling was
  checked.** The cause was the page-base bound, duplicated at the schema and
  the clamp; both read `RemoteControls::MaxFirstCc`
  (`RemoteControls.h:62`), now also guarded by the `static_assert` at `:63`.
  Sole writer of `m_firstCc` is `connect()` (`RemoteControls.cpp:94`, default
  16 at `RemoteControls.h:92`); sole caller is `remoteConnect`
  (`ControlCommandsRemote.cpp:49-55`). Output (`sendPage`, `:163-174`),
  input (`decode`, `:152-161`) and `state` (`:191`) all read that member.
  Sibling commands `remote.disconnect` / `remote.target` / `remote.page` /
  `remote.state` carry no CC range and are consistent (see Code evidence).
- **No collateral damage.** The only product change this round is a
  `static_assert` that already holds (112 + 8 ≤ 120): no runtime behaviour,
  saved data, command id, schema or reversibility class changes, so old
  projects load exactly as before (`first_cc` is session state, never saved).
  The ancestral bound refuses/clamps only `first_cc` ≥ 113, each of which
  puts a knob on CC ≥ 120; 0..112 and the default 16 are unchanged (asserted,
  family PASS). Header includers `zene`, `DeviceCopyTest` and
  `DevicePanelTest` were rebuilt and pass (rows 9-12).
- **ALREADY-FIXED evidence.** `include/RemoteControls.h:56-63`,
  `src/core/RemoteControls.cpp:94` (clamp), `:163-174` (output bounded by the
  clamped base, max CC 119), `:157` (input),
  `src/core/ControlCommandsRemote.cpp:112` (schema bound), ancestry of
  `24b035c650` (EXIT 0, row 1), and the branch-changed regression test at
  `tests/src/core/MidiSurfaceInputTest.cpp:133-194` — including the newly
  ported exhaustive 113..120 refusal (`:139-143`), low bound 0 (`:170-172`),
  refused reconnect (`:155-158`) and direct `eventsIn()` checks (`:162-169`).

## Other findings

- `MidiController` feedback (`src/core/midi/MidiController.cpp:224-239`)
  sends back the single user-bound input controller of a saved project
  control. That is a different feature from the eight-knob remote page in
  this finding (the CC is chosen per-control in projects/MIDI-learn, not
  derived from a page base), was not part of new-p19-12, and is left alone
  here.
