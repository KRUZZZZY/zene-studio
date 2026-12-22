ALREADY-FIXED

# Cluster new-p16-250: frozen-take state written outside the render change lock during load

new-p16-250: ALREADY-FIXED

## Verdict and evidence

The finding was real when it was written, but this branch already has the fix: commit
`5996d68bb5` ("fix(cluster 5415-port): publish a loaded frozen take under the render guard").
`git merge-base --is-ancestor 5996d68bb5 HEAD` printed `ANCESTOR_EXIT=0`, so the commit is in
this branch's history.

What the code on this branch does:

- `src/core/Track.cpp:1464-1486`: `Track::loadFrozenTake()` parses the path, the start and end
  ticks, the muted-clip vector and the region flag into a **local** `FrozenTake take`. It does
  not write `m_frozen` before the lock.
- `src/core/Track.cpp:1492-1495`: the audio file is decoded into a local `buffer` on the
  loading thread, outside the lock (on purpose: no file I/O while the render period is
  blocked).
- `src/core/Track.cpp:1502-1509`: one guarded block, `Engine::audioEngine()->requestChangesGuard()`,
  publishes `m_frozen = std::move(take)`, `m_frozenBuffer = std::move(buffer)`, the tempo-map
  fallback (`adoptTempoMapForFrozenTake`) and the voice capacity (`updateFrozenVoiceCapacity`)
  together. This is the "build off-thread, swap under the lock" design the finding asks for.
- `src/core/Track.cpp:871-875`: `Track::loadTrack` calls `clearFrozenTake()`, which takes the
  same guard (`src/core/Track.cpp:1447`), and then calls `loadFrozenTake()`.
- The render-side reader is `Track::playFrozenTake()` (`src/core/Track.cpp:1552`), called from
  `InstrumentTrack.cpp:945` and `SampleTrack.cpp:160` inside the render period, which holds
  the same change mutex. So the render thread can never see half-written take state.
- The other writers of the take already publish under the same guard: `freezeTo()`
  (`src/core/Track.cpp:1400-1419`), `unfreeze()` (`src/core/Track.cpp:1430`) and
  `clearFrozenTake()` (`src/core/Track.cpp:1447`).

The remaining writes outside the lock are not render-visible state:
`subscribeFrozenTakeSignals()` (`Track.cpp:1491`) only connects signals on the control thread,
and `collectError()` (`Track.cpp:1514`) runs after the guarded block and touches the song's
load report, not the take.

The existing regression test `FrozenTakeHandoffTest::loadedTakeIsPublishedUnderTheRenderLock`
(`tests/src/core/FrozenTakeHandoffTest.cpp:282-334`) covers exactly this scenario. It uses the
`Track::setFrozenTakeLockProbeForTest` seam to park the load after the file decode and before
`requestChangesGuard()`, then asserts that no part of the take is visible yet
(`FrozenTakeHandoffTest.cpp:332`). The test is deterministic: it synchronises with a condition
variable, not with sleeps or timing.

## Proof on this branch (this session)

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-250.r1/logs/`.

| Step | Command | EXIT | Log |
|---|---|---|---|
| Build at HEAD | `cmake --build build --target FrozenTakeHandoffTest -j4` | 0 | build-1-head.log |
| Test at HEAD | `ctest -R '^FrozenTakeHandoffTest$' --output-on-failure` (in build/tests) | 0 | test-1-head.log |
| Extract the old fix | `git show 5996d68bb5 -- src/core/Track.cpp > logs/old-fix.patch` | 0 | old-fix.patch |
| Check that the reverse applies | `git apply -R --check logs/old-fix.patch` | 0 | (none) |
| Reverse the fix | `git apply -R logs/old-fix.patch` | 0 | (none) |
| RED build | `cmake --build build --target FrozenTakeHandoffTest -j4` | 0 | build-2-red.log |
| RED test | `ctest -R '^FrozenTakeHandoffTest$' --output-on-failure` | **8** | test-2-red.log |
| Restore the fix | `git apply logs/old-fix.patch` | 0 | (none) |
| `git status --porcelain` after the restore | (no output) | 0 | (none) |
| GREEN build | `cmake --build build --target FrozenTakeHandoffTest -j4` | 0 | build-3-green.log |
| GREEN test | `ctest -R '^FrozenTakeHandoffTest$' --output-on-failure` | 0 | test-3-green.log |

RED output (test-2-red.log), verbatim:

```
FAIL!  : FrozenTakeHandoffTest::loadedTakeIsPublishedUnderTheRenderLock() '!publishedBeforeGuard' returned FALSE. (the load published the take before taking the render lock)
   Loc: [../../tests/src/core/FrozenTakeHandoffTest.cpp(332)]
Totals: 9 passed, 1 failed, 0 skipped, 0 blacklisted, 2074ms
```

GREEN output (test-3-green.log): `1/1 Test #165: FrozenTakeHandoffTest ............   Passed`,
`100% tests passed out of 1`.

No product code is changed in this cluster, and only this report is committed.

## Concurrency reasoning

