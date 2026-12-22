ALREADY-FIXED

# Cluster new-p21-177: GigPlayer deleteNotePluginData leaves a dangling pointer in the note handle

Finding: `plugins/GigPlayer/GigPlayer.cpp:~1050` — `delete pluginData;` is not followed by
`_n->m_pluginData = nullptr`, so a second deletion or a later read of the note's plugin data is
a use-after-free.

Verdict: the defect the finding describes exists in the base commit's GigPlayer source, but this
branch's GigPlayer no longer heap-allocates per-note plugin data at all, and its
`deleteNotePluginData()` clears `_n->m_pluginData` after it has asked for the release. The
prescribed fix (clear the note handle's pointer) is present on the branch, so no product change is
made here.

## Evidence

1. The old form, exactly as the finding describes, in the frozen base-commit source. The base
   commit (4ac5c3e38) blob for the file is `9f6cbf8dc54cd117effc707c707579c5cf68ea5c`
   (`tests/reference/ORIGIN.tsv:246`); the reference copy of it is
   `tests/reference/GigPlayer/GigPlayer.cpp:663-682`:

   ```cpp
   void GigInstrument::deleteNotePluginData( NotePlayHandle * _n )
   {
       auto pluginData = static_cast<GIGPluginData*>(_n->m_pluginData);
       QMutexLocker locker( &m_notesMutex );
       ...
       delete pluginData;      // m_pluginData is never reset
   }
   ```

2. The branch's product code, `plugins/GigPlayer/GigPlayer.cpp:1510-1534` (HEAD, read with
   `git show HEAD:plugins/GigPlayer/GigPlayer.cpp`):

   ```cpp
   void GigInstrument::deleteNotePluginData( NotePlayHandle * _n )
   {
       ...
           slot.releaseGeneration.store( generation, std::memory_order_release );
       ...
       _n->m_pluginData = nullptr;
   }
   ```

   There is no `delete pluginData` left in the product file: a search for `delete pluginData`
   under `plugins/GigPlayer/GigPlayer.cpp` returns 0 matches (it only finds the reference copies).

3. `_n->m_pluginData` is no longer a heap allocation on this branch. `GigInstrument::playNoteImpl()`
   uses it as a "this handle owns a note slot" sentinel: `plugins/GigPlayer/GigPlayer.cpp:487`
   (`if (!_n->m_pluginData)`) and `:499` (`_n->m_pluginData = _n;`). The note's state lives in the
   published slot, and `releaseNote()` clears the slot's handle when the audio thread gives the
   note back (`plugins/GigPlayer/GigPlayer.cpp:698`). Nothing dereferences the pointer, so even a
   stale value could not be a use-after-free.

4. The clear is on the branch, not added here: `git blame -L 1505,1545 -- plugins/GigPlayer/GigPlayer.cpp`
   attributes line 1533 (`_n->m_pluginData = nullptr;`) to commit `ffe21f4714`
   ("port(gigplayer): the audio callback neither locks nor waits for a GIG file load",
   2026-10-22), and `git merge-base --is-ancestor ffe21f4714 HEAD` exits 0, so that commit is in
   this branch's history. `tests/upstream-modifications.txt:5203` records the same change for
   clusters new-p9-149/new-p9-150/new-p15-71 ("remove audio-thread GIGPluginData heap allocation").

5. Callers and siblings checked on HEAD:
   - `src/core/NotePlayHandle.cpp:160-163` — the destructor calls `deleteNotePluginData()` only
     when `m_pluginData != nullptr`; it is the only non-test caller.
   - `src/core/NotePlayHandle.cpp:60` — a fresh or reused handle initialises `m_pluginData` to
     `nullptr`, so a stale value could not leak into the next note anyway.
   - `src/tracks/InstrumentTrack.cpp:811-816` — forwards to `m_instrument`, null-checked.
   - `src/core/Instrument.cpp:103-105` — the default implementation is empty.
   - `tests/rt-safety-scope.txt:198` — records `GigInstrument::deleteNotePluginData` as "one atomic
     store into a published slot" (no allocation, no lock, no wait).

6. `tests/reference/GigPlayer/GigPlayer.cpp` is the deliberately frozen base-commit copy that is
   compiled into the `partc_ref_gigplayer` parity module (`tests/CMakeLists.txt:4521-4524`,
   `:4684-4692`) and compared by PluginPortsMigrationTest. It is not product code and must keep the
   old form, so it is left untouched.

The finding's line references are stale (`~1050`; in the base blob line 1050 is GUI code and the
function is at 663; on HEAD it is at 1510), but the function is unambiguous.

## Test matrix

No product code is changed, so there is no new behaviour to pin. The claim is closed by code
references (procedure step 2: a not-real verdict goes to step 6), not by a regression test. The
paths a pin would have had to cover, and where they are today:

