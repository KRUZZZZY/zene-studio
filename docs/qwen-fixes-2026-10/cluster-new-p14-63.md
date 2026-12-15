FIXED

# Cluster new-p14-63 — reversible mutations omit their transaction record

## Verdict evidence

REAL, fixed. The named handlers changed project state and left an undo step but returned no
`__transaction` payload, so `ControlRegistry::recordTransactionOf`
(src/core/ControlRegistry.cpp:636-655) fell back to a generic record with an empty `before`
and no inverse — a caller reading `control.transactions` could not see what the call had
replaced, or how it was reversed. RED log shows exactly that: `inverse.op` `""` and
`before` `QJsonObject()` for all four commands.

Fix (transactionPayload with `control.undo` as the inverse, the shape the
`plugin.prefer_format` precedent in src/core/ControlCommandsPluginOrganise.cpp:139-143 uses;
a no-change call inserts nothing, because `changedNothing` at
src/core/ControlRegistry.cpp:338 treats any `__transaction` as proof of change and would
force a bogus record over the last real edit):

- `src/core/ControlCommandsVideo.cpp:155` — `recordClips` now returns whether the list
  changed; `:165` `clipsBefore()` captures the replaced list (ids included) as `before`;
  `:171-175` `addClipTransaction` attaches the payload only on a real change. All five
  clip-list handlers use it: attach, clip_add, clip_remove, detach, set_offset.
  The synchronous `video.extract_audio` half attaches its record at `:386`
  (`before: {"clip": <id>}`, the created track removed by the step, WAV stays on disk).
  The background half still sends a bare acknowledgement: no step exists until the decode
  lands, so a payload there would be downgraded by the registry and force a record for a
  step that never happened.
- `src/core/ControlCommandsW3Engine.cpp:84` — `automation.latency_compensation` records
  `before: {"enabled": <previous switch>}` only when the switch flips.
  `:245` — `chain.receive` records `{target, from, route_existed}`; the inverse removes the
  device and the send the call made. `:294` — `clip.pre_fade` records the previous
  fade_in/fade_out only when they change.
- `src/core/ControlCommandsWasmEdit.cpp:383` — `wasm.device_load` records
  `{target, plugin, previous_module}` with the journal inverse (its reversibility row is
  `true_inverse`, ControlReversibilityTableWasmRender.cpp:71-79, unlike the
  `applies: command` snapshot siblings load/unload/set_param in the same file). This build
  has `WANT_WASM=OFF`, so that TU is not compiled here; the change follows the same
  `transactionPayload` call shape as the compiled files and the python transcript
  `tests/control-wasm-device.py` was strengthened to assert the record (py_compile EXIT=0;
  the transcript itself only runs in WASM builds).

No new commands, no audio-thread code, no schema or wire change: `finishResult` strips
`__transaction` from the reply as before, so existing clients see byte-identical replies.
Undo stays the one step each handler already recorded; the payload only describes it.

## Regression test

New `tests/src/core/ReversibleMutationTransactionsTest.cpp` (registered in
tests/CMakeLists.txt, tests/fork-sources.txt, tests/all-sources.txt), one slot per area:
latency switch (change + no-op), pre-fade (change + no-op repeat), chain.receive (new send
and existing send), video attach/clip_add/set_offset(no-op + change)/clip_remove/detach/
extract_audio. It asserts through `control.transactions`, the stream a client reads.

## Commands (logs in the run log folder, numbered as written)

