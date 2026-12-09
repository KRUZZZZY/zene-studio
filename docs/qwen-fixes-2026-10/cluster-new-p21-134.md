FALSE-POSITIVE

new-p21-134: src/core/DeltaTap.cpp:38-52 (setEnabled) - enabling with frames==0

The finding says `setEnabled(true, 0)` enables the tap with an empty scratch, and that a
zero-frame block is then treated as a delta and marked non-silent. The code does take that
branch, but it is not a defect: the input cannot occur in the product, the path is
memory-safe, and the one observable side effect matches what the effect itself does. The
`assumeNonSilent` call the finding names no longer exists (it was removed in cluster
new-p18-24).

## Evidence (read this session)

### 1. `frames == 0` is unreachable from the only product caller

- `src/core/ControlCommandsDeviceParams.cpp:406` is the only non-test caller:
  `effect->deltaTap().setEnabled(on, Engine::audioEngine()->framesPerPeriod());`
- `src/core/AudioEngine.cpp:487-491`: `m_framesPerAudioBuffer` is clamped to
  `[MINIMUM_BUFFER_SIZE, MAXIMUM_BUFFER_SIZE]` and
  `m_framesPerPeriod = std::min(m_framesPerAudioBuffer, DEFAULT_BUFFER_SIZE)`.
  `include/AudioEngine.h:76-78` gives those constants as 32 / 256 / 4096, so
  `framesPerPeriod()` is at least 32.
- The GUI only reads the state: `src/gui/shell/DeviceCard.cpp:284` and `:453`, and
  `src/gui/EffectDeviceMenu.cpp:137` call `enabled()`; none calls `setEnabled`.

### 2. Called directly with 0, the code is safe

- `src/core/DeltaTap.cpp:40-45`: `needed = static_cast<std::size_t>(0) * 2 = 0` and
  `m_dry.size() >= 0` is always true, so the function only stores `m_on`; it allocates
  nothing and leaves the scratch as it was.
- `src/core/DeltaTap.cpp:57` (bus) and `:78` (planar): the delta body runs only when
  `count` / `frames * 2` is not greater than `m_dry.size()`. On a zero-frame block
  `count == 0`: the copies (`:59`, `:81-82`) and the subtraction loops (`:64-69`,
  `:85-92`) run zero iterations, so no sample is read or written outside the block. On a
  non-zero block with an empty scratch the guard returns the effect's own output
  unchanged, which is the documented contract (`include/DeltaTap.h:47-49`: "A block
  longer than the scratch (the period grew since) is passed through unchanged").
- The header's contract for the setter is "on with room for @a frames-frame blocks, or
  off" (`include/DeltaTap.h:53-54`). "Room for 0 frames" is the empty scratch, and every
  real block then takes the documented pass-through.

### 3. The only observable on a zero-frame block is the silence flag, and it is not wrong

- `src/core/DeltaTap.cpp:94` calls `buffer.updateSilenceFlags(0b11)` (the bus overload at
  `:71` calls `bus.updateAll()`).
- The effect's own `processAudioBuffer` already does `inOut.updateSilenceFlags(0b11)`
  (`src/core/Effect.cpp:285`), so the tap adds no new assumption.
- With silence tracking on, scanning a zero-frame channel is silent
  (`src/core/AudioBuffer.cpp:391-402`). With tracking off, `updateSilenceFlags` clears
  the flags, which is its documented conservative behaviour
  (`src/core/AudioBuffer.cpp:382-389`).
- The finding's `assumeNonSilent` mechanism was removed by cluster new-p18-24 (commit
  `973697b0db`, "fix(deltatap): measure the delta's silence instead of marking it
  non-silent"); the current code measures instead of assuming.

## Commands and exit codes

All run from the worktree
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-134`.

| Command | EXIT | Log |
| --- | --- | --- |
| `git log --oneline -6 -- src/core/DeltaTap.cpp include/DeltaTap.h` | 0 | `logs/git-1.log` |
| `git status --short` | 0 | `logs/git-1.log` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `logs/gates-1.log` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p21-134` (report written, not yet committed) | 1 | `logs/submit-check-1.log` |

The gates table (`logs/gates-1.log`) is 8/8 PASS: fork-sources, all-sources-reproduce,
no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity
(no new item in your files), file-length (no new item in your files); `RESULT: PASS`.

No product file was changed, so there is no regression pair to show. `submit_check.py`
accepts this claim-only closure when the verdict is FALSE-POSITIVE and no product file
changed ("claim-only closure: independent QA must verify its cited code/contract").

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it
  (exit codes).** Not applicable: there is no product change. The verdict is
  FALSE-POSITIVE, and the evidence is the code references above. `submit_check.py`
  reports "claim-only closure: independent QA must verify its cited code/contract" for
  this case.
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or
  injected values it uses).** Not applicable: no test was added. The evidence is static
  code, not a timing-dependent observation.
- **The fix is at the cause and complete: every caller and sibling of what you changed
  was checked and stays consistent.** Nothing was changed. The single product caller
  (`ControlCommandsDeviceParams.cpp:406`) and both `process` overloads
  (`DeltaTap.cpp:57`, `:78`) were checked; the GUI callers only read `enabled()`.
- **No collateral damage: old projects and saved data still load as before, and any
  limit or check you added does not hit other callers that legitimately exceed it.**
  Nothing changed, so no behaviour or data format changed.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the
  intended contract that shows it.** `include/DeltaTap.h:47-49` and `:53-54` (the empty
  scratch is the documented pass-through), `src/core/DeltaTap.cpp:40-45`, `:57`, `:78`,
  `:64-69`, `:85-92` (no out-of-range access), and `src/core/AudioEngine.cpp:487-491`
  with `include/AudioEngine.h:76-78` (the period is at least 32, so `frames == 0` never
  comes from the engine).

## Other findings

- The finding's wording ("calls assumeNonSilent") describes code that no longer exists;
  it was fixed in new-p18-24 (`973697b0db`). A patrol that re-checks this file should be
  given the current line numbers, otherwise it will keep re-reporting the old mechanism.
