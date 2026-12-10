FALSE-POSITIVE

# cluster new-p18-12 — VCA resolution may treat stable IDs as vector positions

Finding (Luna patrol, BUG 12): `src/core/ControlCommandsVcaShared.h:103` —
the resolver parses the group's persistent ID and passes it to
`Mixer::vcaGroup()`; if that accessor uses a vector position, removing a group
makes later `vca-<id>` values resolve incorrectly. Reproduction claimed:
create multiple groups, remove a lower-numbered group, then address a
surviving group by the ID returned in its state.

## Decision: FALSE-POSITIVE (no product defect; contract pinned by a new regression)

Evidence the accessor resolves by stable ID, never by position:

- `src/core/Mixer.cpp:1296-1306` `Mixer::vcaGroup(int id) const` loops over
  `m_vcaGroups` and returns the first group with `group->id() == id`
  (nullptr otherwise). There is no `m_vcaGroups[id]` anywhere in production
  code (checked `m_vcaGroups[`, `vcaGroups().at(`, `vcaGroups()[` — only
  `front()` in tests and iteration in GUI code).
- Declaration contract: `include/Mixer.h:805-806` "The group with this id, or
  nullptr." `VcaGroup::id()` is "Stable identifier, unique within a Mixer and
  preserved across save/load" (`include/VcaGroup.h:95-96`, `m_id` at `:176`).
- `Mixer::createVcaGroup` (`src/core/Mixer.cpp:1272-1292`) allocates the
  lowest unused id and stores it in the group; `deleteVcaGroup`
  (`src/core/Mixer.cpp:1324-1341`) erases by matching `group->id() == id`.
  Erasing index 0 therefore leaves ids 1 and 2 intact, with a hole at 0 —
  exactly the scenario in the finding, and it resolves correctly.
- Persistence round-trips the id, not the position: save writes
  `groupDom.setAttribute("id", group->id())` (`src/core/Mixer.cpp:2884`);
  load recreates with `createVcaGroup(name, requestedId)` preserving the
  recorded id (`src/core/Mixer.cpp:3201`), falling back to the lowest free
  id only on a duplicate (`:3204-3207`).
- The wire path the finding names: `vcacontrol::resolveGroup`
  (`src/core/ControlCommandsVcaShared.h:102-121`) parses `vca-<n>` with
  `control::idToIndex` (`src/core/ControlVocabulary.cpp:193-211`, decimal
  digits only) and calls `Engine::mixer()->vcaGroup(wanted)` at `:112`.
  Malformed → `InvalidArgs` (`:108-109`), well-formed-but-absent →
  `NotFound` (`:115-117`). `groupState()` reports `vcaGroupId(group->id())`
  (`src/core/ControlCommandsVcaShared.h:142`), so the id a caller holds is
  the stable id, not a slot. Header contract at
  `src/core/ControlCommandsVcaShared.h:28-37`: "the id a caller holds stays
  valid after a sibling is created or removed, so an agent never has to
  re-derive an address from a position."
