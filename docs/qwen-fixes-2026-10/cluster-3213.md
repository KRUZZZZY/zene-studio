FIXED

# Cluster 3213: a NaN session tempo bypassed the clamp

## Verdict and evidence

REAL. `LinkSyncEngine::setSessionTempo(double)` is public (`include/LinkSync.h:248`) and, on
the base commit, validated nothing:

- Model fallback: `setSessionTempo` (`src/core/LinkSync.cpp:234`) calls
  `declareTempo`, whose clamp is `m_tempo = std::clamp(bpm, link::MinSessionTempo,
  link::MaxSessionTempo);` (`src/core/LinkSync.cpp:283`). `std::clamp` cannot constrain NaN -
  both of its comparisons are false, so it returns the NaN it was given - and the NaN was
  stored as the session tempo, bumped the revision, and was then handed to
  `std::lround` in `applyTempoToEngine` (`src/core/LinkSync.cpp:312`).
- Ableton backend (the default in this build): the same entry stored `m_tempo = bpm` and
  called `AbletonLinkBridge::declareTempo` (`src/core/AbletonLinkBridge.cpp:140`), which
  commits the NaN into the Link session (`commitTempo`, `src/core/AbletonLinkBridge.cpp:196`)
  and drives the engine through `engineTempoFor`'s `std::lround`
  (`src/core/AbletonLinkBridge.cpp:60`).

The intended contract is stated three times in the surrounding code, and each one already
refuses a non-finite tempo: the wire decoder rejects an announcement outside the session
range and says so - "The tempo range also refuses NaN and infinity"
(`src/core/LinkSyncWire.cpp:101`); the command handler refuses with
`!(requested >= link::MinSessionTempo && requested <= link::MaxSessionTempo)`
(`src/core/ControlCommandsLink.cpp:502`), a form NaN cannot pass; and the engine's own tempo
validation documents "Outside it, or not a number, false with @a error - before anything is
written" (`src/core/ControlCommandsSession.cpp:395-403`). Only the public engine method the
command calls was missing that check.

Reproduced before the fix (see exit codes below): `setSessionTempo(nan)` stored a session
tempo of `nan`, advanced the revision and moved the engine tempo from 120 to 10 (the
`lround`/clamp path).

Fix, at the cause, before either backend is touched (`src/core/LinkSync.cpp:241`):

```cpp
	if (!std::isfinite(bpm))
	{
		return;
	}
```

A refusal writes nothing: the session tempo, the revision, `tempo_is_local` and the engine
tempo all stay as they were. Finite values, including finite out-of-range ones, keep their
old behaviour (clamped, not refused) - asserted by the same test.

## Test matrix

| Case | Where it is covered |
|---|---|
| Normal path - a finite session tempo is still declared and adopted | Existing slots `theNewestDeclarationWins`, `adoptionPlacesTheSharedBeatPhase`, `reEnablingKeepsTheSharedBeat` (all green); the new slot ends by declaring `link::MinSessionTempo - 10` and asserting it clamps to `MinSessionTempo` and advances the revision by one |
| Failure - NaN, +inf and -inf are refused and nothing moves | `nonFiniteSessionTempoIsRefusedAtTheModel` (`tests/src/core/ControlLinkCommandsTest.cpp:496`): session tempo finite and unchanged, revision unchanged, `tempo_is_local` unchanged, `link.get_state`'s `session_tempo` unchanged, engine tempo unchanged |
| Exhaustion | `thePeerTableIsBoundedAndQuietPeersLeave` (green, unchanged); a refused declaration also touches no peer, because the guard returns before `rebase`/`rememberPeer` |
| Reconfiguration - disable/re-enable keeps working | `reEnablingKeepsTheSharedBeat` (green); the new slot starts from a fresh disable/enable so the value it compares against is the engine's own current tempo |
| Audio thread | Nothing new runs there. `include/LinkSync.h` states the facade and both UI-side backends are UI-thread only; the guard is a branch on a `double` - no allocation, lock, wait or log. The audio-thread half (`LinkAudioFollower`) is not on this path |
| Supported platforms | `std::isfinite` from `<cmath>` (C++11, present on MSVC and Qt 5 builds); no platform-specific code, no Qt-6-only API, no test that names a path |

