FALSE-POSITIVE (unreachable: the tempo written is the song model's own, and that model cannot hold more than 999 bpm, so `60000000 / max(1, bpm)` is never below 60060)

# Cluster new-p22-30 - Library clip SMF tempo writes zero microseconds for extreme BPM

Finding (Luna patrol): `src/core/ControlCommandsLibraryClips.cpp:136` (historical line), claim
"`60000000 / std::max(1, bpm)` integer division yields 0 for bpm > 60000000, producing invalid tempo meta
event", trigger "song tempo extremely high", suggested fix "clamp result to at least 1".

In this tree the division is at `src/core/ControlCommandsLibraryClips.cpp:152`, inside the file-static
`smfOf()` (`:133`). The arithmetic the finding describes is real C++, but its precondition is not reachable
from the product: the `bpm` argument is the song's tempo model value, and that model is bounded to 10..999.

## Evidence

1. **The number comes from the song tempo model, and there is exactly one way in.**
   `smfOf()` is declared in an anonymous namespace (`ControlCommandsLibraryClips.cpp:133`) and has one call:
   `src/core/ControlCommandsLibraryClips.cpp:195` passes `Engine::getSong()->tempoModel().value()`. A
   search for `smfOf` in the tree returns the definition and that single call, so no caller can supply a
   different tempo.

2. **That model cannot hold a value above 999.**
   - `include/Song.h:78-80`: `MinTempo = 10`, `DefaultTempo = 140`, `MaxTempo = 999` (`bpm_t` is
     `std::uint16_t`, `include/LmmsTypes.h`).
   - `src/core/Song.cpp:123`: `m_tempoModel( DefaultTempo, MinTempo, MaxTempo, this, tr( "Tempo" ) )` - an
     `IntModel` (`include/Song.h:859`) built with those bounds.
   - Every write clamps: the constructor's `m_value = fittedValue( val )`
     (`src/core/AutomatableModel.cpp:159`), `setValueInternal`'s `m_value = fittedValue(value)` (`:533`),
     `setInitValue`'s `m_initValue = fittedValue( value )` (`:1107`), and
     `fittedValue` is `value = std::clamp(value, m_minValue, m_maxValue)` (`:637-639`).
   - Loading a project goes through the same clamp: `AutomatableModel::loadSettings` calls
     `setValue(...)` for the element form (`:430`) and `setInitValue(...)` for the attribute form (`:451`),
     and `Song` reads `<song bpm=...>` through it (`src/core/Song.cpp:2167`). A malformed value cannot slip
     past either: `LocaleHelper::toFloat` returns 0 for a non-finite number (`include/LocaleHelper.h:58-65`),
     which the clamp lifts to `MinTempo`.
   - Nothing widens the range: no `setRange` call on the tempo model exists in `src/` (the only `setRange`
     in `src/core` is `LadspaControl.cpp:97`), and the agent surface validates tempo against
     `integerProperty(MinTempo, MaxTempo)` (`src/core/ControlCommandsProjectInfo.cpp:209`).

3. **Over the whole reachable domain the division cannot be zero, or overflow its field.**
   For `bpm` in 10..999, `60000000 / bpm` runs from 60060 (at 999) to 6000000 (at 10). Both are >= 1 and
   both fit the 3-byte big-endian field written at `:152` (largest 0xFFFFFF = 16777215). Zero needs
   `bpm >= 60000001`, which the model rejects.

4. **That domain is the intended contract, and the sibling SMF writer says so in code.**
   `src/core/SmfInterchange.cpp:112-116` computes the same payload with the comment "The engine's own bounds
   keep bpm >= 10, so the quotient is > 0 and the 24 bits are plenty (6000000 at 10 bpm is 0x5B8D80)", and
   `globalSeedRepresentable` refuses a tempo outside 10..999 rather than encode another value
   (`src/core/SmfInterchange.cpp:365-374`). `src/core/TempoMap.cpp:45-46` static_asserts the two bound pairs
   equal, so the two cannot drift. The library path's `std::max(1, bpm)` is already the second floor for the
   same class of error (a zero or negative tempo would otherwise divide to a value the field cannot hold).

5. **Runtime demonstration (scratch test, not committed).** I drove `browser.save_clip` through the
   registry after asking the song model for an extra-extreme tempo, then read the tempo meta back out of the
   written file:

   ```cpp
   IntModel& tempo = Engine::getSong()->tempoModel();
   tempo.setValue(1e9);                    // 60000000 / 1e9 would be 0
   QCOMPARE(tempo.value(), static_cast<int>(MaxTempo));
   // ... create a MidiClip with one note, run browser.save_clip, read the file ...
   const int at = bytes.indexOf(QByteArray::fromHex("ff5103"));
   const int microseconds = (static_cast<quint8>(bytes.at(at + 3)) << 16)
       | (static_cast<quint8>(bytes.at(at + 4)) << 8) | static_cast<quint8>(bytes.at(at + 5));
   QVERIFY2(microseconds > 0, "the library clip wrote a zero-microsecond tempo");
   QCOMPARE(microseconds, 60000000 / static_cast<int>(MaxTempo));   // 60060
   ```

   Output (`logs/test-3-scratch.log`, EXIT=0):

   ```
   QINFO  : LibraryBrowserTest::scratchTheTempoMetaOfALibraryMidiClipIsNeverZero() requested 1e9 bpm, the model reads back 999 bpm (MaxTempo 999)
   QINFO  : LibraryBrowserTest::scratchTheTempoMetaOfALibraryMidiClipIsNeverZero() tempo meta at byte 23: 60060 microseconds per quarter
   PASS   : LibraryBrowserTest::scratchTheTempoMetaOfALibraryMidiClipIsNeverZero()
   Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 543ms
   ```

   The extreme request is clamped by the model before the division, and the file carries a valid 60060
   microseconds-per-quarter. The scratch test was then removed: `git status --porcelain` prints nothing, and
   the suite was rebuilt (build-4) and rerun (test-4) from the unmodified source.

6. **The entire accepted range, by an existing test.** `SmfInterchangeTest`'s
   `theTempoEncodingIsExactForEveryAcceptedBpm` (`tests/src/core/SmfInterchangeTest.cpp:244-252`) loops every
   bpm from 10 to 999 and asserts the encoded payload is > 0 and <= 0xFFFFFF; it passes (test-2.log, EXIT=0).

## Why there is no product change and no regression test

A fix here would be a clamp on a branch no input reaches. To write a test that fails without such a clamp I
would need to hand `smfOf()` a tempo above 60000000, and the only way to do that is a test-only seam -
exposing the file-static function, or widening the song tempo model past `MaxTempo` in the test - which
would test code the product does not have and would pass without any product change. That is exactly the
"test proves nothing" send-back. So no product file, test file, control command or gate is touched: the
clamp the finding asks for would be dead code, and the guard that matters (`std::max(1, bpm)`) is already
there.

## Commands and results

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-30.r1/logs`.

| # | Command (worktree root unless noted) | Log | Exit |
|---|---|---|---|
| 1 | `cmake --build build --target LibraryBrowserTest -j4` | build-1.log | 0 |
| 2 | `cd build/tests && ctest -R '^LibraryBrowserTest$' --output-on-failure` | test-1.log | 0 (1/1 passed) |
| 3 | `cmake --build build --target SmfInterchangeTest -j4` | build-2.log | 0 |
| 4 | `cd build/tests && ctest -R '^SmfInterchangeTest$' --output-on-failure` | test-2.log | 0 (1/1 passed) |
| 5 | `cmake --build build --target LibraryBrowserTest -j4` (with the scratch test in the file) | build-3-scratch.log | 0 |
| 6 | `cd build && ./tests/LibraryBrowserTest scratchTheTempoMetaOfALibraryMidiClipIsNeverZero` | test-3-scratch.log | 0 (3 passed) |
| 7 | scratch test removed; `git status --porcelain` | - | empty |
| 8 | `cmake --build build --target LibraryBrowserTest -j4` (clean source) | build-4.log | 0 |
| 9 | `cd build/tests && ctest -R '^LibraryBrowserTest$' --output-on-failure` | test-4.log | 0 (1/1 passed) |
| 10 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | gates-1.log | 0 |

Gate table (`gates-1.log`, unpiped exit 0, "0 changed files"):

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

Base `050/m0-train-56`; the branch commits carry this report only (no product, test or registration file).

## Completion check

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p22-30`
(`logs/submit-1.log`, EXIT=0):

```
PRE-SUBMIT CHECK for new-p22-30
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p22-30.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  PASS  gates (feature_check.py)
RESULT: PASS - submit
```

No FAIL remains; every ASK item is answered in the Self-check section below.

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
  Not applicable to this verdict: there is no product change, so there is no red/green pair and nothing to
  revert. `gates-1.log` reports "0 changed files", and the covering suite is green on the unmodified source
  (test-1.log and test-4.log, both EXIT=0). The unreachability is shown by code (Evidence 1-4) and by the
  runtime demonstration (Evidence 5) instead.
- **"The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values)."**
  No test was added. The demonstration in Evidence 5 injected the tempo through the product's own model
  (`setValue(1e9)`), asserted the read-back clamp, ran the command on the control thread (no second thread,
  no sleep, no timer), and located the tempo meta by its marker bytes rather than by a byte position that
  could drift.
- **"The fix is at the cause and complete: every caller and sibling of what you changed was checked and
  stays consistent."** Nothing was changed. For completeness: `smfOf()` has one caller
  (`ControlCommandsLibraryClips.cpp:195`); the sibling SMF writer `smfOf`-equivalent,
  `SmfInterchange::tempoPayload` (`:112-116`), encodes the same 3-byte payload for the same 10..999 domain
  and its caller refuses anything outside it (`:365-374`); `src/core/midi/MidiAlsaSeq.cpp:1119` repeats the
  unguarded `60000000 / (int) _bpm` for the same bounded tempo and is equally safe - left untouched.
- **"No collateral damage: old projects and saved data still load as before, and any limit or check you
  added does not hit other callers that legitimately exceed it."** No product, test, data or registration
  file changed (`git status --porcelain` empty, gates "0 changed files"), so project load, save, undo and
  the command surface are byte-for-byte the same. No control command was added, so the
  ControlCommandsSnapshot canary is unmoved, and nothing new runs on the audio thread.
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
  shows it."** `include/Song.h:78-80` (bounds), `src/core/Song.cpp:123` (model built with them),
  `src/core/AutomatableModel.cpp:159/533/637-639/1107` (every write clamped), `:430` and `:451` (project
  load clamped), `src/core/ControlCommandsLibraryClips.cpp:133/152/195` (one writer, one caller, bounded
  value), `src/core/SmfInterchange.cpp:114-116` and `:365-374` plus `src/core/TempoMap.cpp:45-46` (the same
  bounded domain, stated as the intended contract).

## Other findings

- The finding's line number has drifted: the division is at `src/core/ControlCommandsLibraryClips.cpp:152`
  now, not 136.
- `src/core/midi/MidiAlsaSeq.cpp:1119` has the same unguarded `60000000 / (int) _bpm` when it hands a tempo
  to ALSA. It reads the same bounded song tempo, so it is not a defect either; not touched here.
- The library writer truncates the quotient (floor) where `SmfInterchange::tempoPayload` rounds
  (`(60000000 + bpm/2) / bpm`): at 140 bpm the file says 428571 microseconds, which reads back as 140.00014
  bpm. That is a 0.7 ppm difference, outside the reported behaviour, so it was left as it is.
