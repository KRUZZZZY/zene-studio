FIXED

# cluster new-p18-16-port: Port: Relink can write a project larger than its own reader accepts

## Verdict: REAL (fixed, round 2)

Round 1 (commit c8f9ca2d15) refused over-cap rewrites against the hard
256 MiB constant with a 256 MiB fixture. This round ports 98e7137's test
seam properly, as the review checkpoint directs, so the boundary is tested
with small fixtures and reader and writer provably measure the same cap.

The relink writer re-serialises compact XML pretty-printed and swaps in a
wider stored path, so a readable just-under-cap input rewrote to a
just-over-cap output that `readProjectDocument`
(`src/core/ControlProjectAssetsDocument.cpp`) itself refuses: on-disk size
(`storedSizeWithinCap`), bytes read (`readBoundedBody`), for a `.mmpz` the
declared expanded size (`readBoundedCompressed`) and the inflated size
(`refuseOverCap` / `inflateWithinCap`).

## Fix

- `documentSizeCap()` declared in `src/core/ControlProjectAssetsShared.h:118`,
  defined in `src/core/ControlProjectAssetsDocument.cpp:59`. It defaults to
  `MaxProjectAssetDocumentBytes` (`include/ControlProjectAssets.h:185`,
  256 MiB) and is lowered only under `LMMS_TESTING` by
  `ZENE_TEST_PROJECT_ASSET_DOCUMENT_BYTES` (read per call, > 0 only) - the
  same seam style as `totalHashBudget()` in
  `src/core/ControlProjectAssets.cpp:409-417`.
- Every reader measurement now uses it: `storedSizeWithinCap` (:76),
  `readBoundedBody` (:90, room and post-check), `readBoundedCompressed`
  (:124, declared size), `refuseOverCap` (:191), `zlibAvailable` (:208),
  `inflateWithinCap` (:220, the inflate cap).
- The relink writer (`src/core/ControlProjectAssetsRelink.cpp`) uses the
  same cap for BOTH sizes it produces: expanded XML refused at `> cap`
  (:235-243), and for a `.mmpz` the `qCompress` stored bytes refused at
  `> cap` (:252-258). Refusal is `Refused` via `refuseRelinkOverCap`
  (:154), which clears `out->bytes`/`out->sha256` (:158-159) so no refusal
  hands back a document, and names produced size, aspect, limit and that
  nothing was written. Dry runs are refused too (check precedes
  `commitRelink`). Header contract updated:
  `include/ControlProjectAssets.h:251-258`.
- Boundary mirrors the reader exactly: reader accepts `<= cap`, writer
  refuses `> cap`.
- The PK/v2-container refusal is untouched
  (`ControlProjectAssetsDocument.cpp:285-296`; no diff in that block).
- Siblings: both project-rewriting commands go through
  `controlRelinkProjectAsset` - `project.relink`
  (`src/core/ControlCommandsProjectArchive.cpp:397`, records its undo step
  only after engine success) and `project.collect_media` via `collectOne`
  (`src/core/ControlCommandsCollectMedia.cpp:120`, failure lands in its
  `failed` list). No other caller of `serialiseDocument`.

## Regression tests

All in `tests/src/core/ControlProjectArchiveTest.cpp`, using the existing
`ScopedTestEnv` (:279) and small fixtures; sizes the rewrite would produce
are measured by a dry run at the default cap (`measureRewrite`, :392),
never hardcoded. Helpers: `paddingBytes` (:344), `compactProjectOfSize`
(:371), `writeLongTarget` (:414).

1. `relinkAtTheDocumentCapIsWrittenAndRescans` (:926): `.mmp`,
   serialised == cap is written, file size == cap, rescans with
   `missingCount() == 0` under the same lowered cap.
   `relinkOverTheDocumentCapIsRefusedForMmp` (:957): serialised == cap + 1
   refused, real and dry-run (checkpoint 4), `Refused`, message names the
   cap and "not written", `out->bytes`/`out->sha256` empty, project sha256
   unchanged; premise (reader accepts the input under the lowered cap)
   asserted by scan first.
