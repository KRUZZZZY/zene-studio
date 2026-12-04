FIXED

# Cluster new-p16-237: malformed string-pair payloads were accepted

**Verdict: FIXED.** The drag-enter gate took a StringPair payload whenever its key half matched an
allowed key, without checking that the payload is a pair at all. A payload of `sampledata` (no
separator, no value) decoded to key `sampledata` and an empty value, the target accepted the drag,
and `SampleClipView::dropEvent` then replaced the clip's own audio with
`SampleBuffer::fromBase64("")` - an empty buffer. The gate now refuses a payload that is not
`key:value` with both halves present, which is one place for all twelve drop targets.

## The defect, in the code

- `src/gui/StringPairDrag.cpp:140` - `StringPairDrag::processDragEnterEvent()`, the gate every
  internal drop target calls (`_dee->hasFormat()` on both StringPair formats, then the key half
  against the allowed list). Before this fix it asked only for the format and the key; nothing
  asked whether there was a value.
- `src/core/Clipboard.cpp:167` - `decodeKey()` is `payload.section( ':', 0, 0 )` and
  `src/core/Clipboard.cpp:179` - `decodeValue()` is `section( ':', 1, -1 )`. For the payload
  `sampledata` they answer key `sampledata` and value `""` - a well-formed pair is not required for
  either half to come out, so the gate had nothing to compare against.
- The harm, on two real receivers:
  - `src/gui/clips/SampleClipView.cpp:177` accepts the drag for `samplefile,sampledata` and
    `src/gui/clips/SampleClipView.cpp:203` hands the decoded value to
    `setSampleBuffer( SampleBuffer::fromBase64( ... ) )`. `SampleBuffer::fromBase64("")` returns
    `SampleBuffer::emptyBuffer()` (`src/core/SampleBuffer.cpp:148`), so the clip's audio is
    replaced by an empty buffer and the song is marked modified.
  - `src/gui/widgets/FloatModelEditorBase.cpp:194` accepts for `float_value,automatable_model` and
    `src/gui/widgets/FloatModelEditorBase.cpp:205` does `model()->setValue( LocaleHelper::toFloat( val ) )`:
    an empty value sets the knob's model to 0.
- Confirmed empirically before the change: `logs/test-1.log` and `logs/test-3.log` show the gate
  returning 1 and the event accepted for `"samplefile"`, `"sampledata"`, `"samplefile:"`,
  `"sampledata:"` under both StringPair formats, and show the malformed `sampledata` drag wiping a
  sample clip's audio (`clip->sample().sampleSize() > 0` returned FALSE).

## The fix

- `src/gui/StringPairDrag.cpp:70` - new `carriesAPair()`, a file-local helper: it reads the payload
  of the format the shared decoders choose (V2 when present, else the historical StringPair) and
  requires a separator colon with something on both sides of it.
- `src/gui/StringPairDrag.cpp:153` - `processDragEnterEvent()` returns false (and ignores the event)
  for a payload that is not a pair, before the allowed-key comparison.

No header changed, so no other target needed a rebuild beyond `zene` and the test; no producer
changed, so the bytes a drag publishes are exactly what they were; no public API changed.

### Every caller and sibling checked

All twelve call sites of the changed function go through it, so all are covered by the one check:
`src/gui/clips/AutomationClipView.cpp:436`, `src/gui/clips/ClipView.cpp:459`,
`src/gui/clips/SampleClipView.cpp:177`, `src/gui/editors/AutomationEditor.cpp:2292`,
`src/gui/editors/TrackContainerView.cpp:565`, `src/gui/instrument/EnvelopeAndLfoView.cpp:231`,
`src/gui/instrument/InstrumentTrackWindow.cpp:562`, `src/gui/tracks/AutomationTrackView.cpp:53`,
`src/gui/tracks/SampleTrackView.cpp:221`, `src/gui/tracks/TrackContentWidget.cpp:320`,
`src/gui/tracks/TrackView.cpp:407`, `src/gui/widgets/FloatModelEditorBase.cpp:194`.

The other paths into the same decode were checked and stay as they are:

- `TrackContentWidget::canPasteSelection()` (`src/gui/tracks/TrackContentWidget.cpp:345`) parses the
  value before the gate, and `ClipView`/`TrackContentWidget` ignore the event when it fails;
  nothing there accepts a drag, so no receiver acts on the empty value.
- The clipboard path (`Clipboard::copyStringPair`, `src/core/Clipboard.cpp:130`) is never a drag:
  `ClipView::paste()` reads it, and pasting a value that is not there is refused by the same type
  comparison. No change needed, and none made.
- The session grid has its own gate (`src/gui/SessionGridDrop.cpp:107`) that accepts only when the
  value names an existing audio file, so an empty value is already refused there.
