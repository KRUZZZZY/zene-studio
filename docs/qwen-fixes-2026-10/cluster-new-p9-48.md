FALSE-POSITIVE

# Cluster new-p9-48 — "Reset may fail to restore the previous MTS scale/keymap metadata on undo"

The finding is real about the asymmetry but inert in effect: `resetTable`
(`src/core/ControlCommandsMts.cpp:305`) captures no prior `Scale`/`Keymap` and
calls `tableMutation(before, tableMechanism(...))` with the defaults
`beforeScale=nullptr, beforeKeymap=nullptr, restoreBuiltFrom=false`
(`src/core/ControlCommandsMts.cpp:127`), so the recorded undo closure only
replays `setState(before)` and skips `setBuiltFrom(...)` (`:140-:146`). The
finding's premise is that `reset()` clears the built-from pointers, so undo
would restore frequencies but not the provenance `mts.get_state` reports
(`:96-:99`). `reset()` never clears them. On the exact scenario the finding
names — load a scale, `mts.reset`, undo — the pre-reset scale/keymap survive
the forward reset and `setState()`, so after undo `mts.get_state` reports the
same scale as before the reset. Nothing in product code was changed.

## Evidence (this branch, read this session)

**Forward reset never mutates `m_scale`/`m_keymap`.**
- `src/core/SessionTuning.cpp:385` — `reset()` is exactly
  `commit(twelveTetTable(), false, "12-TET (session table inactive)")`. It
  assigns neither member.
- `src/core/SessionTuning.cpp:248` — `commit()` claims a ring slot, writes the
  `Table`, publishes, then sets only `m_source` (`:290`). It never assigns
  `m_scale`/`m_keymap`.
- `src/core/SessionTuning.cpp:323` — `setState()` validates the bounded
  snapshot and ends in `commit(next, active, source)` (`:361`). It never
  touches built-from provenance. So both the forward reset and the undo replay
  leave `scale()`/`keymap()` untouched.
- `src/core/ControlCommandsMts.cpp:305-:311` — `resetTable` captures only
  `stateJson()` and calls `tableMutation(before, tableMechanism(...))` with no
  `beforeScale`/`beforeKeymap`/`restoreBuiltFrom`; `fullState()` reads
  `tuning->scale()`/`keymap()` (`:96-:99`), which still hold the pre-reset
  objects after reset and after undoing it.

**The complete assignment set for the two members is elsewhere (verified).**
- `m_scale` is assigned only at `src/core/SessionTuningScala.cpp:418`
  (successful `loadScaleFile`), `src/core/SessionTuning.cpp:407`
  (`feedScale`) and `:432` (`setBuiltFrom`).
- `m_keymap` is assigned only at `src/core/SessionTuningScala.cpp:467`
  (successful `loadKeymapFile`), `src/core/SessionTuning.cpp:425`
  (`feedKeymap`), `:433` (`setBuiltFrom`) and the constructor `:170`
  (default `Keymap`).
- Consistency: `loadScale` (`src/core/ControlCommandsMts.cpp:188-:197`) and
  `loadKeymap` (`:223-:232`) pass `beforeScale, beforeKeymap, true` because
  those verbs DO change built-from (`SessionTuningScala.cpp:418,467`) and
  `tableMutation` captures the post-load values for redo (`:137-:152`, redo
  calls `setBuiltFrom` unconditionally at `:151`). `setTuning` (`:271`) and
  `setNote` (`:300`) also omit `restoreBuiltFrom`, consistently: they go
  through `setState`/`setNoteFrequency`→`commit`, which also never change
  built-from. Opting reset into `restoreBuiltFrom` alone would be a
  deliberate asymmetry: an intervening GUI feed (`feedScale`
  `src/gui/MicrotunerConfig.cpp:447`, `feedKeymap` `:493`) between
  `mts.reset` and `control.undo` is not part of the control-undo contract —
  the dialog feed is not a journalled control action, and the same divergence
  exists for `mts.set_tuning`/`mts.set_note` undo. Hardening only reset would
  not make the family consistent; hardening all three would be a wider
  contract change outside this finding's stated scenario.

