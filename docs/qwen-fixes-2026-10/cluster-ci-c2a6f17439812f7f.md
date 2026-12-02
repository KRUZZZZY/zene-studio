NEEDS-CONTEXT

# cluster ci-c2a6f17439812f7f — CI regression: build at faa8e29a1028

Round 2. Round 1 established, with a reproduced Qt 5 compile and the repository's own
guards, that the break is a **test-file spelling** whose file is **not on this branch**, and
that the edit therefore belongs to a lane based on `050/m0-train-60`. This round keeps that
evidence and adds the part round 1 could not: **the guard that exists to catch this class had
a measured hole, and that hole is fixed here with a regression that fails without the fix.**

Two results, stated separately because they are separate things:

1. **The reported build break is not fixable on this base** — `tests/src/core/ControlPathRulesTest.cpp`
   does not exist here (section 5). The three-line edit is handed over in section 6.
2. **FIXED on this branch: the Qt 5 guard dropped findings it had found** whenever the
   translation unit compiled clean on the *host*, so a violation that only `windows-arm64`
   compiles passed every POSIX gate. Section 3a: defect, fix, and a regression that is red
   without the fix (`EXIT=1`) and green with it (`EXIT=0`).

## 1. The finding and its evidence

The finding quotes the job's log; the local path it names does not exist on this machine:

```
$ ls /home/kruzzzzy/.config/kads/zene/state/ci/faa8e29a1028cd9afa07cf50318bac878b3927f9/
ls: cannot access ...: No such file or directory                        EXIT=2
```

The pinned commit is in this repository, so the failing source could be read from it:

```
$ git cat-file -t faa8e29a1028cd9afa07cf50318bac878b3927f9
commit                                                                   EXIT=0
$ git branch -a --contains faa8e29a1028cd9afa07cf50318bac878b3927f9
  remotes/product/ci/m0-train-60-faa8e29a1028                            EXIT=0
```

## 2. Root cause of the reported break, reproduced

```
fixture.paths = {backslashes, dir.filePath(QStringLiteral("exports/state-slash.xpf")),
        QStringLiteral("\\\\localhost\\") + unc.at(0) + QStringLiteral("$") + unc.mid(2)};
fixture.files = {backslashes, fixture.paths.at(1), unc};
```

Those two statements, unchanged from `faa8e29a1028:tests/src/core/ControlPathRulesTest.cpp`,
compiled against this box's Qt 5.15.19 (`runs/ci-c2a6f17439812f7f.r1/logs/repro-1.log`):

```
R1 clang++ -std=gnu++20   EXIT=1   error: use of overloaded operator '=' is ambiguous
                                  (with operand types 'QStringList' and 'void')
                                  note: qstringlist.h:111:7 (implicit copy assignment)
                                  note: qstringlist.h:111:7 (implicit move assignment)
                                  note: qstringlist.h:124:18 operator=(const QList<QString>&)
                                  note: qstringlist.h:126:18 operator=(QList<QString>&&)
R2 g++     -std=gnu++20   EXIT=1   ambiguous overload ... there are 4 candidates
R3 the same source with `= QStringList{...}`   clang++   EXIT=0
R4 the same source with `= QStringList{...}`   g++       EXIT=0
```

`repro-2.log`: the same bare-brace source against Qt 6.12 compiles on both compilers
(`EXIT=0` twice), which is why only a Qt 5 job sees it. The contract it breaks is the
repository's own, `tests/Qt5QStringListAssignCheck.py:19-21`: *"A bare braced list converts
equally well to QList<QString> and to QStringList … The portable spelling is an explicit
`QStringList{...}`"*. **Classification: test defect** — no product code and no CI
infrastructure is at fault.

## 3a. FIXED here: the guard dropped findings that only another host can see

`tests/Qt5QStringListAssignCheck.py:confirm_findings` kept a finding unless its translation
unit compiled clean against the host's Qt 5. The probe compiles **this host's** preprocessor
branches only, so a violation inside `#if defined(Q_OS_WIN)` was reported, then compiled
clean on every POSIX host, then discarded — the guard passed and `windows-arm64` was left to
find it at target 4205/6944.

Measured before the fix (round 1, `r1/logs/guards-3.log`), one file whose only violation is
Windows-guarded:

```
$ python3 tests/Qt5QStringListAssignCheck.py --root $TMPDIR/guardhole --build-dir /nonexistent
tests/src/core/WindowsOnlyProbeTest.cpp:6: bare braced list assigned to QStringList (Plan)
Qt5QStringListAssignCheck: 1 finding(s), 1 confirmed by a Qt 5 compile            EXIT=1
$ python3 tests/Qt5QStringListAssignCheck.py --root $TMPDIR/guardhole --build-dir $TMPDIR/guardhole-build
Qt5QStringListAssignCheck: PASS (no bare QStringList brace assignments)            EXIT=0
```

