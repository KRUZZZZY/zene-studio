IMPLEMENTED

# Cluster Q050-336 — Correct ALSA capture support documentation

Docs unit, L15, member R-recording-62. `docs/KNOWN-LIMITATIONS.md:942` still said the default
Linux ALSA backend had **no capture path at all** and that recording needed JACK or SDL. That
was the 2026-09-19 audit's measurement; the 0.3.0 capture path replaced it, and R2.3
(2026-09-29) moved the publisher so JACK, SDL and PortAudio feed the same path. The bullet now
describes the implemented ALSA capture thread (`AudioAlsa::openCapture()`,
`std::thread(&AudioAlsa::captureLoop, this)`, `snd_pcm_readi`, `publishCaptured` into
`AudioInputPath`), the verified bounds (**128 capture channels** = `AudioInputPath::MaxChannels`,
**64 simultaneous record routes** = `MultiTrackRecorder::MaxRoutes`) with the commands that
refuse and report them, JACK's capture as a **separate** case (process callback, live
`jackd -d dummy` proof `ControlJackCapture`), the three backends with no capture path, and the
hardware half that is reported rather than assumed. The manual's Recording section gains a
paragraph with the same facts for a Linux user, and the 2026-09-28 `docs/CAPTURE-LIMITS.md`
conclusion gets a dated **Superseded 2026-11-04 (Q050-336)** note. The new docs gate
`AlsaCaptureDocs` reads the code constants and the `record.*` sources and holds the pages to
them; `AlsaCaptureDocsSelfTest` proves the gate refuses eight mutations. Docs and test only: no
command, schema, undo class, project format, GUI or audio-path change.

## Acceptance

