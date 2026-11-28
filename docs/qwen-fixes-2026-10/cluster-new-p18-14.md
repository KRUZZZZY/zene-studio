FIXED

# Cluster new-p18-14 — Embedded media content is absent from the digest

**Verdict: FIXED.** The finding is REAL. At the branch base (`3f0657056d`),
`collectReferences()` counted an element with an empty `src` and a present inline
attribute into `embeddedCount` and then `continue`d (`src/core/ControlProjectAssets.cpp:220-228`
in the base tree), so that element never became a `ProjectAssetReference`. `digestOf()`
built its material only from `scan.references` (base `:250-266`), and for a reference that
does name a file AND carries inline media it wrote the literal word `embedded` (base
`:258`) instead of any of those bytes. Two projects whose `<sampleclip src="">` `data`
differ therefore produced the same digest, and `embedded_count` was `1` for both — nothing
on the surface distinguished them.

`SampleClip::saveSettings` writes `data` only when `src` is empty
(`src/core/SampleClip.cpp:1037-1040`), which is exactly the case that never becomes a
reference, so this is the normal embedded-sample form and not a corner.

## Fix

1. The walk now accumulates the inline media it passes:
   `EmbeddedMediaDigest` (`src/core/ControlProjectAssets.cpp:197-233`) hashes, per element,
   `"<tag>\t<src>\t<sha256 of the inline text>\n"`. `addIfEmbedded()` takes the decision
   the caller already made (`true` for an empty-src element with its inline attribute,
   `fillReference`'s `ref.embedded` for a reference) so `collectReferences()` keeps the
   branch count it had at the base and stays under the complexity target.
2. The section lands on the scan: `embeddedMediaSha256`
   (`include/ControlProjectAssets.h:107-117`), set from the walk
   (`src/core/ControlProjectAssets.cpp:518-520`), cleared with the rest of the scan
   (`:506`).
3. `digestOf()` appends it, and only when it is non-empty
   (`src/core/ControlProjectAssets.cpp:315-320`). A project with no inline media therefore
   digests byte for byte as before, and a project with inline media now digests its
   content.

Both commands over this digest — `project.missing_assets` and `project.hash_assets` —
call `projectassets::digestOf()` on the scan `controlScanProjectAssets()` produced
(`:529` and `:587`), so both carry the section; the test exercises both. No result-schema
field was added, so the command surface and its snapshot are unchanged.

## Files changed

- `include/ControlProjectAssets.h` — `embeddedMediaSha256` on `ProjectAssetScan`, and the
  digest's documented material.
- `src/core/ControlProjectAssets.cpp` — the walk, the scan field, `digestOf()`.
- `tests/src/core/ControlProjectArchiveTest.cpp` — the regression test and its fixture.

## Regression test

`ControlProjectArchiveTest::embeddedMediaContentIsInTheDigest`
(`tests/src/core/ControlProjectArchiveTest.cpp:576-648`), fixture `embeddedDocument()`
(`:180-197`). It writes three projects whose one sample clip stores its media inline:
`data="QUJD"`, `data="REVG"`, and `data="QUJD"` again under another name.

- the two different media must digest differently (this is the line that fails before the
  fix);
- the same media under a different project name must digest the same;
- both projects still report `reference_count=0`, `embedded_count=1`, `missing_count=0`,
  which pins that the surface the finding says "stays the same" really does;
- the other side of the same gap: a clip with a non-empty `src` AND `data` is a reference,
  and two different `data` values must digest differently;
- `project.hash_assets` (the second path into `digestOf`) must distinguish them too.

Deterministic: files written by the test, digests compared as strings; no timing, sleep,
thread or clock.

## Test matrix

| path | what is exercised | result |
|---|---|---|
| normal | embedded media with different `data`, same `data` under another name | test asserts unequal / equal digests |
| sibling | reference that names a file AND embeds media; `project.hash_assets` | test asserts unequal digests on both paths |
| failure | unreadable/missing project, unresolved prefixes, oversized document | unchanged code paths; their tests in `ControlProjectArchiveTest` still pass |
| exhaustion | >10,000 references, 1 GiB per-file cap, 4 GiB total hash cap | no bound added or changed; `presentButUnhashedIsNotDigestIndistinguishableFromMissing` and the cap tests still pass |
| audio thread | none of this runs on the audio thread: the scan is the command handler, on the caller's thread; no process/render TU touched | no allocation/lock/log added to audio-path code |
| platform | `QCryptographicHash::addData(QByteArray)` and `QString::toUtf8()`, used already in this file | Qt 5.15 and Qt 6 both have them; no Qt-6-only API |

## Commands (EXIT codes copied from the session's logs)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-14.r1/logs`.

RED, before any product change (test added, product untouched):

```
cmake --build build --target ControlProjectArchiveTest -j4   # build-1.log      EXIT=0
cd build/tests && ctest -R '^ControlProjectArchiveTest$' --output-on-failure
                                                             # test-1-red.log   EXIT=8
FAIL! : ControlProjectArchiveTest::embeddedMediaContentIsInTheDigest()
        'firstDigest != b...digest...' returned FALSE.
        (two projects whose embedded media differ digest the same)
Totals: 25 passed, 1 failed
```

GREEN, with the fix:

```
make -j4 zene ControlProjectArchiveTest                     # build-4.log      EXIT=0
cd build/tests && ctest -R '^(ControlProjectArchiveTest|ControlProjectMediaTest|FreezeRegionRepairTest)$'
                                                             # test-3-green.log EXIT=0  (3/3)
```

4b, the test catching the bug (final code; the product patch was regenerated after the
complexity correction below):

```
git diff -- include/ControlProjectAssets.h src/core/ControlProjectAssets.cpp > .../logs/fix.patch
                                                             #                  EXIT=0
git apply -R .../logs/fix.patch                              #                  EXIT=0
make -j4 ControlProjectArchiveTest                           # build-9-red.log  EXIT=0
cd build/tests && ctest -R '^ControlProjectArchiveTest$'     # test-8-red.log   EXIT=8
FAIL! : ... embeddedMediaContentIsInTheDigest() ... (two projects whose embedded
        media differ digest the same)
git apply .../logs/fix.patch                                 #                  EXIT=0
make -j4 zene ControlProjectArchiveTest                      # build-10-green.log EXIT=0
cd build/tests && ctest -R '^(ControlProjectArchiveTest|ControlProjectMediaTest|FreezeRegionRepairTest)$'
                                                             # test-9-green.log EXIT=0  (3/3)
```

An earlier 4b cycle on the first revision of the fix gave the same verdicts
(`test-5-red.log` EXIT=8, `test-6-green.log` EXIT=0); the cycle above is the one that
matches the committed product code.

## Gates

The individual gates, run in the worktree:

```
bash tests/fork-sources-gate.sh               # gate-fork-sources-gate.sh.log        EXIT=0
bash tests/all-sources-reproduce.sh           # gate-all-sources-reproduce.sh.log    EXIT=0
bash tests/no-upstream-regression-gate.sh     # gate-no-upstream-regression-gate.sh.log EXIT=0
tests/scripted/check-namespace                # gate-check-namespace-2.log           EXIT=0
bash tests/no-tautology-gate.sh               # gate-no-tautology-gate.log           EXIT=0
python3 tests/doc-figures-gate.py             # gate-doc-figures.log                 EXIT=0
bash tests/complexity-gate.sh --check         # gate-mine-complexity.log             EXIT=0 (no REGRESSION lines)
bash tests/file-length-gate.sh --check        # gate-mine-file-length.log            EXIT=0
```

`lizard` is not installed for the system python on this box and pip refuses the system
environment (PEP 668), so it was installed into a throwaway venv under the run's `tmp/`
and put on `PATH` for the two ratchet gates. The same two gates on the pristine base tree
(`git archive 3f0657056d`, extracted to `tmp/base-tree`, no branch switch) give
`gate-base-complexity.log` EXIT=0 / `gate-base-file-length.log` EXIT=0 with zero
REGRESSION lines, so there is no new ratchet item in my files. The first complexity run
did flag `collectReferences` at CCN 11 (my added `if (ref.embedded)`); it was corrected by
moving that decision into `addIfEmbedded()` and the gate is clean now.

`feature_check.py` could not produce its one table in this lane:

```
python3 .../qwen/feature_check.py <worktree>                 # feature-check-2.log  EXIT=1
bunny-guard: 'git -C .../gate-baselines/tree checkout -q --detach
  3f0657056de962e76055dc1353eeaae9e44bdb69' is not allowed in a Bunny lane
  (AGENTS.md rules 1, 2, 11, 12) ...  (exit status 97)
```

The gate script computes its base listing by `git checkout --detach <base>` in its cached
tree, and the lane's git shim denies `--detach`; the baseline for this base is not cached.
Warming it directly is impossible here as well: the whole `qwen/` tree is read-only to the
lane (writing `gate-baselines/3f065705…-complexity.log` fails with
`OSError: [Errno 30] Read-only file system`, `touch qwen/.probe-write` likewise). I did not
work around the refusal; the table has to be produced where the baseline can be written.

## Self-check

**1. The regression test fails with the product change reverted and passes with it
(exit codes).** Yes, the 4b cycle above on the final code: reverted →
`ctest -R '^ControlProjectArchiveTest$'` EXIT=8 (`test-8-red.log`, the failure is
`embeddedMediaContentIsInTheDigest` on the `firstDigest != …` line, 25 passed / 1 failed);
restored → `ctest -R '^(ControlProjectArchiveTest|ControlProjectMediaTest|FreezeRegionRepairTest)$'`
EXIT=0 (`test-9-green.log`, 3/3). The RED run before any product change (`test-1-red.log`)
shows the same EXIT=8.

**2. The test is deterministic.** No clock, sleep, timer or thread. It writes five project
files into a `QTemporaryDir` and two `.wav` fixtures, then compares the `digest` strings the
two verbs return. There is no test seam and none is needed: the digest is a pure function
of the document.

**3. The fix is at the cause and complete.** The cause is the digest material, so the fix
is in the material and in the walk that feeds it. Checked callers and siblings:
`digestOf()` has exactly two callers, `controlScanProjectAssets()` (`:529`) and
`controlHashProjectAssets()` (`:587`); the second starts from the first's scan, so it gets
the section without its own change, and the test asserts both. `collectReferences()` has one
caller (the scan) and one recursive call, both updated together. `ProjectAssetScan` is also
consumed by `ControlProjectMedia.cpp:229`, `ControlCommandsCollectMedia.cpp:319,361` and
`ControlCommandsProjectArchive.cpp:223,279`, none of which reads the digest or the new
field, so they are unaffected. `fillReference()`'s `embedded` rule is reused for the
`src`+`data` case, so there is no second definition of "embedded". The relink TU
(`ControlProjectAssetsRelink.cpp`) writes paths and computes no asset digest. No header
declaration was added, so nothing else had to be re-declared.

**4. No collateral damage.** The section is appended only when the project carries inline
media, so a project without any produces the same material — and the same digest — as
before. The digest is computed per call and is not saved anywhere (no project file,
provenance journal or container manifest carries it), so saved data round-trips unchanged.
No limit or check was added: the reference cap, the 1 GiB per-file hash cap, the 4 GiB total
hash cap and the 256 MiB document cap are untouched, and the tests that exercise them
(`presentButUnhashedIsNotDigestIndistinguishableFromMissing`, the oversize-document and
cap tests) pass in the family run. The result schema is unchanged (no new field, no new
command), so the command snapshot does not move.

**5. ALREADY-FIXED / FALSE-POSITIVE.** Not claimed; the verdict is FIXED and the pre-fix
code is cited above.

**6. Gates.** All eight gates pass when run individually (EXIT=0 above). `feature_check.py`
itself cannot produce its table in this lane: its base-listing step needs
`git checkout --detach` in its cached tree, refused by the lane's git shim (exit 97), and the
cache directory is read-only, so the missing baseline cannot be warmed here either. Both
refusals and their exact output are in the Gates section; I did not work around them.

**7. Realtime / undo / commands.** No file on the audio path is touched: this is the
`project.missing_assets` / `project.hash_assets` handler code, run on the command caller's
thread, and the only new allocations are the `QString`/`QByteArray` in the scan of the
document (which already read and parsed it). No command is registered or changed, so there
is no undo step and no `ControlCommandsSnapshot` change.

**8. GUI.** No GUI file changed; there is no user-facing control for this behaviour, so
there is no GUI harness run and no screenshot to attach.

**9. Completion check.** `submit_check.py … new-p18-14` (`submit-check-1.log`) EXIT=1 with
`PASS` on commits, clean tree, report, tests, and one `FAIL` — `gates (feature_check.py)`,
which is the environmental refusal item 6 describes (the check re-runs the same script). All
five ASK items are answered above (1-5). The FAIL cannot be cleared from this lane: the gate
needs to write `gate-baselines/<base>.json` and that directory is read-only here, while the
missing baseline would require the `--detach` checkout the lane's git shim refuses. The
eight gates themselves were run individually and all exit 0; the fix and its red/green proof
do not depend on that table.

## Other findings

- `lizard` is not installed for the system python on this box and PEP 668 refuses
  `pip install --user`, so `tests/complexity-gate.sh` exits 2 ("lizard is not installed")
  in a fresh lane. I ran it from a throwaway venv.
- `feature_check.py`'s base listing for the train tip `3f0657056d` is not in
  `~/.local/share/zene-bunny-fix/qwen/gate-baselines/`, and the directory is read-only, so no
  lane cut from this tip can produce the gate table.
- `ControlProjectTemplateTest` and `ProjectContainerTest` report "(Not Run)" in
  `build/tests` because their binaries are not built in this tree (not a failure caused by
  this change); `test-2-green.log` shows them, and the three relevant tests pass in
  `test-3-green.log` / `test-9-green.log`.
