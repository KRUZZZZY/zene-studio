FIXED

Cluster ci-65b196d0fc091d87: hosted CI build failure at 9e83f6734bafad3e103b9aaef8b237a4355ae8e9
(linux-x86_64, ubuntu-22.04, `-DUSE_WERROR=ON`): building
`RemotePluginAudioPortsShmCompileCheck` stopped with

    include/MidiHandoffQueue.h:607:81: error: 'maybe_unused' attribute ignored [-Werror=attributes]
      607 | [[maybe_unused]] mutable std::atomic<std::uint64_t> m_pendingSlotReads{0};

## Cause

`include/MidiHandoffQueue.h:607` carried `[[maybe_unused]]` on the non-static data member
`m_pendingSlotReads`. GCC 11 (the ubuntu-22.04 default that the linux-x86_64 job runs, see
`.github/workflows/build.yml:45` `runs-on: ubuntu-22.04` and `:79` `-DUSE_WERROR=ON`) warns
`'maybe_unused' attribute ignored` for a `FIELD_DECL`; the GCC fix "don't warn for
[[maybe_unused]] on data member" landed 2021-06-11 in GCC 12. The attribute suppresses no
warning on a member (no compiler warns about an unused data member), so it was pure risk: the
member is only touched under `LMMS_TESTING` (`MidiHandoffQueue.h:535`, `:377`), and stays zero
in product builds, exactly as the comment at `:604-606` says. Local repro on this box's
GCC 16.2.1 cannot fail (newer GCC accepts the attribute silently; verified:
`c++ -std=c++20 -Wall -Wextra -Werror=attributes` on the header in product and testing modes,
EXIT=0 both) — which is why the regression is a deterministic source sweep (the repo's established
pattern for hosted-compiler-only defects, e.g. `tests/qwaitfor-result-check.py`), not a compile of
the TU: it fails on any host carrying `[[maybe_unused]]` on a data member in a product header.

## Fix

- `include/MidiHandoffQueue.h`: removed `[[maybe_unused]]` from `m_pendingSlotReads` (now line 609);
  added a two-line comment recording why it must not return. No layout, behaviour or realtime change:
  the member, its type and initializer are byte-identical apart from the attribute.
- Sibling sweep: `[[maybe_unused]]` on a data member occurs nowhere else in `include/` or `src/`
  (the other uses are a parameter in `include/AudioBufferView.h:88` and locals in
  `include/AudioPlugin.h:184`, `src/core/midi/MidiAlsaRaw.cpp:185,429`, `src/core/midi/MidiOss.cpp:201`
  — all valid on GCC 11). The new check sweeps all of `include/` so a recurrence anywhere is caught.

## Regression test

`tests/midi-handoff-maybe-unused-member-check.py`, registered as ctest
`MidiHandoffMaybeUnusedMemberCheck` in `tests/CMakeLists.txt`. It scans `include/**/*.h` for
`[[maybe_unused]]` on a class-scope data member and carries honesty fixtures (the exact defective
line must be flagged; a parameter use, a local use and a plain member must pass). Registered in
`tests/fork-sources.txt`; the `tests/CMakeLists.txt` change is recorded in
`tests/upstream-modifications.txt`.

## Evidence (commands and EXIT codes; logs under the run's logs/ folder)

- Before fix, local compile of the failing target (GCC 16 accepts it; the defect is GCC-11-only):
  `cmake --build build --target RemotePluginAudioPortsShmCompileCheck -j4` (build-1.log) EXIT=0.
- RED (check written, fix not yet applied):
  `python3 tests/midi-handoff-maybe-unused-member-check.py --root .` EXIT=1 —
  `include/MidiHandoffQueue.h:607: [[maybe_unused]] mutable std::atomic<std::uint64_t> m_pendingSlotReads{0};`
  (test-red-check.log). After CMake reconfigure via a target build (build-3-reconf.log EXIT=0):
  `ctest -R MidiHandoffMaybeUnusedMemberCheck --output-on-failure` (test-1-red.log) EXIT=8 (1 failed).
