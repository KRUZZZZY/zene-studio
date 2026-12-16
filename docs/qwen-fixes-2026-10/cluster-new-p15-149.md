FIXED

# cluster new-p15-149 — an oversized tap push undercounts frames written

Finding (Luna, `new:needs_context`): when `count > Capacity`, `PhaseScopeTap::push()` stores only `Capacity`
samples — right for the ring — but advances `m_head` by `Capacity` too, so `written()` does not report the
frames pushed as its API comment promises. Push 5000 frames after choosing a channel: `written()` reports
4096, and later counts stay 904 short. The finding points at `src/core/PhaseScopeTap.cpp:78`; the line that
moved it is `src/core/PhaseScopeTap.cpp:73` before this fix.

## Verdict: REAL, fixed at the cause

The contract, in the header that defines the API:

- `include/PhaseScopeTap.h:96-97` — `written()`: "Frames pushed since the channel was chosen (0 until the
  producer takes the reset) …".
- `include/PhaseScopeTap.h:98-102` — it returns `m_head` and nothing else.
- The count is user-visible, not an internal: `src/gui/ControlCommandsMixerView.cpp:313` answers
  `window.phase_scope`'s `frames_seen` from `PhaseScopeTap::instance().written()`, documented at `:327-330`
  as "the frames the view's tap has been fed since it was pointed at the channel".

The pre-fix code (`src/core/PhaseScopeTap.cpp`, before this commit):

- `:60` — `first = count > Capacity ? count - Capacity : 0`: only the newest `Capacity` frames are written.
- `:65` — `m_reserved.store(head + (count - first), …)`.
- `:69` — `slot = (head + i - first) & Mask`.
- `:73` — `m_head.store(head + (count - first), …)`.

`head + (count - first)` is `head + min(count, Capacity)`, so a 5000-frame push moved the counter by 4096 and
every later count inherited the 904-frame deficit. The ring content itself was right (the slot rule and the
counter agreed with each other); only the count was wrong. The red runs below show exactly 4096 for a
5000-frame push and 4224 for 5000 + 128.

Reach, stated plainly: `push()` takes any `f_cnt_t` count and documents itself for "the newest frames of the
block", so the contract must hold for every count it accepts — the finding's 5000-frame push is a direct call
to it. The one caller in the tree today, `mixerstrip::updateMeters` (`src/core/MixerStrip.cpp:324`), is handed
the render period, which `AudioEngine` caps at `DEFAULT_BUFFER_SIZE` = 256 frames (`include/AudioEngine.h:77`,
`src/core/AudioEngine.cpp:491`), so no running project misreports `frames_seen` today. This is a latent
contract defect in the tap, not a live misreport — still a defect, and the cheapest moment to fix it.

## The fix — `src/core/PhaseScopeTap.cpp`

- `:63` — `first` unchanged: the ring still keeps only its newest `Capacity` frames.
- `:68` — `m_reserved.store(head + count, …)`, `:76` — `m_head.store(head + count, …)`: the head is the number
  of frames pushed, as `written()` promises.
- `:72` — `slot = (head + i) & Mask`: each kept frame sits at the ring position its own frame index gives it,
  so `latest()` (`start = m_head - count`, then `(start + i) & Mask`) still finds the newest `count` frames in
  order, including across the wrap.

For every push the ring can hold (`count <= Capacity`, i.e. `first == 0`) both expressions reduce to the old
ones, so the normal path is byte-for-byte the same arithmetic. The only changed case is `count > Capacity`.
`m_reserved` — the end of the push in progress that `latest()` compares its window against
(`m_reserved - start <= Capacity`) — is now the true end of the push: a reader during it is refused, exactly
as before, and after it the full window is accepted (the ring content was already right there).

Nothing runs on the audio thread that did not before: no allocation, no lock, no call, no logging — three
integer additions and one changed `& Mask` operand. `written()`, `latest()`, `setChannel()` and `reset()` are
untouched, no header changed, and no command, undo entry or serialized field was added.

## Regression tests — `tests/src/core/PhaseScopeTapTest.cpp`

- `anOversizedPushCountsEveryFrameItWasGiven()` (`:172`) — choose a channel, push 5000 frames (the finding's
  numbers), then `QCOMPARE(tap().written(), count)` and the newest `Capacity` frames (904 … 4999, left and
  right) read back through `latest()` in order.
- `anOversizedPushLeavesTheLaterCountsExact()` (`:192`) — an oversized push followed by a normal one:
  `written()` is 4324, not 4224; the newest 128 frames are the second push; a channel change after an
  oversized push reports 0 and then counts the new channel from 0 (the reconfiguration path).
- `anOversizedPushAllocatesNothing()` (`:214`) — the oversized path through the allocation probe:
  `test::tlAllocationCount == 0` (the audio-thread rule, for the loop this fix touches).

Test matrix the fix had to satisfy, and where each row lives:

