FALSE-POSITIVE

# cluster new-p23-107: GigPlayer `showPatchDialog()` and the file-state reader reference

new-p23-107: FALSE-POSITIVE

## 1. The finding

> GigPlayer showPatchDialog holds a file-reader reference across pd.exec(), but the published
> state can be retired and deleted before the dialog closes if readers drop to zero elsewhere
> ... the reader count is incremented then decremented only after exec(); if the audio thread
> decrements the last reference in between, reapRetiredStates can delete the state while the
> dialog still uses instance

The premise is correct and the conclusion does not follow from it. The dialog does take a
reader reference before `pd.exec()` and gives it back only after `exec()` returns - and that
reference is part of the same counter `reapRetiredStates()` reads, so the count cannot reach
zero while the dialog is open. `m_fileReaders` is not a per-thread or per-state count: it is one
atomic shared by every reader (`plugins/GigPlayer/GigPlayer.h:469`), and the dialog's own
`fetch_add` is inside it. The audio thread can only return references it took, so its decrement
cannot bring the total to zero while the GUI's reference is outstanding.

## 2. Evidence in the code the finding names

| # | What the code does | Where |
|---|---|---|
| 1 | the dialog takes the reference **before** it reads the state pointer, and releases it **after** `exec()` returns | `GigPlayer.cpp:1971` `fetch_add`, `:1972` `m_fileState.load`, `:1976` `pd.exec()`, `:1978` `fetch_sub` |
| 2 | the counter is one atomic for all readers, not one per reader | `GigPlayer.h:469` `std::atomic<int> m_fileReaders { 0 };` |
| 3 | deletion is gated on that counter being zero, and publishing retires then reaps in that order | `GigPlayer.cpp:340-348` (`exchange`, push to `m_retiredStates`, `reapRetiredStates()`), `:355-360` (`if( m_fileReaders.load(...) != 0 ) return;`), `:362-366` (the only `delete` of a retired state) |
| 4 | what a delete would free: the state owns the GIG file, so its destructor deletes the instance the dialog points at | `GigPlayer.h:386-398`, `:394-397` `~GigFileState() { delete instance; }` |
| 5 | the other three readers use the same balanced protocol, so no path leaks a decrement that could zero the count | `getCurrentPatchName()` `:432`/`:437`/`:460`/`:467`; `playImpl()` `:921`/`:926`/`:940`/`:1161`; `getInstrument()` `:1759`/`:1767` |
| 6 | `playImpl()` has exactly two early returns and both decrement first, so the audio thread cannot over-release | `:921` add, `:926` sub + `:927` return, `:940` sub + `:941` return, `:1161` final sub |
| 7 | the only file-state pointer the audio thread stores without a reference (`note.fileState`, `:511`) is only compared for identity, never dereferenced, so it needs no lifetime guarantee | `:967` `if( slot.fileState != state )`, `:1081` `if( !slot.active \|\| slot.fileState != state )` |

Ordering, for the record: every reader increments with `seq_cst` **before** loading the pointer,
and `publishFileState()` exchanges the pointer with `seq_cst` **before** reaping. A reader that
obtained the old pointer therefore incremented before the exchange, and the reaper's
`seq_cst` load of the counter comes after that exchange in the single `seq_cst` total order, so
it observes the increment and returns early. TSan does not run on this box (AGENTS.md facts), so
that is an argument from the `seq_cst` total order, not a sanitizer run - and it is the standard
argument the protocol was built on in cluster new-p9-149-port.

The one deliberate consequence of the design is mild and safe: a state that is retired while the
dialog holds its reference stays in `m_retiredStates` until the next publish, or is freed by
`~GigInstrument()`. That is a delayed free, not a use-after-free.

## 3. The dialog path this protects

`PatchesDialog::setup()` walks the GIG file through `m_pSynth->gig` (`PatchesDialog.cpp:157`,
`:180`) and later slots re-read it behind a null check (`:236`, `:339`). So the pointer handed in
by `showPatchDialog()` is in use for exactly the interval the reader reference covers.

## 4. History: the hazard class is already closed on this branch

At the branch base (`07d6d02bd`, train 12) the dialog had no lifetime protection at all:
`showPatchDialog()` passed `k->m_instance` and called `exec()` with no reference
(`git show 07d6d02bd:plugins/GigPlayer/GigPlayer.cpp`), while `freeInstance()` did
`delete m_instance; m_instance = nullptr;` under `m_synthMutex`. A reentrant file open from the
dialog's nested event loop would have freed the instance under the dialog. Commit
`ffe21f4714 port(gigplayer): the audio callback neither locks nor waits for a GIG file load
(cluster new-p9-149-port)` replaced that with the published-state plus reader-reference
protocol, and that commit already puts the dialog's use inside a reference. So the risk the
finding points at is closed; the particular mechanism it describes (the audio thread dropping
the last reference under the dialog) cannot occur in the code it names.

The sibling dialog is not affected either: `Sf2InstrumentView::showPatchDialog()` builds a
private synth for the dialog (`plugins/Sf2Player/Sf2Player.cpp:1832-1842`), never the synth the
render thread is playing.

## 5. Why no regression test was added

