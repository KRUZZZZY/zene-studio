FALSE-POSITIVE

# Cluster new-p22-23: the hand-off manifest cannot wrap the song length

## Verdict

FALSE-POSITIVE. The finding (`BUG 6: handoff manifest wraps song length`,
`src/core/ControlCommandsHandoff.cpp:102`, "fix: serialize `length_bars` as qint64") assumes `Song::length()`
answers a tick count that the manifest truncates to `int`. It does not: `Song::length()` answers **bars**, in a
`bar_t`, which is `std::int32_t`, and the manifest's `static_cast<int>` of an `int32` is exact on every platform
this project builds on. No product code was changed.

## Evidence: what the manifest writes

- `src/core/ControlCommandsHandoff.cpp:102` (the line the finding names; it has not moved):
  `{QStringLiteral("length_bars"), static_cast<int>(song->length())}`. `length_bars` is written from
  `song->length()` and from nothing else. The string `length_bars` occurs exactly once in the repository
  (`mcp_fff.grep length_bars` → the only match), so there is no second writer and no reader of the field in-tree.
- `include/Song.h:395-398`: `bar_t length() const { return m_length; }` — the unit is a `bar_t`, and the accessor
  has no arithmetic in it.
- `include/LmmsTypes.h:34`: `using bar_t = std::int32_t;` — a 32-bit bar count.
- `src/core/Song.cpp:1185-1206` (`Song::updateLength()`, the only writer of `m_length`): it resets `m_length` to 0
  and takes the maximum of `track->length()` over the tracks — `const bar_t cur = track->length();`
  (`src/core/Song.cpp:1198`). The value therefore enters `m_length` already as bars.
- `src/core/Track.cpp:1324-1353` (`Track::length()`, "Return the length of the entire track in bars"): it takes
  the latest clip end **in ticks** and answers `last / TimePos::ticksPerBar()` (`src/core/Track.cpp:1353`). The
  division to bars happens here, one layer below the manifest.
- `include/Song.h:81`: `const tick_t MaxSongLength = 9999 * DefaultTicksPerBar;` — the longest song the product
  allows is 9,999 bars.
- `src/core/ControlCommandsClip.cpp:95-96`: `clip.add`'s `position` and `length` are
  `integerProperty(0|1, MaxSongLength)` ticks, so the agent surface cannot place a clip past tick 1,919,808.

### The premise "a song longer than INT_MAX ticks" cannot produce a wrapped bar count

- A song at `INT_MAX` ticks (2,147,483,647) is `INT_MAX / 192` = **11,184,810 bars** — well inside `int`
  (2,147,483,647). A tick count high enough to overflow a bar count, `INT_MAX bars × 192 ticks` =
  412,316,860,416 ticks, does not fit `tick_t` (`std::int32_t`, `include/LmmsTypes.h:35`) at all.
- So `m_length` is always `≤ 11,184,810`, and in any case is a `bar_t`: a value the type can hold but `int`
  cannot would have to be above `INT_MAX` in the `bar_t` itself, which `int32 → int` cannot misrepresent.
- Whatever the number, `static_cast<int>` from `std::int32_t` is a value-preserving conversion on every target
  this project supports (`int` is 32 bits on MSVC x86/x64/ARM64, macOS and Linux). Measured on this box, with the
  worktree's own `include/LmmsTypes.h` (`logs/length-probe.cpp`, `logs/probe-build.log`, `logs/probe-run.log`):

  ```
  sizeof(int)=4 sizeof(bar_t)=4 INT_MAX=2147483647
  bar_t INT_MAX -> int 2147483647, back to bar_t 2147483647
  bar_t 9999 -> int 9999, as ticks 1919808
  ```

  The probe also `static_assert`s `sizeof(int) >= sizeof(lmms::bar_t)`, so it fails to compile rather than
  silently narrowing if that ever changes.

The finding's suggested change — `length_bars` as `qint64` — would serialize the same numbers: `Song::length()`
is not a tick count, and there is no wider value at that site to preserve. It would be a no-op edit of product
code for a defect that is not there, so I did not make it.

