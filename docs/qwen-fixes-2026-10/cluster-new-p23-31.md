FALSE-POSITIVE
new-p23-31: FALSE-POSITIVE

## Decision

Not a defect. The finding says `track.set_folder` with an empty `folder` on a track that is already
at the container root returns an empty result object that omits the state fields the result schema
declares, and that clients expect those fields. Both halves of that premise are contradicted by the
code and by its declared contract.

1. **The reply is not empty.** `src/core/ControlCommandsTrackFolder.cpp:143-147` is the whole reply
   construction: the two `folderState` branches, then `result.insert("track", ...)` and
   `result.insert("index", ...)` run *unconditionally*. The root no-op reply is therefore
   `{"track": "<trk-n>", "index": <row>}`, not `{}`, and those are exactly the fields the command's
   documented contract names: `docs/TRACK-FOLDER-DESIGN.md:742` — "the reparenting operation;
   returns the resulting flat `index`".
2. **The state fields are optional in the declared schema**, so a reply without them is a valid
   instance of that schema, not a broken one. The command is registered with
   `control::objectSchema({...})` and no `required` list
   (`src/core/ControlCommandsTrackFolder.cpp:313-324`), and
   `objectSchema(QJsonObject properties = {}, QJsonArray required = {})` defaults the list to empty
   (`include/ControlVocabulary.h:59`, `src/core/ControlVocabulary.cpp:60-66`). The published wire
   snapshot agrees: `track.set_folder` → `result_schema.required == []`,
   `additionalProperties == false` (log `005-schema-required.log`).
3. **The registry's own reply check agrees, measured.** `checkObjectMembers` rejects only a property
   named in `required` that is absent (`src/core/ControlSchema.cpp:154-161`) and an undeclared
   property (`:162-165`); `finishResult` (`src/core/ControlSchema.cpp:245-252`) then records the
   command as checked. Every in-process test already runs with those checks on
   (`tests/CMakeLists.txt:2775-2778`, `ZENE_CONTROL_CHECK_RESULTS=1`). Running the existing
   regression that issues exactly this no-op twice
   (`tests/src/core/TrackFolderTest.cpp:1265-1287`) with the checks on exits 0, and the checked-id
   log names `track.set_folder` (log `003`, below): the very reply the finding calls empty passed
   its declared resultSchema, `additionalProperties: false` included.
4. **There is no honest "root state" to report, and the suggested fix is not implementable.**
   `folderState(TrackFolder*)` (`src/core/ControlCommandsTrackFolderShared.h:124`) takes a folder;
   in this branch the track is not one, so "fall back to folderState on the child" would downcast a
   non-folder. A "root-state object" would have to invent `mode`, `collapsed`, `pinned`,
   `mixer_channel`, `name` and `child_count` for a container that has none of them, and its
   `children`/`child_count` would be every root-level track — a fiction a client could not tell
   from a real folder's state. The handler's comment at
   `src/core/ControlCommandsTrackFolder.cpp:138-142` records that decision, next to the crash it
   replaced (taking an already-parentless track out of "no folder").
5. **Omitted-means-not-applicable is this codebase's convention for the same information, and the
   no-op is a real, intended user action.** `track.get_state`, `track.list` and
   `arrangement.get_state` report `folder` (empty at the root) for every track and the folder-only
   fields only for a folder, with the recorded reason "`folder_mode` is empty for a track that is
   not a folder, so a client can tell 'not a folder' from 'a folder in group mode'"
   (`src/core/ControlEditSupport.cpp:441-454`). The GUI's "Move to folder → No folder" item is
   checked and still invokes the command on a track already at the root
   (`src/gui/TrackFolderMenu.cpp:82`), and A14 makes `*.get_state` / `track.folder_get_state` the
   read-back of the relation.

No product file, test, command, schema or snapshot was changed. This is a claim-only closure, so
the evidence is the code and contract above plus the run in log `003`.

## What was run (this session, from the worktree)

| Step | Exact command | Exit |
|---|---|---:|
| Build the test target | `cmake --build build --target zene TrackFolderTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p23-31.r1/logs/001-build-trackfolder-test.log 2>&1; echo EXIT=$?` | 0 |
| Whole test family, with the registry's reply check on (ctest property) | `cd build/tests && ctest -R '^TrackFolderTest$' --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/new-p23-31.r1/logs/002-ctest-trackfolder.log 2>&1; echo EXIT=$?` | 0 |
| The finding's exact path alone, reply check on, checked-id log | `cd build/tests && ZENE_CONTROL_CHECK_RESULTS=1 ZENE_CONTROL_CHECKED_LOG=/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-31.r1/logs/003-checked-ids.log ./TrackFolderTest unparentingARootTrackIsANoOpNotACrash > /home/kruzzzzy/.config/kads/zene/state/runs/new-p23-31.r1/logs/003-run-noop-case.log 2>&1; echo EXIT=$?` | 0 |
| Extract the declared `required` list for the command | `python3 - <<'EOF' ... commands_snapshot.json ... EOF > .../logs/005-schema-required.log 2>&1; echo EXIT=$?` | 0 |
| Registration and feature gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-31 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p23-31.r1/logs/004-gates-feature-check.log 2>&1; echo EXIT=$?` | 0 |

Log `002` reports `1/1 Test #472: TrackFolderTest ... Passed` and `EXIT=0`. Log `003` reports
`PASS : TrackFolderTest::unparentingARootTrackIsANoOpNotACrash()` and `EXIT=0`, and
`003-checked-ids.log` contains `track.set_folder` — the registry's `finishResult` validated that
reply against the declared resultSchema and found no violation. Log `004` prints every gate `PASS`
and `RESULT: PASS`, `EXIT=0`.

