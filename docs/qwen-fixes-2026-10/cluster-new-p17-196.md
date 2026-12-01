FIXED

# cluster new-p17-196 - BUG 9: the video window does not retry a failed frame at a stationary position

Branch `bugs/qwen-new-p17-196`, base `34b5e30a24` (`050/m0-train-56`). Two commits: `5174412158` (the fix, the
regression test and this report) and the report update that adds the gate and completion-check rows. No product file
changed after `5174412158`.

## Verdict and evidence

**FIXED.** The finding is real on the base tree, and it was reproduced on the built `zene` binary before any change.

The defect, on the base tree (`git show 34b5e30a24:src/gui/VideoWindow.cpp`):

- `src/gui/VideoWindow.cpp:180` (`take()`): `m_frameAt = seconds;` runs for EVERY answer, a null image included, so
  the window records "this position shows the frame of second T" although no picture decoded.
- `src/gui/VideoWindow.cpp:161-167` (`stale()`): with the same clip (source key: id and file) and the same window
  size, `std::abs(seconds - m_frameAt) >= halfFrame` is false when the position has not moved - the failed position
  counts as the frame shown.
- `src/gui/VideoWindow.cpp:123` (`follow()`): `if (!m_status.isEmpty() || m_waiting || !stale(seconds, timing))
  { return; }` - no request, and nothing else in the class asks again. The 15 ms timer keeps calling `follow()` and
  every call returns on that line.
- `src/gui/VideoWindow.cpp:197` (`paintEvent()`): the "The video cannot be read ..." text is drawn while `!m_waiting`
  and `m_framePath` is set, so the window keeps showing it until the position or the size changes.