A regression test only earns its place if it fails without the change it guards. A use-after-free
across a modal dialog is not observable deterministically here: the old state's memory is
normally still readable after `delete` (nothing reallocates in the test), and neither TSan nor a
tripping ASan build exists on this box, so a test that "drives the dialog while the state is
retired" passes with and without the guard - it would prove nothing. Poisoning the freed block to
force a failure would make the test depend on allocator behaviour, which the brief forbids
(no races, no timing, no flakiness). Nothing was skipped or weakened; the existing
`gigPatchDialogPreviewsSelectedProgram` slot, which clicks the real Patches button, was rebuilt
and run instead and is green (section 6, row 2). Nothing in the tree changed, so there is no
red/green pair to show.

## 6. Commands and exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-107.r1/logs`.

| # | command | log | exit |
|---|---|---|---|
| 1 | `cmake --build build --target PluginPortsMigrationTest -j4` (queued behind the shared build guard) | `build-1.log` | **0** |
| 2 | `cd build/tests && QT_QPA_PLATFORM=offscreen ./PluginPortsMigrationTest gigPatchDialogPreviewsSelectedProgram` | `test-1-dialog.log` (`3 passed, 0 failed, 0 skipped`) | **0** |
| 3 | `FEATURE_CHECK_LOG_DIR=.../logs/gates python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-1.log` (every row `PASS`, `RESULT: PASS`) | **0** |
| 4 | source evidence: `git log -S "m_fileReaders.fetch_add" -- plugins/GigPlayer/GigPlayer.cpp`, `git show 07d6d02bd:plugins/GigPlayer/GigPlayer.cpp` (base `showPatchDialog` and `freeInstance`), and line listings of `GigPlayer.cpp:192-205`, `:338-366`, `:900-1165`, `:1960-1982` and `GigPlayer.h:386-398,464,469,472,607` | quoted in sections 2 and 4 | **0** |
| 5 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p23-107` (after the report was committed) | `submit-1.log` | see section 7 |

No product file, test file, test list, manual or command file was changed by this job
(`git diff` is empty; the working tree is clean after the report commit).

## 7. Completion check

`submit_check.py` was run after the report commit, with the working tree clean. Verbatim from
`submit-1.log`:

```
PRE-SUBMIT CHECK for new-p23-107
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p23-107.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  PASS  gates (feature_check.py)
RESULT: PASS - submit
EXIT=0
```

The five ASK items it prints are the ones answered in the `## Self-check` section above.

## Self-check

- **Regression test fails with the product change reverted and passes with it:** not applicable,
  and deliberately so: this is a claim-only closure with no product change
  (`git diff --name-only` is empty), which is the "tests added or changed" claim-only path in
  `submit_check.py`. Section 5 says why a dialog/lifetime test here would pass on both trees and
  would therefore prove nothing; no test was weakened, skipped or added.
- **The test is deterministic:** no test above is new. The one slot that was run,
  `gigPatchDialogPreviewsSelectedProgram`, is the existing deterministic one: it clicks the
  Patches button with `QTest::mouseClick`, handles the modal dialog from a `QTimer::singleShot(0)`
  and asserts the previewed program, with no sleeps and no timing assertions.
- **The fix is at the cause and complete / siblings consistent:** there is no fix to make. All
  four readers of `m_fileState` were enumerated and each one takes and releases the reference
  (`GigPlayer.cpp:432-467`, `:921-1161`, `:1759-1767`, `:1971-1978`); the audio thread's stored
  state pointer is comparison-only (`:967`, `:1081`); the sibling `Sf2Player` dialog uses a
  private synth (`plugins/Sf2Player/Sf2Player.cpp:1832-1842`); the GIG patch dialog is the only
  caller of `PatchesDialog::setup()` with a GIG instance.
- **No collateral damage:** nothing in the repository changed, so saved projects, `src`/`bank`/
  `patch`/`gain` attributes, undo depth, command snapshots and the audio path are exactly as they
  were. No limit or check was added.
- **Realtime:** no code was added. The path in question (`showPatchDialog`) runs on the GUI
  thread, takes one `seq_cst` increment and one load, and the audio-thread reader was not
  touched.
- **Verdict evidence (FALSE-POSITIVE):** `plugins/GigPlayer/GigPlayer.cpp:1971` (reference taken),
  `:1976` (`pd.exec()`), `:1978` (reference released), `plugins/GigPlayer/GigPlayer.h:469` (one
  counter for all readers), `plugins/GigPlayer/GigPlayer.cpp:355-360` (the reaper returns while
  the counter is non-zero). The count therefore cannot be zero while the dialog is open, which is
  the step the finding needs.

## Other findings

Noticed while reading; none is fixed here, because none is this unit's bug.

1. `~GigInstrument()` deletes the published state and every retired state unconditionally
   (`plugins/GigPlayer/GigPlayer.cpp:196-201`) without consulting `m_fileReaders`. Whether a
   render can still be in flight then depends on how the engine quiesces the audio thread when an
   instrument is destroyed; I did not verify that, so this is a question, not a claim of a defect.
2. `PatchesDialog::setup()` dereferences `m_pSynth` unconditionally (`PatchesDialog.cpp:157`), so
   it cannot be handed a null instance. The only caller can pass one - `state->instance` is null
   for a failed load and for "no file" - and is saved today only because `updateFilename()`
   disables the Patches button while `m_filename` is empty (`GigPlayer.cpp:1892`) and
   `invalidateFile()` disables it during a load (`:1901-1904`). A future caller that enables that
   button differently would get a null dereference.
3. A retired state that no reader frees stays in `m_retiredStates` until the next publish or the
   destructor. Bounded by publishes, freed at teardown, so I read it as intended (the comment at
   `GigPlayer.cpp:353-354` says so), not as a leak to fix.
