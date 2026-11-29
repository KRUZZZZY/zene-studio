FALSE-POSITIVE

# Cluster new-p22-108 — `storedSizeWithinCap` accepts a stat failure

**Verdict: FALSE-POSITIVE.** The finding rests on `QFileInfo::size()` returning `-1` when
metadata cannot be read. On every Qt this product builds against, a failed stat sets the
size to **0**, not `-1`; the Qt 6.12 and Qt 5.15 documentation state the same contract.
And a path whose metadata cannot be stat'ed never reaches the gate at all: `readProjectDocument()`
refuses `!exists() || !isFile()` first. Even under the hypothetical `-1`, the file would be
refused at `QFile::open` or by the bounded reader, never loaded past the cap — the size check
is only the fast first refusal, as its own comment says. No product file is changed.

## Code evidence (line numbers on this branch)

- `src/core/ControlProjectAssetsDocument.cpp:62` — `storedSizeWithinCap()`; the finding's
  historical `src/core/ControlProjectAssets.cpp:197` moved here when the document reader was
  split out (commit `2d9a888ea4`). `:64` is the comparison the finding quotes,
  `info.size() <= MaxProjectAssetDocumentBytes`.
- `src/core/ControlProjectAssetsDocument.cpp:245` — `readProjectDocument()` refuses
  `!info.exists() || !info.isFile()` with `NotFound` **before** the gate, which is called at
  `:261`. A path whose stat failed is therefore refused there and never compared to the cap.
- `src/core/ControlProjectAssetsDocument.cpp:263-268` — a file that exists but cannot be
  opened is refused with `Refused` (`cannot read %1 (%2)`). The finding's "fails later" is a
  typed refusal, not acceptance.
- `src/core/ControlProjectAssetsDocument.cpp:78-95` — `readBoundedBody()` reads at most
  `MaxProjectAssetDocumentBytes + 1` bytes and refuses anything larger. The memory bound does
  not depend on the stat; `:58-61` and `:72-73` document the stat as "a first refusal" and the
  bounded read as the real bound. `include/ControlProjectAssets.h:172` is the 256 MiB cap.
- `src/core/ControlProjectAssetsDocument.cpp:108-117`, `:170-176` — the `.mmpz` declared-size
  refusal and the inflate cap are separate checks, untouched by the stat.

## The contract: a failed stat yields 0, never -1

- Qt 6.12 `QFileInfo::size()`: "Returns the file size in bytes. If the file does not exist or
  cannot be fetched, 0 is returned." (official Qt 6 documentation, read with the Qt
  documentation tool this session, `qfileinfo.html`, symbol `size`).
- Qt 5.15, the version hosted CI builds: the same sentence, fetched from
  `https://doc.qt.io/qt-5/qfileinfo.html` this session ("...cannot be fetched, 0 is returned").
- Qt source, verbatim copies downloaded from `https://raw.githubusercontent.com/qt/qtbase/`
  (curl exit 0, dumped with line numbers in `logs/evidence-qt.log`):
  - Qt v6.12.0 `src/corelib/io/qfilesystemengine_unix.cpp:1014`, the stat-failure branch of
    `QFileSystemEngine::fillMetaData`: `data.size_ = 0;`
  - Qt v5.15.2 has the identical statement at `:983`.
  - Qt v6.12.0 `src/corelib/io/qfileinfo.cpp:1553` shows `QFileInfo::size()` returning
    `d->metaData.size()` through `checkAttribute`, so the 0 above is what the gate reads.
- Probe on this machine (Qt 6.12.0, `logs/evidence-probe.log`, build and run EXIT=0):

| Path | `exists()` | `isFile()` | `size()` |
| --- | --- | --- | --- |
| regular `.mmp` (15 bytes) | 1 | 1 | 15 |
| missing path | 0 | 0 | 0 |
| file behind a directory with no permissions | 0 | 0 | 0 |
| `/proc/self/cmdline` (regular, size not meaningful) | 1 | 1 | 0 |
| dangling symlink | 0 | 0 | 0 |

No case returns a negative size. A path that passes `exists() && isFile()` has, by
construction, been stat'ed successfully, so its size is the real `st_size`.

- Independent precedent in this repository for the same premise:
  `docs/bunny-fixes-2026-10-05/control/batch-10.md:7-17` (cluster 5021) ruled
  "missing models report a negative byte count" FALSE-POSITIVE because `QFileInfo::size()`
  returns 0, not -1.

## Reachability and consequence

The `-1` could only come from a file engine that breaks the documented contract, for a path
that `exists()` has just reported as a regular file. Qt fills both attributes from the same
stat, and its failure branch clears the exists bit while setting the size to 0. Even if a
platform leaked `-1`, the result is still a refusal, not an over-cap load:

1. unreadable file: refused at `:263-268` with `Refused`;
2. readable file over the cap: `readBoundedBody` refuses at `:90-95` after reading at most
   cap+1 bytes;
3. readable file within the cap: read and parsed exactly as today, which is correct.

The finding's observation that "an unreadable file passes the size gate and fails later" is
true and by design: the size gate answers the size question, and `QFile::open` answers the
readability question. Nothing is accepted or allocated from it.

## Why there is no regression test for this job

A regression test must fail without a fix. There is no fix to make: a test that drives a
missing/unsearchable project path would pass on today's code (refused as `NotFound` at
`:245`), and a test that forces `-1` would have to inject a value that no supported Qt
produces, asserting a contract Qt does not have. Procedure steps 3, 4 and 4b (RED, GREEN,
reverse-patch) therefore do not apply to a FALSE-POSITIVE verdict; the decision is carried by
the code reference and the contract above. The existing regression for the gate,
`tests/src/core/ControlProjectArchiveTest.cpp:617` `anOversizedProjectIsRefusedBeforeItIsRead`,
already proves an over-cap file is refused before it is read.

