FALSE-POSITIVE

# cluster new-p23-47 - "insertJson's ping-state table has duplicate `measuring` entries, so a failed measurement reports `done`"

Branch `bugs/qwen-new-p23-47` (base `34b5e30a2`, the tip of `050/m0-train-56`). No product file changed; the only
commit is this report. The finding assumes a four-state `Idle/Measuring/Done/Failed` enum. The enum has **five**
enumerators, the table has **five** entries, and index 4 is `"failed"`. A failed measurement reports `"failed"`, which
I drove through the real control socket on the unmodified product (`probe-1.log`).

## Evidence

1. **The enum**: `include/HardwareInsert.h:76`
   `enum class PingState : int { Idle, Requested, Waiting, Done, Failed };` - unnumbered, so Idle=0, Requested=1,
   Waiting=2, Done=3, Failed=4.
2. **The table and its one read site**: `src/core/ControlHardwareIoSupport.cpp:93`
   `static const char* const states[] = {"idle", "measuring", "measuring", "done", "failed"};` is read at
   `src/core/ControlHardwareIoSupport.cpp:98` as `states[static_cast<int>(insert.pingState())]`. Five entries for five
   states: Idle->idle, Requested->measuring, Waiting->measuring, Done->done, **Failed->failed**. The two `"measuring"`
   entries are the two in-flight states (the request that has not gone out yet, and the click that is out and
   listening), not a duplicated slot. `states[...]` is read nowhere else (`multi_grep` over the tree).
3. **Failed is a real state and it keeps its slot**: `src/core/HardwareInsert.cpp:355-368` (`failPing`) stores
   `PingState::Failed` with a compare-and-swap at `:363` once `PingTimeoutSeconds` (2 s, `include/HardwareInsert.h:96`)
   of audio heard nothing; the state rides the low 3 bits of the same word `pingState()` decodes
   (`include/HardwareInsert.h:119`, `:148`, `:157-160`). The finding's symptom ("Failed reports done") cannot occur
   with a five-entry table indexed by a 0..4 enum.
4. **The collapse of Requested and Waiting into `"measuring"` is the intended wire contract**, pinned by the
   product's own integration test: `tests/control-hardware-io.py:105` requires `ping == "measuring"` immediately after
   `mixer.hardware_insert_ping`, `:108` requires `"done"` once the round trip is measured, and `:90` waits for either
   `"done"` or `"failed"`. So the table's four observable strings for five internal states are deliberate.
5. **Both reply paths use that one function**, so there is no second mapping to fix:
   `src/core/ControlCommandsHardwareInsert.cpp:98` (`insertReply`, returned by `mixer.hardware_insert` and by
   `mixer.hardware_insert_ping` at `:151`) and `src/core/ControlCommandsHardwareIo.cpp:225` (`channelJson`, the insert
   field of `mixer.hardware_get`).
6. **Live proof on the unmodified product** (`probe-1.log`, EXIT 0). A scratch driver (`$TMPDIR`, deleted afterwards)
   started `build/zene` through the repository harness (`tests/control_socket_harness.py`, the Dummy device with four
   outputs and the loopback cable on 3/4, the `tests/control-hardware-io.py` environment), enabled an insert whose send
   is **1/2**, where the cable cannot hear it, and read `mixer.hardware_get`:
   - `ping right after the request: 'measuring'` (Requested, index 1),
   - `ping once the measurement settled: 'failed' (measured=-1)`.
   The failure path reports `"failed"`, exactly what the finding says never happens.
7. **History rules out ALREADY-FIXED**: the enum and the table were introduced together in `009f591b27` with five
   states and five entries -
   `git show 009f591b27:include/HardwareInsert.h | sed -n '/enum class PingState/p'` prints the five-state line, the
   same command on `009f591b27:src/core/ControlHardwareIoSupport.cpp` prints the five-entry table, and
   `git log -S'enum class PingState' -- include/HardwareInsert.h` lists that one commit only. A four-state enum never
   existed on this branch.

The finding's suggested patch (`{"idle", "measuring", "done", "failed"}`) would itself be a regression under this enum:
Waiting(2) would report `"done"`, Done(3) `"failed"`, and Failed(4) would index one past the array. Not applied.

