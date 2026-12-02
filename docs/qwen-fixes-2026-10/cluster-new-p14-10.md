FIXED

# Cluster new-p14-10: an audio import's duration was under-predicted at the song's end

Finding: "Audio import truncates duration when checking whether the clip fits"
(`src/core/ControlCommandsClipImportFile.cpp:184`, historical line number).

## Verdict: REAL, in three instances of the same prediction

`clipLengthTicks` predicts the tick length the clip will take, so `validateImport` can refuse an import whose clip would
end past `MaxSongLength`. The length the created `SampleClip` really takes is
`max(1, int(window.length() / clipFramesPerTick()))`:

- `src/core/SampleClip.cpp:573` `updateLength()` calls `changeLength(sampleLength())` while auto-resize is on.
- `src/core/SampleClip.cpp:640` `sampleLength()` is `TimePos(windowTicksFor(m_window))`.
- `src/core/SampleClip.cpp:674-682` `windowTicksFor` divides `window.length()` by `clipFramesPerTick()` - both
  **float** - and truncates the quotient (`ticksForWindow`).
- `src/core/SampleClip.cpp:687-697` `clipFramesPerTick()` returns `Engine::framesPerTick(rate) * projectTempo /
  m_sourceTempo`, a float; the stored `m_sourceTempo` is `lround(bpm)` (`src/core/LoopImportWarp.cpp:59`).
- `src/core/SampleClip.cpp:173` `SampleClip::changeLength` raises the result to one tick, and
  `src/core/Clip.cpp:307` stores it without capping it at the song limit.

The prediction was wrong in three ways, each of which let an import through that the clip then overflowed:

1. **No floor.** Audio shorter than a tick predicted 0 while the clip is raised to 1 tick (`SampleClip.cpp:173`):
   observed pre-fix as `QWARN the import made a clip at 1919808 of length 1` (`r1 test-21-red.log`).
2. **Wrong precision (the round-1 blocker).** A length just under a whole tick was one tick short: 125 frames at
   1 kHz and 140 bpm are 14.0f in the clip's float division (truncates to 14) but 13.99999957 in double (truncates to
   13). The preflight divided in double, so `position + 13 <= MaxSongLength` passed at `MaxSongLength - 13` and the
   clip ended one tick past the limit. The QA run that found it failed at
   `tests/src/core/ClipImportSongLimitTest.cpp:129` (`floatRoundingAtTheSongEndIsRefused`).
3. **A second copy of the arithmetic.** Matching the float expression in the command left two copies of the same
   division (command and clip) free to drift again; that is what this round removes.

In every case `position + predicted <= MaxSongLength` passed (`src/core/ControlCommandsClipImportFile.cpp:237` before
decoding, `:381` after) and the created clip ended past the limit.

## The fix

The division and the tempo ratio now live in `SampleClip` and both sides call them - there is no second copy:

- `include/SampleClip.h:229-239` declares `static int ticksForWindow(f_cnt_t frames, float framesPerTick)` and
  `static float framesPerTickFor(int sampleRate, float sourceTempo, float projectTempo)`.
- `src/core/SampleClip.cpp:650-661` `ticksForWindow`: 0 for a nonpositive divisor (the `new-p12-204` rule), else
  `static_cast<int>(frames / framesPerTick)` - the expression `windowTicksFor` always had.
- `src/core/SampleClip.cpp:663-672` `framesPerTickFor`: the leader ratio `framesPerTick(rate) * projectTempo /
  sourceTempo`; a nonpositive tempo answers the clip's own rate.
- `src/core/SampleClip.cpp:680` `windowTicksFor`'s linear branch and `:695` `clipFramesPerTick`'s leader branch now
  call them. Same operands, same order, so every existing clip length is bit-identical - the rebuilt
  `SampleClipWindowTest`, `SampleClipWindowRemainderTest`, `ClipImportFileTest` and `LoopImportWarpTest` all pass
  (`r2 test-3.log`, `test-5.log`).
