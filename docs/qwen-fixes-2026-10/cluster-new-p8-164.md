FIXED

# new-p8-164 - channel names in strip labels were read as rich text

## Verdict: REAL

`mixerstriptags::setLines` (src/gui/MixerStripTags.cpp:100-114 before the fix) put a strip's words on a
`QLabel` with `label->setText(shown)` (:110) and never chose a text format, so the labels kept `QLabel`'s
default. Qt documents that default and what it does: "The default format is Qt::AutoText"
(QLabel::textFormat, https://doc.qt.io/qt-6/qlabel.html#textFormat-prop) and "Qt::AutoText: The text string
is interpreted as for Qt::RichText if Qt::mightBeRichText() returns true, otherwise as Qt::PlainText"
(Qt::TextFormat, https://doc.qt.io/qt-6/qt.html#TextFormat-enum).

The text on the routing line is built from channel names: `mixerstripinfo::describe` copies
`route->receiver()->m_name` into `StripInfo::outputs` (src/gui/MixerStripInfo.cpp:168) and `routeLabel`
(src/gui/MixerStripInfo.cpp:112) makes the label's words out of it; `apply` hands that to the routing
line (src/gui/MixerStripTags.cpp:127). A return named `<b>Bus</b>` therefore reached `QLabel::setText` as
`-> <b>Bus</b>`, which `Qt::mightBeRichText` calls rich text: the label drew a bold "Bus" and swallowed the
tags instead of showing the name the user typed.

Reproduced before touching the product code (tests/src/gui/MixerModesTest.cpp:300, :314):
`logs/test-8-revert.log` - `FAIL! : aChannelNameWithMarkupIsShownAsCharacters() 'line->textFormat() ==
Qt::PlainText' returned FALSE` and `FAIL! : setLinesDrawsMarkupAsCharacters()
'drawsTextAsCharacters(line)' returned FALSE`.

## Fix

The cause is the label's format, not the text, so the labels are told to read their text as plain text:

- `mixerstriptags::setLines` sets `label->setTextFormat(Qt::PlainText)` before it hands the text over
  (src/gui/MixerStripTags.cpp:103) - this is the seam the type badge, the routing line and the mode line all
  go through (`apply`, src/gui/MixerStripTags.cpp:126-128), so a name cannot restyle any of them.
- `makeBadge` (src/gui/MixerStripTags.cpp:78) and `makeLine` (:94) set the same format at construction, so a
  badge or line made with text of its own (`makeBadge(parent, tr("VCA"))`, src/gui/VcaStripView.cpp:84) is
  plain from birth and a badge never reads the text it is given as markup.
- The header's contract says so (include/MixerStripTags.h:53, :65).

Siblings checked: the three labels all take the same path (`setLines`), `makeBadge`/`makeLine` are the only
constructors for them, and their callers are `MixerChannelView` (src/gui/MixerChannelView.cpp:192-194),
`VcaStripView` (:84) and `MixerStripTags::applyAll` via `MixerView::syncWithMixer`
(src/gui/MixerView.cpp:594). The badge's text is a type name and a surround format (not user text), the mode
line's is fixed words and a hardware label - both are plain now too, which only makes the file's rule
uniform. No text, tooltip, accessible name or elision changed for a name without markup: `Qt::AutoText`
already rendered those as plain text, and the elided text is computed from the same string
(src/gui/MixerStripTags.cpp:106-108) before and after.

No undo step, command, save format, model or audio-thread path is touched: the change is three
`QLabel::setTextFormat` calls on the GUI thread.

## Regression test

`tests/src/gui/MixerModesTest.cpp` (the suite for the strip's words: badge, routing lines, modes):

- `aChannelNameWithMarkupIsShownAsCharacters` (:273) renames the Return through the strip's own name field
  (`renameChannel()`, `nameEdit()->setText("<b>B</b>")`, `editingFinished()` - the user's path, which is one
  undo step) and checks the sender's routing line: its tooltip holds the name as typed, its `textFormat()` is
  `Qt::PlainText` (:297) - and the same for the badge and the mode line - and `drawsTextAsCharacters` (:300)
  says it paints the characters. The name is put back with a scope guard.
- `setLinesDrawsMarkupAsCharacters` (:306) drives the shared seam at a width nothing is elided at and checks
  the text is unchanged and painted as characters (:314).
- `drawsTextAsCharacters` (:131) is the pixel oracle: the label's own pixels as they are against the same
  text read as rich text, then again with the format the label came with. It returns false if the label
  paints the rich picture (the bug) and also if the two pictures cannot be told apart (nothing rendered), so
  it cannot pass vacuously. No timer, sleep or wall clock: the label is grabbed directly after the rename.

## Evidence

All commands run in the worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p8-164`
(builds, from its root; tests, from `build/tests`). Logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-164.r1/logs`.

| Step | Command | Exit | Log |
| --- | --- | --- | --- |
| RED build | `cmake --build build --target MixerModesTest -j4` | 0 | build-1-red.log |
| RED run | `ctest -R '^MixerModesTest$' --output-on-failure` | 8 (2 failed: textFormat FALSE, pixels FALSE) | test-1-red.log |
| GREEN build | `cmake --build build --target zene MixerModesTest MixerSendsOnFadersTest VcaStripViewTest -j4` | 0 | build-2-green.log |
| GREEN run (family) | `ctest -R '^(MixerModes\|MixerSendsOnFaders\|VcaStripView)Test$' --output-on-failure` | 8 at first (my own probe was wrong, see below), then 0 | test-2-green.log, test-7-family.log |
| GREEN build (family) | `cmake --build build --target MixerModesTest MixerStripFeaturesTest MixerPinnedStripsTest MixerZonesTest MixerMeteringTest MixerSendsOnFadersTest VcaStripViewTest zene -j4` | 0 | build-7-family.log |
| GREEN run (family, 7 tests) | `MIXER_TAGS_PROOF_DIR=<logs> ctest -R '^(MixerModes\|MixerStripFeatures\|MixerPinnedStrips\|MixerZones\|MixerMetering\|MixerSendsOnFaders\|VcaStripView)Test$' --output-on-failure` | 0 - 7/7 passed | test-7-family.log |
| 4b diff | `git diff -- src/gui/MixerStripTags.cpp include/MixerStripTags.h > <logs>/fix.patch` | 0 | fix.patch |
| 4b revert | `git apply -R <logs>/fix.patch` | 0 | - |
| 4b revert build | `cmake --build build --target MixerModesTest -j4` | 0 | build-8-revert.log |
| 4b revert run | `ctest -R '^MixerModesTest$' --output-on-failure` | **8** - both new tests FAIL (:297, :314) | test-8-revert.log |
| 4b reapply | `git apply <logs>/fix.patch` | 0 | - |
| 4b reapply build | `cmake --build build --target MixerModesTest -j4` | 0 | build-9-reapply.log |
| 4b reapply run | `MIXER_TAGS_PROOF_DIR=<logs> ctest -R '^MixerModesTest$' --output-on-failure` | **0** - 1/1 passed | test-9-reapply.log |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 - all 8 PASS | gates-1.log |

Gates (gates-1.log):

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

### GUI proof

`aChannelNameWithMarkupIsShownAsCharacters` drives the real strip (the name field, then the strip's own
routing label) and, with `MIXER_TAGS_PROOF_DIR` set, renders the state with the product's own
`window.screenshot` command (src/gui/ControlCommandsShell.cpp:393-425). The command, from `build/tests`:
`MIXER_TAGS_PROOF_DIR=<logs> ctest -R '^MixerModesTest$' --output-on-failure` (exit 0, test-9-reapply.log).

- `logs/strips-window.png` (sha256 de103c4924a692b50667c6e6daa5c79ded10b71f0d7016a064f426e615208f4d): the
  main window with the mixer open. Channel 1 ("Lead") sends to the return, whose name field reads `<b>B</b>`,
  and Lead's routing line under its name reads `-> <b>B<...` - the characters, not a bold B.
- `logs/strips-labels.png` (sha256 5a7d53917f0f09e42f797c59969953ba96356db010e428a1bc29096eeb37c78b): the
  same capture's routing-line region at four times the size, where a 55 px caption can be read: `-> Master` /
  `-> <b>B<...`. The trailing ellipsis is the strip's own elision of a long name; before the fix those pixels
  were a bold "B" (the same comparison the test makes, test-8-revert.log:314).

Both pictures were opened and checked in this session before being named here.

## Notes (honest)

- The first GREEN attempt failed on my own oracle, not on the product: the probe copied the label's geometry
  into two sibling labels and those came out 6x12 (logs/test-3-debug.log). The oracle now renders the label
  itself (as it is, as rich text, and again as it came), which needs no copying; the RED and GREEN runs above
  are the ones with that version.
- The name in the suite's own test is `<b>B</b>`, not the finding's `<b>Bus</b>`: the caption is 55-56 px wide
  and elides anything longer, and the test has to show the tag characters on the strip. A longer name is
  still proven through the tooltip (unelided) and the pixel oracle.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it:** reverted
  `git apply -R fix.patch` (exit 0), rebuilt (exit 0), `ctest -R '^MixerModesTest$'` exit **8** with both new
  assertions failing (tests/src/gui/MixerModesTest.cpp:297, :314; logs/test-8-revert.log). Reapplied (exit 0),
  rebuilt (exit 0), `ctest -R '^MixerModesTest$'` exit **0** (logs/test-9-reapply.log).
- **Deterministic:** no wall clock, sleep or timer. The seam is the product's own widgets - the strip's name
  field (`renameChannel`, `setText`, `editingFinished`), `syncMixer()` (the same pass the 500 ms refresh runs)
  and one `QCoreApplication::processEvents()` to let the layout give the strips their sizes - then the label
  is grabbed. Nothing is injected, nothing waits.
- **Cause and complete:** every label in the file now states plain text at its own seam: `setLines`
  (src/gui/MixerStripTags.cpp:103) for all three labels, `makeBadge` (:78) and `makeLine` (:94) for the
  widgets made with text of their own. Callers checked: `MixerChannelView.cpp:192-194`, `VcaStripView.cpp:84`,
  `MixerView.cpp:594`, `MixerStripTags.cpp:126-128`. The VCA strip's badge gets the same format through
  `makeBadge`; the mixer's other labels (the name field, which is a `QLineEdit`, and the insert list) are not
  on this function's path.
- **No collateral damage:** the change adds no field, limit or check; it sets a widget property on the GUI
  thread. No project, save or config data is read or written, so old projects load as before, and a name
  without markup renders exactly as it did (`Qt::AutoText` already chose plain text for it). The seven-test
  mixer family above still passes (logs/test-7-family.log, exit 0), including the tests that read the same
  labels through their tooltips (`routesAreNamedByChannelNeverById`, `theRoutingViewShowsWhereSignalComesFrom`,
  `theCompactDensityKeepsTheEssentials`).
- **Realtime:** nothing on the audio thread. The fix is three `QLabel::setTextFormat` calls reached from
  `MixerView::syncWithMixer` (GUI thread, timer or user action); no allocation, lock, wait, signal or log is
  added to any render or process path.
- **Undo:** unchanged. The test's rename is still one undo step through `mixer.rename_channel`
  (`renamingFromTheStripIsOneUndoStep` passes, logs/test-7-family.log); no command was added or changed.
- **Verdict FIXED**, not ALREADY-FIXED or FALSE-POSITIVE: the RED runs above show the defect on this branch
  before the product change. So the conditional item ("if your verdict is ALREADY-FIXED or FALSE-POSITIVE,
  cite the code or contract") does not apply: the defect is real and this branch carried it
  (src/gui/MixerStripTags.cpp:110 at the parent commit 8e48d6bd35, reproduced in logs/test-8-revert.log).

## Other findings

- The same names still reach tooltips: `label->setToolTip(text)` (src/gui/MixerStripTags.cpp:111) and the
  strip's own tooltip (src/gui/MixerStripInfo.cpp:266, with `channel->m_name` at :261). Whether QToolTip reads
  its text as rich text was not verified in this session, and escaping there would change the text that
  `toolTip()` readers (agents, tests, screen readers) get, so it is left alone - a separate finding if it is
  one.
- `m_insertList` (src/gui/MixerChannelView.cpp:212) shows effect names in a `QLabel` too; those names come
  from plugin descriptors rather than from the strip's name field, and it is outside this finding.
