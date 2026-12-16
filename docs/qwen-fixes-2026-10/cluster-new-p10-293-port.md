FIXED

# cluster new-p10-293-port — port: a NaN pitch gate silently disabled note detection

Hand-port of the source fix `d3a2115995` (cluster new-p10-293) onto this tree; cherry-pick was not
used. The source commit could not apply here because this tree already carries the later rate guard:
`detectNotes()` refuses a nonpositive rate at `src/core/PitchTrack.cpp:230-231` (from cluster
new-p10-292), where the source tree's `detectNotes()` started directly with the decimate step. The
port keeps that guard untouched and inserts the gate normalization immediately after it. Line numbers
below are recomputed for this tree.

## Verdict: REAL, fixed at the cause

`pitchtrack::detectNotes()` takes a loudness `gate` and compares every analysis window's rms against
it with `>`. With `gate = NaN` (or either infinity) that comparison is false on every window, so the
function opened no note and returned an empty vector for clearly pitched audio — indistinguishable
from silence:

- `src/core/PitchTrack.cpp:245` `const float hz = level > gate ? pitchAt(...) : 0.f;` — false for a
  non-finite gate, so `hz` is 0; `:246` `const int key = hz > 30.f && hz < 2000.f ? keyOf(hz) : -1;`
  is then -1; `Segmenter::feed` closes the open note and opens none when `key < 0`; the loop ends
  with `segmenter.close(count)` and `notes` is empty.
- The same `> gate` test gates both onset paths, also false for a non-finite gate:
  `src/core/PitchTrack.cpp:127` (`onsetInWindow`) and `:196-197` (`Segmenter::onsetFor`'s boundary
  probe).
- The contract it broke is `include/PitchTrack.h:48-53`: notes are "held notes where … the audio is
  louder than @a gate", default gate 0.02. A gate that is not a level has no meaning under that
  contract, and the function said nothing about the unusable value.

Scope, stated honestly: the one product caller in this tree,
`src/core/ControlCommandsAudioAnalysis.cpp:96` (`clip.audio_to_midi`), passes no gate and gets the
default, so no shipped command or UI path reproduces this today. `detectNotes` is exported
(`LMMS_EXPORT`, `include/PitchTrack.h:54`), documented as a Control-thread analysis entry point, and
its behaviour with a non-finite gate contradicted that documentation, which is where the fix belongs.

## Fix (one normalization, after the existing rate guard)

- `src/core/PitchTrack.cpp:232-234` — comment + `gate = std::isfinite(gate) ? gate : DefaultGate;`,
  immediately after the `rate <= 0` guard at `:230-231` and before `decimate()`. All three gate
  comparisons (`:127`, `:196-197`, `:245`) read the parameter `gate`, so the single sanitized value
  reaches every one of them; finite gates including 0 and below-default values pass through untouched.
- `include/PitchTrack.h:36-37` — `inline constexpr float DefaultGate = 0.02f;` named once.
- `include/PitchTrack.h:54` — the default argument is now `DefaultGate` (same 0.02f value).
- `include/PitchTrack.h:48-53` — docs merged: the existing "(a positive sample rate; a nonpositive
  one yields no notes)" clause is kept, and the non-finite-gate fallback sentence is added.

## Files changed

| file | why |
| --- | --- |
| `src/core/PitchTrack.cpp` | the fix: gate normalization at `:234`, after the rate guard at `:230-231` |
| `include/PitchTrack.h` | `DefaultGate` at `:37`, default argument at `:54`, merged doc at `:48-53` |
| `tests/src/core/PitchTrackGateTest.cpp` | new regression test, extracted verbatim from `d3a2115995` (sha256 `d8d99ec98a4ec74c75fdcf6956c0821e47443b13b32bff8dcb1caef319998f6f`, identical to the source object) |
| `tests/CMakeLists.txt` | registers the target after `PitchTrackShortClipTest` (`:2013`) |
| `tests/all-sources.txt` | whole-tree manifest entry between `PitchTrackCmndBoundary.h` (`:3256`) and `PitchTrackShortClipTest` (`:3258`) |
| `tests/fork-sources.txt` | registers the new test source after `PitchTrackShortClipTest` (`:2822`) and this report (last lines) |

Both product files are fork-NEW and already registered, so no `tests/upstream-modifications.txt`
entry is needed.

## Test matrix

