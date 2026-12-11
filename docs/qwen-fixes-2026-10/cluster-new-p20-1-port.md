ALREADY-FIXED

# Cluster new-p20-1-port — An unreadable existing journal may be treated as absent and overwritten

The finding names `record.journal_begin`: a take's `<take>.rec-journal` side file that
exists but cannot be read must not be treated as "no journal here" and replaced. On this
branch that behaviour is already in the tree (cluster 2073, commit `e90a0ec9b2`), and this
round adds the second regression pin the port was missing, with a RED/GREEN proof that it
catches the bug. No product code is changed.

## Verdict evidence

`src/core/ControlCommandsRecording.cpp:110-134` (`journalBegin`) computes the side-file path
once (`:110`) and separates absence from unreadability before it writes anything:

- `:112` tests `QFileInfo::exists(journalPath)` — existence, not readability.
- `:114-121` is the finding's own case: `read()` failed on a file that exists, so the call
  returns `ControlResult::failure(ControlErrorKind::Refused, ...)` naming the side file and
  saying "It is left untouched - inspect it, or remove it by hand, then begin again". The
  return is before `write()` (`:147`), so no byte is touched and no inverse is recorded.
- `:122-133` refuses a readable journal that `isRecoverable()` calls an interrupted capture,
  quoting its state and recoverable frames and naming `record.journal_finish` /
  `record.recovery_discard`.

Two code facts make the failure mode real for pre-fix code, and both are in this tree:

- `RecordingJournal::read()` returns **false** for a side file whose parsed take path is
  empty (`src/core/RecordingJournal.cpp:245`, the check at `:273`) — a truncated or damaged
  file is "does not read", never "a journal with no take".
- `isRecoverable()` is `state == "in_progress" && !takePath.isEmpty() && QFileInfo::exists(takePath)`
  (`src/core/RecordingJournal.cpp:283-288`). A guard written as "read it **and** refuse when
  `isRecoverable()`" therefore falls through for an unreadable file, and for a readable one
  whose take has gone — which is exactly the overwrite the finding names.

