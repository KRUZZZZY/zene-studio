ALREADY-FIXED

# Cluster new-p15-278 — BassBooster's implementation no longer matches its declaration

Verdict: **ALREADY-FIXED** on this branch (`bugs/qwen-new-p15-278`). The header already
declares the signature the implementation defines, and the plugin compiles and links.
No product file was changed; only this report is committed.

## The finding

`plugins/BassBooster/BassBooster.cpp:~100` was reported to define
`processImpl(InterleavedBufferView<float, 2>)` while `plugins/BassBooster/BassBooster.h:56`
still declared `processImpl(SampleFrame*, f_cnt_t)`, so "this file fails to compile". The
prescribed fix was: "Update the header declaration to match the new implementation
signature."

## Evidence

**The requested edit is already in the header.**

- `plugins/BassBooster/BassBooster.h:56` —
  `ProcessStatus processImpl(InterleavedBufferView<float, 2> inOut) override;`
- `plugins/BassBooster/BassBooster.cpp:72` —
  `ProcessStatus BassBoosterEffect::processImpl(InterleavedBufferView<float, 2> inOut)`
  (the definition the finding quotes; the old `~100` line moved to 72).

These are the only two `processImpl` occurrences in `plugins/BassBooster/`.

**Intended contract (why the view form is the right one and the pair is complete).**

- `include/Effect.h:337` — `virtual ProcessStatus processImpl(SampleFrame* buf, const f_cnt_t frames) = 0;`
  is still the `Effect` base contract for legacy plugins.
- `include/AudioPlugin.h:106` — for an *in-place* effect the ports bridge declares
  `virtual auto processImpl(InOutBufferT inOut) -> ProcessStatus = 0;`, and
  `include/AudioPlugin.h:462` (`using DefaultEffect = AudioPluginExt<Effect, AudioPortsSettings { ... .interleaved = true, .inputs = 2, .outputs = 2, .inplace = true ... }>`)
  fixes `InOutBufferT` to `InterleavedBufferView<float, 2>`.
- `include/AudioPlugin.h:319` — `auto processImpl(SampleFrame* buf, const f_cnt_t frames) -> Effect::ProcessStatus final`
  is the single legacy bridge; a migrated effect overrides only the view form. The
  `override` at BassBooster.h:56 is what the compiler checks against that contract.

**Which commit carries the fix.**

