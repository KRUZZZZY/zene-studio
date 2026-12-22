FIXED

# Cluster new-p14-406-port — the recorder's progress query walked the block list the capture thread appends to

## The finding

From Luna's patrol, ported (`new-p14-406.r1/brief.md`):

> BUG 5: Reading recorder progress during capture races with buffer writes
> where: `src/core/audio/AudioSampleRecorder.cpp:59-66`
> what: `framesRecorded()` iterates `m_buffers` without synchronization while `writeBuffer()`
> appends to it. The public progress query can race with the recording thread and observe
> invalidated container state.

## Decision: REAL

The code on this branch is the shape the finding names — nothing about it was fixed here.

| Where | Line at `HEAD` (`23cd3568d9`) | What it does |
|---|---|---|
| `src/core/audio/AudioSampleRecorder.cpp:61-79` | `framesRecorded()` | sums `m_buffers` with `for (const auto& buffer : m_buffers)` (`:64`) — a walk of the `QList` |
| `src/core/audio/AudioSampleRecorder.cpp:136-143` | `writeBuffer()` | ends in `m_buffers.push_back( qMakePair( buf, _frames ) )` (`:142`) |
| `include/AudioSampleRecorder.h:48-50` | declaration | `f_cnt_t framesRecorded() const;` — the progress accessor, called during capture |

`writeBuffer()` is the capture side of the class (`AudioDevice`'s capture contract; the same
`writeBuffer` shape `SampleRecordHandle` uses, `src/core/SampleRecordHandle.cpp:402-414`), and
`framesRecorded()` is the query a UI or a status command polls while a take runs. A `QList`
`push_back` reallocates the container, so an unlocked walk concurrent with it reads storage that
may already have been freed: the count can be wrong and the walk can fault. It also cost one
traversal per poll, so a 1 Hz UI poll over a 20-minute take walked ~57 000 blocks.

