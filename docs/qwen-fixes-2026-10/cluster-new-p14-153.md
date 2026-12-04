FIXED — deleting the custom theme's `style.css` now puts the default token stylesheet back (cluster new-p14-153, BUG 7).

## The defect

`LmmsStyle::reloadCustomStyle()` (`src/gui/LmmsStyle.cpp:224-257`, before the fix `:222-251`) read the theme file only when it existed:

```cpp
if (QFile::exists(m_customCssPath)) { ...installCustomStyle... }
if (!m_styleReloader.files().contains(m_customCssPath)) { m_styleReloader.addPath(...); }
```

With a custom theme active, the app-level stylesheet *is* that theme's `style.css` (installed at `src/gui/LmmsStyle.cpp:156` from the constructor's custom-theme branch, `:167-185`). When the file was deleted the `if` was false, no stylesheet call ran, and the deleted CSS stayed on screen until something else loaded a stylesheet. Both watcher paths into the function have this shape: `fileChanged` calls it for the deleted file (`:193-196`), and `directoryChanged` only calls it when the file *exists* (`:199-206`), so the deletion reaches this missing-file branch and nothing else.

Confirmed real on this branch before the fix: the new test failed with `'!qApp->styleSheet().contains(QStringLiteral("redmarker"))' returned FALSE. (a deleted stylesheet stayed applied)` (RED, below). Without the fix the real `zene` binary, two seconds after the `style.css` deletion, still draws the magenta custom theme (`gui-3/2-after-delete.png`, counter-run below).

## The fix

`src/gui/LmmsStyle.cpp:249-252` — the missing-file case installs the default token stylesheet:

```cpp
else
{
	qApp->setStyleSheet(tokens::applicationStyleSheet());
}
```

That is exactly what the constructor installs when no custom theme is chosen (`:171-179`), so a deleted theme lands in the same state as a rejected one. Nothing else moves: the "Theme updated" / "Theme not updated" messages (`:231-247`), the watch re-arm (`:253-256`), the palette and base style (both branches of the constructor set them identically) are untouched.

Siblings and callers checked:

- `installCustomStyle` (`:135-158`) — unchanged; an unreadable-but-present file still installs nothing (`new-p17-80` behaviour preserved, its test still passes).
- The two watcher lambdas (`:189-209`) — unchanged; compile-time no behaviour depends on the branch being empty. A recreated file still reloads (second half of the new test).
- `qApp->setStyleSheet` in `src/ include/`: `src/gui/LmmsStyle.cpp` is still the only app-level stylesheet writer (other hits are per-widget strings), so the fallback cannot fight another owner. The theme directory search path (`ConfigManager.cpp:623`, `GuiApplication.cpp:148`) is untouched.
- Audio thread: `reloadCustomStyle` runs from `QFileSystemWatcher` signals on the GUI thread; no audio-thread code, no per-period path, and the diff adds no allocation, lock, wait or log on one.

No header changed, so only `LmmsStyleTest` and `zene` were rebuilt.

## Test

`tests/src/gui/LmmsStyleTest.cpp:173` `deletingTheStylesheetRestoresTheDefaultTheme` — loads a theme whose `style.css` carries `redmarker`, deletes the file, calls `reloadCustomStyle()` through the existing test seam (`friend class ::LmmsStyleTest`, `include/LmmsStyle.h:66`), and requires the app stylesheet to no longer contain `redmarker` **and to equal `tokens::applicationStyleSheet()` exactly**. Then it writes `greenmarker` back and reloads, proving the fallback is not a one-way door.

Test matrix:

| path | case | test |
| --- | --- | --- |
| normal | an edited `style.css` is applied | `recreatingADeletedStylesheetKeepsHotReloading` (existing) |
| failure | unreadable (present) `style.css` leaves the theme in place | `anUnreadableStylesheetKeepsTheThemeInPlace` (existing) |
| gone | deleted `style.css` → default token stylesheet | `deletingTheStylesheetRestoresTheDefaultTheme` (new) |
| reconfiguration | recreated `style.css` is picked up again | second half of the new test |
| unrelated | another file in the theme directory does not reload | `aNewFileInTheThemeDirectoryDoesNotReloadTheStylesheet` (existing) |
| audio thread | not on any audio path (GUI-thread watcher only) | diff adds none of allocation/lock/wait/log |
| platforms | Qt 5.15/6: `QFile::remove`, `QFileSystemWatcher`, `tokens::applicationStyleSheet()` only; no permissions trick, so the Windows/macOS jobs are not special | builds in `LmmsStyleTest` |

