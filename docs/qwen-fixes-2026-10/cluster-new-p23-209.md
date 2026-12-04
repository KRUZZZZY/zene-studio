ALREADY-FIXED
cluster new-p23-209: ALREADY-FIXED

The finding says `refreshSetlist()` uses `run("session.setlist").result` without checking `ok`, so a failed read renders "No setlist" and hides the error. On this branch the read is checked before the display is touched, and a regression test already drives exactly that failure.

## Evidence

- `src/gui/PerformView.cpp:402-411` - `refreshSetlist()` keeps the `ControlResult`, and on `!state.ok` stores `state.errorMessage` in `m_readError`, shows it on the status line and returns before reading `items`/`index` or touching any label or button. `git blame` attributes lines 404-410 to commit `6505093a0c` ("Report PerformView state read failures (new-p17-121)", 2026-10-25).
- `src/gui/PerformView.cpp:505-516` - the sibling path into the same command, `stepSong()`, has the same check (commit `0f1ab86226`, "qa-fix(new-p17-121): report stepSong setlist failures"). It is the path behind the Previous/Next song buttons and Page Up/Down.
- `include/ControlRegistry.h:69-79` - the contract of the value the finding says is ignored: "The reply to one command: exactly one of result / error is populated", with `bool ok = true` and `QString errorMessage`.
- `tests/src/gui/PerformViewTest.cpp:356-386` - `PerformViewTest::failedSetlistReadKeepsLastKnownSetlist` installs a `CommandHandlerOverride` returning `ControlResult::failure(ControlErrorKind::Refused, ...)` for `session.setlist`, then asserts the song label, next-song label and both song buttons keep their last valid values and the status line carries the injected message.

## Proof that the guard is load-bearing and the existing test catches the bug

I temporarily restored the pre-fix line in `refreshSetlist()` (`const QJsonObject setlist = run(QStringLiteral("session.setlist")).result;`), rebuilt and ran the existing regression test. It failed with exactly the symptom the finding describes: `Actual (view->songText()): "No setlist (Launcher grid > Setlist...)"` against `Expected (song): "Setlist: 2 song(s), not started"` (`012-red-without-guard.log`, `TEST_EXIT=1`). With the guard restored the same test passes (`015-green-guard-restored.log`, `TEST_EXIT=0`). Only the missing check was behind the difference; no test was changed.

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-209.r1/logs`.

| # | Purpose | Exact command (cwd) | Log | Exit |
|---|---|---|---|---:|
| 001 | Baseline build | `cmake --build build --target zene PerformViewTest -j4` (worktree) | `001-build-baseline.log` | 0 |
| 002 | Baseline family | `ctest -R '^PerformViewTest$' --output-on-failure` (build/tests) | `002-baseline-ctest.log` | 0 |
| 003 | Baseline regression | `./PerformViewTest failedSetlistReadKeepsLastKnownSetlist` (build/tests) | `003-baseline-setlist-read.log` | 0 |
| 010 | Remove guard, capture patch | `git diff -- src/gui/PerformView.cpp > .../fix-removal.patch` (worktree) | `010-patch.log` | 0 |
| 011 | Rebuild without guard | `cmake --build build --target zene PerformViewTest -j4` (worktree) | `011-build-without-guard.log` | 0 |
| 012 | RED without guard | `./PerformViewTest failedSetlistReadKeepsLastKnownSetlist` (build/tests) | `012-red-without-guard.log` | 1 |
| 013 | Restore guard | `git apply -R .../fix-removal.patch` (worktree) | `013-restore.log` | 0 |
| 014 | Rebuild with guard | `cmake --build build --target zene PerformViewTest -j4` (worktree) | `014-build-guard-restored.log` | 0 |
| 015 | GREEN with guard | `./PerformViewTest failedSetlistReadKeepsLastKnownSetlist` (build/tests) | `015-green-guard-restored.log` | 0 |
| 016 | Family after restore | `ctest -R '^PerformViewTest$' --output-on-failure` (build/tests) | `016-green-ctest.log` | 0 |
| 009 | Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `009-feature-check.log` | 0 |
| 018 | Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p23-209` | `018-submit-check.log` | 0 |

`009-feature-check.log`: `RESULT: PASS`, every gate PASS, `EXIT=0`. `git status --short` was empty after 013. `018-submit-check.log`: every mechanical item PASS, `RESULT: PASS - submit`, `EXIT=0`; its five ASK items are answered in the Self-check below.

## Regression matrix

| Path | What was checked |
|---|---|
| Normal path | `failedSetlistReadKeepsLastKnownSetlist` sets a two-song setlist through `session.setlist`, calls `refreshSetlist()` and reads the resulting labels and button availability (test lines 363-370). `theSetlistShowsTheSongAndTheNext` covers "No setlist" for an empty list. |
| Failure path | The same test injects a command-specific refusal for `session.setlist`, clicks the Next Song button (which reaches the guarded `stepSong()`), then calls `refreshSetlist()` directly. Both the read and the step report the error; no label or button changes. |
| Exhaustion / reconfiguration | A setlist read has no resource pool to exhaust; reconfiguration is covered by the same test switching the setlist between empty and two entries and by `theSetlistShowsTheSongAndTheNext` emptying it again. |
| Audio-thread constraints | No product code was changed in this session; the guarded functions are GUI-thread reads (`ControlRegistry::invoke` from the GUI), with no allocation, lock or I/O added on the audio thread. |
| Supported platforms | No code was added; the existing guard and test are portable Qt 6 code already built by the configured Linux build tree. |

## Self-check

1. **The regression test FAILS with your product change reverted and PASSES restored (exit codes).** With the guard removed: `012-red-without-guard.log`, `TEST_EXIT=1` (Actual `"No setlist (Launcher grid > Setlist...)"`, Expected `"Setlist: 2 song(s), not started"`, `PerformViewTest.cpp(381)`). Restored: `015-green-guard-restored.log`, `TEST_EXIT=0`. Builds either side: `BUILD_EXIT=0` (011, 014); restore `APPLY_R_EXIT=0` (013). The test itself was not modified, because the fix was already on this branch; the experiment only removed and restored the product check.
2. **The test is deterministic.** It uses no wall-clock timing or sleeps. The failure is injected through the existing `CommandHandlerOverride` seam, which swaps the registered `session.setlist` handler for a lambda returning `ControlResult::failure(...)`, and restores it at scope exit. Values compared are the labels and button states set by the previous successful read.
3. **The fix is at the cause and complete: every caller and sibling checked.** `refreshSetlist()` is reached from `toggle()` (`PerformView.cpp:225`), the periodic refresh (`:245`) and `stepSong()` (`:524`); all three go through the guarded function. The other reader of the same command, `stepSong()` (`:505-516`), carries the same check, so a failed read can no longer reach either display path. The wider type, `ControlResult` (`include/ControlRegistry.h:69-79`), documents `ok`/`errorMessage`; the guard follows it.
4. **No collateral damage.** No product file, test, command table or saved-data path was changed on this branch; the working tree is clean and the setlist preference round-trip is untouched. The gate `no-upstream-regression` and `all-sources-reproduce` both PASS in `009-feature-check.log`.
5. **ALREADY-FIXED evidence.** `src/gui/PerformView.cpp:404-410` checks `state.ok` before any display change (commit `6505093a0c`); `tests/src/gui/PerformViewTest.cpp:356-386` is the regression test that exercises it (green at `TEST_EXIT=0`, red with the check removed at `TEST_EXIT=1`).

No product, test or command registration file changed in this session (`git status --short` empty; the only new file is this report).

## Other findings

- None beyond this finding.
