FIXED

## Verdict: REAL, fixed

Placeholder effects (a `DummyEffect` for a missing module, and a hosted wrapper
whose plug-in binary is missing) could lose the stable ID they were assigned
when an older project that carried no usable `id` was opened and saved: the
saved XML contained no `id` at all (or the old unusable one), so the next open
assigned a different `fx-<n>` and a cached device address was orphaned.

### Evidence (before the fix, this tree)

* `src/core/EffectChain.cpp:168` and `:173` - both placeholder branches of
  `EffectChain::saveSettings()` write the file's own XML back through
  `Effect::preservedXmlWithChangedGenericSettings()`.
* `src/core/Effect.cpp:152-171` (pre-fix) - that helper imports the preserved
  element and merges only the generic settings whose current value differs
  from the loaded snapshot.
* `src/core/Effect.cpp:216-229` - `Effect::loadSettings()` keeps the
  constructor-assigned ID when the element carries no valid `id` (absent,
  unparseable, or negative), and calls `ProjectIds::noteLoadAssignment()`.
* `src/core/Effect.cpp:111-124` (`saveGenericSettings()` writes `id` from
  `m_id`) plus `:146-149` (`rememberLoadedGenericSettings()` snapshots
  `genericSettings()`, which synthesizes `id` from the live models) - so the
  snapshot held the constructor-assigned ID. On save, `now == loaded` for
  `id`, the diff wrote nothing, and the imported copy - which had no valid
  `id` attribute - was written verbatim. Reopening assigned a new number.
* The normal-device branch already behaved correctly:
  `EffectChain::saveSettings()`'s else-branch (`src/core/EffectChain.cpp:177`)
  goes through `Effect::saveState()` -> `saveGenericSettings()`, which always
  writes the current ID. Only the two placeholder branches lost it.

### The fix

* `src/core/Effect.cpp:170-178` - after the changed-settings merge,
  `preservedXmlWithChangedGenericSettings()` writes the effect's current ID
  unless the preserved element already carries exactly it:
  `if (merged.attribute("id") != currentId) merged.setAttribute("id", currentId);`
  A valid ID already in the file is left byte-identical; a missing, invalid,
  or stale one is replaced by the live ID, matching what a present device's
  save writes.
* `include/Effect.h:119-122` - the helper's doc comment records the exception
  to "keeps the file's bytes exactly" (comment only, no declaration change).
