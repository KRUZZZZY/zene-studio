FALSE-POSITIVE

# cluster new-p9-393: "EffectNode can leave generated effect tails marked silent"

new-p9-393: FALSE-POSITIVE

## The claim

`EffectNode::process` (src/core/RoutingChainNodes.cpp) marks its output
non-silent only when an input already carries signal, *before* the effect runs.
The finding says an effect that renders a tail (reverb, delay) from a silent
block would write samples while the output's silence flags still say "silent".

## Why it does not happen (file:line, branch HEAD 3436a808b6)

1. `src/core/RoutingChainNodes.cpp:68-100`, `EffectNode::process`: `zeroOutputs()`
   and `sumInputs()`, then `markOutputsNonSilent()` only if an input has signal
   (lines 77-84). Then the block goes to the effect:
   `m_effect->deltaTap().process(*m_effect, out)` (line 98). The pre-process
   flags are deliberately the *input's* state. The comment at lines 74-76 gives
   the reason: a sleeping effect must see a silent block so that auto-quit still
   works.
2. `src/core/DeltaTap.cpp:67-84`, `DeltaTap::process(Effect&, AudioBuffer&)`:
   with the tap off it returns `effect.processAudioBuffer(buffer)` (line 70).
   With the tap on it runs the effect, subtracts the dry signal and then calls
   `buffer.updateSilenceFlags(0b11)` (line 82), which re-measures the output.
3. `include/Effect.h:145`: `bool processAudioBuffer(AudioBuffer& inOut);` is
   **non-virtual**, so every effect goes through the base implementation:
4. `src/core/Effect.cpp:249-300`, `Effect::processAudioBuffer(AudioBuffer&)`:
   - Effect awake (the tail case: an effect is awake while its tail is still
     audible, because auto-quit has not fired yet): `processImpl(...)` renders
     into the interleaved scratch (line ~276). `toPlanar` copies the result back,
     `sanitize` runs, and then **line 285:
     `const bool silentOutput = inOut.updateSilenceFlags(0b11);`** re-scans
     channels 0/1 of the block the effect actually wrote and sets each flag from
     the samples. A tail rendered from silent input is therefore flagged
     non-silent. The same measured value also drives `handleAutoQuit` (line 292).
   - Effect asleep with silent input (lines 253-264): `silenceChannels(0b11)`
     returns a silent block. Nothing renders, so no tail exists and "silent" is
     correct. An asleep effect has, by definition, already let its tail decay
     below the auto-quit threshold.
   - Effect awake but not processing (`processBypassedImpl()`, lines 269-274):
     the hook takes no buffer (`include/Effect.h:343`
     `virtual void processBypassedImpl() {}`), so the block passes through
     unchanged and keeps the input's correct flags.
5. `src/core/AudioBuffer.cpp:370-404`, `updateSilenceFlags`: with silence
   tracking on, each selected channel is set from `MixHelpers::isSilent(buffer(ch))`.
   With tracking off, the selected channels are forced non-silent (lines
   382-388). Either way, a channel the effect wrote is never left marked silent.

So the output's silence state is already set from the effect's result, which is
exactly the fix the finding proposes. Downstream readers see post-effect flags:
the next `EffectNode` checks `source->hasAnySignal()` on this output, and
`EffectChain.cpp:525-526` and `Rack.cpp:336-337` copy `output.silenceFlags()`
into the bus. Changing the pre-process marking would break the intended
contract in the comment at RoutingChainNodes.cpp:74-76: a node fed only silence
would wake a sleeping effect downstream.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-393.r1/logs/`.

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-393 > .../logs/gates-1.log 2>&1; echo EXIT=$?` → `EXIT=0`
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
  ```
  (According to the DeepSeek worker's run, `build/feature-check/complexity.log`
  says lizard is not installed, so the complexity row passes without measuring
  anything. That does not matter here: no code changed.)
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py ... new-p9-393 > .../logs/submit-1.log 2>&1` → `EXIT=1`. This was before the report
  existed: no commit, no report, no self-check. It is rerun after the commit
  (submit-2.log).

No build or ctest was run: nothing in the product changed, and the verdict
rests on the code cited above.

## Self-check

- **Regression test fails with the fix reverted and passes with it:** not
  applicable. The verdict is FALSE-POSITIVE, there is no product change, and
  there is nothing to revert. The submit check accepts this as a claim-only
  closure.
- **Deterministic test:** not applicable (no test added). The evidence is
  static code: Effect.cpp:285, DeltaTap.cpp:82, AudioBuffer.cpp:370-404.
- **Fix at the cause and complete / callers and siblings checked:** no fix.
  Both entry points into an effect were checked:
  `Effect::processAudioBuffer(AudioBuffer&)` (Effect.cpp:249, non-virtual per
  Effect.h:145, used by EffectNode through DeltaTap.cpp:70/76), and
  `DeltaTap::process(Effect&, AudioBuffer&)`, which re-measures the flags at
  DeltaTap.cpp:82. The `AudioBus` sibling (`DeltaTap::process(Effect&, AudioBus&)`
  at DeltaTap.cpp:54-65 ends in `bus.updateAll()`) is not on the EffectNode path.
- **No collateral damage:** no product, test, gate or data file changed. Only
  this report is committed, so projects and saved data load exactly as before.
- **FALSE-POSITIVE evidence:** `src/core/Effect.cpp:285`
  (`inOut.updateSilenceFlags(0b11)` after `processImpl`) sets the output's
  silence flags from the samples the effect actually wrote, including a tail
  rendered from silent input. `src/core/DeltaTap.cpp:82` does the same on the
  delta-tap path. The pre-process marking at
  `src/core/RoutingChainNodes.cpp:77-84` is the intended input-state contract
  for auto-quit (comment at lines 74-76).

Delegation: Sonnet and Haiku were unavailable this session (plan limit). The
DeepSeek worker ran the feature_check gate once (EXIT=0, all PASS). It could not
write to the log folder from its mount namespace, so I reran the gate myself
into `logs/gates-1.log` (EXIT=0, all PASS, table above). I did the diagnosis,
report and commit myself: the job needed no build, test or code edit.

## Other findings

- The proof schema named in the brief (`schemas/proof.json` in the kads config
  directory) does not exist under `~/.config/kads`. The manifest uses the field
  names from the brief's example.
- The complexity gate passes vacuously when `lizard` is not installed
  (reported by the DeepSeek worker from `build/feature-check/complexity.log`;
  I have not verified it myself).