Deterministic: the test calls `reloadCustomStyle()` directly (the seam), no watcher event, no sleep, no `QTest::qWait`; the only inputs are files it writes and removes itself.

## Evidence

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-153.r1/logs` (cwd = worktree unless stated).

| Step | Command | EXIT | Result |
| --- | --- | --- | --- |
| RED build | `cmake --build build --target LmmsStyleTest -j2 > LOGS/build-1-red.log 2>&1` | 0 | test compiled, fix not applied |
| **RED** | `cd build/tests && ctest -R '^LmmsStyleTest$' --output-on-failure > LOGS/test-1-red.log 2>&1` | **8** | `FAIL! deletingTheStylesheetRestoresTheDefaultTheme() ... (a deleted stylesheet stayed applied)`; `Totals: 6 passed, 1 failed` |
| GREEN build | `cmake --build build --target zene LmmsStyleTest -j2 > LOGS/build-2-green.log 2>&1` | 0 | |
| **GREEN** | `cd build/tests && ctest -R '^LmmsStyleTest$' --output-on-failure > LOGS/test-2-green.log 2>&1` | **0** | `LmmsStyleTest .... Passed 5.31 sec` |
| single case | `cd build/tests && ./LmmsStyleTest deletingTheStylesheetRestoresTheDefaultTheme > LOGS/test-3-single-green.log 2>&1` | 0 | `PASS : LmmsStyleTest::deletingTheStylesheetRestoresTheDefaultTheme()` |
| family build | `cmake --build build --target DesignTokensTest WcagContrastTest ThemeContrastTest -j2 > LOGS/build-3-family.log 2>&1` | 0 | |
| family | `cd build/tests && ctest -R 'LmmsStyleTest\|DesignTokensTest\|ThemeContrastTest\|WcagContrastTest' --output-on-failure > LOGS/test-5-family.log 2>&1` | 0 | `100% tests passed, 0 tests failed out of 4` |
| 4b patch | `git diff -- src/gui/LmmsStyle.cpp > LOGS/fix.patch` | 0 | 26 lines |
| 4b reverse | `git apply -R LOGS/fix.patch` | 0 | |
| 4b RED build | `cmake --build build --target LmmsStyleTest -j2 > LOGS/build-4-red-reverted.log 2>&1` | 0 | |
| **4b RED** | `cd build/tests && ctest -R '^LmmsStyleTest$' --output-on-failure > LOGS/test-6-red-reverted.log 2>&1` | **8** | same failure at `LmmsStyleTest.cpp(185)`; `Totals: 6 passed, 1 failed` |
| 4b restore | `git apply LOGS/fix.patch` | 0 | |
| 4b GREEN build | `cmake --build build --target zene LmmsStyleTest -j2 > LOGS/build-5-green-reapplied.log 2>&1` | 0 | |
| **4b GREEN** | `cd build/tests && ctest -R '^LmmsStyleTest$' --output-on-failure > LOGS/test-7-green-reapplied.log 2>&1` | **0** | `LmmsStyleTest .... Passed 7.43 sec` |
| final build | `cmake --build build --target zene LmmsStyleTest -j2 > LOGS/build-7-final.log 2>&1` | 0 | |
| final family | `cd build/tests && ctest -R 'LmmsStyleTest\|DesignTokensTest\|ThemeContrastTest\|WcagContrastTest' --output-on-failure > LOGS/test-8-final-family.log 2>&1` | 0 | `100% tests passed, 0 tests failed out of 4` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOGS/gates-1-feature-check.log 2>&1` | **0** | `RESULT: PASS` — fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS |

### GUI evidence (the changed entry point driven)

The entry point is the `QFileSystemWatcher` hot reload of the theme's `style.css`; the driver drives it by deleting the file from outside the app, exactly as a user does, then captures the main window with the control socket's `window.screenshot`.

| | Command | EXIT |
| --- | --- | --- |
| with the fix | `cd LOGS && QT_QPA_PLATFORM=offscreen python3 gui-driver-2.py <worktree>/build/zene <worktree> LOGS/gui-2 > LOGS/gui-harness-2.log 2>&1` | 0 |
| without the fix (counter-run) | revert the patch, `cmake --build build --target zene -j2 > LOGS/build-6-zene-unfixed.log 2>&1` (EXIT 0), then `cd LOGS && QT_QPA_PLATFORM=offscreen python3 gui-driver-3.py <worktree>/build/zene <worktree> LOGS/gui-3 > LOGS/gui-harness-3-unfixed.log 2>&1` | 0 |

Both runs start `zene` with a theme directory whose `style.css` is `QWidget { background-color: #ff00ff; } QLabel { color: #00ffff; }`, capture the window, delete the file, wait 2 s (bounded), and capture again. I opened all four images:

