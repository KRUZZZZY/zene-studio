FIXED

# cluster new-p16-323 — the Slip menu can overflow while computing its offset

`FIXED`: the int addition the two "Slip content ±1 beat" menu items made is now a checked
addition in a wider type, and an offset the beat cannot be added to disables the item instead
of overflowing it. Round 2 adds the GUI proof the review asked for: a render of the real menu
at the limit, with "Slip content +1 beat" greyed out, and the transcript of the trigger that
leaves the offset where it was.

## The defect, and why it is REAL

Pre-fix code (base `34b5e30a2`, the buggy lines are now `src/gui/ClipEditsMenu.cpp:212-213`):

```cpp
const int beat = DefaultTicksPerBar / 4;                       // 48
for (const int step : {-beat, beat})
{
        QAction* slip = menu->addAction(step < 0 ? QMenu::tr("Slip content -1 beat") : QMenu::tr("Slip content +1 beat"));
        slip->setData(QStringLiteral("clip.slip"));
        QObject::connect(slip, &QAction::triggered, menu, [clip, step] {
                run(clip, QStringLiteral("clip.slip"),
                        {{QStringLiteral("offset"), static_cast<int>(clip->startTimeOffset().getTicks()) + step}});  // :184
        });
}
```

`TimePos::getTicks()` is `tick_t` = `std::int32_t` (`include/LmmsTypes.h:31`). Two `int`s are
added at `src/gui/ClipEditsMenu.cpp:184` — a signed overflow (UB) — and only then does
`clip.slip` validate: `integerProperty(-MaxSongLength, MaxSongLength)` at
`src/core/ControlCommandsClipTrim.cpp:241` (`MaxSongLength` = 9999 bars =
`include/Song.h:81`). So the schema never sees the overflow, it sees whatever the overflow
produced.

The clip's offset is not bounded by the schema on the way in: it is the `off` attribute a file
states, read unvalidated by

- `src/core/SampleClip.cpp:1124` — `setStartTimeOffset( _this.attribute( "off" ).toInt() );`
- `src/core/AutomationClip.cpp:1291` — `setStartTimeOffset(_this.attribute("off").toInt());`

so a project that states `off="2147483640"` loads a clip whose tick offset is `INT32_MAX - 7`,
and one click on "Slip content +1 beat" adds 48 to it in `int`.

The intended contract is written in the same command family: `planTrim`, which computes the
offset a trim would write, already adds in `qint64` and refuses typed outside the tick range —
`src/core/ControlCommandsClipTrim.cpp:126-134`:

```cpp
const qint64 offset = static_cast<qint64>(ref.clip->startTimeOffset().getTicks())
        + static_cast<qint64>(oldStart) - start;
if (offset < std::numeric_limits<tick_t>::min() || offset > std::numeric_limits<tick_t>::max())
{
        *error = ControlResult::failure(ControlErrorKind::InvalidArgs,
                QStringLiteral("the trim would put the clip's source offset at %1, outside the tick range").arg(offset));
        return false;
}
```

`clip.trim`'s command-side sibling is checked; its menu-side sibling for `clip.slip` was not.

## The fix

`src/gui/ClipEditsMenu.cpp` only (no header, no command, no schema, no new command id):

- `:92-100` `slippedOffset(clip, step)` — forms `startTimeOffset().getTicks() + step` in
  `qint64` and returns `std::nullopt` when the sum leaves `[numeric_limits<tick_t>::min(),
  numeric_limits<tick_t>::max()]`. CCN 2.
- `:104-110` `slipBy(clip, step)` — re-reads the offset at trigger time, writes nothing when
  the sum does not fit, otherwise runs `clip.slip` with exactly the value the old code passed
  for every in-range sum. CCN 2.
- `:211` `slip->setEnabled(slippedOffset(clip, step).has_value());` — the item is disabled for
  an offset no beat fits onto, the same way the two trim items are disabled for a playhead
  outside the clip (`:194`, `:200`).
- `:212-214` the triggered lambda is now one call, `slipBy(clip, step)`.

Behaviour outside the overflow: unchanged. Every sum that fits in `tick_t` still goes to
`clip.slip` with the same value, so the command, its schema refusal (for a value past
`MaxSongLength` but inside `tick_t`), its one project-journal step and its undo are untouched.
The check is the tick range, not the schema's narrower ±`MaxSongLength`, so no offset the
command would still legitimately accept is rejected by the menu.

