ALREADY-FIXED

# Cluster 5074 - a DEFLATE-compressed DAWproject container is refused

The finding points at `src/core/DawProjectZip.cpp:383` (historical) and says the reader
rejects ZIP method 8. That file holds no reader any more: it is 338 lines and is the writer
only. The reader is `src/core/DawProjectZipRead.cpp`, and it reads STORE **and** raw
DEFLATE. The defect was real and was fixed on this branch before this session by
`40104e2369` "feat(importers): DAWproject container reads bounded DEFLATE and lists every
deviation (Q050-001)" (2026-10-09 10:24 +0100, the commit that adds
`src/core/DawProjectZipRead.cpp`). No product change is made in this session; the verdict
rests on code references plus a RED/GREEN run that puts the historical refusal back, fails,
and passes again once it is reverted.

## The decision, with the code

- `src/core/DawProjectZip.cpp:17-20` - the writer's own header: "THE READER IS
  DawProjectZipRead.cpp, and it reads STORE and raw DEFLATE (method 8, the method Bitwig,
  Studio One and Cubase write) under a per-entry and a total size bound".
- `src/core/DawProjectZipRead.cpp:358-361` (`methodReadable`) - method 8 is accepted:
  `if (entry.method == MethodDeflate) { ... if (scan.limits.allowDeflate) { return true; } }`.
  The constant is `:110` `constexpr quint16 MethodDeflate = 8;`.
- `src/core/DawProjectZipRead.cpp:474` (`decode`) - a DEFLATE entry goes through
  `inflateRaw`, i.e. `inflateInit2(&stream, -MAX_WBITS)` (a bare RFC 1951 stream, no zlib
  header), counted chunk by chunk so the declared size is a bound on the bytes produced.
- `include/DawProjectInterchange.h:435` - `bool allowDeflate = true;` is the default of
  `DawProjectZipLimits`.
- `src/core/DawProjectRead.cpp:502` - `readDawProject`, the single reader every DAWproject
  import goes through, calls
  `dawProjectZipReadTolerant(path, &entries, &zip, &zipError, DawProjectZipLimits(), wanted)`:
  the default limits, so DEFLATE is allowed.
- Both entry points reach it: `src/core/ControlCommandsDawProject.cpp:451` (`dawproject.read`)
  and `:520` (`dawproject.import`); the File menu item `Import DAWproject...` runs the
  registered `dawproject.import` command (`src/gui/TrackRenderMenu.cpp:221`). There is no
  second import path.
- The one STORE-only path left is deliberate and documented:
  `src/core/DawProjectZipRead.cpp:608` `limits.allowDeflate = false;  // the .mmpz v2
  container is STORE`, used only by the `.mmpz` v2 container
  (`src/core/ProjectContainer.cpp:321`). `docs/DAWPROJECT-INTERCHANGE.md:127-130` states the
  split: "The writer stores, the reader also inflates. ... The container this build READS may
  be STORE or DEFLATE (method 8)", and `:169` adds that the `.mmpz` v2 container "shares the
  ZIP code but not this contract".

The earlier `SKIPPED-SCOPE` note quoted `docs/DAWPROJECT-INTERCHANGE.md:124` as narrowing the
method to STORE. That text has been replaced: the same document now says the reader accepts
DEFLATE and narrows only the `.mmpz` container (line 127 for the reader, line 169 for the
`.mmpz` split).

## The regression test that proves it

`tests/src/core/DawProjectDeflateImportTest.cpp:321`
`storeAndDeflateImportToTheSameProjectState`, registered in `tests/CMakeLists.txt:1240`
(offscreen environment at `:9113`). It assembles two containers byte by byte with the same
`project.xml` / `metadata.xml` - one STORE, one raw-DEFLATE (`deflated(...)`) - and drives
the real control commands:

- `:330-331` `dawproject.import` of the STORE container succeeds; `:333` its
  `deflated_entry_count` is 0.
- `:336-337` `dawproject.import` of the DEFLATE container **succeeds**; `:338` its
  `deflated_entry_count` is 2.
- `:339` the imported session digest equals the STORE one; `:342-349` no deviations, one
  track, three notes, tempo 133; `:350-351` identical `model_digest`.
- `:354-358` `dawproject.read` returns the same model for both, and the title read out of a
  deflated `metadata.xml` entry.

The test is deterministic: it builds the archives in memory and on disk under a
`QTemporaryDir`, with fixed XML and fixed CRCs. A search of the file for `qWait`, `sleep`,
`QThread`, `QElapsedTimer`, `currentMSecsSinceEpoch` returns 0 matches, so there is no
wall-clock timing, sleep or race in it.

## RED / GREEN, this session

No product code is changed by this cluster, so RED reproduces the finding's scenario with a
temporary mutation: `readDawProject` is made to pass
`DawProjectZipLimits limits; limits.allowDeflate = false;`, i.e. the historical STORE-only
reader. The exact patch is `.../5074.r1/logs/store-only-mutation.patch`.

