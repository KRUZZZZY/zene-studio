FALSE-POSITIVE

# gui-1202-session-b-lua-require-sibling-module-b09-4a2f1a27cf19 — the Run Script picker does not open behind the main window

Round 2. Round 1 shipped `FileDialog::showEvent` (`raise()` + `activateWindow()`) plus a test that read the
property that `showEvent` set; the reviewer sent it back as `test-proves-nothing` and asked for the picker to be
exercised on a display that can observe stacking, with the fix adjusted if the observation shows it is not needed.
I did that. On a window-manager-less X server, `File > Run Script` already leaves the picker **on top of the main
window** with no product change at all, and it does so identically with and without the round-1 change. The
observation therefore says the fix is not needed: round 1's product change and its test are reverted, and the
product files are back to the base commit.

## 1. The sweep's own stacking read contradicts its verdict

The sweep's evidence for this finding is `shot-32.png`/`shot-33.png` and the window list it took between them
(`/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-60/chunk-07/`). Its own tooling, on
its own no-window-manager screen, reported:

```
0x200011  MAIN 'Untitled - Zene Studio 0.4.0-alpha.9846+4a2f1a2' at 0,0 size 1600x1000
0x200050  'Run Lua Script' at 471,246 size 639x428
```

(`events.jsonl` line 70, the command `gui.py windows`.)

- `gui.py` prints that list through `windows_text()` (`gui.py:397`), which keeps the order `xwin.py list` returns.
- `xwin.py` returns top-level windows **bottom to top** — `xwin.py:48`, `return out   # bottom to top: the last one
  is on top` — and it only lists windows whose map state is `IsViewable` (`xwin.py:35`).

So at the moment the sweep called the picker "hidden behind the main window", the main window was first and the
picker second: the picker was **mapped and above the main window**. The remaining lines of the same sequence
(`events.jsonl` 63-72) show what shot 32 really captured: `mark` + `Ctrl+Shift+R` + `shot-30.png` (no picker —
the shortcut opened nothing in that run), `click 31 15` + `shot-31.png` (the File menu), `click 91 393` +
`shot-32.png` (the click that opens the picker), then `windows`, then `raise` + `shot-33.png`. Shot 32 is the
capture taken *immediately* after the click that created the picker; section 3 measures that state.

## 2. Reproduced here, with round 1's product change reverted

