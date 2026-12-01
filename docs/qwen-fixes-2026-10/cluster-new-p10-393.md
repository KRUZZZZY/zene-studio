FALSE-POSITIVE

# Cluster new-p10-393 - `ClientState` equality ignores the timeline session ID

The quoted code is there: `ClientState::operator==`
(`src/3rdparty/ableton-link/link/include/ableton/link/SessionState.hpp:47-51`) compares `timeline` and
`startStopState` and omits `timelineSessionId` (`:59`), while `ApiState::operator==` (`:111-114`) compares its
session id. What the finding cannot show is a place where that matters: nothing in this tree compares
`ClientState`. The comparison that decides "did the Link session state change" - the public
`ableton::Link::SessionState::operator==`, `src/3rdparty/ableton-link/link/include/ableton/Link.ipp:183-187` -
is over `ApiState` and does include the session id, and Zene never holds a `ClientState`: its one Link
translation unit uses `captureAppSessionState()` / `captureAudioSessionState()` and copies plain values out of
them (`src/core/AbletonLinkSession.cpp:160-185`).

## Evidence

### 1. The operator has no call site in the tree

Every occurrence of `ClientState` in the worktree (fff `grep`, whole tree), grouped:

- vendor plumbing only - the definition (`SessionState.hpp:45-60`), the internal RT plumbing
  (`Controller.hpp:61-77,146-148,203,209,247-253,316,356,413,450,474`), the callback plumbing
  (`SessionController.hpp:71,94-95`) and the conversion into the public state (`Link.ipp:30-37`);
- the older Link vendored inside Carla is a separate copy that Zene does not build
  (`plugins/CarlaBase/carla/source/modules/hylia/link/ableton/link/SessionState.hpp:41-47`);
- `src/`, `include/`, `tests/`, `tools/`: the type is never mentioned. The one test hit,
  `tests/src/core/AudioJackPortRestartTest.cpp:40`, is a Jack test *named*
  `newClientStateDropsPortsFromTheDeadClient`.

Not one `==` or `!=` on a `ClientState` value exists. All ten uses of the member `mClientState` are
constructor initialisation, `get()`, `getRt()` or `update()`
(`Controller.hpp:146,148,203,209,247,316,356,413,450,474`), and the single caller of the accessor
`Controller::clientState()` (`:203`) is `Link.ipp:160`, which copies the members into the public session
state.

### 2. Mechanical probe: the product builds with the operators deleted

Both friend operators were temporarily removed from `SessionState.hpp`, and every target that includes the
header was rebuilt:

```
cmake --build build --target zene AbletonLinkSessionTest AbletonLinkAllocatorTest AbletonLinkInteropTest \
  AbletonLinkEsp32RunnerTest AbletonLinkWorkDispatcherTest AbletonLinkContextStopTest LinkAudioCodecTest \
  LinkAudioStreamTest ControlLinkCommandsTest LinkPhaseLockTest -j4
```

It exits **0**, and the log shows the Link translation unit recompiled and the product relinked:

```
[  6%] Building CXX object src/CMakeFiles/zene_ableton_link.dir/core/AbletonLinkSession.cpp.o
[ 12%] Linking CXX static library libzene_ableton_link.a
[ 12%] Built target zene_ableton_link
[100%] Linking CXX executable ../zene
[100%] Built target zene
...
[100%] Built target LinkPhaseLockTest
EXIT=0
```

So no translation unit in the product, and none of the ten Link test targets, compares `ClientState` values:
with the operators deleted there is nothing left that could call them, and the build has no error.

The header was then restored. `git status --porcelain` prints nothing (0 lines) and `git hash-object` on the
file returns `0f274dcb362a998586048731d1df3fa98919a908` again, i.e. the committed blob.

### 3. The comparison the product relies on includes the session id

`detail::toSessionState` (`Link.ipp:29-37`) copies `timeline`, `timelineSessionId` (`:34`) and the start/stop
state into the public `ableton::Link::SessionState`. That class's equality (`Link.ipp:183-187`) is

```cpp
return std::tie(mOriginalState, mState, mbRespectQuantum)
       == std::tie(other.mOriginalState, other.mState, other.mbRespectQuantum);
```

