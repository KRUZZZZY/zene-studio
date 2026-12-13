ALREADY-FIXED

# cluster new-p21-47 — `note.add_many` accepts fractional note fields

Verdict: ALREADY-FIXED on `bugs/qwen-new-p21-47` at `34b5e30a24`. The finding's mechanism — `QJsonValue::toInt`
truncating a fractional array entry into an accepted note field — is not what this branch does with any of the four
fields, and the one read that could take a default (velocity) was closed by `cc54951256` ("0.5.0 bug hunt"), which is an
ancestor of HEAD.

## What the code does today

`src/core/ControlCommandsNoteShape.cpp:204-220` is the whole validation of one `notes[*]` entry of `note.add_many`:

- `:206` `key` → `toInt(-1)`; `:207` `position` → `toInt(-1)`; `:208` `length` → `toInt(0)`;
- `:209-210` `velocity` → present: `toInt(-1)`, omitted: `DefaultVolume` (100);
- `:211-216` refuses `key < 0 || key >= 128 || position < 0 || length < 1 || velocity < 0 || velocity > 200`.

Every sentinel is outside the range the next check enforces: `-1 < 0` for key and position, `0 < 1` for length, and
`-1 < MinVolume` for velocity (`include/volume.h:35-37`). A read that yields the sentinel is therefore refused, and
`QJsonValue::toInt` yields it for a non-whole number by documented contract — Qt 6.12 `qjsonvalue.html`, `toInt`:
"If type() is not Double or the value is not a whole number, the defaultValue will be returned." The build links Qt
6.12.0 (`qmake6 -query QT_VERSION`), and a probe on that Qt printed `60.5: toInt(-1)=-1 toInt(0)=0`
(logs/qt-toint-probe-1.log). The `notes` array is untyped (`include/ControlVocabulary.h:67`,
`src/core/ControlVocabulary.cpp:98-101` is `{"type":"array"}` with no `items`), so the handler is the only check on an
entry's fields — and it refuses all four.

## Behavioural evidence on the built binary

logs/probe-1.log: a probe starts the REAL `build/zene` (rebuilt at HEAD, logs/build-1.log), adds one whole-number note
as the control, then one fractional field per call over the control socket:

```
case whole numbers (control)    ok=True  kind=-            notes 0 -> 1
case key 60.5                   ok=False kind=invalid_args notes 1 -> 1  notes[0] needs key 0..127, position >= 0, ...
case position 12.5              ok=False kind=invalid_args notes 1 -> 1  notes[0] needs key 0..127, ...
case length 6.5                 ok=False kind=invalid_args notes 1 -> 1  notes[0] needs key 0..127, ...
case velocity 100.5             ok=False kind=invalid_args notes 1 -> 1  notes[0] needs key 0..127, ...
RESULT: PASS - every fractional note field was refused, the whole-number entry was added
```

Exit 0. Nothing was truncated, and no refused call added or changed a note (`notes n -> n`).

## The one read that could take a default, and the commit that closed it

