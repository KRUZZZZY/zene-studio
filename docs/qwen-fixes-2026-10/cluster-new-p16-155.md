ALREADY-FIXED

# Cluster new-p16-155: OpulenZ SBI signature check

The finding says `plugins/OpulenZ/Opulenz.cpp:510` calls `startsWith("SBI\0x1a")`, so the
embedded NUL ends the C string and the fourth signature byte (`0x1a`) is never checked.
That was true of the inherited code. It is not true of this branch: the check already
compares all four bytes, and a regression test for exactly this defect is already on the
branch and fails when the old expression is put back.

## Where the code is now

`plugins/OpulenZ/OpulenZ.cpp:625-631` (branch `bugs/qwen-new-p16-155`, HEAD at session
start `34b5e30a245fd42db92770b54f8079204dad0a45`):

```cpp
QByteArray sbidata = sbifile.read(52);
// The SBI signature is four bytes: "SBI" followed by 0x1a. A plain
// string literal stops at the first NUL, so the length is explicit.
if( !sbidata.startsWith(QByteArray{"SBI\x1a", 4}) ) {
    printf("No SBI signature\n");
    return;
}
```

`QByteArray{"SBI\x1a", 4}` is the four bytes `53 42 49 1a`, and the explicit length makes
`startsWith` compare four bytes instead of `qstrlen()`. A file whose fourth byte is not
`0x1a` is now rejected before any model write.

## The fix is already on this branch

| Evidence | Result |
|---|---|
| `git log --oneline -8 -- plugins/OpulenZ/OpulenZ.cpp` | `9966b721a3 Fix cluster new-p9-334-port SBI signature check` |
| `git merge-base --is-ancestor 9966b721a3 HEAD; echo EXIT=$?` | `EXIT=0` (the fix commit is an ancestor of HEAD) |
| `git blame -L 618,640 plugins/OpulenZ/OpulenZ.cpp` | line 628 attributed to `9966b721a3`, the four-byte form |
| `git show --stat 9966b721a3` | touches `plugins/OpulenZ/OpulenZ.cpp` (4 +-), `tests/src/plugins/PluginPortsMigrationTest.cpp` (+66), `tests/upstream-modifications.txt` |

I made no product change in this session. The fix and its test were accepted from cluster
`new-p9-334-port` and merged into the line this worktree sits on (`9966b721a3` is in
`git log --oneline -8 -- plugins/OpulenZ/OpulenZ.cpp` above `5ab2081794` and
`4dbb49ec5e`).

## The regression test that catches it

`tests/src/plugins/PluginPortsMigrationTest.cpp:1503` (data) and `:1516` (body) hold
`PluginPortsMigrationTest::invalidSbiSignatureIsRejected`, registered in
`tests/CMakeLists.txt:5067` with the rest of the binary. It loads the live migrated
`opulenz` module (`PART_C_MIGRATED_opulenz`), names the track `OpulenZ` (the plugin's
stored name, so a decoded file renames it), writes a 52-byte file whose first bytes are
the row's signature plus the name field `Invalid SBI Patch`, and calls
`OpulenzInstrument::loadFile()` on it.

| Row (`:1509`-`:1513`) | Signature | Expected |
|---|---|---|
| `wrong fourth byte` | `SBIX` | track name unchanged |
| `truncated signature` | `SBI` | track name unchanged |
| `genuine signature` | `SBI\x1a` | track renamed to the file's name field |

I reverted only the product hunk (the historical fix diff, applied in reverse), rebuilt
the `opulenz` module and ran the slot: two rows fail, with the malformed file accepted
and its name field written into the track. Restored and rebuilt: all rows pass.

## Commands and exit codes

All commands ran in
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-155`,
ctest and the test binary from `build/tests`. Logs are new numbered files under
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-155.r1/logs`.