Same file, same scan: red without a compile database, green with one. That is the hole.

**The fix** (commit `cb31d598d4`): `conditional_lines()` marks every line inside
`#if`/`#ifdef`/`#ifndef`/`#elif`/`#else`, `in_conditional()` answers for one finding, and
`confirm_findings` keeps such a finding **unprobed** — a clean host compile is not evidence
about a branch the host never compiles. Detection only ever gets stronger: nothing that used
to be reported is dropped now.

**The regression** (commit `afeb6a3344`, in the guard's own fixture set, which is where this
area's tests live) builds a one-file root whose only violation sits inside
`#if defined(Q_OS_WIN)`, writes a `compile_commands.json` for it, stubs `pkg_config_flags`
so the probe runs on a host with no Qt 5 tree at all, and requires the finding to survive.
Its RED was taken twice — once before the fix existed and once by reversing the fix:

```
$ python3 tests/Qt5QStringListAssignCheck.py --self-test          # pre-fix tree
FAIL: a finding inside #if defined(Q_OS_WIN) did not survive a clean host compile
Qt5QStringListAssignCheck self-test: FAIL                                       EXIT=1
                                                              (logs/selftest-red-1.log)

$ git diff afeb6a3344 cb31d598d4 -- tests/Qt5QStringListAssignCheck.py > logs/fix.patch
                                                                                EXIT=0
$ git apply -R logs/fix.patch                                                   EXIT=0
$ python3 tests/Qt5QStringListAssignCheck.py --self-test
FAIL: a finding inside #if defined(Q_OS_WIN) did not survive a clean host compile
Qt5QStringListAssignCheck self-test: FAIL                                       EXIT=1
                                                    (logs/selftest-reversed-1.log)

$ git apply logs/fix.patch                                                      EXIT=0
$ python3 tests/Qt5QStringListAssignCheck.py --self-test
Qt5QStringListAssignCheck self-test: PASS                                       EXIT=0
                                                    (logs/selftest-reapplied-1.log)
```

`logs/apply-back-1.log`, `logs/reverse-apply-1.log`. No skip is involved anywhere: the
fixture always runs, and on a host without Qt 5 it still exercises the drop path because the
flags are stubbed.

Collateral check — the change cannot manufacture findings it did not already report, and it
reports more in conditional code, so the whole first-party tree was rescanned:

```
$ python3 tests/Qt5QStringListAssignCheck.py --root . --build-dir build
Qt5QStringListAssignCheck: PASS (no bare QStringList brace assignments)          EXIT=0
                                                          (logs/scan-green-1.log)
```

The registered ctest family, from `build/tests` (`logs/ctest-family-1.log`):

```
$ ctest -R "Qt5QStringList" --output-on-failure                                   EXIT=0
1/5 Test  #904: Qt5QStringListAssignmentCheck ........   Passed    3.33 sec
2/5 Test  #905: Qt5QStringListSizeConstructorCheck ...   Passed    4.38 sec
3/5 Test  #908: Qt5QStringListBraceCheck .............   Passed   46.97 sec
4/5 Test  #909: Qt5QStringListAssignCheck ............   Passed   12.86 sec
5/5 Test #1097: Qt5QStringListSizeCheck ..............   Passed    5.06 sec
100% tests passed out of 5
```

**Sibling check.** `tests/Qt5QStringListBraceCheck.py` has no compile-database step at all
(it reports every finding and never drops one), and `tests/Qt5QStringListAssignmentCheck.py`
and `Qt5QStringListSizeCheck.py` do not consume `compile_commands.json`, so no sibling has
the same hole and none needed the same change; both were left exactly as they are.

## 3b. The guards agree about the CI file

Over a scratch root holding the file as it exists at `faa8e29a1028` (`r1/logs/guards-1.log`,
`r1/logs/guards-2.log`):

```
Qt5QStringListAssignCheck: tests/src/core/ControlPathRulesTest.cpp:122,124,126
        bare braced list assigned to QStringList (StateSaveFixture)             EXIT=1
Qt5QStringListBraceCheck:  same three lines,
        `fixture.paths = {...}` is ambiguous on Qt 5; name the type             EXIT=1
```

## 4. The reported lines are still live on 050/m0-train-60

```
$ git show 050/m0-train-60:tests/src/core/ControlPathRulesTest.cpp | cat -n | sed -n '118,130p'
  122  fixture.paths = {backslashes, dir.filePath(QStringLiteral("exports/state-slash.xpf")),
  123          QStringLiteral("\\\\localhost\\") + unc.at(0) + QStringLiteral("$") + unc.mid(2)};
  124  fixture.files = {backslashes, fixture.paths.at(1), unc};
  125  #else
  126  fixture.paths = {QStringLiteral("C:\\exports\\state.xpf"), QStringLiteral("D:/exports/state.xpf"),
  127          QStringLiteral("\\\\server\\share\\state.xpf")};
```

`r1/logs/tree-1.log`. Line 122/124 are in `#if defined(Q_OS_WIN)`, line 126 in the `#else`:
a Qt 5 build fails either way, and both branches need the explicit type.

## 5. Why the reported file is not edited here

```
$ git cat-file -p HEAD:tests/src/core/ControlPathRulesTest.cpp
fatal: path 'tests/src/core/ControlPathRulesTest.cpp' does not exist in 'HEAD'
$ git log --all --oneline --follow -- tests/src/core/ControlPathRulesTest.cpp
6d6ac18c5a cluster 2896: drop the QSKIP, host-specific state_save fixtures, explicit POSIX style ...
4a6c1badea cluster 2896: keep leading-slash paths absolute on Windows; test plugin.state_save ...
b0ad5ebe65 cluster 2896: plugin.state_save accepts Windows drive/UNC absolute paths
$ git merge-base --is-ancestor 6d6ac18c5a HEAD ; echo $?
1                                       (none of them is an ancestor of HEAD)
$ git merge-base --is-ancestor HEAD 050/m0-train-60 ; echo $?
0                                       (HEAD is an ancestor of train-60)
$ git rev-list --count HEAD..050/m0-train-60
220
```

`FIX-BASE` (`~/.local/share/zene-bunny-fix/qwen/FIX-BASE`) = `050/m0-train-59`; the product
side of that work is absent too (`mcp_fff` grep: **0 exact matches** for `ControlPathStyle`
and for `controlSetHostPathStyleOverride`). Creating the file here to hold the fix would
re-add cluster 2896's test and collide add/add on the train.

**Missing prerequisite:** a base that contains the file — a lane on `050/m0-train-60` or
later, or a freshen note authorising `git merge 050/m0-train-60`.

## 6. The edit the owning lane has to make

```diff
--- a/tests/src/core/ControlPathRulesTest.cpp
+++ b/tests/src/core/ControlPathRulesTest.cpp
@@
-	fixture.paths = {backslashes, dir.filePath(QStringLiteral("exports/state-slash.xpf")),
+	fixture.paths = QStringList{backslashes, dir.filePath(QStringLiteral("exports/state-slash.xpf")),
 		QStringLiteral("\\\\localhost\\") + unc.at(0) + QStringLiteral("$") + unc.mid(2)};
-	fixture.files = {backslashes, fixture.paths.at(1), unc};
+	fixture.files = QStringList{backslashes, fixture.paths.at(1), unc};
 #else
-	fixture.paths = {QStringLiteral("C:\\exports\\state.xpf"), QStringLiteral("D:/exports/state.xpf"),
+	fixture.paths = QStringList{QStringLiteral("C:\\exports\\state.xpf"), QStringLiteral("D:/exports/state.xpf"),
 		QStringLiteral("\\\\server\\share\\state.xpf")};
```

Three statements, no test semantics touched, no assertion changed. With this branch merged,
the guard reports that file as three findings instead of two, so the lane cannot land one
branch and forget the other.

## 7. Test matrix

| dimension | case | status |
|---|---|---|
| normal path | Qt 6 tree (this box): `QStringList` is a `QList<QString>` specialisation, the bare form compiles; the guard's scan is host-independent | `r1/logs/repro-2.log` EXIT=0 twice; tree scan EXIT=0 |
| failure path | Qt 5 tree, the CI configuration: 4 candidates, ambiguous | `r1/logs/repro-1.log` R1/R2 EXIT=1 |
| exhaustion / reconfiguration | one branch per host (`#if defined(Q_OS_WIN)` vs `#else`); a finding in either must survive whatever the probe compiles | regression fixture, `selftest-reversed-1.log` EXIT=1 → `selftest-reapplied-1.log` EXIT=0 |
| probe unavailable | no Qt 5 tree, no `compile_commands.json`: findings are already never dropped | `confirm_findings` early return, unchanged; regression stubs the flags so it does not depend on Qt 5 |
| audio-thread constraints | not applicable: the change is a Python source scan and a test fixture; no render code, no allocation on any audio path | n/a |
| supported-platform builds | Qt 5.15 + clang (CI), Qt 5.15 + gcc, Qt 6.12 + clang/gcc | R1/R2 (Qt 5) and `repro-2.log` (Qt 6) |

## 8. Registration and gates

No new file: `tests/Qt5QStringListAssignCheck.py` is already registered
(`tests/fork-sources.txt:987`) and `tests/CMakeLists.txt:7221-7228` already registers its
ctest, so no `fork-sources.txt` or `upstream-modifications.txt` entry is due and neither file
changed.

```
$ python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>      EXIT=0
RESULT: PASS
```

`logs/gates-1.log` (full table).

## 9. Logs

`…/runs/ci-c2a6f17439812f7f.r2/logs/`:

| file | what it holds | exit codes |
|---|---|---|
| `selftest-red-1.log` | the new regression against the pre-fix guard | 1 |
| `selftest-green-1.log` | the same against the fixed guard | 0 |
| `scan-green-1.log` | whole-tree scan with the fix | 0 |
| `fix.patch` | the fix alone (`git diff` of the two commits) | — |
| `reverse-apply-1.log`, `selftest-reversed-1.log` | fix reversed → regression red | 0, 1 |
| `apply-back-1.log`, `selftest-reapplied-1.log` | fix restored → regression green | 0, 0 |
| `ctest-family-1.log` | `ctest -R Qt5QStringList` from `build/tests` | 0 — 5/5 passed (#904, #905, #908 BraceCheck, #909 AssignCheck, #1097) |
| `gates-1.log` | `feature_check.py`, full table | 0 — RESULT: PASS |
| `check-1.log` | `submit_check.py` | see the Self-check |

Round 1's evidence (Qt 5 compile reproduction, guard runs over the historical file, the tree
reads) stays in `…/runs/ci-c2a6f17439812f7f.r1/logs/`: `repro-1.log`, `repro-2.log`,
`repro-1-bad.cpp`, `repro-1-good.cpp`, `guards-1.log`, `guards-2.log`, `guards-3.log`,
`tree-1.log`.

## Self-check

- **FAIL "tests added or changed" (round 1's send-back)** — cleared by the two commits:
  `afeb6a3344` adds the regression to the guard's fixture set, `cb31d598d4` carries the fix.
  `git diff --stat 050/m0-train-59..HEAD` shows `tests/Qt5QStringListAssignCheck.py` and this
  report.
- **? The regression test FAILS with your product change reverted and PASSES with it** —
  `git apply -R logs/fix.patch` → `EXIT=0`, then `--self-test` → **EXIT=1** with
  `FAIL: a finding inside #if defined(Q_OS_WIN) did not survive a clean host compile`;
  `git apply logs/fix.patch` → `EXIT=0`, then `--self-test` → **EXIT=0**. Logs:
  `reverse-apply-1.log`, `selftest-reversed-1.log`, `apply-back-1.log`,
  `selftest-reapplied-1.log`. The pre-fix tree alone also shows it: `selftest-red-1.log`
  EXIT=1.
- **? The test is deterministic** — no clock, no sleep, no thread, no network. It writes a
  two-file fixture into `tempfile.mkdtemp()`, writes a `compile_commands.json` naming the
  same fixture, and calls `confirm_findings()`. The seam is `pkg_config_flags`, stubbed to
  `[]` for the duration of the fixture and restored in `finally`, so the compile probe really
  runs and really compiles the fixture clean on any host.
- **? The fix is at the cause and complete: callers and siblings checked** — one caller
  (`confirm_findings` is called from `main` only) and the decision now lives in
  `in_conditional()`, which every finding passes through. Siblings:
  `Qt5QStringListBraceCheck.py` has no drop step, `Qt5QStringListAssignmentCheck.py` and
  `Qt5QStringListSizeCheck.py` do not read `compile_commands.json`; all three are untouched
  and were re-run (section 3a, section 9).
- **? No collateral damage** — the change only ever *keeps* findings, never drops one that
  was reported before; the whole first-party tree still scans clean (`scan-green-1.log`
  EXIT=0); no project data, serialisation or save format is touched by a Python source scan.
- **? If the verdict is ALREADY-FIXED or FALSE-POSITIVE** — it is neither. The reported
  defect is REAL and still live at
  `050/m0-train-60:tests/src/core/ControlPathRulesTest.cpp:122,124,126`; the guard defect is
  REAL, is measured above, and is FIXED on this branch.

## Other findings (not fixed here)

1. **The Qt 5 guards run after the build, not before it.** Both are `add_test`ed
   (`tests/CMakeLists.txt:7213-7218`, `7221-7228`), so a hosted job pays for 4205 targets
   before anyone reads the guard's one-line diagnosis. A pre-build CI step would name the
   file in seconds. Infrastructure, outside this finding's edit.
2. `tests/Qt5QStringListAssignmentCheck.py` and `Qt5QStringListSizeCheck.py` were not
   audited for the same drop behaviour beyond confirming they do not read
   `compile_commands.json`; if either grows one, it needs the same conditional rule.
3. `6d6ac18c5a` (cluster 2896) says it "drop[s] the QSKIP", and the file it left behind
   cannot compile with Qt 5 at all, so the test it repaired has never run on the
   `windows-arm64` leg.
