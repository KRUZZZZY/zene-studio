FALSE-POSITIVE

# Cluster new-p21-36 - mixer snapshot recall undo restores no parts

The finding says the undo lambda at `src/core/ControlCommandsMixerSnapshots.cpp:162` applies the captured
pre-recall state with `MixerSnapshots::Parts{}` "(all false), so recall is not reverted". `Parts{}` is not all
false: every member of `MixerSnapshots::Parts` is declared with a default member initializer of `true`, so an
empty-list aggregate initialisation yields the all-parts value. That is one of the two fixes the finding itself
accepts ("undo with the same parts used for recall (or all parts)"), and it is what the line already does. The
undo therefore rewrites every part of the state captured immediately before the recall, and the existing
`ProjectStateTest::aSnapshotRecallsTheMix` asserts the user-visible result and passes on this tree.

No product file is changed by this report. The line has been `Parts{}` since the file was created.

## File evidence

- `include/MixerSnapshots.h:79-86`: `struct Parts` declares `volume`, `pan`, `mute`, `solo`, `sends` each as
  `bool <name> = true;`. `Parts{}` takes all five default member initializers, i.e. every part is TRUE.
  `git log -L '/struct Parts/,/};/:include/MixerSnapshots.h` shows these defaults arrived with the struct
  (`c21169dc1f`) and never changed.
- `src/core/ControlCommandsMixerSnapshots.cpp:162-163`: the undo step is
  `addUndoStep([before]() { MixerSnapshots::apply(before, MixerSnapshots::Parts{}); }, [target, parts]() { MixerSnapshots::apply(target, parts); })`.
  The undo side writes the whole pre-recall capture (`before` = `MixerSnapshots::capture()` at `:160`), not
  "no parts". `git log -L 155,170:src/core/ControlCommandsMixerSnapshots.cpp` shows the line was introduced as
  `Parts{}` in `c21169dc1f` and has never been changed, so the all-false value the finding describes has never
  existed on this branch - this is a false positive, not an already-fixed defect.
- `src/core/MixerSnapshots.cpp:75-81` (`applyChannel`): each part is written under its own flag
  (`if (parts.volume)`, `if (parts.pan)`, `if (parts.mute)`, `if (parts.solo)`); `:240` adds
  `if (parts.sends) { ... applySends ... }`. With the all-true value the undo writes all five parts.
- `src/core/MixerSnapshots.cpp:219-226` (`capture`) reads exactly the fields `apply` writes (volume, pan, mute,
  solo, and each send's receiver id, amount, pan, enabled and `preFader` at `:66-71`), so the undo capture is
  symmetric with what the recall wrote.
- Undo path: `include/ControlReversibility.h:478-479` and `src/core/ControlReversibility.cpp:147-152` record one
  action step; `src/core/ProjectJournal.cpp:314-329` (`addJournalAction`) stores an ACTION-ONLY checkpoint;
  `src/core/ProjectJournal.cpp:156-170` (`undo()`) restores the step's objects and then runs the recorded undo
  lambda. The recall's undo is exactly this lambda (plus the same step's model checkpoints, below).

## Compile-time proof that `Parts{}` is all-true

`logs/parts-real-header.cpp` includes the real `include/MixerSnapshots.h` and asserts each part:

```cpp
static_assert(MixerSnapshots::Parts{}.volume);   // and .pan, .mute, .solo, .sends
```

Compiled with the project's own flags (extracted from `build/compile_commands.json` for
`src/core/MixerSnapshots.cpp`, saved as `logs/parts-flags.txt`), `-fsyntax-only`:

| Check | Command | Exit | Result |
|---|---|---:|---|
| Real-header assertion | `eval "$(cat logs/parts-flags.txt) -fsyntax-only logs/parts-real-header.cpp" > logs/static-assert-parts.log 2>&1; echo EXIT=$?` | 0 | all five static_asserts hold |
| Negative control | same with `logs/parts-negative-control.cpp` (`static_assert(!Parts{}.volume)`) > `logs/static-assert-parts-negative.log` | 1 | `error: static assertion failed: negative control: must not compile` - the assertion is not vacuous |