- `LOGS/gui-2/1-custom-theme.png` (sha256 `6d905027…38785`) — the window is magenta, so the custom theme was genuinely active.
- `LOGS/gui-2/2-after-delete.png` (sha256 `4c85a824…05882`) — the default dark token theme; the magenta is gone (`window.screenshot` reply ok, instance alive).
- `LOGS/gui-3/1-custom-theme.png` (sha256 `ed9ff70e…a8859`) — magenta, same setup, unfixed binary.
- `LOGS/gui-3/2-after-delete.png` (sha256 `15948329…28de1`) — **still magenta** two seconds after the deletion: the defect, visible. The only difference between the two runs is the patched `LmmsStyle.cpp`.

The harness's stock config carries `version="0.2.0-alpha"`, which `ConfigManager.cpp:190-196` treats as an old theme and resets to the default; the drivers re-stamp the config with the binary's own version (`--version`), so the theme directory survives the load. That is why the first attempt (`gui-1`, 1-custom-theme.png at the default theme) was discarded and is not cited as evidence.

## Self-check

1. **The regression test fails with the product change reverted and passes with it (exit codes).** Reverted: `git apply -R LOGS/fix.patch` → EXIT 0, `build-4` EXIT 0, `ctest -R '^LmmsStyleTest$'` → **EXIT 8**, `FAIL! deletingTheStylesheetRestoresTheDefaultTheme() ... (a deleted stylesheet stayed applied)` (`test-6-red-reverted.log`). Restored: `git apply LOGS/fix.patch` → EXIT 0, `build-5` EXIT 0, `ctest` → **EXIT 0** (`test-7-green-reapplied.log`). The original RED/GREEN pair before the patch dance is `test-1` (EXIT 8) and `test-2` (EXIT 0).
2. **The test is deterministic: no wall-clock timing, sleeps or races.** It calls the private `reloadCustomStyle()` through the existing seam `friend class ::LmmsStyleTest` (`include/LmmsStyle.h:66`, used by `new-p17-80` as well); it never waits for a watcher signal and has no `QTest::qWait`/sleep. Its inputs are the two files it writes and removes; the assertion is an exact string comparison with `tokens::applicationStyleSheet()`.
3. **The fix is at the cause and complete: every caller and sibling checked.** `reloadCustomStyle()` has two callers, both watcher lambdas (`LmmsStyle.cpp:193-196` fileChanged, `:199-206` directoryChanged); both reach the same function, so both get the fallback, and a deletion through either lands in the default theme. The sibling `installCustomStyle` and the constructor's failure handling are unchanged (its tests still pass, `test-5-family.log`). `qApp->setStyleSheet` is still written only by `LmmsStyle.cpp` (grep over `src/` and `include/`), so the fallback cannot be overwritten by another owner. Both branches of the constructor already set the same palette/base style, so the fallback leaves the app in exactly the no-custom-theme state.
4. **No collateral damage.** No project file, save format, undo step, command or registry entry is touched (the diff is 8 lines in one `.cpp`, the test, and the registration line). Startup with a custom theme and with no custom theme is unchanged; the unreadable-file case still keeps the theme (`anUnreadableStylesheetKeepsTheThemeInPlace` PASS); a file put back is still picked up (new test's second half). No limit or check was added, so no other caller can be rejected by one.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable — the verdict is FIXED, and the pre-fix failure is shown above twice (unit test and the real binary's screenshot).

## Registration

`tests/src/gui/LmmsStyleTest.cpp` was already a fork-NEW file (`tests/fork-sources.txt:3360`); `src/gui/LmmsStyle.cpp` is an inherited file already registered, and its reason line in `tests/upstream-modifications.txt:1192` now names this cluster and the deletion fallback.

## Other findings

- `tests/upstream-modifications.txt:1192` says the application stylesheet is "the theme style.css followed by the design tokens generated rules … also on hot reload", but both the constructor (`src/gui/LmmsStyle.cpp:156`) and the reload install only the theme's `style.css`, so a custom theme *replaces* the token rules. The registration text and the code disagree; not touched here.
- `window.screenshot`'s description mentions `width`/`height` arguments (`src/gui/ControlCommandsShell.cpp:396-399`) but its schema accepts only `path` and `window` (`:400-402`). Documentation/API mismatch, outside this cluster.
- `ConfigManager.cpp:190-196` resets any custom theme whenever the config file's `version` minor differs from the running build. Intended ("old themes break the UI"), but it silently discards a configured theme after an upgrade — worth a UX note, not a bug fix here.
