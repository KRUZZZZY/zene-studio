FALSE-POSITIVE

Cluster new-p21-162, bug 1 of 1: "FileBrowserTreeWidget::previewFileItem leaks the preview play handle when addPlayHandle fails" (`src/gui/FileBrowser.cpp`, historical line ~880).

## Claim

The finding says that `newPPH` is allocated and that "if `Engine::audioEngine()->addPlayHandle` returns false, `m_previewPlayHandle` is set to nullptr but `newPPH` is never deleted", so "the play handle leaks"; the fix it proposes is "delete `newPPH` on the failure branch".

The first half is true of the widget (it does not delete `newPPH`), but the conclusion does not hold: `AudioEngine::addPlayHandle` disposes the handle itself before it returns false, for exactly the two handle types this function builds. The proposed fix would therefore be a double free.

Line numbers today (the finding's `~880` has moved): the block is `src/gui/FileBrowser.cpp:890-898`; the failure branch is `:897`.

## Evidence

### (a) The engine's rejection path disposes the handle before returning false

`AudioEngine::addPlayHandle`, `src/core/AudioEngine.cpp:1770-1795`:

- `:1780` `if (m_newPlayHandles.push(handle))` — the only success path; `:1782-1783` add to the bus and `return true`.
- `:1786-1789` the one `return false` that does **not** dispose is `PlayHandle::Type::InputMonitorHandle`, whose owner is the `SampleTrack` (see (e)).
- `:1792` `disposePlayHandle(handle, RealtimeScope::isActive());` then `:1794` `return false;` — every other rejection goes through disposal. That includes the staging-list-full case (`m_newPlayHandles` has `PlayHandle::MaxNumber` = 1024 slots, `src/core/AudioEngine.cpp:509`, `include/PlayHandle.h:69`) and the overloaded-render case (`!criticalXRuns()` false at `:1778`).

### (b) `disposePlayHandle` frees it

`src/core/AudioEngine.cpp:453-469`:

- `:455-462` a pooled sample voice is recycled (not the preview's case: a preview handle is not in `m_sampleVoicePool`).
- `:463` `if (handle->handOverToOwner()) { return; }` — the only way the engine leaves the handle alive.
- `:464-468` `NotePlayHandle` goes back to its manager, **everything else is `delete handle`** (`:468`).

### (c) Neither handle type `previewFileItem` builds hands ownership back

`previewFileItem` creates exactly two types:

- `src/gui/FileBrowser.cpp:859` `new SamplePlayHandle(new lmms::Sample{...})` → `PlayHandle(Type::SamplePlayHandle)` (`src/core/SamplePlayHandle.cpp:315-321`). `ownAudioBusHandle` defaults to `true` (`include/SamplePlayHandle.h:63`), so the handle creates its own bus (`src/core/SamplePlayHandle.cpp:348-351`) and its destructor destroys that bus and deletes the sample (`:723-738`).
- `src/gui/FileBrowser.cpp:871` and `:879` `new PresetPreviewPlayHandle(...)` → `PlayHandle(Type::PresetPreviewHandle)` (`src/core/PresetPreviewPlayHandle.cpp:118-122`).

Neither is `InputMonitorHandle`, so the non-disposing branch at `src/core/AudioEngine.cpp:1786-1789` cannot be taken. And neither overrides `handOverToOwner()`:

- base: `include/PlayHandle.h:95-100` returns `false` — "True when the handle's owner frees it: the engine then drops its reference without deleting it."
- the override that exists is `SamplePlayHandle::handOverToOwner()`, `src/core/SamplePlayHandle.cpp:743-751`, and it returns `false` off the render path (`:746`), which is the browser's thread. On a render thread it would `retireSelf()`; `SamplePlayHandle::reclaimRetired()` then frees the handle on the control thread (`src/core/AudioEngine.cpp:635` and `:1638`). Either way no leak, and a GUI preview never runs on the render thread.
- the only other override in the product is `TestTonePlayHandle` (`src/core/ControlCommandsAudioTestTone.cpp:102-106`), for `audio.test_tone`, not a browser preview. `git log -S handOverToOwner -- src include` (`evidence-2.log`, C14) shows those two commits are the only ones that ever introduced an override.

So the engine's `delete handle` at `src/core/AudioEngine.cpp:468` runs for the preview handle, and it frees the sample, the bus and the handle together.

### (d) The intended contract is written down at sibling call sites

- `src/core/ControlCommandsAudioTestTone.cpp:249-250`: "If the engine refuses the handle it disposes it, which retires it; reclaim() frees it later." The handler keeps its `unique_ptr` (`:119-127`, `:248`) and does not delete on `false`.
- `src/core/ControlCommandsBrowserMedia.cpp:265` hands a new `PreviewPlayHandle` over, ignores the result and never deletes it — the same ownership rule.

### (e) Siblings that do inspect the result are consistent

- `src/tracks/InstrumentTrack.cpp:620-623`: on `false` it only clears its own `m_notes[event.key()]` entry; the `NotePlayHandle` was released by `src/core/AudioEngine.cpp:464-467`. No delete.
- `src/tracks/SampleTrack.cpp:97-104` **does** delete on `false` — but only its `InputMonitorHandle`, the one type `addPlayHandle` deliberately does not dispose (`src/core/AudioEngine.cpp:1786-1789`). Ownership there stays with the track. Consistent, not a double free.
- `src/gui/FileBrowser.cpp` has exactly one `addPlayHandle` call (`:893`, fff grep `addPlayHandle` in that file); there is no second preview path in the widget.
- `previewoutput::route(newPPH)` (`:892`) only sets the channel on the handle's existing bus and is null-safe (`src/core/PreviewOutput.cpp:73-76`), so it adds nothing to free.

### (f) It is not a regression either: the disposal predates the call site

- `git log -L 1770,1796:src/core/AudioEngine.cpp` (`evidence-1.log`, C9): the oldest revision shown, `Mixer::addPlayHandle` (`42e67d27a1`, 2014), already ended its rejection path with `else delete handle;`.
- `git blame -L 1786,1795 src/core/AudioEngine.cpp` (C8): the disposal line descends from `src/core/Mixer.cpp 42e67d27a1`; today's form is `e88364fcc6` (2026-10-09).
- `git log -S 'addPlayHandle(newPPH)' -- src/gui/FileBrowser.cpp` (C15): the preview call is upstream's `109a7c4735` ("Keyboard shortcuts to preview/add sounds from sidebar (#5427)"), i.e. after the engine's rejection disposal already existed.
- `git log -S handOverToOwner -- src include` (C14): `handOverToOwner` arrived only with new-p15-181 / Q050-183.1, and (c) shows it does not apply to a control-thread preview.

### What the proposed fix would do

Adding `delete newPPH` at `src/gui/FileBrowser.cpp:897` would double-free the handle in every case where the engine reaches `disposePlayHandle` (both preview types, GUI thread), and for a sample preview it would also double-free the handle's `AudioBusHandle` and its `Sample` (`src/core/SamplePlayHandle.cpp:723-738`, already run by the engine's delete).

## Not changed: no product code, and why there is no regression test

No product file was touched. The path analysis the procedure asks for (step 3's test matrix), for the widget's preview handle:

| Path | Owner after `addPlayHandle` | Freed by |
| --- | --- | --- |
| accepted | the widget (`m_previewPlayHandle`, `src/gui/FileBrowser.cpp:895`) | `stopPreview()` → `AudioEngine::removePlayHandle` → render-thread disposal |
| rejected, GUI thread (the finding's case) | the engine | `disposePlayHandle` → `delete` (`src/core/AudioEngine.cpp:468`) |
| rejected under `RealtimeScope` | the engine | `SamplePlayHandle::handOverToOwner` → `retireSelf`, freed by `reclaimRetired` on the control thread (`src/core/AudioEngine.cpp:635`, `:1638`) |
| exhaustion (`m_newPlayHandles` full) | the engine | same row as "rejected" (`src/core/AudioEngine.cpp:1780` → `:1792`) |
| reconfiguration (`criticalXRuns()` true) | the engine | same row as "rejected" (`src/core/AudioEngine.cpp:1778` → `:1792`) |
| `Engine::audioEngine()` null | nothing to own | `addPlayHandle` is not reached; see Other findings |

There is no seam that makes `addPlayHandle` fail deterministically: it needs either `criticalXRuns()` (wall-clock dependent, and the brief forbids timing-based tests) or a full 1024-slot staging list with no render thread draining it. A test built on either would be a test of the engine's pre-existing contract, and it would pass on the unmodified tree — that is the verdict, not a regression test. Steps 4/4b (RED first, then reverse the product change) therefore do not apply: there is no product change to revert, and a test that passes with no fix would be exactly the "test that proves nothing" the brief rejects. Nothing was weakened: no test, gate, ratchet or baseline was touched.

## Commands and results

All commands were run in this worktree, `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-162`, branch `bugs/qwen-new-p21-162`, HEAD `8e48d6bd35` before the report commit. Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-162.r1/logs`.

| Command | Log | EXIT |
| --- | --- | --- |
| `sed -n '836,899p' src/gui/FileBrowser.cpp`, `sed -n '453,469p;1770,1795p' src/core/AudioEngine.cpp`, `sed -n '249,251p' src/core/ControlCommandsAudioTestTone.cpp`, `sed -n '96,105p' src/tracks/SampleTrack.cpp`, `sed -n '618,624p' src/tracks/InstrumentTrack.cpp`, `git blame -L 1786,1795 src/core/AudioEngine.cpp`, `git log -L 1770,1796:src/core/AudioEngine.cpp --oneline` | `evidence-1.log` | 0 each (C1-C6, C8, C9) |
| `git grep -n handOverToOwner -- src include` and `git grep -n addPlayHandle -- src/gui/FileBrowser.cpp` | `evidence-1.log`, C7 and C10 | 2 — refused by this session's search guard (`search-guard: 'git grep' is disabled in agent sessions`); the content search was done with the fff `grep` tool instead and the equivalent history with `git log -S` |
| `sed -n '95,100p' include/PlayHandle.h`, `sed -n '743,750p' src/core/SamplePlayHandle.cpp`, `sed -n '102,106p' src/core/ControlCommandsAudioTestTone.cpp`, `git log -S handOverToOwner -- src include`, `git log -S 'addPlayHandle(newPPH)' -- src/gui/FileBrowser.cpp`, `git log -S 'else delete handle' -- src/core/AudioEngine.cpp` | `evidence-2.log`, C11-C16 | 0 each |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-1.log` | 0 — `RESULT: PASS`, all eight rows PASS (`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity` "no new item in your files", `file-length` "no new item in your files") |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p21-162` | `submit-1.log` | 0 — `RESULT: PASS - submit` |

No build and no ctest were run: no compiled file changed, so the built `zene` in `build/` is the same binary the finding was filed against. I did not run the GUI harness either, because there is no `src/gui` change to demonstrate. The verdict rests on the code and contract citations above, which are static and deterministic.

Re-run after this report was staged and then committed: `python3 .../feature_check.py <worktree>` with the report in the working tree — `gate-2.log`, EXIT 0, `RESULT: PASS`, all eight rows PASS (the same table as `gate-1.log`, now with 1 changed file). The report was committed as `8490ba7147`; `git status --porcelain` printed nothing after it. `submit_check.py` at that commit: `submit-1.log`, EXIT 0, `RESULT: PASS - submit` (commits on the branch PASS, working tree clean PASS, report PASS, "tests added or changed" PASS as `claim-only closure`, gates PASS). The proof manifest is `logs/proof.json`, naming that commit and the three code references above.

## Self-check

Answers to `submit_check.py`'s ASK list for this unit (`RESULT: PASS - submit`, EXIT 0, log `submit-1.log`):

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** — Not applicable: the verdict is FALSE-POSITIVE, so there is no product change and no RED/GREEN pair exists; none is claimed. The claim is closed by the code references in (a)-(f), which a reviewer can check with `sed -n '890,898p' src/gui/FileBrowser.cpp` and `sed -n '453,469p;1770,1795p' src/core/AudioEngine.cpp`.
2. **"The test is deterministic: no wall-clock timing, sleeps or races."** — No test was written, for the reason in "Not changed": the only ways to force `addPlayHandle` to fail are `criticalXRuns()` (wall-clock) or exhausting a 1024-slot staging list, and either test would pass on the unmodified tree. The evidence used instead is static code and history, which are deterministic.
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent."** — No fix was made, so nothing changed to keep consistent. I still checked every caller that inspects `addPlayHandle`'s result: `src/gui/FileBrowser.cpp:893` (this finding), `src/tracks/InstrumentTrack.cpp:620-623`, `src/tracks/SampleTrack.cpp:97-104`, `src/core/ControlCommandsAudioTestTone.cpp:250`, `src/core/ControlCommandsBrowserMedia.cpp:265`. All follow the same rule — a false return means the engine owns the handle, except for `InputMonitorHandle`, which the engine deliberately leaves to its owner and `SampleTrack` deletes. All consistent with the verdict.
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it."** — No product file changed, so no project, config, undo or render behaviour can change; no limit was added. `feature_check.py` ran on the unchanged sources with `RESULT: PASS`, EXIT 0 (`gate-1.log`).
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it."** — Given in (a)-(f): `src/core/AudioEngine.cpp:1792` (`disposePlayHandle` on the rejection path) → `:463`/`:468` (`handOverToOwner`, else `delete handle`); `include/PlayHandle.h:95-100` (base returns false); `src/core/SamplePlayHandle.cpp:743-751` (the override is render-path only); `src/core/ControlCommandsAudioTestTone.cpp:249-250` (the contract, stated in-tree); and the history in (f), which shows the disposal is older than the browser call site.

## Other findings

- `src/gui/FileBrowser.cpp:893` dereferences `Engine::audioEngine()` without a null check. A browser tree can outlive the engine (the new-p21-165 comment in `stopPreview()`, `src/gui/FileBrowser.cpp:909-912`), but a preview can only start from a user interaction, which is gone at teardown; this is pre-existing and outside this finding, so I did not change it.
- `src/gui/FileBrowser.cpp:897` (`m_previewPlayHandle = nullptr;`) is redundant after `stopPreview()` at `:841` already cleared it. Harmless; not changed.
- `src/core/AudioEngine.cpp:1786-1789` is the one `return false` that does not dispose, leaving the `InputMonitorHandle` to its owner. Today's only caller in that shape honours it (`src/tracks/SampleTrack.cpp:99-103`), but the "false means disposed" contract in (d) does not hold there — a future caller copying `InstrumentTrack`'s pattern would leak an input monitor. Worth a separate look; not fixed here.
