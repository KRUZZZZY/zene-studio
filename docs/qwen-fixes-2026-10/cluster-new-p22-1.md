FALSE-POSITIVE

# Cluster new-p22-1 — gain envelope `pointsJson` "out-of-bounds on invalid envelopeCount"

## Decision

FALSE-POSITIVE. The finding's trigger does not exist on this branch: a project file cannot set
`ClipEdits::envelopeCount` to anything outside `0..MaxGainPoints`. The saved envelope is a text
attribute (`gainenv`) whose only reader stops at `MaxGainPoints`, and every other writer of the
field clamps too. `pointsJson` (`src/core/ControlCommandsClipEnvelope.cpp:58-66`) is therefore a
serialiser of a value that is already bounded, and its loop cannot index past `envelope[31]`.

I changed no product file, added no control command and added no test: a regression test that
passes without a fix would be a wrong test (procedure step 4b), and the closure for a false
positive is the code reference below. `git diff --stat HEAD` on `src/`, `include/` and `plugins/`
is empty for this branch.

## Evidence (file:line on this branch)

### The array, the count, and the loop the finding names

- `include/ClipEdits.h:98-99` — `//! The envelope's bound: a fixed array, so copying ClipEdits onto
  the audio path never allocates.` / `constexpr int MaxGainPoints = 32;`
- `include/ClipEdits.h:153-155` — `//! ED-042: the gain envelope, `envelopeCount` points in tick
  order.` / `std::array<GainPoint, MaxGainPoints> envelope{};` / `int envelopeCount = 0;`
- `src/core/ControlCommandsClipEnvelope.cpp:58-66` — `pointsJson`, the loop at `:61`
  (`for (int i = 0; i < edits.envelopeCount; ++i)`).
- Its callers: `:159` and `:161` in `setEnvelope` (`after` comes from `readPoints`, `before` from
  the model) and `:171` in `getEnvelope` (`ref.clip->clipEdits()`).
- `src/core/ControlCommandsClipEnvelope.cpp:135-138` — the reader refuses anything past the bound
  before it writes: `if (points.size() > MaxGainPoints) { ...InvalidArgs... return false; }`,
  then `edits->envelopeCount = 0;`.
- `src/core/ControlCommandsClipEnvelope.cpp:141` — the only wire-side write,
  `edits->envelope[edits->envelopeCount++] = point;`, reached only after that refusal.

### A project file has no count to load

- `src/core/Clip.cpp:524-526` — the envelope is saved as text, `element.setAttribute("gainenv",
  envelopeToText(m_edits));`, only when there is one. There is no `envelopeCount` attribute in the
  file.
- `src/core/SampleClip.cpp:1165` — `loadClipEdits(_this);` from `SampleClip::loadSettings` (the
  comment at `src/core/Clip.cpp:757` records that `restoreState` calls it right after
  `loadSettings`).
- `src/core/Clip.cpp:662` — `void Clip::loadClipEdits(const QDomElement& element)`; `:708` —
  `envelopeFromText(element.attribute("gainenv"), &edits);`, the only project-file entry to a
  clip's envelope.
- `src/core/ClipEdits.cpp:130-158` — `envelopeFromText`: `:132` resets the count, `:137`
  `while (start < input.size() && edits->envelopeCount < MaxGainPoints)`, `:149` is the only
  increment, `:154` sorts the same bounded range. A `gainenv` attribute of any length parses to at
  most `MaxGainPoints` points and at least 0; it can never store a larger number.
- `src/core/ClipEdits.cpp:120-128` — `envelopeToText` (the writer of that attribute) reads the same
  count, so the round trip cannot grow it either.

### Every other writer of `envelopeCount`

A `src/` search for `envelopeCount` this session lists four writers in product code, all bounded:

