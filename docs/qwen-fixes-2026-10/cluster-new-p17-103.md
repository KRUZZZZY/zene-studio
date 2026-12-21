FIXED

## Verdict

REAL, fixed. The sends picker in `MixerSendsBanner::fillPicker()` built its
change-detection signature by concatenating `"<channelId>=<m_name>;"` entries
into one flat string (`src/gui/MixerSendsBanner.cpp:107` before the fix) and
compared that string against the cached `m_pickerSignature`
(`include/MixerSendsBanner.h:67`). Channel names are free text and were never
escaped, so delimiter text inside a name was indistinguishable from entry
boundaries. Concrete collision (verified): with returns `ch-A` named `Alpha`
and `ch-B` named `Beta`, renaming `ch-A` to `Alpha;ch-B=Beta` and dropping
`ch-B`'s bus flag produces the byte-identical signature
`ch-A=Alpha;ch-B=Beta;`, so the `if (signature != m_pickerSignature)` guard at
`:110` skipped the `clear()`/`addItem()` rebuild at `:113-114` and the picker
kept offering the removed return. Channel ids are predictable
(`ch-<n>`, `src/core/ControlVocabulary.cpp:170`), so the colliding text is
trivially constructible.

## Fix

- `src/gui/MixerSendsBanner.cpp:97` `fillPicker()`: the signature string is
  replaced by a structured `QList<QPair<QString,QString>>` of
  `(channelId, name)` entries, compared element-wise. A name-only change
  still differs (pair second element), so renames still rebuild the picker;
  the `QSignalBlocker` (`:109`) and the `setCurrentIndex(findData(target))`
  step (`:116`) are unchanged.
- `include/MixerSendsBanner.h:67`: `QString m_pickerSignature` becomes
  `QList<QPair<QString, QString>> m_pickerEntries` (with `QList`/`QPair`/
  `QString` includes). The cache is in-memory only and never serialised, so
  no saved-project compatibility impact.

Sibling checked and left alone (out of scope): `vcaSignatureOf()` in
`src/gui/MixerView.cpp:544` has the same unescaped-delimiter pattern
(`"%1:%2:%3;"` over group id/name/member-count). It was not changed in this
unit; noted under Other findings.

## Regression test

`tests/src/gui/MixerSendsOnFadersTest.cpp` –
`thePickerSignatureDoesNotConfuseDifferentChannelLists`: creates two returns,
enables sends-on-faders on the first, renames the first to
`"<name1>;<ch(second)>=<name2>"`, un-busses the second, syncs twice
(the existing `sync()` helper, no sleeps), and asserts the picker count
drops by one, `findData(ch(second)) == -1` and the first entry's text is the
new collision name; then restores name/bus flag and asserts the picker is
whole again. Deterministic, GUI-thread only.

## Evidence (commands and exit codes, logs in the run's log folder)

- `cmake --build build --target MixerSendsOnFadersTest -j4` (test added, no
  product fix yet) → `build-1.log`, EXIT=0
- `ctest -R MixerSendsOnFadersTest --output-on-failure` (from `build/tests`)
  → `test-1.log`, EXIT=8 — RED as expected:
  `FAIL! ... thePickerSignatureDoesNotConfuseDifferentChannelLists()`
  `Actual (picker->count()): 4` / `Expected (countBefore - 1): 3` at
  `tests/src/gui/MixerSendsOnFadersTest.cpp(204)`; all other slots passed.
- `cmake --build build --target MixerSendsOnFadersTest -j4` (fix applied) →
  `build-2.log`, EXIT=0
- `ctest -R MixerSendsOnFadersTest --output-on-failure` → `test-2.log`,
  EXIT=0 — GREEN, 1/1 passed.
- Revert-proof (procedure 4b):
  `git diff -- src/gui/MixerSendsBanner.cpp include/MixerSendsBanner.h >
  .../logs/fix.patch && git apply -R .../logs/fix.patch`, rebuild →
  `build-3-reverted.log`, EXIT=0; ctest → `test-3-reverted.log`, EXIT=8 (FAIL
  without the fix). Then `git apply .../logs/fix.patch`, rebuild →
  `build-4-restored.log`, EXIT=0; ctest → `test-4-restored.log`, EXIT=0 (PASS
  with the fix).