- RED: `cmake --build build --target DawProjectDeflateImportTest -j4` recompiled
  `src/CMakeFiles/lmmsobjs.dir/core/DawProjectRead.cpp.o` (`build-3-red.log`, EXIT=0), then
  `ctest -R DawProjectDeflateImportTest --output-on-failure` gave EXIT=8 with 4 failures,
  the first at `DawProjectDeflateImportTest.cpp(337)`:
  `entry 'project.xml' is DEFLATE-compressed; this container's reader handles STORE entries
  only` (`test-5-red.log`).
- Reverted with `git apply -R .../store-only-mutation.patch` (EXIT=0);
  `git status --porcelain` then printed nothing.
- GREEN: rebuilt (`build-4-green.log`, EXIT=0, the same object recompiled and the test
  relinked), `ctest -R DawProjectDeflateImportTest --output-on-failure` gave EXIT=0, 1/1
  passed (`test-6-green.log`).

## Commands and exit codes (all logs in `/home/kruzzzzy/.config/kads/zene/state/runs/5074.r1/logs`)

| # | command (working directory) | log | EXIT |
|---|---|---|---|
| 1 | `cmake --build build --target DawProjectDeflateImportTest -j4` (worktree) | `build-1.log` | 0 |
| 2 | `ctest -R DawProjectDeflateImportTest --output-on-failure` (`build/tests`) | `test-1.log` | 0 - 1/1 passed |
| 3 | `./DawProjectDeflateImportTest` (`build/tests`) | `test-2.log` | 0 - `Totals: 14 passed, 0 failed`; the per-slot line `PASS : DawProjectDeflateImportTest::storeAndDeflateImportToTheSameProjectState()` is in it |
| 4 | `cmake --build build --target ProjectContainerTest ProjectContainerEntriesTest ProjectContainerSaveTest DawProjectInterchangeRoundTripTest ProjectContainerSaveAsGuiTest -j4` | `build-2.log` | 0 |
| 5 | `ctest -R "(DawProject\|ProjectContainer)" --output-on-failure` (`build/tests`) before those targets existed | `test-3.log` | 8 - 5 tests `Not Run` (binaries unbuilt), not a code failure |
| 6 | the same `ctest -R "(DawProject\|ProjectContainer)"` after step 4 | `test-4.log` | 0 - 6/6 passed |
| 7 | RED build: `cmake --build build --target DawProjectDeflateImportTest -j4` with the mutation applied | `build-3-red.log` | 0 |
| 8 | RED run: `ctest -R DawProjectDeflateImportTest --output-on-failure` | `test-5-red.log` | 8 - 4 slots failed (see above) |
| 9 | `git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/5074.r1/logs/store-only-mutation.patch` | - | 0, then `git status --porcelain` empty |
| 10 | GREEN build: `cmake --build build --target DawProjectDeflateImportTest -j4` | `build-4-green.log` | 0 |
| 11 | GREEN run: `ctest -R DawProjectDeflateImportTest --output-on-failure` | `test-6-green.log` | 0 |
| 12 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log` | 1 - no table (see Gates) |

## Gates

`feature_check.py` exited 1 without printing a table, on its lazily computed ratchet
baseline, not on a gate:

```
bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2' is not allowed in a Bunny lane
...
subprocess.CalledProcessError: Command '[... 'git', '-C', '.../gate-baselines/tree', 'checkout', '-q', '--detach', '23cd3568d9...']' returned non-zero exit status 97.
GATES_EXIT=1
```

The base is `23cd3568d9a3` (this branch's merge-base with `FIX-BASE` = `050/m0-train-54`,
i.e. the branch tip before this report's commit) and it has no cached
`gate-baselines/23cd...json`. This is the condition documented in the owner's own tool,
`warm_feature_baselines.py:4-8`: "Inside a lane jail that directory is read-only and the
bunny git guard refuses the checkout, so every review whose base was not yet cached got
'feature_check.py exited 1' ... This runs outside the jail (kads-feature-baselines.timer)".
I did not bypass the guard.

I ran the same eight gates individually, exactly as `feature_check.py` invokes them:

| gate | log | EXIT |
|---|---|---|
| `bash tests/fork-sources-gate.sh` | `gate-fork-sources.log` | 0 |
| `bash tests/all-sources-reproduce.sh` | `gate-all-sources.log` | 0 |
| `bash tests/no-upstream-regression-gate.sh` | `gate-no-upstream-regression.log` | 0 |
| `tests/scripted/check-namespace` | `gate-check-namespace.log` | 0 |
| `bash tests/no-tautology-gate.sh` | `gate-no-tautology.log` | 0 |
| `python3 tests/doc-figures-gate.py` | `gate-doc-figures.log` | 0 (`RESULT: PASS`) |
| `bash tests/complexity-gate.sh --check` | `gate-complexity.log` | 2 - `lizard is not installed - run: pip install lizard`; the tool is absent on this machine, so the row could not run. This cluster's diff adds no C++ function (see below), so no complexity item can be new in its files. |
| `bash tests/file-length-gate.sh --check` | `gate-file-length.log` | 0 - `PASS (check mode: no regressions; baseline not written)` |

The commit this report rides on changes one file, `docs/qwen-fixes-2026-10/cluster-5074.md`;
no source, test or list file is touched, so registration (`tests/fork-sources.txt`,
`tests/upstream-modifications.txt`), complexity and file-length have nothing new to judge.

`submit_check.py <worktree> 5074` (`submit-1.log`) then exited 1 with four PASS rows and this
one FAIL:

```
PRE-SUBMIT CHECK for 5074
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-5074.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  FAIL  gates (feature_check.py)
RESULT: FAIL - 1 item(s) to fix before submitting
```

That FAIL is the baseline-cache crash above, not a gate: its detail row is the traceback from
`gates-1.log`, and the eight gates themselves were run one by one (table above) with seven
green and the eighth unable to run for a missing tool. It cannot be cleared from inside the
lane without bypassing the bunny git guard, which I did not do; outside the jail the owner's
`kads-feature-baselines.timer` runs `warm_feature_baselines.py` to fill exactly this cache.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it (exit
   codes).** This cluster makes no product change (ALREADY-FIXED). The equivalent proof is
   the RED/GREEN above: with the reader forced back to STORE-only
   (`store-only-mutation.patch`), `ctest -R DawProjectDeflateImportTest` exits **8** with 4
   failing slots, the first at `DawProjectDeflateImportTest.cpp(337)` naming
   "this container's reader handles STORE entries only" (`test-5-red.log`); with the product
   code reverted (`git apply -R`, EXIT=0, `git status` empty) the same command exits **0**
   (`test-6-green.log`). The test therefore catches exactly the reported bug.
2. **The test is deterministic.** `DawProjectDeflateImportTest.cpp` holds no `qWait`,
   `sleep`, `QThread`, `QElapsedTimer` or `currentMSecsSinceEpoch` (0 matches for a search of
   those five terms). Its fixtures are byte-assembled ZIPs with fixed content, CRCs and a
   fixed DOS timestamp, and it writes them into a `QTemporaryDir`; nothing depends on
   wall-clock time or on another thread.
3. **The fix is at the cause and complete: every caller and sibling checked.** The cause is
   the container reader's method check; it is at `DawProjectZipRead.cpp:358-361`, driven by
   the `allowDeflate` limit. Callers: `dawproject.read`
   (`ControlCommandsDawProject.cpp:451`), `dawproject.import` (`:520`) and the GUI menu item
   that runs `dawproject.import` (`TrackRenderMenu.cpp:221`) all go through the one
   `readDawProject` (`DawProjectRead.cpp:502`), which passes the default limits
   (`include/DawProjectInterchange.h:435`, `allowDeflate = true`). The only sibling that
   deliberately differs is the `.mmpz` v2 container's strict reader
   (`DawProjectZipRead.cpp:604-608`, called from `ProjectContainer.cpp:321`); it stays
   STORE-only by contract (`docs/DAWPROJECT-INTERCHANGE.md:127-130`, `:169`) and is pinned by the
   test's `theStrictReaderStoresOnly` slot, which passes in `test-2.log`.
4. **No collateral damage.** The DAWproject/ProjectContainer family passes 6/6 after its
   binaries were built (`test-4.log`: `ProjectContainerTest`, `ProjectContainerEntriesTest`,
   `ProjectContainerSaveTest`, `DawProjectInterchangeRoundTripTest`,
   `DawProjectDeflateImportTest`, `ProjectContainerSaveAsGuiTest`). Nothing was weakened: no
   source, test, list file or gate was edited; the only committed file is this report.
5. **ALREADY-FIXED evidence.** The code references in "The decision, with the code" above:
   `DawProjectZip.cpp:17-20`, `DawProjectZipRead.cpp:110`, `:358-361`, `:474`,
   `include/DawProjectInterchange.h:435`, `DawProjectRead.cpp:502`, and the intended-contract
   statement at `docs/DAWPROJECT-INTERCHANGE.md:127-130`.

## Other findings

- The build tree had none of the five Dawproject/ProjectContainer test binaries built, so the
  first `ctest -R "(DawProject|ProjectContainer)"` reported them `Not Run` (`test-3.log`,
  EXIT=8). Building the targets fixed that; it is an unbuilt-tree artefact, not a failure.
- `feature_check.py` cannot compute a missing ratchet baseline inside a lane (refusal
  above); the owner's `warm_feature_baselines.py` says the systemd timer fills that cache
  outside the jail. The `complexity` gate additionally needs `lizard`, which is not installed
  on this machine, so that single row could not be produced here.
- `dawProjectZipRead` (the strict, STORE-only wrapper at `DawProjectZipRead.cpp:602`) lives in
  the same file as the tolerant reader but serves only the `.mmpz` v2 container
  (`ProjectContainer.cpp:321`). Its name reads like a DAWproject entry point; a rename would
  make the two contracts harder to confuse. Documentation-level observation only - not fixed
  here, as it is outside this cluster's scope.
