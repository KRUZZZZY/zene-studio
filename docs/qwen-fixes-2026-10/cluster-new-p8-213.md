FALSE-POSITIVE

# Cluster new-p8-213: the "bars" suffix handed to the musical-time parser unparsed

## The finding

`src/gui/SampleRangeFields.cpp:256-259` notices a trailing `bars`/`bar` and passes the
whole text, word included, to `barsFrom()`; the finding says that "if
`musicaltime::positionFromText()` does not accept the suffix itself, the advertised
unit suffix is rejected", and asks for the word to be stripped first. The condition
is false: the parser takes the word off itself, and stripping it earlier breaks a
typed length in bars.

## Verdict: the parser owns the word, and the proposed strip regresses "1.5 bars"

1. `barsFrom` (`src/gui/SampleRangeFields.cpp:188-204`) is the only reader, and it
   hands the text on unchanged to the two musical-time entry points:
   `musicaltime::positionFromText(text, &ticks, context.origin, Format::BarsBeats)` at
   `:193` for a position, `musicaltime::lengthFromText(...)` at `:198` for a length.

2. `positionFromText` (`src/core/MusicalTime.cpp:354-357`) and `lengthFromText`
   (`:359-368`) both go through `spanFrom` (`:273-286`), and the first thing `spanFrom`
   does is read the unit: `switch (unitOf(&text, as))` at `:276`. `unitOf`
   (`:182-190`) calls `stripSuffix(text, barWords())` at `:185`; `barWords()`
   (`:168-172`) lists "bars" and "bar" with their translations, and `stripSuffix`
   (`:150-160`) chops the word off and trims. The suffix is therefore gone before any
   number is read - the "passed unparsed" premise does not hold.

3. Where the stripped word leads: `spanFrom`'s switch (`:277-284`) sends `Unit::Bars`
   to `decimalBarsFrom` (`:201-208`) for a length (base 0), and for a position
   (base 1) falls through to `barsBeatsFrom` (`:285`), the reader a plain `3.2.1` uses
   (`:187`). So "3.2.1 bars" reads exactly like "3.2.1": bar 3, beat 2, sixteenth 1.

4. Measured this session on unmodified product code: a scratch case added to
   `tests/src/gui/SampleEditorDialogTest.cpp` (for the experiment only; removed again,
   the final tree has no test change) asserted that
   `samplerange::frameFromText("3.2.1 bars", ctx, Unit::BarsBeats, &frame)` is true,
   equals `frameFromText("3.2.1", ...)`, equals
   `llround(song->secondsAtTick(432) * 44100)`, and that the same text typed into a
   field reading Time gives the same frame. It passed: `test-1.log`, `EXIT=0`.

5. The word is not decoration: it is how the text says "bars" while the field reads
   another unit. `include/SampleRangeFields.h:70` states the contract - "a suffix names
   its unit, otherwise @a unit reads it. False for text that is none of them."
   `1.5 bars` is MusicalTime's decimal-bars spelling (`src/core/MusicalTime.cpp:280`,
   `:201-208`), and the probe in `frameFromText` exists so that word wins over the
   field's own unit. Handing the word to the parser is what makes `1.5 bars` a length
   of one and a half bars; the existing case at
   `tests/src/gui/SampleEditorDialogTest.cpp:369-370` pins it (288 ticks).

6. Measured, the finding's fix: `stripWord(&body, barWords)` before `barsFrom`, the
   smallest form of "strip the suffix before calling `barsFrom()`"
   (`proposed-strip.patch`), rebuilt (`build-2.log`, `BUILD_EXIT=0`). The family turned
   red: `ctest -R SampleEditorDialogTest` exited 8 with

   ```
   FAIL!  : SampleEditorDialogTest::hugeTypedTimesAreRejected() 'samplerange::frameFromText(QStringLiteral("1.5 bars"), ctx, Unit::BarsBeats, &frame, true, 0)' returned FALSE. ()
      Loc: [../../tests/src/gui/SampleEditorDialogTest.cpp(386)]
   ```

   Line 386 is the committed assertion at line 369 shifted by the 17-line scratch case
   that sat above it during the run. In the same run the scratch case still passed
   (`test-2-proposed-fix.log`), which is the other half of the analysis: stripping
   changes nothing for positions and only loses the decimal-bars length. Reverted
   (`git apply -R`, `APPLY_R_EXIT=0`), rebuilt and green again (`build-3.log`,
   `test-3.log`, `CTEST_EXIT=0`).

7. The family's siblings pass typed text to the same parser without pre-stripping a
   unit word: `src/gui/ItemListPanel.cpp:108`, `src/gui/TakeLanesPanel.cpp:78` and
   `:85`, `src/gui/shell/InspectorClipFields.cpp:212`. The unit grammar is
   MusicalTime's, which is why this file only tests for the word.

## Test matrix for this area

| Path | Case | Result |
|---|---|---|
| normal, position | "3.2.1 bars" == "3.2.1" == tick 432 | PASS (`test-1.log`, `EXIT=0`, scratch case) |
| normal, length | "1.5 bars" == 288 ticks (pre-existing case) | PASS (`test-3.log`, `CTEST_EXIT=0`) |
| reconfiguration: field unit Time, text says bars | same text gives the same frame | PASS (`test-1.log`, scratch case) |
| failure: text that is none of the units | "soon", "1:75", "1.5" in 4/4 refused | PASS (`test-3.log`, pre-existing cases) |
| exhaustion | no bounded pool here; the tick grid bounds huge input ("11184810.1.1" accepted, past-int refused) | PASS (`test-3.log`, `hugeTypedTimesAreRejected`) |
| audio thread | untouched: parsing runs in `SampleFrameField::valueFromText` (`src/gui/SampleRangeFields.cpp:307-311`), GUI thread, and no product line changed | n/a |
| supported platform | no product change; the target builds and passes in this configured Linux/Qt 6 tree | PASS (`build-1/2/3.log`, `test-3.log`) |

