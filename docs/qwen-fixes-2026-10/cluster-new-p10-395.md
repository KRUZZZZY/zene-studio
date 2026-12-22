FIXED

# cluster new-p10-395 — Scala keymap `-1` range sentinels clamped to key 0

## Verdict evidence

REAL, in both `.kbm` readers. Before the fix, `keyFieldOf()` in
`src/core/SessionTuningScala.cpp` (pre-fix line 232) ended every key field with
`return std::clamp(key, 0, NumKeys - 1);`, and `keyBoundsOf()` fed first (line
270) and last (line 271) through that one field-blind clamp. So `-1`/`-1`
loaded as bounds `0`/`0`, and `Keymap::getDegree()` (`src/core/Keymap.cpp:102`,
`if (key < m_firstKey || key > m_lastKey) {return -1;}`) then left every key
except 0 unmapped; a concrete first key with last `-1` was refused as
first > last. The dialog reader had the identical collapse:
`src/gui/MicrotunerConfig.cpp` fed the lines straight into models ranged
0..`NumKeys-1` (lines 62-63), so `-1` for last became 0 there too.

The fix translates the sentinel at each parse boundary instead of storing it:
`keyFieldOf()` (`src/core/SessionTuningScala.cpp:235`) takes the field's own
sentinel endpoint and returns it for an exact `-1` (`*ok && key == -1`), with
first passing `0` and last passing `NumKeys - 1` at lines 279-280 — before the
first > last refusal, so `first=60, last=-1` loads as 60..127 instead of being
refused. Middle and base pass `0`, their pre-existing clamped `-1`, and every
non-`-1` negative keeps the old clamp-then-refuse path. The dialog helper
`boundKeyOf()` (`src/gui/MicrotunerConfig.cpp:67`) does the same translation
for lines -6/-5 at lines 613-614. `Keymap` itself is untouched: it keeps its
documented 0..127 stored contract (`src/core/Keymap.cpp:102,175-176`), so
saved projects store 0/127 exactly as older builds already read them.

One honesty note: Scala's own help (https://www.huygens-fokker.org/scala/help.htm,
Mappings section, read this session) shows the template bounds as `0`/`127`
and does not spell out a `-1` sentinel. The change is a strict extension
either way: `first=-1` already clamped to 0 before the fix, and the only
behaviour that changes is an exact `-1` last bound, which previously collapsed
to key 0 or was refused — a file meaning key 0 spells `0`. No documented
`0`/`127` file loads any differently.

## Regression tests

- Core: `aKeymapWithSentinelBoundsLoadsAsTheFullRange`
  (`tests/src/core/SessionTuningTest.cpp:1268`) loads `-1/-1`, `-1/60` and
  `60/-1` keymaps (12-entry maps, middle/base inside each range) through
  `mts.load_keymap` and asserts first/last keys, that both bound keys are
  mapped, and that key 60 renders a positive frequency.
- Dialog: `aKeymapFileWithSentinelBoundsLoadsAsTheFullRange`
  (`tests/src/gui/MicrotunerScaleFileTest.cpp:433`) clicks the keymap column's
  own Load button, answers its file dialog with a `-1/-1` `.kbm`, and asserts
  the applied Song keymap reads first 0 / last `NumKeys-1` with the top key
  mapped. The slot also captures the dialog screenshot described below.

Two test-driver faults were found and fixed in the tests themselves (no
product change): the first GUI run hung 300 s because `applyKeymap()`'s modal
"base key not mapped" warning (the pre-fix state) had no dismissing timer;
the driver now also dismisses message boxes. And the core `last-only` case
first refused for an unrelated reason — base key 0 lay below first=60, which
the table builder rightly refuses — so that case's middle/base moved to 60.

## Commands and EXIT codes (all output in the run's logs folder)