The intended contract is the one already documented for the command
(`src/core/ControlCommandsHandoff.cpp:271-274`, its description: "… tempo, time signature, **length**, the devices to
install first …") and implemented as "the song's length, in bars" — which the new pin test below holds it to.

## Change made (test only)

- `tests/src/core/LibraryProjectsTest.cpp:416`: declaration of the new slot
  `aHandOffManifestReportsTheSongLengthInBars`, with its reason in the comment above it, and
  `:649` the `#include "LibraryProjectsTestParts1.h"` that supplies the body (the pattern
  `ControlEditCommandsTest`/`ControlShutdownHookTest` use). The split is not cosmetic:
  `LibraryProjectsTest.cpp` was 493 of the gate's 500 code lines (`tests/file-length-gate.sh` counts
  code lines, not physical ones) and the slot's 24 code lines put it at 517, which the ratchet reports
  as a new file over the limit. After the split the file is 496 code lines and the new header is 23.
- `tests/src/core/LibraryProjectsTestParts1.h:32-56` (new): the slot body. It builds the longest song
  the product allows — a sample track and a clip ending on tick `9999 * DefaultTicksPerBar` = 1,919,808
  through `track.add`/`clip.add` — asserts the session really is that many bars, then asserts that both
  the command's reply and the written `HANDOFF.json` carry `length_bars == 9999` and not the 1,919,808
  ticks the clip ends on. It is a contract pin, **not** regression proof: it passes on the unchanged
  product code, which is the expected result for behaviour that already holds.
- No product file changed. Registration, all in the same commit and both lists ending with a newline:
  `tests/fork-sources.txt:2908` and `tests/all-sources.txt:3077` name the new header beside
  `LibraryProjectsTest.cpp` (`:2907` / `:3076`); `tests/CMakeLists.txt:939` already builds the test and a
  header needs no target.

## Commands and exit codes

Every log below is in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-23.r1/logs/`.

| # | Command | EXIT | Log |
|---|---|---|---|
| 1 | `g++ -std=c++20 -Wall -Wextra -I include -o logs/length-probe logs/length-probe.cpp` (type probe) | 0 | `probe-build.log` |
| 2 | `logs/length-probe` | 0 | `probe-run.log` (output quoted above) |
| 3 | `cmake --build build --target LibraryProjectsTest -j4` | 0 | `build-1.log` (`Built target LibraryProjectsTest`) |
| 4 | `cd build/tests && ./LibraryProjectsTest aHandOffManifestReportsTheSongLengthInBars` | 0 | `test-1-slot.log` (`PASS`, `Totals: 3 passed, 0 failed, 0 skipped`) |
| 5 | `cd build/tests && ctest -R '^LibraryProjectsTest$' --output-on-failure` | 0 | `test-2-ctest.log` (`1/1 Test #295 … Passed`, `100% tests passed out of 1`) |
| 6 | mutation: `length_bars` written as `static_cast<int>(song->length() * TimePos::ticksPerBar())`, then `cmake --build build --target LibraryProjectsTest -j4` | 0 | `mutation-1-ticks.diff`, `build-2-mutation.log` |
| 7 | `cd build/tests && ./LibraryProjectsTest aHandOffManifestReportsTheSongLengthInBars` (with the mutation) | **1** | `test-3-mutation-red.log` — see below |
| 8 | revert: `git checkout -- src/core/ControlCommandsHandoff.cpp` (`git diff --stat` for that path prints nothing) | 0 | `revert-1-check.log` (empty) |
| 9 | `cmake --build build --target LibraryProjectsTest -j4` | 0 | `build-3-revert.log` |
| 10 | `cd build/tests && ./LibraryProjectsTest aHandOffManifestReportsTheSongLengthInBars` (restored) | 0 | `test-4-revert-green.log` (`PASS`, `Totals: 3 passed`) |
| 11 | `cd build/tests && ctest -R '^LibraryProjectsTest$' --output-on-failure` | 0 | `test-5-ctest-after-revert.log` |
| 12 | `cd build/tests && ./LibraryProjectsTest` (the whole binary, every slot) | 0 | `test-6-full-binary.log` (`Totals: 22 passed, 0 failed, 0 skipped`) |
| 13 | `cmake --build build --target LibraryProjectsTest -j4` (after the slot moved to `LibraryProjectsTestParts1.h`) | 0 | `build-4-parts.log` |
| 14 | `cd build/tests && ./LibraryProjectsTest aHandOffManifestReportsTheSongLengthInBars` | 0 | `test-7-slot-parts.log` (`PASS`, `Totals: 3 passed, 0 failed, 0 skipped`) |
| 15 | `cd build/tests && ./LibraryProjectsTest` | 0 | `test-8-full-binary-parts.log` (`Totals: 22 passed, 0 failed, 0 skipped`) |
| 16 | `cd build/tests && ctest -R '^LibraryProjectsTest$' --output-on-failure` | 0 | `test-9-ctest-parts.log` (`100% tests passed out of 1`) |
| 17 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-4-staged.log` (table below) |
| 18 | mutation again, now that the slot lives in `LibraryProjectsTestParts1.h`, then `cmake --build build --target LibraryProjectsTest -j4` | 0 | `mutation-2-ticks.diff`, `build-5-mutation2.log` |
| 19 | `cd build/tests && ./LibraryProjectsTest aHandOffManifestReportsTheSongLengthInBars` (with the mutation) | **1** | `test-10-mutation2-red.log` — see below |
| 20 | revert: `git checkout -- src/core/ControlCommandsHandoff.cpp` (`git diff --stat` for that path prints nothing) | 0 | `revert-2-check.log` (empty) |
| 21 | `cmake --build build --target LibraryProjectsTest -j4` | 0 | `build-6-revert2.log` |
| 22 | `cd build/tests && ./LibraryProjectsTest aHandOffManifestReportsTheSongLengthInBars` (restored) | 0 | `test-11-revert2-green.log` (`PASS`, `Totals: 3 passed`) |

The mutation runs show the test is not vacuous — it catches exactly the defect the finding describes. Command 19
is the one that matters: it ran the slot at the layout that is committed (`LibraryProjectsTestParts1.h`).

```
FAIL!  : LibraryProjectsTest::aHandOffManifestReportsTheSongLengthInBars() Compared values are not the same
   Actual   (done.result.value(QStringLiteral("length_bars")).toInt()): 1919808
   Expected (bars)                                                    : 9999
   Loc: [../../tests/src/core/LibraryProjectsTestParts1.h(51)]