- The producers all pass a real value - `f->fullName()` (file browser), a model id
  (`AutomatableModelView.cpp:179`), a serialized data file (`ClipView.cpp:890`,
  `TrackGrip.cpp:88`), a plug-in name (`PluginBrowser.cpp:429`) - so the new check never rejects a
  drag Zene itself starts. That is what the test's normal-path case pins.

## Test matrix

| Path | Case | Result |
| --- | --- | --- |
| Normal | a well-formed `samplefile:/samples/kick.wav` under either format is still accepted (new case, second half) | PASS with the fix |
| Failure | `samplefile`, `sampledata`, `samplefile:`, `sampledata:`, `:a path`, `` (empty) under both formats are refused, by return value and by event state | FAIL (8) without the fix, PASS with it |
| Failure, real receiver | the malformed `sampledata` drag sent to the live `SampleClipView`; the drop Qt would deliver after an accept is delivered too, and the clip must keep its audio and its source | FAIL (8) without the fix, PASS with it |
| Exhaustion / reconfiguration | not applicable: the gate holds no resource, pool or budget, and nothing is reconfigured. Stated, not tested | - |
| Audio thread | nothing added runs on the audio thread: the helper is a GUI-path string test, called from `dragEnterEvent` only | see Self-check 4 |
| Platforms | `QString`, `QChar`, `QLatin1Char`, `QMimeData` only - Qt 5.15 and Qt 6, no Qt-6-only API, no POSIX assumptions | builds here with Qt 6.12 |

The regression lives in the existing test file for the area, `tests/src/gui/BrowserDragUrlTest.cpp`
(already registered in `tests/fork-sources.txt:2742` and built by `tests/CMakeLists.txt:1126`, so no
new test file and no new registration):

- `tests/src/gui/BrowserDragUrlTest.cpp:525` - `aPayloadThatIsNotAKeyValuePairIsRefused()`.
- `tests/src/gui/BrowserDragUrlTest.cpp:573` - `aMalformedSampledataDragLeavesTheClipsAudioAlone()`.
- Helpers: `handWrittenPair()` (`:110`), `dragEnter()` (`:125`), `saveShot()` (`:138`).
  `saveShot()` is inert unless `ZENE_UITEST_SHOTS` names a directory, so an ordinary run cannot be
  changed by it.

## Evidence: the exact commands and their exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-237.r1/logs/`. Commands ran
from the worktree root unless a `cd build/tests` is shown. Every exit code below is unpiped.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| RED build | `cmake --build build --target zene BrowserDragUrlTest -j4` | 0 | build-1.log |
| RED run | `ctest -R '^BrowserDragUrlTest$' --output-on-failure` (from build/tests) | **8** | test-1.log |
| RED, refined oracle + shots | same ctest with `ZENE_UITEST_SHOTS=<logs>/gui-test-red` | **8** | test-3.log |
| GREEN build | `cmake --build build --target zene BrowserDragUrlTest -j4` | 0 | build-4.log |
| GREEN run | same ctest with `ZENE_UITEST_SHOTS=<logs>/gui-test` | **0** | test-4.log |
| Family build | `cmake --build build --target ArrangerClipboardKeysTest ArrangerFileDropTest LoopDropWarpTest TrackRouteDropTest SampleClipSourceSwapTest SampleEditorDialogTest -j4` | 0 | build-5.log |
| Family run | `ctest -R '^(BrowserDragUrlTest\|ArrangerClipboardKeysTest\|ArrangerFileDropTest\|LoopDropWarpTest\|TrackRouteDropTest\|SampleClipSourceSwapTest\|SampleEditorDialogTest)$' --output-on-failure` | **0** (7/7) | test-6.log |
| 4b revert | `git diff -- src/gui/StringPairDrag.cpp > <logs>/fix.patch` then `git apply -R <logs>/fix.patch` | 0, 0 | shell output |
| 4b RED build | `cmake --build build --target zene BrowserDragUrlTest -j4` | 0 | build-6.log |
| 4b RED run | `ctest -R '^BrowserDragUrlTest$' --output-on-failure` | **8** (18 passed, 2 failed) | test-7.log |
| 4b restore | `git apply <logs>/fix.patch` | 0 | shell output |
| 4b GREEN build | `cmake --build build --target zene BrowserDragUrlTest -j4` | 0 | build-7.log |
| 4b GREEN run | `ctest -R '^BrowserDragUrlTest$' --output-on-failure` | **0** | test-8.log |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** (8/8 PASS) | gate-2.log |
| GUI harness | `QT_QPA_PLATFORM=offscreen python3 <tmp>/gui-harness-237.py build/zene <logs>/gui-harness` | **0** | gui-harness-4.log |