2. `relinkOverTheDocumentCapIsRefusedForMmpzExpanded` (:1003): `.mmpz`
   expanded == cap + 1 with stored < cap/2 (premise asserted), refused
   naming the expanded size, out cleared, sha256 unchanged.
3. `relinkIncompressibleMmpzOverTheStoredCapIsRefused` (:1050):
   expanded == cap, stored > cap (premise asserted), refused naming the
   stored size. The expanded size here is ~650 bytes, not ~4 KiB, on
   purpose and measured: at 3900 bytes the best stored-minus-expanded over
   300 random valid-UTF-8 class-weight trials was -103 bytes (deflate
   Huffman always wins at that size for valid XML text), while at
   500-1000 bytes it is +15 (stored blocks) - see
   `logs/case3-size-search.log`. The pad is a deterministic LCG mix of
   1/2/3/4-byte UTF-8 (`paddingBytes` incompressible mode); the document
   is minimal and the written value short-but-incompressible (engine
   `storedValue`, as `project.collect_media` passes it) so the pad
   dominates the expanded form.
4. Dry-run refusal: asserted in the `.mmp` over-cap slot above (both
   `dryRun=false` and `dryRun=true` refuse, out cleared).
5. `collectMediaRefusalOverTheDocumentCapIsReportedInFailed` (:1099):
   command-level `project.collect_media` under cap = collectedBytes - 1
   answers ok with `copied == 0`, one `failed` entry whose `why` names the
   limit, project sha256 unchanged.
   `relinkRefusalOverTheDocumentCapRecordsNoUndoStep` (:1137):
   command-level `project.relink` refused under the lowered cap; the
   newest transaction is still the prior `transport.set_tempo` edit
   (command and step compared), and one `control.undo` undoes that edit
   and restores the tempo - the refusal recorded no undo step.

No sleeps, wall-clock timing or races: sizes are exact measured byte
counts, the LCG is seeded, and the seam is an env var scoped by
`ScopedTestEnv`.