Environment (the sweep's own: an X server with no window manager):

```
Xvnc :97 -geometry 1600x1000 -depth 24 -rfbport 5997 -localhost -SecurityTypes None -AlwaysShared -nolisten tcp -noreset -extension GLX
```

with `LIBGL_ALWAYS_SOFTWARE=1 __GLX_VENDOR_LIBRARY_NAME=mesa`; `xdpyinfo -display :97` answers. The driver is
`logs/harness/xdrive.py`: it starts `build/zene` with `QT_QPA_PLATFORM=xcb DISPLAY=:97`, clicks the real `File`
menu entry at (30,12) and then the real "Run Script…" item at (75,393) with libXtst — the same synthetic-click
route the sweep's `gui.py` uses — then reads the X server's stacking order with the sweep's own
`xwin.py list :97` and captures the **whole screen** with `import -display :97 -window root`.

With round 1's product change reversed (`git apply -R fix.patch`, rebuild, `build-1-reverted.log` `EXIT=0`):

```json
"stacking_bottom_to_top": ["Untitled - Zene Studio 0.4.0-alpha.10043+c443779", "zene", "zene", "zene", "zene", "Run Lua Script"],
"on_top": "Run Lua Script"
```

(`logs/harness/unfixed-run-script/result-run-script.json`; whole screen `logs/harness/unfixed-run-script/02-run-script.png`,
sha256 `aefc64e3f07b803f9ad01d490e4f5c4bc95c1e6769af4d47ab0026e442dd36ae` — the picker painted on top of the
arranger, no window raised by hand.)

The same run with round 1's change in place produced the same stack and the same picture
(`logs/harness/fixed-run-script/`, sha256 `b076fc54654e65015c390f1ff41c2d6dc31c03fc68ceb8b7a561fafd27ae1a06`). The change makes no
difference to stacking, so no behavioural test can fail without it.

## 3. What shot 32 really was: a mapped window that had not painted yet

`logs/harness/xquick.py` clicks the same `File > Run Script` item and then takes a burst of whole-screen captures,
reading the X stack after each one. **Nothing raises any window.** First frame, 0.18 s after the click
(`logs/harness/unfixed-paint-timing/result.json`):

```json
{"frame": 1, "seconds_after_click": 0.18, "new_window_stack_index": 5, "top_of_stack": "Run Lua Script",
 "picker_pixels_vs_before_click": 653}
```

The picker is already the **top of the stack** (index 5 of 6, and `top_of_stack` is the picker), while only 653 of
its 635x428 = 271,780 pixels differ from the capture taken before the click — the arranger is still what the screen
shows in its rectangle. Next frame, 0.40 s: `"picker_pixels_vs_before_click": 14095`, i.e. the picker has painted
itself, with no restack in between (`frame-00.png` before the click, `frame-01.png` at 0.18 s, `frame-02.png` at
0.40 s). Shot 32 is exactly that first state: on top, not yet painted. The sweep's `raise` did not expose the
picker; the following ~1 s of its own event loop did.

## 4. Why the code is right

- `src/gui/modals/FileDialog.cpp:128` creates the picker (`FileDialog dialog(parent, caption, directory, filter);`)
  and `:131` shows it (`if (dialog.exec() == QDialog::Accepted)` — the line the finding names). The same shape is
  at `:113`/`:116` (`getExistingDirectory`) and `:147`/`:156` (`openAudioFile`), and in every caller that builds a
  `FileDialog` and calls `exec()` itself.
- The picker's native window is created after the main window's, and the X server places a newly created window on
  top of its siblings: "The window is placed on top in the stacking order with respect to siblings" (X Window
  System Protocol, `CreateWindow`, https://www.x.org/releases/X11R7.7/doc/xproto/x11protocol.html). With no window
  manager nothing restacks it afterwards, so it stays above. `exec()` needs no `raise()` for that to hold, and a
  window manager does it by itself on the platforms that have one.

## 5. What this branch contains now

No product change. Round 1's `include/FileDialog.h` / `src/gui/modals/FileDialog.cpp` hunks and
`tests/src/gui/FileDialogRaiseTest.cpp` (with its four registration lines) are reverted: the six files round 1
edited were restored from the base commit, so

```
git diff 30e6778447 -- include/FileDialog.h src/gui/modals/FileDialog.cpp tests/   ->  0 lines
```

The FileDialog-covering tests still pass on the restored product (section 6), and the app builds.

## 6. Commands and EXIT codes

| command | EXIT |
| --- | --- |
| `git diff 30e6778447 HEAD -- include/FileDialog.h src/gui/modals/FileDialog.cpp > logs/fix.patch` | 0 |
| `git apply -R logs/fix.patch` (round 1's product hunks reversed) | 0 |
| `cmake --build build --target zene -j4` (`build-1-reverted.log`, tail `EXIT=0`) | 0 |
| `python3 logs/harness/xdrive.py build/zene :97 logs/harness/unfixed-run-script run-script 75 393` | 0 |
| `git apply logs/fix.patch` (round 1's product hunks restored) | 0 |
| `git show 30e6778447:<each of the six files> > <path>` (revert), `rm tests/src/gui/FileDialogRaiseTest.cpp` | 0 |
| `git diff 30e6778447 -- include/FileDialog.h src/gui/modals/FileDialog.cpp tests/ \| wc -l` -> `0` | 0 |
| `cmake --build build --target cmake_check_build_system` (`regen-1.log`) | 0 |
| `cmake --build build --target zene SampleEditorDialogTest NewProjectPromptTest VideoClipsGuiTest DrumRackPanelTest SlicerTSampleSwapGuiTest -j4` (`build-2-revert.log`) | 0 |
| `cd build/tests && ctest -R '^(SampleEditorDialogTest\|NewProjectPromptTest\|VideoClipsGuiTest\|DrumRackPanelTest\|SlicerTSampleSwapGuiTest)$' --output-on-failure` (`test-1-filedialog-family.log`, 5/5 passed) | 0 |
| `python3 logs/harness/xquick.py build/zene :97 logs/harness/unfixed-paint-timing` | 0 |
| `python3 logs/harness/xdrive.py build/zene :97 logs/harness/unfixed-shortcut shortcut` | 0 |
| `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (`gates-3.log`, committed tree: 8/8 PASS, `RESULT: PASS`) | 0 |
| `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> <unit>` (`submit-1.log`, `RESULT: PASS - submit`) | 0 |

Two earlier gate runs are kept for honesty: `gates-1.log` `EXIT=1` (fork-sources, all-sources-reproduce,
no-upstream-regression) and `gates-2.log` `EXIT=1` (no-upstream-regression) were taken while the revert was
only in the working tree and then only in the index. Those three gates read the index/HEAD, so a file that is
reverted-but-not-committed still counts as changed and undeclared (`no-upstream-regression.log`:
`include/FileDialog.h  VIOLATION: undeclared change to upstream-inherited code`). After the commit the same
command reports `1 changed files` (the report) and all eight gates pass (`gates-3.log`).

## Self-check

1. **"The regression test FAILS with your product change reverted and PASSES with it."** No product change ships
   and no regression test ships, because the behaviour is identical in both states: with round 1's change reversed
   the X stack is `[main, zene x4, "Run Lua Script"]` (`unfixed-run-script/result-run-script.json`) and with it in
   place the same (`fixed-run-script/result-run-script.json`). Round 1's test asserted a property its own product
   hunk set, which is exactly the `test-proves-nothing` the reviewer named; it is removed rather than kept as
   cover for an unneeded change.
2. **Determinism.** Nothing ships into the test suite. The evidence driver polls the X server for the new window id
   and reads the stack at that moment; the assertion that decides the verdict (the picker's position in the X
   stack) is read from the server, not from timing — section 3 shows it already holds in the first frame, 0.18 s
   after the click.
3. **Cause and completeness.** No fix to check. Every entry point into the picker ends in the same
   `QDialog::exec()` (`FileDialog.cpp:113-116`, `:128-131`, `:147-156`, `:193-195`, and the callers that `exec()` a
   `FileDialog` themselves), and all of them are covered by the same X server rule measured here.
4. **No collateral damage.** Every product file is byte-identical to the base commit (`git diff 30e6778447` is
   empty for the two product files and for `tests/`); no save format, limit or check was touched, and the
   FileDialog-covering tests pass (5/5).
5. **FALSE-POSITIVE evidence.** `src/gui/modals/FileDialog.cpp:128-131` (the picker is created and then shown by
   `exec()`), the X protocol rule quoted in section 4, and the two measurements in sections 1-3.

## Other findings

- The sweep also pressed `Ctrl+Shift+R` before it used the menu (`events.jsonl` line 64, `shot-30.png` shows no
  picker). My driver's shortcut run reproduces that in the same environment
  (`logs/harness/unfixed-shortcut/result-shortcut.json`: only the main window in the stack, `EXIT=0`). It is a
  keyboard-focus question in a window-manager-less session, not this finding (the reported repro is the menu).
- `AafImportMenuTest` and `ReferenceProjectPanelTest` hang in this tree (pre-existing; round 1 measured the same
  with the product reverted). They are in the FileDialog-covering set but were not run here.
- Untouched: the pre-existing untracked `Testing/` directory.
