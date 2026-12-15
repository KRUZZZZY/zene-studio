FIXED

gui-1201-session-load-a-session-tuning-from-the-e-005dcb217181: FIXED

(`LOGS` below is `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-load-a-session-tuning-from-the-e-005dcb217181.r1/logs`;
every command was run from the worktree root unless it starts with `cd build/tests`.)

## What the finding claimed, and what the code did

Luna's sweep (050/m0-train-57) loaded `19-edo.scl` through Edit > Session Tuning, then
`middle-c.kbm` (a valid Scala keymap: size `0`, no mapping line), and the valid keymap was
refused with a status-line error.

Verdict: **REAL**, with TWO gates in the way of the same file - the finding named the second:

- `src/core/SessionTuningScala.cpp:181` (`keymapFields`, historical `:177`) demanded **eight**
  non-comment fields. A zero-entry `.kbm` is exactly the seven header fields (size, first, last,
  middle, base key, base frequency, octave degree) and nothing after them, so the file was refused
  before its size was ever read. The RED run below shows this gate is the one that actually fired.
- `src/core/SessionTuningScala.cpp:303` (the cited `:294`, `keymapOf`) required `size > 0`, so even
  past the header gate a size of `0` was "no keymap size".

The intended contract for both is written down in the tree:

- `src/core/Keymap.cpp:79`: `if (m_map.empty()) {return key;} // exception: empty mapping table means
  linear (1:1) mapping` - and `:97`, `getOctave()` returns 0 for an empty map. An empty map is a
  supported Keymap, not a broken one.
- `src/gui/MicrotunerConfig.cpp:566-606`: the dialog's own `.kbm` loader starts at `i = -7`, reads
  the seven header fields, stops as soon as `i >= limit` (so a declared size of 0 stops with no
  mapping line), and `applyKeymap()` accepts the empty map - the same file, accepted.
- `include/SessionTuning.h:151`: `loadKeymapFile` is documented as "Parse a .kbm file **the way the
  dialog does**", so the parser's own doc comment was already describing the fixed behaviour.
- `src/gui/SessionTuningMenu.cpp:130`: Edit > Session Tuning > Load Keymap... dispatches
  `mts.load_keymap`, so the sweep's refusal is this parser.

Observed refusal before the fix (`logs/test-1-red.log`):

```
FAIL!  : SessionTuningTest::aZeroEntryKeymapLoadsAsALinearMapping() 'loaded.ok' returned FALSE.
   (a zero-entry .kbm was refused: '.../middle-c.kbm' does not look like a .kbm file
   (no keymap size / fields in the .kbm file))
```

## The fix (smallest change at the cause)

`src/core/SessionTuningScala.cpp` only:

- `:181` `keymapFields`: `fields->size() < 8` -> `< 7`. Seven fields are the whole header; the
  mapping lines start at index 7.
- `:303` `keymapOf`: `!sizeOk || size <= 0` -> `!sizeOk || size < 0`, message
  `"the .kbm size field must be a non-negative whole number"`. A declared `0` is the format's "no
  mapping"; a field that is not a whole number or is negative stays refused, and the existing
  `map.size() != size` check (:326) still refuses a file that declares 0 **and** carries mapping
  lines, or declares N and carries another number of lines.

No header changed. No command added, no schema, no `ControlCommandsSnapshot` (the snapshot file is
untouched: `git diff --stat` is two files, the parser and its test). `mts.load_keymap` keeps its
existing `tableMutation` snapshot step - one undo step, unchanged, and this fix cannot add one.

Callers and siblings checked:

- `keymapOf` has exactly one caller, `keymapFields`' result -> `loadKeymapFile`
  (`src/core/SessionTuningScala.cpp:425-473`); `loadKeymapFile` has exactly one caller,
  `src/core/ControlCommandsMts.cpp:227` (`mts.load_keymap`).
