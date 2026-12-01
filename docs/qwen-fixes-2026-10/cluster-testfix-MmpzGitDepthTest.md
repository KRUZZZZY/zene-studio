FIXED — cluster testfix-MmpzGitDepthTest: the smudge writer rewrote unchanged `.mmpz` files

## Finding

`MmpzGitDepthTest` fails on the fix base `005dcb217` — listed in
`~/.local/share/zene-bunny-fix/qwen/merge/baseline-failures.txt` (line 7). The named subtest is
`tools/mmpz-git/tests/test_mmpz_git.py:99` `Container.test_recompress_byte_identical`, and it fails for
every demo `.mmpz`.

## Decision: REAL (reproduced, and its cause is in the product, not only in the test)

Reproduced on this worktree before any edit, `python3 tools/mmpz-git/tests/test_mmpz_git.py -v`:

```
Ran 51 tests in 53.341s
FAILED (failures=41, skipped=1)                                   (baseline-suite-1.log, EXIT=1)
```

38 of the 41 are the finding's subtest, one per shipped container. The whole suite was red for **four**
causes; two of them share the one below.

### Root cause, measured

This box is CachyOS and its `zlib.h` is the zlib-ng compat build (`/usr/include/zlib.h`: "interface of the
'zlib-ng' compression library, forked from and compatible with zlib 1.3.1"); `python3 -c 'import zlib;
print(zlib.ZLIB_VERSION)'` prints `1.3.1.zlib-ng`. zlib-ng emits a **different, equally valid** deflate
stream at the same level, so re-deflating a container that another zlib wrote cannot reproduce it:

```
file data/projects/demos/Alf42red-Mauiwowi.mmpz declared 546214 actual 546214
stored body header: 789c len 37150
 level 6 no hdr 789c len 37530          <- same header, different stream
 strat 0..4 no                          (all strategies tried)
```

`tools/mmpz-git/mmpz_git.py:91` `compress()` is honest — "byte-identical to Qt's qCompress(xml) for the
**same** zlib". The defect is what the tool did with that function on an input that is already a container:

- `cmd_compress` (`tools/mmpz-git/mmpz_git.py`, pre-fix body: `if is_container(xml): xml = decompress(xml)`
  then `out = compress(xml)`) **re-deflated** whatever it was handed. `gitattributes.sample` promises "the
  result is byte-identical for unedited files", and the smudge filter is this verb, so a checkout on any
  zlib-ng distribution rewrote every unchanged project. Measured, pre-fix:
  `mmpz-git compress data/projects/demos/DnB.mmpz` differed from the input at byte 7 for **38 of 38**
  shipped demos (`red-1-newtest.log`).
- `cmd_verify` answered FAIL with a non-zero exit for every one of those valid files, and threw a
  `ValueError` traceback (instead of a FAIL line) when a container's header lied about its payload. That is
  the second failing subtest of the same suite, `V2ContainerRefusal.test_controls_still_succeed_on_v1_and_on_
  plain_xml:185` (`self.assertEqual(self._cli("verify", v1).returncode, 0)` → `1 != 0`).

So the test's assertion was not the only thing wrong: the writer and the verifier both assumed the local
zlib is the one that wrote the file. Both are user-visible, and both are fixed here.

## The fix (product)

- `tools/mmpz-git/mmpz_git.py:100` — new `recompress(data)`: an input that is already a v1 container is
  returned **verbatim**; plain XML (what the smudge filter is fed) is framed as before. The docstring records
  the zlib-ng measurement and the `gitattributes.sample` promise it protects.
- `tools/mmpz-git/mmpz_git.py:1781` — `cmd_compress` calls `recompress(data)` instead of
  decompress-then-compress; the v2 refusal stays first (`:1779`), so a v2 ZIP is still refused by name and
  is never passed through as if it were a container.
- `tools/mmpz-git/mmpz_git.py:1796` — `_verify_container(raw)`: `decompress()` validates the declared length
  and the stream (`ValueError` → one FAIL line, exit 1, no traceback); the verdict is then "is the file
  re-emitted unchanged", which is byte-preserving on every zlib. Whether *this* build's zlib would also
  reproduce the stored stream is printed on its own line (`local zlib = ...`), reported, not failed: a
  container another zlib wrote is still a container the DAW reads.
- `tools/mmpz-git/mmpz_git.py:22` header comment and the `compress` help text name the preservation rule.

## The test

- `tests/mmpz-containers-preserved.py` (new, registered as ctest `MmpzContainersPreserved`,
  `tests/CMakeLists.txt:9753`): 11 cases. Per shipped container, `compress` must return the identical bytes;
  a level-1 container (which **no** level-6 writer can reproduce, so this case is RED on a stock-zlib machine
  too) through stdout, `-o` and stdin; `verify` accepts a valid foreign-zlib demo, FAILs (exit non-zero, no
  traceback) for a header that lies about its payload, and still reports `V2` for a v2 container. Controls:
  plain XML is still framed, and the frame is Qt's level-6 zlib header `0x78 0x9c` — a guard that copied
  everything through would fail those two.
- `tools/mmpz-git/tests/test_mmpz_git.py:95` — the finding's own assertion, repaired at the cause:
  `M.compress(M.decompress(raw)) == raw` (re-deflate with the local zlib, i.e. a property of the *machine*)
  became `M.recompress(raw) == raw` (the workflow property, true on every zlib). The docstring states why,
  with the measurement. No other assertion was touched and nothing was skipped.

## Commands and exit codes (copied from the logs in
`~/.config/kads/zene/state/runs/testfix-MmpzGitDepthTest.r1/logs`)

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| reproduce | `python3 tools/mmpz-git/tests/test_mmpz_git.py -v Container` | 1 | `repro-1.log` |
| baseline, whole suite | `python3 tools/mmpz-git/tests/test_mmpz_git.py -v` | 1 | `baseline-suite-1.log` (41 failures, 1 skipped) |
| RED, new test | `python3 tests/mmpz-containers-preserved.py tools/mmpz-git/mmpz_git.py` | 1 | `red-1-newtest.log` (6 of 11 cases failed) |
| GREEN, new test | same | 0 | `green-1-newtest.log` (11/11) |
| build/reconfigure | `cmake --build build --target zene -j4` | 0 | `build-1-reconfigure.log` |
| GREEN, family | `cd build/tests && ctest -R Mmpz --output-on-failure` | 8 | `test-1-family-green.log` (41 failures → 2, both pre-existing; see below) |
| 4b patch | `git diff -- tools/mmpz-git/mmpz_git.py > fix.patch` | 0 | `fix.patch` |
| 4b revert | `git apply -R fix.patch` | 0 | — |
| 4b RED, direct | `python3 tests/mmpz-containers-preserved.py tools/mmpz-git/mmpz_git.py` | 1 | `red-2-reverted-direct.log` |
| 4b RED, unit | `python3 tools/mmpz-git/tests/test_mmpz_git.py Container` | 1 | `red-3-reverted-unit.log` (38 errors) |
| 4b RED, ctest | `cd build/tests && ctest -R MmpzContainersPreserved --output-on-failure` | 8 | `test-2-red-ctest.log` |
| 4b restore | `git apply fix.patch` | 0 | — |
| 4b GREEN, direct | `python3 tests/mmpz-containers-preserved.py tools/mmpz-git/mmpz_git.py` | 0 | `green-3-restored-direct.log` |
| 4b GREEN, unit | `python3 tools/mmpz-git/tests/test_mmpz_git.py Container V2ContainerRefusal` | 0 | `green-4-restored-unit.log` |
| 4b GREEN, ctest | `cd build/tests && ctest -R "MmpzContainersPreserved\|MmpzV2CliRefusal\|MmpzGitToolsComplexity\|MmpzGitMergeTest"` | 8 | `test-3-green-ctest.log` (3 of 4 pass; `MmpzGitMergeTest`'s one failure is the lane guard, below) |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-2-staged.log` (8/8 PASS, `RESULT: PASS`) |

The product change is a Python script executed at run time, so there is no compilation step of its own; the
build above re-ran CMake so the new ctest test is registered and relinked `zene`, which is what the family
run then used.

## Other findings (not fixed here — outside this finding)

1. `GitDriverFlow.test_git_merge_puts_the_sidecar_beside_the_project` (`tools/mmpz-git/tests/test_mmpz_git.py`
   :853) fails in **this lane only**: the tool's `install` verb runs `git config filter.mmpz.clean ...` and
   the session's bunny-guard refuses it —
   `"bunny-guard: 'git -C ... config filter.mmpz.clean ...' is not allowed in a Bunny lane"`, exit 97. It is
   the harness, not the code: the same subtest fails identically on the base (`baseline-suite-1.log`) and I
   must not work around the block. It makes `MmpzGitMergeTest` red here for that one reason.
2. `AudibleDiffBinary.test_a_real_edit_is_localised_to_track_and_bar` (`test_mmpz_git.py:1018`) expects a
   rendering difference and gets none. Measured: the DAW's per-track renders for that fixture are **silent**
   (`probe-audiblediff-2.log`: every `tracks-B/*.wav` has `peak 0.000000`), so silence equals silence and
   the verb rightly reports "differences: none". An environment limit of this box (headless, no audio
   device/samples), not a code defect of this finding.
3. `docs/specs/GIT-FRIENDLY-MMPZ.md:300` and `tools/mmpz-git/demo-output.txt:476` still show the old
   `verify` transcript (two sha256 lines). They are dated historical transcripts and both sha256 values stay
   true for the file they recorded; left alone.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted only
  `tools/mmpz-git/mmpz_git.py` (`git apply -R fix.patch`, EXIT 0): direct run EXIT 1 (`red-2-reverted-direct.log`,
  6 of 11 cases fail — "first difference at byte 7 of 37154"), unit run EXIT 1 with 38 errors
  (`red-3-reverted-unit.log`), ctest EXIT 8 (`test-2-red-ctest.log`). Restored (`git apply fix.patch`,
  EXIT 0): direct run EXIT 0, unit run EXIT 0, ctest `MmpzContainersPreserved` Passed
  (`green-3-restored-direct.log`, `green-4-restored-unit.log`, `test-3-green-ctest.log`).
- **Deterministic.** No clock, sleep, thread, network or random value: the cases compare fixed bytes (the
  shipped fixtures, and a level-1 container built in-memory from a 400-line document), run
  `sys.executable` on a fixed argv, and diff byte strings in Python — no `cmp`, no `timeout`, no GNU
  coreutils (absent on the macOS runners). Temp files go through `tempfile.mkdtemp` and are removed in a
  `finally`.
- **Fix at the cause and complete: every caller and sibling checked.** `recompress` is now the single
  emission path: `cmd_compress` (`mmpz_git.py:1781`) uses it, `cmd_verify` (`:1821` via `_verify_container`
  `:1796`) judges by it, and `compress()` (`:90`) keeps its own narrow contract (XML → frame) and is still
  used for exactly that by `recompress` and by the `local zlib =` detail line. The other container-side
  siblings were checked and need no change: `container_text`/`load_any` (read side, `:148`/`:155`) already
  return a v2 refusal and are untouched; `cmd_dump` and `cmd_textconv` only read; `canonicalize` rewrites
  XML by design (`cmd_canonicalize`). Callers outside the tool: `src/core/ControlCommandsProjectMmpzGit.cpp`
  shells out only to `merge`/`conflicts`/`audible-diff` (no `compress`/`verify` wrapper), and no C++ test or
  control command asserts on the old re-framing behaviour (`tests/src/...` and
  `tests/mcp-zene-control/zene_control/commands_snapshot.json` unchanged).
- **No collateral damage.** Old projects and saved data are untouched — not one file under `data/` changed
  (the 38 fixtures are byte-identical before and after; `git status` lists neither). Plain XML input still
  produces exactly the same frame as before (`CONTROL: plain XML is still framed`, same 2127-byte output in
  the RED and GREEN runs), and the v2 refusal is unchanged (`MmpzV2CliRefusal` Passed). No limit or check
  was added, so nothing can reject a caller that legitimately exceeds one. `verify` is the only behaviour
  that changes outside the writer, and only where it was wrong: a valid container another zlib wrote is now
  `OK` instead of `FAIL`; real corruption still exits 1 with a line instead of a traceback.
- **ALREADY-FIXED / FALSE-POSITIVE: not claimed** — the failure was reproduced on this branch before any
  edit (`repro-1.log`, `baseline-suite-1.log`) and is fixed by the change above.
- **Realtime / undo / commands.** Nothing here touches the audio thread, undo, or the control registry: the
  change is in a stdlib-only Python tool and its tests; no file under `src/` changed, so no
  `ControlCommandsSnapshot` canary can move and no control command was added.
