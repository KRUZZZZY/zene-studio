FALSE-POSITIVE

# Cluster new-p21-204: `LadspaMatrixControlDialog::getChannelCount()` null dereference

## Finding and verdict

The finding says `getChannelCount()` dereferences `getLadspaControls()` after
`updateEffectView(nullptr)` and that "any later layout/query touching channel count crashes".
The dereference is in the source, but no caller can reach it while the pointer is null, and the
claimed crash does not reproduce. **FALSE-POSITIVE.**

## Evidence (file:line, this tree)

- `plugins/LadspaEffect/LadspaMatrixControlDialog.cpp:226-229` — `getChannelCount()` returns
  `getLadspaControls()->m_processors`; `:221-224` — `getLadspaControls()` is
  `dynamic_cast<LadspaControls*>(m_effectControls)`, so it is null exactly when
  `m_effectControls` is null.
- `:187-198` — the null state: `setModel(nullptr)` (:189), `m_effectControls = nullptr` (:190),
  an empty placeholder in the scroll area (:191), the stereo link unset and hidden (:192-196),
  then `return` (:197).
- The four call sites of `getChannelCount()`, and why each is non-null:
  1. `:66` (constructor) runs immediately after `:63 updateEffectView(ladspaControls)`, which
     sets `m_effectControls = ladspaControls` at `:200`. The only construction in the tree is
     `plugins/LadspaEffect/LadspaControls.h:63-66` (`createView()` passes `this`); a null
     argument would already crash in the base constructor, `src/gui/EffectControlDialog.cpp:38`,
     before `:66` is reached.
  2. `:80` inside `needsLinkColumn()`; its only caller is `:104` in `arrangeControls()`.
  3. `:124` inside `arrangeControls()`; its only caller is `:180` in `createMatrixWidget()`.
  4. `:211` inside `updateEffectView()`, after `:200` set `m_effectControls` non-null.
- `createMatrixWidget()` (`:173`) has exactly one caller, `:204`, inside the non-null branch of
  `updateEffectView()`; the null branch returns at `:197` before it.
- The class has one way back in after the null state: the `effectModelChanged` connection made at
  `:216-218` (`Qt::DirectConnection`) to `updateEffectView`, and that slot repairs
  `m_effectControls` at `:200` before its only count query (`:211`). There is no other entry:
  `needsLinkColumn`, `arrangeControls`, `createMatrixWidget`, `getLadspaControls` and
  `getChannelCount` are private, non-virtual, non-slot members in the `private:` section
  (`plugins/LadspaEffect/LadspaMatrixControlDialog.h:57-79`), and no class is a friend of the
  dialog (`LadspaControls.h:105-107` makes the dialog a friend of `LadspaControls`, not the
  reverse). Qt layout, repaint and show paths cannot call them either, because none of them
  overrides a `QWidget` virtual.
- The null state is terminal: `LadspaEffect::changeSampleRate()` emits
  `effectModelChanged(nullptr)` only when re-instantiation left `m_controls` null
  (`plugins/LadspaEffect/LadspaEffect.cpp:161-166`), and every later sample-rate change returns
  early at `LadspaEffect.cpp:136-139`, so the dialog is never rebuilt and its count is never
  asked for again.
- Sibling check: the plain editor `plugins/LadspaEffect/LadspaControlDialog.cpp` has no
  channel-count accessor; its null path (`:78-90`) detaches the same way and is already guarded.

## Reproduction attempt (temporary probe, reverted)