## Verification matrix

| Path | Status | Evidence |
| --- | --- | --- |
| Normal project read | unaffected | gate unchanged; `anOversizedProjectIsRefusedBeforeItIsRead` and the family tests already cover it |
| Failure: path missing / stat fails | refused before the gate | `ControlProjectAssetsDocument.cpp:245-249`; probe rows 2, 3, 5 |
| Failure: file exists, unreadable | refused at open | `ControlProjectAssetsDocument.cpp:263-268` |
| Exhaustion: file over cap | refused by the bounded read | `ControlProjectAssetsDocument.cpp:78-95`; existing test `:617` |
| Reconfiguration | none | no code changed |
| Audio thread | untouched | no product file changed; no process/render/play function on any diff |
| Supported platforms | reasoning only, no build needed | Qt 5.15 and Qt 6.12 both document and implement size 0 on a failed stat |

## Commands and exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-108.r1/logs`)

| Step | Command | EXIT | Observed |
| --- | --- | --- | --- |
| Probe build | `cd logs/probe && g++ -std=c++17 -fPIC main.cpp $(pkg-config --cflags --libs Qt6Core) -o probe > build.log 2>&1` | 0 | compiled (two `-Wunused-result` warnings) |
| Probe run | `./probe > run.log 2>&1` | 0 | sizes in the table above; no negative size |
| Probe evidence log | `logs/probe` build+run captured to `logs/evidence-probe.log` | 0 | the table above |
| Qt sources fetched | `curl -sSfL .../v6.12.0/src/corelib/io/qfileinfo.cpp`, `qfileinfo_p.h`, `qfilesystemengine_unix.cpp`, `qfilesystemmetadata_p.h`, and the v5.15.2 pair | 0 each | verbatim sources; the `data.size_ = 0;` lines quoted above |
| Qt evidence log | `logs/evidence-qt.log`, built from those files | 0 | line-numbered `data.size_ = 0;` in both versions and the `size()` contract |
| Gates (baseline) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/feature-check-1.log 2>&1` | 0 | `RESULT: PASS`, all eight rows PASS, 0 changed files |
| Gates (final, with this report as the only changed file) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/feature-check-2.log 2>&1; echo EXIT=$? >> logs/feature-check-2.log` | 0 | `RESULT: PASS`, all eight rows PASS, `EXIT=0` recorded in the log |

No product file, test file, registration list, control command or undo path is changed, so no
build or ctest run is required: there is nothing new to compile and no test to add.

## Self-check

1. **Regression test fails without a fix and passes with it (exit codes).** Not applicable:
   the verdict is FALSE-POSITIVE and no product change exists to revert. Adding a test that
   passes on today's code would be a test that proves nothing, and the procedure's steps 3-4b
   are explicitly skipped for a not-real verdict. The decision is proven by
   `ControlProjectAssetsDocument.cpp:245` (the gate is unreachable after a failed stat) and by
   the Qt contract (size 0, not -1).
2. **Test deterministic; no wall-clock timing, sleeps or races.** No test is added. The
   evidence probe is a one-shot filesystem observation with fixed fixtures: a regular file, a
   missing path, a permission-closed directory, `/proc/self/cmdline` and a dangling symlink,
   with no timing, sleeps or threads. Its output and exit code are in `logs/evidence-probe.log`.
3. **Fix at the cause and complete; every caller and sibling checked.** No fix is made. The
   only caller of `storedSizeWithinCap` is `readProjectDocument()` at
   `ControlProjectAssetsDocument.cpp:261`; its siblings on the same path are `readBoundedBody`
   (`:74`), `readBoundedCompressed` (`:104`), `inflateWithinCap` (`:200`) and
   `parseStoredDocument` (`:214`), all unchanged. The hash half's own cap
   (`ControlProjectAssets.cpp`, `hashFileWithin`) is a different, streaming bound and is
   unchanged. Both callers of `readProjectDocument` — `controlScanProjectAssets`
   (`ControlProjectAssets.cpp:443`) and `controlRelinkProjectAsset`
   (`ControlProjectAssetsRelink.cpp:198`) — behave exactly as before.
4. **No collateral damage.** No file outside this report is touched: old projects load and
   render through the same code, no limit or check is added, and the `-1` branch the finding
   asks to refuse is unreachable. `git status` after the report commit is clean.
5. **FALSE-POSITIVE evidence (file:line or intended contract).** `QFileInfo::size()` returns 0
   on a failed stat (Qt 6.12 documentation and `qfilesystemengine_unix.cpp:1014`; Qt 5.15
   documentation and `qfilesystemengine_unix.cpp:983`), and
   `src/core/ControlProjectAssetsDocument.cpp:245` refuses a non-existent/non-regular path
   before the gate at `:261`. The intended contract is stated in the code itself at `:58-61`
   and `:72-73`: the stat is a first refusal and the bounded read is the real bound.

## Other findings

- A path that exists but cannot be stat'ed (for example, a project inside a directory whose
  execute permission is removed) is reported as `NotFound` "no such project file: %1"
  (`ControlProjectAssetsDocument.cpp:245-249`), although the directory entry exists. That is a
  message inaccuracy at the boundary, not the reported defect, and it is not changed here.
- The finding's confidence was already marked low; the mechanism it describes does not exist
  in Qt 5.15 or Qt 6.12.
