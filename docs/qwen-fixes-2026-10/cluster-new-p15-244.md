FIXED

# Cluster new-p15-244 — loading a missing Xpressive waveform retained an earlier waveform

Verdict: **FIXED** (BUG 7: REAL on this branch, fixed here).

## Evidence for the verdict

- `plugins/Xpressive/Xpressive.cpp:239-275` (before the fix) — `Xpressive::loadSettings`
  is a full settings load: it replaces both output expressions (`:241-245`), all three
  wave expressions (`:246-248`) and every knob model (`:250-261`) from the element,
  but then called `waveform::loadGraph` for `W1sample`/`W2sample`/`W3sample`
  (`:265-267`) and unconditionally smoothed/copied the raw graphs into the active
  waveform (`:269-274`).
- `src/core/WaveformData.cpp:123-130` — `waveform::loadGraph` replaces the graph only
  on `DecodeStatus::Ok`; on `Missing`/`WrongLength`/`NonFinite`/etc. it keeps the
  graph's current samples and reports the refusal. So a missing or malformed
  `W1sample` left the instance's earlier custom waveform in `m_rawgraphW1`, and
  `:269-274` copied it into `m_graphW1`/`m_W1` — the audible wave. Exactly the finding.
- The load is not partial anywhere inside Xpressive: a missing model attribute is
  `reset()` to the model's default (`src/core/AutomatableModel.cpp:456-459`), a missing
  expression becomes empty (`:241-248`), and the preset/project application path
  restores state onto the existing instance (`JournallingObject::restoreState` →
  `SerializingObject::restoreState` → this `loadSettings`). Retaining only the
  waveform was the inconsistency.
- Precedent/sibling: `plugins/DynamicsProcessor/DynamicsProcessorControls.cpp:88-92`
  already resets to its default curve on any non-`Ok` `loadGraph` result, for the same
  reason. The other `loadGraph` callers (FreeBoy, MultitapEcho, Vibed, Watsyn,
  WaveShaper, BitInvader) keep the current graph; they are out of scope for this
  finding (see "Other findings").

## The fix

`plugins/Xpressive/Xpressive.cpp:263-280` — after each `waveform::loadGraph` call,
when the status is not `Ok`, clear the raw graph to its default (silence:
`graphModel` is zero-filled at construction, `src/gui/widgets/Graph.cpp:488-497`,
and `clear()` zeroes the samples, `:760-766`). The existing smoothing copy
(`:282-287`) then publishes silence into the active graph and the audible
`WaveSample`. Diagnostics are unchanged: `loadGraph` still reports a malformed
payload through `Song::collectError` (`src/core/WaveformData.cpp:113-121`), and a
missing attribute stays silent as before. No format, limit, header, command or
audio-thread change: `loadSettings` is main-thread only.

## Regression test