| Writer | Bound |
|---|---|
| `src/core/ClipEdits.cpp:132,137,149` (`envelopeFromText`) | loop condition `< MaxGainPoints` |
| `src/core/ControlCommandsClipEnvelope.cpp:136,141` (`readPoints`) | refuses `points.size() > MaxGainPoints` at `:131` |
| `src/core/AafImportBuild.cpp:76,83` (`editsFor`) | `std::min(static_cast<int>(clip.envelope.size()), MaxGainPoints)` |
| `src/gui/clips/SampleClipOverlays.cpp:240-241,253` (`withGainPoint`) | `index == envelopeCount && envelopeCount >= MaxGainPoints` returns false |

Every remaining occurrence is a reader of the same invariant
(`src/core/ClipEdits.cpp:104,123,154`, `src/core/ControlCommandsClipEnvelope.cpp:61,144`,
`src/gui/clips/SampleClipOverlays.cpp:111-216`, `src/gui/clips/SampleClipView.cpp:344-345`,
`include/ClipEdits.h:170,178,182`).

So the out-of-range state the finding assumes ("a malformed project sets envelopeCount out of
range") has no producer. A clamp in `pointsJson` would be dead code and would change nothing that
any input can observe.

## What was run this session (the bound is exercised, not assumed)

`ClipEditsTest::parsingAnEnvelopeStopsBeforeAllocatingOverflowPoints`
(`tests/src/core/ClipEditsTest.cpp:225-266`) parses a 2,000,000-point `gainenv` attribute and
requires `QCOMPARE(edits.envelopeCount, MaxGainPoints)` at `:263`.
`ClipGainEnvelopeTest::theTextIsBoundedAndSorted`
(`tests/src/core/ClipGainEnvelopeTest.cpp:95-109`) parses `MaxGainPoints + 8` text points and
requires `envelopeCount == MaxGainPoints` at `:108`;
`ClipGainEnvelopeTest::theClipElementCarriesItOnlyWhenThereIsOne` (`:124-144`) saves and reloads
the clip element (`saveState`/`restoreState`) and compares the edits.

| Step | Command (worktree root, or `build/tests`) | Exit | Log |
|---|---|---:|---|
| Build | `cmake --build build --target zene ClipEditsTest ClipGainEnvelopeTest -j4` | 0 | `build-1.log` |
| Tests | `cd build/tests && ctest -R '^(ClipEditsTest\|ClipGainEnvelopeTest)$' --output-on-failure` | 0 | `test-1.log` — `100% tests passed out of 2` (`ClipEditsTest` 0.55 s, `ClipGainEnvelopeTest` 0.69 s) |

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-1.r1/logs/`.

## Gates

The required command is run verbatim and its unpiped exit code is recorded:

| Step | Command | Exit | Log |
|---|---|---:|---|
| Official gate | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 1 | `gate-1.log` |

It printed no table. Its own base-listing step cannot run in this lane:

```
bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2' is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12).
...
subprocess.CalledProcessError: Command '['git', '-C', '.../gate-baselines/tree', 'checkout', '-q', '--detach', '23cd3568...']' returned non-zero exit status 97.
```

I did not bypass the guard. I also could not fill the missing cache entry the way the gate would:
the whole install is a read-only mount here —
`touch ~/.local/share/zene-bunny-fix/qwen/gate-baselines/.write-probe` → EXIT=1
`Read-only file system`, and `mount` reports `/dev/nvme0n1p2 on
/home/kruzzzzy/.local/share/zene-bunny-fix type btrfs (ro,...)` (log `readonly-probe.log`). The
same refusal is in a sibling lane's log
(`/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-85.r2/logs/gates-1.log`), so this is an
environment condition, not this change.

The rows the gate would print, run directly from the same scripts with unpiped exit codes:

| Gate row | Command | Exit | Log |
|---|---|---:|---|
| fork-sources | `bash tests/fork-sources-gate.sh` | 0 | `gate-fork-sources.log` |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | 0 | `gate-all-sources.log` |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | 0 | `gate-no-upstream.log` |
| check-namespace | `tests/scripted/check-namespace` | 0 | `gate-check-namespace.log` |
| no-tautology | `bash tests/no-tautology-gate.sh` | 0 | `gate-no-tautology.log` |
| doc-figures | `python3 tests/doc-figures-gate.py` | 0 | `gate-doc-figures.log` |
| complexity (ratchet) | `bash tests/complexity-gate.sh --check` | 2 | `gate-complexity.log` — `lizard is not installed`, so the row measures nothing (same on the base, below) |
| file-length (ratchet) | `bash tests/file-length-gate.sh --check` | 0 | `gate-file-length.log` — `PASS (check mode: no regressions; baseline not written)` |

Base comparison for the two ratchet rows, from a clean checkout of the branch base: `git -C
<worktree> archive 23cd3568d9a36b46186ada831ed4f536e29749f2 | tar -x -C $TMPDIR/base-23cd3568`
(EXIT=0, `$TMPDIR` is disk-backed) and then, in that tree:

| Gate row | Command | Exit | Log |
|---|---|---:|---|
| complexity | `bash tests/complexity-gate.sh --check` | 2 | `gate-base-complexity.log` — same missing `lizard` |
| file-length | `bash tests/file-length-gate.sh --check` | 0 | `gate-base-file-length.log` — no `REGRESSION:` line |

Neither base run prints a `REGRESSION:` line, and this change adds no code line at all (it adds
this report), so no ratchet item can be new in a file this branch changed.

## Self-check

1. **Regression test fails without the change and passes with it.** No regression test is added:
   the verdict is FALSE-POSITIVE and there is no product change to revert. A test that passes
   without a fix would be a wrong test (procedure step 4b). The bound is nonetheless exercised by
   the two existing suites above (`test-1.log`, EXIT=0).
2. **Deterministic.** No new test. The two suites that pin the bound use no wall clock, no sleep
   and no thread; `ClipEditsTest::parsingAnEnvelopeStopsBeforeAllocatingOverflowPoints` uses an
   address-space `rlimit` and a prebuilt string, not timing.
3. **Fix at the cause, callers and siblings checked.** There is no fix. Every writer and reader of
   `envelopeCount` in product code is listed above and each was checked at its line; the four
   writers all bound it to `0..MaxGainPoints`, the readers only use it inside that bound.
4. **No collateral damage.** No product file changed in this branch (`src/`, `include/`,
   `plugins/` diffs are empty), so old projects load and render exactly as before and no new limit
   exists to reject another caller.
5. **FALSE-POSITIVE evidence.** `src/core/ClipEdits.cpp:130-158` (the only project-file reader,
   bounded at `:137`) with `src/core/Clip.cpp:708` (the only call), and the three other writers in
   the table above: `src/core/ControlCommandsClipEnvelope.cpp:131-141`,
   `src/core/AafImportBuild.cpp:76-83`, `src/gui/clips/SampleClipOverlays.cpp:240-253`.
6. **Sibling commands.** No command file is changed and no command is added, so there is no
   sibling to keep consistent; `tools/mcp-zene-control/zene_control/commands_snapshot.json` is
   untouched.
7. **Gates FAIL row.** `submit_check.py` reports `FAIL gates (feature_check.py)` because that
   script cannot compute its base listings in this lane (guard refusal above; the cache directory
   is read-only). I cannot repair that from inside the lane, and I did not bypass the guard. The
   eight gate rows run directly all pass except `complexity`, which cannot run without `lizard`
   on the base either.

## Other findings

- `feature_check.py` cannot run for any lane in this environment: its base cache entry for
  `23cd3568...` is missing, `~/.local/share/zene-bunny-fix` is mounted read-only
  (`readonly-probe.log`), and the git shim refuses its internal `checkout --detach`. The sibling
  lane `new-p18-85` has the identical refusal (`new-p18-85.r2/logs/gates-1.log`) and failed its
  pre-submit check on it.
- `ClipEdits` exposes `envelope`/`envelopeCount` as public fields and `Clip::setClipEdits`
  (`include/Clip.h:177`) assigns them without validation; the `0..MaxGainPoints` invariant is
  maintained by the four writers, not by the type. That is a robustness observation, not this
  finding: no input can break it today.
- `lizard` is not installed in this environment, so the complexity ratchet measures nothing on
  either side of the comparison.