and `mOriginalState` / `mState` are `link::ApiState` (`Link.hpp:378-379`), whose `operator==`
(`SessionState.hpp:111-114`) compares `timeline`, `timelineSessionId` and `startStopState`. The change
detection in `detail::toIncomingClientState` (`Link.ipp:39-52`) also compares `ApiState` fields. A Link
session switch therefore cannot be suppressed on the path this product, or any Link host, observes.

### 4. Where the id is written, it moves with the timeline

`Controller::updateSessionTiming` (`Controller.hpp:341-378`) writes `clientState.timeline` and
`clientState.timelineSessionId = mSessionId` (`:363-365`) inside one `mClientState.update()` call, and only
when the session timeline or the ghost transform actually changed (`:349`); `clientStateRtSafe` copies the two
together (`:250-253`). Even a future consumer of the operator would see the id change exactly where the
timeline does.

### 5. It is a pristine vendored copy of upstream Ableton Link 4.1

`src/3rdparty/ableton-link/MANIFEST.tsv:589` records the upstream path and blob `0f274dcb...` at pin
`Ableton/link@9c9091275e707ab09d09a5a608fcdb84bf0dec85`; `git hash-object` on the local file returns that same
blob. `README.lmms:58-64` states the manifest sha equals upstream's `git ls-tree` value at the pin, and
`README.lmms:66-84` lists the three deliberate local modifications (ESP32 `Context.hpp`, ESP32
`LockFreeCallbackDispatcher.hpp`, asio `Context.hpp`), each with its regression test. This file is not one of
them. Editing it here would be a new divergence from upstream for a comparator nothing in this tree calls,
against the invariant the manifest and README record.

## Test matrix (step 3)

| Path | What exercises it | Evidence in this run |
| --- | --- | --- |
| normal - a session switch with a changed timeline | `Controller::joinSession` -> `updateSessionTiming` -> public `SessionState` | `AbletonLinkInteropTest` passes (test-1-family.log); the operator under the finding is not on this path |
| failure - "same timeline, new session id" | needs a `ClientState` comparison somewhere | none exists: the probe in section 2 compiles with the operators deleted, EXIT=0 |
| exhaustion - repeated exchange / requantising | the session controllers | `AbletonLinkWorkDispatcherTest`, `AbletonLinkContextStopTest`, `AbletonLinkEsp32RunnerTest` pass (test-1-family.log) |
| reconfiguration - enable/disable Link, rejoin | `AbletonLinkBridge` / `Controller::enable`, `joinSession` | same family run passes; `LinkPhaseLockTest` passes |
| audio thread - `clientStateRtSafe` per period | Link's RT path | no product change; `LinkPhaseLockTest` and `LinkAudioStreamTest` pass in test-1-family.log |
| supported platforms | header-only C++; no platform code in the file | no change proposed, so no new platform requirement; the vendored tree's own platform builds are untouched |

## Commands and exit codes

Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-393`; logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-393.r1/logs`; tests run from `build/tests`.