## Existing regression coverage (run this session)

`tests/src/core/ProjectStateTest.cpp:99-133` `aSnapshotRecallsTheMix`:

- `:122-124` recalls `Verse` with no `parts` argument: mute becomes false, the send level becomes 0.25.
- `:125-127` `control.undo`, then asserts `channel(1)->m_muteModel.value()` is TRUE again and
  `sendLevel()->value()` is back to 1.0.
- `:129-132` the failure paths: unknown snapshot name -> NotFound; unknown part name -> InvalidArgs.

## Commands run (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-36.r1/logs/`)

| Step | Command | Exit | Result |
|---|---|---:|---|
| Build | `cmake --build build --target zene ProjectStateTest -j4 > logs/build-1.log 2>&1; echo EXIT=$?` | 0 | `zene` and `ProjectStateTest` built |
| Affected test | `cd build/tests && ctest -R '^ProjectStateTest$' --output-on-failure > logs/test-1.log 2>&1; echo EXIT=$?` | 0 | `100% tests passed out of 1` |
| Focused slot | `cd build/tests && ./ProjectStateTest aSnapshotRecallsTheMix > logs/test-2-slot.log 2>&1; echo EXIT=$?` | 0 | `PASS : ProjectStateTest::aSnapshotRecallsTheMix()`, `3 passed, 0 failed` |
| Compile proof | see the table above (`logs/static-assert-parts.log`) | 0 | `Parts{}` all-true on the real header |
| Negative control | `logs/static-assert-parts-negative.log` | 1 | static assertion fails as it must |
| Gate runner | `python3 .../feature_check.py <worktree> > logs/gate-1.log 2>&1` | 1 | could not complete: its own baseline step runs `git -C .../gate-baselines/tree checkout -q --detach 23cd3568...`, refused by the lane guard (exit 97) - see "Gate status" |
| Gate: fork-sources | `bash tests/fork-sources-gate.sh > logs/gate-fork-sources.log 2>&1` | 0 | PASS |
| Gate: all-sources-reproduce | `bash tests/all-sources-reproduce.sh > logs/gate-all-sources.log 2>&1` | 0 | PASS |
| Gate: no-upstream-regression | `bash tests/no-upstream-regression-gate.sh > logs/gate-no-upstream-regression.log 2>&1` | 0 | PASS |
| Gate: check-namespace | `tests/scripted/check-namespace > logs/gate-check-namespace.log 2>&1` | 0 | PASS |
| Gate: no-tautology | `bash tests/no-tautology-gate.sh > logs/gate-no-tautology.log 2>&1` | 0 | PASS |
| Gate: doc-figures | `python3 tests/doc-figures-gate.py > logs/gate-doc-figures.log 2>&1` | 0 | PASS |
| Gate: file-length | `bash tests/file-length-gate.sh --check > logs/gate-file-length.log 2>&1` | 0 | PASS (no new over-length file) |
| Gate: complexity | `bash tests/complexity-gate.sh --check > logs/gate-complexity.log 2>&1` | 2 | `complexity-gate: lizard is not installed — run: pip install lizard`; the gate cannot run in this lane |

### One extra experiment, reported for what it does and does not show

To test the finding literally, the defect was injected locally and then reverted (nothing like it is committed):

| Step | Command | Exit | Result |
|---|---|---:|---|
| Inject | `:162` set to `MixerSnapshots::apply(before, MixerSnapshots::Parts{false, false, false, false, false})` | - | working-tree edit only |
| Build | `cmake --build build --target zene ProjectStateTest -j4 > logs/build-2-mutation.log 2>&1; echo EXIT=$?` | 0 | log shows `ControlCommandsMixerSnapshots.cpp.o` compiled, `../zene` and `ProjectStateTest` relinked |
| Run | `cd build/tests && ./ProjectStateTest aSnapshotRecallsTheMix > logs/test-3-mutation-red.log 2>&1; echo EXIT=$?` | 0 | STILL PASSES |
| Revert | `git checkout -- src/core/ControlCommandsMixerSnapshots.cpp` (`git status --porcelain` empty) | 0 | tree clean |
| Rebuild | `cmake --build build --target zene ProjectStateTest -j4 > logs/build-3-reverted.log 2>&1; echo EXIT=$?` | 0 | rebuilt from the real source |
| Run again | `cd build/tests && ctest -R '^ProjectStateTest$' --output-on-failure > logs/test-4-reverted-green.log 2>&1; echo EXIT=$?` | 0 | `100% tests passed out of 1` |

