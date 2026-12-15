ALREADY-FIXED
IMPLEMENTED — the whole Q050-343 change is already on this line (commit `d8f566b660`), so this port changed no product code.

# Cluster Q050-343-port - Document the sample generator menu route

## Verdict: ALREADY-FIXED

The accepted Q050-343 change is an ancestor of this branch's HEAD:

```
$ git merge-base --is-ancestor d8f566b660 HEAD
EXIT=0
$ git log -1 --format='%H %s' d8f566b660
d8f566b6605df96762f2b7f615d2ae90732b69c1 feat(L08): integrate the sample generator menu-route help onto train-16 (Q050-343)
```

(log `evidence-ancestry.log`.) Every file that commit touched still carries its text on this line, so
there was nothing to port. Evidence, line numbers read in this worktree this session:

- `src/core/ControlCommandsSample.cpp:212-215` - the registered `sample.generate` description says
  "In the interface a sample track's More menu - the track header's and the Inspector's - offers it
  as Insert Test Signal..., which opens this command's form with that track fixed and position 0,
  length 192 and kind tone as the starting values", and still says "Agents reach the same command on
  the control socket, through MCP and from a script" (`:215-216`). No "socket-only" wording.
- `docs/KNOWN-LIMITATIONS.md:2540-2543` - the limits page names the same route and defaults
  ("A sample track's **More** menu (the track header's and the Inspector's) offers `sample.generate`
  as **Insert Test Signal...** ... position `0`, length `192` and kind `tone` pre-filled").
- `data/manual/index.html:187-191` - the manual's Arranging section: "A sample track's **More** menu
  (on its header, or the Inspector's) has **Insert Test Signal...** ... a tone at position 0 and
  length 192 ticks ... one undo step removes the clip and its audio ... the same command is what a
  script or an agent calls."
- `include/ControlRegistryGroups.h:547-549`, `src/core/ControlRegistryRegistrations.cpp:219-221`,
  `src/core/ControlCommandsSampleEdit.cpp:31-35` - the three source comments name the menus.
- `tools/mcp-zene-control/zene_control/commands_snapshot.json:28875` - the committed snapshot carries
  the same description, so the agent surface agrees.
- The tests the accepted patch added are here too: `tests/src/core/ControlRegistryTest.cpp:156`
  (`sampleGenerateHelpNamesItsTrackMenuRoute`), `tests/src/gui/DevicePanelTest.cpp:870`
  (`theSampleGeneratorsMenuActionOpensItsFormAndMakesAClip`, which triggers the real menu action), and
  `SampleEditorDocsTest::everyWholeSourceDescriptionNamesItsRealGuiEntryPoint`
  (`tests/src/gui/SampleEditorDocsTest.cpp:255`) covering all five `sample.*` descriptions.

I searched the tree for the stale claim the finding is about (`socket-only`, `socket only`,
`no interface reaches`, `no menu entry`) and found it only in the tests that reject it and in the
older records; no product text still makes it.

## What the port adds

The accepted patch pinned the registry description, the snapshot and the GUI route, but no test read
the two documents a musician and an agent actually read. New slot
`SampleEditorDocsTest::theManualAndTheLimitsPageDocumentTheTestSignalRoute`
(`tests/src/gui/SampleEditorDocsTest.cpp:233`) reads `data/manual/index.html` and
`docs/KNOWN-LIMITATIONS.md` from the source tree and requires the route (`Insert Test Signal...`,
`sample.generate`, `length 192`, `one undo step`, `agent calls`) in the manual and the route and
defaults in the limits page, and rejects `socket-only, no interface`. It contains no skip: an
unreachable file fails with its path in the message. Helper `missingPhrases()`
(`tests/src/gui/SampleEditorDocsTest.cpp:115-123`) reports every missing phrase at once (complexity 2;
the slot is 6 branches).

The port record is `docs/050-features/Q050-343-port.md`. No command, schema, handler, menu, undo row
or GUI file changed; nothing new runs on the audio thread.

## Commands and EXIT codes

| Step | Command (work directory) | EXIT | Log |
|---|---|---:|---|
| Build the covering targets | `cmake --build build --target zene ControlRegistryTest DevicePanelTest ControlSampleOperatorTest -j4` (worktree) | 0 | `build-1.log` |
| Covering family before the test edit | `ctest -R '^(ControlRegistryTest\|ControlSampleOperatorTest\|DevicePanelTest\|ControlCommandsSnapshot)$' --output-on-failure` (`build/tests`) | 0 (4/4) | `test-1-family.log` |
| Build the docs test | `cmake --build build --target SampleEditorDocsTest -j4` (worktree) | 0 | `build-2.log` |
| First green attempt found an over-specified assertion (the limits page no longer says "no waveform view" after Q050-288's rewrite) | `./SampleEditorDocsTest theManualAndTheLimitsPageDocumentTheTestSignalRoute` (`build/tests`) | 1 | `test-2-green-baseline.log` |
| Rebuild after narrowing the assertion to the route | `cmake --build build --target SampleEditorDocsTest -j4` (worktree) | 0 | `build-3.log` |
| GREEN baseline | `./SampleEditorDocsTest theManualAndTheLimitsPageDocumentTheTestSignalRoute` (`build/tests`) | 0 | `test-3-green-baseline.log` |
| Capture the pre-port documents | `git diff -- data/manual/index.html docs/KNOWN-LIMITATIONS.md > <logs>/fix.patch` (worktree) | 0 | `fix.patch` |
| Restore the accepted documents | `git apply -R <logs>/fix.patch` (worktree) | 0 | - |
| Rebuild (no-op; only docs moved) | `cmake --build build --target SampleEditorDocsTest -j4` (worktree) | 0 | `build-4.log` |
| GREEN with the accepted documents (leg A) | `./SampleEditorDocsTest theManualAndTheLimitsPageDocumentTheTestSignalRoute` (`build/tests`) | 0 | `test-4-green-accepted.log` |
| Apply the pre-port documents | `git apply <logs>/fix.patch` (worktree) | 0 | - |
| RED with the pre-port documents (leg B) | `./SampleEditorDocsTest theManualAndTheLimitsPageDocumentTheTestSignalRoute` (`build/tests`) | 1 | `test-5-red-preported.log` |
| Restore the accepted documents | `git apply -R <logs>/fix.patch` (worktree) | 0 | - |
| GREEN again (leg C) | `./SampleEditorDocsTest theManualAndTheLimitsPageDocumentTheTestSignalRoute` (`build/tests`) | 0 | `test-6-green-restored.log` |
| Whole docs test | `./SampleEditorDocsTest` (`build/tests`) | 0 (7 passed, 0 failed, 0 skipped) | `test-7-alldocs.log` |
| Its ctest family | `ctest -R '^SampleEditorDocsTest$' --output-on-failure` (`build/tests`) | 0 (1/1) | `test-8-ctest-family.log` |
| All covering tests together | `ctest -R '^(ControlRegistryTest\|ControlSampleOperatorTest\|DevicePanelTest\|ControlCommandsSnapshot\|SampleEditorDocsTest)$' --output-on-failure` (`build/tests`) | 0 (5/5) | `test-9-family-final.log` |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (8/8 PASS) | `gate-1.log` |
| Gates on the committed tree | the same command | 0 (8/8 PASS) | `gate-2.log` |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> Q050-343-port` | 0 (`RESULT: PASS - submit`) | `submit-1.log` |

`fix.patch` here records the **pre-port** state of the two documents, because the port has no product
code to change: this unit's "fix" is the documentation the accepted commit already carries. The
mandated reverse/apply pair therefore proves the same thing in the direction the tree allows - with
the patch reversed (accepted documents) the new slot passes (leg A, exit 0); with it applied
(pre-port documents) the slot fails (leg B, exit 1, `FAIL! : ...
'missingManual.isEmpty()' returned FALSE. (the manual does not document the route: Insert Test
Signal..., sample.generate, length 192)` at `SampleEditorDocsTest.cpp(241)`); reversed again it
passes (leg C, exit 0). The two legs read the same, unchanged binary - only the documents differ -
which is also why no rebuild is needed between them; `build-3.log` and `build-4.log` are the two
builds of the test source after its final edit.

## Gates

Before the commit (base `8e48d6bd3`, 1 changed file):

```
feature-check kads-Q050-343-port (base 8e48d6bd3, 1 changed files; logs in .../build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

(`gate-1.log`.) On the committed tree the same command reports `3 changed files` and the identical
table, `RESULT: PASS`, `EXIT=0` (`gate-2.log`); both exits are unpiped.

## Self-check

Proof manifest: `/home/kruzzzzy/.config/kads/zene/state/runs/Q050-343-port.r1/logs/proof.json`.

### WARN items from submit_check

All four WARNs are "nothing to change here" rows of the feature heuristic; no FAIL was left
(`submit-1.log`, `RESULT: PASS - submit`, EXIT=0):

- **"a GUI path for the user-facing action - no GUI file changed."** True and intended: this unit
  adds no GUI. The entry point the finding is about already exists in
  `src/gui/shell/ShellCommandMenus.cpp` and is unchanged; the port pins its documentation.
- **"agent command for the user-facing action - no command file changed."** True: `sample.generate`
  and the four bakers already exist with their schemas, and the committed snapshot
  (`tools/mcp-zene-control/zene_control/commands_snapshot.json:28875`) carries the corrected
  description. Adding or renaming a command would move the ControlCommandsSnapshot canary, which a
  docs port must not do.
- **"user manual updated (data/manual/index.html)."** The manual was updated by the accepted commit
  `d8f566b660` (its `:187-191`); this port's test now reads it. Re-editing it would be an
  unrequested product change.
- **"the GUI test clicks, triggers or types into the real widget."** Raised because the file I changed
  lives under `tests/src/gui/`; my added lines read two documents and click nothing, by design. The
  clicking GUI test for this route is the pre-existing
  `DevicePanelTest::theSampleGeneratorsMenuActionOpensItsFormAndMakesAClip`, which passes (exit 0).

### ASK items

**? Each new test FAILS with my product change reverted (reverse the non-test hunks, rebuild, run:
exit code?), then PASSES restored.** This unit has no product code to revert: the whole accepted
change is already committed (`d8f566b660`, ancestry exit 0). The dependency was proved on the product
*documentation*, which is what this unit is about: with the pre-port documents applied (`fix.patch`,
`git apply` exit 0) the slot fails, `EXIT=1`, `test-5-red-preported.log`; with them reversed to the
committed text (`git apply -R` exit 0) it passes, `EXIT=0`, `test-4-green-accepted.log` and
`test-6-green-restored.log`. The binary is identical in both legs; only the two documents differ. The
builds of the test source after its final edit are `build-3.log` and `build-4.log`, both exit 0.

**? Every acceptance criterion is proven by a test I ran myself (name the test and its exit code per
criterion).**

| Criterion | Test I ran | Exit |
|---|---|---:|
| Route in the registered help | `ctest -R '^ControlRegistryTest$'` | 0 |
| Route in the agent snapshot | `ctest -R '^ControlCommandsSnapshot$'` | 0 |
| Route reachable by a click, one undo | `ctest -R '^DevicePanelTest$'` | 0 |
| Route, defaults and stale-claim guard in both documents | `./SampleEditorDocsTest theManualAndTheLimitsPageDocumentTheTestSignalRoute` | 0 |
| All of them together | `ctest -R '^(ControlRegistryTest\|ControlSampleOperatorTest\|DevicePanelTest\|ControlCommandsSnapshot\|SampleEditorDocsTest)$'` | 0 |

(`test-1-family.log`, `test-9-family-final.log`.)

**? Each edit is ONE undo step, and every new or changed command has an honest reversibility class.**
No command, schema, handler or reversibility row changed; `sample.generate`'s `true_inverse` row and
`control.undo` are untouched. The existing
`ControlSampleOperatorTest::generateMakesAClipPerKindAndOneUndoRemovesIt` still passes (exit 0,
`test-9-family-final.log`).

**? Nothing I added runs on the audio thread and allocates, frees, locks, waits, does I/O or emits a
signal.** Nothing under `src/` or `include/` changed (`git diff --name-only 8e48d6bd3..HEAD` lists the
test and two report files). The added helper and slot run on the QtTest thread and read two files with
`QFile`; the audio path, engine, mixer and note-play code are untouched.

**? Old projects still load and render exactly as before; new data round-trips through save and
load.** No serialisation, project, command or engine file changed, so saved projects, the snapshot and
the undo journal are byte-identical; the only behavioural addition is a test assertion.

**? Completeness: each acceptance criterion through the REAL user path and the agent path, and which
edge case I tried.** User path:
`DevicePanelTest::theSampleGeneratorsMenuActionOpensItsFormAndMakesAClip` triggers the real
**More > Insert Test Signal...** action, requires `controlCommand == "sample.generate"`, the form's
fixed track and defaults `0`/`192`/`tone`, and one `control.undo` back to the same clip count (exit 0).
Agent path: `ControlCommandsSnapshot` reads the committed snapshot's `sample.generate` entry (exit 0).
Documents: the new slot (exit 0). Edges tried: an instrument track offers no such entry
(`DevicePanelTest.cpp:605`, exit 0); an unreachable document fails the new slot with its path instead
of passing silently; the stale `socket-only, no interface` wording is rejected.

**? The GUI test drives the visible control (click/trigger/type) and checks that the SAME registered
command ran (undo depth +1); a GUI that writes the model directly, or a test that calls the handler, is
sent back.** No GUI code changed in this unit. The test that drives the visible control for this route
is the pre-existing `DevicePanelTest` slot named above: it finds the real menu action, triggers it,
compares `controlCommand` with the registry id, accepts the form and checks one `control.undo` restores
the count - it passes (exit 0). My new slot is a documentation test and deliberately does not click.

**? Qt 5.15 / MSVC / macOS < 10.15 portability.** The additions are `QStringList`,
`std::initializer_list`, `QLatin1String`, `QStringLiteral`, `QFile` and `QVERIFY2`, all Qt 5.15-era API;
no Qt-6-only call, no `windows.h` macro name, no `std::filesystem`.

## Other findings

- `docs/KNOWN-LIMITATIONS.md`'s `sample.*` section no longer states the accepted patch's "no waveform
  view that shows the result in place" bound: Q050-288's rewrite of that section (`:2508-2550`) kept
  the route, the defaults, the whole-source bakers and the "no limiter / linear fades / no noise
  reduction" bounds but dropped that sentence. I did not restore it: it is another accepted unit's
  documentation decision, the sweep finding about the generated clip's waveform is a separate cluster
  (`gui-1129`, recorded as by-design), and re-adding it here would change behaviour outside this
  bug. My first attempt asserted the phrase and failed (`test-2-green-baseline.log`, exit 1); the
  assertion was narrowed to the route text this unit is about.
