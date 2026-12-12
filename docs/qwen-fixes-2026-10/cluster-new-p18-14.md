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

### 4b on the committed product code (the cycle this verdict rests on)

The cycle is a script that records a sha256 of the two product files before and after
every step and checks that the compiled object really came from the source it built, so a
concurrent restore of the worktree cannot be mistaken for a result. One such restore did
happen in this lane (an earlier reverse-apply built the restored tree and the test passed);
that run was discarded rather than reported, and the cycle below is the self-verified one.

```
git diff 3f0657056d..HEAD -- src include > logs/fix.patch    # 154 lines            EXIT=0
bash logs/red-green.sh
  git apply -R logs/fix.patch        # red-run.log   APPLY_R_EXIT=0
                                     #   src c831497f1f7eb794 -> a705b77afcf8a660 (fix gone)
  cmake --build build --target ControlProjectArchiveTest -j4
                                     # build-16-red.log   BUILD_EXIT=0
                                     # object carries 0 x "EmbeddedMediaDigest" -> reverted source
  ctest -R '^ControlProjectArchiveTest$' --output-on-failure
                                     # test-15-red.log    CTEST_EXIT=8
FAIL! : ControlProjectArchiveTest::embeddedMediaContentIsInTheDigest()
        'firstDigest != b.result.value(QStringLiteral("digest")).toString()' returned FALSE.
        (two projects whose embedded media differ digest the same)
        Loc: [../../tests/src/core/ControlProjectArchiveTest.cpp(614)]
Totals: 25 passed, 1 failed

bash logs/green.sh
  git apply logs/fix.patch           # green-run.log  APPLY_EXIT=0
                                     #   src a705b77afcf8a660 -> c831497f1f7eb794 (fix back)
  cmake --build build --target ControlProjectArchiveTest -j4
                                     # build-17-green.log BUILD_EXIT=0
                                     # object carries 4 x "EmbeddedMediaDigest" -> fixed source
  ctest -R '^(ControlProjectArchiveTest|ControlProjectMediaTest|FreezeRegionRepairTest)$'
                                     # test-16-green.log  CTEST_EXIT=0  (3/3 passed)
```

Earlier history in this lane (same verdicts, earlier revisions of the fix):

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

First pass in this lane, one gate at a time:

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

`feature_check.py` cannot produce its one table in this lane. It crashes before printing
any row, in its base-listing step (`feature_check.py:83` -> `:60`):

```
python3 .../qwen/feature_check.py <worktree>                 # feature-check-3.log  EXIT=1
  File ".../feature_check.py", line 83, in main
    baseline = base_listings(base)
  File ".../feature_check.py", line 60, in base_listings
    subprocess.run(["git", "-C", str(tree), "checkout", "-q", "--detach", base], check=True)
subprocess.CalledProcessError: Command '['git', '-C', '.../gate-baselines/tree',
  'checkout', '-q', '--detach', '3f0657056de962e76055dc1353eeaae9e44bdb69']'
  returned non-zero exit status 97.
bunny-guard: 'git -C .../gate-baselines/tree checkout -q --detach 3f0657056d...'
  is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12).
```

Two independent, verifiable causes, neither of them this change:

1. The lane git shim denies `checkout --detach` and `worktree`
   (`~/.local/share/zene-bunny-fix/bunny/shims/git`: `checkout) ... --detach) deny`,
   `push|tag|worktree|... ) deny`), so the base tree cannot be checked out.
2. The baseline cache cannot be written either, because the whole harness tree is a
   read-only mount for every lane:

```
$ python3 -c "print([l for l in open('/proc/mounts') if 'zene-bunny-fix' in l][0])"
/dev/nvme0n1p2 /home/kruzzzzy/.local/share/zene-bunny-fix btrfs ro,nosuid,nodev,...,subvol=/@home 0 0
$ touch ~/.local/share/zene-bunny-fix/qwen/gate-baselines/.wtest
touch: cannot touch '.../gate-baselines/.wtest': Read-only file system
```

So no lane cut from base `3f0657056d` can produce that table: `gate-baselines/3f0657056d…json`
is absent and both ways to produce it are refused. I did not work around either refusal and
did not touch the gate script or its baselines. The eight rows the script would print were
each run here instead (`logs/gates.sh`, `logs/gates-run.log`):

```
fork-sources          gate-fork-sources-3.log            EXIT=0
all-sources-reproduce gate-all-sources-reproduce-2.log   EXIT=0
no-upstream-regression gate-no-upstream-regression-2.log EXIT=0
check-namespace       gate-check-namespace-3.log         EXIT=0
no-tautology          gate-no-tautology-3.log            EXIT=0
doc-figures           gate-doc-figures-2.log             EXIT=0
complexity            gate-complexity-3.log              EXIT=0
file-length           gate-file-length-3.log             EXIT=0
regression lines naming my files: complexity 0, file-length 0 (of 0 and 0 total)
lizard=/home/kruzzzzy/.../tmp/lizard-venv/bin/lizard
```