TSan does not run on this machine, so the race argument rests on the design.
`AudioEngine::renderNextPeriod()` holds the change mutex for the whole period
(`src/core/AudioEngine.cpp:1221`, `std::lock_guard{m_changeMutex}`). The
`requestChangesGuard()` used by every writer of the take is that same (recursive) mutex. So
`playFrozenTake()` sees either the cleared take (between `clearFrozenTake()` and the
publication, the source plays for those periods) or the fully published take. It never sees
a mix of the two. Nothing new runs on the audio thread.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` returned
**EXIT=1** (`logs/gates-1.log`). It did not produce a PASS/FAIL table. The session's guard
refused the gate script's own baseline checkout:

```
bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2' is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12).
...
subprocess.CalledProcessError: Command '['git', '-C', '.../gate-baselines/tree', 'checkout', '-q', '--detach', '23cd3568d9...']' returned non-zero exit status
```

As the rules require, I did not work around the refusal. The gates step is **BLOCKED** in this
session by the harness, not by this change. This cluster commits only this Markdown report and
changes no product, test or registration file, so none of the gates (registration, complexity,
file length) has anything new to judge. The train re-runs the gates.

## Self-check

- **The test fails with the product change reverted and passes with it (exit codes).** This
  cluster makes no new product change. The fix being reverted is the Track.cpp part of
  `5996d68bb5`. With it reversed (`git apply -R logs/old-fix.patch`, EXIT 0),
  `ctest -R '^FrozenTakeHandoffTest$'` returned **EXIT 8**, failing at
  `FrozenTakeHandoffTest.cpp:332`. After restoring it (`git apply logs/old-fix.patch`, EXIT 0),
  the same command returned **EXIT 0**. Logs: `test-2-red.log`, `test-3-green.log`.
- **The test is deterministic.** `loadedTakeIsPublishedUnderTheRenderLock` uses the
  `LMMS_TESTING`-only seam `Track::setFrozenTakeLockProbeForTest`
  (`Track.cpp:1496-1499`). The seam parks the loader thread on a mutex and condition variable
  (`s_probeMutex` / `s_probeCv`) at the publication boundary. The test checks visibility while
  the loader is parked, then releases it while it holds the render guard. The
  `wait_for(5 s)` is only a hang guard: its result is asserted (`reached`), and the pass/fail
  decision does not depend on timing. The test has no sleeps.
- **The fix is at the cause and complete (callers and siblings).** Every writer of the take
  that the render thread can see takes `requestChangesGuard()`: `freezeTo` (`Track.cpp:1400`),
  `unfreeze` (`Track.cpp:1430`), `clearFrozenTake` (`Track.cpp:1447`) and `loadFrozenTake`
  (`Track.cpp:1503`). The only caller of `loadFrozenTake`, `Track::loadTrack`
  (`Track.cpp:873-874`), clears under the same guard. The readers, `playFrozenTake`
  (`Track.cpp:1552`, called from `InstrumentTrack.cpp:945` and `SampleTrack.cpp:160`), run
  inside `renderNextPeriod`, which holds `m_changeMutex` (`AudioEngine.cpp:1221`).
- **No collateral damage.** This cluster changes no code. Load behaviour on this branch is the
  existing behaviour. Its parse-failure, inverted-region and missing-file paths are covered by
  the freeze family tests listed under "Family run" below.
- **ALREADY-FIXED: the code that shows it.** `src/core/Track.cpp:1464-1509` (parse into the
  local `take`, decode into the local `buffer`, then one guarded publication at
  `Track.cpp:1502-1509`). Fix commit `5996d68bb5`, an ancestor of HEAD
  (`git merge-base --is-ancestor`, EXIT 0).

## Family run

| Command | EXIT | Log |
|---|---|---|
| `cmake --build build --target zene BatchFreezeTest FrozenTakeRoundTwoTest FreezeRegionRepairTest MixerBusFreezeTest MixerBusFreezeMenuTest FrozenTakeHandoffTest -j4` | 0 | build-5-family.log |
| `ctest -R 'Frozen\|Freeze' --output-on-failure` (in build/tests) | 8 | test-5-family.log |
| `ctest -R '^ControlFreezeCommandsTranscript$' -V` | 8 | test-6-transcript.log |

Result: `89% tests passed, 1 tests failed out of 9`. Six tests passed, including
FrozenTakeHandoffTest, FrozenTakeRoundTwoTest, FreezeRegionRepairTest and BatchFreezeTest. Two
were skipped: ControlFreezeTracksTranscript and ControlBusFreezeTranscript, because this build
has no audible instrument. One failed: `ControlFreezeCommandsTranscript`. Its script printed
`no audible instrument in this build: Skipped, never Passed` and exited 77, which ctest counts
as a failure because the registration lacks `SKIP_RETURN_CODE` (see Other findings). Nothing in
this cluster causes it: the worktree had no product change when it ran.

## Other findings

- `tests/CMakeLists.txt:7627-7630`: `ControlFreezeCommandsTranscript` is registered without
  `SKIP_RETURN_CODE 77`, unlike its siblings `ControlFreezeTracksTranscript`
  (`tests/CMakeLists.txt:7637-7640`) and `ControlBusFreezeTranscript`. On a build without a
  loadable instrument, its intended Skip (exit 77, as the comment at
  `tests/CMakeLists.txt:7619-7622` describes) shows up as a ctest failure. I did not fix it
  here (out of scope).
- `feature_check.py` cannot run inside a guarded lane: its baseline `git checkout --detach` is
  refused (see Gates).

Delegation: Haiku (1) built and ran FrozenTakeHandoffTest at HEAD, did the reverse-patch
RED/GREEN cycle for `5996d68bb5`'s Track.cpp change, and confirmed the tree was clean
afterwards. Haiku (2) built zene and the freeze family test targets, ran the
`Frozen|Freeze` family, and traced the transcript failure to the missing
`SKIP_RETURN_CODE`. I did the diagnosis, verified the logs and code they cited, and wrote this
report. I did not use Sonnet or DeepSeek: there was no product code or test to write, because
the bug is already fixed and its regression test already exists.
