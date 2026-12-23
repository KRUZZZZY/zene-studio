FIXED

# Cluster new-p9-367-port - a preset preview retained a non-owning note pointer (ported onto the current train)

**Verdict: FIXED (REAL).** `PresetPreviewPlayHandle` keeps a raw `NotePlayHandle*` that the audio
engine owns. `AudioEngine::disposePlayHandle` destroys that note through
`NotePlayHandleManager::release` (the note's destructor runs there and the storage returns to the
pool), and nothing told the preview container, so `isFinished()` (every render period), the
handle's destructor's `noteOff()` and `previewNoteOfInstrumentTrack()` could read - and in two
cases `noteOff()` - a slot already rebuilt for another note. The fix manually ported onto the
current train adds `PresetPreviewPlayHandle::forgetPreviewNote()` called immediately before
`NotePlayHandleManager::release` inside the existing `disposePlayHandle`, and records the installed
note's generation beside its pointer so a reused address is not mistaken for the original note.
The refused-handle functions (`refuseStagedPlayHandle`, etc.) are untouched.

`$LOGS` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-367-port.r3/logs`

## Evidence - the defect at the cause

- `include/PresetPreviewPlayHandle.h:83-84` (before this change, line 69): `NotePlayHandle*
  m_previewNote;` - a non-owning pointer dereferenced by
  `src/core/PresetPreviewPlayHandle.cpp:245-259` (`isFinished()`) and
  `src/core/PresetPreviewPlayHandle.cpp:217-231` (destructor `noteOff()`).
- The note is the engine's: the constructor acquires it (`src/core/PresetPreviewPlayHandle.cpp:197-201`)
  and adds it to the engine (`:207`). The engine destroys pooled notes in
  `src/core/AudioEngine.cpp:460-481`; the single product call to `NotePlayHandleManager::release`
  is at `:478` (before this change, `:472`). Nothing cleared the preview container's pointer when
  the engine disposed of the note, and the LIFO pool rebuilds the next note in the same storage,
  so the stale address equals a live note's address.
- `src/core/AudioEngine.cpp:59-60` now includes `PresetPreviewPlayHandle.h` alongside the existing
  `RealtimeMemory.h` include.

## The fix (ported manually, not applied verbatim)

- `include/PresetPreviewPlayHandle.h:65-72`: declares `static void
  PresetPreviewPlayHandle::forgetPreviewNote( NotePlayHandle* note ) noexcept` - the engine
  notification that runs immediately before a note is released. `:80-84` adds
  `std::uint64_t m_previewNoteGeneration` beside `m_previewNote`; `:31` adds `<cstdint>` only.
- `src/core/AudioEngine.cpp:477`: inside the existing `disposePlayHandle`, immediately before
  `NotePlayHandleManager::release` at `:478`, calls
  `PresetPreviewPlayHandle::forgetPreviewNote(static_cast<NotePlayHandle*>(handle))`. The other
  branches of `disposePlayHandle` and the refused-handle functions below are unchanged.
- `src/core/PresetPreviewPlayHandle.cpp:87-90`: `PreviewTrackContainer::forgetPreviewNote()` drops
  the pointer with one compare-and-swap. `:97-101`: `holdsPreviewNote(note, generation)` is one
  acquire load plus an address and generation compare. `:201` records the acquired note's
  generation; `:224-230` the destructor takes back only the note instance it installed before
  calling `noteOff()`; `:245-259` `isFinished()` returns `true` unless the container still names
  this handle's note instance, so it never dereferences a released note; `:312-318` defines the
  static notification.
- `src/core/PresetPreviewPlayHandle.cpp:299-301`: `previewNoteOfInstrumentTrack()` now relies on
  the invariant that the container never names released storage; its read needs no other change.

## Regression test

`tests/src/core/PresetPreviewNoteLifetimeTest.cpp` (new), registered in `tests/CMakeLists.txt`
(`LMMS_TESTS`, line 1298 area), `tests/all-sources.txt`, `tests/fork-sources.txt`, and the changed
inherited files are recorded in `tests/upstream-modifications.txt`. It builds its preset document
from an in-memory `QByteArray` with no instrument element, so it loads no module and needs no
plugin directory.

| case | what it drives | expected |
| --- | --- | --- |
| `livePreviewNamesItsNote` | normal path: preview installed, one period rendered | container names the note, `isFinished()` false, note unreleased |
| `engineReleaseDropsThePreviewReference` | failure path: `removePlayHandlesOfTypes(track, NotePlayHandle)` while handle lives | container names nothing, `isFinished()` true |
| `previewLifetimeStateSequence` | state sequence: playing -> engine released note -> pool rebuilt note in that storage | recorded states match the three expected strings |
| `destroyingAStalePreviewSparesThePool` | exhaustion/recycling: released slot re-acquired (LIFO), stale handle destroyed | the pooled note stays unreleased |
| `replacingAPreviewSparesTheNewNote` | reconfiguration: second preview replaces first, obsolete handle destroyed | new note is not released, container still holds it |

### Test matrix (step 3)

| axis | case | result |
| --- | --- | --- |
| normal path | `livePreviewNamesItsNote` | PASS with and without fix |
| failure path (engine releases note) | `engineReleaseDropsThePreviewReference` | FAIL without fix (exit 8) / PASS with fix (exit 0) |
| exhaustion/recycling (pooled slot reuse) | `destroyingAStalePreviewSparesThePool` | FAIL without fix / PASS with fix |
| reconfiguration (second preview) | `replacingAPreviewSparesTheNewNote` | FAIL without fix / PASS with fix |
| state sequence | `previewLifetimeStateSequence` | FAIL without fix / PASS with fix |
| audio-thread constraints | design: `forgetPreviewNote()` is one atomic CAS, `holdsPreviewNote()` one acquire load + compare; no allocation, lock, wait, or log added to render paths | reasoned below |
| supported platforms | no platform-specific code, no Qt-6-only API, only `<cstdint>` added in header | builds on all targets including header |

Exhaustion note: `NotePlayHandleManager::acquire` cannot fail (it extends the pool), so the
recycling case above is the reachable path.

## State sequence - the three states driven and recorded

`PresetPreviewNoteLifetimeTest::previewLifetimeStateSequence`
(`tests/src/core/PresetPreviewNoteLifetimeTest.cpp:158-190`) records through the public surface
`previewNoteOfInstrumentTrack()` and `isFinished()`:

| # | recorded state | what the test did |
| --- | --- | --- |
| 1 | `container=names-the-note, finished=false` | constructed preview and rendered one period |
| 2 | `container=empty, finished=true` | `removePlayHandlesOfTypes(track, NotePlayHandle)` released the note |
| 3 | `container=empty, finished=true` | `NotePlayHandleManager::acquire()` rebuilt a note in that same storage (`recycled == note`) |

With the product change reverted (`test-05-red-proof.log`):

```
FAIL!  : PresetPreviewNoteLifetimeTest::previewLifetimeStateSequence() Compared lists differ at index 1.
   Actual   (states): "container=names-the-note, finished=false"
   Expected (expected): "container=empty, finished=true"