The pump side could already retry: `src/core/VideoFramePump.cpp:71-79` clears `openPath` when an open fails, so the
next request reopens the file (covered by `VideoTrackTest`'s pump case). Only the window never made one.

Live reproduction (log `probe-2-repro-before-fix.log`, EXIT=0; the driver is `logs/probe-repro.py`): the real
`build/zene` under `QT_QPA_PLATFORM=offscreen` with a control socket, `project.new`, `transport.set_tempo 120`,
`video.attach` of a 2 s red-then-blue clip, `transport.seek {ticks: 96}` (its blue second), the file renamed away,
`video.window_show {shown: true}` - the window asks, the pump cannot open the file, the answer has no picture - then
the file renamed back and left alone for 3 s at the same position and window size:

| capture (`window.screenshot {window: "active"}`) | sha256 | shows |
| --- | --- | --- |
| `logs/scratch-video/before-1-unreadable.png` | `063d727c5ac8837950a2d50d9d34a3bd3b24aed6510ec4812a4283662d270f36` | "The video cannot be read ..." at `00:00:01:00` |
| `logs/scratch-video/before-2-restored.png` | `063d727c5ac8837950a2d50d9d34a3bd3b24aed6510ec4812a4283662d270f36` | **byte-identical** - the picture never came back |

`video.get_state` reported `exists: True` at the second capture, so the file was readable again and nothing asked for
it. After the fix the same driver (`probe-3-repro-after-fix.log`, EXIT=0) leaves the same unreadable state in
`after-1-unreadable.png` (`063d727c...`) and then shows the blue frame at `00:00:01:00` in `after-2-restored.png`
(`c84fbc18d50c4997c75386a8937d978fb4b0557e0172ff0147b34a80cf4081dc`) - the recovery this cluster is about.

## The fix

An answer with no picture is not a frame the window has shown, so its position stays stale and is asked for again -
once per `RetryMs` (500 ms), not once per follow tick, so a file that stays unreadable is not decoded at the
interface's rate while the transport stands still.

- `src/gui/VideoWindow.cpp:188-198` (`take()`): a null image leaves `m_frameAt = -1.0` (no frame at any time),
  records `m_failedAt = seconds` and `m_failedMs = nowMs()`; a picture sets `m_frameAt = seconds` and clears the
  failure. `src/gui/VideoWindow.cpp:92` starts the window's monotonic clock (`QElapsedTimer`, interface thread only).
- `src/gui/VideoWindow.cpp:163-173` (`stale()`): the same clip and window size still means "nothing to ask" only if
  the frame shown is this time; the same position as the last failed answer is stale once `nowMs() - m_failedMs >=
  RetryMs`. A different clip/file (`m_requestSource != sourceKey`), a different window size and a different position
  return `true` **before** that gate, so a seek or a resize is never held back by the retry wait.
- `src/gui/VideoWindow.cpp:217` (`paintEvent()`): the "cannot be read" text now follows the failure record
  (`m_failedAt >= 0.0`), so it stays up while the window retries instead of flickering away for the length of each
  attempt.
- `src/gui/VideoWindow.cpp:152` (`showNoVideo()`): a detach clears the failure record, so a later video does not open
  on the previous one's "cannot be read".
- `include/VideoWindow.h:76-82, 101, 107-108, 117`: `RetryMs`, the failure record, `nowMs()`, and the two test seams
  `awaitingFrame()` (reports the existing `m_waiting`) and `setClockForTest(ms)` (fixes the clock the retry is timed
  on). Both are inert without the `.cpp` change: the old code never reads the clock and `awaitingFrame()` only
  reports a member that already existed.

## Regression test

`tests/src/core/VideoClipsTest.cpp:527-575`, `aFailedFrameIsAskedForAgainAtTheSamePosition` (registered already -
the file is an existing test target). It needs no FFmpeg, no real clock, no sleep and no other thread of its own: an
attachment is built by hand (`VideoReference::setClips`, public since Q050-180.1) on a path that is never created,
so every answer is "no picture" in an FFmpeg and a non-FFmpeg build alike, and the window's clock is injected.

| case | what it pins | base code |
| --- | --- | --- |
| first ask | a new position is asked for (`awaitingFrame()`), and the answer arrives with no picture | pass |
| exhaustion | after a failure the same position is not asked again before `RetryMs` (`setClockForTest(1000 + RetryMs - 1)`) | pass (it never asks at all) |
| **the bug** | at `setClockForTest(1000 + RetryMs)` the same position and window size ARE asked again | **FAIL** - `VideoClipsTest.cpp:562`, `'window.awaitingFrame()' returned FALSE` |
| reconfiguration | a new play position, then a new window size, are asked for **at once** - the retry wait never delays a legitimate ask | pass |

## Commands run (EXIT codes as seen in the logs)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-196.r1/logs` (written as `$L` below). cwd = worktree
unless noted.

| step | command | log | EXIT |
| --- | --- | --- | --- |
| reproduce (before) | `QT_QPA_PLATFORM=offscreen timeout 600 python3 -u $L/probe-repro.py $PWD/build/zene $L/scratch-video before` | `probe-2-repro-before-fix.log` | 0 |
| RED build | `cmake --build build --target zene VideoClipsTest -j4` | `build-1-red.log` | 0 |
| **RED run** | `cd build/tests && ./VideoClipsTest aFailedFrameIsAskedForAgainAtTheSamePosition` | `test-1-red-single.log` | **1** |
| GREEN build | `cmake --build build --target zene VideoClipsTest -j4` | `build-2-green.log` | 0 |
| **GREEN run** | `cd build/tests && ./VideoClipsTest aFailedFrameIsAskedForAgainAtTheSamePosition` | `test-2-green-single.log` | **0** |
| family build (header users) | `cmake --build build --target VideoTrackTest VideoFfmpegTest VideoTestClipTest VideoTestClipPortabilityTest VideoAudioNameTest ArrangerOverlaysVideoLaneTest VideoClipsGuiTest -j4` | `build-3-family.log` | 0 |
| family tests | `cd build/tests && ctest -R Video --output-on-failure` | `test-3-family.log` | **0** (11 of 11) |
| whole test file | `cd build/tests && ./VideoClipsTest` | `test-6-videoclipstest-full.log` | **0** (13 passed, 0 skipped) |
| 4b save | `git diff -- src/gui/VideoWindow.cpp > logs/fix.patch` | `fix.patch` (70 lines) | 0 |
| 4b revert | `git apply -R logs/fix.patch` | - | 0 |
| 4b rebuild | `cmake --build build --target zene VideoClipsTest -j4` | `build-4-proof-reverted.log` | 0 |
| **4b red run** | `cd build/tests && ./VideoClipsTest aFailedFrameIsAskedForAgainAtTheSamePosition` | `test-4-proof-reverted.log` | **1** |
| 4b restore | `git apply logs/fix.patch` | - | 0 |
| 4b rebuild | `cmake --build build --target zene VideoClipsTest -j4` | `build-5-proof-restored.log` | 0 |
| **4b green run** | `cd build/tests && ./VideoClipsTest aFailedFrameIsAskedForAgainAtTheSamePosition` | `test-5-proof-restored.log` | **0** |
| GUI harness (after) | `QT_QPA_PLATFORM=offscreen timeout 600 python3 -u $L/probe-repro.py $PWD/build/zene $L/scratch-video after` | `probe-3-repro-after-fix.log` | 0 |
| gates (before the commit) | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1-feature-check.log` | **0** |
| gates (committed tree) | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-2-post-commit.log` | **0** |
| completion check | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p17-196` | `submit-1.log` | **0** |

`fix.patch` is the whole behavioural diff: `src/gui/VideoWindow.cpp`. The header's additions are test seams and the
window's documentation; they change no behaviour (see above), and they are deliberately NOT in the reverted patch so
that the test still compiles and fails on its assertion - a build failure would not prove anything. Reverted state:
build EXIT=0, test EXIT=1 at `VideoClipsTest.cpp:562`. Restored state: build EXIT=0, test EXIT=0. The reverting
`git apply -R` and the restoring `git apply` both exited 0, and `git apply --check -R logs/fix.patch` afterwards
exits 0 (the tree is exactly the patched state again).

Family (`test-3-family.log`): `VideoTrackTest`, `VideoClipsTest`, `VideoFfmpegTest`, `VideoTestClipTest`,
`VideoTestClipPortabilityTest`, `VideoAudioNameTest`, `ArrangerOverlaysVideoLaneTest`, `VideoClipsGuiTest`,
`ControlVideoClipsMcp`, `NoFfmpegVideoClipsCompileCheck`, `VideoClipsNoFfmpegCheck` - 11/11 passed. The three targets
that include `include/VideoWindow.h` (`VideoClipsTest`, `VideoTrackTest`, `VideoClipsGuiTest`) were rebuilt after the
header change; the two no-FFmpeg checks pass with the new test in place.

Gate table (`gates-2-post-commit.log`, the committed tree - `gates-1-feature-check.log` is the same table with the
report file not yet in the tree):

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

Completion check (`submit-1.log`, EXIT=0): `PASS` on commits on the branch, working tree clean, report, tests added
or changed, and gates; `RESULT: PASS - submit`.

## Self-check

1. **The regression test fails with the product change reverted and passes with it.** Reverted
   (`build-4-proof-reverted.log` EXIT=0, `test-4-proof-reverted.log` EXIT=**1**): `FAIL! :
   VideoClipsTest::aFailedFrameIsAskedForAgainAtTheSamePosition() 'window.awaitingFrame()' returned FALSE. (the failed
   position was not asked for again at the same position and size) Loc: [../../tests/src/core/VideoClipsTest.cpp(562)]`.
   Restored (`build-5-proof-restored.log` EXIT=0, `test-5-proof-restored.log` EXIT=**0**): `PASS` in 727 ms. The RED
   run before the fix existed at all (`test-1-red-single.log`, EXIT=1) fails on the same line.
2. **The test is deterministic.** No sleep, no wall clock, no timing-dependent assertion. The retry clock is injected
   (`setClockForTest(1000)`, then `1000 + VideoWindow::RetryMs - 1`, then `1000 + VideoWindow::RetryMs`), and "did the
   window ask?" is read synchronously from `awaitingFrame()`, which reports the `m_waiting` flag `follow()` sets on
   the same thread. The only waits are `QTRY_VERIFY_WITH_TIMEOUT(!awaitingFrame(), 30000)` - a condition on the
   window's own state, satisfied when the pump's queued answer runs - never an assertion about elapsed time. It uses
   no FFmpeg, no engine and no temporary video file.
3. **The fix is at the cause and complete.** `take()` no longer records a null answer as the frame shown; `stale()`
   keeps that position stale and gates only the retry interval; `paintEvent()` and `showNoVideo()` follow the same
   record. Callers and siblings checked: `follow()` (the 15 ms timer, `VideoReference::changed`, `showEvent`, and
   `take()`'s late-answer branch) all decide through `stale()`; `stale()` has one caller (`follow()`); `take()` has
   one (the pump's `frameReady` lambda); `nowMs()` has three, all in this class. The sibling `src/gui/VideoLane.cpp`
   was checked and left alone: it stores a null thumbnail and re-asks only on `reload()` (one request per thumbnail,
   no per-tick ask), so it has neither this defect nor this fix's state. The pump's own reopen-after-failure
   (`src/core/VideoFramePump.cpp:71-79`) is unchanged and is what makes the retry succeed.
4. **No collateral damage.** No project file, save format, field or command changed (the branch changes
   `include/VideoWindow.h`, `src/gui/VideoWindow.cpp`, `tests/src/core/VideoClipsTest.cpp` and this report only), so
   old projects load and save exactly as before; the whole `VideoClipsTest` file passes 13/13 with 0 skipped,
   including the save/reopen and legacy-project cases. The added wait is scoped to one identity - the same clip, the
   same file, the same window size and the same position as the failed answer - and sits **after** the
   source/size/position checks, so a seek, a resize, another clip or a re-attach is asked at once (asserted by the
   test's reconfiguration case). It does not reject a caller that legitimately needs a frame: only a repeat of the
   exact attempt that just failed waits.
5. **Verdict is not ALREADY-FIXED/FALSE-POSITIVE** - the reproduction above shows the base binary stuck, so this item
   does not apply.
6. **Realtime and undo.** Nothing was added to the audio thread: the change is in the interface-thread widget
   (`VideoWindow`), the clock is a `QElapsedTimer` read in `follow()`/`stale()`/`take()`, and `VideoFramePump`'s
   worker is untouched. No allocation, lock, wait, log or I/O was added to any process/render path. No command was
   added or changed, so `ControlCommandsSnapshot` and the reversibility table are untouched, and no undo step is
   created or altered.
7. **Portability.** `QElapsedTimer`, `static constexpr` members, `QTRY_VERIFY_WITH_TIMEOUT` (Qt 5.10+), `QImage` and
   `QString` only - all Qt 5.15-safe, no Qt-6-only API, no platform guard, no `windows.h` names.

## Other findings

- Not fixed here, outside the finding: `src/gui/VideoLane.cpp:84,121-140` does not retry a null thumbnail either - a
  lane whose thumbnail failed keeps the flat cell until `VideoReference::changed` or a project reload. It has no
  per-tick ask loop, so it is a different (weaker) complaint; recommend its own cluster if wanted.
- The reproduction needed a detail worth recording: `VideoFramePump` keeps the file open, so renaming the file away
  *after* the window already decoded a frame does not make the next decode fail (the open handle stays valid, and the
  pump only reopens when the path changes). The first probe run therefore showed the old picture still up. The
  scenario that reaches the bug is the finding's own: the file is unreadable when the frame is asked for.
