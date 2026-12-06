FALSE-POSITIVE
new-p21-171: FALSE-POSITIVE

# Cluster new-p21-171: the sfizz flex-EG shape cache is "not thread-safe"

## Verdict

**FALSE-POSITIVE.** The two statements the finding rests on do not hold for this product:

- *"when: concurrent voice init on the audio thread"* - the render path never touches the cache. Voice/stage init reads the
  curve that is already stored in the `FlexEGPoint`; it never calls `FlexEGs::getShapeCurve` or `clearUnusedCurves`
  (`plugins/SfzPlayer/sfizz/src/sfizz/FlexEnvelope.cpp:278`).
- *"read/written without synchronization"* - true of the container, but there is only ever one thread in it. Every product
  entry into the parser is `SfzPlayer::installSynth`, and all four of its call sites run on the instrument's own (UI) thread.
  A data race needs two threads; this code has one.

No product file is changed. The report is the whole patch, which is the supported closure for a claim (the pre-submit check
reports it as `PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract`).

## Evidence

### 1. The audio thread reads the point, not the map

The render path only ever asks a point for its curve: `FlexEnvelope::Impl::advanceToStage`
(`plugins/SfzPlayer/sfizz/src/sfizz/FlexEnvelope.cpp:265-281`) does `stageCurve_ = &point.curve();` at line 278, and
`FlexEnvelope::Impl::process` uses that pointer.

`FlexEGPoint::curve()` (`plugins/SfzPlayer/sfizz/src/sfizz/FlexEGDescription.cpp:21-27`) is the whole render-side accessor:

```cpp
const Curve& FlexEGPoint::curve() const
{
    if (shapeCurve_)
        return *shapeCurve_;
    else
        return Curve::getDefault();
}
```

It reads the member `shapeCurve_` (a `std::shared_ptr<Curve>`, `FlexEGDescription.h:38`) and nothing else. Neither
`getShapeCurve` (`FlexEGDescription.cpp:38-72`), nor the map (`:30-36`), nor `clearUnusedCurves` (`:76-86`) appears on any
path from `playImpl` (`plugins/SfzPlayer/SfzPlayer.cpp:342-355`, which reaches `renderPeriod` at `:321-340`).

`shapeCurve_` is written in exactly one place, `FlexEGPoint::setShape` (`FlexEGDescription.cpp:15-19`), and `shape_` likewise;
`grep` over `plugins/SfzPlayer/sfizz/src/sfizz/` finds no other writer of either member.

### 2. The only writer is the SFZ parser

- `FlexEGs::getShapeCurve` has one caller: `FlexEGPoint::setShape` (`FlexEGDescription.cpp:18`).
- `FlexEGPoint::setShape` has one caller: `Region::parseOpcode`, case `eg&_shape&`
  (`plugins/SfzPlayer/sfizz/src/sfizz/Region.cpp:1576-1578`). That is an opcode handler, i.e. parse time.
- `FlexEGs::clearUnusedCurves` has one caller: `Synth::Impl::finalizeSfzLoad`
  (`plugins/SfzPlayer/sfizz/src/sfizz/Synth.cpp:728`), which runs at the end of `Synth::loadSfzFile`/`loadSfzString`
  (`Synth.cpp:634-661`, `:663-687`).

So every read and write of the cache happens between "an .sfz is being parsed" and "the parse finished". Nothing else in the
tree names `FlexEGs::` (searched with `multi_grep` over the whole checkout: only `FlexEGDescription.cpp/.h`, `Region.cpp:1578`
and `Synth.cpp:728`).

### 3. Every parse in this product runs on the instrument's own thread

The chain from the DAW to the parser is `SfzSynth::load` -> `Sfizz::loadSfzFile` -> `Synth::loadSfzFile`:

- `plugins/SfzPlayer/SfzSynth.cpp:46-49` is the only product call of `loadSfzFile` (`sfizz.cpp:48-50` is the wrapper it goes
  through); `sfizz_wrapper.cpp:24-27` is the C API, which this product does not call (no `sfizz_load_file` user outside the
  wrapper).
