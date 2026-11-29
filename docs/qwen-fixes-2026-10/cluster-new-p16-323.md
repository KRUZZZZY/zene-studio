FIXED

# cluster new-p16-323 — the Slip menu can overflow while computing its offset

`FIXED`: the int addition the two "Slip content ±1 beat" menu items made is now a checked
addition in a wider type, and an offset the beat cannot be added to disables the item instead
of overflowing it.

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

## The regression test

`tests/src/gui/ClipEditsMenuTest.cpp:249` `ClipEditsMenuTest::slipStopsAtTheTickRange`
(menu helper `slipItem` at `:80`). It drives the real `QAction`s the context menu builds —
`trigger()` and `isEnabled()` — not the command. Test matrix:

| path | what the test does | expected |
| --- | --- | --- |
| normal | offset 0, "Slip content -1 beat" triggered (`:279-282`); the pre-existing `aClipIsTrimmedAndSlippedFromTheMenu` also slips +1 beat on a sample clip | item enabled, offset −48 (and +48): one `clip.slip` step |
| failure | `off` = `INT32_MAX`, +1 beat (`:261-265`); `off` = `INT32_MIN`, −1 beat (`:272-276`) | item disabled; `trigger()` writes nothing |
| exhaustion / boundary | `off` = `INT32_MAX − 48`, +1 beat (`:268-269`) | item still enabled — the guard rejects only what cannot fit |
| reconfiguration | none to reconfigure: the menu is rebuilt on every open and `slipBy` re-reads the offset when the action fires, so a stale menu cannot write an overflowing value | covered by the `trigger()` on a disabled item (`:264`, `:275`) |
| audio thread | the whole change is in a `QMenu` built on the GUI thread; nothing added to any `process`/`play`/render path; `slippedOffset` is an add and two comparisons | no allocation, lock, wait, log or signal added |
| platforms | `<limits>`, `qint64`, `std::optional` only — no `__builtin_add_overflow` (absent on MSVC), no Qt-6-only API | builds on Qt 5.15 / MSVC |

## Commands and exit codes (all logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-323.r1/logs`)

RED, test written first, product code untouched:

```
cmake --build build --target ClipEditsMenuTest -j4                      -> EXIT=0   (build-1-red.log)
cd build/tests && ctest -R ClipEditsMenuTest --output-on-failure        -> EXIT=8   (test-1-red.log)
  FAIL!  : ClipEditsMenuTest::slipStopsAtTheTickRange() 'up != nullptr && !up->isEnabled()' returned FALSE.
     Loc: [../../tests/src/gui/ClipEditsMenuTest.cpp(263)]
  Totals: 6 passed, 1 failed, 0 skipped
```

GREEN, after the fix:

```
cmake --build build --target zene ClipEditsMenuTest -j4                 -> EXIT=0   (build-2-green.log)
cd build/tests && ctest -R ClipEditsMenuTest --output-on-failure        -> EXIT=0   (test-2-green.log)
  100% tests passed out of 1
cmake --build build --target ClipEditsTest LinkedClipEditsTest LinkedClipGroupEditsTest \
      ClipEffectsDialogTest ClipWaveformEditTest SampleClipWarpModeMenuTest -j4 -> EXIT=0 (build-3-family.log)
cd build/tests && ctest -R "ClipEditsMenuTest|ClipEditsTest|LinkedClipEditsTest|LinkedClipGroupEditsTest|ClipEffectsDialogTest|SampleClipWarpModeMenuTest|ClipWaveformEditTest|ControlClip" --output-on-failure -> EXIT=0 (test-4-family.log)
  8/8 passed (the six Clip* targets were "Not Run" in this tree until built above; test-3-family.log
  is the earlier run that shows them missing, not failing)
```

4b, the proof that the test catches the bug:

```
git diff -- src/gui/ClipEditsMenu.cpp > .../logs/fix.patch               -> DIFF_EXIT=0     (59 lines)
git apply -R .../logs/fix.patch                                          -> APPLY_REVERSE_EXIT=0
cmake --build build --target ClipEditsMenuTest -j4                       -> BUILD_EXIT=0  (build-4-red-reverted.log)
cd build/tests && ctest -R ClipEditsMenuTest --output-on-failure         -> TEST_EXIT=8   (test-5-red-reverted.log)
  FAIL!  : ClipEditsMenuTest::slipStopsAtTheTickRange() ... clip: ClipEditsMenuTest.cpp(263)
git apply .../logs/fix.patch                                             -> APPLY_EXIT=0
cmake --build build --target zene ClipEditsMenuTest -j4                  -> BUILD_EXIT=0  (build-5-green-reapplied.log)
cd build/tests && ctest -R ClipEditsMenuTest --output-on-failure         -> TEST_EXIT=0   (test-6-green-reapplied.log)
```