* Both placeholder branches call the one helper, so both are fixed by the one
  change; no caller was changed. Siblings checked: the normal branch already
  writes the ID (above); clip effects and chain presets save through the same
  `EffectChain::saveSettings()`; the instrument placeholder
  (`InstrumentTrack`'s preserved instrument) has no stable ID of its own -
  instruments are addressed by their track ID, and `Instrument` has no
  `id()`/`m_id` - so there is no instrument sibling of this defect.

### Regression tests

In `tests/src/core/MissingDevicesRound2Test.cpp` (the file that already holds
`unavailableEffectSurvivesSavingIntoASecondDocument`), four cases:

* `aPlaceholderWithoutAnIdInTheFileKeepsItsAssignedIdOnSave` - a chain loaded
  from id-less XML (the `DummyEffect` path, via `EffectChain::loadSettings`),
  saved, and reopened: the saved element carries the placeholder's assigned
  ID, its device XML (`QUJD`) is kept, and the reopened chain restores the
  same ID.
* `anUnavailableDeviceWithoutAnIdInTheFileKeepsItsAssignedIdOnSave` - the
  wrapper path (`UnavailablePlaceholderEffect` + `setPreservedPluginData`)
  writes its assigned ID into the preserved XML.
* `aPlaceholderWithAnInvalidIdInTheFileKeepsItsAssignedIdOnSave` - `id="notanumber"`
  is upgraded to the assigned ID on save.
* `aPlaceholderWithAValidIdInTheFileKeepsThatIdOnSave` - `id="4242"` is kept
  exactly (no collateral damage).

The two hosted-effect fixtures in
`tests/src/core/MissingDevicesPreserveTest.cpp`
(`hostedEffectWithAMissingBinaryKeepsItsXml`, vst3/clap rows) now carry
`id="4242"`, so that test's byte-exact assertion covers the unchanged
valid-ID path; the id-less upgrade is covered by the Round2 cases above.
(The new cases were first drafted in the Preserve file; the file-length gate
rejected that placement - `feature-check-1.log`: FAIL file-length, 562 code
lines - so they live in Round2, at test #221, where the proof check finds
them.) All cases are deterministic: literal XML in, saved element read back;
no clock, sleep, thread, or plug-in-directory dependence beyond Round2's
existing harness.

### Commands and EXIT codes (final proof sequence)

Logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-54.r1/logs`.

| Step | Command | Exit |
| --- | --- | --- |
| Capture product patch | `git diff -- src/core/Effect.cpp include/Effect.h > .../logs/fix.patch` | 0 |
| Reverse it | `git apply -R .../logs/fix.patch` | 0 |
| RED build | `cmake --build build --target MissingDevicesRound2Test MissingDevicesPreserveTest -j4 > logs/build-7.log 2>&1` | 0 |
| RED run | `ctest -R '^MissingDevicesRound2Test$' --output-on-failure > logs/test-8.log 2>&1` (from `build/tests`) | **8** - 3 failed on the ID assertions (`Actual "": "" vs Expected "5"`, `"" vs "6"`, `"notanumber" vs "7"`), 6 passed; the valid-ID case passes with and without the fix |
| Restore | `git apply .../logs/fix.patch` | 0 |
| GREEN build (incl. `zene`, since `include/Effect.h` changed) | `cmake --build build --target MissingDevicesRound2Test MissingDevicesPreserveTest StableTrackIdsTest zene -j4 > logs/build-8.log 2>&1` | 0 |
| GREEN run (family) | `ctest -R 'MissingDevices\|StableTrackIds' --output-on-failure > logs/test-9.log 2>&1` (from `build/tests`) | **0** - 3/3 passed (MissingDevicesPreserveTest, MissingDevicesRound2Test, StableTrackIdsTest) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/feature-check-2.log 2>&1` | **0** - all eight rows PASS |

An earlier draft of the same assertions in `MissingDevicesPreserveTest`
(`build-1.log`/`test-1.log`, exit 8 without the fix; `build-2.log`/`test-2.log`,
exit 0 with it) was superseded by the move to Round2 described above; the
table above is the proof for the committed test location.

## Self-check

* **Fails without the fix, passes with it.** Reversing only the product change
  (`git apply -R logs/fix.patch`) and rebuilding makes the three new
  ID-assertion cases fail in `MissingDevicesRound2Test` (exit 8, `test-8.log`,
  failures at the `saved.attribute("id")` comparisons, not build errors);
  restoring it makes the whole family pass (exit 0, `test-9.log`). The test
  file was identical in both runs.
* **Deterministic.** Literal XML strings, public chain APIs
  (`loadSettings`/`saveSettings`/`appendEffect`), saved-element read-back.
  No wall clock, sleeps, races, or randomness; the asserted ID is read from
  the live placeholder (`QString::number(placeholder->id())`), never a guessed
  constant (except the intentional valid-ID case, 4242).
* **At the cause, and complete.** The cause was the changed-settings diff
  treating the synthesized snapshot ID as "already in the file". The fix is in
  the one helper both placeholder branches use (`EffectChain.cpp:168,173`
  checked); the normal branch already wrote the ID and is untouched.
* **No collateral damage.** A valid ID in the file is not rewritten
  (attribute compared before setting), so byte-exact preservation for
  current projects is unchanged - `MissingDevicesPreserveTest`'s exact-XML
  cases pass unmodified in strength (fixtures gained `id="4242"`; assertions
  unchanged). No limit or check was added; old projects load exactly as
  before and only gain the ID attribute on their next save. No skip was added
  anywhere.
* **Realtime, undo, commands.** The changed code runs only on the save path
  (control thread); nothing was added to any audio-thread path - no
  allocation, lock, wait, or logging there. Undo is untouched (this changes
  what a save writes, not what an action records), and no control command was
  added, so no snapshot moves.
* **Registration.** `tests/upstream-modifications.txt` gains entries for
  `src/core/Effect.cpp` and `include/Effect.h` (both already-listed inherited
  files, new cluster reason, file ends with a newline). No new product file;
  no new test file (cases joined the existing Round2 target), so no
  `fork-sources.txt` entry is needed. `feature_check.py` passes all gates
  (`feature-check-2.log`, exit 0), including complexity (new test functions
  are short, straight-line) and file-length.
* **Header rebuild.** `include/Effect.h` changed (comment only); `zene` and
  both test targets were rebuilt with it (`build-8.log`, exit 0).
* **ALREADY-FIXED / FALSE-POSITIVE evidence item.** Not applicable: the
  verdict is FIXED. The defect was real on this branch, per the pre-fix
  evidence at the top of this report (`EffectChain.cpp:168,173` placeholder
  branches, `Effect.cpp` pre-fix `:152-171` diff-merge, `:216-229` ID
  assignment kept at load) and the RED run (`test-8.log`, exit 8).

## Other findings

None confirmed. (Inspected, not changed and not tested here: the
`DummyEffect` built with a null element in
`src/gui/modals/EffectSelectDialog.cpp:227` takes the same preserved-XML save
branch; whatever it does on save is pre-existing behaviour this fix does not
alter for a null element - `QDomElement::setAttribute` on a null element is a
no-op.)