- The sibling `.scl` reader in the same file is untouched (this finding is the `.kbm` half).
- The dialog's duplicate loader (`MicrotunerConfig.cpp:566`) already accepted the same file; it is
  NOT changed here, so the two paths now agree instead of disagreeing.
- `Keymap` itself is untouched: `getDegree()`/`getOctave()` already read an empty map as linear, and
  `saveSettings()` writes no `<degree>` child for it, so a project saved with such a keymap reloads
  as the same empty map (no saved-data change).
- `tests/src/gui/SessionTuningMenuTest.cpp:208` writes a *one-field* "broken.kbm" and expects a
  refusal: 1 < 7, so it still refuses, and that test still passes (`logs/test-5-session-tuning-family.log`).

## Test matrix (step 3)

| Path | Held by |
| --- | --- |
| normal path: `19-edo.scl` + `middle-c.kbm` both load; 128-entry table; base note reads the file's 440 Hz; keys 19 apart are exactly an octave apart (linear 1:1 over 19-edo) | `SessionTuningTest::aZeroEntryKeymapLoadsAsALinearMapping` (new, `tests/src/core/SessionTuningTest.cpp:1278`) |
| reconfiguration: a keymap load must not switch activation on/off | same slot (`isActive()` after the load) |
| failure: a header that stops before its octave-degree line (6 fields) is refused `refused` | same slot, `refusedZeroSizeKeymaps()` (`:1258`) |
| failure: a negative size is refused `refused` | same slot |
| refused load leaves prior state: `mts.get_state` identical before/after | same slot, final `sameTable()` |
| failure, sibling shape: declares N, carries another number of lines | existing `aKeymapWhoseMappingLinesDoNotMatchItsDeclaredSizeIsRefused` (unchanged) |
| exhaustion | none: a `.kbm` is one bounded file read parsed into a vector; there is no pool, queue, budget or counter to exhaust |
| audio thread | none: the parse runs on the control thread inside `mts.load_keymap`; the diff contains no render-path code (two files: the parser and the test) |
| supported platforms | no API added at all - one `int` comparison and one `QStringList::size()` check; no Qt-6-only call, no POSIX path, no `windows.h` name. Built and run here: `zene`, `SessionTuningTest`, `SessionTuningPublicationTest`, `SessionTuningMenuTest`, `MicrotunerScaleFileTest`, `ControlSuccessPathsTest` (Linux/GCC, Qt 6) |

## RED - the regression test fails without the fix

```
$ cmake --build build --target SessionTuningTest -j4 > LOGS/build-1-red.log 2>&1                 EXIT=0
$ cd build/tests && ctest -R '^SessionTuningTest$' --output-on-failure > LOGS/test-1-red.log 2>&1
                                                                                                 EXIT=8
```

`logs/test-1-red.log`: `Totals: 29 passed, 1 failed`; the one failure is the new case, on the
sentence quoted above (`Loc: [../../tests/src/core/SessionTuningTest.cpp(1300)]`).

## GREEN - the same test passes with the fix

```
$ cmake --build build --target SessionTuningTest -j4 > LOGS/build-2-green.log 2>&1                EXIT=0
$ cd build/tests && ctest -R '^SessionTuningTest$' > LOGS/test-2-green.log 2>&1                    EXIT=0
$ cd build/tests && ./SessionTuningTest aZeroEntryKeymapLoadsAsALinearMapping \
      > LOGS/test-3-newcase-green.log 2>&1                                                         EXIT=0
```

`logs/test-2-green.log`: `100% tests passed out of 1`. `logs/test-3-newcase-green.log`:
`PASS : SessionTuningTest::aZeroEntryKeymapLoadsAsALinearMapping()`.