The test target is registered with `ENVIRONMENT "...;ZENE_LINK_BACKEND=zene-link-style"`
(`tests/CMakeLists.txt`), so it proves the model. Running the binary without ctest's
environment selects the Ableton backend, where eight pre-existing slots in this file fail on
their model assertions (log `test-2-red-all.log`); that is why every run below goes through
ctest or sets the pinned variable.

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/3213.r1/logs/`. Every EXIT below is
the last line of the named log.

| Command | Log | EXIT |
|---|---|---|
| `{ cmake --build build --target ControlLinkCommandsTest -j4; echo EXIT=$?; }` | build-0-baseline.log | 0 |
| RED with the test in place, product code unmodified: `{ cmake --build build --target ControlLinkCommandsTest -j4; echo EXIT=$?; }` | build-1-red.log | 0 |
| `{ ZENE_LINK_BACKEND=zene-link-style ./ControlLinkCommandsTest nonFiniteSessionTempoIsRefusedAtTheModel; echo EXIT=$?; }` (from `build/tests`) | test-3-red-slot-pinned.log | 1 (`'std::isfinite(sessionTempo)' returned FALSE. (setSessionTempo(nan) stored a session tempo of nan)`) |
| `{ ctest -R '^ControlLinkCommandsTest$' --output-on-failure; echo EXIT=$?; }` (from `build/tests`, pre-fix: 1 of 1 failed, 15 slots passed) | test-4-red-ctest.log | 8 |
| GREEN: `{ cmake --build build --target ControlLinkCommandsTest -j4; echo EXIT=$?; }` | build-2-green.log | 0 |
| `{ ZENE_LINK_BACKEND=zene-link-style ./ControlLinkCommandsTest nonFiniteSessionTempoIsRefusedAtTheModel; echo EXIT=$?; }` | test-5-green-slot.log | 0 |
| `{ ctest -R '^ControlLinkCommandsTest$' --output-on-failure; echo EXIT=$?; }` | test-6-green-ctest.log | 0 |
| 4b: `{ git diff -- src/core/LinkSync.cpp > .../fix.patch; echo "diff EXIT=$?"; }` | patch-ops-2.log (line 1) | 0 |
| 4b: `{ git apply -R .../fix.patch; echo "reverse-apply EXIT=$?"; }` | patch-ops-2.log (line 2) | 0 |
| 4b: `{ cmake --build build --target ControlLinkCommandsTest -j4; echo EXIT=$?; }` with the fix reversed | build-8-reversed2.log | 0 |
| 4b: `{ ZENE_LINK_BACKEND=zene-link-style ./ControlLinkCommandsTest nonFiniteSessionTempoIsRefusedAtTheModel; echo EXIT=$?; }` with the fix reversed | test-15-reversed2-slot.log | 1 (`'std::isfinite(sessionTempo)' returned FALSE. (setSessionTempo(nan) stored a session tempo of nan)`) |
| 4b: `{ git apply .../fix.patch; echo "re-apply EXIT=$?"; }` | patch-ops-2.log (line 3) | 0 |
| 4b: `{ cmake --build build --target ControlLinkCommandsTest zene -j4; echo EXIT=$?; }` with the fix restored | build-9-restored2.log | 0 |
| 4b: `{ ZENE_LINK_BACKEND=zene-link-style ./ControlLinkCommandsTest nonFiniteSessionTempoIsRefusedAtTheModel; echo EXIT=$?; }` with the fix restored | test-16-restored2-slot.log | 0 |
| 4b: `{ ctest -R '^ControlLinkCommandsTest$' --output-on-failure; echo EXIT=$?; }` with the fix restored | test-17-restored2-ctest.log | 0 |
| `{ cmake --build build --target zene -j4; echo EXIT=$?; }` | build-5-zene.log | 0 |
| `{ ctest -R 'ControlLink' --output-on-failure; echo EXIT=$?; }` (ControlLinkCommandsTest passed; ControlLinkSync and ControlLinkInterop skipped by their own SKIP_RETURN_CODE 77 because this host delivers no multicast datagram) | test-10-link-family.log | 0 |
| `{ python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>; echo EXIT=$?; }` | gates-1.log | 0 (RESULT: PASS, no FAIL rows) |

The 4b pair is the one that proves the test catches the bug: reversed `EXIT=1`, restored
`EXIT=0`, same binary target, same command. `fix.patch` holds only the product hunk
(`src/core/LinkSync.cpp`); the test file was never part of it.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.**
   Reversed: `test-15-reversed2-slot.log` EXIT=1. Restored: `test-16-restored2-slot.log`
   EXIT=0, and the family run `test-17-restored2-ctest.log` EXIT=0. The pre-fix family run
   `test-4-red-ctest.log` shows the same slot as the only failure (15 passed, 1 skipped).
2. **Deterministic.** No sleeps, threads or clocks: the slot injects `quiet_NaN()`, `+inf`
   and `-inf` straight into `setSessionTempo`, reads the model through the public accessor
   and `link.get_state`, and reads the engine tempo through `transport.get_state`; all four
   are synchronous calls on the test thread, and no event loop runs inside the slot, so the
   service timer cannot interleave.
3. **Cause and completeness.** Every caller of `setSessionTempo`: the `link.set_session_tempo`
   handler (`src/core/ControlCommandsLink.cpp:510-512`, already range-checked before it
   calls) and its two undo lambdas, which replay values this method now guarantees are
   finite. Every path into the private `declareTempo`: `setEnabled` (Song tempo, an int) and
   `pollLocalTempo` (Song tempo, an int) cannot produce a non-finite value, which is why the
   guard sits on the public entry and covers both backends. `AbletonLinkBridge::declareTempo`
   has exactly one caller, the Ableton branch of this method. Incoming peer tempos are
   validated at the wire boundary (`src/core/LinkSyncWire.cpp:101`), unchanged.
4. **No collateral damage.** The guard refuses only non-finite values: a finite value outside
   the session range still clamps exactly as before (asserted in the new slot), and the
   command surface, its schemas and the saved-data format are untouched, so old projects load
   and the `link.*` command contract is unchanged. No control command was added.
5. **Not ALREADY-FIXED or FALSE-POSITIVE.** The base code is quoted above
   (`src/core/LinkSync.cpp:283` clamp, `:312` lround, `AbletonLinkBridge.cpp:60`), and the
   reversed-fix run demonstrates the NaN being stored, so the defect is real on this branch.
6. **Sibling check.** No `ControlCommands*` or `ControlReversibilityTable*` file changed, so
   the `link.*` siblings (`set_enabled`, `set_quantum`, `set_start_stop_sync`,
   `get_state`) are untouched and still pass in `ControlLinkCommandsTest`; the engine-side
   siblings `setQuantum` (range check, returns false) and `setSessionTempo` (this guard,
   returns void) now refuse in the same "writes nothing" way.

## Other findings

- `tests/src/core/AbletonLinkSessionTest.cpp:124-127` segfaults on this host, and it is not
  caused by this change: `joinBoth()` calls `QSKIP` at line 215, which returns only from the
  helper, so `twoParticipantsFormOneSession` continues into `m_a->numPeers()` with a null
  session (SIGSEGV, observed stack: `lmms::AbletonLinkSession::numPeers()` with a null
  `this`, log `test-12-ableton-session.log`). The `QSKIP` fires because this host delivers no
  multicast datagram, the same reason `ControlLinkSync`/`ControlLinkInterop` skip. The binary
  is not built by the normal gate in this tree ("Not Run" in `test-11-ableton-link.log`), so
  it does not gate this branch today. Not fixed here.
- The unpinned run of `ControlLinkCommandsTest` (no `ZENE_LINK_BACKEND=zene-link-style`)
  fails eight existing slots, because the test's model assertions do not hold against the
  Ableton backend; ctest sets the variable, so the registered test is green. Listed here only
  so the raw-binary failure (`test-2-red-all.log`) is not mistaken for a regression.