| path | test |
| --- | --- |
| normal push (`count <= Capacity`), wrapping, ordering | `itKeepsTheChosenChannelsNewestFramesInStereo`, `theRingKeepsTheNewestWhenItWraps` (existing, still pass) |
| the failure: oversized push counts short | `anOversizedPushCountsEveryFrameItWasGiven` (new, red → green) |
| exhaustion: ring full, oversized + normal, wrap | `anOversizedPushLeavesTheLaterCountsExact` (new, red → green) |
| reconfiguration: channel change after an oversized push | `anOversizedPushLeavesTheLaterCountsExact` (new) and `choosingAnotherChannelForgetsTheOld` (existing) |
| audio-thread constraints: no allocation on the oversized path | `anOversizedPushAllocatesNothing` (new), `pushingAllocatesNothing` (existing) |
| no torn frame for a racing reader / channel change | `aRacingReaderNeverSeesATornFrame`, `aChannelChangeDuringACopyIsRefusedNotMixed` (existing, still pass) |

## Commands and exit codes (all logs in `~/.config/kads/zene/state/runs/new-p15-149.r1/logs/`)

Prerequisites: `build/` is configured (`Unix Makefiles`, `RelWithDebInfo`, Qt 6.12.0) and the test target
`PhaseScopeTapTest` exists in `tests/CMakeLists.txt:597`. It was not built yet in this build tree, so it was
built first.

| # | command | exit | log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target PhaseScopeTapTest -j4` | 0 | `build-1.log` (ends `[100%] Built target PhaseScopeTapTest`; process exit 0) |
| 2 | `cd build/tests && ctest -R '^PhaseScopeTapTest$' --output-on-failure` | 0 | `test-0-baseline.log` — `1/1 Passed`, before any change |
| 3 | `cmake --build build --target PhaseScopeTapTest -j4` (tests added, product unchanged) | 0 | `build-2-red.log` |
| 4 | `cd build/tests && ctest -R '^PhaseScopeTapTest$' --output-on-failure` | **8** | `test-1-red.log` — `FAIL! anOversizedPushCountsEveryFrameItWasGiven … Actual (tap().written()): 4096 Expected (count): 5000`; `FAIL! anOversizedPushLeavesTheLaterCountsExact … Actual 4224 Expected 4324` |
| 5 | `cmake --build build --target zene PhaseScopeTapTest -j4` (with the fix) | 0 | `build-3-green.log` |
| 6 | `cd build/tests && ctest -R '^PhaseScopeTapTest$' --output-on-failure` | 0 | `test-2-green.log` — `1/1 Passed` |
| 7 | `./PhaseScopeTapTest` (from `build/tests`, verbose) | 0 | `test-3-green-verbose.log` — 14 passed, 0 failed, 0 skipped |
| 8 | `cmake --build build --target TunerTapTest MixerMeteringTest -j4` | 0 | `build-4-family.log` — the two family binaries were not built in this tree; `test-4-family.log` is the run **before** this build and says `Not Run` for both (no executable) |
| 9 | `cd build/tests && ctest -R '^(PhaseScopeTapTest\|TunerTapTest\|MixerMeteringTest)$' --output-on-failure` | 0 | `test-5-family.log` — 3/3 passed (TunerTapTest, PhaseScopeTapTest, MixerMeteringTest) |

### 4b — the test catches the bug

| # | command | exit | log |
| --- | --- | --- | --- |
| 10 | `git diff -- src/core/PhaseScopeTap.cpp > …/logs/fix.patch && git apply -R …/logs/fix.patch` | `REVERSE_EXIT=0` | product fix reversed, test kept |
| 11 | `cmake --build build --target PhaseScopeTapTest -j4` | `BUILD_EXIT=0` | `build-5-reversed.log` |
| 12 | `cd build/tests && ctest -R '^PhaseScopeTapTest$' --output-on-failure` | `CTEST_EXIT=8` | `test-6-reversed.log` — `Actual (tap().written()): 4096 Expected (count): 5000` and `Actual 4224 Expected 4324`; the red run reaches the reported behaviour, not a build error |
| 13 | `git apply …/logs/fix.patch` | `APPLY_EXIT=0` | fix restored |
| 14 | `cmake --build build --target zene PhaseScopeTapTest -j4` | `BUILD_EXIT=0` | `build-6-restored.log` |
| 15 | `cd build/tests && ctest -R '^PhaseScopeTapTest$' --output-on-failure` | `CTEST_EXIT=0` | `test-7-restored.log` — `100% tests passed out of 1` |
| 16 | `cmake --build build --target zene PhaseScopeTapTest -j4` (final tree) | `BUILD_EXIT=0` | `build-7-final.log` |
| 17 | `./PhaseScopeTapTest` then `ctest -R '^(PhaseScopeTapTest\|TunerTapTest\|MixerMeteringTest)$' --output-on-failure` (final tree) | `BINARY_EXIT=0`, `CTEST_EXIT=0` | `test-8-final.log` — 14 passed / 0 failed / 0 skipped; 3/3 ctest passed |