```

With the fix restored (`test-06-green-proof.log`): 1/1 passed, exit 0.

## Commands and exit codes (this session)

Logs are in `$LOGS`.

| # | command | exit | log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target PresetPreviewNoteLifetimeTest -j4` (before CMake regen; no rule yet) | 2 | `build-01-red.log` |
| 2 | `cmake --build build --target zene -j4` (regenerates build tree; new test target now exists) | 0 | `build-02-regen.log` |
| 3 | `cmake --build build --target PresetPreviewNoteLifetimeTest -j4` | 0 | `build-03-test.log` |
| 4 | `cd build/tests && ctest -R PresetPreviewNoteLifetimeTest --output-on-failure` (RED before fix) | 8 | `test-01-red.log` |
| 5 | `cmake --build build --target zene PresetPreviewNoteLifetimeTest -j4` (after fix) | 0 | `build-04-green.log` |
| 6 | `cd build/tests && ctest -R PresetPreviewNoteLifetimeTest --output-on-failure` (GREEN) | 0 | `test-02-green.log` |
| 7 | `cd build/tests && ctest -R "PresetPreview\|FileBrowserPreview\|NotePlayback\|NoteStartAllocation\|SamplerEnvelope\|SamplerVoiceReuse\|SamplePlayHandleRetire\|AudioBusPlayHandleQueue\|SessionTuning" --output-on-failure` (first run: related targets not built -> Not Run) | 8 | `test-03-family.log` |
| 8 | `cmake --build build --target PresetPreviewNoteLifetimeTest FileBrowserPreviewTeardownTest NotePlaybackTest NoteStartAllocationTest SamplerEnvelopeTest SamplerVoiceReuseTest SamplePlayHandleRetireTest AudioBusPlayHandleQueueTest SessionTuningTest SessionTuningPublicationTest SessionTuningMenuTest -j4` | 0 | `build-05-family.log` |
| 9 | `cd build/tests && ctest -R "PresetPreview\|FileBrowserPreview\|NotePlayback\|NoteStartAllocation\|SamplerEnvelope\|SamplerVoiceReuse\|SamplePlayHandleRetire\|AudioBusPlayHandleQueue\|SessionTuning" --output-on-failure` (11/11 passed) | 0 | `test-04-family.log` |

