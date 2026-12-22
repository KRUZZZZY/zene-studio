FIXED

# cluster new-p8-290-port — registry calls can hide earlier untracked edits

Port, by hand, of the accepted fix on `bugs/qwen-new-p8-290`: the fix commit
`a4f4382b4c` ("a registry command no longer hides an earlier untracked edit") and its
regression commit `e8bbd22f2b` ("an Engine-backed regression for an edit a registry
command hides"). Nothing was merged, cherry-picked or rebased; the changes were
re-applied against this tree's anchors and re-proven here (RED/GREEN/4b below).
Differences from the original branch: the seam declaration sits beside this tree's
existing `setNowMsForTesting` seam (`include/CollabSession.h:96-109` already existed
here), the `LMMS_TESTING` define block anchors on the `SfzPlayerTest` block in
`tests/CMakeLists.txt`, and `include/CollabSession.h` gains an
`tests/upstream-modifications.txt` entry for the seam.

## Finding and evidence (this tree)

Luna's patrol finding: `observe()` records the journal fingerprint after every
top-level command without checking whether the journal had already moved since the
last poll, so a GUI edit made just before a successful registry command never
reaches the collaboration peers.

- `src/core/CollabSessionSync.cpp:142-152` — `observe()` ends with
  `recordFingerprint()` (`:151`) unconditionally, for every top-level command of
  every client, whatever the command did.
- `src/core/CollabSessionSync.cpp:289-303` — `trackUntrackedEdit()` is the only thing
  that turns a journal movement into a debounced snapshot (host:
  `scheduleResync(..., UntrackedResyncMs)`, `:296`) or a joined peer's pending
  re-sync (`:301`).
- `src/core/CollabSessionSync.cpp:305-310` — `pollJournal()` calls it only when
  `journalFingerprint() != m_fingerprint`.
- `src/core/CollabSessionSync.cpp:114-123` — before the fix, `intercept()` returned
  at its first line for every mode but `Joined`, so a host's command never looked at
  the journal before the handler ran.
- The tap is called from the registry dispatch before the handler
  (`src/core/ControlRegistry.cpp:286`) and after it (`:582`).

The window: the host makes an untracked edit (fingerprint F0 → F1); a command then
runs; `observe()` writes F1 into `m_fingerprint`; 250 ms later `pollJournal()`
compares F1 with F1, sees nothing, and no snapshot is ever scheduled. The edit is
lost to the peers. Measured RED reproduced it: three cases with
`pendingResync() = ""` (logs below).

## The fix

`src/core/CollabSessionSync.cpp:116-122`, inside `intercept()` **before** its
`m_mode != Mode::Joined` early return (so the hosting path — the one in the finding —
is covered, not only a joined peer's forwarded command):

```cpp
	const QByteArray polled = m_fingerprint;
	if (m_mode != Mode::Idle && journalFingerprint() != polled) { trackUntrackedEdit(polled); }
```

- The previous (polled) value is handed to the existing `trackUntrackedEdit()`
  (`:289`), which owns the snapshot grace window, the host's 750 ms debounced
  snapshot and a peer's pending re-sync. No new mechanism.
- `observe()` (`:142-152`) still records the post-command fingerprint, so a
  command's own step is never re-reported: the command that follows an untracked
  edit schedules one debounced snapshot and nothing more.
- Streamed commands applied under `RemoteApplyScope` never reach `intercepted()`
  (`src/core/CollabCommandTap.cpp:61-63`), so their behaviour is unchanged.
- `m_mode != Mode::Idle` keeps an idle instance (no session) byte-for-byte as before.

Siblings and callers checked:

- `intercepted()` has one caller, `ControlRegistry::dispatch()`
  (`src/core/ControlRegistry.cpp:286`), reached by both `invoke()` (`:238`) and
  `invokeInProcess()` (`include/ControlRegistry.h:158`); the regression drives one
  case through each.
- Host-side peer requests (`handlePeerRequest` → `dispatchLine` → `invoke`) take the
  same dispatch, so they are covered.
- Nested commands (`depth > 0`) are not intercepted
  (`src/core/CollabCommandTap.cpp:63`); the top-level entry covers the whole tree.
- Undo/redo move the journal inside the handler, so at entry nothing differs and no
  extra snapshot is scheduled.
- `trackUntrackedEdit()`'s other caller, `pollJournal()` (`:310`), is unchanged.

## Regression test

New target `CollabUntrackedEditTest` (`tests/CMakeLists.txt`, in the
`ZENE_HAVE_COLLAB` list after `CollabTransportTest.cpp`, with an `LMMS_TESTING`
compile definition for the seam; registered in `tests/fork-sources.txt` and
`tests/all-sources.txt`). `CollabTransportTest` was not extended: it stands in for
the registry and its one Engine-backed case sequences the journal with
`QTest::qWait`, which this job forbids for sequencing.

| case (`tests/src/core/CollabUntrackedEditTest.cpp`) | path | proves |
|---|---|---|
| `aReadBeforeThePollKeepsTheUntrackedEdit` (`:150`) | normal (read, `invoke()`) | the finding: the read must not hide the edit |
| `aMutatingCommandBeforeThePollKeepsTheEarlierEdit` (`:160`) | sibling (mutating, `invokeInProcess()`) | a command's own step never forgets the earlier one |
| `aFailedCommandBeforeThePollKeepsTheUntrackedEdit` (`:171`) | failure (`collab.set_role` on a peer that does not exist) | a failing command also reaches `observe()` |
| `aCommandWithNoUntrackedEditDoesNotResyncThePeers` (`:182`) | exhaustion/no-collateral | a command alone never schedules a snapshot |
| `thePollItselfStillResyncsAnUntrackedEdit` (`:191`) | normal, end to end | the watch's own 250 ms → 750 ms path still broadcasts |

Determinism: no sleep, no injected clock. `ControlRegistry::dispatch()` runs the
tap inline on the UI thread, so the 250 ms watch cannot tick between the edit and
the command, and the three regression cases read what the watch scheduled through
`CollabSession::pendingResyncReasonForTest()` (`include/CollabSession.h:104-109`,
`src/core/CollabSessionSync.cpp:327-332`), an `LMMS_TESTING`-only seam. The one wait
left (`thePollItselfStillResyncsAnUntrackedEdit`) is a
`QTRY_VERIFY_WITH_TIMEOUT` on the product's own 750 ms timer, not a sequencing
sleep. Reconfiguration/teardown: every case hosts its own session and `cleanup()`
stops it, so no timer or tap survives into the next case. Audio thread:
`intercept()`/`observe()` run only from `dispatch()` on the UI thread; the added
work is a `QByteArray` compare and `QTimer::start()`; nothing allocates, locks,
waits or logs on an audio path. No control command was added (the
`ControlCommandsSnapshot` canary does not move). Undo: untouched — the fix never
writes the journal. Platform: the test is compiled only with `ZENE_HAVE_COLLAB` and
uses no Qt-6-only API; the seam is `#ifdef LMMS_TESTING` only.

## Commands and EXIT codes

Logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-290-port.r2/logs/`.

| Phase | Exact command | EXIT |
|---|---|---:|
| RED build (test + seam, no fix) | `cmake --build build --target CollabUntrackedEditTest -j4 > logs/build-4-red.log 2>&1` (first attempt, before cache rebuild: "No rule to make target", `build-4-red.log`) | 2 |
| Cache rebuild | `cmake --build build --target rebuild_cache > logs/build-5-rebuild-cache.log 2>&1` | 0 |
| RED build | `cmake --build build --target CollabUntrackedEditTest -j4 > logs/build-6-red.log 2>&1` | 0 |
| RED test | `ctest -R '^CollabUntrackedEditTest$' --output-on-failure > logs/test-3-red.log 2>&1` (cwd `build/tests`) | 8 (3 of 5 cases fail: `pendingResync()` is `""`) |
| GREEN build | `cmake --build build --target CollabUntrackedEditTest zene -j4 > logs/build-7-green.log 2>&1` | 0 |
| GREEN test | `ctest -R '^CollabUntrackedEditTest$' --output-on-failure > logs/test-4-green.log 2>&1` (cwd `build/tests`) | 0 |
| Family build | `cmake --build build --target CollabPolicyTest CollabPanelTest CollabTransportTest PortMappingCodecTest PortMappingOrchestratorTest UpnpMapperFakeRouterTest -j4 > logs/build-9-family.log 2>&1` (`build-8-family.log` EXIT=2 only because `ControlCollab` is a script test with no build target) | 0 |
| Family test | `ctest -R 'Collab\|PortMapping\|UpnpMapper' --output-on-failure > logs/test-5-family.log 2>&1` (cwd `build/tests`) | 0 (8/8 passed, incl. `CollabTransportTest` and `ControlCollab`) |
| 4b: produce patch | `git diff -- src/core/CollabSessionSync.cpp > logs/diff-sync-full.patch`, fix hunk extracted to `logs/fix.patch` (seam hunk excluded so the test still compiles without the fix) | 0 |
| 4b: reverse | `git apply -R logs/fix.patch > logs/apply-reverse.log 2>&1` | 0 |
| 4b: RED rebuild | `cmake --build build --target CollabUntrackedEditTest -j4 > logs/build-10-red4b.log 2>&1` | 0 |
| 4b: RED test | `ctest -R '^CollabUntrackedEditTest$' --output-on-failure > logs/test-6-red4b.log 2>&1` (cwd `build/tests`) | 8 |
| 4b: reapply | `git apply logs/fix.patch > logs/apply-forward.log 2>&1` | 0 |
| 4b: GREEN rebuild | `cmake --build build --target CollabUntrackedEditTest zene -j4 > logs/build-11-green4b.log 2>&1` | 0 |
| 4b: GREEN test | `ctest -R '^CollabUntrackedEditTest$' --output-on-failure > logs/test-7-green4b.log 2>&1` (cwd `build/tests`) | 0 |
| Gates (new test file untracked) | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1` | 1 (`fork-sources`/`all-sources-reproduce` FAIL only because `CollabUntrackedEditTest.cpp` was still untracked) |
| Gates (staged) | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-2.log 2>&1` | 0 (RESULT: PASS, every row PASS) |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it
  (exit codes).** RED without the fix: `test-3-red.log` EXIT=8 (the three
  before-the-poll cases report `pendingResync()` = `""`);
  4b reverted: `git apply -R logs/fix.patch` EXIT=0 → rebuild EXIT=0 →
  `test-6-red4b.log` EXIT=8. Restored: `git apply logs/fix.patch` EXIT=0 →
  rebuild EXIT=0 → `test-7-green4b.log` EXIT=0, and `test-4-green.log` EXIT=0.
  The collab/port-mapping family is 8/8 (`test-5-family.log` EXIT=0).
- **The test is deterministic: no wall-clock timing, sleeps or races.** The seam is
  `CollabSession::pendingResyncReasonForTest()` (LMMS_TESTING only); the three
  regression cases assert on it immediately after the command, inside one
  UI-thread call stack. The synchronisation hook is `ControlRegistry::dispatch()`
  itself: `runOnUiThread` runs the tap inline when the caller is the UI thread, so
  the 250 ms watch cannot tick between `addUntrackedEdit()` and the command. No
  `QTest::qWait` anywhere in the test; the only wait is
  `QTRY_VERIFY_WITH_TIMEOUT(…, 5000)` on the product's own debounce in
  `thePollItselfStillResyncsAnUntrackedEdit`, which is not part of the regression
  proof.
- **The fix is at the cause and complete: every caller and sibling.** One caller
  (`src/core/ControlRegistry.cpp:286`, from both `invoke()` and
  `invokeInProcess()`), one host-side path (`handlePeerRequest` → `dispatchLine`),
  one sibling caller of `trackUntrackedEdit()` (`pollJournal`), and the
  `RemoteApplyScope` path (never intercepted,
  `src/core/CollabCommandTap.cpp:63`) were checked; details above under "Siblings
  and callers checked".
- **No collateral damage.** Idle mode is excluded by the guard; a command with no
  untracked edit schedules nothing (`aCommandWithNoUntrackedEditDoesNotResyncThePeers`);
  a command's own step is still recorded by `observe()` and not re-reported; the
  grace window and the peers' throttle are unchanged (`CollabTransportTest`
  passes, including `throttledUntrackedEditIsRetried`, and the two-instance
  `ControlCollab` passes — `test-5-family.log`, 8/8). No saved data or project
  file format changed; no command id added, so `commands_snapshot.json` is
  untouched. Old projects load exactly as before: no save/load code is touched.
- **Undo stays one honest step; realtime untouched.** The fix never writes the
  journal and adds no undo step; `intercept()`/`observe()` run only on the UI
  thread from `dispatch()`, and the added work is a `QByteArray` compare plus the
  existing `trackUntrackedEdit()` call.
- **Verdict evidence.** REAL, cited above (`CollabSessionSync.cpp:142-152` observe,
  `:289-303` track, `:305-310` poll, `:114-123` intercept before the fix), plus the
  measured RED (3 failing cases, EXIT=8). Not ALREADY-FIXED/FALSE-POSITIVE: the
  seam did not exist on this tree (`pendingResyncReasonForTest` had 0 matches) and
  the entry check was absent.
- **Sibling commands in the command files changed.** None: the diff touches no
  `ControlCommands*` or `ControlReversibilityTable*` file. `collab.get_state` and
  `collab.set_role` are only *used* by the test.

## Other findings

- **Streamed commands on a joined peer:** `observe()` runs for a command applied
  under `RemoteApplyScope` (`src/core/CollabCommandTap.cpp:63` skips only
  `intercepted()`), so an untracked *local* edit made just before a streamed
  command from the host can still be masked on a joined peer — the same
  `Other findings` note as the original cluster's report. Left as it is: a joined
  peer's own re-sync is rate-limited by `AutoResyncIntervalMs`. Worth a separate
  finding; not fixed here.
