FALSE-POSITIVE

# Cluster new-p23-146 — `--bit-depth` "sets only `os`, not ExportRenderSettings"

**Verdict: FALSE-POSITIVE.** The finding's premise fails twice: `ExportRenderSettings` has no bit-depth
value to publish to, and no control-surface command reads a bit depth, so no query can disagree with the
CLI. The flag does exactly what its help text promises — the depth reaches the render — and that is
measured below, not assumed.

Finding, verbatim: "`--bit-depth` sets only `os`, not the process-wide ExportRenderSettings, unlike the
other render options … so a control-surface query of render settings disagrees with the CLI choice";
proposed fix: "call `ExportRenderSettings::setBitDepth(...)` alongside `os.setBitDepth(...)`".

## The code the finding points at

`src/core/main.cpp:988-1017` is the `--bit-depth` branch (`os.setBitDepth(...)` at `:1003`, `:1007`,
`:1011`, refusal at `:1013-1016`). It is true that it sets only `os`; what follows shows that this is the
intended contract for a bit depth and not a missing publication.

## Why it is not a defect

### 1. There is no process-wide bit depth, and no caller that would inherit one

- `include/ExportRenderSettings.h:65-113` is the whole class: `ditherMode`/`setDitherMode` (+ the bool
  pair), `loudnessReport`/`setLoudnessReport`, `srcQuality`/`setSrcQuality` and its propagation
  machinery. **No bit-depth member exists.**
- The holder's stated purpose is `include/ExportRenderSettings.h:34-64` ("**Why a process-wide holder
  exists at all**", `:42`): the `OutputSettings` a render is built from is gone when the render is, yet
  the resampler that must obey the SRC quality is built deep inside `Sample::play`, "which never sees
  one". The bit depth has no such second end — the quantiser is handed the `OutputSettings` itself.
- `include/OutputSettings.h:69` — `OutputSettings(sampleRate, bitRate, bitDepth, stereoMode)`: bit depth
  is a **required constructor argument**, so every render is told its depth at its own call site. The
  three values that *do* live in `ExportRenderSettings` are exactly the ones with defaults pulled from it
  (`include/OutputSettings.h:82`, `:83`, `:91`: dither, SRC quality, loudness report). There is no
  "caller that does not mention the bit depth" whose choice a global would have to restore.
- The depth actually written is read from that render's own settings, never from a global:
  `src/core/audio/AudioFileWave.cpp:134` (and `:172`, `:265`, `:297`), `src/core/audio/AudioFileFlac.cpp:57`,
  `:98`, `src/core/MasteringJob.cpp:409`. A search for `getBitDepth` over `src/`, `include/` returns only
  `OutputSettings::getBitDepth` (`include/OutputSettings.h:106`) and those consumers — no process-wide
  holder.

### 2. The control surface has no bit-depth field to disagree with

- `src/core/ControlCommandsExport.cpp:65-80` builds the payload of `export.get_settings`: `dither`,
  `dither_mode`, `dither_mode_choices`, `src_quality`, `src_quality_choices`, `loudness_report`. The
  group's registered ids are `export.get_settings`, `export.set_dither`, `export.set_src_quality`,
  `export.set_loudness_report` (`src/core/ControlCommandsExport.cpp:338-347`) — there is no
  `export.set_bit_depth` / `export.get_bit_depth`.
- Measured, not only read: the live instance's reply to `export.get_settings` is
  `{"dither": false, "dither_mode": "off", "dither_mode_choices": ["off", "tpdf", "noise_shaped"],
  "loudness_report": false, "src_quality": "linear", "src_quality_choices": ["linear", "sinc_fastest",
  "sinc_medium", "sinc_best"]}` — **no `bit_depth` key** (log `repro-3.log`, line 3). The existing
  committed surface test asserts the same three ids (`tests/control-export-settings.py:265`).

### 3. The CLI flag's job — get the depth into the render — is done

Two renders of the same one-bar range, measured this session (logs `repro-1.log`, `repro-2.log`):

| command | exit | `file` says |
|---|---|---|
| `zene render …/DirtyLove.mmpz -o depth16.wav --range-start 0 --range-end 768` | **0** | `WAVE audio, Microsoft PCM, 16 bit, stereo 44100 Hz` |
| the same with `--bit-depth 24` | **0** | `WAVE audio, Microsoft PCM, 24 bit, stereo 44100 Hz` |

### 4. Across a process boundary the depth already travels by design, on the command line

A render that the control surface starts is a **child process** (`src/core/ControlCommandsProject.cpp:371-408`,
`renderer.start(QCoreApplication::applicationFilePath(), arguments)`), and the control surface's chosen
depth is passed to it as `--bit-depth` (`src/core/ControlExportPresetSupport.cpp:364-382`, the
`settings.bitDepth != Depth16Bit` branch), through `controlRenderCliArguments`
(`src/core/ControlCommandsProject.cpp:555-568`). So the CLI flag *is* the mechanism that makes a
control-surface preset depth real; a one-shot `zene render` process cannot influence another process'
`export.get_settings` reply at all.

### 5. The sibling depth switch behaves the same way, on purpose

`-a / --float` (`src/core/main.cpp:1157-1160`) also sets only `os.setBitDepth(Depth32Bit)`. The depth
family has always been per-render; only the values a control-surface query reads were published
process-wide. Publishing a depth would have no reader (see 1) and no query to satisfy (see 2).

### 6. The prescribed fix is dead code, and the alternative is out of scope