`logs/test-5.log` is an earlier family attempt with **EXIT=8**: the test binaries were not built in
this build tree and CTest reported them `Not Run`, not failed. `build-5.log` built them and
`test-6.log` passed 7/7.

Failing assertions without the fix (`logs/test-7.log`):

```text
FAIL!  : BrowserDragUrlTest::aPayloadThatIsNotAKeyValuePairIsRefused() 'accepted.isEmpty()' returned FALSE.
        (a target allowed a payload that is not a key:value pair: "samplefile" as application/x-zene-stringpair
         (returned 1, event accepted 1); ... "sampledata:" as application/x-zene-stringpair-v2 (returned 1, ...))
FAIL!  : BrowserDragUrlTest::aMalformedSampledataDragLeavesTheClipsAudioAlone() 'clip->sample().sampleSize() > 0'
        returned FALSE. (a malformed drag replaced the clip's audio with an empty buffer)
Totals: 18 passed, 2 failed, 0 skipped, 0 blacklisted, 2599ms
```

## GUI evidence

There is no command that synthesises a drag on the control socket, so the interaction is driven
through the real widget from the regression test and captured from that widget; the live
application is driven over the socket as well, in the same build.

1. **The driven interaction and the state it leaves** (the assertion's own widgets, written during
   `logs/test-4.log`, EXIT 0):

   ```text
   cd build/tests && ZENE_UITEST_SHOTS=<logs>/gui-test ctest -R '^BrowserDragUrlTest$' --output-on-failure
   ```

   - `<logs>/gui-test/1-sample-clip-holds-its-audio.png` (234x31, 809 bytes,
     sha256 `2ec1e6b9523ea9525f17303894d0c929f3936fd71403ed3109810f570825df37`) - the sample clip
     before the malformed drag.
   - `<logs>/gui-test/3-sample-clip-after-the-malformed-drag.png` (234x31, 809 bytes,
     sha256 `2ec1e6b9...df37`, the SAME bytes) - after the driven malformed drag the clip still
     shows its waveform: nothing changed.
   - `<logs>/gui-test/2-song-editor-holds-the-clip.png` and `4-song-editor-after-the-malformed-drag.png`
     (1076x486, sha256 `35c47a64...c9f`, the same bytes) - the arranger around the clip.
   - The contrast, captured from the same test with the product change reverted
     (`logs/test-3.log`, EXIT 8, `ZENE_UITEST_SHOTS=<logs>/gui-test-red`): `3-...png` is 3x31, 115
     bytes, sha256 `bede3507...82d9` - the clip collapsed to a sliver because its audio was wiped,
     and `4-song-editor-after-the-malformed-drag.png` (sha256 `589c19ed...cf52`) shows the lane
     empty where the clip was. I opened both images; the green pair shows the waveform and the red
     pair shows it gone.

2. **The live application** (`logs/gui-harness-4.log`, EXIT 0), `window.screenshot`:

   ```text
   QT_QPA_PLATFORM=offscreen python3 <tmp>/gui-harness-237.py build/zene <logs>/gui-harness
   ```

   `<logs>/gui-harness/harness-arranger-with-the-sample-clip.png` (1600x1000, 156078 bytes,
   sha256 `7603c54bd200ec16da5676eef33a9abe29aeb53ac45c37aff965c91782f03725`): the real binary with
   the fix, the Arranger showing the imported sample clip on the "Dropped" track. The picture shows
   the widget the gate protects, not the refusal itself - the refusal has no visible state of its
   own, which is why (1) is the behavioural capture.

## Registration

`src/gui/StringPairDrag.cpp` is an inherited file and is already listed at
`tests/upstream-modifications.txt:2768`; this cluster's reason is appended to that line in the same
commit. No new product file, no new test file, so `tests/fork-sources.txt` needed no entry. The
list file still ends with a newline.

## Realtime, undo, commands

- Nothing added runs on the audio thread. `carriesAPair()` is called from
  `StringPairDrag::processDragEnterEvent()`, which only a `QDragEnterEvent` handler on the GUI
  thread reaches. It allocates a `QString` for the payload - on a drag, a user action, never in a
  period.
- Undo is untouched: the fix changes whether an event is accepted, adds no command and writes no
  state. A drop that is now refused used to run an undoable edit; it no longer runs at all.
- No control command was added or changed, so
  `tools/mcp-zene-control/zene_control/commands_snapshot.json` does not move.
- No saved data changes: the payload format, the producers and the decoders are unchanged.