Commands were run in this worktree; logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/Q050-336.r1/logs/`.

| # | Criterion | Evidence (test, what it proves) | Command | Exit |
|---|---|---|---|---|
| 1 | `KNOWN-LIMITATIONS.md` no longer says ALSA has no capture path; it describes the implemented ALSA capture thread and verified limits | `AlsaCaptureDocs` requires the capture-thread sentence (`AudioAlsa::openCapture()`, `snd_pcm_readi`, `publishCaptured` into `AudioInputPath`), the two numbers parsed from `AudioInputPath::MaxChannels` and `MultiTrackRecorder::MaxRoutes`, the refusing commands (`record.input_set`, `record.arm_track`) and the reporting one (`record.input_get_state`), the hardware-bound sentence and a dated correction; it also sweeps the three retired claims. Reverting the three docs hunks fails it with 27 checks, `docs/KNOWN-LIMITATIONS.md:944: the retired claim is back as a current statement: 'no capture path at all'` among them. The limit **behaviour** is held by `RecordingInputPathTest` (channel and route refusals against those constants) and `CapturePublisherTest` (a captured block through `publishCaptured` into the N-channel path and the stereo bus); `AudioAlsaCaptureErrorTest` drives the ALSA capture open path on the null device | `ctest -R "AlsaCaptureDocs" --output-on-failure` (`ctest-green-2.log`; reverted `ctest-red-1.log`); `ctest -R "RecordingInputPathTest\|CapturePublisherTest" --output-on-failure` (`ctest-engine-2.log`); `ctest -R AudioAlsaCaptureErrorTest --output-on-failure` (`ctest-alsa-1.log`); direct `python3 tests/alsa-capture-docs-agree.py` (`alsa-docs-1.log`) | 0; reverted 8; 0; 0; 0 |
| 2 | A documentation check ties capture claims to AudioAlsa and recording command behavior; JACK capture status is stated separately | `AlsaCaptureDocs` fails unless the code anchors exist (`AudioAlsa.cpp`: openCapture, the capture thread construction, `captureLoop`, `snd_pcm_readi`, the publish call; `AudioJack.cpp`: its publish call; `ControlCommandsRecordingInput.cpp`: `record.input_get_state` with `max_channels`/`route_capacity` and `record.input_set`'s schema bound `integerProperty(AudioInputPath::MinChannels, AudioInputPath::MaxChannels)`; `ControlCommandsRecordingRoutes.cpp`: `record.arm_track` and `.arg(MultiTrackRecorder::MaxRoutes)`), unless the docs' numbers equal the parsed constants, and unless `**JACK is a separate case:**` with `ControlJackCapture` is present. `AlsaCaptureDocsSelfTest` refuses eight controls, each one mutation of a copied tree | `ctest -R "AlsaCaptureDocs" --output-on-failure` (`ctest-green-1.log`, `ctest-green-2.log`); `python3 tests/alsa-capture-docs-agree.py --self-test` (`alsa-docs-selftest-1.log`) | 0; 0 |

Test efficacy, seen in this session: with the three docs files reverted to base by
`git apply -R docs-change.patch` (the gate, its CMake registration and the fork-sources line
left in place), `ctest -R "AlsaCaptureDocs$"` exited **8** with **27 checks failed**
(`ctest-red-1.log`), the old claim at `KNOWN-LIMITATIONS.md:944` included. Restored with
`git apply docs-change.patch`, `ctest -R "AlsaCaptureDocs"` passed 2/2, exit **0**
(`ctest-green-2.log`). `AlsaCaptureDocsSelfTest` refused all eight controls, exit **0**
(`alsa-docs-selftest-1.log`).

Gates: `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` — all eight rows
PASS, exit **0**; `python3 tests/doc-figures-gate.py` — exit **0** (`doc-figures-1.log`);
`bash tests/fork-sources-gate.sh` — exit **0** (`fork-sources-1.log`);
`bash tests/all-sources-reproduce.sh` — exit **0** (`all-sources-1.log`). No command file changed
(`ControlCommands*`, the registry, the reversibility table), so the command snapshot and the A16
histogram needed no update; the brief's `snapshot_live.py` path does not exist in this checkout
(`snapshot-1.log`, exit 2), and with no metadata change a regeneration would rewrite the same file.

## Round 2 — the gate's own complexity ratchet

The external check on round 1 found one regression: `check_bounds` in
`tests/alsa-capture-docs-agree.py` measured CCN 11 (target 10). The two nested loops with their
`bound is None or claimed is None` tests are now `check_bounds` (two loops, CCN 3) driving
`check_one_bound` (one constant against one page, CCN 4); every function in the file is at or
under CCN 6 (`main` and `check_forbidden` measure 6). Verified with the real tool, not an estimate: `PATH=/tmp/lzvenv/bin:$PATH bash
tests/complexity-gate.sh --check` exited **0** with lizard installed in a throwaway venv
(`complexity-2.log`). The default PATH here has no lizard, so that gate exits 2
(`complexity-1.log`) and the local `feature_check.py` complexity row cannot measure it; the
lizard run is the measurement. An AST counter that reproduces the checker's 11 on the pre-fix
function reports 3 and 4 after the split (`ccn-1.log`).

Re-proved after the split: with the three docs files reverted to base (`git apply -R` on
`docs-change.patch`, the gate and its registration kept), `ctest -R "AlsaCaptureDocs$"` exited
**8** with **27 checks failed** (`ctest-red-1.log` in `Q050-336.r2/logs/`); restored,
`ctest -R "AlsaCaptureDocs"` passed 2/2, exit **0** (`ctest-green-1.log`); `--self-test`
refused all eight controls, exit **0** (`alsa-docs-selftest-1.log`).

## Self-check

- **Each new test FAILS with the product change reverted, then PASSES restored.** The product
  change is prose; the test is `tests/alsa-capture-docs-agree.py`. Reverted three docs hunks only:
  `ctest -R "AlsaCaptureDocs$"` exit **8** (27 checks; round 2's `ctest-red-1.log` in
  `Q050-336.r2/logs/`, round 1's in `Q050-336.r1/logs/`). Restored: `ctest -R "AlsaCaptureDocs"`
  exit **0** (2/2; round 2's `ctest-green-1.log`, round 1's `ctest-green-2.log`). The gate's own
  `AlsaCaptureDocsSelfTest` exit **0** (`alsa-docs-selftest-1.log` in both runs).
- **Every acceptance criterion is proven by a test I ran.** Criterion 1: `AlsaCaptureDocs`
  (exit 0; reverted exit 8) for the wording and the numbers, `RecordingInputPathTest` and
  `CapturePublisherTest` (exit 0) for the limits' behaviour, `AudioAlsaCaptureErrorTest`
  (exit 0) for the capture thread's open path. Criterion 2: `AlsaCaptureDocs` (exit 0) for the
  code anchors, the number equality and the separate JACK locator; `AlsaCaptureDocsSelfTest`
  (exit 0) for the gate's own red/green control.
- **One undo step per edit, and every new or changed command has an honest reversibility
  class.** No command, schema, registry or journal file was touched. The existing classes stand:
  `record.input_set` is `true_inverse` (the previous plan is the recorded inverse),
  `record.arm_track`/`track.set_arm` are `irreversible`, `record.input_get_state` and
  `record.get_state` are `not_mutating` (`docs/RECORD-INPUTS.md` §3). No edit in this unit is a
  command call, so no undo step was added.
- **Nothing added runs on the audio thread.** The diff is Markdown, HTML, a Python docs gate and
  a CMake test registration; no C++ production file changed, so nothing new executes on the
  render or capture thread.
- **Old projects still load and render as before; new data round-trips save and load.** No
  serializer, model, command or format changed; project loading is untouched. The engine tests
  above (`RecordingInputPathTest`, `CapturePublisherTest`) ran unchanged and pass.
- **Completeness — real user and agent paths.** The user path: the manual's Recording section
  now states the bounds and the ALSA/JACK split; the project's own pages (`KNOWN-LIMITATIONS`,
  `CAPTURE-LIMITS`) carry the same numbers. The agent path is the command surface the docs name:
  `record.input_set`, `record.input_get_state`, `record.arm_track`, `record.get_state` and
  `track.set_arm`, all pre-existing and all checked by the gate's source anchors (`max_channels`,
  `route_capacity`, the `MaxChannels` schema bound, the `MaxRoutes` route bound). Edge cases
  tried: the old claim back (refused), a doc number drifted (refused), the constant moved in the
  header (refused), the JACK sentence merged into the ALSA one (refused), the manual command
  dropped (refused), the dated correction removed (refused), `captureLoop` renamed (refused), the
  record command's `max_channels` field renamed (refused).
- **Command metadata, snapshot and A16.** No command file changed, so no id, schema, description or
  reversibility class moved: the commit's file list is four files under `docs/`, plus
  `data/manual/index.html`, `tests/alsa-capture-docs-agree.py`, `tests/CMakeLists.txt` and `tests/fork-sources.txt`. The snapshot
  regeneration script named in the brief is absent from this checkout (`snapshot-1.log`, exit **2**), and with
  no metadata change the committed snapshot stays equal to the binary; `python3 tests/doc-figures-gate.py`
  exited **0** against it (`doc-figures-1.log`, 939 ids / 78 groups). `ReversibilityContractTest` was not run
  because no table row changed.
- **GUI test drives the visible control.** Not applicable: this unit adds no GUI entry point and
  changes no widget; `src/gui` is untouched.
- **Qt 5.15 / MSVC / macOS < 10.15 portability.** Not applicable to a Python gate and new prose;
  no C++ API, identifier or path handling was added, so no Qt version guard, Windows macro or
  `std::filesystem` question arises.
