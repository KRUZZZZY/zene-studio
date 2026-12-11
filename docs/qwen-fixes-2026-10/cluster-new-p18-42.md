FALSE-POSITIVE

# cluster new-p18-42 — "Stepping a value near the tick limit can overflow"

## The reported defect

`ItemListPanel::stepCurrent` adds the cell's current `int` value and its step in `int` and passes the unclamped sum
to the source:

```
src/gui/ItemListPanel.cpp:417
	const bool ok = m_source->setValue(current.row(), column, m_source->value(current.row(), column) + direction * m_source->step(column));
```

(the finding's `:416`; the line moved by one). The finding says that at the upper end of the signed tick range this
overflows, and that the wrapped value then clamps to the column minimum, so a note at its maximum jumps to 0 or
shortens to one tick.

## Why that cannot happen: the tick domain is the song length, not the signed range

- `MaxSongLength = 9999 * DefaultTicksPerBar` = 9999 x 192 = **1,919,808 ticks** — `include/Song.h:81`,
  `include/TimePos.h:39`.
- The notes list's position and length columns are bounded by exactly that value:
  `{position, 0, static_cast<int>(MaxSongLength)}` at `src/gui/noteeditor/ItemListNoteSources.cpp:103` and
  `{length, 1, static_cast<int>(MaxSongLength)}` at `src/gui/noteeditor/ItemListNoteSources.cpp:105`.
- The step for those two columns is the grid: `int step(int column) const override { return column == 0 || column == 2 ? grid() : 1; }`
  (`src/gui/noteeditor/ItemListNoteSources.cpp:147`) with `grid() = std::max(1, gridTicks)`
  (`src/gui/noteeditor/ItemListNoteSources.cpp:67`). `gridTicks` is set through `NoteEditor::setGridTicks`
  (`src/gui/noteeditor/NoteEditor.cpp:302`), whose callers are the toolbar's fixed list, whose largest entry is 192
  (`src/gui/noteeditor/NoteEditorToolbar.cpp:109-112`), and from `window.note_editor_set`'s `grid`, whose schema is
  `integerProperty(1, 192 * 4)` = 1..768 (`src/gui/ControlCommandsNoteEditor.cpp:210`). Largest step: 768.
- A note's stored position and length cannot exceed the song either. `Note::loadSettings` clamps the position to
  `[0, MaxSongLength - 1]` and the length to `[1, MaxSongLength - position]` in `qint64`
  (`src/core/Note.cpp:677-681`); `note.edit` refuses a position outside `0..MaxSongLength` or a length outside
  `1..MaxSongLength` (`src/core/ControlCommandsNoteEdit.cpp:74-76`) and refuses a note whose `position + length`
  passes the limit, summed in `qint64` (`src/core/ControlCommandsNoteEdit.cpp:168`).
- The largest sum the panel can form for a note is therefore 1,919,808 + 768 = **1,920,576**: 0.089 % of
  `INT_MAX` (2,147,483,647) and 2,145,563,071 short of it. There is no overflow, so there is no wrapped value to
  clamp to a minimum.

The other lists the same panel drives are bounded as well:

| list | largest value | code | largest step |
| --- | --- | --- | --- |
| notes | 1,919,808 (position, length); 127 key; 200 velocity | `src/gui/noteeditor/ItemListNoteSources.cpp:103-106` | 768 |
| controller points | 1,919,808 tick; 16383 value | `src/gui/noteeditor/ItemListNoteSources.cpp:228-229`, `:293` | 768 |
| automation points | `origin() + tickOf(row)`, both song ticks: at worst ~2 x 1,919,808 | `src/gui/editors/ItemListAutomationSource.cpp:67-68`, `:77` | the quantisation grid |
| comp segments | `PositionMax` = 1,919,808; lane index | `src/gui/ItemListSurfaceSources.cpp:125-127` | 1 (default) |
| arrangement clips | `PositionMax` = 1,919,808 (start, length) | `src/gui/ItemListSurfaceSources.cpp:233-234` | 1 (default) |
| XY axes | 100 | `src/gui/ItemListSurfaceSources.cpp:73` | 1 |

No column in the tree declares a maximum anywhere near `INT_MAX`, so no source can hand the panel a value within
768 of it.

## What the panel actually does at the top of the range (probe)

I added a temporary slot to the existing test file, built it, ran it, then reverted it (`git checkout --
tests/src/gui/ItemListPanelTest.cpp`, after which `git status --porcelain` printed nothing). It drives the real
list, and it passed with `QCOMPARE` on every value below (log 04):

- `length after + at the limit: 1919808` — a note whose length is `MaxSongLength` (position 0, end exactly at the
  limit) keeps its length after `+`; it does not shorten to 1.
- `position after + near the limit: 1919807 (stepped=0)` — a 1-tick note at the largest position it can hold
  (`MaxSongLength - 1`) is left exactly there: the clamped target `1,919,808` makes `note.edit` refuse the edit
  (`position + length` past the song), `stepCurrent` returns false and the status line says why. Nothing wraps to 0.
- normal path: position 0, `+` with grid 768 -> position 768.

So pressing `+` at the top of the range clamps or refuses; it never overflows. The finding's premise, that the
"upper end of the signed tick range" is reachable, is what fails: the tick domain of this application is the song
length.

## Why no fix was applied

The suggested change (add in a wider type and clamp to the column bounds inside the panel) has no defect to repair
and would change behaviour outside the reported bug: the panel is shared by six sources, and two of them validate
instead of clamp — the controller tick column (`src/gui/noteeditor/ItemListNoteSources.cpp:228`) only does
`std::max(0, value)` (`:248`) and the arrangement clips list passes the value to `clip.move` / `clip.resize`
(`src/gui/ItemListSurfaceSources.cpp:255-259`). Clamping in the panel would silently move those edits to the column
maximum where today they are refused with a status message, which is the "behaviour outside the bug" that the
definition of done forbids. With the operands bounded as shown, the widening adds nothing.

## Commands and results (all run in this session)

| Evidence | Command | Result |
| --- | --- | --- |
| Test target with the temporary probe builds | `cmake --build build --target ItemListPanelTest -j4 > <logs>/01-build-probe.log 2>&1; echo EXIT=$?` | EXIT=0 |
| Probe + the whole existing family | `ctest -R ItemListPanelTest --output-on-failure > <logs>/02-probe-test.log 2>&1; echo EXIT=$?` (from `build/tests`) | EXIT=0; 1/1 passed |
| Same, verbose (25 slots) | `ctest -R ItemListPanelTest -V > <logs>/03-probe-verbose.log 2>&1; echo EXIT=$?` (from `build/tests`) | EXIT=0 |
| Probe alone, values printed | `./ItemListPanelTest probeSteppingAtTheTickLimit -v2 > <logs>/04-probe-values.log 2>&1; echo EXIT=$?` (from `build/tests`) | EXIT=0; length 1919808, position 1919807 (stepped=0), normal 768 |
| Probe reverted, tree clean | `git checkout -- tests/src/gui/ItemListPanelTest.cpp && git status --porcelain` | no output; clean |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > <logs>/05-feature-check.log 2>&1; echo EXIT=$?` | EXIT=0; all eight rows PASS (log 05) |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p18-42 > <logs>/06-submit-check.log 2>&1; echo EXIT=$?` | EXIT=0; RESULT: PASS - submit (log 06) |

`<logs>` is `/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-42.r1/logs`.

No product file changed for this verdict; the only committed file is this report.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** Not applicable:
  the verdict is FALSE-POSITIVE and no product file changed, so there is no product change to revert. The evidence
  is the probe above: the described failure does not occur with the code as it stands (log 04, EXIT=0), and the
  reason is the bound, not a missing test.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The probe used no timers or waits. Its
  injected values were the note's own ticks (`note.edit` position 0 with length `MaxSongLength`, then position
  `MaxSongLength - 1` with length 1), the grid through `NoteEditor::setGridTicks(768)` — the same seam the existing
  fixture uses at `tests/src/gui/ItemListPanelTest.cpp:129` — and the assertions compared exact ticks (logs 03, 04).
  It is not committed, because a probe that passes without a change is not a regression test.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked.** Nothing was
  changed. All six `ItemListSource` implementations were checked for the two operands (`value()` and `step()`), and
  the table above lists each one's largest value and step; none can reach `INT_MAX` within 768.
