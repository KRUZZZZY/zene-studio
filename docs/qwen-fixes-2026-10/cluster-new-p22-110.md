FIXED

new-p22-110: FIXED

## The finding

`local:` references with an empty remainder are reported as resolved
(`src/core/ControlProjectAssets.cpp`, historical line 120). Reported when a
project carries `<sampleclip src="local:">`.

## Verdict evidence

REAL. The code at the time of the report, `src/core/ControlProjectAssets.cpp:117-122`
before the fix:

```cpp
if (forward.startsWith(QLatin1String("local:"), Qt::CaseInsensitive))
{
    out.path = QDir::cleanPath(projectDir + QLatin1Char('/') + forward.mid(6));
    out.via = QStringLiteral("local:");
    out.resolved = QFileInfo(out.path).isAbsolute();
    return out;
}
```

For `raw == "local:"`, `forward.mid(6)` is empty, so the join produces
`projectDir + '/'`, cleaned back to `projectDir` itself. `projectDir` comes from
`QFileInfo(projectPath).absolutePath()` (`src/core/ControlProjectAssets.cpp`,
`controlScanProjectAssets`), so `QFileInfo(out.path).isAbsolute()` is true: the
reference was reported `resolved: true` with `path` = the project directory.

That contradicts the stated contract of the field it fills,
`include/ControlProjectAssets.h:71-73`: "The resolved absolute path; empty when
the value names no file that can be placed on this filesystem." `local:` carries
no path element at all, so it names no file. The false `resolved` also moves the
reference out of `unresolvedCount()` (`src/core/ControlProjectAssets.cpp:423-429`,
which counts `!embedded && !resolved`), so an agent asking "what can this machine
not place?" was told nothing while the same reference appeared under `missing`
with `path` pointing at a directory (`ProjectAssetReference::missing()`,
`include/ControlProjectAssets.h:95`).

## Fix

`src/core/ControlProjectAssets.cpp:117-129` (whole function starts at line 108):

```cpp
if (forward.startsWith(QLatin1String("local:"), Qt::CaseInsensitive))
{
    out.via = QStringLiteral("local:");
    // `local:` with nothing after it carries no path element, so it names no
    // file. Joining the empty remainder would hand back the project directory
    // itself - and mark it resolved, because that directory is an absolute
    // path (the contract wants `path` empty there: ControlProjectAssets.h).
    const QString remainder = forward.mid(6);
    if (remainder.isEmpty()) { return out; }
    out.path = QDir::cleanPath(projectDir + QLatin1Char('/') + remainder);
    out.resolved = QFileInfo(out.path).isAbsolute();
    return out;
}
```

The early return happens before the `projectDir` join and never asks
`QFileInfo::isAbsolute()`: `path` stays empty, `resolved` stays false, `via` is
`"local:"` - the rule name still says which prefix the value carried. For every
non-empty remainder the behaviour is byte-for-byte the previous behaviour.

## Regression test

`tests/src/core/ControlProjectArchiveTest.cpp:473-509`, slot
`localReferencesWithoutAPathStayUnresolved`, inserted directly after
`unresolvedSamplePrefixesStayUnresolved()` (ends line 472) and written in that
slot's shape (QTemporaryDir, document rewrite, `project.missing_assets`, per
reference JSON assertions). It writes two references in one project:
`local:` and `local:clip.wav`, with `clip.wav` on disk.

- Failure path: `local:` must be `resolved: false`, `resolved_via: "local:"`,
  `path: ""`, and the scan must report `unresolved_count == 1`.
- Normal path (positive control in the same slot): `local:clip.wav` must stay
  `resolved: true`, `resolved_via: "local:"`, `path == <dir>/clip.wav`,
  `exists: true` - proving the early return does not reject a legitimate
  remainder.

CCN of the slot is 1 (no branches); helpers used already existed
(`referenceDocument`, `referenceWithRaw`, `writeBytes`, `fakeWave`, `run`).

## Test matrix

| Path | Case | Covered by |
| --- | --- | --- |
| normal | `local:clip.wav` resolves against the project file's directory, exists | new slot, positive control; `anIntactProjectReportsNoMissingAssets` |
| failure | `local:` empty remainder: unresolved, empty path, via `local:` | new slot (RED without the fix) |
| failure | recognized prefix that cannot produce an absolute path | existing `unresolvedSamplePrefixesStayUnresolved` |
| exhaustion | reference-count cap, 64 MiB document cap, hash byte caps | existing slots in the same file (unchanged); the fix touches no cap |
| reconfiguration | sample base swapped via `ConfigManager::setWorkingDir`, restored | existing `unresolvedSamplePrefixesStayUnresolved`; `local:` never consults config |
| audio thread | not on the audio path: this TU runs inside control commands (file read, stat, hash) | `resolveAssetPath` is called only from `fillReference` (`ControlProjectAssets.cpp:179`) and `ControlCommandsImportTracks.cpp:105` |
| platform | portable API only (`QString::mid`, `QDir::cleanPath`), no Qt6-only call | built with the tree's Qt; no new include |