| path | status on HEAD |
| --- | --- |
| normal release (key up, handle alive) | `deleteNotePluginData` stores the slot's generation and clears `m_pluginData` (`:1515-1533`) |
| second release request for the same handle | the destructor's null guard (`src/core/NotePlayHandle.cpp:160`) means the cleanup is not called twice; a direct second call only re-stores the same release generation and no-ops on the already-cleared pointer |
| audio thread already returned the slot | scan finds no matching handle, pointer still cleared |
| exhaustion (no note slot) | `playNoteImpl` returns before setting `m_pluginData` (`:487-497`), so the cleanup is skipped for an unstarted note |
| reconfiguration (file change clears notes) | slot handle is cleared in `releaseNote` (`:698`); pointer clear is instrument-agnostic |

Audio-thread constraints: unchanged by this report; the function stores one atomic and touches no
allocation, lock or log (also recorded in `tests/rt-safety-scope.txt:198`).

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-177.r1/logs`.

```
$ git blame -L 1505,1545 --date=short -- plugins/GigPlayer/GigPlayer.cpp
... 1533) _n->m_pluginData = nullptr;   (ffe21f4714 2026-10-22)
EXIT=0

$ git merge-base --is-ancestor ffe21f4714 HEAD
EXIT=0

$ git cat-file -p 9f6cbf8dc54cd117effc707c707579c5cf68ea5c | sed -n '660,685p'
(delete pluginData; with no m_pluginData reset)
EXIT=0

$ git show HEAD:plugins/GigPlayer/GigPlayer.cpp | sed -n '1506,1535p'
(_n->m_pluginData = nullptr; at the end of deleteNotePluginData)
EXIT=0

$ python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py \
    /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-177 \
    > /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-177.r1/logs/gates-2.log 2>&1; echo EXIT=$?
EXIT=0
```

`gates-2.log` (run with this report in the tree; `gates-1.log` is the same table from the
pre-report run with 0 changed files):

```
feature-check kads-new-p21-177 (base 3436a808b, 1 changed files; logs in .../build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

No build or ctest run is claimed: no product file, header or test was changed, so there was
nothing to build or rerun.

```
$ python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py \
    /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-177 new-p21-177 \
    > /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-177.r1/logs/submit-1.log 2>&1; echo EXIT=$?
EXIT=0
```

`submit-1.log`:

```
PRE-SUBMIT CHECK for new-p21-177
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p21-177.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  PASS  gates (feature_check.py)
...
RESULT: PASS - submit
EXIT=0
```

## Self-check

- **Regression test FAILS reverted / PASSES restored:** not applicable. This is a claim-only
  closure: no product change was authored (procedure step 2 sends a not-real verdict to step 6),
  and the proof manifest closes ALREADY-FIXED with a `code-reference`, not a regression test. The
  cited lines are `plugins/GigPlayer/GigPlayer.cpp:1533` (clear present), `:487`/`:499` (sentinel,
  no heap object), and the base blob `9f6cbf8dc54cd117effc707c707579c5cf68ea5c` (`delete pluginData;`
  with no clear).
- **Determinism:** not applicable, no test added; no timing, sleep or race is involved in the
  evidence, which is static code plus git ancestry.
- **Cause and completeness:** nothing was changed. Every caller of the cleanup path was checked:
  `src/core/NotePlayHandle.cpp:160-163` (guarded, only caller), `src/tracks/InstrumentTrack.cpp:811-816`
  (forward, null-checked), `src/core/Instrument.cpp:103-105` (empty default). The sibling reference
  fixture `tests/reference/GigPlayer/GigPlayer.cpp` keeps the base-commit form on purpose (parity
  module, `tests/CMakeLists.txt:4521-4524`, `:4684-4692`) and is untouched.
- **Collateral damage:** none, no product or data path was modified. Project serialization, sample
  loading and the note-slot protocol are unchanged, so old projects load exactly as before.
- **ALREADY-FIXED evidence:** `plugins/GigPlayer/GigPlayer.cpp:1510-1534` (current function; line
  1533 clears the pointer), `git blame` attribution to `ffe21f4714` with
  `git merge-base --is-ancestor ffe21f4714 HEAD` = 0, and the base-commit blob read above.

## Other findings

- `plugins/GigPlayer/GigPlayer.h:68` still declares `struct GIGPluginData`, which nothing in the
  product uses on HEAD (only the reference copies do). Dead declaration, not a defect; left alone.
- `tests/reference/Sf2Player/Sf2Player.cpp:927` and
  `tests/reference/GigPlayer/GigPlayer.cpp:681` keep the historical `delete pluginData;` without a
  following clear. They are frozen base-commit fixtures for the parity modules, not product code;
  changing them would break the sample-exact comparison. Out of scope for this cluster.