| Step | Command | EXIT |
|---|---|---|
| Build test (first attempt, no rule: tree not yet regenerated) | `cmake --build build --target ReversibleMutationTransactionsTest -j4 > logs/build-1.log` | 2 |
| Configure attempt (guard refuses; parent configured the tree) | `cmake -S . -B build > logs/build-2-configure.log` | 97 |
| Regenerate via existing target | `cmake --build build --target zene -j4 > logs/build-3.log` | 0 |
| Build test | `cmake --build build --target ReversibleMutationTransactionsTest -j4 > logs/build-4.log` | 0 |
| RED (no fix) | `ctest -R '^ReversibleMutationTransactionsTest$' --output-on-failure > logs/test-1-red.log` (in build/tests) | 8 |
| Build with fix | `cmake --build build --target zene ReversibleMutationTransactionsTest -j4 > logs/build-5-green.log` | 0 |
| GREEN | `ctest -R '^ReversibleMutationTransactionsTest$' --output-on-failure > logs/test-2-green.log` | 0 |
| Build family targets | `cmake --build build --target VideoClipsTest VideoTrackTest W3EngineTest NoteCommandTransactionsTest -j4 > logs/build-6-family.log` | 0 |
| Family | `ctest -R '^(ReversibleMutationTransactionsTest\|VideoClipsTest\|VideoTrackTest\|W3EngineTest\|NoteCommandTransactionsTest)$' --output-on-failure > logs/test-3-family.log` | 0 (5/5 passed) |
| 4b: save patch | `git diff -- src/core/ControlCommandsVideo.cpp src/core/ControlCommandsW3Engine.cpp src/core/ControlCommandsWasmEdit.cpp > logs/fix.patch` | 0 |
| 4b: reverse | `git apply -R logs/fix.patch` | 0 |
| 4b: rebuild | `cmake --build build --target ReversibleMutationTransactionsTest -j4 > logs/build-7-red.log` | 0 |
| 4b: RED without fix | `ctest -R '^ReversibleMutationTransactionsTest$' --output-on-failure > logs/test-4-red4b.log` | 8 |
| 4b: re-apply | `git apply logs/fix.patch` | 0 |
| 4b: rebuild | `cmake --build build --target zene ReversibleMutationTransactionsTest -j4 > logs/build-8-green4b.log` | 0 |
| 4b: GREEN with fix | `ctest -R '^ReversibleMutationTransactionsTest$' --output-on-failure > logs/test-5-green4b.log` | 0 |
| Python syntax | `python3 -m py_compile tests/control-wasm-device.py` | 0 |
| Gates (1st, new file untracked so the ls-files recipes cannot derive it) | `python3 feature_check.py <worktree> > logs/gates-1.log` | 1 |
| Stage explicit paths, re-run gates | `python3 feature_check.py <worktree> > logs/gates-2.log` | 0 (8 PASS) |

## Self-check

Answers to submit_check.py's ASK items (submit-1.log: RESULT PASS, six "?" items):

- RED/GREEN exit codes: without the product change `ctest -R
  '^ReversibleMutationTransactionsTest$'` EXIT=8 (logs/test-1-red.log and, after the 4b
  revert, logs/test-4-red4b.log: `inverse.op` `""`, `before` `QJsonObject()`); with it
  EXIT=0 (logs/test-2-green.log, logs/test-5-green4b.log). Builds EXIT=0 throughout
  (logs/build-4.log RED build, logs/build-5-green.log / build-8-green4b.log GREEN builds).
- Deterministic: the test drives the commands synchronously through
  `ControlRegistry::invoke` and reads `control.transactions` synchronously; there is no
  sleep, timer or thread in it (no `qWait`/`QTest::qSleep` — verified in the file).
  Video fixtures are generated by `videotest::makeClip` into a `QTemporaryDir`; offsets and
  ids are asserted from the replies and `video.get_state`, never from wall-clock values.
- Complete at the cause: in ControlCommandsVideo.cpp every `recordClips` call site (5:
  attach, clip_add, clip_remove, detach, set_offset) now captures `clipsBefore()` and
  attaches the payload on a real change; the synchronous extract_audio attaches its own.
  The background extract sends a bare ack (no step exists yet — ControlRegistry.cpp:338
  would otherwise force a record), and `landExtracted` still records its one step when the
  decode lands. In ControlCommandsW3Engine.cpp the read-only sibling `mixer.post_inserts`
  writes nothing and correctly carries no payload. In ControlCommandsWasmEdit.cpp the
  siblings load/unload/set_param already carried payloads (lines 160, 181, 225) and
  device_load now matches, with the journal inverse its `true_inverse` row declares.
  The automation.* siblings named by submit_check live in other files this cluster did not
  change; the reads among them (`automation.get_state`, `automation.ramp_get`,
  `automation.last_touched`) are `NotMutating` rows (ControlReversibilityTablePassive.cpp,
  ControlReversibilityTableAutomationRamp.cpp, ControlReversibilityTableArranger.cpp) and
  owe no transaction, and `automation.mode_set` is the documented irreversible row
  (include/ControlReversibility.h:543). `automation.latency_compensation`, the one
  automation.* command in a changed file, is fixed above.
- No collateral damage: the wire reply is unchanged (`finishResult` strips
  `__transaction`, src/core/ControlSchema.cpp:245), nothing persisted changed (the
  before-state lives only in the registry's in-memory transaction records, bounded by the
  existing MaxTransactionRecords/MaxTransactionBytes caps), and no limit or check was
  added. Old projects load as before: VideoClipsTest's save/reopen and legacy
  single-`<video>` cases and W3EngineTest's save cases all pass in the family run
  (logs/test-3-family.log, EXIT=0, 5/5).
- ALREADY-FIXED / FALSE-POSITIVE does not apply: the verdict is FIXED on the RED evidence
  above.
- Realtime/undo: no audio-thread code touched (all three files are control-thread command
  handlers); each handler still records exactly the one undo step it recorded before —
  the payload only describes it.