The fix commit `e90a0ec9b2` ("fix(record): refuse record.journal_begin over an interrupted
capture's journal (cluster 2073)") is an ancestor of this branch's HEAD:
`git merge-base --is-ancestor e90a0ec9b2 HEAD` printed nothing and exited **0** in this
session. `git log --all --oneline --grep=journal -i` also shows commit `84b1227eb9`
("test(record): pin cluster new-p20-1 - an unreadable journal is refused, not overwritten"),
an earlier lane's independent ALREADY-FIXED decision for this same cluster on another branch;
it is **not** an ancestor here (`git merge-base --is-ancestor 84b1227eb9 HEAD` exited 1), so
this round re-applies its result by hand rather than citing it.

## The regression pin this round adds

`tests/src/core/JournalBeginGuardTest.cpp:245-277` — slot
`anUnreadableSidecarWithoutItsTakeIsAlsoRefused()`, in the already-registered guiless
`JournalBeginGuardTest` (`tests/CMakeLists.txt:2275`, `:9170`-`:9171`,
`tests/fork-sources.txt:2902`, `tests/all-sources.txt:3067`). No new file, no CMake edit, no
new registration entry: `git diff --stat` for this round is 34 inserted lines in that one
test file.

What it pins that the existing slot (`anUnreadableSidecarIsRefusedAndLeftUntouched`,
`:226-243`) does not: the take's WAV is **gone**, so nothing about the side file reads as an
interrupted capture any more (`isRecoverable()` is false) — and it must still be refused,
byte-identical, with no transaction recorded. That is the precise shape a
"read && isRecoverable" guard treats as absent.

### Why the pin is here and not in a new file

A new test target cannot enter this lane's build tree: configuring is refused
(`cmake -S . -B build` → `bunny-guard: configuring is the parent's job`, `EXIT=97`,
`logs/reconfigure-1.log`) and a full build is refused the same way
(`cmake --build build` → `bunny-guard: build a named target`, `EXIT=97`,
`logs/build-2-all.log`). Before that, `cmake --build build --target
JournalUnreadableSidecarTest` had already failed with `No rule to make target`
(`logs/build-1.log`, `EXIT=2`). The natural existing host,
`tests/src/core/ControlRecordingRoutesTest.cpp`, is at the file-length ratchet's ceiling
(**494** code lines of the 500 `tests/file-length-gate.sh` allows, measured with the gate's
own `code_lines()` counter), so the 34-line slot would fail Gate 7 by construction. Putting
it in `JournalBeginGuardTest.cpp` (208 → 231 code lines, the gate's own counter) needs no
configure step and keeps every gate green.

## Test matrix

| path | case | what it asserts |
| --- | --- | --- |
| normal | `anAbsentSidecarStartsTheCapture()` (existing) | no side file: the capture starts, `state` `in_progress`, `frames_journalled` 0 |
| failure (the finding) | `anUnreadableSidecarWithoutItsTakeIsAlsoRefused()` (**new**, `:252`) | unreadable side file, take absent: `!ok`, `errorKind == Refused`, the message names the side file, `sha256` unchanged, transaction list unchanged |
| failure (same case, take present) | `anUnreadableSidecarIsRefusedAndLeftUntouched()` (existing) | unreadable side file, take present: refused, `sha256` unchanged |
| readable interrupted capture | `anInterruptedJournalIsRefusedAndLeftByteIdentical()` (existing) | refused with state and frames, the offer survives, no undo step |
| reconfiguration | `aRetiredJournalCanBeStartedAgain()` (existing) | `record.journal_finish` retires the side file, then begin succeeds |
| undo | `undoOfARestoreStillPutsTheOfferBack()`, `oneUndoRemovesTheJournalThisCallCreated()` (existing) | the `restored` tombstone is still writable by its own inverse, and one `control.undo` removes the journal begin created |
| exhaustion | n/a by contract | the verb writes one small side file and owns no pool or ring. Its schema already rejects an absent `take` / non-positive `sample_rate` before this branch is reached (`src/core/ControlRecordingSupport.cpp:159-169`, checked at `src/core/ControlCommandsRecording.cpp:78-97`) |
| audio thread | n/a | no product change; the handler runs on the UI thread (`ControlRegistry::invoke`) and touches only `QFileInfo`/`QFile` there |
| platforms | n/a by construction | the new slot uses `QFile`, `QFileInfo`, `QByteArray`, `QTemporaryDir` and `QCryptographicHash` only — Qt 5.15-safe, no POSIX-only call, no permission/chmod trick, no sleep, no thread |

## Siblings and callers checked

- `record.journal_update` (`src/core/ControlCommandsRecording.cpp:173`) and
  `record.journal_finish` (`:227`) both go through `readJournal()`
  (`src/core/ControlRecordingSupport.cpp:110-136`), which returns `NotFound` for a side file
  that does not read — neither overwrites it.
- `record.recovery_restore` (`src/core/ControlCommandsRecordingRecovery.cpp:99`),
  `record.recovery_discard` (`:169`) and `record.recovery_place`
  (`src/core/ControlCommandsRecordingPlace.cpp:83`) all read through the same helper before
  they write, so an unreadable journal is never replaced there either.
- `record.recovery_scan` is `recordingjournal::scan()`
  (`src/core/RecordingJournal.cpp:290-305`), which skips a side file it cannot read: it is
  not *offered*, but it is also never *written*, so the finding does not apply.
- The recorded inverse of `record.recovery_restore` is `record.journal_begin`
  (`src/core/ControlCommandsRecordingRecovery.cpp:131-132`); that side file is readable and
  `restored`, so the guard does not refuse it — pinned by
  `undoOfARestoreStillPutsTheOfferBack()` in the same executable.
- No control command, schema or reversibility row is added or edited
  (`ControlCommandsSnapshot` canary untouched).

## Commands and exit codes (this session)

All builds ran from the worktree root; all ctest runs ran from `build/tests`. Logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-1-port.r8/logs`.

| # | command | log | EXIT |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target JournalBeginGuardTest -j4` | `build-3-red-proof-prep.log` | 0 |
| 2 | `ctest -R '^JournalBeginGuardTest$' --output-on-failure` | `test-1-green-head.log` | 0 (1 of 1) |
| 3 | `ctest -R '^JournalBeginGuardTest$' --output-on-failure -V` | `test-2-green-verbose.log` | 0 (`Totals: 9 passed, 0 failed`; new slot listed `PASS`) |
| 4 | `git diff -- src/core/ControlCommandsRecording.cpp > logs/fix.patch` | `fix.patch` (35 lines) | 0 |
| 5 | `cmake --build build --target JournalBeginGuardTest -j4` (guard removed) | `build-4-red.log` | 0 |
| 6 | `ctest -R '^JournalBeginGuardTest$' --output-on-failure -V` | `test-3-red.log` | **8** (`Totals: 6 passed, 3 failed`; new slot `FAIL! ... '!begun.ok' returned FALSE`) |
| 7 | `git apply -R .../logs/fix.patch` | — | 0 (`git diff --stat -- src/core/ControlCommandsRecording.cpp` then prints nothing) |
| 8 | `cmake --build build --target JournalBeginGuardTest -j4` | `build-5-green-restored.log` | 0 |
| 9 | `ctest -R '^JournalBeginGuardTest$' --output-on-failure -V` | `test-4-green-restored.log` | 0 (`Totals: 9 passed, 0 failed`) |
| 10 | `cmake --build build --target JournalBeginGuardTest ControlRecordingRoutesTest MultiTrackRecorderTest RecordingCrashLossTest -j4` | `build-6-family.log` | 0 |
| 11 | `ctest -R '^(JournalBeginGuardTest\|ControlRecordingRoutesTest\|MultiTrackRecorderTest\|RecordingCrashLossTest)$' --output-on-failure` | `test-6-family.log` | 0 (4 of 4) |
| 12 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log` | 0 (`RESULT: PASS`) |
| 13 | `git merge-base --is-ancestor e90a0ec9b2 HEAD` | — | 0 |

The first, abandoned attempt at a new test file is recorded too, because it is why the pin
lives in an existing suite: `cmake --build build --target JournalUnreadableSidecarTest -j4`
→ `build-1.log`, `EXIT=2` (`No rule to make target`); `cmake -S . -B build` →
`reconfigure-1.log`, `EXIT=97` (guard); `cmake --build build -j4` → `build-2-all.log`,
`EXIT=97` (guard).

## Gates

`feature_check.py` printed one table twice: `RESULT: PASS`, exit **0** on the pre-commit
state (`logs/gates-1.log`) and **0** again on the final committed state including this report
(`logs/gates-2-final.log`): `fork-sources`, `all-sources-reproduce`, `no-upstream-regression`,
`check-namespace`, `no-tautology`, `doc-figures` all `exit 0`; `complexity` and `file-length`
both "no new item in your files". A baseline run before any edit (`logs/gates-0-baseline.log`)
was also `RESULT: PASS`. `submit_check.py` printed `RESULT: PASS - submit` with no FAIL item,
exit **0** (`logs/submit-2-final.log`, after the commit).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.**
  The product change *is* the guard (there is nothing else to revert on this branch): removing
  `src/core/ControlCommandsRecording.cpp:110-134`, rebuilding and running gave `EXIT=8` with
  `FAIL! JournalBeginGuardTest::anUnreadableSidecarWithoutItsTakeIsAlsoRefused() '!begun.ok'
  returned FALSE` (`logs/test-3-red.log`); restoring it with `git apply -R logs/fix.patch`,
  rebuilding and running gave `EXIT=0`, 9 passed (`logs/test-4-green-restored.log`).
- **The test is deterministic.** No clock, sleep, thread or signal: the seam is
  `ControlRegistry::invoke("record.journal_begin", ...)` on a real engine, the side file is
  seeded byte-for-byte (`# zene-studio recording journal\nversion=2\ngarbage-with-no-take-line\n`)
  and compared with `sha256Of()`, and the undo record is compared by the length of
  `control.transactions`. The take path is absent by construction, so `isRecoverable()` is
  deterministically false.
- **The fix is at the cause and complete.** The cause is the guard in `journalBegin`; every
  sibling that writes a journal was checked (list above) and none of them can reach a write
  over an unreadable side file. The `restored` tombstone exception is intact, pinned by the
  two undo slots in the same executable.
- **No collateral damage.** No product file is modified by this round
  (`git diff --stat` after the restore lists only the test file). Old projects and saved
  journals are untouched: the side file is not part of a project, and the new slot only
  exercises a path that was already refused. No limit or check was added, so no other caller
  can be rejected by one.
- **ALREADY-FIXED, with the code.** `src/core/ControlCommandsRecording.cpp:112` (existence),
  `:114-121` (refusal of an unreadable side file, before `write()` at `:147`), with the code
  facts at `src/core/RecordingJournal.cpp:245`, `:273` and `:283-288`; the fix commit
  `e90a0ec9b2` is an ancestor (exit 0, command 13).
- **Sibling commands in the changed files.** No command file is changed by this round, so
  there is no sibling set to reconcile; the `record.*` ids that share this journal were
  checked anyway (list above).
- **Realtime / undo / commands.** No audio-path code changed (the diff is one test function),
  nothing new runs on the audio thread, the refusal returns before any write so undo stays
  one honest step, and no command id, schema or reversibility row was added.
- **GUI.** No `src/gui` file changed; no screenshot applies.

## Other findings

- **The recorder's own arm path still writes over a journal unconditionally.**
  `TrackRecorder::arm()` calls `writeJournal()` at `src/core/audio/TrackRecorder.cpp:211`,
  and `writeJournal()` (`:283-300`) writes `state=in_progress` with whatever
  `m_framesRecorded` holds — with no read and no existence check, so an existing
  `<take>.rec-journal` at the allocated path is replaced. Reaching it needs an allocated take
  path whose WAV is free but whose side file survived, which `record.arm_track`'s allocator
  works to avoid (`ControlRecordingRoutesTest` occupies both names), so it is a different
  unit and not fixed here.
- **`readJournal()` reports an unreadable journal as `NotFound`**
  (`src/core/ControlRecordingSupport.cpp:126-134`). It is fail-closed (the caller refuses to
  act), but the typed kind says "there is no journal" about a file that is right there, so
  `record.journal_finish`/`record.recovery_discard` cannot be used to retire a damaged side
  file; the message's own advice is to remove it by hand.