(The `EXIT=` values printed for steps 2 and 4 were shown on the shell line, not appended to those logs; every
`*_EXIT=` value above is the last line of the named log.)

## Gates — `feature_check.py`

```
FEATURE_CHECK_LOG_DIR=…/logs/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
```

`gates-2.log` (final tree: fix, tests, this report — `gates-1.log` is the same table over the two code files
only, and `gates-3.log` is the same table again on the committed tree):

```
feature-check kads-new-p15-149 (base 8e48d6bd3, 3 changed files; logs in …/logs/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
GATES_EXIT=0
```

Registration needed no edit: `src/core/PhaseScopeTap.cpp` is already in `tests/fork-sources.txt:2216` and
`tests/src/core/PhaseScopeTapTest.cpp` at `:3025`, and the fork-sources gate passes on that.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted
   with `git apply -R` of `fix.patch` (step 10, `REVERSE_EXIT=0`), rebuilt (step 11, `BUILD_EXIT=0`), run
   (step 12, `CTEST_EXIT=8`) — `anOversizedPushCountsEveryFrameItWasGiven` sees `written()` 4096 for 5000
   frames and `anOversizedPushLeavesTheLaterCountsExact` sees 4224 for 4324, both in
   `logs/test-6-reversed.log`. Restored (step 13, `APPLY_EXIT=0`), rebuilt (step 14, `BUILD_EXIT=0`), run
   (step 15, `CTEST_EXIT=0`, `logs/test-7-restored.log`). The same two tests also failed before the fix was
   ever written (`logs/test-1-red.log`, exit 8).
2. **The test is deterministic.** No timing, sleep or thread is used: each new test sets a channel on the
   singleton tap, pushes frames from a locally built `ramp()` (injected values, left = base + i, right =
   -(base + i)), and asserts on `written()` and on the frames `latest()` returns. The narrowing in the
   finding is a pure arithmetic property of `push()`, not a race; the existing threaded tests
   (`aRacingReaderNeverSeesATornFrame`, `aChannelChangeDuringACopyIsRefusedNotMixed`) are the ones that guard
   the concurrency, and they still pass (step 9). `anOversizedPushAllocatesNothing` counts allocations in the
   calling thread only around the `push()` call.
3. **The fix is at the cause and complete; callers and siblings checked.** Caller of `push()`:
   `src/core/MixerStrip.cpp:324` pushes the render period (≤ 256 frames, `include/AudioEngine.h:77`), so it
   never reaches `Capacity` and its arithmetic is the pre-fix arithmetic; the changed path is reached only
   through the tap's own API, which accepts any count (the finding's 5000-frame push).
   Consumers of `written()`: `src/gui/PhaseScopeView.cpp:193-198` (`count = min(written, Shown)`, a
   `written != m_lastWritten` refresh test — both stay correct with a monotone, honest count) and
   `src/gui/ControlCommandsMixerView.cpp:313` (`frames_seen`, the agent-visible count the fix corrects).
   `latest()` was not changed and its `start = m_head - count` rule is what the slot rule now matches.
   Sibling: `src/core/TunerTap.cpp:53-70` has the same `count - first` shape but exposes no written()-style
   counter — its `m_head` is a ring position that its own slot rule matches, so no contract is broken there
   (see Other findings).
4. **No collateral damage.** No serialized data, project file, undo entry or command changes: the tap is
   runtime-only state in a static ring, so old projects load and render as before. No limit or check was
   added, so nothing new can reject a caller. For `count <= Capacity` the head and slot expressions reduce to
   the pre-fix ones, which is why the existing tests of this file (wrapping, ordering, channel change,
   allocations, racing reader) pass unchanged, as does the real-mixer `MixerMeteringTest` and the sibling
   `TunerTapTest` (step 9).
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not claimed: the verdict is FIXED, and the pre-fix code is
   quoted above from `git diff` of this commit, with the red logs showing the 4096 and 4224 counts.

## Other findings

- `src/core/TunerTap.cpp:53-70` — the same "advance by `count - first`" shape, checked and **not** the same
  bug: the tuner exposes no `written()`-style counter, so its `m_head` is a ring position, not a frame count,
  and `latest()` reads it with the same `(start + i) & Mask` rule the push writes with. Its oversized-push
  overrun check (`TunerTap.cpp:88`) is conservative rather than wrong: with `Capacity` 8192, a 9000-frame push
  starting at head 10000 stores `m_reserved` 18192, and a reader's window start `10000 - requested` gives
  `reserved - start = 8192 + requested > 8192`, so the copy is refused while the push runs. No change proposed;
  recorded so nobody "fixes" the sibling by reflex.
- `docs/MIXER-METERING.md:96-100` lists what `PhaseScopeTapTest` holds and does not name the oversized-push
  case. Left as it is: the document describes the tap's behaviour, which this fix corrects rather than changes,
  and the test file is the record of the new coverage.