## Commands run this session, with exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-213.r1/logs`
(`LOG` below). Everything ran in
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p8-213`.

| # | Exact command | Exit | Log |
|---|---|---:|---|
| 1 | `cmake --build build --target SampleEditorDialogTest -j4 > LOG/build-1.log 2>&1` | 0 | `build-1.log` (`BUILD_EXIT=0`) |
| 2 | `cd build/tests && ./SampleEditorDialogTest scratchBarsSuffixParsed textReadsAndTypesInEachUnit hugeTypedTimesAreRejected > LOG/test-1.log 2>&1` | 0 | `test-1.log` - 5 passed, 0 failed, the scratch case among them |
| 3 | `git diff -- src/gui/SampleRangeFields.cpp > LOG/proposed-strip.patch` | 0 | the finding's fix as a 16-line patch |
| 4 | `cmake --build build --target SampleEditorDialogTest -j4 > LOG/build-2.log 2>&1` | 0 | `build-2.log` (`BUILD_EXIT=0`, `SampleRangeFields.cpp.o` rebuilt) |
| 5 | `cd build/tests && ctest -R SampleEditorDialogTest --output-on-failure > LOG/test-2-proposed-fix.log 2>&1` | 8 | `test-2-proposed-fix.log` - `FAIL!` on `1.5 bars`; 31 passed, 1 failed |
| 6 | `git apply -R LOG/proposed-strip.patch` | 0 | product file back to HEAD (`git diff` empty) |
| 7 | `cmake --build build --target SampleEditorDialogTest -j4 > LOG/build-3.log 2>&1` | 0 | `build-3.log` (`BUILD_EXIT=0`) |
| 8 | `cd build/tests && ctest -R SampleEditorDialogTest --output-on-failure > LOG/test-3.log 2>&1` | 0 | `test-3.log` - `1/1 Test #493 ... Passed`, 100% |
| 9 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOG/gates-1.log 2>&1` | 0 | `gates-1.log` - all eight rows PASS, `RESULT: PASS` |

Between steps 2 and 7 the scratch case lived in the test file; it was removed again
before step 7, so step 8 runs the committed test file against committed sources. The
tree was clean (`git status --short` empty) before this report was added.

## Self-check

1. *The regression test FAILS with your product change reverted and PASSES with it
   (exit codes).* There is no product change: the verdict is FALSE-POSITIVE, and a
   test that passes both ways would be a wrong test, so none is committed. The nearest
   honest pair was run on the real code: with the finding's own fix applied the family
   fails (`test-2-proposed-fix.log`, `CTEST_EXIT=8`, the `1.5 bars` assertion), and with
   it reverted the family passes (`test-3.log`, `CTEST_EXIT=0`). The measurement that
   the finding's example is accepted is `test-1.log` (`EXIT=0`); its scratch case was
   removed from the tree afterwards.
2. *The test is deterministic: no wall-clock timing, sleeps or races (name the seam or
   injected values it uses).* No test is committed. The scratch measurement had no
   clock, sleep, thread or timer: it parses two literal strings in one call and pins
   tick 432 at the default 120 BPM song that `initTestCase`'s `Engine::init(true)`
   provides - the fixture every case in this file already uses.
3. *The fix is at the cause and complete: every caller and sibling of what you changed
   was checked and stays consistent.* Nothing changed. Checked anyway: `barsFrom`'s two
   call sites (`:258`, `:268`) and its two parser calls (`:193`, `:198`); MusicalTime's
   other typed-text callers (`ItemListPanel.cpp:108`, `TakeLanesPanel.cpp:78`, `:85`,
   `InspectorClipFields.cpp:212`) and its own text tests (`RecordingPassTest.cpp:320-323`)
   all pass typed text straight through, the same way.
4. *No collateral damage: old projects and saved data still load as before, and any
   limit or check you added does not hit other callers that legitimately exceed it.*
   No product file changed, so no project can read differently; the build tree was
   rebuilt from committed sources and the family is green (`test-3.log`). No limit or
   check was added.
5. *If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the
   intended contract that shows it.* `src/core/MusicalTime.cpp:185` (the parser strips
   `barWords()` itself, defined at `:168-172`), reached from
   `src/gui/SampleRangeFields.cpp:193`/`:198`; the length branch at
   `src/core/MusicalTime.cpp:280` with `:201-208`; the contract at
   `include/SampleRangeFields.h:70`; the existing pinned length case at
   `tests/src/gui/SampleEditorDialogTest.cpp:369-370`; and the measured acceptance
   (`test-1.log`) and counterfactual failure (`test-2-proposed-fix.log`).

## Other findings

- The `barWords` probe in `frameFromText` (`src/gui/SampleRangeFields.cpp:253-259`) is
  redundant with `musicaltime::unitOf()`, and it lists only the English words while
  MusicalTime also accepts the translated ones. Harmless today - a translated word
  falls through to the same parser with the same result - so it is left alone.
- A dotted bars|beats spelling plus the word "bars" ("3.2.1 bars") is refused as a
  *length*, because the word names decimal bars and "3.2.1" is not a decimal number.
  That is MusicalTime's unit grammar (`src/core/MusicalTime.cpp:280`, `:201-208`), not
  a defect in the field, and outside this finding's scope.
