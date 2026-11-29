FALSE-POSITIVE

# Cluster new-p15-127 — "The listen bus does not compile" (`src/core/MixerListen.cpp:114`)

## The finding

> `addChannelSignal` requires `gain` and `pan`, but this call supplies only four arguments. Building the
> application fails at this call.

That premise is false in the tree: the fourth-and-fifth parameters are **defaulted in the declaration**, so a
four-argument call is well-formed and supplies `gain = 1.f`, `pan = 0.f` — exactly the values the finding itself
proposes as the fix.

## Evidence in the code

| where | what it shows |
|---|---|
| `include/MixerListen.h:66-67` | `LMMS_EXPORT void addChannelSignal(SampleFrame* out, MixerChannel& channel, bool afterFader, f_cnt_t frames,` / `float gain = 1.f, float pan = 0.f);` — the last two parameters have default arguments, so the four-argument call is legal. |
| `src/core/MixerListen.cpp:28` | `#include "MixerListen.h"` — the declaration above is in scope at the call. |
| `src/core/MixerListen.cpp:114` | `addChannelSignal(out, *channel, afterFader, frames);` — this is the reported call; it resolves to `gain = 1.f`, `pan = 0.f`. |
| `src/core/MixerListen.cpp:53` | the **definition**, `void addChannelSignal(..., float gain, float pan)` — C++ forbids repeating a default argument in the same scope, so the definition cannot carry them. This is what the report read as "requires `gain` and `pan`". |

## The build, run here

The named translation unit was forced to recompile (its mtime touched, no content change) so the proof is a real
compile of the reported call, not an up-to-date tree:

| # | command | EXIT | log |
|---|---|---|---|
| 1 | `cmake --build /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-127/build --target zene -j 4` | 0 | `logs/build-1.log`: `[100%] Built target zene` |
| 2 | `touch src/core/MixerListen.cpp && cmake --build <worktree>/build --target zene -j 4` | 0 | `logs/build-2.log`: `[ 12%] Building CXX object src/CMakeFiles/lmmsobjs.dir/core/MixerListen.cpp.o` then `[100%] Linking CXX executable ../zene`, `[100%] Built target zene`, `BUILD_EXIT=0` |

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-127.r1/logs/`.

## The behaviour the call produces, run here

`addChannelSignal` is reached from `mixerlisten::replaceOutput` (`src/core/MixerListen.cpp:114` → `Mixer::masterMix`),
and the existing listen-bus test pins the gain and pan the defaults supply:

| # | command | EXIT | log / result |
|---|---|---|---|
| 3 | `cmake --build <worktree>/build --target MixerListenTest -j 4` | 0 | `logs/build-3.log`: `[100%] Built target MixerListenTest` |
| 4 | `cd <worktree>/build/tests && ctest -R MixerListenTest --output-on-failure` | 0 | `logs/test-1.log`: `1/1 Test #281: MixerListenTest ... Passed 1.25 sec`, `100% tests passed out of 1`, `CTEST_EXIT=0` |
| 5 | `cd <worktree>/build/tests && ./MixerListenTest afterAndBeforeTheFader` | 0 | `logs/test-2.log`: `PASS : MixerListenTest::afterAndBeforeTheFader()`, `Totals: 3 passed, 0 failed, 0 skipped`, `TEST_EXIT=0` |

Why this pins the reported line: `tests/src/core/MixerListenTest.cpp:161` asserts the listened output is exactly
`0.125` for a `0.25` signal behind a `0.5` fader (AFL), and `:163` asserts `0.25` before the fader (PFL);
`constantAt` (`tests/src/core/MixerListenTest.cpp:100-107`) requires **both** channels to equal that level within
`1e-6`. Any gain other than `1.f` breaks the first value, any pan other than `0.f` makes the left and right
channels differ. The test passes, so the four-argument call is delivering unity gain and centred balance.

## Siblings of the changed signature, checked

`mixerlisten::addChannelSignal` has three call sites; all are consistent with the header as it is:

- `src/core/MixerListen.cpp:114` — the listen bus: four arguments, unity/centred by default (this finding).
- `src/core/HardwareIo.cpp:126` — the channel's direct out (`addChannelOutputs`, documented at `:113` as "Channel
  @a channel's direct out and hardware insert send, onto @a bus"): four arguments, so the channel reaches its direct
  out at unity and centred, which is what a direct out of that channel means.
- `src/core/HardwareIo.cpp:149` — a cue send: six arguments, `send.level` and `send.pan` passed explicitly, because
  a cue send has its own level and balance.

Both call styles compile in this tree. `logs/build-4.log` records the forced recompile (mtime touched, no content
change) of the sibling unit: `[ 12%] Building CXX object src/CMakeFiles/lmmsobjs.dir/core/HardwareIo.cpp.o`,
`[100%] Linking CXX executable ../zene`, `BUILD_EXIT=0`. There is no fourth call site (searched with the fff grep
tool, term `addChannelSignal`, at the worktree root).