| # | Exact command | Exit | Log |
|---|---|---:|---|
| 1 | `git log --oneline -8 -- plugins/OpulenZ/OpulenZ.cpp` | 0 | shown above |
| 2 | `git merge-base --is-ancestor 9966b721a3 HEAD; echo EXIT=$?` | 0 | `EXIT=0` |
| 3 | `git blame -L 618,640 plugins/OpulenZ/OpulenZ.cpp` | 0 | shown above |
| 4 | `cmake --build build --target PluginPortsMigrationTest -j4` | 0 | `build-1.log` |
| 5 | `ctest -R '^PluginPortsMigrationTest$' --output-on-failure` (cwd `build/tests`) | 8 | `test-1.log.gz` |
| 6 | `git diff 9966b721a3^ 9966b721a3 -- plugins/OpulenZ/OpulenZ.cpp > logs/fix.patch` | 0 | `fix.patch` |
| 7 | `git apply -R logs/fix.patch` | 0 | `REVERSE_APPLY_EXIT=0` |
| 8 | `cmake --build build --target opulenz -j4` | 0 | `build-2.log` |
| 9 | `QT_QPA_PLATFORM=offscreen ./PluginPortsMigrationTest invalidSbiSignatureIsRejected` | 2 | `test-2-red.log` |
| 10 | `git apply logs/fix.patch` | 0 | `APPLY_EXIT=0` |
| 11 | `cmake --build build --target opulenz -j4` | 0 | `build-3.log` |
| 12 | `QT_QPA_PLATFORM=offscreen ./PluginPortsMigrationTest invalidSbiSignatureIsRejected` | 0 | `test-3-green.log` |
| 13 | `ctest -R '^PluginPortsMigrationTest$' --output-on-failure` (cwd `build/tests`) | 8 | `test-4-family.log.gz` |
| 14 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `feature-check-1.log` |
| 15 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p16-155` | 0 | `submit-check-2.log` (`RESULT: PASS - submit`) |

Step 9 (RED, the historical buggy expression back in the product file):

```
FAIL!  : PluginPortsMigrationTest::invalidSbiSignatureIsRejected(wrong fourth byte) Compared values are not the same
   Actual   (track->displayName()): "Invalid SBI Patch               "
   Expected (originalName)        : "OpulenZ"
   Loc: [../../tests/src/plugins/PluginPortsMigrationTest.cpp(1563)]