- Commit `8eaf7dcbe9cdfba6865efb35aae4c0f924cc2924` ("WIP: Part C first slice - ports infra +
  plugin migration in progress (lane killed by provider 402).") changed
  `plugins/BassBooster/BassBooster.h` and `plugins/BassBooster/BassBooster.cpp` together
  (`git show --stat 8eaf7dcbe9 -- plugins/BassBooster/`: 2 files, 9 insertions, 9 deletions).
- It is an ancestor of HEAD: `git merge-base --is-ancestor 8eaf7dcbe9 HEAD` → `ANCESTOR_EXIT=0`.
- Its parent `8eaf7dcbe9^` holds the *pre-migration* pair in both files
  (`ProcessStatus processImpl(SampleFrame* buf, const f_cnt_t frames) override;` in the
  header and `Effect::ProcessStatus BassBoosterEffect::processImpl(SampleFrame* buf, const f_cnt_t frames)`
  in the .cpp), so **no commit on this branch ever carried the mismatched pair**. The state
  the finding describes (old header, new .cpp) is the transient working-tree state of that
  killed WIP lane while it edited the two files — the header declaration the finding asks
  for was written before the commit.

**Sibling and caller check (§3).**

- Symmetric plugin: `plugins/Amplifier/Amplifier.h:47` declares
  `ProcessStatus processImpl(InterleavedBufferView<float, 2> inOut) override;` in the same
  private section, defined as `ProcessStatus AmplifierEffect::processImpl(InterleavedBufferView<float, 2> inOut)`.
  BassBooster matches the migrated family; it is not a one-off.
- Callers: only `plugins/BassBooster/BassBooster.cpp:25` and
  `plugins/BassBooster/BassBoosterControls.cpp:28` include `BassBooster.h`. Nothing else
  references the old signature, so no translation unit needs the `SampleFrame*` overload.
- The frozen pre-migration copy under `tests/reference/BassBooster/` keeps its own
  consistent `SampleFrame*` pair (`tests/reference/BassBooster/BassBooster.h:42`,
  `tests/reference/BassBooster/BassBooster.cpp:72`) and is built as the separate
  `partc_ref_bassbooster` reference module, not as the plugin. A reader who compares that
  file with the migrated `.cpp` sees exactly the "mismatch" the finding reports.

## Proof that the branch holds the fixed state (the compiler is the check)

The defect is a declaration/definition mismatch, so the check is the compile of the plugin
translation unit — a mismatched pair cannot be compiled or linked into a loadable module,
which means no test binary could observe it (brief step 2: a not-real verdict goes to
step 6).

| # | What was built | Log | EXIT |
|---|---|---|---|
| 1 | branch sources, target `bassbooster` | `logs/build-1-bassbooster.log` — `Building CXX object plugins/BassBooster/CMakeFiles/bassbooster.dir/BassBooster.cpp.o`, `Linking CXX shared module ../libbassbooster.so`, `Built target bassbooster` | 0 |
| 2 | header line 56 temporarily set back to the finding's declaration `ProcessStatus processImpl(SampleFrame* buf, const f_cnt_t frames) override;` | `logs/build-2-declaration-reverted.log` — `BassBooster.cpp:72: error: no declaration matches 'lmms::ProcessStatus lmms::BassBoosterEffect::processImpl(lmms::InterleavedBufferView<float, 2>)'` and `invalid new-expression of abstract class type 'lmms::BassBoosterEffect'` | 2 |
| 3 | header restored from the branch copy (`md5sum` of the restored file and the backup: `0ab3cf963428b296b71b7a7821b1f07c` both) | `logs/build-3-declaration-restored.log` — `Building CXX object .../BassBooster.cpp.o`, `Linking CXX shared module ../libbassbooster.so`, `Built target bassbooster` | 0 |

Step 2 reproduces the finding's error verbatim; step 1 and 3 show the branch's declaration
removes it. The tree was clean after the restore:
`git status --porcelain | wc -l` → `GIT_STATUS_LINES=0`.

## Exact commands and exit codes

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-278.r1/`.

```
# 1. branch sources build the plugin
cmake --build build --target bassbooster -j4 > .../logs/build-1-bassbooster.log 2>&1; echo EXIT=$?
EXIT=0

# 2. RED: the declaration the finding describes (temporary, backup in the log folder)
cp plugins/BassBooster/BassBooster.h .../logs/BassBooster.h.branch
sed -i '56s|.*|\tProcessStatus processImpl(SampleFrame* buf, const f_cnt_t frames) override;|' plugins/BassBooster/BassBooster.h
cmake --build build --target bassbooster -j4 > .../logs/build-2-declaration-reverted.log 2>&1; echo EXIT=$?
EXIT=2

# 3. GREEN: restore the branch's declaration
cp .../logs/BassBooster.h.branch plugins/BassBooster/BassBooster.h
git status --porcelain | wc -l
GIT_STATUS_LINES=0
cmake --build build --target bassbooster -j4 > .../logs/build-3-declaration-restored.log 2>&1; echo EXIT=$?
EXIT=0

# 4. fix commit is an ancestor of HEAD
git merge-base --is-ancestor 8eaf7dcbe9 HEAD; echo ANCESTOR_EXIT=$?
ANCESTOR_EXIT=0

# 5. gates
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-278 > .../logs/feature-check-1.log 2>&1; echo EXIT=$?
EXIT=0

# 6. completion check (ran twice: before and after the report commits)
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-278 new-p15-278 > .../logs/submit-check-1.log 2>&1; echo EXIT=$?
EXIT=0
```

`logs/feature-check-1.log` (before the report commit) and `logs/feature-check-2.log`
(after it, "1 changed files") are identical apart from that count:

```
feature-check kads-new-p15-278 (base 34b5e30a2, 0 changed files; logs in .../build/feature-check)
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

`logs/submit-check-1.log` and `logs/submit-check-2.log` both end
`RESULT: PASS - submit` with `EXIT=0`; every row is PASS:

```
PRE-SUBMIT CHECK for new-p15-278
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p15-278.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  PASS  gates (feature_check.py)
ASK (answer each in the report's 'Self-check' section, with the evidence): [5 items, answered below]
RESULT: PASS - submit
```

## Action taken

No source change: the header declaration the finding asks for is already at
`plugins/BassBooster/BassBooster.h:56`, the definition at `BassBooster.cpp:72` matches it,
and the plugin target builds and links. Nothing on the audio path was touched, no undo or
command code was touched (the `ControlCommandsSnapshot` canary is unchanged), and no test
was added because the compiler already enforces this pair on every build of the plugin —
a test binary cannot be produced from a tree with the mismatch.

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with it (exit
  codes)."** There is no product change to revert (ALREADY-FIXED). The equivalent check is
  the plugin build, and it was run both ways this session: with the declaration the finding
  describes, `cmake --build build --target bassbooster -j4` → `EXIT=2`
  (`logs/build-2-declaration-reverted.log`, `BassBooster.cpp:72: error: no declaration
  matches ...`); with the branch's declaration (restored, md5 identical to the branch copy)
  → `EXIT=0` (`logs/build-3-declaration-restored.log`). The first build of the untouched
  branch also passed, `EXIT=0` (`logs/build-1-bassbooster.log`).
- **"The test is deterministic: no wall-clock timing, sleeps or races (name the seam or
  injected values it uses)."** The check is a single C++ translation unit compiled with the
  project's flags; no timestamps, waits, threads or injected values are involved, and no
  test binary was added that could depend on them.