## History: the mismatch never existed

- `git blame -L 60,70 include/MixerListen.h` attributes `:66-67` to `009f591b27` ("0.5.0 catch-up wave 2: hardware
  I/O, multi-output instruments and layers, ...", 2026-10-04).
- `git show 009f591b27^:src/core/MixerListen.cpp` shows the helper before that commit: an internal
  `void addListened(SampleFrame* out, MixerChannel& channel, bool afterFader, f_cnt_t frames)` called as
  `addListened(out, *channel, afterFader, frames)` — four parameters, four arguments.
- `009f591b27` is the commit that exported the helper as `addChannelSignal` for the cue sends and direct outs and
  added `gain = 1.f, float pan = 0.f` in the same edit. The export and the defaults arrived together, so no commit
  on this branch ever had a six-parameter declaration against a four-argument call.
- Both facts are reproducible: `git log -S "addChannelSignal" -- include/MixerListen.h` and
  `git log -S "float gain = 1.f" -- include/MixerListen.h` each return `009f591b27` alone, the commit whose
  `include/MixerListen.h:66-67` `git blame` names.

## Verdict

FALSE-POSITIVE. The call compiles (steps 1-2), the code it reaches produces the unity, centred listen signal the
finding asks for (steps 3-5), and the defaults have been part of the declaration since the function was exported.
No product file was changed by this job.

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** Not applicable:
  the verdict is FALSE-POSITIVE and the job changes no product file (`git status --porcelain` is empty apart from
  this report before the commit). There is no product hunk to reverse, so procedure step 4b has nothing to reverse
  and no new test was added; the finding's premise is disproved by compiling the file (step 2) and by the shipped
  test that pins the resolved gain and pan (step 5), both run here.
- **"The test is deterministic: no wall-clock timing, sleeps or races."** The evidence test is the existing
  `MixerListenTest::afterAndBeforeTheFader`, which drives `mixer.listen` / `mixer.listen_mode` through
  `ControlRegistry` and a fixed per-period signal pattern (`tests/src/core/MixerListenTest.cpp:61-88`); no timers,
  sleeps or threads. The other evidence, the forced recompile, is a compiler run, not a timing observation.
- **"The fix is at the cause and complete: every caller and sibling of what you changed was checked."** Nothing was
  changed. All three call sites of `addChannelSignal` were read and are consistent: `src/core/MixerListen.cpp:114`
  and `src/core/HardwareIo.cpp:126` take the defaults (unity, centred), `src/core/HardwareIo.cpp:149` passes a cue
  send's own `level` and `pan`. The header declaration `include/MixerListen.h:66-67` is the single place the
  defaults live, and its definition `src/core/MixerListen.cpp:53` correctly omits them.
- **"No collateral damage: old projects and saved data still load as before, and any limit or check you added does
  not hit other callers that legitimately exceed it."** No product change, no new limit or check, no saved-data
  format touched. The listen bus is interface state that is not saved with a project (`include/MixerListen.h:40-45`).
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows
  it."** `include/MixerListen.h:66-67` (default arguments `gain = 1.f, float pan = 0.f`), read against the reported
  call `src/core/MixerListen.cpp:114` and its definition `src/core/MixerListen.cpp:53`; proven by the compile in
  `logs/build-2.log` (EXIT 0) and by `MixerListenTest::afterAndBeforeTheFader` in `logs/test-2.log` (EXIT 0), which
  pins gain `1.f` and pan `0.f` through `tests/src/core/MixerListenTest.cpp:161`, `:163`.

## Gates

| # | command | EXIT | log |
|---|---|---|---|
| 6 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-127` | 0 | `logs/gate-1.log`: all eight rows PASS (`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity` "no new item in your files", `file-length` "no new item in your files"), `RESULT: PASS`, `GATE_EXIT=0` |
| 7 | the same `feature_check.py` command after this report was committed | 0 | `logs/gate-2.log`: `1 changed files`, the same eight rows PASS, `RESULT: PASS`, `GATE_EXIT=0` |
| 8 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p15-127` | 0 | `logs/check-1.log`: `commits on the branch`, `working tree clean`, `report ...`, `tests added or changed - claim-only closure`, `gates (feature_check.py)` all PASS; `RESULT: PASS - submit`, `CHECK_EXIT=0` |

## Other findings

- None in the area. The `Fontconfig error: No writable cache directories` lines in `logs/test-2.log` and the
  `hwloc/linux: failed to find sysfs cpu topology directory` line in the build logs come from the machine's
  environment, not from the product, and the tests pass with them present.
- The listen bus caps its channel scan at `mixerlisten::MaxChannels` (512, `include/MixerListen.h:49`) while mixer
  channels are an unbounded vector, so the 513th and later channels cannot be listened to. That is a stated design
  bound, not the reported defect, and is untouched here.