`tests/src/plugins/XpressiveExpressionHandoffTest.cpp` (already registered; the
plug-in's own sources are compiled into it). Five new cases, all synchronous direct
calls — no threads, sleeps or races:

1. `missingWaveformResetsToDefault` — seed W1 with a custom waveform, load an element
   with no `W1sample`, require raw graph, active graph and audible `W1` all silence.
2. `malformedWaveformResetsToDefault` — same with a wrong-length `W1sample`.
3. `nonFiniteWaveformResetsToDefault` — same with a right-length NaN `W1sample`.
4. `validWaveformLoadsExactly` — control: a valid `W1sample` loads exactly into raw,
   active and audible waves, so the reset is tied to the refusal.
5. `missingWaveformResetsOnlyItsOwnWave` — a missing `W2sample` resets W2 (and W1,
   which the element also does not supply).

Sibling expectation updated in `tests/src/plugins/GraphWaveformLoadTest.cpp`: the
`xpressive` subject now has `refusalRestoresDefault = true` (its default graphs are
silence), so its 11 damaged-payload rows expect the default instead of the previous
custom graph — the same mechanism DynamicsProcessor already uses. No assertion was
weakened; the expectation changed because the behaviour intentionally changed.

## Commands and EXIT codes

Run dir: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-244.r1/logs`.
Worktree: `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-244`.

```
$ cmake --build build --target XpressiveExpressionHandoffTest -j4 > <run>/build-1.log 2>&1
EXIT=0
$ (cd build/tests && ctest -R XpressiveExpressionHandoffTest --output-on-failure) > <run>/test-1-red.log 2>&1
EXIT=8
  FAIL missingWaveformResetsToDefault / malformedWaveformResetsToDefault /
       nonFiniteWaveformResetsToDefault / missingWaveformResetsOnlyItsOwnWave
  PASS validWaveformLoadsExactly (+ the 4 pre-existing handoff cases)
$ cmake --build build --target XpressiveExpressionHandoffTest -j4 > <run>/build-2-green.log 2>&1
EXIT=0
$ (cd build/tests && ctest -R XpressiveExpressionHandoffTest --output-on-failure) > <run>/test-2-green.log 2>&1
EXIT=0
$ (cd build/tests && ctest -R "Xpressive|Waveform|GraphWaveform|ExprSynth|PluginPortsMigration" --output-on-failure) > <run>/test-3-family.log 2>&1
EXIT=8        (10 of 12 "Not Run": those binaries were never built in this worktree;
               not a regression — see below)
$ cmake --build build --target WaveformDataTest GraphWaveformLoadTest xpressive -j4 > <run>/build-3-siblings.log 2>&1
EXIT=0
$ (cd build/tests && ctest -R "WaveformDataTest|GraphWaveformLoadTest" --output-on-failure) > <run>/test-4-siblings.log 2>&1
EXIT=8        (GraphWaveformLoadTest::xpressiveWaves(*): 11 rows expected keep-current;
               WaveformDataTest passed)
$ cmake --build build --target GraphWaveformLoadTest -j4 > <run>/build-4-gwlt.log 2>&1     (after the subject flag flip)
EXIT=0
$ (cd build/tests && ctest -R GraphWaveformLoadTest --output-on-failure) > <run>/test-5-gwlt.log 2>&1
EXIT=0        (all 11 xpressive damage rows + bundledPresetsRoundTripExactly pass)
$ git diff -- plugins/Xpressive/Xpressive.cpp > <run>/fix.patch
EXIT=0
$ git apply -R <run>/fix.patch
EXIT=0
$ cmake --build build --target XpressiveExpressionHandoffTest -j4 > <run>/build-5-4bred.log 2>&1
EXIT=0
$ (cd build/tests && ctest -R XpressiveExpressionHandoffTest --output-on-failure) > <run>/test-6-4bred.log 2>&1
EXIT=8        (4b red: the test fails without the product fix)
$ git apply <run>/fix.patch
EXIT=0
$ cmake --build build --target XpressiveExpressionHandoffTest -j4 > <run>/build-6-4bgreen.log 2>&1
EXIT=0
$ (cd build/tests && ctest -R XpressiveExpressionHandoffTest --output-on-failure) > <run>/test-7-4bgreen.log 2>&1
EXIT=0        (4b green: passes with the fix)
$ cmake --build build --target zene -j4 > <run>/build-7-zene.log 2>&1
EXIT=0
$ python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <wt> > <run>/feature-check-1.log 2>&1
EXIT=0        (RESULT: PASS — fork-sources, all-sources-reproduce, no-upstream-regression,
               check-namespace, no-tautology, doc-figures, complexity, file-length)
```

## Self-check

- Decision with evidence: REAL and FIXED — cited above
  (`plugins/Xpressive/Xpressive.cpp:239-275`, `src/core/WaveformData.cpp:123-130`,
  `src/core/AutomatableModel.cpp:456-459`).
- Deterministic regression test fails without / passes with the fix: yes — RED
  `test-1-red.log` EXIT=8 and the mechanical 4b pair (`test-6-4bred.log` EXIT=8,
  `test-7-4bgreen.log` EXIT=0). No timing, sleeps, threads or races: every step is a
  synchronous `loadSettings` call with fixed in-memory XML.
- Fix at the cause, siblings checked: the reset is at the Xpressive call site, per
  wave graph; `validWaveformLoadsExactly` proves the Ok path is untouched. All
  `waveform::loadGraph` callers were inspected — DynamicsProcessor already resets
  the same way; the remaining keep-current callers are a separate design question
  (below), not changed here.
- No collateral damage: saved format unchanged; valid payloads load bit-exactly;
  bundled presets still round-trip (`bundledPresetsRoundTripExactly` passes in
  `test-5-gwlt.log`); diagnostics unchanged (malformed payloads still report once,
  absent/empty still silent — both asserted by `GraphWaveformLoadTest`).
- Realtime/undo/commands: `loadSettings` runs on the main thread; nothing new on the
  audio thread; no allocation/lock/log added there; no control command added; undo
  untouched (a journal restore of a checkpoint whose waveform was valid still loads
  it exactly; a checkpoint that itself saved the retained custom wave now restores
  silence only when the saved wave attribute is missing/malformed, which is the bug
  being fixed). Local TSan does not run on this box; the change is main-thread only
  and adds no shared state, so there is no new race to reason about.
- Registration and gates: both edited test files were already registered in
  `tests/fork-sources.txt` and the product file in
  `tests/upstream-modifications.txt`; `feature_check.py` reports RESULT: PASS
  (`feature-check-1.log`, EXIT=0), including complexity and file-length (no new item).

## Other findings

- The same keep-current behaviour exists in the other `waveform::loadGraph` callers
  (FreeBoy `plugins/FreeBoy/FreeBoy.cpp:431`, MultitapEcho
  `plugins/MultitapEcho/MultitapEchoControls.cpp:89-90`, Vibed
  `plugins/Vibed/Vibed.cpp:202`, Watsyn `plugins/Watsyn/Watsyn.cpp:587-590`,
  WaveShaper `plugins/WaveShaper/WaveShaperControls.cpp:92`). Whether each of those
  should also reset on a full settings load is a per-plug-in design question outside
  this finding; not changed here. (`GraphWaveformLoadTest` pins keep-current for
  them, so changing any one requires updating that contract deliberately.)
- The report title says "TOTAL: 7 bugs" but only BUG 7 is in this job's finding;
  nothing to do here.