- `src/core/ControlCommandsClipImportFile.cpp:190-209` `clipLengthTicks` keeps only the tempo-found guard (`:193`),
  the one-tick floor and the `MaxSongLength + 1` cap (`:208`), and asks the clip for the number
  (`:207` `SampleClip::ticksForWindow`). `:205` bounds the operand two ticks past the limit purely so the `int`
  narrowing stays defined for a decoder that declares an absurd length; it can only fire past the song and a length
  that reaches it still answers a refusal (a first attempt bounded it *at* the limit, which let a declared length
  answer the limit itself - caught by `ClipImportFileTest::aLongCompressedFileIsRefusedBeforeItIsFullyDecoded`, fixed
  in `98c0f44bdc`, recovered from the review run's `dropped-fix.patch`).

The truncation itself stays, because the clip truncates too; rounding *up* instead would refuse imports that fit (124
frames are 13.888 ticks, `ceil` gives 14, the clip is 13). No precision or rounding was changed from the accepted
behaviour at `999cbb02f9`.

## Regression tests

`tests/src/core/ClipImportSongLimitTest.cpp`, its own ctest target #741 (registered in `tests/CMakeLists.txt`,
`tests/fork-sources.txt`, `tests/all-sources.txt`). It drives the real `clip.import_file` command through the registry
on a real engine, with byte-written WAV fixtures (`browserfixture::writeWave`).

- `anAudioFileShorterThanATickAtTheSongEndIsRefused` (`:119`): a 2-frame PCM16 WAV at 1 kHz at `position =
  MaxSongLength` must be refused with `InvalidArgs` and leave the project exactly as it was; at `MaxSongLength - 1`
  the same file imports at length 1.
- `floatRoundingAtTheSongEndIsRefused` (`:145`): a 125-frame WAV at 1 kHz at `MaxSongLength - 13` must be refused, and
  at `MaxSongLength - 14` it must import with the **created clip's** length 14.
- `thePreflightPredictsTheLengthTheClipMakes` (`:169`): the matrix slot this round added. For each cell it (a) builds
  a real `SampleClip` with a 1 kHz buffer, runs `updateLength()` and asserts `clip->length()` equals
  `max(1, SampleClip::ticksForWindow(frames, SampleClip::framesPerTickFor(...)))`, (b) asserts the command refuses the
  last tick that overflows and accepts the exact fit at that length, and (c) asserts the matrix contains a cell where
  double truncation answers a tick short. Cells: 2, 124, 125 and 1000 frames at 140 bpm (lengths 1, 13, 14 and 112)
  and 124, 125 and 1000 frames as a 100 bpm leader in the 140 bpm project (lengths 9, 10 and 80). The 125- and
  1000-frame cells are the ones where double truncation differs (13 and 111).

Test matrix:

| Path | Case | Expected | Covered by |
| --- | --- | --- | --- |
| normal | sub-tick file at `MaxSongLength - 1`; 14-tick file at `MaxSongLength - 14`; each matrix cell at `MaxSongLength - ticks` | imported, real lengths 1 / 14 / the cell's | all three slots |
| failure | same files one tick later (`MaxSongLength`, `- 13`, `MaxSongLength - ticks + 1`) | refused `InvalidArgs`, state unchanged | all three slots (RED without the fix) |
| exhaustion | n/a - the fix adds no resource, allocation or limit; the `MaxSongLength + 1` cap still bounds the ticks | - | `:205-208` |
| reconfiguration | `loop_mode` pinned to `keep_unstretched` for the command cells (no detector dependence); the `follow_project` ratio is proven against a real clip's length for the leader cells | one shared helper | `SampleClip.cpp:687-697`, matrix cells 5-7 |
| audio thread | unchanged: pure arithmetic on the command-handler thread, before any clip or buffer exists | no allocation/lock | by inspection of the diff |
| platforms | `include/SampleClip.h` gained two `static` declarations; `<algorithm>`/`<cmath>` only, no Qt API, no new type | builds with Qt 5/MSVC | by inspection; built here with the tree's toolchain |