Step 4b proof - product files only (`include/PresetPreviewPlayHandle.h`,
`src/core/PresetPreviewPlayHandle.cpp`, `src/core/AudioEngine.cpp`):

| # | command | exit | log |
| --- | --- | --- | --- |
| 10 | `git diff -- include/PresetPreviewPlayHandle.h src/core/PresetPreviewPlayHandle.cpp src/core/AudioEngine.cpp > $LOGS/fix.patch` | 0 | `fix.patch` |
| 11 | `git apply -R $LOGS/fix.patch` | 0 | - |
| 12 | `cmake --build build --target zene PresetPreviewNoteLifetimeTest -j4` | 0 | `build-06-red-proof.log` |
| 13 | `cd build/tests && ctest -R PresetPreviewNoteLifetimeTest --output-on-failure` (RED: 4 cases fail) | 8 | `test-05-red-proof.log` |
| 14 | `git apply $LOGS/fix.patch` | 0 | - |
| 15 | `cmake --build build --target zene PresetPreviewNoteLifetimeTest -j4` | 0 | `build-07-green-proof.log` |
| 16 | `cd build/tests && ctest -R PresetPreviewNoteLifetimeTest --output-on-failure` (GREEN) | 0 | `test-06-green-proof.log` |

The RED run (step 13, `test-05-red-proof.log`) failed four cases:

```
FAIL!  : PresetPreviewNoteLifetimeTest::engineReleaseDropsThePreviewReference() 'PresetPreviewPlayHandle::previewNoteOfInstrumentTrack(track) == nullptr' returned FALSE. (the preview container still names a note the engine has released)
FAIL!  : PresetPreviewNoteLifetimeTest::previewLifetimeStateSequence() Compared lists differ at index 1.
FAIL!  : PresetPreviewNoteLifetimeTest::destroyingAStalePreviewSparesThePool() '!recycled->isReleased()' returned FALSE. (destroying the preview released a pooled note that was not its own)
FAIL!  : PresetPreviewNoteLifetimeTest::replacingAPreviewSparesTheNewNote() '!secondNote->isReleased()' returned FALSE. (the obsolete preview released the note the new preview plays)
```

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` first run
before the new untracked files were staged (`gates-01.log`): exit **1**, both `fork-sources` and
`all-sources-reproduce` reported the new test as missing from the git-ls-files-derived manifest
because `git ls-files` does not see untracked files. After staging the new test and report
(`git add tests/src/core/PresetPreviewNoteLifetimeTest.cpp docs/qwen-fixes-2026-10/cluster-new-p9-367-port.md`),
the same command (`gates-02.log`), unpiped exit code **0**:

```
feature-check kads-new-p9-367-port (base 6eb5ab5b3, 9 changed files; logs in /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-367-port/build/feature-check)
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

## Collateral, compatibility, undo, realtime

- No data format, model, or control command changed. Preset preview state is runtime-only
  (journalling-disabled container, never saved), so old projects and saved data load exactly as
  before and no project round-trip changes.
