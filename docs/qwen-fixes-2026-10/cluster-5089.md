FALSE-POSITIVE

Cluster 5089, "Share Start and Stop does not start or stop peers"
(`src/core/LinkSync.cpp:252-265` as filed). The finding is real about the **code it
names** and wrong about the **product**: the file it points at is the
`zene-link-style` fallback model, whose documented contract is that the flag is a
declaration and not an action (`docs/LINK-SYNC.md:178-180`), while the backend this
build actually runs acts on the session's play state
(`src/core/AbletonLinkBridge.cpp:202-209`) and is asserted by two existing tests.
No product change was made, so there is no regression test to add: a
FALSE-POSITIVE closes with the code and contract below.

## What I read

- `src/core/LinkSync.cpp` end to end (523 lines). `observePacket()` (325-343)
  remembers the peer, sets `m_lastPacketUs` and adopts a newer tempo revision;
  `adopt()` (348-368) takes `beat`, `tempo`, `revision` and the owner. Neither
  reads `packet.playing` or `packet.startStopSync`. `git log -S"packet.playing"
  -- src/core/LinkSync.cpp` is empty: the fallback has never acted on them, so
  this is not a regression and not an "already fixed" either.
- The fallback is **not** the default. `wantsAbletonBackend()`
  (`src/core/LinkSync.cpp:90-95`) picks real Ableton Link whenever
  `AbletonLinkSession::compiledIn()`, and `WANT_ABLETON_LINK` is ON by default
  (`docs/LINK-SYNC.md:96`). The fallback is used only for a build without the
  library, or `ZENE_LINK_BACKEND=zene-link-style`.
- The action exists in the backend that owns it:
  `AbletonLinkBridge::followStartStop()` (`src/core/AbletonLinkBridge.cpp:202-209`)
  turns a **change** of the session's `playing` into `Song::playSong()` /
  `Song::stop()` when start/stop sharing is on, and is called from `service()`
  (`src/core/AbletonLinkBridge.cpp:173-181`) on every 25 ms tick.
  `LinkSyncEngine::setStartStopSync()` hands the flag to it
  (`src/core/LinkSync.cpp:223-227` -> `AbletonLinkBridge.cpp:147-155`).