- `cmake --build build --target zene -j4` → `build-5-zene.log`, EXIT=0
  (header change rebuilt every includer: `MixerView.cpp`, the test).
- GUI driver over the control socket (`bus.create` ×2 →
  `mixer.rename_channel` → `window.mixer_view` sends_on_faders →
  `mixer.rename_channel` to `Alpha;ch-10=Beta` → `bus.remove` →
  `window.screenshot`), bounded wait for the 500 ms mixer sync pass →
  `driver3.log`, EXIT=0. Screenshot `sends-banner-collision.png`
  (sha256 aaced4427a00d7ebdfdc550011234805787e41c178848f42eb7bb455c279610d)
  shows the banner reading `Sends on faders: Alpha;ch-10=Beta` with the
  picker rebuilt to the new name and no stale second entry. (First driver
  run `driver.log` used the wrong id field and captured before a sync pass;
  superseded by `driver3.log`.)
- `python3 .../feature_check.py <worktree>` → `feature-check.log`, EXIT=0,
  RESULT: PASS (fork-sources, all-sources-reproduce, no-upstream-regression,
  check-namespace, no-tautology, doc-figures, complexity, file-length all
  PASS).

## Self-check

- **Regression test fails without the fix, passes with it.** RED before the
  product change: `test-1.log`, EXIT=8 (`Actual (picker->count()): 4` /
  `Expected (countBefore - 1): 3` at
  `tests/src/gui/MixerSendsOnFadersTest.cpp(204)`). Revert-proof per
  procedure 4b: with the product patch reverse-applied, `test-3-reverted.log`
  EXIT=8; re-applied, `test-4-restored.log` EXIT=0. Both runs built with
  `cmake --build build --target MixerSendsOnFadersTest -j4` (EXIT=0 each)
  and run from `build/tests` via `ctest -R MixerSendsOnFadersTest`.
- **Deterministic.** The test drives the GUI synchronously: it sets names and
  the bus flag directly on the mixer channels, then calls the existing
  `sync()` helper (two `MixerView::syncWithMixer()` passes, no sleeps, no
  wall-clock, no races). The collision string is constructed from the actual
  channel ids/names at runtime, so it holds regardless of channel numbering.
  (The bounded wait lives only in the throwaway screenshot driver, not in
  the regression test.)
- **Fix at the cause, complete.** The only producer/consumer of the signature
  is `MixerSendsBanner::fillPicker(int)` (`src/gui/MixerSendsBanner.cpp:97`);
  it now builds and compares a structured `QList<QPair<QString,QString>>`.
  The sole caller path is `MixerView::syncWithMixer()` →
  `m_sendsBanner->refresh()` (`src/gui/MixerView.cpp:596`), unchanged. The
  `QSignalBlocker` and `setCurrentIndex(findData(target))` steps are
  preserved, and a name-only rename still differs (pair's second element),
  so picker labels still refresh. `zene` and the test target rebuilt clean
  (`build-5-zene.log`, EXIT=0). The parallel `vcaSignatureOf()` pattern in
  `src/gui/MixerView.cpp:544` was inspected and deliberately left alone
  (out of scope); see Other findings.
- **No collateral damage.** `m_pickerEntries` is in-memory view state, never
  serialised; no project file, undo or command surface changes. No new
  limits or checks were added. All pre-existing slots in
  `MixerSendsOnFadersTest` pass in both RED and GREEN runs (9 passed, 1
  failed in RED — only the new slot).
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable — verdict is FIXED;
  the bug was reproduced on this branch before the fix (see test-1.log).

## Other findings

- `src/gui/MixerView.cpp:544` `vcaSignatureOf()` has the same
  unescaped-delimiter signature pattern (`"%1:%2:%3;"` over VCA group id,
  name and member count). A group name containing `:<digits>;<id>:...` text
  could in principle collide the same way. Out of scope for this unit; a
  structured comparison there would remove the class.