- GREEN: rebuilt `RemotePluginAudioPortsShmCompileCheck MidiHandoffQueueTest RemotePluginAudioPortsTest`
  (build-4-green.log) EXIT=0; `ctest -R "MidiHandoffMaybeUnusedMemberCheck|MidiHandoffQueueTest|RemotePluginAudioPortsTest"`
  (test-2-green.log) EXIT=8 only because `RemotePluginAudioPortsTest` has 8 pre-existing
  `AF_UNIX path too long` failures from the deep TMPDIR socket paths (unrelated to this change;
  the attribute removal cannot affect socket paths). The two relevant tests alone
  (test-3-green-family.log) EXIT=0, 2/2 passed.
- 4b negative control: `git diff -- include/MidiHandoffQueue.h > logs/fix.patch` EXIT=0;
  `git apply -R logs/fix.patch` EXIT=0; rebuild EXIT=0 (build-5-reverted.log);
  `ctest -R MidiHandoffMaybeUnusedMemberCheck` (test-4-red-4b.log) EXIT=8 (fails without the fix);
  `git apply logs/fix.patch` EXIT=0; rebuild EXIT=0 (build-6-reapplied.log);
  `ctest -R MidiHandoffMaybeUnusedMemberCheck` (test-5-green-4b.log) EXIT=0 (passes with the fix).
- Final family run (test-6-final-green.log): `ctest -R "MidiHandoffMaybeUnusedMemberCheck|MidiHandoffQueueTest"`,
  EXIT=0, 2/2 passed.
- Gates: `python3 .../feature_check.py <worktree>` (feature-check.log) EXIT=0, RESULT: PASS
  (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology,
  doc-figures, complexity, file-length all PASS).

## Self-check

- Reproduction: the CI log names GCC's `-Werror=attributes` at `MidiHandoffQueue.h:607`; the line is
  unchanged at HEAD 9e83f6734baf (verified: `git rev-parse HEAD` = the pinned commit). Local GCC 16
  accepts the attribute (EXIT=0 probe), so the failure is reproduced structurally: the check flags the
  exact line and the GCC-11 behaviour is documented (GCC fix landed 2021-06-11 for GCC 12; ubuntu-22.04
  ships GCC 11). Classification: product defect (a header that only the older hosted compiler rejects),
  not infrastructure — every hosted linux-x86_64 run would stop the same way.
- Fix completeness: the attribute is removed at the cause; all other `[[maybe_unused]]` uses in product
  code are on parameters/locals and remain valid. The check sweeps all of `include/` for recurrence.
  `MidiHandoffQueueTest` (the queue's own test, which reads the member through `pendingSlotReads()`
  under `LMMS_TESTING`) passes, proving the member still works in testing builds; the
  `RemotePluginAudioPortsShmCompileCheck` TU (the exact TU that failed in CI) rebuilds clean under
  `-Werror` locally.
- No collateral damage: removing an attribute from a data member changes no layout, ABI, saved data or
  behaviour; nothing on the audio path changed; no control command added; no test weakened or skipped.
- REGRESSION RED/GREEN: shown above with EXIT codes from both directions (4b) — without the product
  fix `ctest -R MidiHandoffMaybeUnusedMemberCheck` EXIT=8 (test-4-red-4b.log), with it EXIT=0
  (test-5-green-4b.log).
- Determinism: the regression is a pure source sweep over `include/**/*.h` plus in-test fixtures;
  it compiles nothing, sleeps never, and reads no clock or environment, so it cannot flake. The seam
  is textual: the exact defective line shape vs. the valid parameter/local shapes (fixtures in the
  check itself prove the detector fires and does not over-fire).
- Verdict-not-applicable item: this is FIXED (not ALREADY-FIXED/FALSE-POSITIVE), so no code-reference
  verdict is owed; the cause and fix are evidenced above.
- Gates: feature_check PASS (exit 0, feature-check.log / feature-check-2.log). `submit_check.py`
  RESULT: PASS - submit (submit-check.log, EXIT=0).

## Other findings

- `RemotePluginAudioPortsTest` fails 8 cases on this box with `OSError: AF_UNIX path too long` because
  its `QTemporaryDir` sits under the deep `~/.config/kads/zene/state/runs/.../tmp` path. Pre-existing,
  environment-only, unrelated to this cluster; not fixed here.