## The regression test, and how the menu is driven

`tests/src/gui/ClipEditsMenuTest.cpp:262` `ClipEditsMenuTest::slipStopsAtTheTickRange`
(menu helpers `slipItem` at `:80`, `captureMenu` at `:91`). It drives the real `QAction`s the
context menu builds — `trigger()` and `isEnabled()` — not the command. Test matrix:

| path | what the test does | expected |
| --- | --- | --- |
| normal | offset 0, "Slip content -1 beat" triggered (`:297-302`); the pre-existing `aClipIsTrimmedAndSlippedFromTheMenu` also slips +1 beat on a sample clip | item enabled, offset −48 (and +48): one `clip.slip` step |
| failure | `off` = `INT32_MAX`, +1 beat (`:273-282`); `off` = `INT32_MIN`, −1 beat (`:290-295`) | item disabled; `trigger()` writes nothing |
| exhaustion / boundary | `off` = `INT32_MAX − 48`, +1 beat (`:284-288`) | item still enabled — the guard rejects only what cannot fit |
| reconfiguration | none to reconfigure: the menu is rebuilt on every open and `slipBy` re-reads the offset when the action fires, so a stale menu cannot write an overflowing value | covered by the `trigger()` on a disabled item (`:280`, `:294`) |
| audio thread | the whole change is in a `QMenu` built on the GUI thread; nothing added to any `process`/`play`/render path; `slippedOffset` is an add and two comparisons | no allocation, lock, wait, log or signal added |
| platforms | `<limits>`, `qint64`, `std::optional` only — no `__builtin_add_overflow` (absent on MSVC), no Qt-6-only API | builds on Qt 5.15 / MSVC |

`captureMenu()` (`:91-98`) renders the built menu to `<ZENE_CLIP_MENU_SHOT_DIR>/<name>.png`
when that directory is named and does nothing otherwise; it is the GUI harness for this entry
point, because no control command can open a context menu (see below).

## Commands and exit codes

Round 2 re-ran every command; its logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-323.r2/logs`. The round-1 logs stay in
`.../new-p16-323.r1/logs` and its runs are kept at the end of this section, unchanged.

### The real menu at the tick limit (the GUI evidence)

`window.tool_menu` (`src/gui/ControlCommandsArrangerView.cpp:506-509`) is the only menu
command, and its own description says "Headless, nothing is shown and the entries are
answered" — there is no control command that opens or clicks a context menu, so the menu is
opened by the GUI harness (`captureMenu`, above) and rendered as the interface draws it:

```
cd <worktree> && cmake --build build --target zene ClipEditsMenuTest -j4   -> BUILD_EXIT=0 (build-2-green.log)
cd build/tests && ZENE_CLIP_MENU_SHOT_DIR=<r2 logs> \
    ./ClipEditsMenuTest slipStopsAtTheTickRange                            -> CAPTURE_EXIT=0 (gui-menu-capture-2.log)
  QINFO : offset 2147483647: 'Slip content +1 beat' is disabled
  QINFO : after triggering it: offset 2147483647
  QINFO : offset 2147483599: 'Slip content +1 beat' is enabled
  PASS  : ClipEditsMenuTest::slipStopsAtTheTickRange()
