FALSE-POSITIVE

# Cluster new-p9-441: MIDI-clip playback keeps a raw pointer when its clip is deleted or undone

**Finding:** `Song::m_midiClipToPlay` (`include/Song.h:951`) is a raw `const MidiClip*`. The finding says nothing invalidates it when the clip is deleted, for example by undo, so a later audio period would read a freed clip.

**Verdict: FALSE-POSITIVE.** Song does dereference a raw pointer, but an invalidation path exists. Destroying the playing clip stops MIDI-clip playback synchronously, under the audio engine's change-in-model lock, before the clip's memory is released. After that, nothing dereferences the pointer.

## Evidence (file:line, read this session)

1. **The audio thread dereferences the pointer only in `PlayMode::MidiClip`.**
   - `src/core/Song.cpp:552-558`: track and clip number.
   - `src/core/Song.cpp:608-610`: loop bounds.
   - `src/core/Song.cpp:1272-1274`: `stop()` BackToZero.

   All three sit behind `m_playMode == PlayMode::MidiClip`.
2. **Only `Song::playMidiClip` enters that mode, and only with a non-null clip** (`src/core/Song.cpp:1160-1175`). Its only product callers are in the GUI:
   - `src/gui/editors/PianoRoll.cpp:4388` and `:4417` play `m_midiClip`.
   - `src/gui/editors/AutomationEditor.cpp:1689` and `:1697` play `pianoRoll()->currentMidiClip()`.

   No control command and no core path calls it (fff `multi_grep playMidiClip`, excluding `tests/`). So the clip being played is always the piano roll's current clip.
3. **Showing a clip in the piano roll subscribes it to the clip's destruction.**
   - `src/gui/editors/PianoRoll.cpp:921` connects `destroyedMidiClip` to `hideMidiClip`.
   - Switching to another clip already stops MIDI-clip playback (`PianoRoll.cpp:860-864`).
4. **Destroying the clip stops playback.** The chain is:
   1. `MidiClip::~MidiClip` emits `destroyedMidiClip(this)` first (`src/tracks/MidiClip.cpp:76-78`), while the object is still intact.
   2. `PianoRoll::hideMidiClip` (`PianoRoll.cpp:941-946`) calls `setCurrentMidiClip(nullptr)`.
   3. Because the mode is MidiClip, that calls `Song::playMidiClip(nullptr)` (`PianoRoll.cpp:861-864`).
   4. `playMidiClip(nullptr)` calls `stop()`, because playing or paused means not stopped (`include/Song.h:284-287`), and then sets `m_midiClipToPlay = nullptr` (`Song.cpp:1162-1167`).
   5. `stop()` takes `requestChangeInModel()` (`Song.cpp:1256`) and sets `m_playMode = PlayMode::None` (`Song.cpp:1324`) before `doneChangeInModel()` (`Song.cpp:1326`).

   The audio period therefore finishes before the mode changes. Every later period skips the clip branch: the `default: return` at `Song.cpp:560-561`.
5. **The signal connection is direct, so step 4 runs inside the destructor.** Clips are destroyed on the GUI thread:
   - Every control-command handler is marshalled to the application thread by `ControlRegistry::runOnUiThread` (`src/core/ControlRegistry.cpp:219-228`, called at `:274`).
   - Undo, delete and project load all run from GUI or command handlers.

   `PianoRoll` lives on the GUI thread too, so the `AUTO` connection resolves to a direct call.
6. **The paused case is covered.** `togglePause()` keeps `m_playMode` (`Song.cpp:1212-1235`). `isStopped()` is false while paused, so step 4 still calls `stop()`.
7. **No other path leaves the mode set while stopped.** `m_playing = false` is assigned only in:
   - `stop()` (`Song.cpp:1267`), which also clears the mode;
   - `togglePause()` (`:1227`), which sets `m_paused`;
   - `~Song` (`:326`).

   A pointer left dangling after a normal stop is never read, because every read needs MidiClip mode, and only a fresh `playMidiClip(nonNull)` sets that mode.

Undo goes through the same path. Undoing a clip creation, or restoring a track's state, deletes the `MidiClip`, which runs `~MidiClip` and steps 4-5.

## Commands run

No product code changed. A not-real verdict needs no regression test. The gate results are below.

