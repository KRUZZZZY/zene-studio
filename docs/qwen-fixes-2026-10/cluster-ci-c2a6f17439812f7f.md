NEEDS-CONTEXT

# cluster ci-c2a6f17439812f7f — CI regression: build at faa8e29a1028

**The finding is REAL, and it is a TEST defect — but the code it names does not exist on
this branch, so the fix cannot be made here.** `FIX-BASE` for this lane is
`/home/kruzzzzy/.local/share/zene-bunny-fix/qwen/FIX-BASE` = `050/m0-train-59`, and
`tests/src/core/ControlPathRulesTest.cpp` is not in that tree (it lands on
`050/m0-train-60` through cluster 2896). No freshen note came with the brief, so this lane
may not merge the newer train in. Reproduction, classification and the exact fix are below;
the two-line edit has to be made by a lane whose base contains the file.

## 1. The finding, and what I could check of it

The finding quotes the job's own log. The local evidence path it names does not exist on
this machine:

```
$ ls /home/kruzzzzy/.config/kads/zene/state/ci/faa8e29a1028cd9afa07cf50318bac878b3927f9/
ls: cannot access ...: No such file or directory                        EXIT=2
```

The pinned commit itself is in this repository, so the failing source could be read from it:

```
$ git cat-file -t faa8e29a1028cd9afa07cf50318bac878b3927f9
commit                                                                   EXIT=0
$ git branch -a --contains faa8e29a1028cd9afa07cf50318bac878b3927f9
  remotes/product/ci/m0-train-60-faa8e29a1028                            EXIT=0
```

## 2. Root cause, reproduced byte-for-byte

The CI error is
`error: use of overloaded operator '=' is ambiguous (with operand types 'QStringList' and 'void')`
at `tests/src/core/ControlPathRulesTest.cpp:122:16` and `:124:16`, with candidate notes at
`qstringlist.h:111/124/126`. Those are the three lines of Qt 5's `QStringList` assignment
overload set. The two assignments are bare braced lists:

```cpp
fixture.paths = {backslashes, dir.filePath(QStringLiteral("exports/state-slash.xpf")),
        QStringLiteral("\\\\localhost\\") + unc.at(0) + QStringLiteral("$") + unc.mid(2)};
fixture.files = {backslashes, fixture.paths.at(1), unc};
```

`fixture` is a `StateSaveFixture` whose members are `QStringList`
(`tests/src/core/ControlPathRulesTest.cpp:101-105`). On Qt 5 `QStringList` is its own class
with `operator=(const QList<QString>&)` and `operator=(QList<QString>&&)` plus the implicit
copy/move assignment, so a braced list converts equally well to four parameters. I compiled
the two lines, unchanged, against this box's Qt 5.15.19:

```
R1 clang++ -std=gnu++20 (Qt 5 headers)   EXIT=1
   ...ControlPathRulesTest excerpt: error: use of overloaded operator '=' is ambiguous
   (with operand types 'QStringList' and 'void')
   note: ... qstringlist.h:111:7 candidate function (the implicit copy assignment operator)
   note: ... qstringlist.h:111:7 candidate function (the implicit move assignment operator)
   note: ... qstringlist.h:124:18 QStringList &operator=(const QList<QString> &other)
   note: ... qstringlist.h:126:18 QStringList &operator=(QList<QString> &&other) noexcept
   2 errors generated.
R2 g++ -std=gnu++20 (Qt 5 headers)       EXIT=1
   error: ambiguous overload for 'operator=' (operand types are 'QStringList' and
   '<brace-enclosed initializer list>') ... there are 4 candidates
R3 the same source with `= QStringList{...}`   clang++   EXIT=0
R4 the same source with `= QStringList{...}`   g++       EXIT=0
```

`logs/repro-1.log`. This is the CI message, the same candidate notes, and the same remedy.
It is not compiler-specific in the sense the finding assumed: **both** gcc and clang reject
the line against Qt 5 — the `windows-arm64` job was simply the first Qt 5 job to reach it.

The intended contract, from the repository's own guard, `tests/Qt5QStringListAssignCheck.py`
(lines 1-27):

> Cluster ci-aa1160348d9be203 … where QStringList is its own class with
> `operator=(const QList<QString>&)`, `operator=(QList<QString>&&)` and the implicit
> copy/move assignment. A bare braced list converts equally well to QList<QString> and to
> QStringList … The portable spelling is an explicit `QStringList{...}` (or
> `QList<QString>{...}`), which both versions accept.

So the code violates a documented, already-guarded contract: **classification = test
defect**. No product code is involved (the command under test, `plugin.state_save`, is not
what fails), and no CI infrastructure is involved (the compiler is right).