Reachability, stated rather than hidden: nothing in `src/` constructs `AudioSampleRecorder` today
(`docs/CLIP-CAPTURE-DESIGN.md:154-155`, "a third, unwired path: … has no caller outside its own
translation unit"; cluster new-p10-505's report says the same at its `:41`). So this is a latent
defect in a product class whose accessor exists precisely to be polled during capture, not a
user-visible crash on this tip. The contract is the defect, and it is cheap to make safe — the
previous lane (`bugs/qwen-new-p14-406`, commit `9ec6796fd3`) fixed the same code, and it is not an
ancestor of this branch (`git merge-base --is-ancestor 9ec6796fd3 HEAD` → EXIT=1), so the port is
what this lane owes.

## Test matrix (before editing)

| Path | How it is exercised | Slot |
|---|---|---|
| normal | real blocks through `writeBuffer()`, total after each | `theTotalFollowsTheBlocksThatAreAppended`, and the pre-existing `aTakeThatFitsIsCopiedAtTheRightOffsets` |
| empty / no blocks | an empty take reports 0 | first assertion of `theTotalFollowsTheBlocksThatAreAppended` |
| exhaustion | total driven past `f_cnt_t`'s range, must saturate not wrap | `framesRecordedSaturatesInsteadOfWrapping` |
| reconfiguration | every captured block dropped under a count a caller already read: the count must not change — the no-thread form of "the query does not read the container the writer mutates" | `thePublishedTotalDoesNotWalkTheBlockList` |
| audio thread | the publish is one relaxed load plus a release compare-exchange on `std::atomic<std::uint64_t>`: no allocation, no lock, no wait, no log. `TrackRecorder` already publishes its frame counts the same way on its audio path (`include/TrackRecorder.h:196`, `:416-422`) | — |
| platforms | `<atomic>` and `std::atomic<f_cnt_t>` only; no Qt API added, nothing Qt-6-only; no `static_assert` on lock-free-ness, so a 32-bit target stays correct through libatomic | — |

No wall-clock timing, no sleeps, no threads: every slot is single-threaded and deterministic, and
the two red slots fail on assertions rather than on a build error.

Prerequisites confirmed before editing: the target `AudioSampleRecorderTest` is registered in
`tests/CMakeLists.txt` (cluster new-p10-505 block) and the file is in `tests/fork-sources.txt:4148`;
the binary did not exist yet and was built here.

## The fix (at the cause)

1. **`include/AudioSampleRecorder.h:79`** — `std::atomic<f_cnt_t> m_framesRecorded;` beside the
   block list, plus `<atomic>` (`:31`). The member holds the running total, saturated at the
   largest count `f_cnt_t` can name.
2. **`src/core/audio/AudioSampleRecorder.cpp:75-81`** — `framesRecorded()` is one acquire load of
   that total. It no longer touches `m_buffers`.
3. **`src/core/audio/AudioSampleRecorder.cpp:41-46`** — `saturatingAdd()`, a four-line helper
   (CCN 2) that keeps the publish saturation the branch already had, so a take longer than
   `f_cnt_t` can name still reports the maximum instead of wrapping.
4. **`src/core/audio/AudioSampleRecorder.cpp:148-159`** — `writeBuffer()` appends the block, then
   publishes the new total with a release compare-exchange; the reader's acquire pairs with it, so
   a reader that sees N frames knows the blocks behind them were appended.
5. **`include/AudioSampleRecorder.h:49-56`, `:70-78`** — the declarations document the new contract:
   the progress query may be polled from any thread during capture, and `createSampleBuffer()`
   reads the block list, so it belongs on the take's stop path.

Completeness — every caller and sibling checked:

- `framesRecorded()`, `writeBuffer()`, `createSampleBuffer()` and the class itself have **no**
  caller in `src/` (grep of the whole tree: only `include/AudioSampleRecorder.h`, its `.cpp`, the
  test, docs and the two registration lists). There is no second progress accessor on the class
  and no sibling command to keep consistent; `ControlRecordingSupport.cpp:206` and
  `ControlCommandsSessionAudioRecord.cpp:105-107` read `TrackRecorder::framesRecorded` and
  `SessionAudioRecorder::framesRecorded`, which were already atomic and are untouched.
- `createSampleBuffer()` and the block storage are byte-identical to `HEAD`; only its doc comment
  gained the stop-path sentence. The class's saturation behaviour is unchanged.
- `m_buffers` stays a `QList` and the destructor's `delete[]` loop is untouched: no save format,
  no project data, no command, no undo path is involved.
- Nothing new runs on the audio thread that allocates, frees, locks, waits or logs. `writeBuffer`'s
  pre-existing `new SampleFrame[_frames]` is unchanged and belongs to another lane (see Other
  findings); the fix adds two atomic operations around it.

## The regression tests

`tests/src/core/AudioSampleRecorderTest.cpp` (same file as the area's existing tests):

- **`thePublishedTotalDoesNotWalkTheBlockList`** (new) — two real `writeBuffer()` blocks, the total
  reads 5, then every captured block is freed and the list emptied, and the total still reads 5.
  Pre-fix it reads 0, because the query is the list. This is the no-thread form of the race: if the
  count does not depend on the container, no reader of it can race the writer of the container.
- **`framesRecordedSaturatesInsteadOfWrapping`** (the cluster new-p10-505 slot, re-driven) — the
  assertion is unchanged (a total past `f_cnt_t`'s range is the largest nameable count, never a
  wrapped small one), but it now drives the publish path `writeBuffer()` really runs instead of
  seeding the block list, because the query no longer reads the list. Its preset goes through
  `m_framesRecorded`, guarded by the `PublishesFrameCount` concept, so **one source builds against
  the pre-fix product and the slot fails with its own message** rather than the suite failing to
  compile. A plain non-saturating publish would wrap the last frame to 0 and fail it.
- **`theTotalFollowsTheBlocksThatAreAppended`** (new) — the normal path on both products: 0, then
  2, then 5, and a second read is the same value.
- The two other p10-505 slots (`aTotalTheDestinationCannotHoldIsRefusedWithoutThrowing`,
  `aTakeThatFitsIsCopiedAtTheRightOffsets`) are untouched and still pass.

A concurrency slot is deliberately absent: a second thread polling the pre-fix query can pass in
the window such a test has, which is what the brief forbids. The two red slots pin the property
that makes the concurrent case safe, and they are decidable without timing.

## Commands and results

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-406-port.r2/logs/`. `ctest` ran from
`build/tests`. Every exit code below is the command's own, unpiped.

### RED — the new test against the untouched product

| # | Command | Log | EXIT |
|---|---|---|---|
| 1 | `cmake --build build --target AudioSampleRecorderTest -j4` | `build-1-red.log` | 0 (`error:` lines: 0) |
| 2 | `ctest -R '^AudioSampleRecorderTest$' --output-on-failure` | `test-1-red.log` | **8** |

`test-1-red.log`:

```
FAIL!  : AudioSampleRecorderTest::framesRecordedSaturatesInsteadOfWrapping() 'preSetPublishedCount( recorder, largest - 2 )' returned FALSE. (the recorder publishes no frame count: framesRecorded() would have to walk the
FAIL!  : AudioSampleRecorderTest::thePublishedTotalDoesNotWalkTheBlockList() Compared values are not the same
   Actual   (recorder.framesRecorded()): 0
   Expected (f_cnt_t( 5 ))             : 5
Totals: 5 passed, 2 failed, 0 skipped, 0 blacklisted, 522ms
0% tests passed, 1 tests failed out of 1
```

### GREEN — the fix in

| # | Command | Log | EXIT |
|---|---|---|---|
| 3 | `cmake --build build --target zene AudioSampleRecorderTest -j4` | `build-2-green.log` | 0 (`error:` lines: 0, `warning:` lines: 0) |
| 4 | `ctest -R '^AudioSampleRecorderTest$' --output-on-failure` | `test-2-green.log` | 0 (`100% tests passed out of 1`) |
| 5 | `cmake --build build --target MultiTrackRecorderTest SessionAudioRecorderTest RecordingRealtimeTest -j4` | `build-3-family.log` | 0 |
| 6 | `ctest -R '^(AudioSampleRecorderTest\|MultiTrackRecorderTest\|SessionAudioRecorderTest\|RecordingRealtimeTest)$' --output-on-failure` | `test-3-family.log` | 0 (4 of 4 passed) |
| 7 | `./AudioSampleRecorderTest` | `test-6-binary.log` | 0 (`Totals: 7 passed, 0 failed`) |

`test-3-family.log`: `1/4 MultiTrackRecorderTest Passed 0.23`, `2/4 RecordingRealtimeTest Passed
12.30`, `3/4 AudioSampleRecorderTest Passed 0.57`, `4/4 SessionAudioRecorderTest Passed 0.08`,
`100% tests passed out of 4`.

The header changed, so every target that includes it was rebuilt: only
`src/core/audio/AudioSampleRecorder.cpp` and the test include it, and `zene` relinks the object.

### 4b — the test catches the bug

| # | Command | Log / output | EXIT |
|---|---|---|---|
| 8 | `git diff -- include/AudioSampleRecorder.h src/core/audio/AudioSampleRecorder.cpp > $LOG/fix.patch` | 115 lines | `DIFF_EXIT=0` |
| 9 | `git apply -R $LOG/fix.patch` | — | `REVERT_EXIT=0` |
| 10 | `cmake --build build --target AudioSampleRecorderTest -j4` | `build-4-reverted.log` | 0 |
| 11 | `ctest -R '^AudioSampleRecorderTest$' --output-on-failure` | `test-4-red-reverted.log` | **8** |
| 12 | `git apply $LOG/fix.patch` | — | `REAPPLY_EXIT=0` |
| 13 | `cmake --build build --target zene AudioSampleRecorderTest -j4` | `build-5-reapplied.log` | 0 |
| 14 | `ctest -R '^AudioSampleRecorderTest$' --output-on-failure` | `test-5-green-reapplied.log` | 0 |

`test-4-red-reverted.log` is the same two failures as run 2 (`5 passed, 2 failed`), so the product
hunks alone decide the result.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` **could not
run in this lane**: `gates-1.log` and `gates-2-final.log`, both `EXIT=1`:

```
bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2' is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12).
  File "/home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py", line 60, in base_listings
    subprocess.run(["git", "-C", str(tree), "checkout", "-q", "--detach", base], check=True)
subprocess.CalledProcessError: Command '[...]' returned non-zero exit status 97.
```

Two environment gaps, both pre-existing and neither in this change: the branch base
`23cd3568d9` has no cached ratchet baseline (its `gate-baselines/<base>.json` is absent), and the
cache directory is read-only from a lane. Measured, not assumed:

```
$ touch ~/.local/share/zene-bunny-fix/qwen/gate-baselines/.write-probe
touch: cannot touch '.../gate-baselines/.write-probe': Read-only file system
$ mount | grep zene-bunny-fix
/dev/nvme0n1p2 on /home/kruzzzzy/.local/share/zene-bunny-fix type btrfs (ro,...)
```

so `base_listings()` can neither check out the base commit (the lane git shim denies
`checkout --detach`) nor write the entry it would have measured. The script therefore stops before
it prints a table. `submit_check.py` reports exactly that as its one FAIL (`submit-check-1.log`),
and it is the only item in this report left open.

Run by hand, same commands and cwd, one log each:

| Gate | Command | Log | EXIT |
|---|---|---|---|
| fork-sources | `bash tests/fork-sources-gate.sh` | `gate-fork-sources.log` | 0 — `PASS: every tracked source in scope is registered (2818 fork-NEW, 1214 inherited, 49 tooling)` |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | `gate-all-sources-reproduce.log` | 0 — `REPRODUCES: the entry list in all-sources.txt is the recipe's own output` |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | `gate-no-upstream-regression.log` | 0 — `PASS: every change to upstream-inherited code … is declared` |
| check-namespace | `tests/scripted/check-namespace` | `gate-check-namespace.log` | 0 — `0 errors.` |
| no-tautology | `bash tests/no-tautology-gate.sh` | `gate-no-tautology.log` | 0 — `PASS: every registered test file has test slots and real assertions` |
| doc-figures | `python3 tests/doc-figures-gate.py` | `gate-doc-figures.log` | 0 — `RESULT: PASS` |
| complexity | `bash tests/complexity-gate.sh --check` | `gate-complexity.log` | 2 — `complexity-gate: lizard is not installed` (0 `REGRESSION` lines; none names a changed file) |
| file-length | `bash tests/file-length-gate.sh --check` | `gate-file-length.log` | 0 — 0 `REGRESSION` lines |

The six simple rows are the same ones the script ran before it stopped: its own logs under
`build/feature-check/` hold the same PASS lines (`fork-sources.log`, `all-sources-reproduce.log`,
`no-upstream-regression.log`, `check-namespace.log`, `no-tautology.log`, `doc-figures.log`).

Both ratchet rows read **"no new item in your files"**, which is what the script's rule computes:
it fails a ratchet only on an item whose file this branch changed, and neither gate names
`include/AudioSampleRecorder.h`, `src/core/audio/AudioSampleRecorder.cpp`,
`tests/src/core/AudioSampleRecorderTest.cpp` or `tests/upstream-modifications.txt`. The
complexity row is vacuous here because `lizard` is missing (`pip install lizard` is not available
in this lane), so the manual check stands in its place: the one new function,
`saturatingAdd` (`AudioSampleRecorder.cpp:41-46`), has CCN 2, `writeBuffer` goes from CCN 3 to 4,
and the new file lengths are 163 (`AudioSampleRecorder.cpp`) and 85
(`AudioSampleRecorder.h`) lines. To confirm the ratchet comparison would have been empty rather
than merely unrun, the base tree was extracted with `git archive 23cd3568d9 …` into the run's own
`tmp/` and both gates were run there (`baseline-complexity.log`, `baseline-file-length.log`,
archived log `baseline-extract.log`): 0 `REGRESSION` lines each, `PASS (check mode: no regressions)`.
The extraction is deleted.

Registration: `include/AudioSampleRecorder.h` and `src/core/audio/AudioSampleRecorder.cpp` are
inherited files and gained one ledger row each in `tests/upstream-modifications.txt` (cluster
new-p14-406-port, with the reason), in the same commit; the file ends with a newline. The test file
is already registered in `tests/fork-sources.txt:4148`.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Runs 8-11
  reverted only the two product files (`git apply -R`, `REVERT_EXIT=0`), rebuilt (`EXIT=0`) and the
  test exited **8** with the two designed failures; runs 12-14 restored them (`REAPPLY_EXIT=0`),
  rebuilt (`EXIT=0`) and it exited **0**. The first RED run (1-2) against the untouched branch had
  the same two failures.
- **The test is deterministic: no wall-clock timing, sleeps or races.** Every slot is
  single-threaded. The seam is white-box state, not time: `m_framesRecorded` is preset through the
  `PublishesFrameCount` concept (so the source still compiles on the pre-fix product) and the
  container-vs-count question is answered by dropping the blocks under a count already read, which
  needs no writer thread. No `QTest::qWait`, no sleep, no thread is started.
- **The fix is at the cause and complete: every caller and sibling checked.** The class has no
  caller in `src/` and no sibling accessor (grep of the tree: only its header, its `.cpp`, the test,
  docs, and the two registration lists). The sibling recorders' progress queries
  (`TrackRecorder::framesRecorded`, `SessionAudioRecorder::framesRecorded`,
  `SamplerTakeRecorder::framesRecorded`) were already atomic and are untouched. The header and its
  definition changed together and both targets that include the header were rebuilt.
- **No collateral damage.** The block storage, the destructor, `createSampleBuffer()`,
  `totalFramesWithin()` and the saturation semantics are byte-identical to `HEAD`; no save format,
  project data, command, undo step or limit is involved, so old projects load and render as before.
  The one pre-existing test that could have been collateral — the p10-505 saturation slot — keeps
  its assertion and is re-driven through the real publish path (section "The regression tests");
  the other two p10-505 slots are untouched and pass (run 6).
- **Realtime.** `writeBuffer` already ran on the capture path; the fix adds one relaxed load and
  one release compare-exchange on a `std::atomic<std::uint64_t>` (no allocation, no lock, no wait,
  no log, no Qt call). `framesRecorded()` is a single acquire load, cheaper than the traversal it
  replaces. The pattern matches `TrackRecorder`'s existing audio-path publish
  (`include/TrackRecorder.h:196`). Local TSan does not run on this box, so the argument is the
  design: SPSC, release/acquire publication, one writer.
- **Undo and commands.** No command file, no reversibility table, no undo path is touched; no
  control command was added, so the `ControlCommandsSnapshot` canary does not move.
- **Acceptance criteria proven by a test I ran.** Normal counting:
  `theTotalFollowsTheBlocksThatAreAppended` and `aTakeThatFitsIsCopiedAtTheRightOffsets` (runs 4, 7,
  14 → exit 0). Exhaustion: `framesRecordedSaturatesInsteadOfWrapping` (fails at 0 with the product
  reverted, passes with it). Container independence: `thePublishedTotalDoesNotWalkTheBlockList`
  (fails with `Actual 0 / Expected 5` reverted, passes restored).
- **Gates.** See the Gates section: six simple gates EXIT=0 by hand and by the script's own runs;
  both ratchet rows are "no new item in your files"; `feature_check.py` itself cannot print its
  table in this lane because its baseline cache is unwritable and its checkout is refused — the
  exact output is quoted above. `submit_check.py` (`submit-check-1.log`, EXIT=1) passes the
  branch, the clean tree, the report and the test rows and reports the one FAIL
  "gates (feature_check.py)", which is that environment item and not this change: the tree it would
  score is green on every gate that can run here, and the base tree's own ratchet runs produced no
  items either (`baseline-complexity.log`, `baseline-file-length.log`).

## Other findings (not fixed here)

- **`AudioSampleRecorder` is unwired.** No `src/` code constructs it, so this fix protects a
  contract rather than a live path. Wiring it up (or removing it) is a separate decision.
- **`writeBuffer()` still allocates `new SampleFrame[_frames]` per period** and
  `createSampleBuffer()` still builds the whole take in one `std::vector` on the stop path. Both are
  pre-existing and belong to the clip-capture redesign (`new-p9-564`, `docs/CLIP-CAPTURE-DESIGN.md`),
  not to this finding.
- **`lizard` is not installed in this lane**, so `tests/complexity-gate.sh --check` exits 2 and the
  complexity ratchet row is vacuous (`pip install lizard` is not possible here).
- **`feature_check.py` cannot compute a baseline whose cache entry is missing**: it needs
  `git -C gate-baselines/tree checkout --detach <base>`, which the lane git shim refuses, and the
  cache directory is read-only. Every lane cut from an uncached base will hit this.
