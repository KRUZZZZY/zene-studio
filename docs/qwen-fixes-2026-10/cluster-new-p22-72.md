FALSE-POSITIVE

# Cluster new-p22-72: `resolveBakeTarget` cannot overflow `f_cnt_t` on huge samples

The finding says `src/core/ControlCommandsSampleEdit.cpp:93` casts `sampleSize()` to `f_cnt_t`
"without checking it fits, so an oversized value wraps and `frames==0` may be wrongly false/true",
"when a malformed project references an enormous sample size".

On this branch the premise is false in both of its parts. (1) The cast is a *widening* conversion:
`f_cnt_t` is `std::uint64_t` and `sampleSize()` is `std::size_t`, so there is no value of the source
type that fails to fit, and no wrap is possible on any platform this project builds for. (2) A frame
count is never a number a project states: it is the length of the buffer that was actually decoded,
so a malformed project cannot "reference an enormous sample size" without really allocating it.

No product code was changed. A "does it fit" guard before the cast would be a branch whose condition
is a compile-time constant `false`; worse, on a build where a guard *did* bite, refusing the bake
would be indistinguishable from the real zero-frame refusal the same function already reports.

## Evidence (file:line on this branch)

1. **`f_cnt_t` is 64-bit unsigned.**
   `include/LmmsTypes.h:43` — `using f_cnt_t = std::uint64_t; // standard frame-count`.

2. **`sampleSize()` is `std::size_t`, and it is the vector's own length.**
   `include/Sample.h:126` — `auto sampleSize() const -> size_t { return m_buffer->size(); }`;
   `include/SampleBuffer.h:93` — `auto size() const -> size_type { return m_data.size(); }` with
   `size_type = std::vector<SampleFrame>::size_type` (`include/SampleBuffer.h:48`).
   A conversion from `std::size_t` to `std::uint64_t` is value-preserving wherever
   `sizeof(std::size_t) <= 8`; that covers every target in this tree (x86-64, arm64, and 32-bit
   Windows/macOS where `size_t` is four bytes). The cast cannot lose frames, so `frames == 0`
   is true exactly when `sampleSize() == 0`.

3. **The cast site the finding names, at its current line.**
   `src/core/ControlCommandsSampleEdit.cpp:96` — `const auto frames = static_cast<f_cnt_t>(clip->sample().sampleSize());`,
   immediately followed by the zero check at `:97` and the "plays no source" refusal at `:99-104`.
   The same conversion appears at `:142` (`commitBake`, from `newBuffer->size()`), and in the four
   handlers at `:201`, `:251`, `:311`, `:361`; all eight sites convert the same `size_t`.

4. **A project cannot declare a frame count; the count is the decoded bytes.**
   `src/core/SampleBuffer.cpp:164` decodes the clip's Base64 source, `:183` allocates exactly
   `bytes.size() / sizeof(SampleFrame)` frames, and `:185` builds the buffer from that vector.
   `SampleBuffer::fromFile` (`:141-142`) likewise uses the decoder's own vector. The clip's saved
   state carries the source data and the authored window only; there is no frame-count attribute
   for a sample clip to forge. An enormous *buffer* would have to be really decoded into memory.

5. **Even an absurd window in a malformed project is clamped to the real buffer.**
   `src/core/SampleClip.cpp:876-879` (`setSampleWindow`) and `:484-486` (`replaceSample`) both run
   `SampleWindow::clamped(window.sourceIn, window.sourceOut, frames)` with
   `frames = static_cast<f_cnt_t>(m_sample.sampleSize())`, and `SampleWindow` stores `f_cnt_t`
   (`include/SampleWindow.h:49-50`). A window beyond the buffer therefore cannot exist at
   `resolveBakeTarget`; a trimmed window is refused there on purpose (`:104-113`).

6. **The sibling resolver tests emptiness on the `size_t` directly, and means the same thing.**
   `src/core/ControlCommandsSampleStereo.cpp:109` — `if (sample->sample().sampleSize() == 0)`.
   That is the same predicate as `frames == 0` after a value-preserving cast, which is why the two
   families agree; nothing needs to change for consistency.