- `SfzSynth::load` has one caller: `SfzPlayer::installSynth` (`plugins/SfzPlayer/SfzPlayer.cpp:188-191`).
- `installSynth` has four call sites, all on `this`'s thread:
  - `openFile`, `SfzPlayer.cpp:219` - reached from the instrument window, from `loadFile` (`:231`, the `plugin.open_file`
    control command, `src/core/ControlCommandsPluginState.cpp:303-319`) and from `loadSettings` (`:256`, project load).
    Control commands are executed on the application thread: `ControlRegistry::runOnUiThread`,
    `src/core/ControlRegistry.cpp:219-229`, `QMetaObject::invokeMethod(app, ..., Qt::BlockingQueuedConnection)` at `:228`.
  - `exportPreparing`, `SfzPlayer.cpp:156` - the signal is emitted by `ProjectRenderer::startProcessing`
    (`src/core/ProjectRenderer.cpp:272`) **before** `start()` spins the render thread (`:275-281`); the design note says so
    explicitly: "`ProjectRenderer::startProcessing` (main thread) emits the new `Song::exportPreparing`"
    (`docs/050-features/Q050-484.md:34`).
  - `exportFinished`, `SfzPlayer.cpp:162` - connected to `QThread::finished` (`ProjectRenderer.cpp:273`) and delivered to the
    `SfzPlayer` on its own thread: "`Song::exportFinished` (main thread, queued from the render thread's end)"
    (`docs/050-features/Q050-484.md:35`).
  - `scheduleReload` (`SfzPlayer.cpp:236-245`) does not parse; it posts `QMetaObject::invokeMethod(this, ..., Qt::QueuedConnection)`
    (`:239`, `:244`) so the reload lands on the object's thread. Its comment at `:118-122` says the same: automation changes
    the models on the render thread, the signals are held back there, and the reload is requested from the object's thread.
- One object, one thread: `m_synth` is an `RtPublished<SfzSynth>` (`plugins/SfzPlayer/SfzPlayer.h:106`), whose contract is
  "One object the render path reads and a non-realtime thread replaces" (`plugins/SfzPlayer/RtPublished.h:23-33`). The render
  thread only ever `acquire()`s a synth that was built, parsed and `replace()`d from the UI thread
  (`SfzPlayer.cpp:141`, `:346`), so it never observes a half-built cache either.

sfizz's own threads do not help the finding: the only threads inside the vendored library are `FilePool`'s sample dispatch and
garbage threads (`plugins/SfzPlayer/sfizz/src/sfizz/FilePool.h:372-373`), which move sample data and never parse a region;
`plugins/SfzPlayer/*.cpp|*.h` (the wrapper) contains no thread, `QThread`, `QtConcurrent` or `std::async` at all (0 matches).

### 4. Consequence

Two threads would both have to be inside `getShapeCurve`/`clearUnusedCurves` for the `flat_hash_map` to race. The only caller
of either is the parse path, and the parse path is entered from one thread per instrument. "Concurrent voice init on the
audio thread" is not a path that exists: voice init cannot call the cache at all (section 1). Adding a mutex would add an
unlocked-object-free serialisation to a single-threaded path and change nothing observable - and it is the audio thread that
the finding worries about, where nothing may lock.

## What I did not do, and why

- No product change, so no RED/GREEN pair and no step-4b reverse-patch run: there is nothing to revert.
- No regression test. A test for this claim can only be (a) a concurrent stress that would either pass in both states or be
  the "no sleeps or races" case the rules forbid, or (b) a source-text check that a mutex exists - which would pass only
  because of the mutex, not because any behaviour changed, i.e. exactly the "test proves nothing" send-back. The honest
  artifact for a not-real verdict is the code reference, which is what the manifest carries.
- TSan is not available on this machine (stated in the brief), so the argument above is a design/call-graph argument. It is
  stronger than a detector run would be here: a race needs two threads, and the call graph shows one.

## Test matrix

Nothing is tested because nothing changed; the table records why each path is out of reach of the defect.