## 3. The guard agrees — it flags exactly the CI lines

Both Qt 5 portability guards in this tree were run over a scratch root
(`$TMPDIR/scanroot`) holding only
`tests/src/core/ControlPathRulesTest.cpp` as it exists at `faa8e29a1028`:

```
$ python3 tests/Qt5QStringListAssignCheck.py --root "$TMPDIR/scanroot" --build-dir /nonexistent
tests/src/core/ControlPathRulesTest.cpp:122: bare braced list assigned to QStringList (StateSaveFixture)
tests/src/core/ControlPathRulesTest.cpp:124: bare braced list assigned to QStringList (StateSaveFixture)
tests/src/core/ControlPathRulesTest.cpp:126: bare braced list assigned to QStringList (StateSaveFixture)
Qt5QStringListAssignCheck: 3 finding(s), 3 confirmed by a Qt 5 compile      EXIT=1

$ python3 tests/Qt5QStringListBraceCheck.py --root "$TMPDIR/scanroot"
tests/src/core/ControlPathRulesTest.cpp:122: `fixture.paths = {...}` is ambiguous on Qt 5; name the type: `fixture.paths = QStringList{...}`
tests/src/core/ControlPathRulesTest.cpp:124: `fixture.files = {...}` is ambiguous on Qt 5; name the type: `fixture.files = QStringList{...}`
tests/src/core/ControlPathRulesTest.cpp:126: `fixture.paths = {...}` is ambiguous on Qt 5; name the type: `fixture.paths = QStringList{...}`
FAIL: 3 ambiguous QStringList brace assignment(s)                            EXIT=1
```

`logs/guards-1.log` (`BraceCheck`) and `logs/guards-2.log` (`AssignCheck`); both guards are
`add_test`ed at `tests/CMakeLists.txt:7213-7218` and `7221-7228`. The `AssignCheck` line
"3 confirmed by a Qt 5 compile" is the tool's wording for the case where the compile
confirmation step is skipped because no `compile_commands.json` sits in the scratch
`--build-dir` (`tests/Qt5QStringListAssignCheck.py:350-351`), so it means "3 findings, none
dropped", not "3 compiled". The compile evidence is R1/R2 below, run by hand.

Because the guard is green on this tree, there is no second instance of the idiom here:

```
$ python3 tests/Qt5QStringListAssignCheck.py --root . --build-dir build
Qt5QStringListAssignCheck: PASS (no bare QStringList brace assignments)      EXIT=0
$ python3 tests/Qt5QStringListBraceCheck.py --root .
PASS: no ambiguous QStringList brace assignment in the first-party tree      EXIT=0
```

## 4. The defect is still live on 050/m0-train-60

The train head still carries the ambiguous lines, unchanged, at the same numbers:

```
$ git show 050/m0-train-60:tests/src/core/ControlPathRulesTest.cpp | cat -n | sed -n '118,130p'
  122  fixture.paths = {backslashes, dir.filePath(QStringLiteral("exports/state-slash.xpf")),
  123          QStringLiteral("\\\\localhost\\") + unc.at(0) + QStringLiteral("$") + unc.mid(2)};
  124  fixture.files = {backslashes, fixture.paths.at(1), unc};
  125  #else
  126  fixture.paths = {QStringLiteral("C:\\exports\\state.xpf"), QStringLiteral("D:/exports/state.xpf"),
  127          QStringLiteral("\\\\server\\share\\state.xpf")};
```

`logs/tree-1.log`. Both branches are affected: line 122/124 in `#if defined(Q_OS_WIN)`,
line 126 in the `#else`. A Qt 5 build compiles exactly one of them and fails either way
(R3/R4 above show the corrected spelling is clean on both hosts, so one edit per branch
keeps both portable).

## 5. Why the fix is not in this commit

```
$ git cat-file -p HEAD:tests/src/core/ControlPathRulesTest.cpp
fatal: path 'tests/src/core/ControlPathRulesTest.cpp' does not exist in 'HEAD'   EXIT=0 (git fatal)
$ git log --all --oneline --follow -- tests/src/core/ControlPathRulesTest.cpp
6d6ac18c5a cluster 2896: drop the QSKIP, host-specific state_save fixtures, explicit POSIX style for the refusal check
4a6c1badea cluster 2896: keep leading-slash paths absolute on Windows; test plugin.state_save through the command
b0ad5ebe65 cluster 2896: plugin.state_save accepts Windows drive/UNC absolute paths
$ git merge-base --is-ancestor 6d6ac18c5a HEAD ; echo $?
1                                                                                (not an ancestor)
$ git merge-base --is-ancestor HEAD 050/m0-train-60 ; echo $?
0                          (HEAD is an ancestor of train-60)
$ git rev-list --count HEAD..050/m0-train-60
220
```