```

- `clip-slip-menu-at-the-limit.png`, sha256
  `51ec4383f918c4265797006903717dd63c69de6bd1d2c6fb27f03aca904f4edf` — the clip's context-menu
  block at `off = 2147483647`: "Trim start to playhead" and "Trim end to playhead" greyed for
  the playhead, "Slip content -1 beat" live, and **"Slip content +1 beat" greyed out**. That is
  the action the finding names, offered disabled at the limit.
- `clip-slip-menu-last-fit.png`, sha256
  `bd4773c32adca935841b6901ceaae6f7af68e3672152fb753edc23ea58d3a522` — the same menu at
  `off = 2147483599`, the last offset a beat fits onto: "Slip content +1 beat" live, so the
  guard rejects only what cannot fit.
- `gui-menu-capture-2.log`, sha256
  `ef662f613414106b49f48d5926d0e45234b53722570d39240938d04469e0b6d7` — the transcript of the
  driven interaction: the item is disabled at the limit, the trigger leaves the offset at
  2147483647 (the `QCOMPARE` at `ClipEditsMenuTest.cpp:281` asserts it), and one beat lower the
  item is enabled.

### Regression red/green (round 2)

```
git diff 34b5e30a24 HEAD -- src/gui/ClipEditsMenu.cpp > .../r2/logs/fix.patch -> DIFF_EXIT=0
git apply -R .../r2/logs/fix.patch                                           -> APPLY_REVERSE_EXIT=0
cmake --build build --target ClipEditsMenuTest -j4                           -> BUILD_RED_EXIT=0   (build-4-red-reverted.log)
cd build/tests && ctest -R ClipEditsMenuTest --output-on-failure             -> TEST_RED_EXIT=8     (test-3-red-reverted.log)
  FAIL!  : ClipEditsMenuTest::slipStopsAtTheTickRange() 'up != nullptr && !up->isEnabled()' returned FALSE.
     Loc: [../../tests/src/gui/ClipEditsMenuTest.cpp(276)]
  Totals: 6 passed, 1 failed, 0 skipped
git apply .../r2/logs/fix.patch                                              -> APPLY_EXIT=0
cmake --build build --target zene ClipEditsMenuTest -j4                      -> BUILD_GREEN_EXIT=0 (build-5-green-reapplied.log)
cd build/tests && ctest -R ClipEditsMenuTest --output-on-failure             -> TEST_GREEN_EXIT=0  (test-4-green-reapplied.log)
  100% tests passed out of 1
cd build/tests && ctest -R "ClipEditsMenuTest|ClipEditsTest|LinkedClipEditsTest|LinkedClipGroupEditsTest|ClipEffectsDialogTest|SampleClipWarpModeMenuTest|ClipWaveformEditTest|ControlClip" --output-on-failure -> FAMILY_EXIT=0 (test-5-family.log)
  8/8 passed
```

`fix.patch` is `git diff 34b5e30a24 HEAD -- src/gui/ClipEditsMenu.cpp`, the product hunk only
(the round-1 fix is committed, so a plain `git diff` is empty; round 1 produced the same patch
from the uncommitted tree).

### Gates (round 2)

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> -> EXIT=0 (gates-1.log)
  PASS fork-sources | all-sources-reproduce | no-upstream-regression | check-namespace |
       no-tautology | doc-figures | complexity | file-length        RESULT: PASS
```

### Round-1 runs, unchanged

RED, test written first, product code untouched:

```
cmake --build build --target ClipEditsMenuTest -j4                      -> EXIT=0   (r1 build-1-red.log)
cd build/tests && ctest -R ClipEditsMenuTest --output-on-failure        -> EXIT=8   (r1 test-1-red.log)
  FAIL!  : ClipEditsMenuTest::slipStopsAtTheTickRange() 'up != nullptr && !up->isEnabled()' returned FALSE.
```

GREEN, after the fix:

```
cmake --build build --target zene ClipEditsMenuTest -j4                 -> EXIT=0   (r1 build-2-green.log)
cd build/tests && ctest -R ClipEditsMenuTest --output-on-failure        -> EXIT=0   (r1 test-2-green.log)
```

Socket harness of the same entry point's state (secondary: it shows the clip and its offset
after `clip.slip`, not the menu):

```
cd tests && PYTHONPATH=<worktree>/tests QT_QPA_PLATFORM=offscreen \
  python3 .../r1/logs/gui-harness-clip-slip.py <worktree>/build/zene .../r1/logs -> EXIT=0 (r1 gui-harness-2.log)
  window.select names the clip the menu is built for / clip.slip moves the offset / Arrange view renders
screenshot: .../r1/logs/clip-slip-arrange.png  sha256 cb688045230162f691bfbada5af7f0ef30d49b389dd55370cbdaebcf2e809645
```

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.**
   Round 2: reverted `TEST_RED_EXIT=8` (`FAIL! : ... 'up != nullptr && !up->isEnabled()'
   returned FALSE`, `ClipEditsMenuTest.cpp(276)`, `test-3-red-reverted.log`), restored
   `TEST_GREEN_EXIT=0` (`test-4-green-reapplied.log`). Round 1 saw the same pair
   (`test-5-red-reverted.log` / `test-6-green-reapplied.log`).