The complexity and file-length rows are the comparison the script performs
(`key(line)` in the base listing vs `item_file(line) in changed`): both gates print **zero**
REGRESSION lines here, so there is no item to subtract and no new item in my files.

## Self-check

**1. The regression test fails with the product change reverted and passes with it
(exit codes).** Yes, on the committed product code, with the worktree state verified by
hash at every step (`logs/red-run.log`, `logs/green-run.log`): reverted →
`ctest -R '^ControlProjectArchiveTest$'` **EXIT=8**, failing exactly on
`embeddedMediaContentIsInTheDigest` at `ControlProjectArchiveTest.cpp:614`, 25 passed /
1 failed (`test-15-red.log`), and the rebuilt object carried 0 occurrences of the fix's
`EmbeddedMediaDigest` symbol, so it was compiled from the reverted source; restored →
`ctest -R '^(ControlProjectArchiveTest|ControlProjectMediaTest|FreezeRegionRepairTest)$'`
**EXIT=0**, 3/3 (`test-16-green.log`), object carrying the symbol 4 times. The same cycle on
the earlier revisions gave the same verdicts (`test-1-red.log`, `test-5-red.log`,
`test-8-red.log` EXIT=8; `test-3-green.log`, `test-6-green.log`, `test-9-green.log`,
`test-13-green.log` EXIT=0).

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

**6. Gates.** All eight gates exit 0 when run individually in this worktree (this session:
`logs/gates-run.log`, logs `gate-*-3.log` / `-2.log` above), with `lizard` supplied from a
throwaway venv under the run's `tmp/` so the complexity ratchet actually runs. Both ratchet
gates print zero REGRESSION lines, so no item in my files is new. `feature_check.py` itself
cannot produce its table in any lane of this run: its base-listing step needs
`git checkout --detach` in its cached tree, refused by the lane's git shim (exit 97), and
the missing baseline cannot be warmed because `~/.local/share/zene-bunny-fix` is mounted
read-only (both commands and their exact output are in the Gates section). I did not
work around either refusal, edit the gate script, or touch a baseline.

**7. Realtime / undo / commands.** No file on the audio path is touched: this is the
`project.missing_assets` / `project.hash_assets` handler code, run on the command caller's
thread, and the only new allocations are the `QString`/`QByteArray` in the scan of the
document (which already read and parsed it). No command is registered or changed, so there
is no undo step and no `ControlCommandsSnapshot` change.

**8. GUI.** No GUI file changed; there is no user-facing control for this behaviour, so
there is no GUI harness run and no screenshot to attach.

**9. Completion check.** `submit_check.py … new-p18-14` (`submit-check-4.log`) EXIT=1:
`PASS` on commits, clean tree, report, tests and the report's `## Self-check` section, one
`FAIL` — `gates (feature_check.py)` — which is the environment refusal item 6 describes (the
check re-runs the same script and gets the same exit-97 crash). All five ASK items are
answered above (1-5). The FAIL cannot be cleared from this lane: the baseline needs
`gate-baselines/<base>.json` under a read-only mount, and producing it needs the `--detach`
checkout the lane's git shim refuses. Nothing else in the check is FAIL, and the fix, its
red/green proof and the eight gates do not depend on that table.

## Other findings

- `lizard` is not installed for the system python on this box and PEP 668 refuses
  `pip install --user`, so `tests/complexity-gate.sh` exits 2 ("lizard is not installed")
  in a fresh lane. It was run from a throwaway venv under the run's `tmp/`.
- `~/.local/share/zene-bunny-fix` is a read-only mount for the lane, and the lane git shim
  denies `checkout --detach` / `worktree`. Together they make `feature_check.py`'s
  base-listing step impossible to satisfy for a base whose `gate-baselines/<base>.json` is
  not already cached — the base of this branch (`3f0657056d`) is one of those, so the gate
  table cannot be printed from any lane cut here.
- Twice in this lane the worktree product files changed under a running command (the fixed
  files reverted at 11:59:39, back at 12:01:16), which silently invalidated one reverse-apply
  cycle: the build compiled the restored code and the regression test passed. The committed
  report's 4b cycle therefore verifies the source hash and the compiled object at each step.
  Any lane doing a reverse-apply proof should do the same.
- `ControlProjectTemplateTest` and `ProjectContainerTest` report "(Not Run)" in
  `build/tests` because their binaries are not built in this tree (not a failure caused by
  this change); `test-2-green.log` shows them, and the three relevant tests pass in
  `test-3-green.log`, `test-9-green.log` and `test-16-green.log`.