```

Command 7 was the same check before the slot moved into that header, and it failed identically with
`Loc: [../../tests/src/core/LibraryProjectsTest.cpp(434)]` — the body is the same code, moved.

Step 4b's RED/GREEN reversal applies to a product change; there is none here. The mutation stands in for it: the
product-side hunk that would create the bug is applied, the test fails (EXIT=1), the hunk is reverted, the test
passes (EXIT=0).

### Gates (`feature_check.py`, command 17)

```
feature-check kads-new-p22-23 (base 3f0657056, 5 changed files; logs in .../build/feature-check)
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

The same table was re-run on the committed tree (`gates-5-committed.log`, EXIT=0) and is identical.

Two intermediate gate runs are recorded and worth reading: `gates-1.log` (before the slot moved out of
`LibraryProjectsTest.cpp`) was green, `gates-2-gates-after-commit.log` then failed **only** `file-length`
("new file over 500 lines: tests/src/core/LibraryProjectsTest.cpp (517)") once the committing turned the file
into a listed source the ratchet measures, and `gates-3-split.log` failed `fork-sources` and
`all-sources-reproduce` while the new header was still untracked (both manifests are derived from `git ls-files`,
so an un-added file cannot be in them). Both were fixed at the cause — the split, and `git add` — not by touching
a gate or a list by hand beyond the derived entry.

## Self-check

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** There is no
   product change to revert: the verdict is FALSE-POSITIVE. The new slot is green on the unchanged code (commands
   14, 15 and 22, all EXIT=0). Its discriminating power was shown against a product-side mutation instead
   (commands 18-19, run on the committed layout): with the manifest writing the tick count, the slot exits **1**
   with `Actual 1919808` / `Expected 9999`; with the mutation reverted (command 20) the rebuild (command 21) and
   the rerun (command 22) exit 0. So the test fails when the behaviour it pins is broken and passes when it is
   not.