## Self-check

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   Product files only, regression left in place and still compiling:
   `git diff -- src/gui/StringPairDrag.cpp > <logs>/fix.patch` (EXIT 0) then
   `git apply -R <logs>/fix.patch` (EXIT 0); `cmake --build build --target zene BrowserDragUrlTest -j4`
   (build-6.log, EXIT 0); `ctest -R '^BrowserDragUrlTest$' --output-on-failure` (test-7.log) ->
   **EXIT 8**, the two cases above. `git apply <logs>/fix.patch` (EXIT 0);
   `cmake --build build --target zene BrowserDragUrlTest -j4` (build-7.log, EXIT 0); the same ctest
   (test-8.log) -> **EXIT 0**. The first RED run, before the fix existed at all, is test-1.log
   (EXIT 8).
2. **"The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values)."**
   Every case injects its own values: the payload bytes are written into a `QMimeData` in the test
   (`handWrittenPair()`), the events are `QDragEnterEvent`/`QDropEvent` objects built in the test and
   delivered synchronously with `QCoreApplication::sendEvent()`, and the assertions read values the
   test itself set. No timer, no sleep, no thread, no polling, no wall clock. The one seam the test
   adds, `saveShot()` (`tests/src/gui/BrowserDragUrlTest.cpp:138`), is an image write gated on
   `ZENE_UITEST_SHOTS`: with the variable unset it does nothing, so it cannot influence a verdict.
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent."**
   The cause is the gate, so the check lives in the gate: all twelve call sites of
   `processDragEnterEvent()` are listed above and each gets the refusal. The other readers into the
   same codec - `TrackContentWidget::canPasteSelection()`, the clipboard paste path, the session
   grid's own gate - were read and are consistent without a change (see the table above). The
   producers were checked one by one; every one passes a non-empty value, so none is newly
   rejected, which the normal-path case pins. `tests/src/gui/SampleEditorDialogTest.cpp:454`
   writes `samplefile:/tmp/dropped.wav` by hand and still passes (test-6.log).
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it."**
   Nothing is saved or loaded differently: the payload format, the producers and both decoders are
   untouched, and the new check reads only what the decoder was already reading. No limit,
   threshold or budget was added - the check is a structural property of the payload, and the only
   payloads it refuses are those whose value half is empty, which no producer in the tree writes.
   The family run (test-6.log, EXIT 0, 7/7) covers the arranger's file drop, the loop drop, the
   track-route drop, the clip source swap, the arranger clipboard keys and the sample editor dialog.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it."**
   Not applicable: the verdict is FIXED, and the defect was measured before the change
   (test-1.log, test-3.log) and after reverting the fix (test-7.log).

## Pre-submit check

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p16-237`
(EXIT 0, `logs/submit-1.log`), copied:

```text
PRE-SUBMIT CHECK for new-p16-237
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p16-237.md
  PASS  tests added or changed - tests/src/gui/BrowserDragUrlTest.cpp
  PASS  gates (feature_check.py)
ASK (answer each in the report's 'Self-check' section, with the evidence):
  ?     The regression test FAILS with your product change reverted and PASSES with it (exit codes).   -> Self-check 1
  ?     The test is deterministic: no wall-clock timing, sleeps or races ...                            -> Self-check 2
  ?     The fix is at the cause and complete: every caller and sibling ...                             -> Self-check 3
  ?     No collateral damage: old projects and saved data still load as before ...                     -> Self-check 4
  ?     If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) ...                   -> Self-check 5
RESULT: PASS - submit
```

## Other findings

- Six in-tree plug-in views keep their own hand-rolled copy of the old gate instead of calling
  `StringPairDrag::processDragEnterEvent()` - `plugins/AudioFileProcessor/AudioFileProcessorView.cpp:190`,
  `plugins/Patman/Patman.cpp:705`, `plugins/ZynAddSubFx/ZynAddSubFx.cpp:772`,
  `plugins/Vestige/Vestige.cpp:877` and `:1184`, `plugins/SlicerT/SlicerTView.cpp:284`,
  `plugins/Lv2Instrument/Lv2Instrument.cpp:339`. Each compares `section( ':', 0, 0 )` against one
  fixed key, so a payload that carries only that key is still accepted there, and the drop handler
  then acts on the empty value: `plugins/AudioFileProcessor/AudioFileProcessorView.cpp:230` decodes
  it and calls `setAudioFile("")` before marking the song modified
  (`plugins/AudioFileProcessor/AudioFileProcessorView.cpp:234-247`). They are not callers of the
  changed function, are outside this finding's target, and are left untouched - a follow-up should
  have them call the shared gate (or the same `carriesAPair()` property) instead of parsing the
  payload themselves.
- `src/gui/tracks/TrackContentWidget.cpp:345` parses the decoded value into a `DataFile` before any
  gate runs; a malformed `clip_<type>` payload therefore still reaches the XML reader. It is
  harmless today (the drag is then refused and the parsed file unused), but the ordering is worth a
  look in a follow-up.