Family (the other tests of the same area, plus the dialog's own loader):

```
$ cmake --build build --target SessionTuningPublicationTest SessionTuningMenuTest \
      ControlSuccessPathsTest MicrotunerScaleFileTest -j4 > LOGS/build-3-family.log 2>&1            EXIT=0
$ cd build/tests && ctest -R '^SessionTuning' --output-on-failure \
      > LOGS/test-5-session-tuning-family.log 2>&1                                                 EXIT=0
$ cd build/tests && ctest -R '^MicrotunerScaleFileTest$' --output-on-failure > LOGS/test-6-microtuner.log 2>&1
                                                                                                   EXIT=0
```

`logs/test-5-session-tuning-family.log`: `1/3 SessionTuningTest Passed`, `2/3
SessionTuningPublicationTest Passed`, `3/3 SessionTuningMenuTest Passed`, "100% tests passed out of
3". `logs/test-6-microtuner.log`: `MicrotunerScaleFileTest Passed`.

## Step 4b - the test catches the bug (revert, rebuild, run, restore, rebuild, run)

```
$ git diff -- src/core/SessionTuningScala.cpp > LOGS/fix.patch                     DIFF_EXIT=0
$ git apply -R LOGS/fix.patch                                                  REVERSE_APPLY_EXIT=0 (LOGS/revert-1.log)
$ cmake --build build --target SessionTuningTest ControlSuccessPathsTest -j4 \
      > LOGS/build-4-reverted.log 2>&1                                             EXIT=0
$ cd build/tests && ctest -R '^SessionTuningTest$' --output-on-failure \
      > LOGS/test-7-reverted-red.log 2>&1                                          EXIT=8
        -> Totals: 29 passed, 1 failed; FAIL! : ...aZeroEntryKeymapLoadsAsALinearMapping()
           'loaded.ok' returned FALSE. (a zero-entry .kbm was refused: ... does not look like a
           .kbm file (no keymap size / fields in the .kbm file))
$ git apply LOGS/fix.patch                                                    REAPPLY_EXIT=0 (LOGS/reapply-1.log)
$ cmake --build build --target SessionTuningTest -j4 > LOGS/build-5-restored.log 2>&1   EXIT=0
$ cd build/tests && ctest -R '^SessionTuningTest$' > LOGS/test-9-restored-green.log 2>&1      EXIT=0
        -> 100% tests passed out of 1
```

## The real binary, the sweep's own scenario (control socket)

`mts.load_keymap` is the command Edit > Session Tuning > Load Keymap... dispatches, so the shipped
binary was driven with the same two fixture files as the sweep (`logs/harness-gui-1201.py`, the
repo's shared `tests/control_socket_harness.py`):

```
$ cd <worktree> && cmake --build build --target zene -j4 > LOGS/build-6-zene.log 2>&1      EXIT=0
$ cd <worktree>/tests && QT_QPA_PLATFORM=offscreen PYTHONPATH=<worktree>/tests \
      python3 LOGS/harness-gui-1201.py <worktree>/build/zene LOGS > LOGS/harness-2.log 2>&1   EXIT=0
```

`logs/harness-2.log`:

```
mts.load_scale -> True None
mts.load_keymap -> True None
mts.get_state active=True scale='19 equal divisions of the octave' keymap='middle-c' entries=128
window.screenshot -> True .../gui-1201-middle-c-loaded.png
sha256 6ae96cde5e8fac74b277943c0edcbc02c700a986e47731a869ce6eb1b6703af1
=== PASS ===  session tuning: the zero-entry middle-c.kbm loads over the socket
```

The capture (`logs/gui-1201-middle-c-loaded.png`, read this session) is the main window of the built
`zene` after both loads: no warning dialog and no refusal line, the session intact. The change is in
`src/core`, so no GUI entry point changed; the harness is the end-to-end half of the proof, and it
was run with the fix in place only - the without-fix behaviour is the RED run above.

## Gates (step 5)

```
$ python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOGS/gates-1.log 2>&1
                                                                                 GATES_EXIT=0
```

| gate | result |
| --- | --- |
| fork-sources | PASS (exit 0) |
| all-sources-reproduce | PASS (exit 0) |
| no-upstream-regression | PASS (exit 0) |
| check-namespace | PASS (exit 0) |
| no-tautology | PASS (exit 0) |
| doc-figures | PASS (exit 0) |
| complexity | PASS - no new item in your files |
| file-length | PASS - no new item in your files |

`RESULT: PASS`. Both changed files already registered (`src/core/SessionTuningScala.cpp` is in
`tests/fork-sources.txt`, `tests/src/core/SessionTuningTest.cpp` in `tests/all-sources.txt`), no new
file was added, so nothing is owed to `tests/upstream-modifications.txt`.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted: `LOGS/test-7-reverted-red.log` EXIT=8 (`Totals: 29 passed, 1 failed`; the failure is
  `aZeroEntryKeymapLoadsAsALinearMapping` on the refusal sentence). Restored:
  `LOGS/test-9-restored-green.log` EXIT=0 (`100% tests passed out of 1`). Patch round trip:
  `LOGS/fix.patch`, `REVERSE_APPLY_EXIT=0` (`LOGS/revert-1.log`), `REAPPLY_EXIT=0`
  (`LOGS/reapply-1.log`); the two rebuilds were EXIT=0 (`LOGS/build-4-reverted.log`,
  `LOGS/build-5-restored.log`).
- **The test is deterministic.** No sleeps, no wall clock, no threads: it writes two files into a
  `QTemporaryDir`, calls the registered commands synchronously through `revtest::run`, and compares
  table entries read back from `mts.get_state` and `SessionTuning::noteToFreq` in the same turn. The
  octave assertion is arithmetic (19 keys = one 19-edo octave), not timing.
- **The fix is at the cause and complete: every caller and sibling checked.** The cause is the two
  header/size gates of the one parser (`SessionTuningScala.cpp:181` and `:303`); `keymapOf` has one
  caller (`loadKeymapFile`), which has one caller (`mts.load_keymap`,
  `ControlCommandsMts.cpp:227`), which is what the menu entry dispatches
  (`SessionTuningMenu.cpp:130`). The sibling path into the same file format - the Microtuner
  dialog's own loader (`MicrotunerConfig.cpp:566-606`) - already accepted the file and is unchanged,
  so the two agree; the `.scl` half of the same file is untouched. The `map.size() != size` guard
  still refuses every other disagreement, including "declares 0 and carries mapping lines"
  (`SessionTuningScala.cpp:326`, held by the existing mismatch test).
- **No collateral damage.** Old projects: `Keymap::saveSettings()` writes no `<degree>` child for an
  empty map and `loadSettings()` reads it back as the same empty map, so nothing about the project
  format changes. The loosened checks accept ONLY a file whose size field is a non-negative whole
  number and whose fields are at least the seven-line header: every previously accepted file is
  still accepted (the guards only moved), and the files newly accepted are exactly the zero-entry
  keymaps the format defines. Commands, schemas, the `ControlCommandsSnapshot` canary, the
  undo/journal path and the render path are untouched; `mts.load_keymap` is still one snapshot step.
- **Verdict evidence (REAL, not ALREADY-FIXED / FALSE-POSITIVE).** Pre-fix `src/core/SessionTuningScala.cpp:181`
  was `fields->size() < 8` and `:294` was `size <= 0`; `src/core/Keymap.cpp:79` states the empty map
  is linear 1:1; `src/gui/MicrotunerConfig.cpp:566-606` loads the same file; and the RED run above is
  the observed refusal, with the registry's own sentence naming the header gate.

## Other findings

- `ControlSuccessPathsTest` and `ControlSuccessPaths` fail in this build tree on the MIDI import /
  export filters (`"no import filter in this build takes .../one-note.mid"`, `"the midiexport filter
  is not loadable in this process"`) - nothing to do with keymaps. Proved pre-existing by running the
  same test in the reverted tree: `LOGS/test-8-control-paths-reverted.log` EXIT=8,
  `Totals: 15 passed, 3 failed` (the mixed run is `LOGS/test-4-family.log`). Not touched here.