The product side of the same work is absent too: `mcp_fff` grep over this worktree returns
**0 exact matches** for `ControlPathStyle` and for `controlSetHostPathStyleOverride`
(the `plugin.state_save` host-path-style API the test drives). So there is nothing in this
tree to change and nothing in this tree that can regress.

Creating `tests/src/core/ControlPathRulesTest.cpp` here to hold the fix is not an option: it
would re-add another cluster's 400-line test plus a `tests/CMakeLists.txt` registration, and
it would collide add/add with the copy that already sits on the train.

**Missing prerequisite:** a base that contains the file — a lane based on
`050/m0-train-60` (or later), or a freshen note authorising `git merge 050/m0-train-60`.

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

Three lines, no test semantics touched, no assertion changed. The regression that proves it
is the pair of Qt 5 guards above, which are red on the offending file (EXIT=1, three
findings) and green once the explicit type is named — and, on a Qt 5 host, the target
itself compiles. On this box the red half is `logs/guards-1.log` (EXIT=1) and the green
half is R3/R4 in `logs/repro-1.log` (EXIT=0 twice).

## 7. Test matrix (procedure step 3)

The defect is a compile-time overload resolution, so the matrix is about *builds*, not
runtime paths:

| dimension | case | status here |
|---|---|---|
| normal path | Qt 6 tree (this box, Qt 6.12): `QStringList` is a `QList<QString>` specialisation, 2 candidates, compiles | `repro-2.log`: clang++ EXIT=0, g++ EXIT=0 on the *same* bare-brace source |
| failure path | Qt 5 tree (CI `windows-arm64`, deps-msys2-clangarm64): 4 candidates, ambiguous | reproduced, both compilers, `repro-1.log` EXIT=1 |
| exhaustion / reconfiguration | `#if defined(Q_OS_WIN)` vs `#else`: each host compiles one branch; both branches carry the defect | both lines flagged, `guards-1.log` |
| audio-thread constraints | not applicable — the change is a test fixture constructor, no render code, no allocation on any audio path | n/a |
| supported-platform build | Qt 5.15 + clang (CI), Qt 5.15 + gcc, Qt 6.12 + clang/gcc: the explicit-type spelling must be accepted by all four | R3/R4 (Qt 5) EXIT=0; Qt 6 spelling already used tree-wide (`QStringList{...}` appears in `src/core/BrowserCatalog.cpp:412`, `src/core/PluginPaths.cpp:88`) |

## 8. Registration and gates

No file changed in this commit, so no `tests/fork-sources.txt` /
`tests/upstream-modifications.txt` entry is due.

```
$ python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
feature-check kads-ci-c2a6f17439812f7f (base e7d694fc0, 0 changed files)
  PASS  fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace
  PASS  no-tautology / doc-figures / complexity / file-length
RESULT: PASS                                                                    EXIT=0
```

`logs/gates-1.log`.

## 9. Logs (all in `…/runs/ci-c2a6f17439812f7f.r1/logs/`)

| file | what it holds | exit codes seen |
|---|---|---|
| `repro-1.log` (+ `repro-1-bad.cpp`, `repro-1-good.cpp`) | the two CI assignment lines compiled against Qt 5.15.19, bare vs explicit type, clang and gcc | R1=1, R2=1, R3=0, R4=0 |
| `repro-2.log` | the same bare source against Qt 6.12 | clang=0, gcc=0 |
| `guards-1.log` | `Qt5QStringListBraceCheck.py` over the historical file, then over this tree | 1, 0 |
| `guards-2.log` | `Qt5QStringListAssignCheck.py` over the historical file | 1 |
| `guards-3.log` | `Qt5QStringListAssignCheck.py` over a Windows-guarded fixture, without and with a compile database (Other findings 2) | 1, 0 |
| `tree-1.log` | train-60 lines 118-130, the file's absence on HEAD, its history, the ancestry tests | git |
| `gates-1.log` | `feature_check.py` | 0 |
| `check-1.log`, `check-2.log` | `submit_check.py` before and after the report commit | 1, 1 |

The scratch trees under `…/runs/…/tmp/` that the scans ran on (`scanroot`, `guardhole`,
`repro-qt5`, `repro-qt6`) are deleted; each is one `git show <rev>:<path>` or the two
`.cpp` files above away from being rebuilt.

## Self-check

`python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> ci-c2a6f17439812f7f`
ran twice. Before the report commit (`logs/check-1.log`, `CHECK_EXIT=1`) it reported four
FAILs; after it (`logs/check-2.log`, `CHECK_EXIT=1`) one remains:

