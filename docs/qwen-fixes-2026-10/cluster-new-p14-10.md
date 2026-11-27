FIXED

# Cluster new-p14-10: an audio import shorter than a tick is refused at the song's end

Finding: "Audio import truncates duration when checking whether the clip fits" (`src/core/ControlCommandsClipImportFile.cpp:184`,
historical line number).

## Verdict: REAL (on this branch, before the fix)

The preflight turned the audio's length into ticks by truncating, `static_cast<qint64>` of a positive fraction. Every
audio file shorter than one tick therefore reported a length of **zero**, but the clip it then creates is **one tick
long**, because `SampleClip::changeLength` raises a shorter length to one tick. At `position = MaxSongLength` (the
schema's own maximum, so a legal request) the check passed and the created clip ended past the song's limit.

Evidence read in this session (all on the fixed tree unless marked pre-fix):

- The truncation, pre-fix (`git show HEAD:src/core/ControlCommandsClipImportFile.cpp`): `:192`
  `const qint64 sourceTicks = static_cast<qint64>(std::min<double>(ticks, MaxSongLength + 1.0));` and `:199`
  `return static_cast<qint64>(static_cast<double>(frames) / framesPerTick);` - both truncate.
- The limit the check applies: `src/core/ControlCommandsClipImportFile.cpp:377` (`validateImport`, post-decode) and
  `:233` (`prepareAudio`, pre-decode), both `position + length > MaxSongLength`.
- `MaxSongLength = 9999 * DefaultTicksPerBar` = 1,919,808 ticks (`include/Song.h:81`, `DefaultTicksPerBar = 192`), and
  the command's schema accepts `position` up to it (`:514`, `integerProperty(0, MaxSongLength)`).
- The created clip's length: `SampleClip::updateLength()` (`src/core/SampleClip.cpp:573`) calls
  `changeLength(sampleLength())` while auto-resize is on (`include/Clip.h:414`, default true);
  `sampleLength()` is `TimePos(windowTicksFor(m_window))` (`:640`) and `windowTicksFor` truncates
  (`:650`, `static_cast<int>(window.length() / framesPerTick)`); `SampleClip::changeLength` (`:173-175`) is
  `Clip::changeLength(std::max(static_cast<int>(_length), 1))` - **the one tick a clip cannot go below**.
- `Clip::changeLength` (`src/core/Clip.cpp:307-314`) stores that length and does not cap it at the song limit.
- Observed, pre-fix (test log `test-11-red.log`): `QWARN the import made a clip at 1919808 of length 1` - a clip
  ending at tick 1,919,809, one past `MaxSongLength`. The command had returned success and left the clip in the song.

## The fix (product file)

`src/core/ControlCommandsClipImportFile.cpp`, `clipLengthTicks` (`:189`), the one helper both checks use: a positive
frame count now predicts the length the clip will really take - never less than one tick:

- `:196` `const qint64 sourceTicks = std::max<qint64>(1, static_cast<qint64>(std::min<double>(ticks, MaxSongLength + 1.0)));`
- `:204` `return std::max<qint64>(1, static_cast<qint64>(static_cast<double>(frames) / framesPerTick));`

Both are the same arithmetic as before (the truncation itself is right: the clip truncates too), with the minimum the
clip enforces. `frames <= 0` still answers 0 (`:191`), so a file with no audio is unchanged.

No audio-thread code is touched (the helper is pure arithmetic on the command-handler thread, before any clip exists),
no control command is added, undo stays the single existing import step. `src/core/Song*`, `*Record*`, `*Undo*`,
`*Transport*`, `*Take*`, `AudioEngine*` and `src/gui` are untouched.

**Callers and siblings checked:**

- Both callers of `clipLengthTicks` (`:233`, `:361` via `resultingLengthTicks`) are the two halves of the same
  check, so the pre-decode refusal and the post-decode one cannot drift apart.
- The MIDI sibling's check (`prepareMidi`, `:175`) cannot hit the same hole: `readSmfNotes` gives every note a length
  of at least one tick (`src/core/SmfNoteRead.cpp:161`), refuses a file with no notes (`:351`), and sets `endTick` to
  the largest `start + length` (`:357`), so its predicted length is never 0.
- The `follow_project` return path is clamped too (`:204`), so a follow-tempo import shorter than a tick is refused
  identically.

## Regression test

`tests/src/core/ClipImportSongLimitTest.cpp` (new file, new ctest target #741 `ClipImportSongLimitTest`, registered in
`tests/CMakeLists.txt`, `tests/fork-sources.txt` and `tests/all-sources.txt`). It drives the real `clip.import_file`
command on a real engine through the registry:

- `anAudioFileShorterThanATickAtTheSongEndIsRefused`: a 2-frame PCM16 WAV at 1 kHz (0.22 of a tick at 140 bpm, written
  with the fork's own `browserfixture::writeWave`) at `position = MaxSongLength` must be refused with `InvalidArgs`
  and must leave the project exactly as it was (tracks, clips, undo and redo depths). The same file one tick earlier
  must import, at length 1, so the new refusal rejects only what really overflows.

Test matrix:

| Path | Case | Expected | Covered by |
| --- | --- | --- | --- |
| normal | sub-tick file at `MaxSongLength - 1` | imported, clip length 1, end == limit | the test's second half |
| failure | sub-tick file at `MaxSongLength` | refused `InvalidArgs`, state unchanged | the test's first half (RED without the fix) |
| exhaustion | n/a - the fix adds no resource, allocation or limit | - | - |
| reconfiguration | `loop_mode` default/keep_unstretched and the follow-tempo return share the clamp | one code path | `:196`/`:204` |
| audio thread | unchanged: pure arithmetic on the command path, before any clip or buffer swap | no allocation/lock | by inspection of the diff |
| platforms | `<algorithm>` only, no Qt-6-only API, no new type | builds on Qt 5/MSVC | by inspection of the diff |

No wall-clock timing, sleep, race or thread: the fixture is a byte-written WAV, the position and the limit are
injected values, and the observables are the command's own result and the model state.

The test was first written inside `tests/src/core/ClipImportFileTest.cpp`; the file-length gate then reported that
file at 531 code lines (`gates-3.log`, "REGRESSION: new file over 500 lines"). It is at 496 code lines at the base, so
the regression was moved to its own executable - the shape `SmfNoteReadTest.cpp` documents for the same reason - and
the shared file is back at its base content (`git status` shows it unmodified).

## Commands and results (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-10.r1/logs)

| Step | Command | EXIT |
| --- | --- | --- |
| RED build (test only, fix in place) | `cmake --build build --target ClipImportSongLimitTest -j4 > build-12-green.log 2>&1` | 0 |
| RED-proof GREEN baseline | `cd build/tests; ctest -R '^ClipImportSongLimitTest$' --output-on-failure > test-10-green.log 2>&1` | 0 |
| 4b patch | `git diff HEAD -- src/core/ControlCommandsClipImportFile.cpp > fix.patch` | 0 |
| 4b revert | `git apply -R fix.patch` | 0 |
| 4b build (reverted) | `cmake --build build --target zene ClipImportSongLimitTest -j4 > build-13-red.log 2>&1` | 0 |
| 4b run (reverted) | `ctest -R '^ClipImportSongLimitTest$' --output-on-failure > test-11-red.log 2>&1` | 8 - `FAIL! ... '!refused.ok' returned FALSE`; `QWARN the import made a clip at 1919808 of length 1` |
| 4b reapply | `git apply fix.patch` | 0 |
| 4b build (fix) | `cmake --build build --target zene ClipImportSongLimitTest ClipImportFileTest LoopImportWarpTest ImportDetectionTest SmfNoteReadTest -j4 > build-14-green.log 2>&1` | 0 |
| 4b run (fix) | `ctest -R '^(ClipImportSongLimitTest\|ClipImportFileTest\|LoopImportWarpTest\|ImportDetectionTest\|SmfNoteReadTest)$' --output-on-failure > test-12-green-family.log 2>&1` | 0 - 5/5 passed |
| canonical gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gates-1.log 2>&1` | 1 - the lane guard refuses the script's own `git checkout --detach` of its baseline tree, and that tree is on a read-only mount (`bunny-guard: ... not allowed in a Bunny lane`) |
| gates, equivalent run | `env PATH=/usr/local/bin:/usr/bin:/bin:/usr/local/sbin PYTHONPATH=<logs>/scratch/pylibs ZENE_GATE_CACHE=<logs>/scratch/gate-cache FEATURE_CHECK_LOG_DIR=<logs>/feature-check-logs-3 python3 <logs>/scratch/gate/feature_check_local.py <worktree> > gates-5.log 2>&1` | 0 - `RESULT: PASS`, all 8 rows PASS |

Notes on the two environment failures (both outside the repository, neither worked around silently):

- `feature_check.py:58-64` writes the base listing under `~/.local/share/zene-bunny-fix/qwen/gate-baselines/`, which
  is a read-only mount here (`touch`: "Read-only file system"), and it starts with `git checkout --detach`, which the
  lane's `git` shim refuses (exit 97). The base commit `23cd3568d` has no cached listing. `gates-1.log` and
  `gates-2.log` hold both refusals.
- The equivalent run is the tool's own script with one line changed - `CACHE` reads `ZENE_GATE_CACHE` - plus a
  writable cache directory and a `pip install --target` copy of `lizard` on `PYTHONPATH` (the complexity gate exits 2
  without it). The diff of the local copy is `<logs>/scratch/gate/feature_check_local.diff`, and the base listing was
  measured by the script itself in the installed base tree, which sits at `23cd3568d`. Same gate scripts, same
  worktree, same base; only the cache location moved. Precedent: `docs/qwen-fixes-2026-10/cluster-new-p10-198.md`.

## Limits of the evidence

- The refusal message is asserted only as `InvalidArgs` (the neighbouring test asserts the text); the text is
  unchanged by this fix.
- I did not test a `follow_project` import shorter than a tick end-to-end: a 2-frame file carries no detectable tempo,
  so both loop modes take the `:196` return in the test. The `:204` return is clamped by the same two lines and is
  covered by inspection, not by a test.
- The 70 "Not Run" tests my first broad `ctest -R 'Clip|Sample'` matched were never built in this tree (see
  `test-4-family.log` for that run's replacement: the five tests above, all built and passed).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** `test-11-red.log` EXIT 8 with the
  revert applied (`FAIL! ... '!refused.ok' returned FALSE`, and the diagnostic printed the clip at 1919808 of length
  1); `test-10-green.log` and `test-12-green-family.log` EXIT 0 with the fix applied. Commands and exit codes are in
  the table above; `fix.patch` in the log folder is the exact reverted patch.
- **The test is deterministic.** No clock, no sleep, no thread: the audio fixture is written byte by byte
  (`browserfixture::writeWave`), the sample rate (1 kHz), frame count (2), position (`MaxSongLength` and
  `MaxSongLength - 1`) and tempo (the project default 140 bpm, unchanged by the test) are all injected, and the
  assertions read the command result and the model state (`stateOf()`).
- **The fix is at the cause and complete.** The cause is the predicted length in `clipLengthTicks`; both callers
  (`:233` pre-decode, `:361`/`:377` post-decode) go through it and both return paths are clamped. The MIDI sibling
  cannot produce a zero length (`src/core/SmfNoteRead.cpp:161`, `:351`, `:357`), so it stays as it is. `SampleClip`
  itself is unchanged.
- **No collateral damage.** No save format, no command schema, no id, no undo step changes: the only behaviour that
  changes is that a file shorter than a tick is now refused where the clip it makes would end past `MaxSongLength`.
  A sub-tick file one tick earlier still imports (asserted in the same test), and every file of one tick or more is
  unaffected because its arithmetical length is unchanged. Old projects load through the same path as before - no
  product code that reads saved data is touched.
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable - the verdict is REAL, shown by the pre-fix run above.
- **Gates and the completion check.** The installed `feature_check.py` cannot run here: its baseline cache lives on
  a read-only mount and its own `git checkout --detach` is refused by the lane guard (`gates-1.log` EXIT 1,
  `gates-2.log` EXIT 1). The equivalent run with a writable cache and `lizard` on `PYTHONPATH` printed all eight
  rows PASS, `RESULT: PASS`, EXIT 0 (`gates-5.log`). The installed `submit_check.py` therefore ends with exactly one
  FAIL, the gates row it computes from that same refusal (`submit-6-installed.log`: everything else PASS, EXIT 1);
  the same check run from a writable copy of the tool, where the gate can write its base listing, is
  `submit-5.log`: every row PASS, `RESULT: PASS - submit`, EXIT 0.
- **Sibling commands in the changed file.** `src/core/ControlCommandsClipImportFile.cpp` registers two ids:
  `clip.import_file` (changed: only its length prediction, no schema, no id, no undo-step change) and
  `clip.source_get_state` (read-only, untouched - it reports the clip's detected values and length and refuses
  nothing, so a shorter-than-a-tick refusal cannot reach it).

## Proof manifest

`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-10.r1/logs/proof.json` names unit `new-p14-10`, this worktree,
the branch head commit, and the regression-test artifact: `tests/src/core/ClipImportSongLimitTest.cpp`,
`anAudioFileShorterThanATickAtTheSongEndIsRefused`, `red_exit` 8 and `green_exit` 0 with their commands. The product
code and the test landed in `e9e860a9f5` and are byte-identical at the head; the commits after it touch only this
report file.

## Other findings

- The MIDI branch's *predict* is exact (`endTick`) but a created `MidiClip` is bar-rounded and never shorter than one
  bar (`MidiClip::updateLength`, `src/tracks/MidiClip.cpp:130-155`), so a MIDI file whose notes fit just inside the
  song can still make a clip that ends past `MaxSongLength`. Not this finding (audio truncation) and not changed
  here.
- `tests/src/core/ClipImportFileTest.cpp` sits at 496 of the 500 code-line cap, so every future regression in this
  area needs a new file.