## Commands run

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-47.r1/logs/`; exit codes are copied from the logs.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| list the family | `cd build/tests && ctest -N -R 'HardwareIo|HardwareOutputBus'` | 0 | `test-0-list.log` |
| family, first run | `cd build/tests && ctest -R '^(HardwareIoTest|HardwareOutputBusTest|ControlHardwareIo)$' --output-on-failure` | 8 | `test-1.log` - `ControlHardwareIo` **Passed** (4.65 s); `HardwareIoTest` and `HardwareOutputBusTest` "Not Run" because their executables were not built |
| build them | `cmake --build build --target HardwareIoTest HardwareOutputBusTest -j4` | 0 | `build-1.log` |
| family, rebuilt | same `ctest -R` line as above | 0 | `test-2.log` - `100% tests passed out of 3` |
| live probe | `cd tests && QT_QPA_PLATFORM=offscreen python3 $TMPDIR/ping-failed-probe.py build/zene` | 0 | `probe-1.log` |
| gates, before the commit | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` - `RESULT: PASS`, every gate `PASS`, 0 changed files at that point |
| gates, on the commit | the same `feature_check.py` line, after this report's commit | 0 | `gates-2.log` - `RESULT: PASS`, every gate `PASS`, 1 changed file (this report); complexity and file-length "no new item in your files" |
| pre-submit check | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p23-47` | 0 | `submit-1.log` - `RESULT: PASS - submit`, no FAIL |

No `fix.patch` revert was run: no product file changed, so there is nothing to revert. No regression test was added,
because the verdict is FALSE-POSITIVE; step 6 of the procedure and the proof schema ask for a `code-reference` instead,
and `ControlHardwareIo` (which pins the two in-flight/measured strings) already passes.

## Files committed

- `docs/qwen-fixes-2026-10/cluster-new-p23-47.md` (this report). No product file, no test, no registration or list
  file, and no command, schema or gate changed.

## Self-check

- **Does a new test fail with the product change reverted and pass with it?** Not applicable: no product file changed
  and no test was added (FALSE-POSITIVE). The behaviour the finding calls broken is shown working by `probe-1.log`
  (EXIT 0: `'measuring'` then `'failed'`) and by the existing `ControlHardwareIo` ctest
  (`test-2.log`, 3/3 passed, EXIT 0).
- **Is the test deterministic?** No test was added. The probe used no injected clock: it polls `mixer.hardware_get`
  every 100 ms up to 20 s for the product's own 2-second audio-time ping timeout. It is evidence, not a regression
  test, and its result (`'failed'`, `measured=-1`) does not depend on a race: `HardwareInsert::failPing` runs on the
  audio thread and the reply reads the same atomic word.
- **Is the fix at the cause and complete?** No fix. I checked every path that reads the table or produces the `ping`
  field: the single `states[...]` read (`ControlHardwareIoSupport.cpp:98`), both callers of `insertJson`
  (`ControlCommandsHardwareInsert.cpp:98,151`, `ControlCommandsHardwareIo.cpp:225`), and the UI side, which has no
  mapping of its own (`src/gui` contains no ping-state table; the menu item only sends the command). Command siblings
  in `ControlCommandsHardwareInsert.cpp` (`mixer.hardware_insert`, `mixer.hardware_insert_ping`,
  `mixer.hardware_insert_cancel`) all go through `insertJson` and are unaffected.
- **No collateral damage:** nothing in the product changed, so old projects, saved data, undo steps and realtime
  constraints are untouched. No control command, no schema, no gate was added or changed.
- **FALSE-POSITIVE evidence:** `include/HardwareInsert.h:76` (five enumerators), `ControlHardwareIoSupport.cpp:93`
  (five entries) and `:98` (the read), `HardwareInsert.cpp:363` (Failed is stored), `tests/control-hardware-io.py:105`
  and `:108` (the intended strings), `probe-1.log` (`'measuring'` then `'failed'` from the live binary), and the
  history check in item 7.

## Other findings

- The finding's premise would be worth correcting at the source: the patrol read five table entries as if they indexed
  a four-state enum and then derived an off-by-one that does not exist. `include/ControlHardwareIoSupport.h:88` calls
  the field "ping state" without listing the four wire values; a one-line comment there would make the next reader
  check the enum before "fixing" the duplicate. Not changed here, because that is outside this finding's behaviour.