Why the injected defect does not fail that test, and why this still supports the verdict: `ControlRegistry`
merges everything a command pushes into ONE undo step (`src/core/ControlRegistry.cpp:300-312`: "the depth is
marked before the handler runs and everything it pushed is merged after ... AutomatableModel::setValue() pushes
a checkpoint of its own on every non-automated write"). `AutomatableModel::setValue` journals a checkpoint
(`src/core/AutomatableModel.cpp:495-507`: `if (journal) { addJournalCheckPoint(); }`), so the recall's volume,
pan, mute, solo and send amount/pan/enabled writes are restored by the same step's object checkpoints before the
undo lambda runs. The user-visible claim "recall is not reverted" is therefore false even under the finding's
literal patch. This experiment does NOT discriminate the lambda - hence the direct compile-time proof above is
the primary evidence, and this is stated rather than dressed up as a red/green pair. There is no product fix, so
no 4b reverse/forward applies.

## Test matrix

| Path | What is exercised | Result |
|---|---|---|
| normal | full recall then `control.undo` restores mute and the send level (`ProjectStateTest.cpp:122-127`) | PASS (`logs/test-2-slot.log`, EXIT 0) |
| failure | unknown snapshot -> NotFound, unknown part -> InvalidArgs (`:129-132`) | PASS (same run) |
| exhaustion | the 64-snapshot store cap (`src/core/MixerSnapshots.cpp:206`, `include/MixerSnapshots.h:76`) is not on the undo path and is unchanged | not touched |
| reconfiguration | partial recall (`parts:["volume"]`, `:114-120`) then undo: the undo applies the all-parts capture, whose untouched parts hold the very values still live, so nothing else changes | reasoned from `capture`/`apply` symmetry (`MixerSnapshots.cpp:66-81`, `:219-240`); the unmodified-tree run (`logs/test-2-slot.log`) exercises the all-parts undo write |
| audio thread | undo runs on the control thread; `applySends` takes `Engine::audioEngine()->requestChangesGuard()` (`src/core/MixerSnapshots.cpp:96`); nothing added here allocates, locks, waits or logs | no code added |
| platform | C++20 empty-list aggregate initialisation with default member initializers, standard on GCC/Clang/MSVC; no platform-specific code | compile proof above ran with the project's GCC flags |

## Callers and siblings checked

- `MixerSnapshots::apply` has two call sites: `src/core/ControlCommandsMixerSnapshots.cpp:161-163` (recall and
  its undo/redo) and `tests/src/core/MixerConcurrencyTest.cpp:770` (a test seam). Both pass a `Parts`.
- The GUI entry points for recall - `src/gui/CommandLists.cpp:317-319` and
  `src/gui/LibraryCommandMenus.cpp:195-196` - dispatch the registered `mixer.snapshot_recall` command, so they
  reach the same handler and the same undo lambda; there is no second undo path.
- The store/remove siblings (`src/core/ControlCommandsMixerSnapshots.cpp:102-109`, `recordList`) restore the
  whole snapshot list on both sides of their step; consistent with the recall pair.
- `src/core/ControlReversibilityTableW3Library.cpp:44` classifies `mixer.snapshot_recall` as `TrueInverse`; the
  pair at `:162-163` is that inverse. No registration list is touched (no product file changed).

## Self-check

1. **The regression test FAILS with your product change reverted and PASSES with it.** Not applicable: the
   verdict is FALSE-POSITIVE and no product file is changed, so there is no product change to revert. The
   finding's own literal patch was instead injected into the lambda and reverted (`logs/build-2-mutation.log`,
   `logs/test-3-mutation-red.log` EXIT 0; `logs/build-3-reverted.log`, `logs/test-4-reverted-green.log` EXIT 0);
   as explained above it does not fail the test because the same undo step carries the recall's model
   checkpoints. The claim itself is refuted directly and deterministically by the compile-time assertion on the
   real header (`logs/static-assert-parts.log` EXIT 0, negative control EXIT 1).