```
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-ci-c2a6f17439812f7f.md
  FAIL  tests added or changed
  PASS  gates (feature_check.py)
RESULT: FAIL - 1 item(s) to fix before submitting
```

Item by item:
- **FAIL "tests added or changed"** — **accepted, not fixed.** The only honest change this
  base admits is the three-line edit to a file that is not in it. Adding the file to make the
  counter green would re-add cluster 2896's test and conflict on the train (section 5).
- **? The regression test FAILS with the product change reverted and PASSES with it** — the
  regression is the repository's own Qt 5 guard, and it is decisive *on the offending file*,
  which I ran outside the tree: `Qt5QStringListAssignCheck.py --root $TMPDIR/scanroot`
  EXIT=1 with findings at 122/124/126 (`logs/guards-2.log`), and `Qt5QStringListBraceCheck.py`
  EXIT=1 with the same three lines (`logs/guards-1.log`); the corrected spelling compiles
  clean (R3/R4 EXIT=0, `logs/repro-1.log`). It cannot be red *inside this tree* because the
  file it would flag is not here: on this tree both guards are green (EXIT=0). No test was
  written, and no test was weakened.
- **? The test is deterministic: no wall-clock timing, sleeps or races** — the guards are
  pure source scans (plus a `-fsyntax-only` compile probe) and the reproduction is a
  compile: no timing, no sleeps, no threads. Nothing in this report depends on a clock.
- **? The fix is at the cause and complete: every caller and sibling checked** — the cause
  is one spelling, and its siblings are the other two assignments in the same function
  (122 Windows, 124 Windows, 126 POSIX). All three are named in section 6, so an owning lane
  cannot fix one and leave the other host red. The callers of the fixture
  (`theStateSaveAcceptsWindowsAbsolutePaths`) are unchanged by the spelling.
- **? No collateral damage: old projects and saved data load as before** — nothing in this
  commit runs; the recommended edit names an initialiser type and changes no data, no
  default and no assertion. `plugin.state_save`'s behaviour is untouched.
- **? If the verdict is ALREADY-FIXED or FALSE-POSITIVE: the code or contract** — verdict is
  neither. It is REAL and still live at `050/m0-train-60:tests/src/core/ControlPathRulesTest.cpp:122,124,126`,
  and the contract it breaks is quoted at
  `tests/Qt5QStringListAssignCheck.py:19-21`.

## Other findings (not fixed here)

1. **The Qt 5 guards run after the build, not before it.** Both are `add_test`ed
   (`tests/CMakeLists.txt:7213-7218`, `7221-7228`), so on a hosted job the compiler reaches
   target 4205/6944 before anyone sees the guard's one-line diagnosis. A pre-build CI step
   would have named the offending file in seconds. Infrastructure, and outside this finding's
   edit.
2. **`Qt5QStringListAssignCheck.confirm_findings` can drop a real finding — measured.**
   `tests/Qt5QStringListAssignCheck.py:346-357` discards a finding whose translation unit
   compiles clean against the *host's* Qt 5. A violation inside `#if defined(Q_OS_WIN)` is
   therefore invisible on a POSIX host. I built a one-file fixture whose only ambiguous
   assignment is Windows-guarded:

   ```
   $ python3 tests/Qt5QStringListAssignCheck.py --root $TMPDIR/guardhole --build-dir /nonexistent
   tests/src/core/WindowsOnlyProbeTest.cpp:6: bare braced list assigned to QStringList (Plan)
   Qt5QStringListAssignCheck: 1 finding(s), 1 confirmed by a Qt 5 compile            EXIT=1
   $ python3 tests/Qt5QStringListAssignCheck.py --root $TMPDIR/guardhole --build-dir $TMPDIR/guardhole-build
   Qt5QStringListAssignCheck: PASS (no bare QStringList brace assignments)            EXIT=0
   ```

   `logs/guards-3.log` — the same file, the same scan, red without a compile database and
   green with one, on a host where `Q_OS_WIN` is false. This file survived only because
   line 126, in the `#else` branch, is also ambiguous; a file whose sole violation were
   Windows-guarded would pass the guard on Linux and break `windows-arm64` exactly as this
   one did. Worth a finding of its own. **Not changed here**: the drop step exists to
   suppress scan false positives, so removing it needs evidence about which current findings
   are false positives — a separate job, and it is not the cause of this failure.
3. `6d6ac18c5a` (cluster 2896) says it "drop[s] the QSKIP", and the file it left behind
   cannot compile with Qt 5 at all, so the test it repaired has never run on the
   `windows-arm64` leg. Noted for the owning lane.
