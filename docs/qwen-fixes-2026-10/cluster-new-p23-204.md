FALSE-POSITIVE

# cluster new-p23-204: Gig PatchesDialog "new members are never initialized"

Verdict: **FALSE-POSITIVE** on `bugs/qwen-new-p23-204` (HEAD `005dcb217181ec30a774f9de43400a56337095b6`).
`m_originalBank` and `m_originalProg` are initialized in the constructor, re-snapshotted in
`setup()` before the dialog is shown, and read only behind a guard that cannot run earlier. No
product change was made and none is due.

The finding names `plugins/GigPlayer/PatchesDialog.h:83` (historical line number). The two
declarations are now at `plugins/GigPlayer/PatchesDialog.h:87-88`; the initialization the finding
says is missing is at `plugins/GigPlayer/PatchesDialog.cpp:83-84`.

## 1. Both members are initialized in the only constructor

`plugins/GigPlayer/PatchesDialog.cpp:73-84`:

```cpp
PatchesDialog::PatchesDialog( QWidget * pParent, Qt::WindowFlags wflags )
	: QDialog( pParent, wflags )
{
	// Setup UI struct...
	setupUi( this );

	m_pSynth = nullptr;
	m_iChan  = 0;
	m_iBank  = 0;
	m_iProg  = 0;
	m_originalBank = 0;
	m_originalProg = 0;
```

`plugins/GigPlayer/PatchesDialog.h:49-50` declares that one constructor
(`PatchesDialog(QWidget * pParent = 0, Qt::WindowFlags wflags = QFlag(0));`) and nothing else: no
other constructor, no in-class initializers needed, private non-static members (`:79-95`), and the
class is not an aggregate (it derives from `QDialog`, which it initialises). Every `PatchesDialog`
runs lines 83-84 before any other code of the object, and a copy copies initialized values. The
finding's "the constructor does not initialize them elsewhere" is contradicted by the two lines
directly under `m_iProg`.

## 2. They are re-snapshotted before the only read

- `setup()` snapshots the live models before the dialog runs: `PatchesDialog.cpp:128-133` —
  `m_dirty = 0`, `m_bankModel = bankModel`, `m_progModel = progModel`, `m_patchLabel = patchLabel`,
  `m_originalBank = m_bankModel->value()`, `m_originalProg = m_progModel->value()`.
- The only read of either member is `PatchesDialog.cpp:280-283` in `reject()`:
  `if (m_dirty > 0) { setBankProg(m_originalBank, m_originalProg); }`.
- `m_dirty` can only become positive in `progChanged()` (`:414`), and that slot returns while
  `m_pSynth == nullptr` (`:398-401`). `setup()` sets `m_pSynth` at `:146`, i.e. after it snapshotted
  the originals at `:132-133`.
- `setBankProg()` returns while `m_pSynth == nullptr` (`:236-239`), so nothing observes a value
  before `setup()` assigned the models.
- The only production caller is `plugins/GigPlayer/GigPlayer.cpp:1964-1979`:
  `pd.setup(...)` at `:1975`, then `pd.exec()` at `:1976`. No path shows the dialog before it
  snapshots.

So even ignoring the constructor initialization, the values could not reach a use while
indeterminate. With it, they are determinate from construction onwards.

The four paths that touch the members are: construction (`:83-84`), snapshot
(`:132-133`), cancel after a preview (`:280-283`), and cancel with no preview
(`m_dirty == 0`, no read). All four are closed by the code above; nothing needs a test seam.

## 3. The declarations and the initialization landed in the same commit

