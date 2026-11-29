FALSE-POSITIVE

# Cluster new-p17-191: "Snapshot capture has no visible guard against project loading"

Finding (Luna patrol, `src/core/UndoHistory.cpp:203`, historical): `UndoHistory::capture()` always captures the current song, so a load-time journal checkpoint could keep a partially loaded project as undo history. The finding itself says "unless `Song::captureUndoSnapshot()` provides an unseen loading guard".

## Evidence

- It does. `src/core/SongUndoSnapshot.cpp:68`: `if( (isPartialLoad() && skippedSections == nullptr) || m_loadingProject ) { return {}; }`. It runs before any document is built, and it returns an empty `shared_ptr`, the "no snapshot" value.
- `UndoHistory::capture()` (`src/core/UndoHistory.cpp:284-288`) just forwards to `song->captureUndoSnapshot()`. Its comment at `:280` ("capture() answers null while a project is loading") is accurate, because the check lives in `Song`.
- `m_loadingProject` covers the whole load:
  - `Song::loadProject` sets it at `src/core/Song.cpp:2059`. The failure path clears it at `:2133` (project not replaced). The success path clears it at `:2405`, after the sections have been read.
  - `Song::createNewProject` sets it at `:1948` and clears it at `:1980`.
- Every other `captureUndoSnapshot` caller goes through the same function, so the guard also protects them: `SessionCheckpoint.cpp:171,226,278`, `ControlCommandsCollectMedia.cpp:208,259`, `ControlCommandsDocuments.cpp:214`.
- `UndoHistory::capturing()` (`:276-282`) deliberately reports the setting rather than whether a capture is possible now. The journal prunes by that value, so a load does not drop the steps it has loaded.
- The partial-load half of the guard is also intentional: a session with skipped sections only snapshots when the caller passes `skippedSections`, so it records what was skipped.

A second check inside `UndoHistory::capture()` would duplicate this one and give two places to keep in step. No product change was made.

## Commands

No build or test was run. This verdict rests on reading the code above (unverified by execution). No test drives a capture during a load: `m_loadingProject` is private, and a test would have to hold a real load open.

## Self-check

- Verdict: FALSE-POSITIVE, with code evidence at `src/core/SongUndoSnapshot.cpp:68` and `src/core/Song.cpp:2059/2133/2405`.
- No product code changed, so there is no regression test, red/green run or gate run. A no-change commit is not a fix.
- Delegation: none. The job was reading about five code ranges, which was smaller than writing requests for them. No build or test was needed.

### Answers to the check's ASK items

- Regression test red/green: not applicable. There is no product change, so there is no red/green run (no exit codes exist).
- Determinism: no test was added.
- Cause and completeness: the cause is already handled. The callers of `captureUndoSnapshot` are listed above and all share the guard.
- Collateral damage: none, because nothing changed.
- FALSE-POSITIVE contract: `src/core/SongUndoSnapshot.cpp:68`, plus the flag lifetime at `src/core/Song.cpp:2059`, `:2133` and `:2405`.