| path | case | result |
| --- | --- | --- |
| failure (the bug) | 440 Hz, 1 s, amplitude 0.5, `gate = NaN` | `aNaNGateStillFindsItsNote`: one note, key 69, end 44100. RED 0 notes, GREEN 1 |
| failure (sibling value) | same audio, `gate = +inf` and `gate = -inf` | `anInfiniteGateFallsBackToTheDefaultGate`: both equal the default-gate result (key, start, end). RED 0 notes, GREEN 1 |
| fallback is the default, not zero | 440 Hz at amplitude 0.01 (rms 0.0071 < 0.02), `gate = NaN` | `aNaNGateDoesNotLowerTheLevelBar`: empty, like the default gate |
| exhaustion / no spurious notes | 1 s of silence, `gate = NaN` | `aNaNGateDoesNotInventNotesInSilence`: empty |
| normal path, chosen finite gate | same quiet tone, `gate = 0.005` (below the default) | `aFiniteGateBelowTheDefaultIsHonoured`: one note, key 69 — finite gates are not raised or refused |
| normal path, unchanged | default gate on held tone, onset, offset, legato, audio-to-MIDI | `AudioAnalysisTest`, `PitchTrackShortClipTest`, `TunerTapTest` pass |
| reconfiguration | none: `detectNotes` has no state, no command, no save format | `clip.audio_to_midi` is the only caller and passes no gate |
| audio thread | none: `include/PitchTrack.h:51` documents "Control thread"; the fix adds one `std::isfinite` ternary, no allocation, lock, wait, log or I/O | unchanged |
| supported platforms | `std::isfinite` from `<cmath>` (already included), `inline constexpr` (C++20), no Qt API, no platform path | builds with the toolchain in use (Linux, Qt 6.12) |

Determinism: fixed sines from constants (440 Hz, 44100 Hz, 1.0 s, amplitudes 0.5/0.01), exact
assertions (count, key, start, end); no clock, sleep, thread or random value.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-293-port.r3/logs/`.

| Step | Command (worktree unless noted) | EXIT | Log |
| --- | --- | --- | --- |
| extract test verbatim | `git show d3a2115995:tests/src/core/PitchTrackGateTest.cpp > tests/src/core/PitchTrackGateTest.cpp` | 0 | sha256 matches source object |
| RED build, first tries | `cmake --build build --target PitchTrackGateTest -j4` | 2 | `build-1.log`, `build-2.log` — `No rule to make target 'PitchTrackGateTest'` (stale target list after editing `tests/CMakeLists.txt`) |
| reconfigure via zene build | `cmake --build build --target zene -j4` | 0 | `build-3-reconfigure.log` — CMake regenerated (126.3 s) and relinked `zene` |
| RED build (test in place, product unchanged) | `cmake --build build --target PitchTrackGateTest -j4` | 0 | `build-4-red.log` |
| RED test | `cd build/tests && ctest -R '^PitchTrackGateTest$' --output-on-failure` | 8 | `test-1-red.log` — `FAIL! aNaNGateStillFindsItsNote() Actual (notes.size()) : 0 Expected 1` at `PitchTrackGateTest.cpp(70)`; `FAIL! anInfiniteGateFallsBackToTheDefaultGate()` at `(83)`; Totals: 5 passed, 2 failed |
| GREEN build (header includers) | `cmake --build build --target zene PitchTrackGateTest PitchTrackShortClipTest AudioAnalysisTest TunerTapTest -j4` | 0 | `build-5-green.log` |
| GREEN test family | `cd build/tests && ctest -R '^(PitchTrackGateTest\|PitchTrackShortClipTest\|AudioAnalysisTest\|TunerTapTest)$' --output-on-failure` | 0 | `test-2-green-family.log` — 4/4 passed |
| 4b, make the patch | `git diff -- src/core/PitchTrack.cpp include/PitchTrack.h > .../logs/fix.patch` | 0 | `fix.patch` (40 lines) |
| 4b, revert product code | `git apply -R .../logs/fix.patch` | 0 | `git status`: only the test/registration files modified |
| 4b, build reverted | `cmake --build build --target zene PitchTrackGateTest -j4` | 0 | `build-6-4b-red.log` |
| 4b, test reverted | `cd build/tests && ctest -R '^PitchTrackGateTest$' --output-on-failure` | 8 | `test-3-4b-red.log` — same two `FAIL!`s at `(70)` and `(83)`, Totals: 5 passed, 2 failed |
| 4b, restore | `git apply .../logs/fix.patch` | 0 | - |
| 4b, build restored | `cmake --build build --target zene PitchTrackGateTest PitchTrackShortClipTest AudioAnalysisTest TunerTapTest -j4` | 0 | `build-7-4b-green.log` |
| 4b, test restored | `cd build/tests && ctest -R '^(PitchTrackGateTest\|PitchTrackShortClipTest\|AudioAnalysisTest\|TunerTapTest)$' --output-on-failure` | 0 | `test-4-4b-green.log` — 4/4 passed |
| GREEN case detail | `cd build/tests && ./PitchTrackGateTest` | 0 | `test-5-green-cases.log` — all 5 cases PASS, Totals: 7 passed, 0 failed |
| final rebuild + family (staged tree) | `cmake --build build --target zene PitchTrackGateTest PitchTrackShortClipTest AudioAnalysisTest TunerTapTest -j4`; `cd build/tests && ctest -R '^(PitchTrackGateTest\|PitchTrackShortClipTest\|AudioAnalysisTest\|TunerTapTest)$' --output-on-failure` | 0 / 0 | `build-9-final.log`, `test-6-final.log` — 4/4 passed (`build-8-final.log` was a mistyped build path, EXIT=1, superseded) |

Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` first
EXIT=1 (`gate-1-feature-check.log`) because the new files were not yet staged (fork-sources and
all-sources-reproduce could not derive them). After `git add` of the seven changed paths, the same
command EXIT=0 (`gate-2-feature-check.log`): all eight rows PASS — fork-sources, all-sources-reproduce,
no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length.

