FIXED

new-p23-92: FIXED - "Fader custom-knob constructor does not resize knob metrics" (`src/gui/widgets/Fader.cpp`)

## Verdict

REAL. The QPixmap constructor of `Fader` (`include/Fader.h:78`) delegated every other member to the
default-knob constructor and then assigned only the pixmap:

    Fader::Fader(FloatModel* model, const QString& name, QWidget* parent, const QPixmap& knob, bool modelIsLinear) :
        Fader(model, name, parent, modelIsLinear)
    {
        m_knob = knob;                    // src/gui/widgets/Fader.cpp:115-119 before the fix
    }

The delegated-to constructor had already sized `m_knobSize` from the *default* knob it owns
(`src/gui/widgets/Fader.cpp:82`, `m_knobSize(embed::logicalSize(m_knob))`; `include/Fader.h:187-188`
declares the two members). So a caller's knob changed the pixmap and nothing else, and every consumer
kept the default metrics:

- the hit test that decides "grabbed the knob" vs "set the level": `Fader.cpp:239-240`
  (`knobUpperPosY = calculateKnobPosYFromModel() - m_knobSize.height()`);
- the mapped level of a click and the clamp around it: `Fader.cpp:437`, `:441`, `:457`;
- the drawn handle: `Fader.cpp:650` (`paintHandle` builds its rect from `m_knobSize`);
- the knob position for a model value: `Fader.cpp:409`, `:423`.

