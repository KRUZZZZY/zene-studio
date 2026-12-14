FALSE-POSITIVE

# cluster new-p16-268 - "An empty successful peak response renders as a blank preview"

Finding: BUG 14, `src/gui/shell/WaveformPreview.cpp:82` (historical line; today `readPeaks()` is
`src/gui/shell/WaveformPreview.cpp:109-128`).

## Verdict

The reading of the widget is accurate, the trigger is not. `readPeaks()` at
`src/gui/shell/WaveformPreview.cpp:118-127` appends nothing when an ok reply carries an empty
`peaks` array, keeps `m_message` empty (`setPath()` cleared it at `:89`), and `paintEvent()` then
draws that empty string (`src/gui/shell/WaveformPreview.cpp:150-155`). But the condition the
finding describes - "a readable empty audio file returns a successful response with an empty
`peaks` array" - cannot happen in this tree: `browser.peaks` refuses empty audio with a typed
error, and every successful answer carries at least one bucket. So the preview's empty state always
has text: the refusal sentence, or "Analysing waveform..." while a job runs.

## Evidence that the empty-success reply is not producible

Static chain, read this session:

1. `src/core/ControlCommandsBrowser.cpp:207-213` - when the peak cache refuses, `browser.peaks`
   returns `ControlErrorKind::Refused` and no result at all ("no peak map for %1: %2"), with the
   comment "A typed refusal, never an empty waveform: a flat line drawn for a file nobody could
   read is a lie about the audio."
2. `src/core/BrowserPeakCache.cpp:170-179` - `computeFor()` refuses a file whose header reports
   `frames <= 0 || channels <= 0` (the readable-but-empty case) instead of building an entry.
3. `src/core/BrowserPeakCache.cpp:181-185` - `buckets = min(BaseBuckets, frames)`, and frames is at
   least 1, so an entry has at least one bucket; `:139-151` `peaksFromBounds()` emits exactly one
   pair per bucket; `:205-211` stores that. A computed entry is never empty.
4. `src/core/BrowserPeakCache.cpp:268-276` - `peaksFor()` clamps the asked resolution to at least
   one bucket (`std::clamp(buckets, 1, std::max(entry.baseBuckets, 1))`) and aggregates the stored
   non-empty peaks, so a successful `Answer` is never empty.
5. `src/core/PeakJobs.cpp:143-146` - the background route adopts only a successful `computeFor()`
   entry, so `browser.peaks_start` feeds the cache by the same rule; the widget's two routes into
   `readPeaks()` (`setPath()` at `:96` and `:103`, and `PeakJobs::ready` at `:66-71`) both end at
   `browser.peaks`.
6. The contract is written down: `include/BrowserPeakCache.h:121-123` - "False with \a error set
   when the file cannot be read (a directory, a format libsndfile does not know, a decode error) -
   a typed refusal, never an empty success."

Dynamic check, run this session against the built `zene` over the control socket, asking exactly
what the widget asks (`buckets` 512), on both the synchronous and the background route:

```
== browser.peaks, buckets=512 (what WaveformPreview asks for) ==
0-frame wav            ok=false kind=refused message='no peak map for .../zero-frames.wav: ... carries no usable length in its header (frames=0, channels=1)'
0-byte wav             ok=false kind=refused message='no peak map for .../zero-bytes.wav: Format not recognised.'
1-frame wav            ok=true  peaks=1 buckets=1 frames=1 duration=2.2675736961451248e-05
4096-frame wav         ok=true  peaks=512 buckets=512 frames=4096 duration=0.09287981859410431

== browser.peaks_start then browser.peaks, the background path ==
0-frame wav (after)    ok=false kind=refused message='no peak map for .../zero-frames.wav: ... carries no usable length in its header (frames=0, channels=1)'
0-byte wav (after)     ok=false kind=refused message='no peak map for .../zero-bytes.wav: Format not recognised.'
1-frame wav (after)    ok=true  peaks=1 buckets=1 frames=1 ...
4096-frame wav (after) ok=true  peaks=512 buckets=512 frames=4096 ...

EMPTY SUCCESSES: []
```

The smallest readable audio (one frame) answers **one** peak, not zero: there is no empty success
to render. The probe exits 0 only when no empty success was seen; it exited 0.

## Why not ALREADY-FIXED

Nothing was fixed, because nothing is broken: the widget's empty branch still has no fallback text
of its own, and the branch is unreachable through the product. The finding's "what" describes real
code; its "when" does not exist. That is a false positive, not a repaired defect.

## Test matrix (procedure step 3)

| Path | Behaviour | Seen where |
| --- | --- | --- |
| normal | 1-frame WAV: ok, 1 peak; 4096-frame WAV: ok, 512 peaks | probe transcript above |
| failure | 0-frame WAV refused ("carries no usable length"); 0-byte `.wav` refused ("Format not recognised"); non-audio text file refused | probe; and the existing `ControlBrowserCommandsTest::refusalsAreTypedAndChangeNothing`, `tests/src/core/ControlBrowserCommandsTest.cpp:653-661` |
| exhaustion | `buckets` clamped to 1..2048 by the command schema (`src/core/ControlCommandsBrowser.cpp:370-373`) and by `peaksFor` (`src/core/BrowserPeakCache.cpp:268`); a 1-frame file answers 1 bucket, never 0 | probe + code |
| reconfiguration | cache clear, changed file, LRU eviction (Capacity 32) all recompute through `computeFor`, which refuses empty audio | `src/core/BrowserPeakCache.cpp:214-241`, `:294-322` |
| audio-thread | no product change; `WaveformPreview` is a GUI widget, `PeakJobs`' reader is a worker thread, nothing runs per audio period | no diff |
| supported platforms | no code change, so Qt 5.15 / Qt 6 / MSVC are untouched | no diff |

