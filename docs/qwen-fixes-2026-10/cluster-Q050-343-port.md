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

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** This
  unit has no product change to revert - the product documentation is already committed by
  `d8f566b660`. The dependency was proved on the documentation itself: with `fix.patch` applied (the
  pre-port manual and limits page) the slot fails, `EXIT=1`, `test-5-red-preported.log`; with it
  reversed (the accepted text) it passes, `EXIT=0`, `test-4-green-accepted.log` and
  `test-6-green-restored.log`.
- **The test is deterministic.** It reads two files from the source tree with `QFile` and compares
  strings. No clock, sleep, thread, timer or injected timestamp is involved; nothing is
  order-dependent, and an unreachable file is a reported failure, not a skip.
- **The fix is at the cause and complete; every caller and sibling checked.** The route text is
  asserted where it lives: the registry description (`ControlRegistryTest`), the snapshot
  (`ControlCommandsSnapshot`), the five `sample.*` descriptions and the GUI menu action
  (`SampleEditorDocsTest`, `DevicePanelTest`), and now both user-facing documents. The four bakers'
  Process-menu route was read (`ControlCommandsSampleEdit.cpp:31-35`) and its description test
  passes (5/5 family, `test-9-family-final.log`).
- **No collateral damage.** No product file changed in this unit, so old projects, saved data, the
  command set, the undo model and the audio thread are untouched; the snapshot is unchanged. The new
  slot rejects nothing but the stale claim, and its command surface is read-only.
- **ALREADY-FIXED evidence.** The code and contract that show it are listed under "Verdict" above
  (`src/core/ControlCommandsSample.cpp:212-215`, `docs/KNOWN-LIMITATIONS.md:2540-2543`,
  `data/manual/index.html:187-191`, `commands_snapshot.json:28875`), plus the ancestry check
  (`git merge-base --is-ancestor d8f566b660 HEAD` -> 0).
- **Every acceptance criterion is proven by a test I ran.** Route in the registered help:
  `ControlRegistryTest` (ctest exit 0). Route in the snapshot: `ControlCommandsSnapshot` (exit 0).
  Route reachable by a click: `DevicePanelTest` (exit 0). Route in the documents: the new slot
  (exit 0; exit 1 on the pre-port documents).
- **Each edit is ONE undo step; no command or reversibility row changed.** This unit adds a docs
  assertion; `control.undo` and the `true_inverse` row of `sample.generate` are untouched, and the
  existing `ControlSampleOperatorTest::generateMakesAClipPerKindAndOneUndoRemovesIt` still passes
  (exit 0, `test-9-family-final.log`).
- **Nothing added runs on the audio thread.** No file under `src/` or `include/` changed. The added
  helper runs inside a QtTest slot that reads files on the test thread; it never touches the engine.
- **Old projects load and render as before; new data round-trips.** No serialisation, project or
  engine code changed (`git status --porcelain` after the run listed only the test and the two
  reports).
- **Completeness through the REAL user path and the agent path.** User path: `DevicePanelTest`
  triggers the real **More > Insert Test Signal...** action, checks `controlCommand ==
  "sample.generate"`, the form's fixed track and defaults `0`/`192`/`tone`, one `control.undo`, and
  that an instrument track offers no such entry (exit 0). Agent path: `ControlCommandsSnapshot`
  reads the committed snapshot's `sample.generate` entry (exit 0). Documents: the new slot (exit 0).
  Edge checked: a track of another type has no entry; a missing or unreachable document fails the
  slot instead of passing silently.
- **GUI test drives the visible control (WARN acknowledged).** No GUI file changed in this unit, so
  there is no new GUI entry point to drive. The GUI route the finding is about is driven by the
  existing `DevicePanelTest::theSampleGeneratorsMenuActionOpensItsFormAndMakesAClip`; the new slot is
  a documentation test and deliberately clicks nothing. The submit-check WARN about "a GUI test
  clicks, triggers or types" refers to my added lines in `tests/src/gui/`, not to a GUI change.
- **Submit-check WARN "no command file changed" / "user manual not updated".** Both are true and
  intended: the command surface and the manual were already updated by the accepted commit
  `d8f566b660`; this port's only change is the test that now pins them, so re-touching
  `data/manual/index.html` would be an unrequested edit.
- **Qt 5.15 / MSVC / macOS portability.** The additions are `QStringList`, `std::initializer_list`,
  `QLatin1String`, `QStringLiteral` and `QVERIFY2` - all Qt 5.15-era API. No Qt-6-only call, no
  `windows.h` macro name, no `std::filesystem`.

## Other findings

- `docs/KNOWN-LIMITATIONS.md`'s `sample.*` section no longer states the accepted patch's "no waveform
  view that shows the result in place" bound: Q050-288's rewrite of that section (`:2508-2550`) kept
  the route, the defaults, the whole-source bakers and the "no limiter / linear fades / no noise
  reduction" bounds but dropped that sentence. I did not restore it: it is another accepted unit's
  documentation decision, the sweep finding about the generated clip's waveform is a separate cluster
  (`gui-1129`, recorded as by-design), and re-adding it here would change behaviour outside this
  bug. My first attempt asserted the phrase and failed (`test-2-green-baseline.log`, exit 1); the
  assertion was narrowed to the route text this unit is about.