**Retention through reset is the intended, tested contract.**
- `tests/src/core/SessionTuningTest.cpp:1125-:1127` — "reset() leaves the
  session's scale alone" (the comment behind the keymap-refusal case); the
  case at `:1115` loads a keymap after `reset()` relying on the scale being
  retained. Making `reset()` clear `m_scale`/`m_keymap` would break it.
- `tests/src/core/SessionTuningTest.cpp:1700` —
  `undoOfALoadScaleAlsoUndoesTheScaleItInstalled` is the existing
  metadata-undo test; it passes on this branch (direct run, log `02b`).

**Snapshot shape is intentionally unchanged.** `stateJson()` carries exactly
{frequencies, active, source} (`src/core/SessionTuning.cpp:436-:449`), which
is `mts.set_tuning`'s schema and `__transaction`'s inverse at
`src/core/ControlCommandsMts.cpp:153-:154`. The scout's pitfall stands: do
not add scale/keymap keys there. Because this verdict changes no product
code, the snapshot, old projects and the reversibility rows
(`src/core/ControlReversibilityTableMts.cpp:106` for `mts.reset`) are
untouched.

## Commands and EXIT codes

No product code changed, so there was no fix to revert and no 4b proof; the
existing test target was built and run against the unmodified branch instead
(logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-48.r1/logs/`).

| # | command | EXIT | log |
|---|---|---|---|
| 1 | `cmake --build build --target SessionTuningTest -j4 > .../logs/01-build-sessiontuningtest.log 2>&1; echo EXIT=$?` | 0 | `01-build-sessiontuningtest.log` |
| 2 | `ctest -R SessionTuningTest --output-on-failure > .../logs/02-test-sessiontuningtest.log 2>&1; echo EXIT=$?` (run from `build/tests`) | 0 (`Passed 0.92 sec`, 1/1) | `02-test-sessiontuningtest.log` |
| 2b | `build/tests/SessionTuningTest undoOfALoadScaleAlsoUndoesTheScaleItInstalled > .../logs/02b-single-slot.log 2>&1; echo EXIT=$?` | 0 | `02b-single-slot.log` |
| 2c | `ctest -R SessionTuning --output-on-failure > .../logs/02c-test-sessiontuning-family.log 2>&1; echo EXIT=$?` (run from `build/tests`) | 8 — `SessionTuningTest` Passed (18.67s); `SessionTuningPublicationTest` and `SessionTuningMenuTest` Not Run (binaries not built in this worktree; only `SessionTuningTest` was built). Not a product failure. | `02c-test-sessiontuning-family.log` |
| 3 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/03-feature-check.log 2>&1; echo EXIT=$?` | 0 | `03-feature-check.log` |
| 4 | submit check (after report+proof written, before final commit — see Self-check); rerun after commit | see below | `04-submit-check-precommit.log`, `05-submit-check.log` |

Feature-check table (copied from `03-feature-check.log`, run before the
report existed, 0 changed files): fork-sources PASS, all-sources-reproduce
PASS, no-upstream-regression PASS, check-namespace PASS, no-tautology PASS,
doc-figures PASS, complexity PASS (no new item in your files), file-length
PASS (no new item in your files); `RESULT: PASS`.

## Self-check

- **Does the regression test fail without the fix and pass with it?** Not
  applicable. The verdict is FALSE-POSITIVE and no product code changed, so
  there is nothing to revert (`fix.patch` / 4b not applicable). The scout's
  analysis says the same: a control-only load→reset→undo test passes before
  any fix, so it cannot go red pre-fix. The existing metadata-undo slot
  `undoOfALoadScaleAlsoUndoesTheScaleItInstalled`
  (`tests/src/core/SessionTuningTest.cpp:1700`) was run directly on this
  branch and passed (log `02b`, EXIT 0), and the whole `SessionTuningTest`
  target passed via ctest (log `02`, EXIT 0).
- **Is the test deterministic?** No test was added. Existing slots use
  `QTemporaryDir` fixtures and the control registry — no wall-clock, sleeps
  or races are introduced by this report-only change.
- **Is the fix at the cause and complete, with every caller and sibling checked?**
  There is no fix. Every caller/sibling of the built-from members was checked
  (Evidence section): assignments at `SessionTuningScala.cpp:418,467` and
  `SessionTuning.cpp:407,425,432-433`; handlers `loadScale`/`loadKeymap`
  (`ControlCommandsMts.cpp:188-:197,223-:232`, restoreBuiltFrom=true),
  `setTuning`/`setNote` (`:271,300`, also false, consistently — they never
  change built-from), redo unconditional at `:151`; GUI feeds at
  `MicrotunerConfig.cpp:447,493`. The only divergence path is an intervening
  unjournalled GUI feed between `mts.reset` and `control.undo`, which equally
  affects `mts.set_tuning`/`mts.set_note` undo; hardening only reset would be
  an unjustified asymmetry, so it is left as an Other finding below rather
  than fixed here.
- **Any collateral damage to old projects or saved data?** None. The diff is
  this report only (plus `proof.json` in the run logs, outside the repo).
  `stateJson()`/snapshot keys, `__transaction` shape and saved-project data
  are unchanged; `SessionTuning` is a process-global with no
  `JournallingObject` (`ControlReversibilityTableMts.cpp:5-:10`).
- **For a FALSE-POSITIVE verdict, which code or contract shows it?**
  `SessionTuning::reset()` at `src/core/SessionTuning.cpp:385` is only
  `commit(twelveTetTable(), false, ...)`; `commit()` (`:248-:296`, member
  write at `:290`) and `setState()` (`:323-:363`, ending in `commit` at
  `:361`) never assign `m_scale`/`m_keymap`
  (`include/SessionTuning.h:284-:285`). The full assignment enumeration is in
  the Evidence section. Intended retention through reset is stated at
  `tests/src/core/SessionTuningTest.cpp:1125-:1127`.
- **Realtime / undo / commands (submit ASKs):** Nothing added runs on the
  audio thread; no allocation, lock, I/O or signal was added anywhere
  (diff is the report only). Audio readers touch only the table ring
  (`include/SessionTuning.h:102-:124`). Undo stays one honest step —
  `tableMutation`'s single `addUndoStep` (`ControlCommandsMts.cpp:139`) is
  unchanged, and no control command was added (the
  `ControlCommandsSnapshot` canary is untouched).
- **Portability:** No code changed; no Qt-6-only API, `std::filesystem` or
  POSIX-only path test was introduced.

Sibling commands in the changed command files (submit ASK, mechanical):
no command file changed, so no sibling list applies. For the record, the
`mts.*` family is `mts.get_state`, `mts.load_scale`, `mts.load_keymap`,
`mts.set_tuning`, `mts.set_note`, `mts.reset`, `mts.master_set`
(`src/core/ControlCommandsMts.cpp:358-:538`); each was checked above and is
consistent with this verdict (loads restore built-from because they change
it; set_tuning/set_note/reset do not, because they never change it).

## Other findings

- Optional symmetry hardening (not done here): if the family contract is ever
  widened so that a GUI `feedScale`/`feedKeymap` between a control mutation
  and its undo must also be reverted, then `setTuning`, `setNote` and
  `resetTable` should all opt into `restoreBuiltFrom` together (capture
  `beforeScale`/`beforeKeymap` at `ControlCommandsMts.cpp:254,294,307` and
  pass them with `true`, mirroring `:196,:231`). That is a contract change
  beyond this finding's stated load→reset→undo scenario and would need its
  own red/green test (with an intervening feed). Do not implement it as a
  reset-only asymmetry.
- While reading siblings I noticed the redo closure in `tableMutation`
  (`src/core/ControlCommandsMts.cpp:148-:151`) calls `setBuiltFrom`
  unconditionally while undo is conditional on `restoreBuiltFrom`. That is
  harmless (after==before for the verbs that pass false) and pre-existing;
  left alone.