7. **Measured on this box.** `logs/probe-1.cpp` (built with the tree's compiler, `-I include`)
   `static_assert`s `sizeof(std::size_t) <= sizeof(f_cnt_t)` and
   `numeric_limits<f_cnt_t>::max() >= numeric_limits<std::size_t>::max()`, then converts the largest
   possible sample size: `BUILD_EXIT=0`, `RUN_EXIT=0`, output
   `sizeof(size_t)=8 sizeof(f_cnt_t)=8`, `size_t_max=18446744073709551615`,
   `f_cnt_t_max=18446744073709551615`, `static_cast<f_cnt_t>(size_t_max)=18446744073709551615
   wraps_to_zero=0 differs=0`. The static_asserts are the check: a platform where a sample size
   could not fit `f_cnt_t` fails to compile this probe.

## Test matrix

No product change, so there is no RED/GREEN pair; the matrix records what the finding's paths do.

| Path | What the finding claims | Evidence on this branch | Result |
| --- | --- | --- | --- |
| Normal bake | `frames` equals the source length | `ControlCommandsSampleEdit.cpp:96`, `Sample.h:126`, `SampleBuffer.h:93`; driven by `ControlSampleOperatorTest` (all four bakers) | Frames are the buffer length; no wrap |
| Failure (empty source) | `frames == 0` "wrongly" true | `ControlCommandsSampleEdit.cpp:97-104`; asserted at `tests/src/core/ControlSampleOperatorTest.cpp:480-491` ("no source") | Refusal is correct and already tested |
| Exhaustion (huge buffer) | a project supplies an enormous size | `SampleBuffer.cpp:164,183-185` — frames come from decoded bytes; the decode itself is the allocation | Not reachable without really allocating the buffer |
| Reconfiguration (buffer swapped) | window vs. new buffer | `SampleClip.cpp:484-486` re-clamps to `SampleWindow::full(frames)`; `:142` in the baker converts `newBuffer->size()` the same way | Consistent |
| Audio thread | — | `resolveBakeTarget` is called only from the four command handlers (`ControlCommandsSampleEdit.cpp:189,241,308,351`), on the control-socket thread; no audio-path code touched | No allocation, lock or wait added |
| Platforms | 32-bit `size_t` is the risk case | Widening on 32-bit; identity on 64-bit; the probe's `static_assert` is the gate | Safe everywhere this tree builds |

## Commands run and EXIT codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-72.r1/logs/`.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| Type probe build | `g++ -std=c++20 -Wall -Wextra -I <worktree>/include <logs>/probe-1.cpp -o <logs>/probe-1.bin` | 0 | `probe-1-build.log` (empty: no warnings) |
| Type probe run | `<logs>/probe-1.bin` | 0 | `probe-1.log` (values above) |
| Build the bake tests | `cd <worktree> && cmake --build build -j 4 --target ControlSampleOperatorTest ControlSampleBakeGuardTest` | 0 | `build-1.log` |
| Run them | `cd <worktree>/build/tests && ctest -R 'ControlSampleOperatorTest\|ControlSampleBakeGuardTest' --output-on-failure` | 0 | `test-1.log` — `2/2 Test … Passed`, `100% tests passed out of 2` |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` — all eight rows PASS, `RESULT: PASS` |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p22-72` | 0 | `submit-1.log` — five PASS rows, five ASK items (answered under Self-check), `RESULT: PASS - submit` |

The two tests above are the existing coverage of the code the finding names; they were built from
this branch at `34b5e30a24` and both passed. I did not run the whole suite.

## Other findings

Unrelated to this verdict, noticed while reading the siblings; not changed here.

- `src/core/SampleClip.cpp:926-927` narrows the authored window to `int` for `Sample`'s render-time
  scratch fields (`setStartFrame`/`setEndFrame`). A source longer than `INT_MAX` frames (about 17 GB
  of `SampleFrame`) would not survive that narrowing. Unreachable with any buffer that fits memory.
- `src/core/ControlCommandsSampleStereo.cpp:87` converts `samples.size()` (`size_t`) to
  `sf_count_t` (`int64_t`), the same class of narrowing, again only past 2^63 frames.

## Self-check

1. **Regression test RED/GREEN.** Not applicable: the verdict is FALSE-POSITIVE and no product change
   was made, so there is nothing to revert. The finding's change ("validate sampleSize fits f_cnt_t")
   would add a branch that the probe shows can never be taken.
2. **Determinism.** Not applicable; no test was added. The decisive evidence is a compile-time
   property of two types (`probe-1.cpp`, `BUILD_EXIT=0`) plus the runtime values in `probe-1.log`
   (no clock, no sleep, no thread).
3. **Cause and completeness.** The finding names cast sites; all eight `size_t -> f_cnt_t` casts in
   `ControlCommandsSampleEdit.cpp` (`:96`, `:142`, `:201`, `:251`, `:311`, `:361`) and the
   `SampleClip.cpp` sites (`:484`, `:878`, `:913`) were checked: every one is value-preserving.
   The sibling resolver `ControlCommandsSampleStereo.cpp:109` compares the `size_t` to zero directly
   and needs no change. `SampleWindow`'s fields are `f_cnt_t` (`include/SampleWindow.h:49-50`), so
   the wider type the value flows into is 64-bit throughout.
4. **No collateral damage.** No code changed, so old projects load and render exactly as before, and
   no new limit can reject any caller. The refuted guard is the only thing that would have risked it.
5. **FALSE-POSITIVE evidence.** `include/LmmsTypes.h:43` (`f_cnt_t = std::uint64_t`),
   `include/Sample.h:126` and `include/SampleBuffer.h:48,93` (`size_t`, the vector's length),
   `src/core/SampleBuffer.cpp:164,183-185` (frames from decoded bytes),
   `src/core/SampleClip.cpp:484-486,876-879` (window clamped to the buffer),
   `src/core/ControlCommandsSampleEdit.cpp:96-104` (the cast and the real zero-source refusal), and
   the probe pair `probe-1-build.log` / `probe-1.log` (`EXIT=0`).
6. **Registration and gates.** No product, inherited or new file changed; the commit holds this
   report only, so `tests/fork-sources.txt` and `tests/upstream-modifications.txt` need no entry.
   Gates: `gates-1.log`, EXIT 0, all eight rows PASS.
7. **Existing coverage still green.** `test-1.log`, EXIT 0: `ControlSampleOperatorTest` (drives
   `sample.amplify/normalize/reverse/fade` through `resolveBakeTarget`, including the empty-source
   refusal at `tests/src/core/ControlSampleOperatorTest.cpp:480-491`) and `ControlSampleBakeGuardTest`
   both pass at this commit.
8. **Sibling commands.** This commit touches no `ControlCommands*`, `ControlReversibilityTable` or
   `ControlRegistry` file. No command was added, removed or altered, so `sample.amplify`,
   `sample.normalize`, `sample.reverse`, `sample.fade` and the `sample.stereo` family keep their
   ids, schemas and reversibility classes.