2. **The test is deterministic.** Yes. The decisive evidence is a `static_assert`, evaluated by the compiler at
   build time; the behavioural evidence is `ProjectStateTest`, which drives commands and reads models with no
   sleeps, threads or wall-clock timing.
3. **The fix is at the cause and complete.** No fix exists to be made (`include/MixerSnapshots.h:79-86`,
   `src/core/ControlCommandsMixerSnapshots.cpp:162`). Every caller and sibling was still walked: the only two
   `MixerSnapshots::apply` call sites, the GUI recall entry points, and the store/remove pair - see "Callers and
   siblings checked".
4. **No collateral damage.** No product file, project format or saved data changed; nothing is added that could
   reject another caller.
5. **FALSE-POSITIVE evidence.** `include/MixerSnapshots.h:79-86` (all-true defaults, proven by
   `logs/static-assert-parts.log`), `src/core/ControlCommandsMixerSnapshots.cpp:162-163` (undo applies the
   captured `before` with that all-true value), `src/core/MixerSnapshots.cpp:75-81` and `:240` (the flags are
   honoured), and the intended contract at `include/MixerSnapshots.h:66-72` (sentence at `:69-70`: "Recall writes the parts it is asked for")
   with the all-parts default documented at `src/core/ControlCommandsMixerSnapshots.cpp:57` ("every part when left out").

### Gate status (two environment limits, both logged)

`feature_check.py` exits 1 without printing its table (`logs/gate-1.log`): before any gate runs it needs the
ratchet baseline for base `23cd3568d9a36b46186ada831ed4f536e29749f2`, and building that baseline runs
`git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568...`,
which the lane guard refuses (`bunny-guard: ... is not allowed in a Bunny lane`, git exit 97). Creating that
cached baseline myself would be re-anchoring a gate, so I did not. The eight gate scripts it wraps were run
directly instead: six PASS at exit 0, `file-length` PASS at exit 0, `complexity` exits 2 because `lizard` is not
installed in this lane (`logs/gate-complexity.log`). The branch changes one markdown file under `docs/`, which
neither ratchet can list, so neither ratchet can have a new item in a changed file.

The completion check agrees on everything else and leaves exactly that one row red:

| Check | Command | Exit | Result |
|---|---|---:|---|
| Completion check | `python3 .../submit_check.py <worktree> new-p21-36 > logs/submit-3.log 2>&1` (same result in `logs/submit-1.log`) | 1 | PASS on commits, clean tree, report and claim-only closure; the single `FAIL` is `gates (feature_check.py)`, i.e. the two environment limits above, not a failing gate script. The five ASK items are answered in this section. |

That FAIL is the environment, not this change: the six gate scripts that can run all exit 0, and `file-length`
exits 0; only the two prerequisites (the guard-blocked baseline checkout and the missing `lizard`) keep the
wrapper from printing its table.

## Other findings

- Coverage gap, not a defect: the undo lambda is the only thing that restores a send's fader tap, because
  `preFader` is a plain field with no model (`src/core/MixerSnapshots.cpp:92-95`, written at `:105`), while the other
  parts are journalled models restored by the same step's checkpoints. `ProjectStateTest` asserts that a RECALL
  restores the tap (`tests/src/core/ProjectStateTest.cpp:427-439`) but no test asserts that an UNDO of a recall
  restores it. It does by code - `applySends` writes the captured tap (`src/core/MixerSnapshots.cpp:105`) and
  the step's actions run after its object restore (`src/core/ProjectJournal.cpp:156-168`) - so no fix is needed
  here; a future test could pin the behaviour.
- `docs/qwen-fixes-2026-10/cluster-new-p21-35.md` is a near-identical finding against the same line and reaches
  the same FALSE-POSITIVE verdict. This report is independent: its evidence, commands and logs are its own.