- No limit or check rejects legitimate callers: the only new predicate asks whether the container
  still names this handle's exact note instance; it is false exactly when the note is gone and the
  preview has nothing left to stop.
- Undo untouched: no journal edit, no command added, so `ControlCommandsSnapshot` does not move.
- Realtime: `disposePlayHandle` already ran on the render path and already called
  `NotePlayHandleManager::release`; the added hook is one atomic compare-and-swap on the existing
  `std::atomic<NotePlayHandle*>` (`forgetPreviewNote`), plus one acquire load and inline generation
  compare in `holdsPreviewNote`/`isFinished`/destructor. No allocation, free, lock acquisition
  (the existing engine change guard is unchanged), wait, I/O, or log is added. `s_previewTC` is
  already read on the render path by `previewNoteOfInstrumentTrack()`; `Engine::destroy()` stops
  processing before `PresetPreviewPlayHandle::cleanup()` frees the container. Local TSan does not
  run on this box, so the concurrency argument is by design: the reference is dropped on the same
  thread and in the same call that destroys the note (before `release`); the container pointer is
  atomic (release store, acquire load, seq_cst CAS), and control-thread disposal is serialised
  against render periods by the engine's `requestChangeInModel()` model lock.
- Same-pattern siblings checked: `disposePlayHandle` is the only product caller of
  `NotePlayHandleManager::release` (all engine removal paths route through it, including
  `clearInternal`, `removePlayHandlesOfTypes`, refused adds and render-stage sweeping). Readers of
  the container's note are `isFinished()`, the destructor, `previewNoteOfInstrumentTrack()` (used
  by the arpeggio in `InstrumentFunctions.cpp`) and `isPreviewing()` (reads the container mutex,
  not the note); all are consistent. `FileBrowser::stopPreview()`/`previewFile` keep stop-before-
  create order.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
   Reverse applied at step 11 (exit 0), rebuilt at step 12 (exit 0), ran step 13: ctest exit **8**
   with four failing cases quoted above; restored at step 14 (exit 0), rebuilt step 15 (exit 0),
   ran step 16: ctest exit **0**. The independent pre-fix RED run at step 4 was also exit **8**
   (`test-01-red.log`) before any product edit. Restored test: `test-06-green-proof.log` exit 0.
2. **The test is deterministic: no wall-clock timing, sleeps or races.** All cases run
   synchronously on the test thread with `Engine::init(true)`, the dummy audio device stopped, and
   explicit `renderNextPeriod()` calls. Removal uses `removePlayHandlesOfTypes()`, which disposes
   synchronously; the pool's documented LIFO reuse is asserted (`recycled == released`). No
   sleeps, timers, threads or waits; the identity value is the deterministic generation counter.
3. **The fix is at the cause and complete: every caller and sibling checked and consistent.**
   `disposePlayHandle` (`src/core/AudioEngine.cpp:460-481`) is the only product call site of
   `NotePlayHandleManager::release`; the hook runs immediately before it. All readers of the
   container note (`isFinished()`, destructor, `previewNoteOfInstrumentTrack()`,
   `isPreviewing()`) were inspected and made consistent as listed above. The refused-handle
   functions are untouched. The generation check also covers the pooled-address reuse case.
4. **No collateral damage; old projects/data load as before; added checks do not reject legitimate
   callers.** Only preset-preview lifetime checks changed; the normal live preview path is
   unchanged (live unmuted -> not finished, muted -> finished, destructor still sends one
   `noteOff()` for its own current note). No serialized state, format, undo, or command changed,
   and no limit was added.
5. **Verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE.** The defect was reproduced before the
   fix by `test-01-red.log` (exit 8, four failing cases) and the fix is in the product files cited
   above; see proof manifest for the commit that contains the tested product code.

## Other findings

- None unrelated from this change. Local ThreadSanitizer is unavailable on this box (noted above);
  the concurrency argument is by design. During step 7 the family run reported "Not Run" only
  because those related test executables had not been built in this fresh worktree; building them
  at step 8 and rerunning at step 9 passed 11/11.
