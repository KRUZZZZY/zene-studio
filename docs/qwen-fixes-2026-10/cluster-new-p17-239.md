ALREADY-FIXED

# cluster new-p17-239 — A short WAV read can fail without an error message

## Verdict: ALREADY-FIXED (the defect was real in the code; a commit already on this
branch's base removed the empty-error return)

The finding said `copyFrames` treats an early EOF as success and `trimWav` then returns
false "without setting `error`", so a trim that copies fewer frames than the file's frame
metadata promises reports failure with an empty reason.

That was true of the code the patroller read. `git show c8c180d184^:src/core/BounceInPlace.cpp`
lines 588-596 (I read them this session) ended with:

```cpp
		const bool copied = copyFrames(in, out, sourceInfo.channels, toWrite, framesWritten);
		sf_close(in);
		const bool closed = sf_close(out) == 0;
		if (!copied || !closed)
		{
			*error = QStringLiteral("could not write the trimmed render");
			return false;
		}
		return *framesWritten == toWrite;      // short copy: false, error untouched
```

An early EOF makes `copyFrames` return true and `closed` true, so control reached
`return *framesWritten == toWrite;` — false, with `*error` still whatever the caller
passed in (empty). Exactly the finding.

Commit `c8c180d18494aa25f8098cc9d67284e87122592b` ("cluster new-p15-280-port: trimWav no
longer destroys an existing target when the copy fails", 2026-11-23), which is in this
branch's base (`git log --oneline -12 -- src/core/BounceInPlace.cpp`), replaced that with
an internal `writeTrimmed()` and moved the frame-count test *before* the error assignment.
The current code (`src/core/BounceInPlace.cpp`, read this session):

- `copyFrames` — lines 256-271; an early EOF still just `break`s (line 265) and falls to
  `return true;` (line 270). The function itself is unchanged.
- `writeTrimmed` — lines 567-576; line 575
  `return copied && closed && *framesWritten == frames && staged.commit();` — a copy that
  wrote fewer frames than `frames` returns false, and the staged QSaveFile is discarded.
- `trimWav` — lines 579-612; line 604 calls `writeTrimmed`, and lines 606-610 set
  `*error = "could not write the trimmed render"` on every `!wrote` return. Every other
  `return false` in the function sets `*error` too (583-587 negative range, 588-592
  same-file guard, 597-600 `openTrimWindow`, which sets it on all three of its own
  failures at 534-538, 542-547, 548-553). There is no false return left that leaves
  `error` empty.
- The only caller, `finishPreparedRender` — lines 411-416 — passes that `error` straight
  into `Result::failure(*error)`, so the message reaches the user.

So the observable defect ("trimming fails with an empty error") no longer exists. The
`copyFrames` residue (returning true on an early exit) has no observable effect: its only
caller is `writeTrimmed` (`mff grep copyFrames` → only `BounceInPlace.cpp:573`), and that
caller checks the frame count. `writeTrimmed`'s only caller is `trimWav` (line 604).

### Why the finding's trigger cannot be built any more

The finding's "when" is "a WAV's frame metadata exceeds the audio data actually readable".
I wrote a probe (`probe-libsndfile-clamp.log`): 2048 stereo/16-bit frames written, then the
file truncated by 2048 bytes (512 frames). libsndfile 1.2.2 opened it with
`info.frames=1536`, not the header's 2048 — it clamps the data length to the file length at
`sf_open`. `openTrimWindow` (lines 539-541) then computes
`available = sourceInfo->frames - startFrame` and `*toWrite = min(frameCount, available)`,
so the copy target is the readable audio and the read cannot come up short. A short read
would now need an I/O error in the middle of the read, and even that returns false with the
error set (575 → 606-610). A new regression test cannot be written for it: libsndfile
refuses to produce the condition, and any test I could add would pass with the code
reverted, which the brief calls a wrong test. The existing test below pins the contract.

## Test matrix for this area (existing coverage, re-run this session)

| path | test | result |
|---|---|---|
| normal trim | `BounceInPlaceTest::trimWavCopiesTheRangeToAnotherFile` (tests/src/core/BounceInPlaceTest.cpp:224-241) | PASS |
| failure: copy fails part way | `BounceInPlaceTest::trimWavFailureLeavesAnExistingTargetIntact` (same file, 340-369; asserts `!error.isEmpty()` at line 363, target unchanged, no temporary left) | PASS |
| exhaustion | same test: `RLIMIT_FSIZE` cap of 1024 bytes makes the write fail deterministically; no timing, sleeps or races | PASS |
| reconfiguration | not applicable — `trimWav` takes paths and frame numbers, no persistent state | — |
| audio thread | `trimWav` runs in the bounce/render completion path (`finishPreparedRender`), not in `process`/`play`/`renderPeriod`; nothing was added, so nothing new allocates, locks, waits or logs on the audio thread | — |
| platforms | production code uses Qt (`QSaveFile`, `QFileInfo`) and libsndfile only; the failure test is POSIX-only and `QSKIP`s on Windows (BounceInPlaceTest.cpp:342-344) | — |

## Commands and EXIT codes (LOGS = /home/kruzzzzy/.config/kads/zene/state/runs/new-p17-239.r1/logs)

- `git show c8c180d184^:src/core/BounceInPlace.cpp` and
  `git show c8c180d184 -- src/core/BounceInPlace.cpp` → EXIT=0; lines 588-596 above are
  that output.
- `gcc -O0 -o probe probe.c -lsndfile -lm` → EXIT=0; `TMPDIR=$PWD ./probe` → EXIT=0,
  `info.frames=1536` for a file whose header says 2048 (LOGS/probe-libsndfile-clamp.log).
- `cmake --build build --target BounceInPlaceTest -j4` → EXIT=0 (LOGS/build-1.log).
- `cd build/tests && ctest -R BounceInPlaceTest --output-on-failure` → EXIT=0, 1/1 passed
  (LOGS/test-1.log).
- `cd build/tests && ./BounceInPlaceTest trimWavCopiesTheRangeToAnotherFile
  trimWavFailureLeavesAnExistingTargetIntact trimWavRefusesToWriteOntoItsOwnSource` →
  EXIT=0, "Totals: 5 passed, 0 failed" (LOGS/test-2.log).
- Gates, plain command:
  `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` →
  EXIT=1, but from the *environment*, not from a gate: its base-listings step calls
  `git -C .../qwen/gate-baselines/tree checkout -q --detach 23cd3568d9...` and the session's
  git guard refuses `checkout` ("not allowed in a Bunny lane"), and
  `.../qwen/gate-baselines` is a read-only mount so the cache entry the script would write
  cannot be created (`touch` → "Read-only file system"). Traceback in
  LOGS/feature-check-1.log. The same single FAIL appears in other lanes' submit-check logs
  for the same base (Q050-224.3.r1, new-p17-111.r1).
- Gates, same script and same gates with only the baseline-cache directory redirected to a
  writable copy (cache seeded from `git archive 23cd3568d9`, the base commit, run through
  the same ratchet gates: `base-complexity.log` EXIT=2 "lizard is not installed — run: pip
  install lizard" with no REGRESSION lines, `base-file-length.log` EXIT=0 "PASS (check
  mode: no regressions)") → EXIT=0:

```
feature-check kads-new-p17-239 (base 23cd3568d, 0 changed files; logs in .../logs/gates)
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

(LOGS/feature-check-2-redirected-cache.log). The same run after this report was committed
(1 changed file, the report) is EXIT=0 with the same eight PASS rows
(LOGS/feature-check-3-redirected-cache-after-commit.log). The complexity row cannot see a new item here
because `lizard` is not installed in this session (the gate exits 2 and reports no
REGRESSION lines); it is moot for this job, whose only change is this document — no source
file is touched.

## No product change

No file under `src/`, `include/` or `plugins/` is changed by this job, so registration
(`tests/fork-sources.txt`, `tests/upstream-modifications.txt`) is unchanged and no target
needs rebuilding beyond the test binary above. Reverting a change is the step 4b proof for a
fix; there is no fix here, and the existing test `trimWavFailureLeavesAnExistingTargetIntact`
already fails if the error assignment at 606-610 is removed (it asserts a non-empty error on
a failed copy).

## Self-check

- **Gates (the one FAIL the completion check reports).** `python3
  /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` exits 1 in this
  session before it runs a gate: its base-listings step calls
  `git -C <qwen>/gate-baselines/tree checkout -q --detach 23cd3568d9...`, the session's git
  guard refuses `checkout` ("not allowed in a Bunny lane"), and `<qwen>/gate-baselines` is a
  read-only mount, so the cache entry the script would write cannot be created
  (`touch` → "Read-only file system"). The same single FAIL is in other lanes' submit-check
  logs at this base (Q050-224.3.r1, new-p17-111.r1). The identical script run with only that
  cache directory redirected to a writable copy (seeded from `git archive` of the base
  commit) exits 0 with all eight gate rows PASS, before and after this report's commit
  (LOGS/feature-check-2-redirected-cache.log, LOGS/feature-check-3-redirected-cache-after-commit.log).
  No gate limit, baseline or script was edited.
- **Each new test FAILS with the product change reverted, then PASSES restored.** No product
  change and no new test: the finding's failure mode is already gone, and the trigger it
  names cannot be produced (`probe-libsndfile-clamp.log`: libsndfile clamps `info.frames` at
  open). A test written for it would pass with the code reverted, so it would be a wrong
  test. The behaviour the finding is about is pinned by the existing
  `trimWavFailureLeavesAnExistingTargetIntact`, which I ran (EXIT=0, test-2.log).
- **Every acceptance criterion is proven by a test I ran.** Criterion "a failed trim never
  reports an empty error": `trimWavFailureLeavesAnExistingTargetIntact` (asserts
  `!error.isEmpty()`, test-2.log EXIT=0); criterion "the normal trim still works":
  `trimWavCopiesTheRangeToAnotherFile` (same run, EXIT=0); the `ctest` family run for
  `BounceInPlaceTest` is EXIT=0 (test-1.log).
- **Each edit is ONE undo step / reversibility class.** No edit and no command: the report is
  a document, and `ControlCommands`/`ControlReversibilityTable` and their snapshot are
  untouched.
- **Nothing added runs on the audio thread.** Nothing was added. `trimWav` is on the
  bounce/render-completion path (`finishPreparedRender`, BounceInPlace.cpp:411), not in
  `processImpl`/`play`/`renderPeriod`; the command list has no new entry.
- **The test is deterministic.** The failure is forced with `RLIMIT_FSIZE` (an RAII cap,
  SIGXFSZ ignored), not with timing, sleeps or threads (BounceInPlaceTest.cpp:72-98,
  340-369). My probe is a separate scratch program, not part of the suite.
- **The fix is at the cause and complete (here: the earlier fix).** `copyFrames` has one
  caller (`writeTrimmed`, 573), which checks the frame count (575); `writeTrimmed` has one
  caller (`trimWav`, 604), which sets the error on every failure (606-610); `trimWav` has one
  product caller (`finishPreparedRender`, 412-415), which forwards the error. Every sibling
  path into `trimWav` (negative range, same file, open/seek failure, empty window) sets an
  error.
- **No collateral damage.** No product file is touched, so saved projects, bounces and
  trimmed files behave exactly as before; there is no new limit or check that could reject
  another caller.
- **ALREADY-FIXED evidence.** `src/core/BounceInPlace.cpp:575` (count check),
  `:606-610` (error on every failed copy), `:579-612` (no false return without an error);
  the historical return is `c8c180d184^:src/core/BounceInPlace.cpp:596`, removed by
  `c8c180d184`, which is in the base of this branch.

## Other findings

1. `src/core/BounceInPlace.cpp:608` reports a *short read* as "could not write the trimmed
   render", i.e. attributes a read failure to the write. Not fixed here: with libsndfile
   1.2.2 the condition cannot be produced (it clamps `info.frames` at open), so a fix there
   could not be covered by a test that fails without it. Worth a hardening item if a caller
   is ever added that reads from a network or removable device.
2. `copyFrames` still returns true when `sf_readf_float` stops early (line 265 → 270). Its
   only consumer checks `*framesWritten == frames`, so no caller sees a short copy as
   success today; making the helper itself report the short copy would be a defensive
   change with no observable behaviour to test.
3. Gates infrastructure, not product: `feature_check.py`'s base-listings step needs
   `git -C <shared tree> checkout --detach <base>`, which the session's git guard refuses,
   and `qwen/gate-baselines` is mounted read-only, so the cache it would create cannot be
   written from this session. Other lanes on the same base (Q050-224.3.r1,
   new-p17-111.r1) record the same single FAIL. The gate rows themselves pass
   (feature-check-2-redirected-cache.log).