The finding's trigger is "any later layout/query" on the null dialog, so the probe drove exactly
that on the matrix dialog the shipping factory hands out. In
`tests/src/plugins/PluginPortsMigrationTest.cpp`, the existing slot
`ladspaEffectSurvivesFailedInstantiationsDuringSampleRateChange()` builds the editor through
`EffectControls::createView()` (`LadspaControls.h:63-66`, i.e. this matrix dialog; the `amp`
fixture is mono, so `LadspaEffect` instantiates two processors and the dialog creates its stereo
link), forces re-instantiation failure synchronously through the `LadspaInstantiationFailure`
seam, asserts `effect->controls() == nullptr`, and then — with the probe added — ran
`editor->show(); editor->resize(640, 480); QCoreApplication::processEvents();`
`QVERIFY(editor->isVisible()); QVERIFY(editor->layout() != nullptr);`
`editor->layout()->activate(); editor->updateGeometry(); QCoreApplication::sendPostedEvents();`
`editor->hide();`. Result: PASS, EXIT 0 (`test-2-probe-slot.log`). No layout or query on the
null-state dialog reaches `getChannelCount()`, and none crashes. The probe was then reverted
(`probe.patch`, `git apply -R`, EXIT 0) and the target rebuilt (`build-3.log`, EXIT 0); the same
slot passes on the clean tree (`test-3-clean-slot.log`, EXIT 0).

## Why there is no fix and no regression test

A regression test has to fail without the product change. There is no reachable call to fail:
the only callers are the four above, each provably non-null, and the probe shows the layout
paths the finding names do not call the accessor. A test that calls a private helper through a
`#define private public` seam, or that asserts a guard nobody can reach, would pass on the
unfixed code and prove nothing, so it is not added (and none was added to any test, skip or
gate). No product file is changed in this unit.

Latent hazard, proposed as a separate follow-up (not done here, no reachable trigger): make
`getChannelCount()` null-safe (`LadspaControls* c = getLadspaControls(); return c ? c->m_processors : 0;`).
Returning 0 also makes `needsLinkColumn()` (`:78-92`) and `arrangeControls()` (`:124-143`) safe,
because both gate their `m_controls[i]` access on that count. That needs a test seam that can
drive `updateEffectView(nullptr)` from a test, which does not exist today.

## Commands and exit codes (all logs in the run's log folder)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-204.r1/logs`

| Step | Command (abbreviated) | Log | EXIT |
| --- | --- | --- | --- |
| Probe build, first attempt (probe used `QLayout` without its include) | `cmake --build build --target PluginPortsMigrationTest -j4` | `build-1.log` | 2 |
| Probe build after adding `#include <QLayout>` to the probe | same | `build-2.log` | 0 |
| Probe run, whole family | from `build/tests`: `ctest -R '^PluginPortsMigrationTest$' --output-on-failure` | `test-1.log` | 8 (100 passed, 4 failed, 2 skipped) |
| Probe run, the matrix-dialog slot alone | from `build/tests`: `./PluginPortsMigrationTest ladspaEffectSurvivesFailedInstantiationsDuringSampleRateChange` | `test-2-probe-slot.log` | 0 (PASS) |
| Revert the probe | `git diff -- tests/src/plugins/PluginPortsMigrationTest.cpp > logs/probe.patch` then `git apply -R logs/probe.patch` | `probe.patch` | 0 and 0 |
| Clean rebuild | `cmake --build build --target PluginPortsMigrationTest -j4` | `build-3.log` | 0 |
| Clean run, the matrix-dialog slot alone | from `build/tests`: `./PluginPortsMigrationTest ladspaEffectSurvivesFailedInstantiationsDuringSampleRateChange` | `test-3-clean-slot.log` | 0 (PASS) |
| Clean run, whole family | from `build/tests`: `ctest -R '^PluginPortsMigrationTest$' --output-on-failure` | `test-4-family.log` | 8 (100 passed, 4 failed, 2 skipped) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-1-feature-check.log` | 0 (table below) |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p21-204` | `gate-2-submit-check.log` | 0 (table below) |

The four family failures are pre-existing and unrelated to this unit; the same four fail in both
runs, and no product source changed between them (only the temporary probe in the test file was
added and then reverted): `malletsVoiceLimitIsEnforcedPerInstrument`,
`malletsVoiceLimitSurvivesDeviceChange` and `slice8PluginsAreLiveAndExact` (the build tree has no
`thirdparty/stk-rawwaves/*.raw`), and `nonRealtimeLadspaEffectsAreInvalid` (the SWH
`decimator_1202` fixture is not built). The two skips are pre-existing (`Sf2Player` is not built
in this configuration). The LADSPA dialog slots pass.

