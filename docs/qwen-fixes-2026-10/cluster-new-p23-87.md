FALSE-POSITIVE

# Cluster new-p23-87 — the LFO shape cache cannot be indexed past its block

The finding's reading of the code is right and its arithmetic is right, but the state it needs
does not exist: `m_lfoShapeData` is allocated with `framesPerPeriod()`
(`src/core/EnvelopeAndLfoParameters.cpp:174-175`), it is filled with exactly
`framesPerPeriod()` entries (`:283-288`), and every read in `fillLfoLevel()` is bounded by the
caller's `_frames` (`:334-342`). The only two callers pass `1` (`src/core/InstrumentSoundShaping.cpp:100`)
or `framesLeftForCurrentPeriod() + noteOffset()` (`src/tracks/InstrumentTrack.cpp:838-840`), and that
sum is at most `framesPerPeriod()` on both branches, because the period is a constant of one
`AudioEngine` (`src/core/AudioEngine.cpp:487-491`, `include/AudioEngine.h:539`, no setter). The
largest block the product can hand `fillLevel()` is therefore exactly the period, and the largest
read index is `period - 1` — the last element of the allocation. No product caller can pass a
larger `_frames`, so there is no overrun to fix and no regression test that could fail before a fix
(the brief's rule: "a test that passes without the fix is a wrong test"). No product file is
changed.

## The finding

```
BUG 4: the LFO shape cache can be indexed past its allocated block
 where: src/core/EnvelopeAndLfoParameters.cpp:fillLfoLevel
 what: the trailing loop reads `m_lfoShapeData[offset]` for `offset` in [0, _frames), but the buffer
       is sized to framesPerPeriod(); a fillLevel call with more frames than one period overruns it
 when: a caller passes _frames larger than Engine::audioEngine()->framesPerPeriod()
 fix: clamp the loop to the cached block size or size the cache to the maximum fill
 difficulty: easy
 confidence: low
```

## 1. The allocation, the fill and the max fill are the same quantity

All line numbers are this worktree at `3f0657056d`; every range below is printed with its line
numbers in `$LOGS/evidence-1-source-lines.log` (sections 1-3, 12).

- `src/core/EnvelopeAndLfoParameters.cpp:174-175` — the cache is allocated once:
  `m_lfoShapeData = new sample_t[Engine::audioEngine()->framesPerPeriod()];`. That is the only
  allocation of this buffer; nothing resizes it (`m_lfoShapeData` matches only `:124`, `:174-175`,
  `:199` (`delete[]`), `:287`, `:337`, `:341`).
- `src/core/EnvelopeAndLfoParameters.cpp:281-294` — `updateLfoShapeData()` writes
  `frames = Engine::audioEngine()->framesPerPeriod()` entries (`:283`, loop `:285-288`). The writer
  and the allocator read the same accessor on the same engine, so the fill never exceeds the
  allocation.
- `src/core/EnvelopeAndLfoParameters.cpp:299-343` — `fillLfoLevel()`: the pre-delay loop (`:312-317`),
  the attack loop (`:334-338`, read at `:337`) and the trailing loop (`:339-342`, read at `:341`) all
  advance the same `offset`, and every one of them is guarded by `offset < _frames`. So the highest
  index ever read is `_frames - 1`, whatever `_frames` is.

The finding's premise is therefore only the question "can `_frames` be larger than the period?" -
answered in section 2: no.

## 2. Every caller passes `_frames <= framesPerPeriod()`

`fillLfoLevel()` has one caller, `fillLevel()` (`:370`), and `fillLevel()` has four product callers.
ffx searches this session: `fillLevel` (`multi_grep`) matched only `src/core/InstrumentSoundShaping.cpp:100`,
`:148`, `:153`, `:230` and the tests; `EnvelopeAndLfoParameters` is composed only by
`InstrumentSoundShaping` (`m_envLfoParameters[...]` appears just in the commented-out block at
`InstrumentSoundShaping.cpp:241`).

1. **The single-frame query** — `src/core/InstrumentSoundShaping.cpp:100`
   `getVolumeParameters().fillLevel(&level, frame, envReleaseBegin, 1);` → `_frames = 1`.
2. **The per-block fills** — `InstrumentSoundShaping.cpp:148`, `:153` (filter cutoff/resonance) and
   `:230` (volume) pass the `frames` parameter of `InstrumentSoundShaping::processAudioBuffer()`
   (`:108-110`). Its only caller is `src/tracks/InstrumentTrack.cpp:838-840`:

   ```cpp
   const f_cnt_t frames = n->framesLeftForCurrentPeriod();
   const f_cnt_t offset = n->noteOffset();
   processAudioBuffer(workingBuffer.data(), frames + offset, n);
   ```

   so `_frames = frames + offset`, and the two accessors bound the sum:

   - `src/core/NotePlayHandle.cpp:461-468` — `framesLeftForCurrentPeriod()` is
     `min(framesLeft(), framesPerPeriod() - offset())` on the note's first period and
     `min(framesLeft(), framesPerPeriod())` afterwards.
   - `include/NotePlayHandle.h:126-134` — `noteOffset()` is `offset()` on the first period and `0`
     afterwards.

   Branch A (`m_totalFramesPlayed == 0`): `frames <= period - offset` and `noteOffset() == offset`,
   so `frames + offset <= period`. Branch B (`m_totalFramesPlayed != 0`): `frames <= period` and
   `noteOffset() == 0`, so `frames + offset <= period`. Neither branch can exceed the period, and the
   two accessors read the same member in the same single-threaded call, so they cannot disagree.
   The sustain pedal does not widen it either: `framesLeft()` returns `4 * framesPerPeriod()` while
   the pedal is down (`src/core/NotePlayHandle.cpp:441-446`), but `framesLeftForCurrentPeriod()`
   takes the `min` with the period on both branches.
   `offset()` is inside the period at that point: `NotePlayHandle::play()` defers a note whose offset
   has not arrived yet (`src/core/NotePlayHandle.cpp:273-278`, `if (offset() >= framesPerPeriod()) {
   setOffset(offset() - framesPerPeriod()); return; }`), so `offset() < period` and the subtraction
   at `:465` cannot underflow (`f_cnt_t` is `std::uint64_t`, `include/LmmsTypes.h:43`).
3. **The buffer the count is written into is period-sized as well** — `src/core/PlayHandle.cpp:41`
   `m_playHandleBuffer(BufferManager::acquire())`, i.e. the block `BufferManager::init()` sized from
   the engine's period (`src/core/AudioEngine.cpp:546`). A count above the period would already
   overflow every instrument's own render buffer, which is not the case the finding describes.

## 3. The period cannot grow under a live LFO

- `src/core/AudioEngine.cpp:486-491` — the constructor sets
  `m_framesPerAudioBuffer = clamp(config "audioengine/framesperaudiobuffer", MINIMUM_BUFFER_SIZE, MAXIMUM_BUFFER_SIZE)`
  and `m_framesPerPeriod = std::min(m_framesPerAudioBuffer, DEFAULT_BUFFER_SIZE)`.
  `include/AudioEngine.h:76-78`: `MINIMUM_BUFFER_SIZE = 32`, `DEFAULT_BUFFER_SIZE = 256`,
  `MAXIMUM_BUFFER_SIZE = 4096`, so `framesPerPeriod()` is in [32, 256] for every configuration.
- `include/AudioEngine.h:533-540` — `framesPerPeriod()` is the `const` accessor and documents itself
  as "the internal buffer size used by audio plugins and other processing done within the audio
  engine". `include/AudioEngine.h:868` is the only declaration of `m_framesPerPeriod`; it is a plain
  `f_cnt_t`, not atomic, with no setter (a search for `setFramesPerPeriod` returns only older
  reports, no source file).
- `src/core/Engine.cpp:72` is the only construction of an `AudioEngine` in `src/`; the engine is
  created once per process, so the period the LFO cache was sized with is the period of every block
  it is later filled with.

So `_frames <= period == allocation size`, and the highest read index is `period - 1`, in bounds.

## 4. Why the suggested fix would be a no-op here (and why there is no test)

- "clamp the loop to the cached block size": the loop is already inside the block for every
  reachable `_frames`; a clamp would only change a state that no caller produces.
- "size the cache to the maximum fill": `framesPerPeriod()` **is** the maximum fill (section 2),
  and it is what the constructor allocates. Allocating `MAXIMUM_BUFFER_SIZE` (4096) instead would
  not widen any reachable case - the period is capped at 256 - and would add ~15 kB of never-touched
  memory per LFO instance (three per instrument track).
- No deterministic RED run exists: a test can only call `fillLevel()` itself, and to make it fail it
  would have to pass `_frames > framesPerPeriod()`, which is not a product path (the two product
  entry points are enumerated in section 2) and which the product's own `workingBuffer` cannot
  satisfy anyway. This lane also has no sanitizer build (and TSan does not run on this box), so a
  write past the allocation has no observable, deterministic effect to assert on. Writing such a
  test would produce one of the two things the brief rejects: a test that passes with and without a
  change, or a test of a state the product cannot enter.
- A comment-only "hardening" edit would be unrelated churn for a false positive; the same call was
  made for the sibling patrol finding `docs/qwen-fixes-2026-10/cluster-new-p23-88.md`.

The same reachability argument closed the two in-repo precedents with this shape:
`cluster-new-p12-165.md` (a work buffer sized from the construction-time period) and
`cluster-new-p10-379.md` (a frame-count product that needs a period larger than `DEFAULT_BUFFER_SIZE`).

## Commands run (copied from the logs, exit codes as seen)

`$LOGS` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-87.r1/logs`.

```
$ bash $LOGS/evidence-1-source-lines.sh > $LOGS/evidence-1-source-lines.log 2>&1; echo EXIT=$?
EXIT=0
   (13 evidence sections, every cited range printed with its line numbers; the log ends with
    "ALL RANGES PRINTED")

$ FEATURE_CHECK_LOG_DIR=$LOGS/gate-logs python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py \
    /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-87 \
    > $LOGS/gates-1-feature_check.log 2>&1; echo EXIT=$?
EXIT=0
feature-check kads-new-p23-87 (base 3f0657056, 0 changed files; logs in .../gate-logs)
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

Re-run after this report was committed (the gate now sees one changed file, this report):

```
$ FEATURE_CHECK_LOG_DIR=$LOGS/gate-logs-2 python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py \
    /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-87 \
    > $LOGS/gates-2-feature_check.log 2>&1; echo EXIT=$?
EXIT=0
feature-check kads-new-p23-87 (base 3f0657056, 1 changed files; logs in .../gate-logs-2)
  PASS  fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
        no-tautology / doc-figures / complexity / file-length
RESULT: PASS
```

The pre-submit check on that commit reported no FAIL; every item it ASKs is answered under
"Self-check" below:

```
$ python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py \
    /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-87 new-p23-87 \
    > $LOGS/submit-1-check.log 2>&1; echo EXIT=$?
EXIT=0
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p23-87.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  PASS  gates (feature_check.py)
RESULT: PASS - submit
```

No build and no test run is reported: no product file changed, so there is no RED/GREEN pair to
prove, and the two existing test binaries for this area are unchanged by this report. That is a
deliberate gap, not a claimed result.

## Files touched

- `docs/qwen-fixes-2026-10/cluster-new-p23-87.md` (this report, only).

No product file, no test, no registration list. Nothing new to put in `tests/fork-sources.txt` or
`tests/upstream-modifications.txt`, and `git status` is clean after the commit.

## Self-check

Every ASK from `submit_check.py` for this unit, answered with the evidence above.

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit
   codes)."** — Not applicable, and deliberately so: the verdict is FALSE-POSITIVE, there is no
   product change, so there is no RED/GREEN pair. The trigger ("a caller passes `_frames` larger
   than `framesPerPeriod()`") cannot be produced from a product path - section 2 enumerates both
   entry points and bounds `frames + offset` by the period on both branches - and this lane has no
   sanitizer build, so a write past the allocation has no deterministic observable. Section 4 says
   why a test written anyway would be the "passes without the fix" test the brief rejects.
2. **"The test is deterministic: no wall-clock timing, sleeps or races."** — No test was added, so
   this change contains no timing, sleep or race. The evidence is static: 13 cited source ranges
   (`$LOGS/evidence-1-source-lines.log`) and the gate run.
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was
   checked and stays consistent."** — Nothing was changed. The caller sweep in section 2 covers
   every product call of `fillLevel()`: the single-frame volume query (`InstrumentSoundShaping.cpp:100`,
   `_frames = 1`) and the three per-block fills (`:148`, `:153`, `:230`) that all take
   `InstrumentTrack.cpp:840`'s `frames + offset`. The sibling buffers sized this way were checked
   too: the play-handle block (`PlayHandle.cpp:41` via `BufferManager`), the envelope tables
   (`pahdEnv`/`rEnv`, bounds-checked at `EnvelopeAndLfoParameters.cpp:378-393`) and the LFO cache
   itself, all capped by the same period.
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check
   you added does not hit other callers that legitimately exceed it."** — Nothing was changed: no
   serializer, model, limit, validator or command. `saveSettings()`/`loadSettings()` are untouched,
   so old projects load and save exactly as before, and no caller's block size is clamped or
   rejected anywhere.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
   contract that shows it."** — FALSE-POSITIVE. Code: the allocation at
   `src/core/EnvelopeAndLfoParameters.cpp:174-175` equals the fill at `:283-288`; the reads are
   bounded by `offset < _frames` at `:334-342`; `_frames` is bounded by the period at
   `src/tracks/InstrumentTrack.cpp:838-840` (`framesLeftForCurrentPeriod()`:
   `src/core/NotePlayHandle.cpp:461-468`; `noteOffset()`: `include/NotePlayHandle.h:126-134`), and
   the period is fixed at `src/core/AudioEngine.cpp:487-491` and capped at 256
   (`include/AudioEngine.h:76-78`). Contract: `include/AudioEngine.h:533-540` defines
   `framesPerPeriod()` as the block every audio-path fill works on, and both product entry points
   use exactly that block.

## Other findings

Not fixed here (outside this finding); listed for the reviewer.

- `~EnvelopeAndLfoParameters()` takes the published snapshot away and deletes it without waiting for
  readers that already claimed it (`src/core/EnvelopeAndLfoParameters.cpp:201-208`). That teardown
  lifetime question was already recorded as out of scope in
  `docs/qwen-fixes-2026-10/cluster-new-p21-145.md`; it is not this finding and I did not touch it.
- `src/core/InstrumentSoundShaping.cpp:241-253` is a commented-out `else if` block that names a
  member (`m_envLfoParameters[...]`) that does not exist in this tree. Dead text, harmless, left
  alone.