2. **"The test is deterministic: no wall-clock timing, sleeps or races."** Yes. It drives three commands
   (`track.add`, `clip.add`, `project.handoff`) and reads the one file the last of them writes; it has no
   timing, no sleeps, no threads and no injected clock. All positions are fixed integers
   (`9999 * DefaultTicksPerBar`, `TimePos::ticksPerBar()`), and the manifest's `created` timestamp is never
   asserted.
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked."** No fix.
   For the claim, the producers and consumers of the value were walked: the only writer of `m_length`
   (`src/core/Song.cpp:1185-1206`), its callers at the end of `Song::createNewProject()`
   (`src/core/Song.cpp:1971-1972`) and of a project load (`src/core/Song.cpp:2403`) and in `startExport`
   (`src/core/Song.cpp:1360-1362`, which reads `m_length` and not ticks), the single derivation of a track length
   in bars (`src/core/Track.cpp:1324-1353`), and the single write of `length_bars`
   (`src/core/ControlCommandsHandoff.cpp:102`, sole occurrence in the tree). All of them are consistent with
   bars-in, bars-out; nothing converts to ticks at the manifest.
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check you added
   does not hit other callers."** No product code and no limit changed; `HANDOFF.json` is written exactly as
   before, so no saved data or existing hand-off folder changes meaning. The only side effect of the new test is
   in the test session (one sample track and one clip at bar 9,999). The hand-off slots that follow it still
   pass — the whole binary runs 22 slots with 0 failures (commands 12 and 15) — and they each write into their own
   `QTemporaryDir` subfolder or reload their own project.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
   shows it."** See "Evidence" above: `src/core/ControlCommandsHandoff.cpp:102`, `include/Song.h:395-398`,
   `include/LmmsTypes.h:34-35`, `src/core/Song.cpp:1185-1206`, `src/core/Track.cpp:1324-1353`,
   `include/Song.h:81`, plus the INT_MAX-ticks arithmetic and the `sizeof` probe (`probe-run.log`).
6. **Audio thread.** Nothing added runs on the audio thread: the change is one test slot. No allocation, lock,
   wait, log or signal was added to any render or process path.
7. **Undo and commands.** No control command was added, removed or changed, so the
   `ControlCommandsSnapshot` canary and the reversibility table are untouched. The new test does create an undo
   step of its own (`track.add`, `clip.add`) inside its own session; it does not assert on undo depth, and the
   slots after it neither read nor depend on that history.
8. **Registration.** The new header is named in `tests/fork-sources.txt:2908` and `tests/all-sources.txt:3077`,
   which are derived from `git ls-files` by each manifest's own recipe; `feature_check.py`'s `fork-sources` and
   `all-sources-reproduce` rows re-derive and compare them (command 17). `tests/CMakeLists.txt:939` already builds
   `LibraryProjectsTest`, and a header adds no target.
9. **Portability.** The test uses `TimePos::ticksPerBar()` and `DefaultTicksPerBar` rather than a literal 192, and
   `QCOMPARE`/`QVERIFY2` only — no Qt-6-only API, no POSIX path assumption (the folder comes from `QTemporaryDir`).
   `bar_t`/`int` are compared as `bar_t`/`double` so the comparison types match on MSVC and Qt 5 as well.

## Other findings

- `song->length()` returns `0` in `Song::updateLength()` while `m_loadingProject` is set
  (`src/core/Song.cpp:1187`), so the manifest describes whatever length the last completed `updateLength()`
  computed. Every clip mutation calls it (`src/core/Clip.cpp:292`, `:312`), so I found no path that hands off a
  stale length, but a project restored without a final `updateLength()` would report 0 bars. Not touched here: it
  is not the reported defect and would need its own evidence.
- `docs/TEMPO-MAP.md:26` notes that `TimePos::setTicksPerBar` (which `Track::length()` divides by) follows the
  song's time signature, so `length_bars` is a metre-relative bar count. That is the documented behaviour of the
  whole bar arithmetic and not a defect of this command.

## Completion check

`python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p22-23` → EXIT=0
(`logs/submit-check-1.log`):

```
PRE-SUBMIT CHECK for new-p22-23
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p22-23.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  PASS  gates (feature_check.py)
ASK (answer each in the report's 'Self-check' section, with the evidence):
  ?     The regression test FAILS with your product change reverted and PASSES with it (exit codes).
  ?     The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).
  ?     The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.
  ?     No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.
  ?     If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.
RESULT: PASS - submit
```

No FAIL row. The five ASK rows are answered, in order, by items 1-5 of the Self-check section above; the
"claim-only closure" line is the checker's own name for a FALSE-POSITIVE/ALREADY-FIXED verdict with no product
change, and it points the reviewer at the code references in "Evidence". The same check was re-run after this
section was committed (`logs/submit-check-2.log`, EXIT=0).