FAIL!  : PluginPortsMigrationTest::invalidSbiSignatureIsRejected(truncated signature) ...
Totals: 3 passed, 2 failed, 0 skipped, 0 blacklisted, 550ms
EXIT=2
```

Step 12 (GREEN, fix restored):

```
PASS   : PluginPortsMigrationTest::invalidSbiSignatureIsRejected(wrong fourth byte)
PASS   : PluginPortsMigrationTest::invalidSbiSignatureIsRejected(truncated signature)
PASS   : PluginPortsMigrationTest::invalidSbiSignatureIsRejected(genuine signature)
Totals: 5 passed, 0 failed, 0 skipped, 0 blacklisted, 527ms
EXIT=0
```

`git status --short` after step 11 printed nothing: the tree is back to the committed
state.

## Family run (step 5 and step 13, identical)

`Totals: 99 passed, 4 failed, 2 skipped, 0 blacklisted` both times, and
`invalidSbiSignatureIsRejected`'s three rows PASS both times. The four failures are
environmental and unrelated to this file:

```
FAIL! : malletsVoiceLimitIsEnforcedPerInstrument() ... (Mallets note 0 of instrument 0 was silenced ...)
FAIL! : malletsVoiceLimitSurvivesDeviceChange()     ...
FAIL! : nonRealtimeLadspaEffectsAreInvalid() ... (SWH Decimator test fixture was not loaded)
FAIL! : slice8PluginsAreLiveAndExact() ... (malletsstk rendered silence)
```

Cause, checked: `ls -d .../zene-studio-program/thirdparty` -> `No such file or directory`
(so `thirdparty/stk-rawwaves/marmstk1.raw` and `sinewave.raw` are missing, which the log
prints repeatedly), and `ls /usr/lib/ladspa` lists no `decimator`. The same four fail
before and after the product hunk is reverted, so they do not depend on the SBI check.

## Gates

`feature_check.py`, `EXIT=0`, saved as `feature-check-1.log`:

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

## Self-check

**1. The regression test FAILS with your product change reverted and PASSES with it (exit
codes).** Reverted: `git apply -R logs/fix.patch` -> `REVERSE_APPLY_EXIT=0`, rebuild
`build-2.log` -> 0, run -> **EXIT=2** with `Totals: 3 passed, 2 failed` (`test-2-red.log`,
failure quoted above: the track was renamed to `Invalid SBI Patch`, i.e. the malformed
file was parsed). Restored: `git apply logs/fix.patch` -> `APPLY_EXIT=0`, rebuild
`build-3.log` -> 0, run -> **EXIT=0** with `Totals: 5 passed, 0 failed` (`test-3-green.log`).
The only product hunk involved is `plugins/OpulenZ/OpulenZ.cpp:626-628`; the patch I
reverse-applied is the historical fix diff, printed in full in `fix.patch`.

**2. The test is deterministic: no wall-clock timing, sleeps or races.** It writes a
fixed 52-byte buffer (`QByteArray sbi(52, '\0')`, signature bytes copied per row, name
field `"Invalid SBI Patch"` padded to 32 bytes) into a `QTemporaryDir`, calls
`OpulenzInstrument::loadFile()` synchronously on the test thread and asserts on
`track->displayName()`. The only seam is the data-driven `QTest` column `signature`, and
no thread, timer, sleep or real audio device is involved; the file-open check is the
synchronous code under test.

**3. The fix is at the cause and complete.** The SBI parser exists once in the product:
`plugins/OpulenZ/OpulenZ.cpp:618-631` inside `OpulenzInstrument::loadFile()`. Every caller
reaches it through `Instrument::loadFile`: `src/gui/instrument/InstrumentTrackWindow.cpp:609`
(the file-dialog path), `src/core/ControlCommandsBrowserMedia.cpp:311` and
`src/core/PresetPreviewPlayHandle.cpp:148`. All three therefore get the four-byte check;
none of them compares signatures itself. No header was touched, so no other target needed
a rebuild beyond the `opulenz` module and the harness that loads it. The one sibling copy,
`tests/reference/OpulenZ/OpulenZ.cpp:600`, still has the old expression on purpose: it is
the frozen pre-migration upstream snapshot (`tests/reference/ORIGIN.tsv` records its blob),
built as the baseline module `partc_ref_opulenz` so the port can be compared against the
old behaviour, not part of the product. Registration is in place at
`tests/upstream-modifications.txt:2835`.

**4. No collateral damage: old projects and saved data still load as before.** The check
only rejects a file whose fourth byte is not `0x1a`, and genuine SBI patches still decode:
the positive-control row (`genuine signature`) renames the track from the file's name
field and passes in both RED (old code) and GREEN (new code) runs, so the fix did not
start rejecting valid files. Nothing else changed: `git diff` against the base is empty
apart from this report, and the family run reports the same totals and the same four
environment failures before and after the product hunk is reverted (99 passed / 4
environment failures / 2 skipped in both `test-1.log.gz` and `test-4-family.log.gz`).

**5. If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the
intended contract that shows it.** `plugins/OpulenZ/OpulenZ.cpp:628`:
`if( !sbidata.startsWith(QByteArray{"SBI\x1a", 4}) ) {`, introduced by
`9966b721a3db9b8475b0a585a7987939bd32d6f0` which is an ancestor of HEAD
(`git merge-base --is-ancestor` -> 0), with the regression test at
`tests/src/plugins/PluginPortsMigrationTest.cpp:1516` proving the defect is caught.

**Realtime, undo, commands.** No product code changed in this session, so nothing new
runs on the audio thread, no undo step is added or merged and no control command is
added. `loadFile()` runs on the UI/agent thread when a user opens a patch file, not in
`playImpl`/`processImpl`.

## Other findings

* The `PluginPortsMigrationTest` family has four environment failures on this box, not
  code defects: `malletsVoiceLimitIsEnforcedPerInstrument`,
  `malletsVoiceLimitSurvivesDeviceChange` and `slice8PluginsAreLiveAndExact` need
  `.../zene-studio-program/thirdparty/stk-rawwaves/*.raw` (the directory does not exist),
  and `nonRealtimeLadspaEffectsAreInvalid` needs the SWH `decimator` LADSPA plugin
  (`/usr/lib/ladspa` has none). Not fixed here: outside this finding.
* `tests/reference/OpulenZ/OpulenZ.cpp:600` still contains the old
  `startsWith("SBI\0x1a")`. That is the frozen migration baseline (see item 3), not
  product code; changing it would change the port's baseline render, so I left it.
* The two family logs were ~690 MB each because the plugin hosts print one
  `FileRead::open: could not open ... stk-rawwaves/...` line per missing wave file (the
  same missing-directory problem, not a new leak). I gzipped them to ~3 MB each to keep
  the log folder small: `test-1.log.gz`, `test-4-family.log.gz` (`zcat` to read).