| Step | Exact command | Exit |
|---|---|---:|
| All gates (procedure step 5) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-441 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-441.r1/logs/gate-1.log 2>&1; echo EXIT=$?` | 1 (**BLOCKED**, see below) |
| Complexity gate (repo script) | `bash tests/complexity-gate.sh --check > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-441.r1/logs/gate-2.log 2>&1; echo EXIT=$?` | 2 (`lizard is not installed`) |
| File-length gate (repo script) | `bash tests/file-length-gate.sh --check > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-441.r1/logs/gate-3.log 2>&1; echo EXIT=$?` | 0 (`PASS (check mode: no regressions; baseline not written)`) |
| Registration gate (repo script) | `bash tests/fork-sources-gate.sh > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-441.r1/logs/gate-4.log 2>&1; echo EXIT=$?` | 0 (`PASS: every tracked source in scope is registered`) |
| Completion check (before commit) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-441 new-p9-441 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-441.r1/logs/submit-1.log 2>&1; echo EXIT=$?` | 1 (no commit yet, report untracked, gates) |

**The `feature_check.py` step is BLOCKED.** The lane guard refused the tool's own baseline checkout, so the tool crashed before it printed its table. From `gate-1.log`:

```
bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2' is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12). ...
  File "/home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py", line 60, in base_listings
subprocess.CalledProcessError: Command '['git', '-C', '.../gate-baselines/tree', 'checkout', '-q', '--detach', '23cd3568d9...']' returned non-zero exit status 97.
```

The run rules say a refused command is reported, not worked around, so I did not try to get past it. The only change in this commit is this Markdown report. It touches no source file, so the complexity, file-length and registration gates have nothing new to evaluate. The repo's own file-length and registration gates both PASS. The complexity gate could not run here because `lizard` is not installed. That is a tooling gap, not a finding.

## Self-check

- **The regression test fails with the product change reverted and passes with it:** not applicable. The verdict is FALSE-POSITIVE, there is no product change, and so there is no fix to revert. The diff is this report only.
- **The test is deterministic:** not applicable, because no test was added. The not-real verdict rests on code citations, as the definition of done (item 1) allows.
- **The fix is at the cause and complete, with every caller and sibling checked:** no fix was made. I checked every product caller of `Song::playMidiClip`: `PianoRoll.cpp:863`, `:4388`, `:4417` and `AutomationEditor.cpp:1689`, `:1697`. I also checked every reader of `m_midiClipToPlay`: `Song.cpp:553-556`, `:610`, `:1274`. Evidence items 1-7 above cover them.
- **No collateral damage:** there is no product change. Project loading, saved data and limits are untouched.
- **The code or contract behind the FALSE-POSITIVE verdict:** see the evidence above. The essential chain is `MidiClip.cpp:78` (destructor emits) → `PianoRoll.cpp:921`/`:941-946` (`hideMidiClip`) → `PianoRoll.cpp:861-864` (`playMidiClip(nullptr)`) → `Song.cpp:1162-1167` (`stop()`, then the pointer is nulled) → `Song.cpp:1256`/`:1324`/`:1326` (the mode is cleared under `requestChangeInModel`). Handlers run on the GUI thread (`ControlRegistry.cpp:219-228`), so the connection is direct.
- **The gates:** `feature_check.py` is BLOCKED by the lane guard (above). That FAIL in the completion check cannot be cleared without working around the guard, which the run rules forbid.

## Other findings

- The invalidation contract is held by the GUI (`PianoRoll::hideMidiClip`), not by `Song`. A future non-GUI caller of `Song::playMidiClip`, such as a control command for headless clip audition, would have no such guard. It would then need to stop playback on `destroyedMidiClip` itself. Nothing does this today, so there is no defect to fix here.
- `schemas/proof.json` was not present under `/home/kruzzzzy/.config/kads/zene/`. The proof manifest follows the field names given in the job brief.

Delegation: Haiku traced the control-socket dispatch threads (POSIX `ControlServer.cpp:559` → `ControlRegistry::invoke` → `runOnUiThread`; Win32 `ControlServerWin32.cpp:631` queued) and the clip-deletion sites. I re-read `ControlRegistry.cpp:219-228` myself. Haiku ran the gate and the completion check. No Sonnet or DeepSeek work was needed: there is no fix or test to write for a false positive.