## Gates

`FEATURE_CHECK_LOG_DIR=<log folder>/gates python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gate-1-feature-check.log 2>&1; echo EXIT=$?` — **EXIT 0**:

| Gate | Row |
| --- | --- |
| fork-sources | PASS, exit 0 |
| all-sources-reproduce | PASS, exit 0 |
| no-upstream-regression | PASS, exit 0 |
| check-namespace | PASS, exit 0 |
| no-tautology | PASS, exit 0 |
| doc-figures | PASS, exit 0 |
| complexity | PASS, "no new item in your files" |
| file-length | PASS, "no new item in your files" |
| RESULT | PASS |

Completion check: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p21-204 > gate-2-submit-check.log 2>&1; echo EXIT=$?` — **EXIT 0**:

| Check | Row |
| --- | --- |
| commits on the branch | PASS |
| working tree clean | PASS |
| report `docs/qwen-fixes-2026-10/cluster-new-p21-204.md` | PASS |
| tests added or changed | PASS, claim-only closure |
| gates (feature_check.py) | PASS |
| RESULT | PASS - submit |

## Other findings (not fixed here)

- `plugins/LadspaEffect/LadspaControlDialog.cpp:95-97` divides `m_controlCount / m_processors`
  with no zero check for the plain editor — the same SIGFPE class fixed in
  `LadspaControls::updateLinkStatesFromGlobal` by cluster new-p21-205. Not reachable through
  `createView()` today, because the factory returns the matrix dialog.
- The four environmental `PluginPortsMigrationTest` failures above (missing STK rawwaves and the
  SWH `decimator_1202` fixture) are unrelated to this unit and would need those build inputs.

## Self-check

- **Regression test fails without the product change and passes with it:** no product change was
  made and no test was added — the finding is FALSE-POSITIVE, so there is no reverse-patch pair to
  run. What was run instead: the probe (null-state layout drive, `test-2-probe-slot.log`, EXIT 0)
  and its clean-tree repeat (`test-3-clean-slot.log`, EXIT 0), plus the reason a failing test
  cannot be written (the audit above: four call sites, each provably non-null).
- **Deterministic, no timing/sleeps/races:** the probe used the existing synchronous seam
  `LadspaInstantiationFailure`, delivered inside `emit Engine::audioEngine()->sampleRateChanged()`
  with `Qt::DirectConnection`; no sleep, wall clock or thread is involved. The probe is not
  committed.
- **Fix at the cause and complete:** no fix. Every caller and sibling was still checked: all four
  `getChannelCount()` call sites (`:66`, `:80`, `:124`, `:211`), `createMatrixWidget()`'s single
  caller (`:204`), the null path (`:187-198`), the only re-entry (`:216-218`) and the plain
  `LadspaControlDialog` (no count accessor).
- **No collateral damage:** no product file, header, serialization, port, ID or undo path is
  touched; `git status` is clean after the revert and rebuild. Old projects and saved data load
  exactly as before because nothing in the load/save path changed.
- **FALSE-POSITIVE evidence:** the code references above
  (`LadspaMatrixControlDialog.cpp:226-229`, `:187-198`, `:66`, `:80`, `:124`, `:211`, `:204`,
  `:216-218`, `LadspaMatrixControlDialog.h:57-79`, `LadspaEffect.cpp:136-139` and `:161-166`,
  `LadspaControls.h:63-66`, `EffectControlDialog.cpp:38`).
- **Not applicable, unchanged:** no audio-thread code is touched (the only file changed is this
  report); undo is untouched; no control command is added, so the ControlCommandsSnapshot canary
  is unchanged; no GUI code changed, so no GUI harness or screenshot is required.