| Step | Command | EXIT |
|---|---|---:|
| RED build (both new tests, no product change yet) | `cmake --build build --target SessionTuningTest MicrotunerScaleFileTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?` | 0 |
| RED run, first attempt | `ctest -R '^(SessionTuningTest\|MicrotunerScaleFileTest)$' --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?` (core slot failed `expectedLast 127` vs 0; GUI slot hung on the modal warning above) | 8 |
| RED run, GUI slot after driver fix | `timeout 180 ctest -R '^MicrotunerScaleFileTest$' --output-on-failure > .../logs/test-3.log 2>&1; echo EXIT=$?` (`Actual (keymap->getLastKey()): 0`, `Expected (NumKeys - 1): 127`) | 8 |
| GREEN build | `cmake --build build --target zene SessionTuningTest MicrotunerScaleFileTest -j4 > .../logs/build-4.log 2>&1; echo EXIT=$?` | 0 |
| GREEN run, first attempt | `timeout 300 ctest -R '^(SessionTuningTest\|MicrotunerScaleFileTest)$' --output-on-failure > .../logs/test-4.log 2>&1; echo EXIT=$?` (core `last-only` fixture refused: base key 0 unmapped; fixture corrected, see above) | 8 |
| GREEN run, corrected fixture | `cmake --build build --target SessionTuningTest -j4 > .../logs/build-5.log 2>&1` (0), then the same ctest pair `> .../logs/test-5.log 2>&1; echo EXIT=$?` | 0 |
| 4b: export + reverse product patch | `git diff -- src/core/SessionTuningScala.cpp src/gui/MicrotunerConfig.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch; echo EXIT=$?` | 0 |
| 4b: rebuild without fix | `cmake --build build --target zene SessionTuningTest MicrotunerScaleFileTest -j4 > .../logs/build-6.log 2>&1; echo EXIT=$?` | 0 |
| 4b RED | `timeout 300 ctest -R '^(SessionTuningTest\|MicrotunerScaleFileTest)$' --output-on-failure > .../logs/test-6.log 2>&1; echo EXIT=$?` (both sentinel slots: `getLastKey(): 0` vs expected 127) | 8 |
| 4b: reapply patch | `git apply .../logs/fix.patch; echo EXIT=$?` | 0 |
| 4b: rebuild with fix | `cmake --build build --target zene SessionTuningTest MicrotunerScaleFileTest -j4 > .../logs/build-7.log 2>&1; echo EXIT=$?` | 0 |
| 4b GREEN | same ctest pair `> .../logs/test-7.log 2>&1; echo EXIT=$?` (100% passed, 2/2) | 0 |
| GUI harness screenshot | `ZENE_KBM_SENTINEL_SHOT=.../logs/kbm-sentinel-dialog.png timeout 180 ./build/tests/MicrotunerScaleFileTest aKeymapFileWithSentinelBoundsLoadsAsTheFullRange > .../logs/gui-screenshot-2.log 2>&1; echo EXIT=$?` | 0 |
| Family build + run | `cmake --build build --target SessionTuningPublicationTest SessionTuningMenuTest -j4 > .../logs/build-8.log 2>&1` (0); `timeout 600 ctest -R 'SessionTuning\|Microtuner' --output-on-failure > .../logs/test-9.log 2>&1; echo EXIT=$?` (4/4 passed; an earlier `test-8.log` EXIT 8 had 2 `Not Run` because those binaries were not yet built) | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gate-1.log 2>&1; echo EXIT=$?` — all eight rows PASS, `RESULT: PASS` | 0 |

The screenshot (`kbm-sentinel-dialog.png`, 27203 bytes, sha256
`6dabfc3018572405c4d1ea06999e32732ad18878b5ee21bb168c957ff70dcb1e`) was
captured by the product's own `window.screenshot window=active` (logged in
`gui-screenshot-2.log`) after the test drove the dialog's Load button and
answered its file picker with the `-1/-1` file. It shows the keymap
`sentinel-bounds` applied with FIRST 0, LAST 127, MIDDLE 60, BASE N. 69 and
the 0..11 mapping — the state the fix changes.

## Registration

`src/core/SessionTuningScala.cpp` is already a fork source
(`tests/fork-sources.txt:2323`). `tests/upstream-modifications.txt` gains one
line for `src/gui/MicrotunerConfig.cpp` naming cluster new-p10-395. No header
changed. No control command was added; parsing still happens off the audio
thread in `loadKeymapFile`/`loadKeymapFromFile` before any table is built.

## Self-check

Answers to the ASK items from `submit_check.py` (`logs/submit-1.log`, RESULT:
PASS), each with the evidence above:

1. **The regression test FAILS with the product change reverted and PASSES
   with it.** 4b pair on the final test source: with `fix.patch` reversed,
   `test-6.log` EXIT=8 — both sentinel slots failed on
   `getLastKey(): 0` vs expected 127 (core line 33-34, dialog line 97-98 of
   that log); with the patch reapplied, `test-7.log` EXIT=0 (2/2 passed).
2. **Deterministic, no wall-clock timing, sleeps or races.** The core slot
   loads fixture files through `mts.load_keymap` and asserts the stored
   `Keymap` synchronously. The dialog slot's seam is the `QTimer::singleShot`
   armed before the Load click, which runs inside `QFileDialog`'s modal loop
   (the `AafImportMenuTest` pattern): it names the file in the dialog's
   `fileNameEdit` field and accepts it, and a second timer dismisses the
   modal warning so the assertion — not a timeout — reports a failure. No
   `qWait` and no elapsed-time assertion anywhere; the same slot passed in
   `test-5`, `test-7`, `test-9` and both screenshot runs, producing a
   byte-identical screenshot (same sha256 twice).
3. **Fix at the cause and complete.** Both `.kbm` readers were changed and
   only they: the core `keyFieldOf()` sentinel translation
   (`SessionTuningScala.cpp:235,279-280`, before the first > last refusal)
   and the dialog's `boundKeyOf()` (`MicrotunerConfig.cpp:67,613-614`).
   `Keymap` storage was deliberately not changed — `getDegree()`
   (`Keymap.cpp:102`) and `loadSettings()`'s clamp (`Keymap.cpp:175-176`)
   keep the 0..127 contract, so a raw `-1` never reaches them. Middle/base
   keys pass sentinel 0, identical to their old clamped `-1`; other negatives
   keep the clamped path, so the malformed-field refusal slot still passes.
4. **No collateral damage.** Only an exact `-1` last bound changes behaviour
   (first `-1` already produced 0); saved projects still store 0/127 through
   the unchanged `saveSettings()`, which older builds read as before. No new
   limit or refusal was added — the one load that stops being refused
   (`first=60, last=-1`) is the bug itself. The whole SessionTuning/Microtuner
   family passes 4/4 (`test-9.log` EXIT=0).
5. **Not ALREADY-FIXED / FALSE-POSITIVE:** the verdict is FIXED, evidenced in
   the section above (pre-fix clamp at old `SessionTuningScala.cpp:232`,
   RED runs showing `getLastKey() == 0`).

## Other findings

- Scala's published help does not document a `-1` bound sentinel (noted
  above); if the queue wants format-purist behaviour instead, the core change
  would be to refuse `-1` last rather than translate it. Left as an extension
  because it cannot change any documented file's loading.
- `Keymap::loadSettings()` (`src/core/Keymap.cpp:175-176`) still clamps a
  stored `-1` in a project file to 0 for both bounds. Projects only ever
  store the translated 0/127 now, and clamped storage is the documented
  contract, so this was left alone.