## Commands and EXIT codes

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-16-port.r2/logs`.
ctest was run only from `build/tests`; no stray `Testing/` at the worktree
root (checked: none present).

| Command | Log | EXIT |
|---|---|---|
| `cmake --build build --target ControlProjectArchiveTest -j4` (RED build, new tests only) | build-7.log | 0 |
| `ctest -R ControlProjectArchiveTest --output-on-failure` (before fix) | test-6-red.log | 8 |
| `cmake --build build --target ControlProjectArchiveTest -j4` (fix + fixture iterations) | build-8.log, build-9.log, build-10.log, build-11.log | 0 |
| `ctest -R ControlProjectArchiveTest --output-on-failure` (intermediate, case-3 premise) | test-7-green.log, test-8-green.log, test-9-green.log | 8 |
| `ctest -R ControlProjectArchiveTest --output-on-failure` (with fix) | test-10-green.log | 0 |
| `git diff -- <4 product files> > logs/fix.patch && git apply -R logs/fix.patch` | (shell) | 0 |
| `cmake --build build --target ControlProjectArchiveTest -j4` (reversed) | build-12-reversed.log | 0 |
| `ctest -R ControlProjectArchiveTest --output-on-failure` (without fix: must FAIL) | test-11-red-proof.log | 8 |
| `git apply logs/fix.patch` | (shell) | 0 |
| `cmake --build build --target ControlProjectArchiveTest -j4` (restored) | build-13-restored.log | 0 |
| `ctest -R ControlProjectArchiveTest --output-on-failure` (with fix: must PASS) | test-12-green-proof.log | 0 |
| `cmake --build build --target zene -j4` (headers changed) | build-14-zene.log | 0 |
| `cmake --build build --target FreezeRegionRepairTest -j4` | build-15-freeze.log | 0 |
| `ctest -R FreezeRegionRepairTest --output-on-failure` | test-13-freeze.log | 0 |
| `python3 <case-3 size search>` | case3-size-search.log | 0 |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | feature-check-2.log | 0 |

RED evidence: test-6-red.log (initial) and test-11-red-proof.log (reverse
patch) each fail the five refusal slots and pass the at-cap positive
control: `relinkOverTheDocumentCapIsRefusedForMmp`,
`relinkOverTheDocumentCapIsRefusedForMmpzExpanded`,
`relinkIncompressibleMmpzOverTheStoredCapIsRefused`,
`collectMediaRefusalOverTheDocumentCapIsReportedInFailed`,
`relinkRefusalOverTheDocumentCapRecordsNoUndoStep`. With the fix the whole
`ControlProjectArchiveTest` family passes (test-10-green.log,
test-12-green-proof.log, EXIT 0), as does `FreezeRegionRepairTest`
(test-13-freeze.log, EXIT 0). `feature_check.py` reports PASS on all eight
gates (feature-check-2.log, EXIT 0).

## Self-check

1. *Test fails reverted, passes with the fix:* proven twice - initial RED
   (test-6-red.log, EXIT 8) then GREEN (test-10-green.log, EXIT 0); and the
   step-4b cycle on the final test code: `git apply -R` of the 4-file
   product patch, rebuild (build-12-reversed.log, 0), ctest EXIT 8
   (test-11-red-proof.log, the same five slots fail), `git apply`, rebuild
   (build-13-restored.log, 0), ctest EXIT 0 (test-12-green-proof.log).
2. *Deterministic:* no sleeps, wall-clock, timing or races. Fixture sizes
   are measured by a dry run at the default cap; the incompressible pad is
   a seeded LCG (`paddingBytes`); before/after is a sha256 comparison.
3. *At the cause, every caller/sibling:* the cap is one function
   (`documentSizeCap`) used by every reader measurement and by the single
   rewrite engine. Callers `project.relink`, `project.collect_media` and
   the `FreezeRegionRepairTest` engine call all behave consistently
   (FreezeRegionRepairTest EXIT 0). `serialiseDocument` has no other
   caller. The PK/v2 refusal block is untouched (diff-checked).
4. *No collateral damage:* in production (no seam env, or not
   `LMMS_TESTING`) `documentSizeCap()` returns
   `MaxProjectAssetDocumentBytes` exactly, so reader behaviour is
   unchanged; the writer refuses only outputs the reader already refused
   (`> cap` vs reader `<= cap`). Old projects load exactly as before.
5. *ALREADY-FIXED / FALSE-POSITIVE evidence:* not applicable - verdict is
   FIXED (REAL), evidenced by RED runs above against the pre-fix writer
   (round-1 writer at hard constant, and this round's seam absent).

- Realtime/audio thread: untouched; file-IO engine on the caller's thread.
- Undo/commands: no control command added or changed. A refusal writes
  nothing and records no undo step (proven by slot 5b); successful
  relink/collect undo is unchanged (existing family tests pass).
- Compatibility: reader unchanged in production; only new refusals are
  outputs over the reader's own cap. Boundary matches the reader.
- Registration: no new files; changed files already registered;
  `feature_check.py` PASS (feature-check-2.log).
- Test honesty: no test weakened, no skip added; case-3 size deviation
  from ~4 KiB is measured and stated above, with a premise assert
  (`measured.stored > cap`) that fails honestly if zlib behaviour differs.
- GUI: no `src/gui` change, no screenshot item applies.
- Transport/recording/undo state files: none changed (the undo slot drives
  `transport.set_tempo` only as the prior-edit witness).

## Other findings

- Not audited (outside this finding): whether the separate save path
  (`DataFile::write`, used by `project.save`) can produce a file over its
  load bound. This job covers only the relink writer.