`git log -S` for each symbol returns exactly one commit, `970085b6f3` (2026-10-11, "Fix GIG patch
preview (cluster new-p9-346)"), and `git blame` attributes `PatchesDialog.cpp:83-84` to it:

```
$ git log --oneline -5 -S"int m_originalBank" -- plugins/GigPlayer/PatchesDialog.h
970085b6f3 Fix GIG patch preview (cluster new-p9-346)
$ git log --oneline -5 -S"m_originalBank = 0" -- plugins/GigPlayer/PatchesDialog.cpp
970085b6f3 Fix GIG patch preview (cluster new-p9-346)
$ git blame -L 83,84 --date=short -- plugins/GigPlayer/PatchesDialog.cpp
970085b6f3 (Zachariah Markusson 2026-10-11 83) 	m_originalBank = 0;
970085b6f3 (Zachariah Markusson 2026-10-11 84) 	m_originalProg = 0;
```

That commit is an ancestor of HEAD:

```
$ git merge-base --is-ancestor 970085b6f3 HEAD; echo EXIT=$?
EXIT=0
```

`git show 970085b6f3` (`logs/evidence-2.log`) adds the two declarations to the header **and** the
two constructor assignments, the `setup()` snapshot and the `reject()` restore in one diff. No
committed revision on this branch has the members without their initialization, so the finding
describes the `.h` hunk of that commit read without its `.cpp` hunk.

## 4. Every use of the two members

`fff` `multi_grep` for `m_originalBank` and `m_originalProg` over the worktree returns exactly seven
lines: `PatchesDialog.cpp:83, 84, 132, 133, 282` and `PatchesDialog.h:87, 88`. There is no reader
outside `reject()` and no second dialog class with these members (`plugins/Sf2Player/PatchesDialog.*`
is a separate class with its own fields and is untouched). `PatchesDialog` is constructed in one
place only (`plugins/GigPlayer/GigPlayer.cpp:1967`), and the test sources only reference the class
name through the reference snapshot under `tests/reference/`.

## Commands run in this session

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-204.r1/logs`. Every command was
run with its output redirected and `EXIT=$?` appended, never piped.

| purpose | command | log | EXIT |
|---|---|---|---:|
| worktree clean before the investigation | `git status --porcelain` | `evidence-1.log` | 0 (empty output) |
| fix commit is in this branch's history | `git merge-base --is-ancestor 970085b6f3 HEAD` | `evidence-1.log` | 0 |
| who introduced the members / their init | `git log -S"int m_originalBank"`, `git log -S"m_originalBank = 0"`, `git blame -L 83,84` | `evidence-1.log` | 0 |
| the introducing commit, both files | `git show 970085b6f3 -- plugins/GigPlayer/PatchesDialog.h plugins/GigPlayer/PatchesDialog.cpp` | `evidence-2.log` | 0 |
| compile check of the two files named by the finding | `cmake --build /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-204/build --target gigplayer -j4` | `build-1.log` | 0 |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-204` | `gate-feature-1.log` | 0 |
| commit of this report | `git add docs/qwen-fixes-2026-10/cluster-new-p23-204.md && git commit -m "docs(new-p23-204): FALSE-POSITIVE verdict ..."` | `commit-1.log` | 0 |
| completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-204 new-p23-204` | `submit-1.log` | 0 |

`gate-feature-1.log` (base `005dcb217`, 0 changed files at the time):

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

`build-1.log` ends with `[100%] Built target gigplayer` / `EXIT=0`, so the file that holds the
initialization compiles at HEAD.

`submit-1.log`, the completion check on commit `f0fa67ca0e`, has no FAIL row:

```
PRE-SUBMIT CHECK for new-p23-204
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p23-204.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  PASS  gates (feature_check.py)
RESULT: PASS - submit
EXIT=0
```

## Why there is no red/green pair

The verdict is a claim-only closure: the defect the finding describes does not exist at HEAD, so
there is no product change to make and no test whose red/green pair could prove one. Adding a test
for an absent defect would assert current behaviour, not a fix. The existing coverage for the
member's use is `PluginPortsMigrationTest::gigPatchDialogPreviewsSelectedProgram`
(`tests/src/plugins/PluginPortsMigrationTest.cpp:7074`): it clicks the real "Choose patch" button,
previews a program through the instrument models, calls `reject()`, and asserts at `:7145-7147` that
the models came back to the originals — the `reject()` path that reads `m_originalBank` /
`m_originalProg` at `PatchesDialog.cpp:282`. That test was not modified and not run here: its target
depends on the port-test plugin modules, which this build tree does not have (it held no plugin
modules before this session; the only module this session built is `libgigplayer.so`).

## Self-check

1. **Regression test fails reverted, passes with the fix.** Not applicable: no product change was
   made (`git show --stat` of the report commit lists only this file), so there is no red/green
   pair. The claim is closed on code and history, which the manifest records as a `code-reference`.
2. **The test is deterministic.** No test was added; the evidence is static source (`PatchesDialog.cpp`
   `:83-84, :128-133, :236-239, :280-283, :398-414`), the caller (`GigPlayer.cpp:1964-1979`) and
   `git log`/`blame`. There is no timing, sleep or race in any of it.
3. **Fix at the cause and complete; callers and siblings checked.** There is nothing to fix. All
   seven uses of the two members are listed in section 4; the class has one constructor and one
   production construction site, and the sibling `Sf2Player::PatchesDialog` is a different class
   that this change does not touch.
4. **No collateral damage.** No product file was edited (`git status --porcelain` was empty before
   the report and contains only this report afterwards), so no saved project, loader path, limit or
   check changes. No control command and no audio-thread code was touched, so the
   `ControlCommandsSnapshot` canary and the realtime rules are untouched.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** The code that shows it:
   `plugins/GigPlayer/PatchesDialog.cpp:83-84` (constructor initializes both),
   `plugins/GigPlayer/PatchesDialog.cpp:132-133` (snapshot before `exec()`), and
   `plugins/GigPlayer/PatchesDialog.cpp:280-283` with `plugins/GigPlayer/GigPlayer.cpp:1964-1979`
   (only read, reachable only after `setup()`); the declarations sit at
   `plugins/GigPlayer/PatchesDialog.h:87-88` and were introduced together with that initialization
   by `970085b6f3`, an ancestor of HEAD (`EXIT=0`).

## Other findings

Not fixed here, because both are outside the finding and a product change would turn this
claim-only closure into a fix job that needs its own red/green test.

- `m_dirty` is declared at `plugins/GigPlayer/PatchesDialog.h:90` and is not initialized in the
  constructor (`PatchesDialog.cpp:79-84`). It is set to `0` at the top of `setup()`
  (`PatchesDialog.cpp:128`), and the only caller runs `setup()` before `exec()`
  (`GigPlayer.cpp:1975-1976`), so the production path never reads it indeterminate; a programmatic
  `reject()` on a dialog that was never set up would.
- `setup()` dereferences its first parameter without a null check (`PatchesDialog.cpp:157`,
  `m_pSynth->gig.GetFirstInstrument()`), while the caller can pass `nullptr` when no file state is
  published (`GigPlayer.cpp:1973-1975`). The patch button is only enabled with a file loaded, so
  this is not reachable from the UI today.