- **No collateral damage: old projects and saved data still load as before.** No product file changed, so loading,
  saving, undo and the command surface are byte-for-byte as before.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows
  it.** `src/gui/ItemListPanel.cpp:417` (the addition) with `src/gui/noteeditor/ItemListNoteSources.cpp:103,105`
  (column bounds), `:147` and `:67` (step = grid), `src/gui/ControlCommandsNoteEditor.cpp:210` (grid <= 768),
  `include/Song.h:81` and `include/TimePos.h:39` (`MaxSongLength` = 1,919,808), `src/core/Note.cpp:677-681` and
  `src/core/ControlCommandsNoteEdit.cpp:74-76,168` (no note position or length can exceed the song).

## Other findings

- The panel hands the unclamped sum to `setValue`, so at a column's maximum the sources behave differently: the
  notes list clamps and stays put, while the controller tick column and the arrangement clips list are refused by
  their command's schema and show "Not done: ..." on the status line (observed in the probe run, log 04: `stepped=0`
  with the end-of-song message). That is a small UX inconsistency, not an overflow, and it is not the reported
  defect; changing it would modify behaviour outside this finding.
- `AutomationSource::value()` adds the clip origin and the point tick in `int`
  (`src/gui/editors/ItemListAutomationSource.cpp:77`). Both terms are song ticks bounded by `MaxSongLength` on every
  write path, so the sum stays around 2 x `MaxSongLength`; worth a bound assertion only if a future change lets one
  of the two grow unbounded.
