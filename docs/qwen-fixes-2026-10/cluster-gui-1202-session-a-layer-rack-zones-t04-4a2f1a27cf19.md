ALREADY-FIXED

# Cluster gui-1202-session-a-layer-rack-zones-t04-4a2f1a27cf19: the layer-zone editor exposed raw command IDs

Verdict: **ALREADY-FIXED** on this branch. The defect the sweep saw at `050/m0-train-60`
was fixed at the cause by commit `5de89ffc1a`, which is an ancestor of this branch's base
(`050/m0-train-62`, `8e48d6bd35`) and therefore of HEAD. Its regression test is in the tree,
fails when the two product hunks are reversed, and passes with them.

No product change was needed, so this report is the only commit.

## Finding vs. current tree

The sweep opened the zone editor, entered a high key, and read `rack.layer_zone_remove`,
`rack.layer_zone_add` (from the registry description of `rack.layer_zone_set`) and
`Command ID: rack.layer_zone_set` (its footer). Both come from the **Edit...** row action of
the panel's Zones... list, and both are gone:

- `src/gui/CommandMetadata.cpp:172-180` - `descriptionWordings()` carries a
  `rack.layer_zone_set` entry in a musician's words: the key and velocity ranges, the place
  in the list, the layer rule, the save and the one-step undo. No `rack.layer_zone_*`
  route, no `zone-<n>`, no `ProjectJournal`. `commandDescriptionInWords()`
  (`src/gui/CommandMetadata.cpp:383-386`) uses the entry instead of the registry text, which
  is kept for `control.commands_list`, MCP and the snapshot.
- `src/gui/InstrumentCommandMenus.cpp:109-112` - the zones list's `Edit...` action sets
  `edit.showCommandId = false`, so its form prints no id footer.
- `src/gui/CommandForm.cpp:206-212` - the footer exists only when `CommandCall::showCommandId`
  is true; `RowAction::showCommandId` (`include/CommandListDialog.h`) is copied into the call
  at `src/gui/CommandListDialog.cpp:278`. The default is unchanged, so every other form is
  byte-for-byte what it was.

Ancestry evidence, run in the worktree:

```
$ FIXBASE=$(cat ~/.local/share/zene-bunny-fix/qwen/FIX-BASE)      # 050/m0-train-62
$ BASE=$(git merge-base HEAD $FIXBASE)                            # 8e48d6bd35c7c62202d5d0f880e43926500f4e15
$ git merge-base --is-ancestor 5de89ffc1a3d911de544c584b6f6bfdab151b0fb $BASE
EXIT=0
```

`5de89ffc1a` is the fix commit
("fix(gui-1201-session-a-layer-rack-zones-t04): a layer zone's and a send's help read in
words, without the raw command id"); it landed before this branch was cut, so the sweep
finding is a duplicate of the cluster already repaired on the train.

## Regression test

`tests/src/gui/InstrumentSetupUiTest.cpp:580` - `theZoneEditFormReadsInWordsWithoutTheIdFooter`
(added by the fix commit). It drives the real widgets: it builds a track and its zone through
`rack.layer_zone_add`, clicks `LayerRackPanel`'s `Zones...` button (`zonesDialog`,
`tests/src/gui/InstrumentSetupUiTest.cpp:223`), activates the first row (what Enter and a
double-click do), reads the form the `Edit...` action opens, and asserts:

- `aboutOf(form)` has no `rack.layer_zone`, no `zone-<n>`, no `ProjectJournal`, no backtick
  and no snake_case word, and still says the key ranges and the Undo;
- `footnoteOf(form)` is empty - no `Command ID: ...` footer;
- the registry command's own description still contains `rack.layer_zone_remove`, i.e. the
  script-facing text was not changed to pass the test.

The rest of the same flow is covered by the pre-existing tests in the same binary:
`layerZoneRangesAreEditedFromTheRow` (normal path: ranges written in place, one undo and one
redo) and `layerZoneEditRefusesARangeItCannotTake` (failure path: low > high refused, zone
and undo depth unchanged).

## RED / GREEN proof (the test catches the defect)

The two product files of the fix commit were extracted and reverse-applied to the clean tree:

```
git show 5de89ffc1a -- src/gui/CommandMetadata.cpp src/gui/InstrumentCommandMenus.cpp \
  > LOGS/already-fixed-hunks.patch                                   # EXIT=0
git apply --check -R LOGS/already-fixed-hunks.patch                  # EXIT=0
git apply -R LOGS/already-fixed-hunks.patch                         # EXIT=0
  (logs/red-1-apply-reverse.log)
cmake --build build --target InstrumentSetupUiTest -j4              # EXIT=0  (logs/build-2-red.log)
cd build/tests && ./InstrumentSetupUiTest theZoneEditFormReadsInWordsWithoutTheIdFooter
                                                                    # EXIT=1  (logs/test-3-red-single.log)
```

The RED run fails exactly at the finding's text
(`tests/src/gui/InstrumentSetupUiTest.cpp:601`):

```
FAIL!  : ... '!about.contains(QStringLiteral("rack.layer_zone"))' returned FALSE.
   (Change a key/velocity zone (zone-<n>) of an instrument track's layer rack in place: ...
    (moving a zone onto another layer is rack.layer_zone_remove then rack.layer_zone_add).
    Saved with the track. Reversible through the ProjectJournal.)
Totals: 2 passed, 1 failed, 0 skipped, 0 blacklisted
EXIT=1
```

