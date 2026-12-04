FALSE-POSITIVE

# Cluster new-p9-324: The legacy oscilloscope may copy from a reused audio buffer

new-p9-324: FALSE-POSITIVE

## Finding

`src/gui/widgets/Oscilloscope.cpp:76-82, 93-99`: `Oscilloscope::setActive(true)` connects
`AudioEngine::nextAudioBuffer(const SampleFrame*)` to `Oscilloscope::updateAudioBuffer` with the default
connection type. The engine emits from the audio thread (`src/core/AudioEngine.cpp:1213`,
`emit nextAudioBuffer(m_outputBufferRead.get());`), so the connection would be queued, and the GUI slot would
`memcpy` from an engine buffer that the next period may already be overwriting.

## Verdict: the reported path is unreachable on this branch

The race needs a live `lmms::gui::Oscilloscope` widget on the GUI thread. This branch never constructs
one:

- `include/Oscilloscope.h:44` declares `lmms::gui::Oscilloscope : public QWidget`. Its only constructor is
  `src/gui/widgets/Oscilloscope.cpp:42`. The connection to `nextAudioBuffer` is made only in the member
  function `setActive()` (`src/gui/widgets/Oscilloscope.cpp:96-98`), which the constructor calls
  (`:53`). Making the connection therefore needs a widget instance.
- A repository-wide fff search for `Oscilloscope` (excluding the vendored Carla/ZynAddSubFx FLTK UIs) found no
  `new Oscilloscope` or `Oscilloscope(` call site for the widget. The only other users of `Oscilloscope.h` are
  `src/gui/editors/SongEditor.cpp:71` (a leftover `#include`, no use) and the Oscilloscope *effect plugin*
  (`plugins/Oscilloscope/Oscilloscope.h:35`, `class Oscilloscope : public DefaultEffect`). That is a different
  class with its own header, and it feeds its GUI through its own ring buffer, not `nextAudioBuffer`.
- The widget's only construction site was removed by commit `68acfcd27c` ("ui (0.5.0 lane 3, WIP): ... header
  readouts ..."). Its SongEditor.cpp hunk (saved as `logs/01-songeditor-removal.diff`, lines 126-137) deletes:
  ```
  -	auto vc_w = new QWidget(tb);
  -	vcw_layout->addWidget( new Oscilloscope( vc_w ) );
  -	vcw_layout->addWidget( new CPULoadWidget( vc_w ) );
  -	getGUI()->mainWindow()->addWidgetToToolBar( vc_w );
  ```
  `git log -S"new Oscilloscope" -- src/gui` lists only `68acfcd27c` and the upstream `ec37f347de` (#5488)
  that introduced it, so nothing has added it back since.
- The other `nextAudioBuffer` subscribers on the branch are test lambdas
  (`tests/src/core/AudioDeviceDiagnosticsTest.cpp:153`, `tests/src/core/AudioEngineTeardownTest.cpp:585,620`).
  They are not the widget, and the finding does not mention them.

Since no widget instance exists, `updateAudioBuffer` is never connected and never runs. No user action,
project or setting (`ui/displaywaveform` is read only by that constructor and by SetupDialog) can reach the
copy. No product code was changed, so there is no regression test. A test cannot fail on a path that the
shipping program never builds.

If someone puts the widget back in the header, this finding applies again. The right fix then is the one the
finding suggests: a preallocated lock-free handoff, or a direct connection into a copy made on the audio
thread. The plugin's `OscilloscopeGraph` ring-buffer reader is the model to follow.

## Commands and exit codes

- `git log --oneline -S"new Oscilloscope" -- src/gui` printed `68acfcd27c` and `ec37f347de`, EXIT=0
- `git show 68acfcd27c -- src/gui/editors/SongEditor.cpp > logs/01-songeditor-removal.diff`, EXIT=0
  (204 lines; the removal hunk is at lines 126-137)
- Gates: see the next section.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-324 > logs/02-feature-check.log 2>&1; echo EXIT=$?`
gave EXIT=0:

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

Delegation: Haiku ran the feature_check gate and reported the table and exit code; I checked both against the
log. I did the diagnosis myself: a handful of fff searches and one `git log -S`, which was smaller than writing
a request. No product code changed, so there was no test or fix to give Sonnet or DeepSeek.

## Self-check

- **Regression test fails without the fix and passes with it:** not applicable. The verdict is
  FALSE-POSITIVE and no product file changed (`git show --stat HEAD` lists only this report). With nothing to
  revert there is no red/green pair, and no test can reach the reported code because the shipping program
  never builds the widget (see Verdict).
- **Test is deterministic:** not applicable. No test was added or changed.
- **Fix at the cause and complete; callers and siblings checked:** nothing was changed. I checked every
  subscriber to the signal: `nextAudioBuffer` appears only at `src/core/AudioEngine.cpp:1213` (emit),
  `src/gui/widgets/Oscilloscope.cpp:97,106` (the unreachable widget) and the test lambdas at
  `tests/src/core/AudioDeviceDiagnosticsTest.cpp:153` and `tests/src/core/AudioEngineTeardownTest.cpp:585,620`.
  The sibling scope, the Oscilloscope effect plugin (`plugins/Oscilloscope/`), does not use `nextAudioBuffer`.
- **No collateral damage:** no product code, data format or limit changed. Projects and saved data are
  untouched. The gate run gave RESULT: PASS, EXIT=0 (`logs/02-feature-check.log`).
- **FALSE-POSITIVE evidence (file:line):** the widget class is declared at `include/Oscilloscope.h:44` and its
  constructor is at `src/gui/widgets/Oscilloscope.cpp:42`. There is no construction site in the tree; the only
  includer is `src/gui/editors/SongEditor.cpp:71`, which does not use it. The construction
  (`new Oscilloscope( vc_w )`) was removed in commit `68acfcd27c`, at lines 126-137 of
  `logs/01-songeditor-removal.diff`. `git log -S"new Oscilloscope" -- src/gui` shows nothing has added it back.

## Other findings

- `lmms::gui::Oscilloscope` (`include/Oscilloscope.h`, `src/gui/widgets/Oscilloscope.cpp`) and the
  `#include "Oscilloscope.h"` / `#include "CPULoadWidget.h"` in `src/gui/editors/SongEditor.cpp:62,71` are now
  dead code. Removing them is a separate clean-up and is not done here.