| # | Command | Exit | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target zene -j4` (baseline, before any edit) | 0 | build-1-baseline.log |
| 2 | probe: both `ClientState` operators removed from `SessionState.hpp`, then `cmake --build build --target zene AbletonLinkSessionTest AbletonLinkAllocatorTest AbletonLinkInteropTest AbletonLinkEsp32RunnerTest AbletonLinkWorkDispatcherTest AbletonLinkContextStopTest LinkAudioCodecTest LinkAudioStreamTest ControlLinkCommandsTest LinkPhaseLockTest -j4` | **0** | build-2-noequality-probe.log |
| 3 | probe reverted (header restored), the same build again | 0 | build-3-restore.log |
| 4 | `git status --porcelain` after the restore | empty (0 lines) | - |
| 5 | `git hash-object src/3rdparty/ableton-link/link/include/ableton/link/SessionState.hpp` | 0 | `0f274dcb362a998586048731d1df3fa98919a908` = `MANIFEST.tsv:589` |
| 6 | `ctest -R '^(AbletonLink.*\|LinkAudio.*\|ControlLinkCommandsTest\|LinkPhaseLockTest)$' --output-on-failure` | **8** - 9 of 10 pass; `AbletonLinkSessionTest` SEGFAULT (pre-existing, see Other findings) | test-1-family.log |
| 7 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (before the report) | 0 | gates-1.log |
| 8 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (with this report) | 0 | gates-2.log |
| 9 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p10-393` | 0 | submit-1.log |

Gates (gates-1.log, the tree with no product change; gates-2.log repeats it with this report present):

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

## Self-check

- **Regression test fails reverted, passes with the fix.** Not applicable to this verdict: no product code
  changed, so there is nothing to revert and no fix to test. The substitution is a mechanical proof that the
  finding's scenario has no consumer: with both `ClientState` operators deleted the whole product plus the ten
  Link test targets build and link (build-2-noequality-probe.log, EXIT 0), and the restored tree builds again
  (build-3-restore.log, EXIT 0). No test was added, and no test, assertion or gate was weakened.
- **Determinism.** No test was added and nothing here depends on wall-clock time, sleeps or races: the proof is
  two compilations of the same source with the header present and absent, and one `ctest` family run. The one
  family failure (`AbletonLinkSessionTest`, SEGFAULT) is host-dependent and pre-existing - see Other findings -
  and cannot change this verdict, which rests on compilation, not on runtime.
- **Fix at the cause / every caller and sibling checked.** The verdict is "not real", so there is no fix. The
  callers checked: all ten uses of `mClientState`
  (`Controller.hpp:146,148,203,209,247,316,356,413,450,474`) and the only caller of the accessor
  (`Link.ipp:160`), which copies the members out. The siblings checked in the same header: `SessionState`
  (`:38-43`) has no equality at all, `RtClientState` (`:93-100`) and `IncomingClientState` (`:102-107`) have
  none, and `ApiState` (`:109-126`) - the one sibling that does - includes `timelineSessionId` (`:113-114`).
  The wider type the value flows into is the public `ableton::Link::SessionState`, whose equality is over
  `ApiState` (`Link.ipp:183-187`), so the session id is compared there.
- **No collateral damage.** No product file changed: `git status --porcelain` is empty after the probe
  (command 4), and the header's blob equals the manifest blob again (command 5). Nothing on the save/load,
  undo, command or realtime paths was touched, so old projects and saved data load exactly as before and no
  limit or check was added anywhere.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Cited above with file:line: no `ClientState` comparison exists
  in the tree (section 1), the product builds with the operators removed (section 2), and the comparison the
  product and Link hosts actually use is over `ApiState`, which includes the session id (section 3). The
  finding's "when" - equality reporting no change while the session id changes - cannot occur where nothing
  asks for equality.
- **Registration, realtime, undo, commands, GUI.** This change adds one file under `docs/` and nothing else;
  `docs/**` is allowed by name in the upstream-divergence gate, so no ledger entry is needed and the gates are
  green (gates-2.log). No audio-thread code, no undo step, no command, no control-command snapshot change, and
  no file matching `src/gui`, `src/core/Song*`, `src/core/*Record*`, `src/core/*Undo*`, `src/core/*Transport*`,
  `src/core/Take*` or `src/core/AudioEngine*`, so no GUI screenshot and no state-sequence artifact applies.
- **Sibling commands.** The check emits no sibling-command list for this unit: no command file
  (`ControlCommands*`, `ControlReversibilityTable*`) is touched.

## Other findings

- `AbletonLinkSessionTest` SEGFAULTs on this host, in `twoParticipantsFormOneSession` at
  `tests/src/core/AbletonLinkSessionTest.cpp:215`, inside `AbletonLinkSession::numPeers()` with a null
  implementation - the multicast session is never formed here, and a later test dereferences it. It is
  unrelated to this finding: this run changed no product code at all (`git status` empty, HEAD as before), and
  earlier reports on this box record the same failure (`docs/qwen-fixes-2026-10/cluster-new-p14-386.md`,
  `cluster-new-p9-220.md`, `cluster-4926-port.md`). The other nine tests in the family pass
  (test-1-family.log, EXIT=8 for the single segfault).
- If the fleet wants the upstream comparator changed anyway, it is an upstream change: it needs an entry in
  `tests/upstream-modifications.txt`, a fourth line in `src/3rdparty/ableton-link/README.lmms` ("Local
  modifications: three, deliberate", `:66-84`), and a MANIFEST note, exactly as the three existing deviations
  have. Nothing in this tree would observe the difference.