- **"The fix is at the cause and complete: every caller and sibling of what you changed was
  checked and stays consistent."** No fix was needed; the pair was checked anyway. Callers: only `BassBooster.cpp:25` and
  `BassBoosterControls.cpp:28` include the header, and the only two `processImpl`
  occurrences in `plugins/BassBooster/` are the matching declaration (`.h:56`) and
  definition (`.cpp:72`). Siblings: `plugins/Amplifier/Amplifier.h:47` uses the identical
  view form, and the old `SampleFrame*` form is the base contract (`include/Effect.h:337`)
  bridged once by the `final` adapter at `include/AudioPlugin.h:319`. The pre-migration
  reference copy (`tests/reference/BassBooster/`) is separate and internally consistent.
- **"No collateral damage: old projects and saved data still load as before, and any limit
  or check you added does not hit other callers that legitimately exceed it."** No file
  under `src/`, `include/`, `plugins/` or `tests/` differs from HEAD: `git status
  --porcelain` printed no lines after
  the temporary edit was restored (the header's md5 equals the branch copy's,
  `0ab3cf963428b296b71b7a7821b1f07c`). Save/load, the audio path and every other caller are
  byte-identical to the branch, so there is no behavioural or persistence delta. No limit or
  check was added.
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the
  intended contract that shows it."** `plugins/BassBooster/BassBooster.h:56` already
  declares `processImpl(InterleavedBufferView<float, 2> inOut)`, matching the definition at
  `plugins/BassBooster/BassBooster.cpp:72`; the contract that makes the view form the right
  one is `include/AudioPlugin.h:106` with `DefaultEffect` at `include/AudioPlugin.h:462` and
  the single `final` legacy bridge at `include/AudioPlugin.h:319`; the change landed in
  ancestor commit `8eaf7dcbe9` (ANCESTOR_EXIT=0).

## Other findings

- `plugins/BassBooster/BassBooster.cpp` ends without a trailing newline (`git show
  8eaf7dcbe9` records `\ No newline at end of file`). Cosmetic, outside this finding, left
  unchanged.
- I did not audit the other plugins from the same killed WIP migration commit for similar
  half-applied edits; only BassBooster was in scope here.
- Not run this session: `PluginPortsMigrationTest`, which compares every migrated module
  (including `bassbooster`) against the pre-migration reference render. Building it pulls in
  every migrated module plus the `partc_ref_*` reference modules, and the verdict here rests
  on the declaration/definition pair and the successful compile/link, not on DSP output.