## Commands and EXIT codes (all run in this session, logs in the run's log folder)

RED, before the product change:

```
cmake --build .../kads-new-p22-110/build --target ControlProjectArchiveTest -j4 > .../logs/build-red-1.log 2>&1
EXIT=0
cd .../kads-new-p22-110/build/tests && ctest -R ControlProjectArchiveTest --output-on-failure > .../logs/test-red-1.log 2>&1
EXIT=8   # ControlProjectArchiveTest::localReferencesWithoutAPathStayUnresolved
         # Actual (unresolved_count): 0   Expected: 1
         # Loc: [../../tests/src/core/ControlProjectArchiveTest.cpp(492)]
```

GREEN, with the fix:

```
cmake --build .../kads-new-p22-110/build --target zene ControlProjectArchiveTest -j4 > .../logs/build-green-1.log 2>&1
EXIT=0
cd .../kads-new-p22-110/build/tests && ctest -R ControlProjectArchiveTest --output-on-failure > .../logs/test-green-1.log 2>&1
EXIT=0
```

Wider family, first run (honest record): `ctest -R "ControlProject"` exited 8
because two binaries had never been built in this tree, not because a test
failed:

```
cd .../build/tests && ctest -R "ControlProject" --output-on-failure > .../logs/test-green-family-1.log 2>&1
EXIT=8   # ControlProjectTemplateTest, ControlProjectMediaTest: "Unable to find executable"
```

After building them:

```
cmake --build .../build --target ControlProjectArchiveTest ControlProjectMediaTest ControlProjectTemplateTest -j4 > .../logs/build-reapplied-1.log 2>&1
EXIT=0
cd .../build/tests && ctest -R "ControlProject" --output-on-failure > .../logs/test-wide-reapplied-1.log 2>&1
EXIT=0   # 4/4 passed: ArchiveTest, TemplateTest, MediaTest, Events
```

Step 4b, with reversed product patch (test file left in place):

```
git diff -- src/core/ControlProjectAssets.cpp > .../logs/fix.patch
EXIT=0
git apply -R .../logs/fix.patch
EXIT=0
cmake --build .../build --target ControlProjectArchiveTest -j4 > .../logs/build-reverted-1.log 2>&1
EXIT=0
cd .../build/tests && ctest -R ControlProjectArchiveTest --output-on-failure > .../logs/test-reverted-1.log 2>&1
EXIT=8   # same slot, Actual (unresolved_count): 0, Expected: 1, .../ControlProjectArchiveTest.cpp(492)
git apply .../logs/fix.patch
EXIT=0
cd .../build/tests && ctest -R ControlProjectArchiveTest --output-on-failure > .../logs/test-reapplied-1.log 2>&1
EXIT=0
```

