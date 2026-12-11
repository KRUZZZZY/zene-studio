FIXED

# cluster new-p18-16-port: Port: Relink can write a project larger than its own reader accepts

## Verdict: REAL (fixed)

The relink engine re-serialised and wrote the rewritten project with no size
check at all, while its own reader refuses the same project at
`MaxProjectAssetDocumentBytes` (256 MiB, `include/ControlProjectAssets.h:185`):

- on-disk size: `storedSizeWithinCap`, `src/core/ControlProjectAssetsDocument.cpp:62`,
  and again while reading, `readBoundedBody`, `:74`;
- for a `.mmpz`, the declared expanded size, `:104`, and the inflated size
  actually produced, `refuseOverCap`, `:172`.

The writer (`src/core/ControlProjectAssetsRelink.cpp`, pre-fix lines 211-216)
did `serialiseDocument`, `qCompress` for `.mmpz`, and wrote the result. Two
ordinary effects push a readable input over the cap on rewrite: the
serialiser pretty-prints (`QDomDocument::save(stream, 2)`), so a compact
near-cap document grows by its indent, and the stored path written in place
of each matched raw can be wider than the raw (a short `gone.wav` becoming a
long absolute/`local:` path, once per replaced reference). The result was a
project file that `project.missing_assets` / `project.hash_assets` /
`project.relink` themselves then refused to read.

## Fix

In `controlRelinkProjectAsset` (`src/core/ControlProjectAssetsRelink.cpp`),
after re-serialising and before any write (dry runs included, so a preview
never promises an unreadable result):

- the expanded XML is refused when `> MaxProjectAssetDocumentBytes` (line 233);
- for a `.mmpz`, the compressed bytes are refused when
  `> MaxProjectAssetDocumentBytes` (line 248) - the two sizes the reader
  measures, in the reader's terms.

The refusal is `ControlErrorKind::Refused` via `refuseRelinkOverCap`
(`:154`), naming the produced size, the limit, and that nothing was written.
The boundary mirrors the reader exactly: reader accepts `<=` cap, writer
refuses `> ` cap, so an exactly-at-cap output is still writable.

Siblings checked: `serialiseDocument` has this one caller. Both commands
that rewrite a project file go through this engine - `project.relink`
(`src/core/ControlCommandsProjectArchive.cpp:397`) and `project.collect_media`
via `collectOne` (`src/core/ControlCommandsCollectMedia.cpp:116`) - so both
inherit the refusal; a refused collect is reported in its existing `failed`
list and that reference's project bytes are untouched. No undo step is
recorded for a refusal: the command layer records the previous-bytes step
only after the engine returns success
(`ControlCommandsProjectArchive.cpp:397-422`). The header contract for
`controlRelinkProjectAsset` states the refusal
(`include/ControlProjectAssets.h:251`).

## Regression test

`relinkRefusesToWriteAProjectItsOwnReaderWouldRefuse`
(`tests/src/core/ControlProjectArchiveTest.cpp:805`, helper
`nearCapCompactProject` at `:340`), engine-level like the existing
`FreezeRegionRepairTest` relink call:

- a compact project of exactly `cap - delta/2` bytes, where `delta` is how
  much wider the stored target path is than the `gone.wav` raw it replaces,
  so the rewritten output is over the cap by construction;
- the premise is asserted first: the reader scans the input fine (both
  `.mmp` and `.mmpz`; for `.mmpz` the fixture compresses to a few hundred
  KiB, so a check of the final file size alone would still write it - only
  the expanded-size refusal catches it);
- real run and dry run both refuse with `Refused`, name the cap and say
  nothing was written, and the project file's sha256 is unchanged;
- positive control: a small project still relinks and rescans with no
  missing assets.

No sleeps, no timing: sizes are constructed exactly. The `.mmpz` half needs
zlib to inflate, the same assumption the existing
`anOversizedProjectIsRefusedBeforeItIsRead` test already states.