`git show cc54951256 -- src/core/ControlCommandsNoteShape.cpp` shows the velocity read changed from
`entry.value("velocity").toInt(DefaultVolume)` to the current `entry.contains("velocity") ? ...toInt(-1) : DefaultVolume`,
with the comment that is now `:209` ("Present but not a whole number reads as -1 and is refused, not taken for the
default"). On this Qt, `toInt` returns the default for a non-whole number (probe above), so the old form would have
accepted `100.5` as `100` — that is the finding's defect for velocity, and it is fixed. `git merge-base --is-ancestor
cc54951256 HEAD` exited 0, so the fix is on this branch. Inference, not a run: I did not rebuild the pre-`cc54951256`
revision.

For key, position and length the finding does not hold on this build at all: their sentinels predate the report and
refuse every non-whole number, as the probe shows.

## Siblings and callers (the same contract)

- `note.add` (single note): schema-validated integers — `src/core/ControlCommandsNotes.cpp:76-79`
  (`integerProperty(...)` for key / position / length / velocity). The registry runs `validateArgs` before the handler
  (`src/core/ControlRegistry.cpp:255`), and `"integer"` requires `std::floor(v) == v` (`src/core/ControlSchema.cpp:52`),
  so a fractional value never reaches that handler. Consistent.
- `note.edit` (untyped `edits[*]` entries, the same shape as `notes[*]`): explicit whole-number check at
  `src/core/ControlCommandsNoteEdit.cpp:131` — `field.fraction || v == std::floor(v)` — refusing with "must be a whole
  number" (`:132-136`). Consistent.
- `readNewNote` has one caller (`:233`, `addNotes`); `note.add_many`'s GUI path is the paint tool
  (`src/gui/noteeditor/NoteCanvasGestures.cpp:184`), which sends integer ticks.
- The same file already contains the explicit read the finding asks for, used for filter bounds:
  `readBound` at `src/core/ControlCommandsNoteShape.cpp:273-280` (`v != std::floor(v)` → refuse).

## Why no product change and no new test

No product file changed: the behaviour the finding asks for is what the branch already does, and a regression test
asserting the refusal passes with and without a rewrite of these four lines on this platform — the "test that proves
nothing" send-back. The behavioural proof is the probe on the built binary (logs/probe-1.log, exit 0), not a test that
would pass either way.

## Commands and exit codes

| # | command | exit | log |
|---|---|---|---|
| 1 | `cmake --build build --target zene -j4` | 0 | build-1.log |
| 2 | `g++ -std=c++20 -fPIC probe.cpp -o probe $(pkg-config --cflags --libs Qt6Core)` then `./probe` | COMPILE_EXIT=0, RUN_EXIT=0 | qt-toint-probe-1.log |
| 3 | `QT_QPA_PLATFORM=offscreen python3 probe-fractional-add-many.py <worktree> <worktree>/build/zene` | **0** | probe-1.log |
| 4 | `git merge-base --is-ancestor cc54951256 HEAD` | 0 | this report |
| 5 | `git show cc54951256 -- src/core/ControlCommandsNoteShape.cpp` | 0 | this report |
| 6 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | feature-check-1.log (before the report commit), feature-check-2.log (on the committed tree: 1 changed file) |
| 7 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p21-47` | see below | submit-1.log |

Gate table (command 6):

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

- **ASK: the regression test FAILS with the product change reverted and PASSES with it (exit codes).** Not applicable
  to this closure and deliberately not faked: the verdict is ALREADY-FIXED, no product change exists to revert, and a
  test asserting the refusal passes today without any change (`submit_check.py` accepts a claim-only closure for
  ALREADY-FIXED / FALSE-POSITIVE when no `src/`, `include/` or `plugins/` file changed). The behavioural evidence is the
  probe of the built binary: `probe-1.log`, EXIT=0, four fractional fields refused with `invalid_args`, the
  whole-number control added. I did not add a test that would pass either way.
- **ASK: the test is deterministic.** The probe is one synchronous request/reply per case over the control socket with
  literal inputs (`key 60.5`, `position 12.5`, `length 6.5`, `velocity 100.5`, and the control `60/0/48/100`); no
  sleeps, timers, randomness or wall-clock values. The instance is started and quit by the harness, and every wait in it
  is bounded.
- **ASK: the fix is at the cause and complete; every caller and sibling checked.** The cause is the four reads in
  `readNewNote` (`:206-210`); all four are covered by the range check at `:211-216`, and the probe exercised all four.
  One caller (`:233`). Siblings `note.add` (schema integers, `ControlCommandsNotes.cpp:76-79` +
  `ControlSchema.cpp:52`) and `note.edit` (`ControlCommandsNoteEdit.cpp:131`) apply the same whole-number rule. The GUI
  path sends integer ticks. Nothing is inconsistent.
  If any command in `ControlCommands*` had changed, `submit_check.py` would list its sibling ids; no such file changed,
  so it lists none.
- **ASK: no collateral damage.** Nothing changed, so no project, save file or wiring can differ. The whole-number path is
  proven still accepted (probe control case, `notes 0 -> 1`) and the end-position limit from cluster 4816
  (`checkNewEndPosition`, `:190-201`) is untouched.
- **ASK: cite the code or the intended contract for ALREADY-FIXED / FALSE-POSITIVE.**
  `src/core/ControlCommandsNoteShape.cpp:206-216` (refusing sentinels + range check), `:209-210` with the
  `cc54951256` diff (the velocity fix), `ControlSchema.cpp:52` (`"integer"` = whole double),
  `ControlCommandsNotes.cpp:76-79` (the single-note schema), `ControlCommandsNoteEdit.cpp:131` (the sibling's explicit
  floor check), and Qt 6.12's `QJsonValue::toInt` contract quoted above, confirmed by the probe
  (`logs/qt-toint-probe-1.log`).

### submit_check result

`logs/submit-1.log`, EXIT=0:

```
PRE-SUBMIT CHECK for new-p21-47
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p21-47.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  PASS  gates (feature_check.py)
ASK (answer each in the report's 'Self-check' section, with the evidence):
  ?     The regression test FAILS with your product change reverted and PASSES with it (exit codes).
  ?     The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).
  ?     The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.
  ?     No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.
  ?     If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.
RESULT: PASS - submit
```

All five ASK items are answered in the list above, each with the artifact or the file:line it rests on.

## Other findings

- The refusal in `readNewNote` rests on Qt 6's `toInt` contract. A Qt 5.15 build is selectable
  (`CMakeLists.txt:363-373`) but is not built or run on this box, so I make no claim about that configuration; the same
  goes for the stale comment at `src/core/ControlCommandsNoteShape.cpp:268-269` ("`QJsonValue::toInt` would read 60.5 as
  0"). If the owner wants the four reads Qt-version-independent, `readBound` (`:273-280`) in the same file is the
  existing pattern. Not changed here: no defect is observable on the built configuration and the change could not be
  proven by a failing test on it.