2. **Deterministic, no timing.** No sleep, no wall clock, no thread: the test sets the model
   value it needs (`setStartTimeOffset`, `ClipEditsMenuTest.cpp:274/285/291/298`), builds the
   menu synchronously and triggers the `QAction`. The values are the exact range edges
   (`numeric_limits<tick_t>::min/max`), so the outcome cannot vary between runs; the seam is
   the public `Clip::setStartTimeOffset`, the same setter the file loader uses.
3. **Fix at the cause, callers and siblings checked.** The only product caller of
   `addClipTrimActions` is `src/gui/clips/SampleClipView.cpp:141` (context menu); it gets the
   fixed items with no change. Correcting round 1's wording: other `src/gui` files *read* the
   offset — `src/gui/clips/ClipView.cpp:1038` (the head-drag's `setStartTimeOffset(startTimeOffset()
   + positionOffset)`), `src/gui/clips/ClipView.cpp:1033`, `src/gui/clips/MidiClipView.cpp:413-435`,
   `src/gui/clips/AutomationClipView.cpp:163/286`, `src/gui/CompSwipeStrip.cpp:233` — but none of
   them adds a fixed beat to it for a menu item; the slip items were the only such sum, and it
   is now the checked one. The head-drag's own addition is a different gesture with its own
   pattern-length guard and is listed under Other findings, not changed here. The command-side
   sibling `planTrim` (`src/core/ControlCommandsClipTrim.cpp:126-134`) already does the checked
   `qint64` addition in the same range, and the new helper mirrors its test
   (`std::numeric_limits<tick_t>::min/max`) so both refuse the same values. The wider type the
   value flows into is `clip.slip`'s `tick_t offset` (`ControlCommandsClipTrim.cpp:260-262`) and
   `Clip::m_startTimeOffset` (`include/Clip.h:410`, a `TimePos` over the same `tick_t`,
   `include/TimePos.h:169`); both are the type the guard is expressed in.
4. **No collateral damage.** No schema, command, command id or saved attribute changed: a
   project loads and saves exactly as before, and `clip.slip` still takes the whole
   ±`MaxSongLength` its schema states — the menu refuses only sums outside `tick_t`, which the
   command could never have received as a valid number anyway. The boundary case in the test
   (`INT32_MAX − 48` still enabled, `ClipEditsMenuTest.cpp:284-288`, rendered in
   `clip-slip-menu-last-fit.png`) is the guard proving it does not over-reject. Undo: one
   `clip.slip` call is still one project-journal step; nothing new writes.
5. **ALREADY-FIXED / FALSE-POSITIVE: not applicable** — the verdict is `FIXED`, and the closure is
   not claim-only: it rests on the code above plus the red/green runs in this report, not on
   citing a contract alone.

## Other findings (not fixed here)

- `src/core/SampleClip.cpp:601-605` stores the offset as `m_startFrameOffset = startTimeOffset *
  Engine::framesPerTick();` and `m_startFrameOffset` is an `int` (`include/SampleClip.h:387`).
  At a tick offset near `INT32_MAX` that float→int conversion is out of range on load, before
  any menu is opened. A separate UB site in the clip loader, not the menu; changing it moves
  playback state, so it is reported, not touched.
- `off` is loaded unbounded (`SampleClip.cpp:1124`, `AutomationClip.cpp:1291`) while `clip.slip`
  caps it at ±`MaxSongLength` (`ControlCommandsClipTrim.cpp:241`): a file can hold an offset no
  command can write back. A design question for the loader, not this finding.
- The same extreme offset also flows through `Clip::sourceFrameAt` (`include/Clip.h:448`) and
  `Clip::timelinePosAt` (`include/Clip.h:455`) in `int` arithmetic, and through the song
  editor's head-drag `src/gui/clips/ClipView.cpp:1038` (`TimePos` addition of the drag delta),
  which a project stating an `off` near either limit reaches. Same class, different gesture;
  outside this finding, reported only.
- The configured build tree had six `Clip*` test executables unbuilt in round 1, so `ctest -R
  Clip` reported them "Not Run" until they were built (r1 `test-3-family.log` vs
  `test-4-family.log`). They were already built for this round's `test-5-family.log`.