## Self-check

**ASK 1 — the regression test fails with the product change reverted and passes with it (exit
codes).** Not applicable, and no claim is made: the verdict is FALSE-POSITIVE, so there is no
product change to revert. The path is already covered by
`TrackFolderTest::unparentingARootTrackIsANoOpNotACrash` (`tests/src/core/TrackFolderTest.cpp:1265`),
which passes today (logs `002`, `003`, both EXIT=0) and pins the behaviour the finding calls a bug:
two no-op calls succeed, the track stays at the root, and the reply is within its declared schema.
A test that "fails without the fix" cannot exist for this finding without changing the product to
invent fields the contract does not require.

**ASK 2 — the test is deterministic: no wall-clock timing, sleeps or races.** Nothing new was added.
The test that was run drives the registry synchronously (two `invoke` calls) and asserts model state;
it has no timer, sleep or thread. The only injected input is the environment switch the suite already
uses (`ZENE_CONTROL_CHECK_RESULTS=1`, set by `tests/CMakeLists.txt:2775-2778` for every in-process
test, and passed explicitly in log `003`).

**ASK 3 — the fix is at the cause and complete: every caller and sibling checked.** No fix was made;
the check was done to reach the verdict:
- Callers of the reply: `src/gui/TrackFolderMenu.cpp:44-53` ignores the reply and only reports a
  refusal; `tests/control-track-folder.py` reads state through `track.folder_get_state` /
  `track.get_state` / `track.list`, never from this reply; `tools/zene-session-sdk/src/protocol.ts`
  does not declare `track.set_folder`; `tools/mcp-zene-control` passes the JSON through.
- Siblings in the same file: `track.folder_set_collapsed`, `track.set_pinned` and
  `track.set_routing` resolve a `TrackFolder*` first and return an error when the track is not one,
  so they always have a folder to report and cannot reach the root branch; `track.folder_get_state`
  is the read. Nothing is inconsistent with the root no-op.
- The wider type: the state object is produced only by `folderState(TrackFolder*)`
  (`src/core/ControlCommandsTrackFolderShared.h:124`), which cannot describe the container root.

**ASK 4 — no collateral damage.** Nothing changed: no product source, no header, no test, no
registration list, no schema, no snapshot. Old projects and saved data are untouched. The
`ZENE_CONTROL_CHECK_RESULTS` switch used for the measurement is a pre-existing test-mode setting
(`src/core/ControlSchema.cpp:198-204`) and was not modified; it rejects only a reply that breaks its
declared schema, which this one does not.

**ASK 5 — FALSE-POSITIVE evidence (file:line).** `src/core/ControlCommandsTrackFolder.cpp:143-147`
(unconditional `track` + `index`), `:313-324` (resultSchema with no `required` list),
`:138-142` (the recorded decision), `include/ControlVocabulary.h:59` and
`src/core/ControlVocabulary.cpp:60-66` (`required = {}` default), `src/core/ControlSchema.cpp:154-165`
and `:245-252` (only declared-and-required properties are enforced), `docs/TRACK-FOLDER-DESIGN.md:742`
(the documented return), `src/core/ControlEditSupport.cpp:441-454` (absent folder fields mean "not a
folder" by convention), `tests/src/core/TrackFolderTest.cpp:1265-1287` (the existing regression), and
logs `003` / `005` for the measured schema validity and the empty `required` list.

No ASK about sibling commands applied: no `ControlCommands*` or `ControlReversibilityTable*` file was
changed.

## Other findings

- `tests/src/core/TrackFolderTest.cpp:1278` and `:1285` assert
  `result.value("folder").toString().isEmpty()`. For `track.set_folder` that is vacuous: the reply
  never carries a `folder` key (`src/core/ControlCommandsTrackFolder.cpp:143-147`), and `folder` is
  not in its result schema. The assertion at `:1285` (on `track.get_state`) is meaningful; `:1278`
  and the comment at `:1281` describe a field the reply does not have. Not changed here — it weakens
  no check and is outside this finding.
- For a move *out* of a folder the reply reports the folder the track LEFT (it is labelled with the
  child's `track` id, `src/core/ControlCommandsTrackFolder.cpp:144-145`). That is documented in the
  comment and not this finding; noted because a client reading `mode`/`children` from this reply gets
  the previous parent, not the destination.