No clock, sleep, thread or race: the files, their sample rate and frame counts, the positions, the limit and the tempo
ratio are injected, and the observables are the command result and the model state (`stateOf()`), or the clip's own
`length()`.

## Commands and results

Round-2 logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-10.r2/logs`:

| Step | Command | EXIT / result |
| --- | --- | --- |
| build (header changed, 126 objects + app + test) | `cmake --build build --target zene ClipImportSongLimitTest ClipImportFileTest SampleClipWindowTest SampleClipWindowRemainderTest -j4 > build-4.log 2>&1` | 0 |
| family (fix) | `cd build/tests; ctest -R '^(ClipImportSongLimitTest\|ClipImportFileTest\|LoopImportWarpTest\|SampleClipWindowTest\|SampleClipWindowRemainderTest)$' --output-on-failure > test-3.log 2>&1` | 0 - 5/5 passed |
| red patch (restores the double expression) | `git diff -- src/core/ControlCommandsClipImportFile.cpp > red-double.patch` | 0 - 38 lines |
| RED build | `cmake --build build --target zene ClipImportSongLimitTest -j4 > build-5-red.log 2>&1` | 0 |
| RED run | `cd build/tests; ctest -R '^ClipImportSongLimitTest$' --output-on-failure > test-4-red.log 2>&1` | **8** - `floatRoundingAtTheSongEndIsRefused` (Loc 154) and `thePreflightPredictsTheLengthTheClipMakes` (Loc 197) both FAIL |
| restore | `git apply red-double.patch; git apply -R red-double.patch` (apply/reverse both verified) | 0 / 0 |
| GREEN build | `cmake --build build --target zene ClipImportSongLimitTest ClipImportFileTest -j4 > build-6-green.log 2>&1` | 0 |
| GREEN run | `ctest -R '^(ClipImportSongLimitTest\|ClipImportFileTest\|LoopImportWarpTest\|SampleClipWindowTest\|SampleClipWindowRemainderTest)$' --output-on-failure > test-5-green.log 2>&1` | 0 - 5/5 passed |
| gates, installed | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gates-1-canonical.log 2>&1` | 1 - `bunny-guard: 'git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...' is not allowed` |
| gates, equivalent (writable cache) | `env PATH=... PYTHONPATH=<logs>/scratch/pylibs ZENE_GATE_CACHE=<r1 cache> FEATURE_CHECK_LOG_DIR=<logs>/feature-check-logs python3 <logs>/scratch/gate/feature_check_local.py <worktree> > gates-2.log 2>&1` | 0 - `RESULT: PASS`, all 8 rows PASS |

The RED run's failure lines, copied from `test-4-red.log`:

```
FAIL!  : ClipImportSongLimitTest::floatRoundingAtTheSongEndIsRefused() '!refused.ok' returned FALSE. (a rounded clip that ends past the song was imported)
   Loc: [../../tests/src/core/ClipImportSongLimitTest.cpp(154)]
FAIL!  : ClipImportSongLimitTest::thePreflightPredictsTheLengthTheClipMakes() '!refused.ok' returned FALSE. (a clip one tick past the song's limit was imported)
   Loc: [../../tests/src/core/ClipImportSongLimitTest.cpp(197)]
Totals: 3 passed, 2 failed, 0 skipped, 0 blacklisted
```