- History: `Mixer::vcaGroup` already compared `group->id() == id` at its
  introduction (`b3bb835ac2`, feat(mixer): VCA / mix-and-edit groups (#622)),
  and `resolveGroup` called `vcaGroup(wanted)` unchanged at its introduction
  (`bb13c5d1af`, feat(vca): the `vca.*` command group). There is no commit on
  this branch where the accessor was positional; the bug as stated never
  existed here, so this is FALSE-POSITIVE, not ALREADY-FIXED. All ids are
  control-thread state; the audio thread reads only the published float
  (`include/VcaGroup.h:74-79`, `Mixer::refreshGroups`).

Siblings checked (same accessor / same id grammar, all id-based):

- Every `vca.*` command resolves through `resolveGroup` (grep: `ControlCommandsVca.cpp`,
  `ControlCommandsVcaMix.cpp`, `ControlCommandsVcaEdit.cpp`,
  `ControlCommandsVcaEditSet.cpp`, `ControlCommandsVcaEditMore.cpp`,
  `ControlCommandsVcaNest.cpp` including the `parent` argument at
  `ControlCommandsVcaNest.cpp:134`).
- `MixerGroups.cpp:44,60` (`vcaGroupGain`/`wouldLoop`) walk `parentId()` (a
  stable id, `NoParent = -1`, `include/VcaGroup.h:151`) through
  `mixer.vcaGroup(parent)` — id-based, loop-safe.
- GUI: `VcaStripView` stores `m_groupId = group->id()`
  (`src/gui/VcaStripView.cpp:47`) and re-resolves with
  `mixer->vcaGroup(m_groupId)` (`:109`); strip rebuild is driven by an
  id+name+count signature (`src/gui/MixerView.cpp:525-534`).
- Two commands take a raw integer `group` instead of `vca-<n>` and feed the
  same id-based accessor: `vca.color_members`
  (`src/core/ControlCommandsMixerTools.cpp:420,546-548`,
  `integerProperty`) and `comp.select_group`
  (`src/core/ControlCommandsCompGroup.cpp:205,450-452`,
  `integerProperty`). Their tests pass raw ids
  (e.g. `MixerToolsTest.cpp:484` `group->id()`). Neither is positional; the
  integer-vs-string form difference is pre-existing public contract and
  both resolve by stable id after a sibling removal. Changing their wire
  type is out of scope for this finding (it would break saved scripts/MCP
  clients) and is not needed to fix BUG 12, which does not occur.

## The change (test-only pin)

No product code changed: the resolver already does what the finding asks
("Resolve by comparing each live group's `id()` to the parsed ID" — that is
literally `Mixer::vcaGroup`). To keep the contract from regressing and to
give this verdict executable evidence, one deterministic regression was
added:

- `tests/src/core/ControlVcaCommandsTest.cpp:234`
  `aSurvivingGroupResolvesByItsStableIdAfterALowerGroupIsRemoved()`:
  `clearGroups()`, create three groups (ids vca-0/1/2 via lowest-unused
  allocation), set distinct faders (0.25 / 0.75), remove the lowest
  (vca-0), then assert both through `Mixer::vcaGroup(id)` and through the
  wire (`vca.get_state` / `vca.set_gain`) that vca-1 and vca-2 still name
  themselves (same id, name, volume), that vca-0 is `NotFound` and resolves
  to nullptr, that a mutating command writes only its named group, and that
  a never-created id is a typed `NotFound`. Fixture guards assert
  `thirdId >= surviving count` and `vcaGroups()[secondId]->id() != secondId`
  so the case genuinely exercises a hole (a positional `vcaGroups()[1]`
  would return the vca-2 group). Evidence line:
  `removed=vca-0 surviving=vca-1,vca-2 removed_resolves=0 ...` (test-5-green.log).

The test file was already over 500 lines before this change (892 lines;
not in `tests/file-length-baseline-all.tsv`, which lists `VcaGroupTest.cpp`
only). Gate 7 counts NEW files over 500 and new baseline items; this edit
adds no new file and gate output confirms no new file-length/complexity
item (see Gates). The new function is well under CCN 10.

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-12.r1/logs`.
Tests run from `build/tests` (ctest guard). No command piped whose exit code
is reported; summaries were extracted afterwards with python3 from the log
files.

| # | Command (cwd) | Log | EXIT |
|---|---|---|---|
| 1 | `ctest -N -R Vca` (build/tests) | ctest-list-vca2.log | 0 (9 tests listed) |
| 2 | `cmake --build build --target ControlVcaCommandsTest -j4` (worktree) | build-1.log | 0 |
| 3 | `ctest -R '^ControlVcaCommandsTest$' --output-on-failure` (build/tests) | test-1.log | 8 — new test's own guard was wrong (`secondId >= size` false for ids 0,1,2); all id-resolution assertions before it passed |
| 4 | `cmake --build build --target ControlVcaCommandsTest -j4` (worktree, guard fixed) | build-2.log (wrong cwd, exit 1) then build-3.log | 0 |
| 5 | `ctest -R '^ControlVcaCommandsTest$' -V` (build/tests) | test-3v.log | 0 (18 passed, 0 failed) |
| 6 | Temporary positional mutation of `Mixer::vcaGroup` (`m_vcaGroups[id]`, bounds-checked) + `cmake --build build --target ControlVcaCommandsTest -j4` | build-4-redmut.log | 0 (build) |
| 7 | `ctest -R '^ControlVcaCommandsTest$' -V` (build/tests) — **RED under the mutation the finding describes** | test-4-redmut.log | 8: `aSurvivingGroupResolves... 'mixer->vcaGroup(firstId) == nullptr' returned FALSE`; Totals 17 passed, 1 failed |
| 8 | `cp logs/Mixer.cpp.orig src/core/Mixer.cpp` (restore; `git diff -- src/core/Mixer.cpp` empty) | — | 0 |
| 9 | `cmake --build build --target ControlVcaCommandsTest -j4` | build-5-green.log | 0 |
| 10 | `ctest -R '^ControlVcaCommandsTest$' -V` (build/tests) — **GREEN restored** | test-5-green.log | 0 (18 passed, 0 failed) |
| 11 | `cmake --build build --target VcaGroupTest ControlVcaNestTest ControlVcaLockedEditsTest MixerToolsTest RecordToolsTest zene -j4` | build-6-family.log | 0 |
| 12 | `ctest -R 'Vca\|MixerToolsTest\|RecordToolsTest' --output-on-failure` (build/tests) | test-6-family.log | 8 (3 Not Run: binaries not yet built) |
| 13 | `cmake --build build --target VcaRefreshAtomicityTest VcaStripLifetimeTest VcaStripViewTest -j4` | build-7-strip.log | 0 |
| 14 | `ctest -R 'Vca\|MixerToolsTest\|RecordToolsTest' --output-on-failure` (build/tests) | test-7-family.log | 0 (11/11 passed) |
| 15 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | gates-1.log | 0 (all 8 gates PASS) |

Note on steps 6–10 (procedure 4b adapted to a false-positive): there is no
product fix to revert with `git apply -R`, because the product code was
correct all along. The RED is proven by mutating `Mixer::vcaGroup` to the
positional lookup the finding hypothesises (the exact defect class), which
fails the new test at exit 8; restoring the original file passes at exit 0.
A byte-identical restore was verified with `git diff` (empty for
`src/core/Mixer.cpp`). The committed diff therefore contains only the test
and this report.

## Gates

`feature_check.py` (step 15 above): **EXIT 0, RESULT: PASS** — fork-sources,
all-sources-reproduce, no-upstream-regression, check-namespace,
no-tautology, doc-figures all exit 0; complexity and file-length report
"no new item in your files". `gates-1.log`.

Registration: no new product file and no new test file, so
`tests/fork-sources.txt` / `tests/upstream-modifications.txt` are unchanged.
No control command added, so the commands snapshot canary is unchanged.
No header changed, so no extra targets needed rebuilding (the families in
steps 11–14 were rebuilt anyway).

## Files committed

- `tests/src/core/ControlVcaCommandsTest.cpp` (new regression, test-only)
- `docs/qwen-fixes-2026-10/cluster-new-p18-12.md` (this report)

## Self-check

1. **Regression FAILS without the (hypothesised) fix, PASSES with correct code.**
   There is no product fix; the RED proof is the positional mutation:
   test-4-redmut.log EXIT 8 (`vcaGroup(firstId) == nullptr` FALSE — under a
   positional lookup the removed vca-0's slot returns the survivor),
   Totals 17 passed / 1 failed. Restored: test-5-green.log EXIT 0, 18/18.
   The test also fails on the unmodified product code only if the accessor
   regresses — it is a contract pin, which is the correct artifact for a
   FALSE-POSITIVE verdict.
2. **Deterministic.** No wall-clock, sleeps, threads or races. Fixture uses
   the lowest-unused-id allocator after `clearGroups()`, drives commands
   synchronously through `ControlRegistry`, and reads state back
   synchronously. Ids are read from the create replies, never assumed.
3. **At the cause, siblings checked.** The cause site
   (`ControlCommandsVcaShared.h:112` → `Mixer::vcaGroup`) already compares
   `group->id()`. Every caller enumerated in the Decision section
   (`vca.*` via `resolveGroup`, nested-group walk in `MixerGroups.cpp`, GUI
   strip re-resolution, undo closures in `ControlCommandsVca*.cpp`, and the
   two raw-integer consumers `vca.color_members` / `comp.select_group`)
   resolves by stable id and stays consistent; none was changed.
4. **No collateral damage.** No product code changed, so old projects load
   and render byte-identically (the existing `VcaGroupTest` save/load round
   trip at `tests/src/core/VcaGroupTest.cpp:893-925` and the legacy-project
   slot pass in test-7-family.log). No new limit or check was added.
5. **False-positive evidence.** `src/core/Mixer.cpp:1296-1306` (id
   comparison), `include/Mixer.h:805-806` (contract), `include/VcaGroup.h:95`
   (stable id), `src/core/Mixer.cpp:2884` + `:3201` (id persisted/restored),
   `src/core/ControlCommandsVcaShared.h:28-37,142` (wire id is the stable
   id). History: id-based since `b3bb835ac2`.
6. **Sibling commands (check-listed):** `vca.create`, `vca.remove`,
   `vca.list`, `vca.get_state`, `vca.rename`, `vca.set_gain`, `vca.set_mute`,
   `vca.set_solo`, `vca.assign`, `vca.unassign`, `vca.set_phase_lock`,
   `vca.track_add`, `vca.track_remove`, `vca.edit_move` (all via
   `resolveGroup`), plus `vca.set_parent`/`vca.set_links` (nesting) and
   `vca.color_members` / `comp.select_group` (raw integer id). Each resolves
   through `Mixer::vcaGroup(id)` by stable id, so each is consistent with
   the pin; the full `Vca|MixerToolsTest|RecordToolsTest` family passes
   11/11 (test-7-family.log EXIT 0), including the socket-level
   `ControlVcaCommands` python suite.
7. **Realtime / undo / commands.** Nothing added runs on the audio thread
   (test-only change; `VcaGroup` audio exposure is the published float,
   unchanged). No undo step added or altered; the test's own undo behaviour
   is the pre-existing commands'. No control command added, so
   `ControlCommandsSnapshot` is unchanged.
8. **Portability.** Test uses only Qt5/Qt6-common APIs (`QCOMPARE`,
   `QVERIFY2`, `QString::mid`); no Qt-6-only API, no `std::filesystem`, no
   POSIX-only paths. Built and ran on this Linux/Qt6 box; the same test
   file already builds under the tree's Qt5/MSVC configurations (unchanged
   idioms).

## Other findings

- `vca.color_members` and `comp.select_group` take `group` as a raw integer
  id while every other `vca.*` command takes `vca-<n>`. Both resolve by
  stable id correctly, so this is a wire-form inconsistency, not a BUG 12
  defect. Aligning them to `vca-<n>` would be a breaking surface change
  (existing tests, MCP clients and the GUI menu at
  `src/gui/shell/ShellCommandMenus.cpp:515`) and belongs in its own
  versioned item, not this fix. Not changed here.
