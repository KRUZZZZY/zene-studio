FIXED

# Cluster new-p21-248 — MidiPlayback::tickPlayed could overflow the pass counter

## Verdict and reasoning

REAL, fixed at the cause. `MidiPlayback::tickPlayed(tick_t, std::uint64_t loopWraps)`
(`src/core/MidiPlayback.cpp:74`) computed the modular wrap delta as `std::uint64_t`
(`:85`, before this change) and then did
`m_pass.fetch_add(static_cast<int>(wraps), ...)` on an `std::atomic<int>` pass counter.
A delta larger than `INT_MAX` therefore truncated modulo 2^32 in the conversion (C++20
two's-complement) and could make the pass count negative — e.g. a jump of `INT_MAX + 1`
wraps added `INT_MIN`. The pass is read by `NoteConditions::recursOnPass`, whose
`recurMask >> (pass % recurLength)` (was `include/NoteConditions.h:61`) shifts by
`pass % recurLength`: a negative pass makes that shift count negative, which is undefined
behaviour, quite apart from the recurrence playing the wrong passes.

Production reachability is narrow — the sole product caller (`src/core/Song.cpp:661`,
once per tick) is fed by `Song::m_loopWraps`, which `Song::enforceLoop` increments by one
(`src/core/Song.cpp:727`), so ordinary rendering cannot jump `INT_MAX` wraps between two
ticks. The defect is in the function's own contract, though: `tickPlayed` is a public
entry point taking a `std::uint64_t` counter (the same counter `Song` already widened to
64 bits in cluster new-p16-232 for exactly this class of truncation), existing tests feed
it synthetic wrap counts directly, and saturating/clamping was already rejected there
because a saturated counter stops distinguishing passes. The fix therefore accumulates
in the wider type end to end, following that precedent.

## Fix (evidence, after the fix)

- `src/core/MidiPlayback.cpp:88` — `m_pass.fetch_add(wraps, ...)` with `wraps` left as
  `std::uint64_t` (no narrowing cast); comment at `:86-87` states why.
- `include/MidiPlayback.h:76` — `std::uint64_t pass() const` (was `int pass()`).
- `include/MidiPlayback.h:102` — `std::atomic<std::uint64_t> m_pass{0};` (was `atomic<int>`).
- `include/NoteConditions.h:61` — `recursOnPass(std::uint64_t pass)`; the modulo is done
  in `std::uint64_t` (`pass % static_cast<std::uint64_t>(recurLength)`), so the shift
  count can never be negative. `<cstdint>` added at `:27`.
- `include/Note.h:186` — `bool recursOnPass(std::uint64_t pass) const` forwards the wide
  type; sole product caller `src/tracks/InstrumentTrackNotes.cpp:229`
  (`note.recursOnPass(MidiPlayback::instance().pass())`) now needs no conversion.
- Registration: `include/Note.h` is an inherited file, so one reason line was appended to
  `tests/upstream-modifications.txt` (`include/Note.h  cluster new-p21-248: ...`).
  `include/MidiPlayback.h`, `include/NoteConditions.h` and `src/core/MidiPlayback.cpp`
  are already fork-new files in `tests/fork-sources.txt`, so no new registration was needed.

Siblings checked: every `pass()` reader (`src/tracks/InstrumentTrackNotes.cpp:229` and the
`NotePlaybackTest` cases) and every `recursOnPass` caller (that one product caller, the
`Note::recursOnPass` forwarder, and test literals in `NotePlaybackTestParts1.h`,
`NotePlaybackTestParts2.h`, `NoteEditorFlTest.cpp`) compiles unchanged because the wide
parameters accept the old literal/sample values. The `Song::loopWraps()` writer and the
modular subtraction at `src/core/MidiPlayback.cpp:85` are unchanged and still correct.
The pass counter is runtime-only (reset by `stopped()`/`tickPlayed` restart, never
serialised — `MidiPlayback::save` writes only swing), so old projects load exactly as before.

Realtime: `tickPlayed` still does one `fetch_add` on an atomic it already owned; the
atomic is now 64-bit, the same lock-free-on-64-bit-targets assumption `Song::m_loopWraps`
already makes on the render thread. No allocation, free, lock, wait, log or Qt call was
added on the audio path, and no control command was added.

## Regression test

`tests/src/core/NotePlaybackTest.cpp:501` declares
`aWrapJumpLargerThanIntMaxDoesNotOverflowThePassCount`; implemented at
`tests/src/core/NotePlaybackTestParts1.h:556`. Deterministic, no wall clock/sleep/thread:
it feeds `MidiPlayback::instance().tickPlayed` directly (the same seam
`aRecurrenceSkipsThePassesItIsNotOn` uses) with a jump of `INT_MAX + 1` wraps between two
ticks, asserts the pass reads exactly that wide value, asserts the recurrence parity for
length 2 (even pass plays with mask 1), then one further wrap and the opposite parity.
An RAII `ResetPass` guard restores a fresh start on every return path, so a RED failure
does not pollute later tests. The assertions cast `pass()` to `std::uint64_t`, so the test
compiles against the old `int` API and fails at runtime there (not at compile time).

## Commands run and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-248.r1/logs/`.
Build tree: `build/` in this worktree; ctest run from `build/tests`. Builds `-j4`;
no command whose exit code is reported was piped.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| RED build (test only, product unchanged) | `cmake --build build --target NotePlaybackTest -j4` | 0 | `build-1.log` |
| RED run | `ctest -R '^NotePlaybackTest$' --output-on-failure` | 8 | `test-red-1.log` — only the new case fails: `Actual (static_cast<std::uint64_t>(playback.pass())): 18446744071562067968`, `Expected (jump): 2147483648` (i.e. `INT_MIN` read as unsigned); all other cases pass |
| GREEN build (zene + test, headers changed) | `cmake --build build --target zene NotePlaybackTest -j4` | 0 | `build-2.log` |
| GREEN run | `ctest -R '^NotePlaybackTest$' --output-on-failure` | 0 | `test-green-1.log` — 100% passed |
| Save product patch | `git diff -- include/MidiPlayback.h src/core/MidiPlayback.cpp include/NoteConditions.h include/Note.h > .../logs/fix.patch` | 0 | `fix.patch` (80 lines) |
| Reverse product patch | `git apply -R .../logs/fix.patch` | 0 | — |
| Rebuild reverted | `cmake --build build --target NotePlaybackTest -j4` | 0 | `build-3-reverted.log` |
| RED on reverted product (4b proof) | `ctest -R '^NotePlaybackTest$' --output-on-failure` | 8 | `test-red-reverted.log` — same assertion: Actual 18446744071562067968, Expected 2147483648 |
| Restore product patch | `git apply .../logs/fix.patch` | 0 | — |
| Rebuild restored (zene + test) | `cmake --build build --target zene NotePlaybackTest -j4` | 0 | `build-4-restored.log` |
| GREEN restored | `ctest -R '^NotePlaybackTest$' --output-on-failure` | 0 | `test-green-restored.log` |
| Build sibling family (headers' other test users) | `cmake --build build --target UnmuteChaseTest ArticulationPlaybackTest NoteEditorFlTest -j4` | 0 | `build-5-family.log` |
| Run family | `ctest -R '^(NotePlaybackTest\|UnmuteChaseTest\|ArticulationPlaybackTest\|NoteEditorFlTest)$' --output-on-failure` | 0 | `test-family-1.log` — 4/4 passed (`NotePlaybackTest`, `UnmuteChaseTest`, `ArticulationPlaybackTest`, `NoteEditorFlTest`) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-248` | 0 | `gates-1.log` — all PASS: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity (no new item), file-length (no new item) |

## Self-check

1. **Regression fails without the fix and passes with it.** Proven twice: RED before any
   product change (`test-red-1.log`, EXIT 8, Actual 18446744071562067968 vs Expected
   2147483648) and the 4b revert/restore cycle (`test-red-reverted.log` EXIT 8 with the
   product patch reversed; `test-green-restored.log` EXIT 0 with it re-applied). Both
   revert and restore commands exited 0 and are recorded above.
2. **Deterministic.** The test injects wrap counts through `tickPlayed` directly; no
   sleeps, wall clock, threads or rendering. The RAII guard resets the singleton pass on
   every return path (`NotePlaybackTestParts1.h:560-572`).
3. **Fix at the cause, siblings consistent.** The narrowing was at `MidiPlayback.cpp`
   (cast to `int`) and the storage/API were `int` (`MidiPlayback.h`); all three layers
   plus the downstream recurrence (`NoteConditions.h`, `Note.h`,
   `InstrumentTrackNotes.cpp:229`) now use `std::uint64_t`. The only product caller of
   `tickPlayed` (`Song.cpp:661`) and the only writer of the source counter
   (`Song.cpp:727`, +1) are unchanged and unaffected.
4. **No collateral damage.** Runtime-only state, never saved (`MidiPlayback::save`
   writes swing only); no format, limit or check added; normal-path behaviour is
   byte-identical for jumps within `int` (existing pass/recurrence tests pass unchanged).
5. **Realtime/undo/commands.** Audio path gains nothing but a 64-bit atomic add replacing
   a 32-bit one; no allocation/lock/log. No undo step and no control command added
   (gates `no-tautology`/namespace PASS, and no command registry file was touched).
6. **Already-fixed/false-positive references: not applicable** — verdict is FIXED.
7. **Gates.** `feature_check.py` printed RESULT: PASS with EXIT 0 (`gates-1.log`); no
   gate, limit or baseline was edited.

## Not verified

- 32-bit-target lock-freedom of `std::atomic<std::uint64_t>` (same assumption as the
  existing `Song::m_loopWraps`; local TSan does not run on this box, per brief).
- Full ctest suite not run; the four-binary affected family above was run green.

## Other findings

None.