## Commands and EXIT codes

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-16-port.r2/logs`.

| Command | Log | EXIT |
|---|---|---|
| `cmake --build build --target ControlProjectArchiveTest -j 4` (RED build) | build-1.log | 0 |
| `ctest -R ControlProjectArchiveTest --output-on-failure` (from `build/tests`, before fix) | test-1-red.log | 8 |
| `cmake --build build --target ControlProjectArchiveTest -j 4` (GREEN build) | build-2.log | 0 |
| `ctest -R ControlProjectArchiveTest --output-on-failure` (with fix) | test-2-green.log | 0 |
| `cmake --build build --target zene -j 4` (header changed; full rebuild) | build-3-zene.log | 0 |
| `cmake --build build --target FreezeRegionRepairTest -j 4` (sibling caller family) | build-4-freeze.log | 0 |
| `ctest -R FreezeRegionRepairTest --output-on-failure` | test-3-freeze.log | 0 |
| `git diff -- src/core/ControlProjectAssetsRelink.cpp include/ControlProjectAssets.h > logs/fix.patch && git apply -R logs/fix.patch` | (shell) | 0 |
| `cmake --build build --target ControlProjectArchiveTest -j 4` (fix reversed) | build-5-reversed.log | 0 |
| `ctest -R ControlProjectArchiveTest --output-on-failure` (without fix: must FAIL) | test-4-red-proof.log | 8 |
| `git apply logs/fix.patch` | (shell) | 0 |
| `cmake --build build --target ControlProjectArchiveTest -j 4` (fix restored) | build-6-restored.log | 0 |
| `ctest -R ControlProjectArchiveTest --output-on-failure` (with fix: must PASS) | test-5-green-proof.log | 0 |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | feature-check.log | 0 |

RED evidence (test-1-red.log and test-4-red-proof.log, identical):
`FAIL! : ControlProjectArchiveTest::relinkRefusesToWriteAProjectItsOwnReaderWouldRefuse()
'!control::controlRelinkProjectAsset(...)' returned FALSE. (relink (dry_run=0)
wrote a project its own reader refuses)` - 28 passed, 1 failed. With the fix
the whole `ControlProjectArchiveTest` family passes (exit 0), as does
`FreezeRegionRepairTest` (exit 0). `feature_check.py` reports PASS on all
eight gates, including complexity and file-length (no new item in the changed
files). One transient: the first foreground `FreezeRegionRepairTest` build
was killed by the shell timeout while queued in the shared build guard
(build-4-freeze.log was empty); it was rerun in the background and completed
EXIT=0 as recorded above.

## Self-check

Answers to the completion check's ASK items, in its order:

1. *Test fails reverted, passes with the fix:* proven twice. Initial RED
   (test-1-red.log) exit 8 and GREEN (test-2-green.log) exit 0; then the
   step-4b cycle - `git apply -R` of the product patch, rebuild, ctest exit 8
   (test-4-red-proof.log, same single failure), `git apply`, rebuild, ctest
   exit 0 (test-5-green-proof.log). Logs: build-5-reversed.log (0),
   build-6-restored.log (0).
2. *Deterministic:* no sleeps, wall-clock, timing or races. The fixture size
   is exact byte arithmetic computed at runtime (`cap - delta/2`, where
   `delta` is the measured stored-path width minus `gone.wav`), the target
   file name is a fixed 180-char name, and the before/after comparison is a
   sha256 of the project file. No test seam was needed.
3. *At the cause, every caller/sibling:* the check sits in
   `controlRelinkProjectAsset`, the single rewrite engine. Its callers are
   `project.relink` (`ControlCommandsProjectArchive.cpp:397`),
   `project.collect_media` through `collectOne`
   (`ControlCommandsCollectMedia.cpp:116`), and the direct engine call in
   `FreezeRegionRepairTest` - all three behave consistently now, and the
   FreezeRegionRepairTest family passes (test-3-freeze.log, exit 0).
   `serialiseDocument` has no other caller (grep over `src/`).
4. *No collateral damage:* the reader is untouched (`git diff` for this
   commit touches only the relink TU, its header doc, the test and this
   report), so old projects and saved data load exactly as before. The new
   check uses the reader's own bound and its own comparison direction
   (refuse `>`, reader accepts `<=`); the only outputs refused are ones the
   reader already refuses, so no legitimate caller can exceed it and lose.
5. *ALREADY-FIXED / FALSE-POSITIVE evidence:* not applicable - the verdict
   is FIXED (REAL), evidenced by the reader bound at
   `include/ControlProjectAssets.h:185` /
   `ControlProjectAssetsDocument.cpp:62,74,104,172` against the pre-fix
   writer at `ControlProjectAssetsRelink.cpp` (pre-fix) lines 211-216, and
   by the RED runs above.

- Realtime/audio thread: untouched. The change is in a file-IO engine called
  on the caller's thread; nothing in process/render paths changed, no new
  allocation, lock, wait or log on any audio path.
- Undo/commands: no control command added or changed. A refusal writes
  nothing and records no undo step (the recorded previous-bytes step is only
  added by the command layer after engine success), so undo history is
  exactly as before for every successful relink/collect.
- Compatibility: the reader is unchanged; old projects read exactly as
  before. The only new refusal is for outputs over
  `MaxProjectAssetDocumentBytes`, which the reader already refused - no
  legitimate caller could depend on writing them. Boundary matches the
  reader (`>` refuses, reader accepts `<=`).
- Registration: no new files; the three changed files were already
  registered, and `feature_check.py` passes fork-sources,
  all-sources-reproduce and the rest (exit 0, feature-check.log).
- Test honesty: the new test fails without the product change (exit 8) and
  passes with it (exit 0), proven both by the initial RED run and by the
  reverse-patch/restore cycle above. No skip added.
- GUI: no `src/gui` change, so no screenshot/harness item applies.
- Transport/recording/undo state files (`Song*`, `*Record*`, `*Undo*`,
  `*Transport*`, `Take*`, `AudioEngine*`): none changed.

## Other findings

- Not audited (outside this finding): whether the separate save path
  (`DataFile::write`, used by `project.save`) can likewise produce a file
  over its load/recovery bound. This job's evidence covers only the relink
  writer, whose `serialiseDocument` is also its only caller-side writer.