## Gates

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-110 > .../logs/gates-1.log 2>&1
EXIT=0
```

Table (verbatim status column): `PASS fork-sources`, `PASS all-sources-reproduce`,
`PASS no-upstream-regression`, `PASS check-namespace`, `PASS no-tautology`,
`PASS doc-figures`, `PASS complexity (no new item in your files)`,
`PASS file-length (no new item in your files)`, `RESULT: PASS`.

## Callers and siblings checked

- `resolveAssetPath` callers: `fillReference` (`src/core/ControlProjectAssets.cpp:179`)
  and `ControlCommandsImportTracks.cpp:105`. Both get the same corrected
  `Resolution`; an empty `path` is already the documented meaning of "not
  placeable" and both callers treat `resolved == false` as missing, so no
  caller sees a new state.
- `forward.mid(6)` exists nowhere else in the tree: the `local:` join has a
  single site (the one fixed). `PathUtil` resolves `Base::LocalDir` through
  `Engine::getSong()->projectFileName()` (`src/core/PathUtil.cpp:49-62`) and is
  never called for the `local:` branch here.
- Other `"local:"` producers are writers, not resolvers: `ControlCommandsCollectMedia.cpp:115`
  builds `local:` + a real file's relative path (never empty), `PathUtil.cpp:95`
  is `basePrefix`, `DataFile.cpp:1150-1152` strips the prefix with
  `remove(0, ...)` at save time - see Other findings.
- Registration: the changed product file is already a fork source
  (`tests/fork-sources.txt:2022`); the test file is already registered in
  `tests/all-sources.txt:2967` and the gate above passes.

## Items from the review round

- Unit out of the batch: `state/new-p22-110.json` does not exist
  (`ls` -> "No such file or directory"), there is no `state/rework/` directory,
  and `state/` holds only `runs/`. HEAD is `34b5e30a245fd42db92770b54f8079204dad0a45`
  on `bugs/qwen-new-p22-110`, identical to `050/m0-train-56` (FIX-BASE), so the
  worktree is based on the fix base and carries no `zene-ui` lane code: the only
  diff is the two files above. The queue dispatcher itself is outside this
  sandbox; what it would produce is what the state directory already shows.
- Remainder early-return before the join, `via` = `"local:"`, never
  `QFileInfo::isAbsolute()`: `src/core/ControlProjectAssets.cpp:117-129`.
- One slot after `unresolvedSamplePrefixesStayUnresolved` in that slot's shape:
  `tests/src/core/ControlProjectArchiveTest.cpp:473-509`.
- RED then GREEN carried in the same session with the exits above; the verdict
  is the single line `new-p22-110: FIXED` at the top of this report.

## Self-check

Answers to every ASK item from
`python3 .../qwen/submit_check.py <worktree> new-p22-110` (EXIT=0,
`RESULT: PASS - submit`; the five checks were commits on the branch, working
tree clean, report, tests added or changed, gates).

1. **"The regression test FAILS with your product change reverted and PASSES
   with it (exit codes)."** With `git apply -R logs/fix.patch` applied and the
   target rebuilt (build EXIT=0), `ctest -R ControlProjectArchiveTest` exited 8
   and the only failing function was
   `localReferencesWithoutAPathStayUnresolved`, Actual `unresolved_count` 0,
   Expected 1, `Loc: [../../tests/src/core/ControlProjectArchiveTest.cpp(492)]`
   (`logs/build-reverted-1.log`, `logs/test-reverted-1.log`). With
   `git apply logs/fix.patch` restored and rebuilt (build EXIT=0), the same
   `ctest` exited 0 (`logs/build-reapplied-1.log`, `logs/test-reapplied-1.log`).
2. **"The test is deterministic: no wall-clock timing, sleeps or races."** It
   uses no clock, sleep, timer or thread. The inputs are injected: a
   `QTemporaryDir` plus a project document written with
   `referenceDocument({"local:", "local:clip.wav"})`, and one synchronous
   `project.missing_assets` call through `ControlRegistry::invoke` (the `run`
   helper). Assertions read only that command's JSON (index, raw, resolved,
   resolved_via, path, exists, unresolved_count); nothing asserts mtime, elapsed
   time or ordering between threads. No test seam was needed because the whole
   behaviour is a pure function of the document and the directory.
3. **"The fix is at the cause and complete."** The cause was the single
   `local:` join; `forward.mid(6)` occurs nowhere else in the tree (grep for
   `mid(6)`: only `src/core/ControlProjectAssets.cpp:124`). Both callers of
   `resolveAssetPath` - `fillReference` (`ControlProjectAssets.cpp:179`) and
   `ControlCommandsImportTracks.cpp:105` - consume `resolved`/`path` and treat
   `resolved == false` with an empty path as unresolved, the state the contract
   in `include/ControlProjectAssets.h:71-73` already describes; neither gains a
   new state or a new branch. A non-empty remainder still produces byte-identical
   results, proven by the positive control in the same slot. `PathUtil`'s
   `LocalDir` handling is not on this path at all.
4. **"No collateral damage."** The changed lines only add an early return for an
   empty remainder; all other values take the previous statements unchanged. No
   limit or check was added, so no caller can be newly rejected. The wider
   family `ctest -R "ControlProject"` exited 0 with 4/4 tests
   (`test-wide-reapplied-1.log`), and the 26 QtTest functions of
   `ControlProjectArchiveTest` all pass (`test-reapplied-1.log`). Projects whose
   media is on disk resolve exactly as before, and a `local:` reference is still
   reported (with its stored `raw`), so `project.relink` can still target it by
   `raw`. The save/bundle path (`DataFile::copyResources`) is untouched.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line)
   or the intended contract that shows it."** Not applicable: the verdict is
   FIXED, and the pre-fix code that shows the defect
   (`src/core/ControlProjectAssets.cpp:117-122` at the time of the report:
   `QFileInfo(out.path).isAbsolute()` over a path equal to `projectDir`) is
   quoted under "Verdict evidence", against the contract in
   `include/ControlProjectAssets.h:71-73`.

## Other findings

- `src/core/DataFile.cpp:1150-1152` performs the same prefix strip for `local:`
  when bundling resources at save time (`resPath.remove(0, prefix.length())`).
  An empty remainder there would leave the project directory as the resource
  path, but that path is only used to copy or skip a file and reports no
  `resolved` claim, so it is outside this cluster's behaviour and was not
  changed here.
- Running `ctest -R "ControlProject"` in a fresh tree fails while
  `ControlProjectMediaTest` and `ControlProjectTemplateTest` have not been built;
  ctest reports "Unable to find executable" and exits 8. Not caused by this
  change.