| Path | Case | Why it cannot reach the cache off one thread |
| --- | --- | --- |
| normal path | open an .sfz, render it | parse on the UI thread (`SfzPlayer.cpp:188-191`); render reads `point.curve()` only (`FlexEnvelope.cpp:278`) |
| failure | unreadable / region-less file | `installSynth` returns before `m_synth.replace` (`SfzPlayer.cpp:192-204`); still one thread |
| exhaustion | polyphony / voice count changes | rebuild through `scheduleReload`, posted to the object's thread (`SfzPlayer.cpp:236-245`) |
| reconfiguration | sample-rate change, export preload, quality/oversampling | `scheduleReload`, `exportPreparing`/`exportFinished` - all main thread (section 3) |
| audio thread | every render period | no cache access; no lock, allocation or call into the parser is added by this report |
| supported-platform build | Qt 5.15 / Qt 6 / MSVC | no code change, so no build risk |

## Commands and exit codes

Every log named below is in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-171.r1/logs`. Exit codes are the shell's
own `$?` for the command as written (no pipe).

Gates, before the report was written (log: `gates-1.log`):

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py \
  /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-171 > gates-1.log 2>&1
EXIT=0
```

The table it printed:

```
feature-check kads-new-p21-171 (base 8e48d6bd3, 0 changed files; ...)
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

No build and no test run: no product file changed, so there is no target to rebuild and no test whose result would differ.
The evidence above is read from the sources in this worktree at commit `8e48d6bd35`.

Completion check (log: `submit-1.log`):

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py \
  /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-171 new-p21-171 > submit-1.log 2>&1
EXIT=0
```

```
PRE-SUBMIT CHECK for new-p21-171
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p21-171.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  PASS  gates (feature_check.py)
RESULT: PASS - submit
```

## Self-check

Answers to the pre-submit ASK items, in order.

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** There is no product
   change and therefore no regression test; the pre-submit check's claim branch covers this
   (`tests added or changed - claim-only closure`). See "What I did not do, and why" for why a test here would prove nothing.
2. **"The test is deterministic."** No test. The argument is a static call-graph one with no timing component: it names the
   one caller of `setShape` (`Region.cpp:1578`), the one caller of `clearUnusedCurves` (`Synth.cpp:728`) and the four call
   sites of `installSynth` (`SfzPlayer.cpp:156,162,219,242`).
3. **"The fix is at the cause and complete: every caller and sibling checked."** Every caller and sibling was walked: the two
   cache entry points and their only callers (section 2), the render-side accessor and its only user `FlexEnvelope.cpp:278`,
   the sibling `FlexEGPoint::getTime`/`getLevel` (`FlexEGDescription.cpp:89-95`, `:97-103`: pure, no cache), the wrapper's
   four `installSynth` call sites, and the vendored library's internal threads (`FilePool.h:372-373`, sample data only).
4. **"No collateral damage."** No file under `src/`, `include/` or `plugins/` is touched, so old projects load and render
   exactly as before; `git diff` for this unit contains one document.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it."**
   `FlexEGDescription.cpp:15-19` and `:21-27` (writer vs render reader), `Region.cpp:1576-1578` and `Synth.cpp:728` (the only
   callers, both parse time), `FlexEnvelope.cpp:278` (the audio-thread accessor), `SfzPlayer.cpp:188-191, 236-245`,
   `ControlRegistry.cpp:219-229`, `ProjectRenderer.cpp:272-280` (one thread per parse), `RtPublished.h:23-33` (the intended
   contract: the render path only reads a published object).

## Other findings

- Not fixed, not investigated beyond reading: `getShapeCurve` keys the cache on a `float` (`FlexEGDescription.cpp:42`). If a
  malformed `.sfz` can put a NaN into `eg&_shape&` (`Registry`/`OpcodeSpec` clamping not traced), every lookup of that NaN
  would miss (`NaN != NaN`), inserting a new entry per opcode instead of reusing one. It is bounded by the next
  `clearUnusedCurves` and is unrelated to the reported race.
- The vendored file is registered as unmodified vendoring (`tests/upstream-modifications.txt:4575-4576`); nothing here
  changes that, and the sibling `FlexEnvelope.cpp` modification from cluster new-p21-169 (`:4577`) is untouched.