## No regression test, and why that is the honest answer

A test that selects a 0-frame WAV and asserts `preview.message()` is not empty passes **without any
product change** - it would be exactly the "test that passes without the fix" the brief calls a
wrong test. And there is no seam through which a test could hand the widget an ok-with-empty reply,
because no producer of `browser.peaks` can create one: inventing such a seam would be an
unrequested product change for a defect that does not exist. This is therefore a claim-only closure
(the submission check's `tests added or changed` path for a FALSE-POSITIVE), to be verified by
independent QA against the code and contract cited above.

## Commands run, with exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-268.r1/logs`.

1. `cd /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-268 && timeout 280 cmake --build build --target zene -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-268.r1/logs/build-1.log 2>&1; echo EXIT=$?`
   -> `EXIT=0`, log ends `[100%] Built target zene` with nothing recompiled: the probed binary is the
   HEAD source (log: `build-1.log`).
2. `cd /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-268 && timeout 280 python3 /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-268.r1/logs/probe-empty-peaks.py build/zene > /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-268.r1/logs/probe-empty-peaks.log 2>&1; echo EXIT=$?`
   -> `EXIT=0`, transcript above, `EMPTY SUCCESSES: []` (log: `probe-empty-peaks.log`).
3. `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-268`
   -> `EXIT=0`, `RESULT: PASS` - all eight gates PASS (fork-sources, all-sources-reproduce,
   no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity and file-length
   both "no new item in your files"). Table in `gates-1.log`.
4. `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-268 new-p16-268`
   -> `EXIT=0`, `RESULT: PASS - submit`: no FAIL item, and the five ASK items are answered in the
   `## Self-check` section below. Table in `submit-1.log`.

## Self-check

**ASK: The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
No product change was made, so no RED/GREEN pair exists. The finding's trigger ("successful empty
`peaks`") is refused before the widget sees it (probe above, `EMPTY SUCCESSES: []`), so a test of
the reported behaviour passes on unmodified HEAD; that would be a test that proves nothing, which
the brief forbids. Evidence for the verdict is the probe plus the code chain.

**ASK: The test is deterministic: no wall-clock timing, sleeps or races.**
Not applicable: no test was added. The probe's decisive answers are synchronous `browser.peaks`
replies (a refusal is returned by `peaksFor` on the first call); the background leg only waits for
the job's own completion before asking again, and its result is the same refusal.

**ASK: The fix is at the cause and complete: every caller and sibling of what you changed was
checked and stays consistent.**
No change. For completeness I checked every reader of the command: `WaveformPreview` is its only
GUI consumer (`src/gui/shell/BrowserPanel.cpp:121` owns the one instance, `:289-297` sets its path;
no other product file includes `WaveformPreview.h` - only
`src/gui/shell/BrowserPanel.cpp:51`; `tests/src/gui/BackgroundTasksGuiTest.cpp:50` is a test), both routes into `readPeaks()` end at the same command
(`src/gui/shell/WaveformPreview.cpp:66-71`, `:96` and `:103`), and both producers of the peak cache go through
`computeFor()` (`src/core/BrowserPeakCache.cpp:236`, `src/core/PeakJobs.cpp:145`). Nothing to keep
consistent.

**ASK: No collateral damage: old projects and saved data still load as before, and any limit or
check you added does not hit other callers that legitimately exceed it.**
No product file, limit or check was touched; the branch diff is this report alone.

**ASK: If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
contract that shows it.**
`src/core/BrowserPeakCache.cpp:170-179` (empty audio refused), `:181-185` and `:139-151` (an entry
always holds >= 1 bucket), `:268-276` (a successful answer is never empty),
`src/core/ControlCommandsBrowser.cpp:207-213` (`browser.peaks` answers a refusal, never an empty
waveform), `src/core/PeakJobs.cpp:143-146` (the background route adopts only computed, non-empty
entries), and the written contract at `include/BrowserPeakCache.h:121-123` ("a typed refusal, never
an empty success"). `src/gui/shell/WaveformPreview.cpp:113-117` shows that refusal as the widget's
message, which the empty-state paint at `:150-155` then draws.

## Other findings

- `src/gui/shell/WaveformPreview.cpp:150-155` has no fallback text of its own: if a future producer
  of `browser.peaks` ever answered success with an empty array, the preview would paint blank.
  Unreachable today (above); noted, not changed, to keep this job to the reported behaviour.
- My probe's per-job poll read the task state from the wrong key, so it printed `state=None` every
  time; that field proves nothing and is not used. The background leg's evidence is that
  `browser.peaks` refuses the very file `browser.peaks_start` was asked to read, and the static
  rule at `src/core/PeakJobs.cpp:143-146` is what rules out an adopted empty entry.
