FIXED

# Cluster new-p9-442-port — releasing Link sync rendered one block at the wrong tempo when a tempo map is active

Finding (Luna's patrol): *Port: Releasing Link sync renders one block at the wrong tempo when a tempo map is active.*

## Verdict: REAL (before the fix, in this worktree)

The intended contract first, because the bug is a contract violation and not a matter of taste:
while a session plays, the session tempo wins the frame/tick rate, and **the map takes over again
when the song stops or sync is switched off** (`docs/LINK-SYNC.md:304-306`). "Takes over again" has
to include the block in which sync is released, otherwise that block renders at a tempo no source
of the project asks for.

| Evidence | Where |
|---|---|
| The release is a per-period verdict: the follower stops setting the rate and the period is told so (`LinkPeriod::Released`, "the follower stopped setting the rate: restore the engine's own") | `include/LinkAudioFollower.h:69-76`, verdict produced at `src/core/LinkAudioFollower.cpp:208-213` (from `disengaged()` `:197-206`, and from `engagedPeriod()`'s stopped branch `:239-244`) |
| The old release handler restored only the **engine's own** rate: it dropped the tempo-map memo and called `Engine::updateFramesPerTick()` | `src/core/Song.cpp:495` at base — `if (verdict == LinkPeriod::Released) { m_tempoMapAppliedTempo = -1; Engine::updateFramesPerTick(); }` (the removed line is in `logs/fix.patch`) |
| `Engine::updateFramesPerTick()` is `s_song->getTempo()` — the GLOBAL model, not the map's tempo at the play head | `src/core/Engine.cpp:152-157`; the map's own rate is a different call, `:161-169` |
| With a map in force the global model is only the tempo **before the map's first event** | `docs/TEMPO-MAP.md:63-68` (§3), code `src/core/Song.cpp:394-397` |
| So the release block ran at the global tempo and the map corrected it on the NEXT block only | measured, see RED below: release block `459.375` frames/tick (= 120 BPM at 44.1 kHz) while the map says 90 BPM = `612.5` |
| The block's rate is captured once, right after the follower has had its say, so the release block IS the block that rendered wrong | `src/core/Song.cpp:504-510` (`followTempoMap()` then `followLink()`), capture at `src/core/Song.cpp:574` |

### The sequence, with the numbers the test measures (44.1 kHz)

| Period | What ran | Frame/tick the period captured |
|---|---|---|
| 1. playing, map active (90 BPM) | `followTempoMap()` applies the map | 612.5 (map) |
| 2. session engaged (150 BPM) | `lockPeriod()` overrides the rate for the session | 367.5 (session) |
| 3. sync released | **before the fix**: memo dropped, `Engine::updateFramesPerTick()` → global 120 BPM | **459.375 (wrong)** |
| 4. next period | `followTempoMap()` re-applies the map | 612.5 (map) |

## Fix (product code, 2 files)

`src/core/Song.cpp:497` — the release verdict now goes through one named step:

```cpp
const auto followLink = [this](bool rolling) {
	const LinkPeriod verdict = followLinkSession(*this, rolling);
	if (verdict == LinkPeriod::Released) { restoreEngineRate(); }
	return verdict != LinkPeriod::Hold;
};
```

`src/core/Song.cpp:1586-1602` (declared `include/Song.h:840-846`):

```cpp
void Song::restoreEngineRate()
{
	m_tempoMapAppliedTempo.store( -1, std::memory_order_relaxed );
	Engine::updateFramesPerTick();
	followTempoMap();
}
```

Why this is the cause and not a patch over it: the memo drop is what makes the tempo map readable
for this block again (`followTempoMap()` early-returns while the memo still holds the tempo the map
applied before the session took the rate over, `src/core/Song.cpp:1579`); the engine's own rate
is then the right answer for a project with no map (a map that is empty or inactive writes nothing —
`followTempoMap()`'s byte-identity rule, `src/core/Song.cpp:1543-1583`); and an active map overwrites
it with its tempo at the play head in the same block, which is the part the engine alone cannot do.
Both engine writes are relaxed atomic stores of one float; the map read is the same bounded, pinned,
lock-free read every playing block already makes.

### Callers, siblings and the wider types (checked, consistent)

- The release verdict reaches `Song::processNextBuffer()` from both of its `followLink()` calls — the
  `!m_playing` early return (`src/core/Song.cpp:502`) and the playing path (`:507`) — so a release
  while stopped gets the same treatment through the same lambda; no second call site was left behind.
- `LinkPeriod::Released` is produced in exactly two places, both inside the follower
  (`src/core/LinkAudioFollower.cpp:205` via `disengaged()`, `:243` via `releaseRate()` in the
  stopped-transport branch of `engagedPeriod()`); neither knows about the tempo map and neither
  changed.
- The other `LinkPeriod` values are untouched: `Off` still does nothing, `Following` still renders
  the block the session shaped, `Hold` still renders nothing.
- `AbletonLinkBridge::setEnabled(false)` (`src/core/AbletonLinkBridge.cpp:106-116`) and the bridge
  destructor remain the only ways a release is triggered; both only clear the engaged flag and let
  the audio thread take the released period — unchanged, and covered by the existing bridge tests.
- The other writers of the frame/tick scalar keep their own behaviour: the tempo-model change path
  (`src/core/Song.cpp:394-399`), the map follower (`:1543`), `clearProject()` (`:1900-1905`) and
  `Engine::updateFramesPerTick*` itself (`src/core/Engine.cpp:152`,`:161`) are untouched.
- Wider type: `m_tempoMapAppliedTempo` stays `std::atomic<int>` with the same `-1` sentinel
  (`include/Song.h:871-874`); no new state, no new field, no new flag.

## Regression test

`tests/src/core/LinkPhaseLockTest.cpp` — the existing test file for the Link follower (a fork file,
already in `tests/fork-sources.txt:2928`). Two new slots plus a helper:

- `releasingSyncRunsTheReleaseBlockAtTheTempoMapsTempo()` (`:615`)
- `releasingSyncWithoutATempoMapRestoresTheEnginesOwnTempo()` (`:647`)
- helpers `framesPerTickFor()` (`:144`, the engine's own expression transcribed, as
  `tests/src/core/TempoMapTest.cpp:85` already does), `installTempoMap()` (`:151`),
  `fourPeriodsAroundRelease()` (`:185`) — four periods driven through `Song::processNextBuffer()`,
  the engine's own call, each rate read straight after the period that captured it.

Deterministic: no clock, no sleep, no thread, no tolerance. The values are injected — the global
tempo, the single-event map at tick 0 and the session's own tempo are three different integers, so
the scalar says which source a period used; the expected rates are computed from the engine's
expression, not read back from the code under test.

Test matrix:

| Path | Slot | Assertion |
|---|---|---|
| normal (map in force) | `releasingSyncRunsTheReleaseBlockAtTheTempoMapsTempo` | periods 1..4 = map, session, **map (the release block)**, map |
| sibling (no map) | `releasingSyncWithoutATempoMapRestoresTheEnginesOwnTempo` | periods = engine's own, session, **engine's own on the release block**, engine's own |
| failure | same two slots | the release block's rate is asserted directly; with the fix reverted it is `459.375` instead of `612.5` |
| reconfiguration | `settled` after the release | the block after the release does not move again (no late correction, no second wrong block) |
| exhaustion | n/a | the fix adds no bounded resource: no queue, no counter, no limit, nothing to exhaust |
| audio thread | n/a — argued | `restoreEngineRate()` runs on the render thread and adds two relaxed atomic stores, the `Engine::updateFramesPerTick()` call the release path already made, and a `followTempoMap()` that is the documented bounded/pinned read (`include/TempoMap.h:285-289`): no allocation, no free, no lock, no wait, no log, no Qt call. The file's own realtime test `theFollowerPeriodDoesNotAllocate` (64 periods, allocation count must be 0) still passes in the same binary |
| platforms | — | no platform-specific code; the test uses the process-free `AbletonLinkSession(bpm)` value object (never `enable(true)`), so no multicast, no sockets. Qt 5 and MSVC see the same headers (`TempoMap.h`, `TimePos.h`, `AbletonLinkSession.h`, `LinkAudioFollower.h`), no Qt-6-only API |

## Commands and exit codes (copied from the logs in `.../runs/new-p9-442-port.r2/logs`)

RED (test first, product code untouched):

| Command | Exit | Log |
|---|---:|---|
| `cmake --build build --target LinkPhaseLockTest -j4` | 0 | `build-1-red.log` |
| `ctest -R '^LinkPhaseLockTest$' --output-on-failure` (from `build/tests`) | **8** — `FAIL! releasingSyncRunsTheReleaseBlockAtTheTempoMapsTempo 'rates.released == framesPerTickFor(rate, kMappedTempo)' returned FALSE. (the release block ran at 459.375 frames/tick; the tempo map's 90 BPM is 612.5)` | `test-1-red.log` |

GREEN (fix applied):

| Command | Exit | Log |
|---|---:|---|
| `cmake --build build --target LinkPhaseLockTest -j4` | 0 | `build-2-green.log` |
| `ctest -R '^LinkPhaseLockTest$' --output-on-failure` | **0** — `100% tests passed out of 1` | `test-2-green.log` |
| `cmake --build build --target zene TempoMapTest AbletonLinkSessionTest AbletonLinkAllocatorTest AbletonLinkInteropTest AbletonLinkContextStopTest AbletonLinkWorkDispatcherTest AbletonLinkEsp32RunnerTest -j4` (Song.h changed) | 0 | `build-3-family.log` |
| `cmake --build build --target TempoMapPersistenceTest -j4` then `ControlTempoMapCommandsTest SongEmptyLoopRangeTest TelemetryTransportTest TapTempoTest SessionTransportBarTest LinkAudioStreamTest LinkAudioCodecTest CollabTransportTest -j4` (an earlier family run had them `Not Run` — the binaries had not been built) | 0 / 0 | `build-4-persist.log`, `build-5-family-more.log` |
| `ctest -R '^(TempoMapTest\|TempoMapPersistenceTest\|LinkPhaseLockTest\|LinkAudioStreamTest\|LinkAudioCodecTest\|AbletonLinkAllocatorTest\|AbletonLinkInteropTest\|AbletonLinkEsp32RunnerTest\|AbletonLinkWorkDispatcherTest\|AbletonLinkContextStopTest\|SongEmptyLoopRangeTest\|TelemetryTransportTest\|TapTempoTest\|ControlTempoMapCommandsTest\|SessionTransportBarTest\|CollabTransportTest)$' --output-on-failure` | **0** — 16/16 passed | `test-5-family.log` |

Procedure step 4b (revert → fail, re-apply → pass), on the delivered test:

| Command | Exit | Log |
|---|---:|---|
| `git diff -- include/Song.h src/core/Song.cpp > .../logs/fix.patch` | 0 | `fix.patch` |
| `git apply -R .../logs/fix.patch` | 0 | — |
| `cmake --build build --target LinkPhaseLockTest AbletonLinkSessionTest -j4` | 0 | `build-6-reverted.log` |
| `ctest -R '^(LinkPhaseLockTest\|AbletonLinkSessionTest)$' --output-on-failure` | **8** — the new test fails with the same `459.375` vs `612.5` | `test-6-without-fix.log` |
| `git apply .../logs/fix.patch` | 0 | — |
| `cmake --build build --target LinkPhaseLockTest zene -j4` | 0 | `build-7-reapplied.log` |
| `ctest -R '^LinkPhaseLockTest$' -V` | **0** — `Totals: 18 passed, 0 failed, 0 skipped, 0 blacklisted`; both new slots `PASS` | `test-7-with-fix.log` |

Final code (after the last comment edit), rebuilt and re-run:

| Command | Exit | Log |
|---|---:|---|
| `cmake --build build --target LinkPhaseLockTest zene TempoMapTest -j4` | 0 | `build-8-final.log` |
| `ctest -R '^(LinkPhaseLockTest\|TempoMapTest\|TempoMapPersistenceTest)$' --output-on-failure` | **0** — 3/3 passed | `test-8-final.log` |

Gates (`python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`, unpiped):

```
feature-check kads-new-p9-442-port (base 34b5e30a2, 4 changed files; logs in .../build/feature-check)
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

EXIT=0 (`gates-1.log`). Registration: `tests/upstream-modifications.txt` gains one line for
`include/Song.h` and one for `src/core/Song.cpp` (both inherited files); the test file is a fork
source already listed in `tests/fork-sources.txt`. Undo and commands: no control command added or
removed, no undo step recorded (the fix writes the engine's frame/tick scalar and the follower memo,
never the tempo model, so no journalling interaction and no `undone_commands` involvement).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted (`git apply -R logs/fix.patch`, exit 0), rebuilt (`build-6-reverted.log`, exit 0), and
  `ctest -R '^(LinkPhaseLockTest|AbletonLinkSessionTest)$'` gave **exit 8** with
  `the release block ran at 459.375 frames/tick; the tempo map's 90 BPM is 612.5`
  (`test-6-without-fix.log`). Re-applied (`git apply logs/fix.patch`, exit 0), rebuilt
  (`build-7-reapplied.log`, exit 0), and `ctest -R '^LinkPhaseLockTest$' -V` gave **exit 0**,
  `Totals: 18 passed, 0 failed, 0 skipped` with both new slots `PASS` (`test-7-with-fix.log`). The
  original RED run before any product change is `test-1-red.log` (exit 8, same numbers).
- **The test is deterministic: no wall-clock timing, sleeps or races.** It injects the values: the
  global tempo (120), the single-event tempo map (90, tick 0) and the session tempo (150) are set by
  the test, and the expected frame/tick rates are computed from the engine's own expression
  (`tests/src/core/LinkPhaseLockTest.cpp:144`), not read back. The periods are driven synchronously
  through `Song::processNextBuffer()` on the test's own thread with the audio device's processing
  stopped (`Engine::audioEngine()->audioDev()->stopProcessing()`), exactly as `TempoMapTest` does;
  there is no thread, no seam that waits, no timer and no tolerance window. The Link session is a
  value object that is never enabled, so no network and no peer discovery is involved.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked
  and stays consistent.** See "Callers, siblings and the wider types" above: both `followLink()`
  call sites of the release verdict go through the one new step, both producers of
  `LinkPeriod::Released` (`src/core/LinkAudioFollower.cpp:205`, `:243`) are unchanged and unaware of
  the map, the other three `LinkPeriod` values are untouched, the bridge's two release triggers are
  unchanged, and the other writers of the frame/tick scalar (tempo model change, map follower,
  `clearProject()`) keep their behaviour. The no-map sibling is pinned by
  `releasingSyncWithoutATempoMapRestoresTheEnginesOwnTempo()` so the fix cannot silently replace the
  engine's own rate with something else in that case.
- **No collateral damage.** No serialisation, save format, command schema or result key changed:
  the fix touches only the runtime frame/tick scalar and the follower memo, so old projects load and
  save exactly as before (the tempo-map persistence suite `TempoMapPersistenceTest` and
  `ControlTempoMapCommandsTest` pass, `test-5-family.log`). No limit or check was added, so no
  caller can be newly rejected. Behaviour outside the release block is unchanged: with no session
  engaged the code path is the same one relaxed load it was, and with a session engaged every
  non-released period keeps the session's rate (asserted as period 2 in both new slots). Family
  16/16 pass (`test-5-family.log`, exit 0), and the final binaries pass `TempoMapTest`,
  `TempoMapPersistenceTest`, `LinkPhaseLockTest` (`test-8-final.log`, exit 0).
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED. The code that
  made it REAL is in "Verdict" above (`src/core/Song.cpp:495` at base,
  `src/core/Engine.cpp:152-157`, `docs/TEMPO-MAP.md:63-68`), and the reverted run reproduces the
  defect (`test-6-without-fix.log`).
- **Realtime / undo / commands.** `restoreEngineRate()` runs on the render thread and adds two
  relaxed atomic stores, the `Engine::updateFramesPerTick()` call the release path already made, and
  one `followTempoMap()` (bounded pinned read — `include/TempoMap.h:285-289`, taken by every playing
  period already). No allocation, free, lock, wait or log is added; the binary's own allocation test
  `theFollowerPeriodDoesNotAllocate` still passes (`test-7-with-fix.log`, `Totals: 18 passed`). No
  control command was added (`ControlCommandsSnapshot` untouched), and no undo step is recorded or
  coalesced differently.

## Other findings (not fixed here — outside this cluster)

- `AbletonLinkSessionTest` segfaults on this host in `twoParticipantsFormOneSession`, **before and
  after this change**: it is the same SIGSEGV in the reverted run (`test-6-without-fix.log`, test
  `#707`, exit 8) and in the fixed run. The test's `joinBoth()` helper calls `QSKIP` from a
  non-slot void function (`tests/src/core/AbletonLinkSessionTest.cpp:213-227`, `QSKIP` at `:215`), which in Qt only
  returns from the helper, so the caller carries on with `m_a`/`m_b` still null and
  `m_a->numPeers()` dereferences null (stack: `lmms::AbletonLinkSession::numPeers() const`, rdi=0).
  It is reachable here because the host reports that it does not deliver the multicast probe
  (`attempted=1 ... not started`), i.e. an environmental skip that then crashes. Not caused by this
  fix and not touched by it.