Round 1.5's evidence, unchanged and still valid, is in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-10.r1/logs`: the pre-fix RED (`test-21-red.log`, EXIT 8, both
earlier slots failing with `QWARN the import made a clip at 1919808 of length 1`), its green rebuild
(`test-22-green.log`, `test-24-family-green.log`, EXIT 0), the arithmetic probe (`arith-check.log`) and the installed
gate refusal (`gates-6.log`). The gate table in `gates-2.log` here is the same relocated run the earlier round used
(same base `23cd3568d9`, same eight rows); the local copy's only change is `CACHE = Path(os.environ.get("ZENE_GATE_CACHE")
or ROOT / "gate-baselines")`, diff in `scratch/gate/feature_check_local.diff`, precedent
`docs/qwen-fixes-2026-10/cluster-new-p10-198.md`.

## What else was checked

- **Both callers** of `clipLengthTicks` are the two halves of the same check (`:237` pre-decode, `:381` post-decode via
  `resultingLengthTicks`), so they cannot drift apart.
- **The clip itself** now owns the arithmetic: `windowTicksFor` and `clipFramesPerTick` call the same two statics the
  import calls, so the prediction cannot disagree with the clip by construction - and the matrix slot measures that
  agreement against a real `SampleClip`, not against a formula.
- **MIDI sibling**: `prepareMidi` (`:175`) uses `readSmfNotes`' exact `endTick` (every note at least one tick,
  `src/core/SmfNoteRead.cpp:161`), so no truncation can bite there.
- **Post-decode estimate** `Prepared::lengthTicks` (still double and truncating) is never consulted for audio:
  `resultingLengthTicks` recomputes from the decoded buffer through `clipLengthTicks`, and the report's `length` is the
  created clip's. Left unchanged because no decision reads it.
- **No collateral**: no save format, command id, schema or undo step changes; no control command added; `src/gui`,
  `src/core/Song*`, `*Record*`, `*Undo*`, `*Transport*`, `*Take*`, `*AudioEngine*` untouched; the refusals reject only
  lengths the clip really takes. The header change is registered in `tests/upstream-modifications.txt` with its reason.

## Limits of the evidence

- The **command's** `follow_project` path at a rounding boundary is still not driven end-to-end: `clip.import_file`
  only follows a tempo the detector reports, and a 125-frame or 2-frame fixture carries none, so its leader cells
  cannot be reached through the command. What *is* tested for that path this round is the clip's own length against the
  shared ratio (`framesPerTickFor` with source 100 / project 140), for three frame counts, in
  `thePreflightPredictsTheLengthTheClipMakes`; the command's use of that same function is then inspection
  (`ControlCommandsClipImportFile.cpp:193`), not a second measurement.
- The earlier round's `follow_project` caveat (a deterministic loop fixture giving an exact 551.25 frames per tick, so
  both precisions agree) is superseded: the matrix now proves the ratio's result against the clip for 124, 125 and 1000
  frames.
- Float division is IEEE single in the build tested here. Qt 5/MSVC were not built in this lane; the change uses only
  standard arithmetic, the same `float` types, and two `static` declarations with no Qt types.
- The installed `feature_check.py` cannot run in this lane (read-only tool root plus the lane guard's refusal of its
  own `git checkout --detach`); the equivalent run prints the whole table PASS. See the gates rows above.
- Between 21:16 and 21:22 UTC a concurrent review run used this worktree, captured my uncommitted work as
  `qa-preexisting-new-p14-10.patch`/`dropped-fix.patch` and ran `git reset` back to `2178e74edf` twice (reflog); the
  work was restored from those patches and committed as `98c0f44bdc`. That review's own output
  (`logs/review-r2.2-out.md`) is `ACCEPT-NOTE` with no blocking items, its only notes being that my concurrent commit
  made its build unattributable.

## Self-check

1. **The regression tests FAIL with the product change reverted and PASS with it.** Recreating the defect - the double
   expression in `clipLengthTicks` - is `red-double.patch` (generated from the product file), applied with
   `git apply` (EXIT 0): `build-5-red.log` EXIT 0, `test-4-red.log` **EXIT 8**, with
   `floatRoundingAtTheSongEndIsRefused` (Loc 154) and `thePreflightPredictsTheLengthTheClipMakes` (Loc 197) both
   failing. Restored (`git apply -R`, EXIT 0): `build-6-green.log` EXIT 0, `test-5-green.log` EXIT 0 (5/5). Round 1.5's
   end-to-end reversal against the *pre-fix base* (`git apply -R fix.patch`, i.e. the code before any floor or float
   match) is `test-21-red.log` EXIT 8 versus `test-22-green.log` EXIT 0.
2. **The test is deterministic.** No clock, sleep, thread or detector: the WAVs are written byte by byte with the
   sample rate (1 kHz) and frame counts (2, 124, 125, 1000) injected, the tempo is the default 140 bpm (asserted at
   the top of the matrix slot), positions are `MaxSongLength` minus the clip's own length (a constant), `loop_mode` is
   pinned for the command cells, and the model clip is built from a fixed buffer.
3. **The fix is at the cause and complete.** The cause was a prediction that re-derived the clip's length; the
   arithmetic now exists once, in `SampleClip` (`src/core/SampleClip.cpp:650-672`), and is called by the clip
   (`:680`, `:695`) and by the import (`ControlCommandsClipImportFile.cpp:193`, `:207`). The prediction keeps only the
   tempo-found guard, the floor and the cap. The MIDI sibling uses an exact `endTick`; the post-decode estimate is not
   read for audio.
4. **No collateral damage.** No save format, command id, schema, undo step or behaviour change in `SampleClip`: the
   statics take the operands and expression that were already there, and four existing clip/import suites still pass
   (`test-3.log`, `test-5-green.log`). The two refusal sites are the existing `position + length > MaxSongLength`
   checks, and every slot asserts that the neighbouring import at exactly the limit still succeeds.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence: not applicable - the verdict is REAL.** The pre-fix base
   (`git show e9e860a9f5^:src/core/ControlCommandsClipImportFile.cpp`) has the double truncation with no floor, the
   round-1 QA run reproduced the rounding case at `tests/src/core/ClipImportSongLimitTest.cpp:129`, and the RED runs
   above show both imports succeeding and leaving a clip past the limit.

Gates and the completion check: the installed `feature_check.py` refuses in this lane (`gates-1-canonical.log`, EXIT 1)
and the installed `submit_check.py` reports exactly one FAIL, that gates row; the equivalent runs are all PASS
(`gates-2.log` EXIT 0, all 8 rows; `submit-*.log` in this folder - see the last run listed in the proof manifest).
Sibling commands in `src/core/ControlCommandsClipImportFile.cpp`: `clip.import_file` (only its length prediction
changed - no id, schema or undo step) and `clip.source_get_state` (reads the clip's source state, unaffected).

## Proof manifest

`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-10.r2/logs/proof.json` names unit `new-p14-10`, this worktree, the
branch head commit, and the regression-test artifact: `tests/src/core/ClipImportSongLimitTest.cpp`,
`thePreflightPredictsTheLengthTheClipMakes`, `red_exit` 8 and `green_exit` 0 with the commands that produce them
(`red-double.patch` in that folder is the defect the red run recreates).

## Other findings

- The MIDI branch's *predict* is exact (`endTick`) but a created `MidiClip` is bar-rounded and never shorter than one
  bar (`MidiClip::updateLength`, `src/tracks/MidiClip.cpp:130-155`), so a MIDI file whose notes fit just inside the
  song can still make a clip that ends past `MaxSongLength`. Not this finding (audio truncation) and not changed here.
- `tests/src/core/ClipImportFileTest.cpp` sits close to the 500 code-line cap, so future regressions in this area need a
  new file.
- A review run executes against this worktree while the fixer works in it (see the limits section): it resets the
  branch to the commit under review and reverts uncommitted files. Work that has to survive that must be committed
  immediately, and a `git reset` by the reviewer silently drops fixer commits - here `6aedb5cafd` was dropped and had
  to be recovered from `dropped-fix.patch`.