`ExportRenderSettings::setBitDepth(...)` (the finding's fix) would store a value nothing reads — the
finding's own justification is the control-surface query, which does not exist. Making it exist means a
new field on `export.get_settings` and a new setter, i.e. a new control-surface capability, which a bug
fix must not add (it moves the `ControlCommandsSnapshot` canary). Neither is a defect in `--bit-depth`.

## Test matrix (why there is no regression test, and what was exercised instead)

No product file changed, so RED/GREEN and step 4b do not apply; the change set at decision time was empty
(`git diff --name-only 3436a808b6..HEAD` → 0 files, `git log --oneline 3436a808b6..HEAD` → no commits).

| path | what covers it |
|---|---|
| normal path (depth honoured) | the two renders above: 16-bit default, 24-bit with the flag, both exit 0 |
| failure path (bad depth) | `src/core/main.cpp:1013-1016` refuses a depth that is not 16/24/32 with `usageError`; unchanged, not re-exercised |
| exhaustion / reconfiguration | n/a: no allocation, no queue, no state added |
| audio-thread constraints | n/a: no process/render code touched |
| supported platforms | no product change; the gate run covers the platform-independent checks |
| control-surface query | live `export.get_settings` reply (log `repro-3.log`), and `tests/control-export-settings.py` itself, exit 0 |

## Commands and exit codes (copied from the logs named)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-146.r1/logs` (referred to as `<LOG>`).

| # | command | exit | log |
|---|---|---|---|
| 1 | `QT_QPA_PLATFORM=offscreen ./build/zene render data/projects/shorties/DirtyLove.mmpz -o <LOG>/scratch/depth16.wav --range-start 0 --range-end 768` | **0** (`EXIT16=0`) | `repro-1.log` |
| 2 | `QT_QPA_PLATFORM=offscreen ./build/zene render data/projects/shorties/DirtyLove.mmpz -o <LOG>/scratch/depth24.wav --range-start 0 --range-end 768 --bit-depth 24` | **0** (`EXIT24=0`) | `repro-2.log` |
| 3 | `QT_QPA_PLATFORM=offscreen python3 tests/control-export-settings.py "$PWD/build/zene" "$PWD/data/projects/shorties/DirtyLove.mmpz"` | **0** | `repro-3.log` |
| 4 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (before the report) | **0** (`RESULT: PASS`, 8/8 rows) | `gates-1.log` |
| 5 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (with the report in the change set) | **0** (`RESULT: PASS`, 8/8 rows) | `gates-2.log` |
| 6 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p23-146` | **0** (`RESULT: PASS - submit`) | `submit-1.log` |

No build was run and none was needed: no file under `src/`, `include/` or `plugins/` changed, so the
existing `build/zene` binary is the tree's own.

## Gates

`gates-1.log` (measured before the report existed, 0 changed files):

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

The same table with this report in the change set (`gates-2.log`, EXIT=0, "1 changed files"):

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

## Completion check

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p23-146` — run on
commit `e6e2519` (the commit that first held this report; every later commit touches this report file
only), EXIT=0 (`submit-1.log`):

```
PRE-SUBMIT CHECK for new-p23-146
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p23-146.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  PASS  gates (feature_check.py)
RESULT: PASS - submit
EXIT=0
```

No FAIL remained; the five ASK items are answered in the section below.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Not
   applicable: the verdict is FALSE-POSITIVE, so there is no product change to revert and no regression
   test to write (procedure step 2 sends a not-real finding straight to the report). The evidence that
   replaces it is the pair of measured renders (commands 1-2: `EXIT16=0`, `EXIT24=0`, 16 bit vs 24 bit in
   the file) and the live `export.get_settings` reply with no bit-depth key (command 3, `repro-3.log`).
2. **The test is deterministic.** No test was written. The checks that were run are deterministic by
   construction: the two renders are byte-for-byte repeatable (no dither, no loudness report, an explicit
   tick range), and `tests/control-export-settings.py` is the existing bounded control-surface transcript
   (no sleeps beyond its declared readiness poll; its own timeout budget).
3. **The fix is at the cause and complete: every caller and sibling checked.** No fix was made. The
   siblings were checked to reach the verdict: `--float` (`src/core/main.cpp:1157-1160`, same
   os-only behaviour), `--loudness-report` (`:1172-1186`), `--dither` (`:1195-1205`),
   `--dither-mode` (`:1206-1222`), `--src-quality` (`:1224-1242`) — each of those three published values
   has a reader in `export.get_settings` (`ControlCommandsExport.cpp:65-80`); the depth has none.
4. **No collateral damage.** Nothing changed in the product, so old projects and saved data load exactly
   as before; no limit or check was added. The worktree's only added file is this report.
5. **Verdict evidence (file:line or intended contract).** `include/ExportRenderSettings.h:65-113` (no
   bit-depth member, and `:34-64` says why the holder exists), `include/OutputSettings.h:69` and `:82-91`
   (depth is a required argument; the other three default from the holder),
   `src/core/ControlCommandsExport.cpp:65-80` and `:338-347` (the payload and the four ids — no bit depth),
   `src/core/ControlExportPresetSupport.cpp:364-382` (a control-surface depth reaches a render child as
   `--bit-depth`), `src/core/main.cpp:238-241` (the flag's documented promise: the depth *of the render*).

## Other findings

- **Not touched, not this cluster's claim.** `controlRenderCliArguments`
  (`src/core/ControlCommandsProject.cpp:555-568`) forwards `--loudness-report` and the preset's
  `--bit-depth`/`-m` to the render child, but not `--dither`, `--dither-mode` or `--src-quality`; those
  three live only in `ExportRenderSettings`, which is in-memory per process
  (`src/core/ExportRenderSettings.cpp:35-46`, atomics, no persistence). Code-level observation only — a
  dither chosen over the socket would therefore not reach a `render.render` child. I did not verify this
  at runtime and did not fix it here (different value, different direction from this finding).