## Callers and siblings checked

- `detectNotes` callers: `src/core/ControlCommandsAudioAnalysis.cpp:96` only; it passes no gate, so it
  keeps the default it had (`DefaultGate` is the same 0.02f literal). Its `NotFound` contract for
  silence (`:97`) is unchanged, covered by `AudioAnalysisTest::aHeldToneIsOneNote`.
- Gate comparisons inside the file: `:127` (`onsetInWindow`), `:196-197` (`Segmenter::onsetFor`) and
  `:245` (the analysis hop) all read the sanitized parameter — one place, no site left on the old path.
- `pitchAt` (`src/core/PitchTrack.cpp:83`) takes no gate; its callers
  (`src/core/ControlCommandsTuner.cpp:83`, `tests/src/core/PitchTrackCmndBoundary.h:57`) are
  untouched and `TunerTapTest` passes. The rate guard at `:230-231` precedes the gate normalization,
  so a nonpositive rate still yields no notes exactly as before.
- No other code builds a gate: no control command, no GUI field, no save/load field carries one, so
  no command family needed a matching change and no `commands_snapshot.json` row moved.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.**
  Reverted: `git apply -R fix.patch` EXIT 0, build EXIT 0 (`build-6-4b-red.log`), `ctest -R
  '^PitchTrackGateTest$'` EXIT 8 (`test-3-4b-red.log`: `FAIL!` at `PitchTrackGateTest.cpp:70` and
  `:83`, Totals: 5 passed, 2 failed). Restored: `git apply fix.patch` EXIT 0, build EXIT 0
  (`build-7-4b-green.log`), ctest EXIT 0 (`test-4-4b-green.log`, 4/4 passed;
  `test-5-green-cases.log`: 7 passed, 0 failed). The initial RED before the fix was the same failure
  (`test-1-red.log`, EXIT 8).
- **Deterministic.** No wall clock, sleep, thread, signal or random value: fixed 440 Hz sines from
  constants, two synchronous `detectNotes` calls per case, exact count/key/start/end assertions. The
  only seam is the function's own `gate` argument, which the test passes directly.
- **Fix at the cause and complete.** Cause: the parameter itself was unusable while three
  comparisons trusted it (`:127`, `:196-197`, `:245`). Normalizing it once at the entry, immediately
  after the existing rate guard (`:230-234`), covers all three sites; the named `DefaultGate`
  (`include/PitchTrack.h:37`) removes the duplicate 0.02f so the fallback and the default argument
  cannot drift. Callers and siblings checked above. No command, undo, save-format or audio-thread
  code touched.
- **No collateral damage.** `DefaultGate` is the same 0.02f literal the default argument already had,
  and every finite gate — 0, below the default (proven by
  `aFiniteGateBelowTheDefaultIsHonoured`), above it — is passed through exactly as given; no caller
  that legitimately chooses a level is rejected or raised. Only NaN and the two infinities, which
  have no meaning as a level, take the default. Silence is still empty
  (`aNaNGateDoesNotInventNotesInSilence`), and the default-gate families
  (`PitchTrackShortClipTest`, `AudioAnalysisTest`, `TunerTapTest`) pass on the final binaries
  (`test-4-4b-green.log`). No project XML, save/load or transport state is involved, so old projects
  load and render as before. Not verified: a GUI run through the agent socket — the change is inside
  a pure Control-thread function with no state, and its only product caller passes no gate.
- **Not ALREADY-FIXED / FALSE-POSITIVE**, so no `code-reference` closure is claimed: the verdict is
  backed by `src/core/PitchTrack.cpp:245` (`level > gate`) and the RED runs on this tree
  (`test-1-red.log`, `test-3-4b-red.log`).

## Other findings

- After editing `tests/CMakeLists.txt`, the first two `cmake --build build --target
  PitchTrackGateTest` runs stopped with `No rule to make target 'PitchTrackGateTest'`
  (`build-1.log`, `build-2.log`, EXIT=2) because make had resolved the target list before CMake
  regenerated it. Building `zene` first regenerated the build files (`build-3-reconfigure.log`,
  EXIT=0), after which the same command succeeds.
