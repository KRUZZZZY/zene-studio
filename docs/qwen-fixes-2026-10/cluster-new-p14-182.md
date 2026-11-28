FIXED

# new-p14-182: surround side channels ignored the project pan law

Round 1, on top of the train tree this branch is built on (`2a7fd9f` is an ancestor of HEAD, verified with
`git merge-base --is-ancestor 2a7fd9f HEAD` -> exit 0, so the per-frame `panBuffer` loop the checkpoint
mentions is present and was fixed too). Run key `new-p14-182.r1`.

## Verdict: REAL

`surround::processChannel` (src/core/MixerSurroundMix.cpp, was line 347 and 357) computed the side planes'
left/right balance with `balanceGains()` only. The stereo pair of the same channel goes through
`mixerstrip::applyPanMode` -> `applyPanLaw` (src/core/MixerStrip.cpp:203-223), which for a Balance-mode channel
uses `MixerOptions::gains(law, pan, ...)` whenever the project law is not Balance (MixerOptions.h:48: "the
project's pan law, which every channel's balance pan uses"). So with a centre-cut law and a centred pan the pair
was cut (e.g. -3 dB) and Ls/Rs (and Lrs/Rrs) stayed at unity.

## Fix (src/core/MixerSurroundMix.cpp)

- `#include "MixerOptions.h"` and `"MixerStrip.h"`.
- `sidePanLaw(channel)`: reads `channel.m_panModeModel`; Balance mode -> `MixerOptions::instance().panLaw()`,
  Dual/Width -> `PanLaw::Balance`. Dual and Width place the stereo pair by their own stage, which never used the
  law (MixerStrip.cpp:228-254), so their side planes keep the classic balance, unchanged.
- `sideGains(law, pan, &l, &r)`: Balance law -> `balanceGains` (bit-identical to before, no trig); otherwise
  `MixerOptions::gains`.
- `processChannel` uses `sideGains` for the held pan and inside the per-frame `panBuffer` loop.
- Old projects: the default law is Balance, so every existing project renders exactly as before.
- Realtime: the only new read is one relaxed atomic load plus the pan-mode model value the stereo path already
  reads on the same thread; nothing allocates, locks, waits or logs. No control command added. TSan does not run
  on this box; by design there is no new shared mutable state (the law is `std::atomic<int>`, relaxed).
- No file registration needed: both touched files are already listed (`tests/fork-sources.txt:2146` for
  MixerSurroundMix.cpp; SurroundTest.cpp is an existing test).

## Regression tests (tests/src/core/SurroundTest.cpp)

- `aSideChannelPanFollowsTheProjectPanLaw`: 5.1 channel, balance law keeps Ls/Rs at 1.0 at centre; constant
  power, compromise and linear give `MixerOptions::gains(law, 0)` on Ls and Rs; hard left under constant power
  keeps Ls 1 / Rs 0; Dual and Width keep Ls/Rs at 1.0 under a centre-cut law.
- `aSideChannelPanLawFollowsItsValueBuffer`: an automated (ramping) pan, every frame of Ls equals the law's gain
  for that frame's pan value.
- No sleeps or timing; the pan ramp is settled by explicit period-counter increments (`settlePan`); a guard
  (`PanLawGuard`) restores the law, pan mode, pan and format even when an assertion returns early.

## Commands (copied from my logs, folder `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-182.r1/logs`)

Build and test were run by the Haiku assistant with the commands below; I read the logs myself.

| step | command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target zene SurroundTest -j4 > build-red3.log 2>&1` | 0 |
| RED test | `cd build/tests && ctest -R SurroundTest --output-on-failure > test-red3.log 2>&1` | 8 (15 passed, 2 failed: `law 1: Ls 1, expected 0.707107` at SurroundTest.cpp:476; value-buffer test `mismatches 255, expected 0`) |
| GREEN build | `cmake --build build --target zene SurroundTest MixerStripTest MixerToolsTest MixingRoutingTest -j4 > build-green.log 2>&1` | 0 |
| GREEN family | `ctest -R 'SurroundTest\|MixerStripTest\|MixerToolsTest\|MixingRoutingTest' --output-on-failure > test-green.log 2>&1` | 0 (100%, 4/4) |
| 4b revert | `git diff -- src/core/MixerSurroundMix.cpp > fix.patch && git apply -R fix.patch` | 0 |
| 4b rebuild | `cmake --build build --target zene SurroundTest -j4 > build-revert.log 2>&1` | 0 |
| 4b test (no fix) | `ctest -R SurroundTest --output-on-failure > test-revert.log 2>&1` | 8 (same two tests fail, 15 passed, 2 failed) |
| 4b reapply | `git apply fix.patch` | 0 |
| 4b rebuild | `cmake --build build --target zene SurroundTest -j4 > build-reapply.log 2>&1` | 0 |
| 4b test (fix) | `ctest -R SurroundTest --output-on-failure > test-reapply.log 2>&1` | 0 (100%, 1/1) |

An earlier RED attempt (test-red.log, test-red2.log) failed for the wrong reason (my test left a stale pan ramp:
`rs` read 0 at the balance baseline). I fixed the test, not the product, and re-ran RED (test-red3.log above).
`theDownmixFollowsBs775` failed in the first run only as fallout of the leaked law after an early return; the
guard removed that and it passes in test-green.log.

## Gate

`python3 .../feature_check.py <worktree>` -> EXIT=1 (gates.log). It did not produce a PASS/FAIL table: it tried
`git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...` and the session's git guard refused
("not allowed in a Bunny lane"), then the script raised CalledProcessError. I did not work around the guard.
Manual check of what the gates measure: the change adds two functions of CCN 2 and one in the test file
(`runSideStage` CCN 3, `settlePan` CCN 2); no new file; `processChannel` gained no branch.

## Delegation

Haiku ran every build and ctest (RED x3, debug, GREEN family, the 4b revert/reapply sequence) and reported
exit codes; I verified each against the logs. I wrote the test and the fix myself.

## Other findings

- `feature_check.py` cannot run inside a Bunny lane because it runs `git checkout --detach` in its baseline tree,
  which the lane guard blocks.
- Dual and Width side planes keep the balance pan while their stereo pair uses its own placement (by design of
  those stages; unchanged here).

## Self-check

- **Test fails without the fix, passes with it.** Reverted `src/core/MixerSurroundMix.cpp` (`git apply -R fix.patch`,
  EXIT=0), rebuilt (EXIT=0), `ctest -R SurroundTest` EXIT=8 with `aSideChannelPanFollowsTheProjectPanLaw` and
  `aSideChannelPanLawFollowsItsValueBuffer` failing (test-revert.log); reapplied (EXIT=0), rebuilt (EXIT=0),
  `ctest -R SurroundTest` EXIT=0 (test-reapply.log). Family `SurroundTest|MixerStripTest|MixerToolsTest|MixingRoutingTest`
  EXIT=0 with the fix (test-green.log).
- **Deterministic.** No clock, sleep or thread. The test calls `surround::processChannel` directly on channel 3's
  own planes with injected unit samples; the pan ramp is settled by explicit `AutomatableModel::incrementPeriodCounter()`
  plus `valueBuffer()` reads (`settlePan`), and the expected values come from `MixerOptions::gains` itself.
- **Complete at the cause.** `balanceGains` callers: `MixerSurroundMix.cpp` processChannel (both uses, fixed) and
  `MixerSendPan.cpp:80,83` (a send's own pan, which the stereo path also pans with `balanceGains`, never with the
  law, so a surround send stays consistent with a stereo send and is not part of this finding). The stereo pair
  (`MixerStrip.cpp:203-223`) is the reference and is unchanged. Dual/Width keep the balance on the sides because
  their pair stage never used the law (MixerStrip.cpp:228-254); the test asserts that. Master side planes
  (`masterOutput`) have no pan, so there is nothing to apply.
- **No collateral damage.** Default law is Balance: `sideGains` then calls `balanceGains` exactly as before, so old
  projects and the unchanged Balance path render bit for bit the same (the balance assertions in the new test
  and the four-test family pass). No save format, limit or check added; no control command added.
- **Verdict is FIXED**, so the ALREADY-FIXED / FALSE-POSITIVE item does not apply.
- **Gates: FAIL, not mine to clear.** `feature_check.py` and the gates row of `submit_check.py` both die in the
  script's own `git checkout --detach` of its baseline tree, which the lane's git guard refuses (gates.log,
  submit-1.log). I did not bypass it. Unverified: the CCN/file-length ratchets (checked by hand only: new
  functions CCN <= 3, no new file).