Gates:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>  -> EXIT=0 (gates-1.log)
  PASS fork-sources | all-sources-reproduce | no-upstream-regression | check-namespace |
       no-tautology | doc-figures | complexity | file-length        RESULT: PASS
```

GUI harness for the changed GUI entry point (`addClipTrimActions`, the clip context menu;
`src/gui/clips/SampleClipView.cpp:141` is its only product caller):

```
cd tests && PYTHONPATH=<worktree>/tests QT_QPA_PLATFORM=offscreen \
  python3 .../logs/gui-harness-clip-slip.py <worktree>/build/zene .../logs   -> EXIT=0 (gui-harness-2.log)
  window.select names the clip the menu is built for                      ok
  clip.slip - the command the slip items dispatch - moves the clip's offset ok
  the Arrange view renders with the slipped clip selected                  ok
screenshot: .../logs/clip-slip-arrange.png  sha256 cb688045230162f691bfbada5af7f0ef30d49b389dd55370cbdaebcf2e809645
```

A `QMenu` popup is not reachable over the control socket, so the harness drives what the socket
can: it creates the clip the menu is built on, selects it (`window.select`, the shell's click),
runs `clip.slip` — the command both slip items dispatch — and screenshots the Arrange view that
shows the resulting state. The item's own disabled/triggered behaviour is driven by the QTest
above, which triggers the real `QAction` (`ClipEditsMenuTest.cpp:262-264`).

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.**
   Reverted: `TEST_EXIT=8`, `FAIL! : ClipEditsMenuTest::slipStopsAtTheTickRange()
   'up != nullptr && !up->isEnabled()' returned FALSE`, `ClipEditsMenuTest.cpp(263)`
   (`test-5-red-reverted.log`). Restored: `TEST_EXIT=0`, `100% tests passed out of 1`
   (`test-6-green-reapplied.log`). The same red is in `test-1-red.log` from the RED step.
2. **Deterministic, no timing.** No sleep, no wall clock, no thread: the test sets the model
   value it needs (`setStartTimeOffset`, `ClipEditsMenuTest.cpp:261/268/272/279`), builds the
   menu synchronously and triggers the `QAction`. The values are the exact range edges
   (`numeric_limits<tick_t>::min/max`), so the outcome cannot vary between runs; the seam is
   the public `Clip::setStartTimeOffset`, the same setter the file loader uses.
3. **Fix at the cause, callers and siblings checked.** The only product caller of
   `addClipTrimActions` is `src/gui/clips/SampleClipView.cpp:141` (context menu); it gets the
   fixed items with no change. `addClipTrimActions` is the only place in `src/gui/` that reads
   `startTimeOffset` (grep for `startTimeOffset` over the tree returns exactly one `src/gui`
   hit: the new `ClipEditsMenu.cpp:94`), so there is no second GUI path into the same sum. The
   command-side sibling `planTrim` (`src/core/ControlCommandsClipTrim.cpp:126-134`) already
   does the checked `qint64` addition in the same range, and the new helper mirrors its test
   (`std::numeric_limits<tick_t>::min/max`) so both refuse the same values. The wider type the
   value flows into is `clip.slip`'s `tick_t offset` (`ControlCommandsClipTrim.cpp:260-262`)
   and `Clip::m_startTimeOffset` (`include/Clip.h:410`, a `TimePos` over the same `tick_t`,
   `include/TimePos.h:169`); both are the type the guard is expressed in.
4. **No collateral damage.** No schema, command, command id or saved attribute changed: a
   project loads and saves exactly as before, and `clip.slip` still takes the whole
   ±`MaxSongLength` its schema states — the menu refuses only sums outside `tick_t`, which the
   command could never have received as a valid number anyway. The boundary case in the test
   (`INT32_MAX − 48` still enabled, `ClipEditsMenuTest.cpp:268-269`) is the guard proving it
   does not over-reject. Undo: one `clip.slip` call is still one project-journal step; nothing
   new writes.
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
  `Clip::timelinePosAt` (`include/Clip.h:455`) in `int` arithmetic, which a project stating an
  `off` near either limit reaches on load. Separate sites in the clip model, outside the menu
  finding; reported, not changed.
- The configured build tree had six `Clip*` test executables unbuilt, so `ctest -R Clip` reported
  them "Not Run" until this session built them (`test-3-family.log` vs `test-4-family.log`).