The finding's "painted ... with the default knob's dimensions" is still true through `paintHandle`
(the bitmap itself stopped being drawn at 0.5.0, `src/gui/widgets/Fader.cpp:642-644`: "in place of the
knob bitmap, whose size it keeps"), so the whole finding holds: only the size is used now, and the
size was the thing not taken. `git log -S m_knobSize -- src/gui/widgets/Fader.cpp include/Fader.h`
names `90f343f5ec` (0.5.0 lane 3), which introduced `m_knobSize` and `paintHandle` together; the
pixmap constructor was left assigning `m_knob` alone. Before that commit the header had no
`m_knobSize` at all (`git show 3c3441bb0c:include/Fader.h`), i.e. the regression came in with the
tokens rewrite, not from upstream.

## Fix

`src/gui/widgets/Fader.cpp:118-121` - two lines and a comment; the constructor now takes its own
knob's logical size:

    // The knob is the handle: its size decides where the fader grabs the knob and where it draws it, so the
    // size the delegated-to constructor took from the default knob has to follow this one (cluster new-p23-92).
    m_knob = knob;
    m_knobSize = embed::logicalSize(m_knob);

`embed::logicalSize` is the same helper the default constructor uses (`Fader.cpp:82`), so both paths
into the fader's geometry agree, and the Qt 5 branch of that helper (`include/embed.h:61-69`) keeps the
change portable. Nothing else changed: no header change, no new API, no control command, no undo step.

## Regression test

`tests/src/gui/KnobKeyboardTest.cpp:979-1024`, slot `aCustomKnobPixmapSizesTheFadersHandle`. It builds
three faders of the same 23x116 size in one window and presses each at the same point, y=95:

    auto* tall = new Fader(&tallLevel, "Tall", &window, tallKnob);      // 12x100 pixmap
    auto* shortFader = new Fader(&shortLevel, "Short", &window, shortKnob);  // 12x8 pixmap
    auto* plain = new Fader(&plainLevel, "Plain", &window);             // the default knob (23x30 PNG)

- the 100 px knob covers y=95, so the press grabs the knob and the value stays at its maximum;
- the 8 px knob and the default 30 px knob leave y=95 below them, so those presses set the level.

With the bug all three faders use the default metrics: the first assertion fails (`0.002535227` instead
of `1`), which the RED runs below show. The pair also makes the test independent of the default knob's
size - if a theme's default knob were taller than 95 px the short fader's assertion would fail instead,
so the test cannot pass while the pixmap's size is ignored. The default-knob fader is the no-collateral
case: the constructor every in-tree caller uses must keep its 30 px metrics.

## Commands and exit codes (all logs in the run's log folder)

| step | command | EXIT |
|---|---|---|
| build the test with the new slot, no fix (log `build-1-red.log`) | `cmake --build build --target KnobKeyboardTest -j4` | 0 |
| RED, no fix (log `test-1-red.log`) | `cd build/tests && ctest -R KnobKeyboardTest --output-on-failure` | 8 |
| build fix + test (log `build-2-green.log`) | `cmake --build build --target zene KnobKeyboardTest -j4` | 0 |
| GREEN (log `test-2-green.log`) | `cd build/tests && ctest -R KnobKeyboardTest --output-on-failure` | 0 |
| 4b, save the product diff (log `fix.patch`) | `git diff -- src/gui/widgets/Fader.cpp > .../logs/fix.patch` | 0 |
| 4b, revert the product change | `git apply -R .../logs/fix.patch` | 0 |
| 4b, rebuild reverted (log `build-4-reverted.log`) | `cmake --build build --target zene KnobKeyboardTest -j4` | 0 |
| 4b, RED again (log `test-4-red-reverted.log`) | `cd build/tests && ctest -R KnobKeyboardTest --output-on-failure` | 8 |
| 4b, restore the fix | `git apply .../logs/fix.patch` | 0 |
| 4b, rebuild restored (log `build-5-restored.log`) | `cmake --build build --target zene KnobKeyboardTest -j4` | 0 |
| 4b, GREEN again (log `test-5-green-restored.log`) | `cd build/tests && ctest -R KnobKeyboardTest --output-on-failure` | 0 |
| the new slot alone, with the evidence picture (log `test-3-green-slot.log`) | `cd build/tests && ZENE_TEST_FADER_SHOT=.../logs/fader-custom-knob.png QT_QPA_PLATFORM=offscreen ./KnobKeyboardTest aCustomKnobPixmapSizesTheFadersHandle` | 0 |
| GUI harness, the real binary (log `gui-1-mix.log`) | `QT_QPA_PLATFORM=offscreen python3 .../logs/gui-fader-driver.py $PWD/build/zene .../logs/gui-mix` | 0 |
| gates, first pass (log `gates-1-feature-check.log`) | `FEATURE_CHECK_LOG_DIR=.../logs/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 |
| gates, final tree (log `gates-2-feature-check.log`) | `FEATURE_CHECK_LOG_DIR=.../logs/feature-check-2 python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 |
| completion check (log `submit-1.log`) | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p23-92` | 0 |

What the RED runs printed (`test-1-red.log`, `test-4-red-reverted.log`):

    FAIL!  : KnobKeyboardTest::aCustomKnobPixmapSizesTheFadersHandle() Compared floats are not the same (fuzzy compare)
       Actual   (tallLevel.value()): 0.002535227 (0x1.4c4c16p-9)
       Expected (1.f)              : 1 (0x1p+0)
    Totals: 41 passed, 1 failed, 0 skipped, 0 blacklisted, 4180ms
    0% tests passed, 1 tests failed out of 1

The GREEN runs (`test-2-green.log`, `test-5-green-restored.log`) print `1/1 Test #518: KnobKeyboardTest
.... Passed` and `100% tests passed out of 1`; the slot-only run prints
`PASS : KnobKeyboardTest::aCustomKnobPixmapSizesTheFadersHandle()` with `Totals: 3 passed, 0 failed`.

Gates (`gates-1-feature-check.log` with the three code files, `gates-2-feature-check.log` with the
report added), every row PASS:

    feature-check kads-new-p23-92 (base 8e48d6bd3, 4 changed files; logs in .../logs/feature-check-2)
      PASS  fork-sources            exit 0
      PASS  all-sources-reproduce   exit 0
      PASS  no-upstream-regression  exit 0
      PASS  check-namespace         exit 0
      PASS  no-tautology            exit 0
      PASS  doc-figures             exit 0
      PASS  complexity              no new item in your files
      PASS  file-length             no new item in your files
    RESULT: PASS

The completion check (`submit-1.log`), EXIT 0:

    PRE-SUBMIT CHECK for new-p23-92
      PASS  commits on the branch
      PASS  working tree clean
      PASS  report docs/qwen-fixes-2026-10/cluster-new-p23-92.md
      PASS  tests added or changed - tests/src/gui/KnobKeyboardTest.cpp
      PASS  gates (feature_check.py)
    RESULT: PASS - submit

The gates were run again on the committed tree (`gates-3-feature-check.log`, same PASS table, EXIT 0),
and `submit_check.py` re-ran `feature_check.py` itself on it - the `PASS gates (feature_check.py)` row
above - before `submit-2.log` reported `RESULT: PASS - submit`, EXIT 0, with `git status` empty.

## GUI evidence (the change is under src/gui)

The changed entry point is a constructor no in-tree caller reaches with a pixmap (every `new Fader`
site passes no knob: `src/gui/MixerChannelView.cpp:171`, `src/gui/VcaStripView.cpp:78`,
`plugins/CrossoverEQ/CrossoverEQControlDialog.cpp:81`), so the real application cannot show the new
behaviour - it only shows that the default path is unchanged. Both halves are captured:

- `logs/fader-custom-knob.png`, sha256 `a78bc6593cac5033979e35db06b29688a3185a63e28c4735298a601318a70789`,
  written by the regression slot itself (4x, `ZENE_TEST_FADER_SHOT`): the 100 px knob's handle is the
  tall teal cap held at the top (the press grabbed it), the 8 px and default-knob faders' small handles
  sit low (those presses set their level). This is the state the fix changes.
- `logs/gui-mix/mix-faders.png`, sha256 `4b72bcf8e99a003dd8aefad87f72d6470e92302e27d7af42f652b85d06bd5aef`,
  `window.screenshot` of the real `build/zene` in the Mix view (the driver, `logs/gui-fader-driver.py`,
  starts the binary headless and checks the mixer panel is shown). The Master strip's fader keeps the
  default knob's 30 px handle, i.e. the constructor every caller uses behaves as before.

## Realtime, undo, commands

`Fader` is a GUI widget: the change is one assignment in a constructor, on the GUI thread, before the
widget is shown. Nothing on the audio path (no process/render code touched), no allocation, lock, wait
or log on a per-period path, no undo step and no control command, so `ControlCommandsSnapshot` and the
undo journal are untouched. Saved projects carry no fader geometry: the change adds no persisted data.

## Self-check

1. *The regression test FAILS with the product change reverted and PASSES with it.* Reverted:
   `git apply -R fix.patch` EXIT 0, rebuild EXIT 0, `ctest -R KnobKeyboardTest` **EXIT 8** (failure
   text quoted above, `test-4-red-reverted.log`). Restored: `git apply fix.patch` EXIT 0, rebuild
   EXIT 0, same ctest **EXIT 0** (`test-2-green.log`, `test-5-green-restored.log`). The first RED run
   (`test-1-red.log`, EXIT 8) was taken before the fix existed at all, so the test is not a pass
   that accidental ordering made green.
2. *The test is deterministic.* No timing, sleeps, `QTRY_*` or event-loop racing: the candidates are
   injected values (12x100, 12x8 and the default pixmap, the level 1.0, the point (10,95) in a 116 px
   widget) and the interaction is a `QTest::mousePress`/`mouseRelease` on the widget, whose handler
   runs synchronously. `QApplication::processEvents()` after `show()` is the only wait, and every
   assertion reads a model value, not a repaint.
3. *The fix is at the cause and complete.* Both paths into the geometry now size it the same way:
   the default constructor from the default pixmap (`Fader.cpp:82`), the pixmap constructor from the
   caller's pixmap (`Fader.cpp:121`). Every consumer of `m_knobSize` (`Fader.cpp:240`, `:409`, `:423`,
   `:437`, `:441`, `:457`, `:650`) reads that one member, so there is no second copy to keep in step;
   `m_knob` has no setter, so the constructor is the only way a knob reaches a fader. No header
   declaration changed (only a definition), so nothing else needed rebuilding beyond the two targets
   above; the test target and `zene` were both rebuilt.
4. *No collateral damage.* No in-tree caller passes a pixmap (the three `new Fader` sites above), so
   every fader the product builds still uses the default 23x30 knob - proven by the third case in the
   new slot and by the Mix-view screenshot. Nothing persisted changes: no new project data, no
   settings key, no file format. No limit or check was added.
5. *ALREADY-FIXED / FALSE-POSITIVE evidence.* Not applicable: the verdict is FIXED, with the pre-fix
   source quoted at the top of this report (`src/gui/widgets/Fader.cpp:115-119` before, `:118-121`
   after) and the RED exit 8 above.

## Other findings

- `Fader::setVolumeByLocalPixelValue` (`src/gui/widgets/Fader.cpp:441`) calls
  `std::clamp(lowerFaderKnob, m_knobSize.height(), height())`. That is a valid call only while the knob
  is no taller than the widget; a caller that hands this constructor a pixmap taller than the fader
  (min 116 px) would invert the bounds. It cannot happen in-tree today (no caller passes a pixmap, and
  the default knob is 23x30), it is not the reported defect, and pinning a policy for over-tall knobs
  is a design decision rather than this fix, so I left it and report it here.
- `tests/src/gui/KnobKeyboardTest.cpp` is a 1041-line file (over the 500-line ratchet) that now carries
  fader geometry cases as well as keyboard ones. The gate reports no *new* item in my files (the file
  was already over), but a future area split would be reasonable.
