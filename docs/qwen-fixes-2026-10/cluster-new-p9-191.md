ALREADY-FIXED

# Cluster new-p9-191 — stale MIDI-part channel on a new note

## Verdict evidence

The reported bug (a new note inherits a stale per-key MIDI-part channel after parts are cleared) is already fixed on this branch by cluster new-p21-191 (commit 07a7114ab3, ancestor of HEAD 956872bb3d).

- `src/core/InstrumentMidiParts.cpp:57-62` — inactive-parts branch in `noteOnChannel`: `m_keyChannel[key].store(-1, relaxed)` then `return fallback`. This clears only the struck key's remembered channel, so a new no-parts note inherits nothing stale.
- `src/core/InstrumentMidiParts.cpp:70-76` — `noteOffChannel` still answers from memory (`exchange(-1)`, `channel >= 0 ? channel : fallback`), so a note that started on a part still ends there after parts are removed.
- `src/core/InstrumentMidiParts.cpp:51` — constructor initialises all `m_keyChannel` entries to -1; `include/InstrumentMidiParts.h:87` shows the map is transient runtime state, never persisted (`saveSettings` at `InstrumentMidiParts.cpp:96-102` writes only zones).
- `src/tracks/InstrumentTrackNotes.cpp:332-333` — `sendNoteOn` reads `previousChannel = channelOfKey(...)` BEFORE `noteOnChannel(...)`, and releases it at `:337`; clearing inside `noteOnChannel` therefore does not lose the retrigger release.
- `src/tracks/InstrumentTrackNotes.cpp:371` — `sendNoteOff` calls `noteOffChannel` only when the running count reaches zero; `:397,401` — key-pressure path is guarded by `active()`, so a cleared entry passes through unchanged.
- `tests/src/core/InstrumentRoutingTestParts1.h:369-379` — existing deterministic regression `midiPartsForgetChannelAfterClear`: part channel 1 for keys 60/61, `zones().assign({})`, `noteOffChannel(61,9)==1` (sounding note preserved, `:375`), `noteOnChannel(60,100,0)==0`, `channelOfKey(60,9)==9`, `noteOffChannel(60,9)==9` not 1 (`:376-378`).
- `docs/qwen-fixes-2026-10/cluster-new-p21-191.md:17` records the landed `store(-1)` fix; `:19` records why storing the fallback was rejected (note-off must use its own per-event fallback). No change needed; semantics deliberately not altered here.
- `git log` this session: `07a7114ab3 fix(midi-parts): forget a key's channel on a note-on without parts (cluster new-p21-191)` is an ancestor of HEAD `956872bb3d`.

No product code changed. The landed fix stores -1 rather than the fallback; that is the intended contract pinned at `InstrumentRoutingTestParts1.h:377-378` and must not be switched.

## Commands run and EXIT codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-191.r1/logs`

| Step | Command | EXIT | Evidence |
|---|---|---:|---|
| Build test | `cmake --build build --target InstrumentRoutingTest -j4 > logs/build-1.log 2>&1` | 0 | build-1.log |
| Test (fixed code) | `ctest -R '^InstrumentRoutingTest$' --output-on-failure > logs/test-1.log 2>&1` (from `build/tests`) | 0 | `100% tests passed out of 1` |
| Mutation RED build (temporarily removed the `store(-1)` lines 59-60) | `cmake --build build --target InstrumentRoutingTest -j4 > logs/build-2-redmutation.log 2>&1` | 0 | build-2-redmutation.log |
| Mutation RED test | `ctest -R '^InstrumentRoutingTest$' --output-on-failure > logs/test-2-redmutation.log 2>&1` | 8 | `FAIL! midiPartsForgetChannelAfterClear Actual channelOfKey(60,9)=1 Expected 9 Loc InstrumentRoutingTestParts1.h(377)` — proves the existing regression catches the bug |
| Restore | `git checkout -- src/core/InstrumentMidiParts.cpp` | 0 | `git status --short` clean |
| GREEN build | `cmake --build build --target InstrumentRoutingTest -j4 > logs/build-3-green.log 2>&1` | 0 | build-3-green.log |
| GREEN test | `ctest -R '^InstrumentRoutingTest$' --output-on-failure > logs/test-3-green.log 2>&1` | 0 | `100% tests passed out of 1` |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1` | 0 | 8 PASS, `RESULT: PASS` |

Note: an initial `ctest --test-dir build/tests` attempt exited 97 from the bunny-guard (must run from `build/tests`); rerun from `build/tests` gave EXIT 0 above. The mutation was a temporary local revert only, fully restored with `git checkout`; no product diff is committed.

## Self-check

Filled after running `submit_check.py` (see below); answers use evidence above.

- RED/GREEN proof: mutation removing `store(-1)` → test EXIT 8 at `InstrumentRoutingTestParts1.h:377` (Actual 1, Expected 9); restored code → EXIT 0. Pre-existing regression, not newly written, because the fix already landed under new-p21-191.
- Deterministic: fixed integer keys/velocities/channels, no sleeps/threads/clock in `midiPartsForgetChannelAfterClear`.
- At the cause / complete: sole writer is `noteOnChannel` (`InstrumentTrackNotes.cpp:333`); readers are `channelOfKey` (`:332`, before write, release at `:337`), `noteOffChannel` (`:371`), key-pressure (`:401`, guarded by `active()` at `:397`). All keep working; held-note contract preserved at `InstrumentMidiParts.cpp:73-75` and test `:375`.
- No collateral: no product change, no format/header/command change; `m_keyChannel` not persisted. Realtime: single relaxed atomic store, no allocation/lock (`include/InstrumentMidiParts.h:56`).
- ALREADY-FIXED proof: code-reference `src/core/InstrumentMidiParts.cpp:57-62` plus test `tests/src/core/InstrumentRoutingTestParts1.h:369-379` and ancestor commit 07a7114ab3.

## Other findings

None. (Residual noted in new-p21-191 about `silenceAllNotes`/`channelOfKey` is out of scope and unchanged.)