- The intended contract, stated twice and in opposite directions:
  - default backend, `docs/LINK-SYNC.md:138-144`: "With it on, a CHANGE of the
    session's playing state starts or stops this transport with `Song::playSong()`
    / `Song::stop()` ... With it off, a peer's start stays the peer's."
  - fallback, `docs/LINK-SYNC.md:178-180`: "**`start_stop_sync` is a declaration,
    not an action** in this fallback. The flag is announced and reported; nothing
    starts or stops another instance's transport. (The Ableton Link backend acts
    on it - §2.1.)"
  `docs/LINK-SYNC.md` §2.2 is titled "The zene-link-style fallback model
  (unchanged)" and the sentence arrived with the fallback itself
  (`git log -S"declaration, not an action" -- docs/LINK-SYNC.md` ->
  `c1fb542b11`, the fallback's feature commit), so it records a design decision
  rather than a defect discovered afterwards.

## The reported scenario, as it exists today

- `AbletonLinkInteropTest::startAndStopTravelWhenShared`
  (`tests/src/core/AbletonLinkInteropTest.cpp:321-342`): with sharing on both
  sides, the peer's start starts Zene, the peer's stop stops Zene, Zene's start
  reaches the peer, Zene's stop reaches the peer. The negative control
  `startStaysLocalWhenNotShared` (:344-356) holds the other half of the contract.
- `ControlLinkInterop` (`tests/control-link-interop.py:163-173`): two real
  binaries, "A's start starts B" and "B's stop stops A".
- Measured on this host this session: the built `zene` answers
  `model = 'ableton-link'`, `interop.ableton_link = true`, Link `4.1`, and
  `interop.start_stop_sync_acted = true` (`logs/test-5.log`, EXIT=0) - i.e. the
  process under test is on the backend that acts, not on the file the finding
  names. The flag is also announced by that backend's report
  (`src/core/ControlCommandsLink.cpp:86`).
- I could **not** watch a start cross a real session here: `host_multicast_loopback`
  reports `delivered=False elapsed_ms=-1` on three consecutive calls, so
  `ControlLinkInterop` exits 77 (skip) and `AbletonLinkInteropTest` skips its
  seven session slots (`logs/test-3.log`, `logs/test-4.log`). That is an
  environment gap, recorded under "Other findings"; my verdict rests on the code
  and the stated contract, both of which a reviewer can read.

## Test matrix (what the finding would need; nothing was added because nothing is broken)

| path | coverage that exists | result here |
|---|---|---|
| normal: a peer's start/stop reaches this transport | `AbletonLinkInteropTest::startAndStopTravelWhenShared`; `ControlLinkInterop` step 5 | both SKIP here (no multicast delivery) |
| failure: sharing off, a peer's start stays the peer's | `AbletonLinkInteropTest::startStaysLocalWhenNotShared` | SKIP here |
| reconfiguration: enable/disable, `set_start_stop_sync` twice | `AbletonLinkInteropTest` (join/leave slots), `ControlLinkCommandsTest::requiredCommandsAreRegistered` | `set_start_stop_sync` round-trip measured (`logs/test-5.log`) |
| fallback model: no action, by contract | `docs/LINK-SYNC.md:178-180`; `src/core/LinkSync.cpp:325-368` reads neither field | code + contract |
| audio thread | no code in this cluster runs on it: `followStartStop` is UI-thread (`service()`), the fallback is UI-thread (`include/LinkSync.h:22-26`) | not applicable |
| platforms | the fallback is the whole path for `WANT_ABLETON_LINK=OFF` (stub, `src/core/AbletonLinkSessionStub.cpp`); start/stop does not act there by the same contract | not applicable |

## Commands and exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/5089.r1/logs`)

```sh
cmake --build build --target AbletonLinkInteropTest -j4 > logs/build-1.log 2>&1; echo EXIT=$?
# EXIT=0  (build-1.log)

cd build/tests && ctest -R '^AbletonLinkInteropTest$' --output-on-failure > logs/test-1.log 2>&1; echo EXIT=$?
# EXIT=0  1/1 Passed 19.91 sec  (test-1.log)

cd build/tests && ctest -R '^ControlLinkInterop$' --output-on-failure > logs/test-2.log 2>&1; echo EXIT=$?
# EXIT=0  1/1 ***Skipped  (test-2.log)

QT_QPA_PLATFORM=offscreen python3 tests/control-link-interop.py build/zene --transcript logs/interop-transcript-1.txt > logs/test-3.log 2>&1; echo EXIT=$?
# EXIT=77  "SKIP: this host does not deliver multicast on 224.76.78.75:20808 ()"  (test-3.log)

QT_QPA_PLATFORM=offscreen ./build/tests/AbletonLinkInteropTest > logs/test-4.log 2>&1; echo EXIT=$?
# EXIT=0  "Totals: 2 passed, 0 failed, 7 skipped" - the skips are the session slots  (test-4.log)

QT_QPA_PLATFORM=offscreen python3 /home/kruzzzzy/.config/kads/zene/state/runs/5089.r1/logs/backend-probe-5089.py . build/zene > logs/test-5.log 2>&1; echo EXIT=$?
# EXIT=0  model='ableton-link' interop.ableton_link=True version 4.1 start_stop_sync_acted=True  (test-5.log)

python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1; echo EXIT=$?
# EXIT=0  (gates-1.log)
```

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with
   it.** Not applicable: the verdict is FALSE-POSITIVE and `git diff
   <FIX-BASE>..HEAD` contains no product file. The two live proofs of the
   behaviour are cited, not claimed: they SKIP on this host (`logs/test-3.log`
   EXIT=77; `logs/test-4.log` "7 skipped"), and I say so rather than reporting
   their "Passed"/"EXIT=0" as a proof.
2. **The test is deterministic.** No test was added. For the record, the two
   existing proofs are not wall-clock free (`ControlLinkInterop` sleeps 4.5 s for
   the count-in) - a reason they are RUN_SERIAL cross-process tests with a skip
   bound rather than unit tests, and not something this unit changes.
3. **The fix is at the cause and complete.** No fix. Every sibling of the code
   the finding names was checked: the fallback's `observePacket`/`adopt`
   (`src/core/LinkSync.cpp:325-368`, no play state), the default backend's
   `followStartStop` (`src/core/AbletonLinkBridge.cpp:202-209`, acts), the
   command that sets the flag (`src/core/ControlCommandsLink.cpp:430-445`,
   delegates), the report that advertises it
   (`src/core/LinkSyncWire.cpp:167,203` and `src/core/ControlCommandsLink.cpp:86`),
   and the docs that state both halves (`docs/LINK-SYNC.md:138-144,178-180`).
   They are consistent with each other and with the documented contract.
4. **No collateral damage.** Nothing in `src/`, `include/` or `plugins/` changed;
   the commit is this report alone. No saved format, project file, config key,
   control command or undo step is touched.
5. **ALREADY-FIXED / FALSE-POSITIVE closure.** The code that shows the reported
   behaviour is intended for the file named: `src/core/LinkSync.cpp:325-368`
   (no action, by contract `docs/LINK-SYNC.md:178-180`). The action the finding
   asks for already exists where it belongs:
   `src/core/AbletonLinkBridge.cpp:202-209`, reached from
   `src/core/LinkSync.cpp:223-227` and `src/core/AbletonLinkBridge.cpp:173-181`.
   `ALREADY-FIXED` would be wrong: the fallback never had this and no commit
   removed it (`git log -S"packet.playing" -- src/core/LinkSync.cpp` is empty).

## Other findings (not fixed here)

- **This host cannot carry the live Link proofs right now.**
  `link_sync_evidence.host_multicast_loopback()` returns
  `(False, -1, '')` on three consecutive calls, so `ControlLinkInterop` skips
  (EXIT=77) and `AbletonLinkInteropTest`'s session slots skip. Interfaces are
  fine (`enp130s0 ... MULTICAST,UP`), so the cause was not diagnosed further;
  it is environmental and outside this unit.
- **`AbletonLinkInteropTest`'s multicast guard reports a pass that is not a
  proof.** Its `initTestCase` probe records the transport's *reason* ("not
  started (link.set_enabled starts it)") as "the host did not deliver", and
  `QSKIP` inside the `joinSession()` helper only returns from that helper, so
  each slot runs on and prints `FAIL!` lines
  (`logs/test-4.log`, e.g. `AbletonLinkInteropTest.cpp(333)`) while Qt counts
  the slot as skipped and the binary exits 0 - ctest then prints "Passed". The
  same run read as a green session proof by a reviewer would be wrong.
- **`tests/control-link-sync.py:14-16` is stale**: its docstring still says the
  Ableton Link library "is not vendored in this build" and calls vendoring a
  "follow-up lane"; the library is vendored and linked
  (`build/src/libzene_ableton_link.a`, `logs/test-5.log`).
- **A fallback build advertises a toggle it does not honour.** Project > Sync >
  Share Start and Stop is one menu entry for both backends
  (`src/gui/LibraryCommandMenus.cpp:209`) and the manual's sentence about
  start/stop sharing sits in the Ableton Link paragraph
  (`data/manual/index.html:835-836`). A `WANT_ABLETON_LINK=OFF` build therefore
  shows a flag that does nothing, by the contract above. That is a
  documentation/UX decision for the owner, not the defect this finding
  describes, and changing the fallback's semantics would be a feature (it needs
  a session-ordered play state on the announcement wire).