Restored and rerun:

```
git apply LOGS/already-fixed-hunks.patch                            # EXIT=0 (logs/green-1-apply-forward.log)
cmake --build build --target InstrumentSetupUiTest -j4              # EXIT=0 (logs/build-3-green.log)
cd build/tests && ./InstrumentSetupUiTest theZoneEditFormReadsInWordsWithoutTheIdFooter
                                                                    # EXIT=0 (logs/test-4-green-single.log)
cd build/tests && ctest -R InstrumentSetupUiTest --output-on-failure
                                                                    # EXIT=0, 1/1 passed
                                                                             (logs/test-5-green-family.log)
```

The tree was clean (`git status --short` empty) after the forward apply. The earlier full run
of the same ctest family on the untouched tree is `logs/test-1.log` (EXIT=0, 1/1 passed).

## Visual evidence (supplementary)

The green run with `ZENE_UI_SHOT_DIR` set writes the form the driven `Edit...` action opens:
`logs/shots/gui-1201-layer-zone-edit-form.png`, sha256
`f9016632c39f949cdc48ff0412babaddf155d9a9c32088169f987736e415385e`. I opened it: the about
text is the musician wording, the fields (High key, High velocity, Low key, Low velocity)
show "Range: 0 to 127 / 0 to 200" help, and there is no `Command ID:` line. The about text
and the footer are built once in the constructor (`src/gui/CommandForm.cpp:103-112`), so
entering a high key does not change them.

## Gates

`python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
(`logs/feature-check-1.log`), unpiped EXIT=0:

```
PASS fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
     no-tautology / doc-figures / complexity / file-length
RESULT: PASS
```

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit
  codes).** Reverted: `git apply -R` EXIT=0, rebuild EXIT=0, test EXIT=1
  (`logs/test-3-red-single.log`, failure quoted above). Restored: `git apply` EXIT=0,
  rebuild EXIT=0, test EXIT=0, ctest family EXIT=0 (`logs/test-4-green-single.log`,
  `logs/test-5-green-family.log`).
- **The test is deterministic.** No wall-clock time, sleep, timer or thread: it builds its
  fixture through `rack.layer_zone_add`, clicks the widget's `Zones...` button
  (synchronously), activates row 0 (synchronous `activateRow`), and reads the opened form's
  labels in the same thread. The only injected value is `ZENE_UI_SHOT_DIR`, used solely to
  save a picture; it is unset in the ctest run and cannot affect any assertion.
- **The fix is at the cause and complete.** The cause was two-fold and both places are
  covered: the registry description that the form renders
  (`CommandMetadata.cpp:175-180` override) and the footer request of the Edit action
  (`InstrumentCommandMenus.cpp:112` with the gate at `CommandForm.cpp:206`). Every caller of
  `commandDescriptionInWords` keeps the fallback (the registry text) and every other
  `RowAction` keeps `showCommandId` true by default; `CommandListDialog.cpp:278` forwards the
  flag unchanged. The sibling fixed in the same commit (`mixer.send_to`) is present at
  `CommandMetadata.cpp:184-190`, and the remaining zone actions (`Remove`, `Add Zone...`) are
  unchanged, as the fix commit intended.
- **No collateral damage.** No product file changed on this branch: old projects and saved
  data load exactly as before, and no limit or check was added or altered. The registry text
  itself is unchanged (the test asserts it still contains `rack.layer_zone_remove`), so
  `control.commands_list`, MCP and the committed command snapshot read what they read before.
- **ALREADY-FIXED evidence (file:line).** `src/gui/CommandMetadata.cpp:175-180`,
  `src/gui/InstrumentCommandMenus.cpp:109-112`, `src/gui/CommandForm.cpp:206-212`,
  `src/gui/CommandListDialog.cpp:278`, with the fix commit `5de89ffc1a` proven an ancestor of
  the branch base (`git merge-base --is-ancestor`, EXIT=0).
- **Audio thread, undo, commands.** Nothing on the audio path was touched (the change is
  label text and a display flag), undo is untouched, and no control command was added or
  changed - the command snapshot canary is unmoved.

## Pre-submit check

`python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree>
gui-1202-session-a-layer-rack-zones-t04-4a2f1a27cf19` (`logs/submit-check-2.log`), unpiped
EXIT=0:

```
PASS  commits on the branch
PASS  working tree clean
PASS  report docs/qwen-fixes-2026-10/cluster-gui-1202-session-a-layer-rack-zones-t04-4a2f1a27cf19.md
PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
PASS  gates (feature_check.py)
RESULT: PASS - submit
```

The gate table after the report commit is `logs/feature-check-2.log` (1 changed file, RESULT:
PASS, EXIT=0).

## Other findings

- The list's `Add Zone...` entry (`src/gui/InstrumentCommandMenus.cpp:117`) still prints a
  `Command ID: rack.layer_zone_add` footer and renders `rack.layer_zone_add`'s registry text,
  which says `layer-<n>` and `ProjectJournal`. That form is not the one the finding observed
  (its footer id would have been `rack.layer_zone_add`, and its text does not contain
  `rack.layer_zone_remove`), so it is left alone here and recorded for a separate finding.
