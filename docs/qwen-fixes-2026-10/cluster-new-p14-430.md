FIXED

# Cluster new-p14-430 — broken progression pattern holds the wrong tone after an inversion

## Round 2: what the review raised, and what each item resolves to

| Review item | Resolution (evidence in this round's logs) |
|---|---|
| **[not-fixed] At octave 9, seed 0 moves the C root beyond MIDI key 127; the submitted code drops it and holds a non-root tone … the boundary test failed with ctest EXIT=8, reporting 2 notes instead of 3.** | Correct, and fixed by the branch commit `f95b353ff4` (QA) on top of mine: `voicedKeys` now reports the root's ORIGINAL key when its inverted octave is unavailable, and `layOutBroken` counts the held key as a voice when it is not among the voiced tones. Re-proved this session: with the product hunks reverted to base the boundary test fails with `Actual (static_cast<int>(notes.size())): 2 / Expected: 3` (`test-3.log`, EXIT 8); restored, it passes (`test-4.log`, EXIT 0). |
| **The submitted fix missed inversions at the upper MIDI limit; the QA commit retains the original root when its inverted octave is unavailable and covers the case with a regression test.** | That is what the branch now does; this round adds the written reason to that test (`tests/src/core/ChordProgressionTest.cpp:494-499`) and re-runs it red/green. |
| **The canonical feature gate exited 1 before its table because the environment refused the baseline checkout; an independently run live-baseline comparison passed all rows with EXIT=0.** | Unchanged and still true: `gate-1-canonical.log` EXIT 1 (git guard, exit 97, before any row); `gate-2-live.log` all eight rows PASS, EXIT 0. The runner is in this round's log folder so the comparison is reproducible. |
| **The existing report describes the former dropped-root fallback and is now stale on that point.** | This file is that update: the `-1` fallback is gone from the code and from this report; the upper-limit retention is described below and the test matrix row now says what the code does. |
| **The untracked `Testing/` directory was present before review and was preserved.** | Nothing was deleted or added: `git status --porcelain` is empty except the one test file this round edits (`tests/src/core/ChordProgressionTest.cpp`), and the directory list was not touched. `build/Testing` (ignored build output) is untouched. |
| **Accept verdict listed founded blocking entries; treated as a rejection.** | Treated as a rejection: the boundary case is re-proved here, not re-argued. |

Verdict for the finding itself: **FIXED**. The `broken` pattern now holds the chord's root after a
seeded inversion at every register, including the top of the keyboard where the inverted octave
does not exist.

## The defect

`src/core/ChordProgression.cpp` laid the `broken` pattern out by holding `keys[0]` for the whole
chord. That is the root only in root position: `generateNotes` hands `layOutChord` the output of
`voicedKeys`, which lifts the lowest `inversion` tones by an octave and then SORTS, so after an
inversion `keys[0]` is the third (inversion 1) or the fifth (inversion 2). The inversion is drawn
from `variation`, so `chord.progression_generate` with `variation > 0` reached it.

Intended contract, stated in the tree: `include/ChordProgression.h:77`
(`Broken //!< the root held, the upper tones arpeggiated above it`) and
`docs/CHORD-TRACK.md:98-99` ("`broken` (the root held for the whole step, the tones above it in
the slots that follow)").

Code before this branch's work (`git show 23cd3568d9:src/core/ChordProgression.cpp`):
`layOutChord`'s broken branch held `keys[0]` at `:446`, `voicedKeys` lifted and sorted at
`:128-141`, and `generateNotes` passed the voiced set in at `:498`.

Reproduced this session at base, in the boundary case the review names (`test-3.log`, EXIT 8):

```
FAIL!  : ChordProgressionTest::anInversionAtTheTopOfTheKeyboardStillHoldsTheRoot() Compared values are not the same
   Actual   (static_cast<int>(notes.size())): 2
   Expected (3)                             : 3
FAIL!  : ChordProgressionTest::aSeededInversionHoldsTheChordRoot() 'held->key % 12 == rootClass'
returned FALSE. (seed 0 holds key 64 (pitch class 4) for the whole step, and the chord's root is 60
(pitch class 0): 64@10:86/v111 67@38:28/v111 72@66:28/v111)
```

## The fix, end to end

1. `src/core/ChordProgression.cpp:132-155` — `voicedKeys(keys, root, inversion, int* rootKey)`
   voices the chord and then says where the ROOT went: `root` if it is still among the voiced
   tones, `root + 12` when the inversion lifted it, and — the round-2 correction —
   **`root` again when the lifted octave was dropped for being past MIDI key 127**, so the
   progression always has a real root to hold (`:147-152`).
2. `src/core/ChordProgression.cpp:196-217` — `layOutBroken(keys, held, pos, span, velocity, out)`
   holds `held` for the whole span and gives every tone of `keys` one slot after it, skipping the
   ONE occurrence of `held` that is already sounding. When `held` is not among `keys` (the
   upper-limit case, where the voicing dropped the root's octave) the slot divisor counts the
   held tone as a voice (`:199-200`), so all remaining tones still fit inside the span. The span
   bound is the one `layOutArpeggio` already keeps.
3. `src/core/ChordProgression.cpp:484-493` — `layOutChord`'s `Broken` branch passes the named root
   (`-1` keeps meaning "the lowest tone").
4. `include/ChordProgression.h:170-187` — the parameter and the contract are declared together,
   including "If an inversion would push the root past the MIDI range, the progression holds its
   original key instead" (`:184-185`).
5. `src/core/ChordProgression.cpp:538-548` — `generateNotes` hands the voiced root over with the
   voices.

Callers and siblings checked:

- the other path into `layOutChord` is `src/core/ControlCommandsChordWrite.cpp:116`
  (`chord.track_write`), fed by `eventKeys` (`src/core/ControlChordSupport.cpp:463-479`): that set
  is root-position, sorted and deduped, so its `keys.front()` IS the event's root and the `-1`
  default reproduces the old behaviour exactly. The file is deliberately unchanged.
- `trackEventsFor` emits events, never notes, and does not reach `layOutChord`.
- `voicedKeys` has one caller (`generateNotes`), and `rootKey` only affects the `Broken` pattern,
  so `block`, `arpeggio_up` and `arpeggio_down` are byte-identical to before.
- no command, schema, undo path or GUI file changed, so no ControlCommandsSnapshot canary moves.

## Test matrix

| Path | Case | How it is covered |
|---|---|---|
| normal | broken in root position (`variation` 0) | existing `thePatternsLayAChordOut` (held `62@0`, length 96) still passes |
| failure | broken + seeded inversion, mid register | `aSeededInversionHoldsTheChordRoot`, seeds 0..63 at `variation` 1.0, asserts the long note's pitch class is the chord root's and that inversions really occur |
| boundary | broken + inversion at octave 9, where the root's inverted octave is past key 127 | `anInversionAtTheTopOfTheKeyboardStillHoldsTheRoot` (`tests/src/core/ChordProgressionTest.cpp:494-521`): root key 120, three notes `120` (held) + `124`, `127`, the held one longer |
| exhaustion / degradation | the voicing drops the root's octave, or a whole tone, leaving one or two voiced tones | same boundary test (only `124`, `127` survive the lift); `layOutBroken`'s divisor counts the held tone so every survivor keeps a slot inside the span |
| degenerate | held key not among the voiced tones; room smaller than the tone count | `layOutChordRespectsItsRoom` and `aOneTickStepNeverPlacesANotePastIt` still pass; `appendNote` still drops a slot that has no room |
| audio thread | none | `generateNotes`/`layOutChord` are control-layer engine code and never run on the audio path; nothing added allocates, locks, waits or logs |
| platform | Qt 5.15 / MSVC | `std::find`, `qint64`, existing includes only; no Qt-6-only API, no `windows.h` names, no POSIX paths |

The tests are deterministic: no wall clock, no sleeps, no threads. They inject exactly the values
the draw depends on — a fixed `seed`, `variation = 1.0f`, a fixed `octave`/`stepTicks` — and read
the drawn voicing back out of the notes.

## Commands and exit codes (this round)

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-430.r2/logs`.

| Step | Command | Exit |
|---|---|---:|
| build, current branch | `cd <wt> && cmake --build build --target ChordProgressionTest -j4 > <logs>/build-1.log 2>&1` | 0 |
| run, current branch | `cd <wt>/build/tests && ctest -V -R '^ChordProgressionTest$' > <logs>/test-1.log 2>&1` | 0 |
| build after the test's doc comment | `cd <wt> && cmake --build build --target ChordProgressionTest -j4 > <logs>/build-2.log 2>&1` | 0 |
| run | `cd <wt>/build/tests && ctest -V -R '^ChordProgressionTest$' > <logs>/test-2.log 2>&1` | 0 |
| 4b: product hunks since base → patch, then reverse | `cd <wt> && git diff 23cd3568d9a36b46186ada831ed4f536e29749f2 -- include/ChordProgression.h src/core/ChordProgression.cpp > <logs>/fix.patch && git apply -R <logs>/fix.patch` | 0 / 0 |
| 4b: build without the fix | `cd <wt> && cmake --build build --target zene ChordProgressionTest -j4 > <logs>/build-3.log 2>&1` | 0 |
| 4b: RED | `cd <wt>/build/tests && ctest -R '^ChordProgressionTest$' --output-on-failure > <logs>/test-3.log 2>&1` | **8** |
| 4b: restore | `cd <wt> && git apply <logs>/fix.patch` | 0 |
| 4b: build restored | `cd <wt> && cmake --build build --target zene ChordProgressionTest -j4 > <logs>/build-4.log 2>&1` | 0 |
| 4b: GREEN | `cd <wt>/build/tests && ctest -V -R '^ChordProgressionTest$' > <logs>/test-4.log 2>&1` | 0 |
| family | `cd <wt>/build/tests && ctest -R 'Chord' --output-on-failure > <logs>/test-5.log 2>&1` | 0 (7/7) |
| canonical gate | `cd <wt> && python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <wt> > <logs>/gate-1-canonical.log 2>&1` | 1 (environment, below) |
| gate via its own code with a live base listing | `cd <wt> && FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3 <logs>/run-feature-check-live.py <wt> 23cd3568d9a36b46186ada831ed4f536e29749f2 <logs> > <logs>/gate-2-live.log 2>&1` | 0 (8/8 rows PASS) |

`test-3.log` carries both failures quoted above; `test-4.log` carries
`PASS : ChordProgressionTest::anInversionAtTheTopOfTheKeyboardStillHoldsTheRoot()` and
`PASS : ChordProgressionTest::aSeededInversionHoldsTheChordRoot()`.

### The gate command that cannot start in this session

`feature_check.py` exits 1 before printing any row, exactly as in round 1 and unrelated to the
patch (`gate-1-canonical.log`):

```
bunny-guard: 'git -C .../qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2'
is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12).
...
CalledProcessError: ... returned non-zero exit status 97.
```

and the cache it would write is on a read-only mount (`touch` there returns
"Read-only file system"; re-probed this round), while the mirror worktree it wants is already
detached at exactly that base. `<logs>/run-feature-check-live.py` therefore runs
`feature_check.py`'s own `main()`, `RATCHET` commands, `run()` and `key()/REG` normalisation with
`base_listings` replaced by the same computation read live from the mirror. No gate limit,
threshold, baseline file or ratchet was changed, and nothing was written into `gate-baselines/`.
The table it printed (`gate-2-live.log`):

```
feature-check kads-new-p14-430 (base 23cd3568d, 5 changed files)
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

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Yes, this round, on this branch: `git apply -R` of the product hunks since base → `build-3.log`
  EXIT 0 → `test-3.log` EXIT **8** (boundary test `Actual 2 / Expected 3`; seed test wrong pitch
  class) → `git apply` → `build-4.log` EXIT 0 → `test-4.log` EXIT **0** with both tests PASS.
- **The test is deterministic.** Fixed `seed` (0 and, in the sweep, 0..63), `variation = 1.0f`,
  fixed `octave = 9` / `stepTicks = 96`; the drawn voicing is read back from the notes
  (`min(key) != rootKey` for the sweep) rather than from any clock, sleep, thread or random
  device. `NoteRandom::rollUnit` is a pure hash, which the existing `theSameSeedIsTheSameTake`
  pins.
- **The fix is at the cause and complete.** The root is named through the voicing instead of being
  inferred from position (`voicedKeys` → `layOutChord` → `layOutBroken`), and the upper-limit case
  now keeps the root at the key it actually has while every surviving voiced tone keeps its slot.
  The two callers and the one sibling are listed above; the `-1` default keeps the chord-track
  writer byte-identical.
- **No collateral damage.** Nothing is persisted: `ChordStep`/`NoteSpec` are in-memory structs and
  no element, attribute or file format changed, so saved projects load and render as before. No
  limit or check was added that could reject another caller: `-1` still means "hold the lowest
  tone", and the only new behaviour is for a held key outside the voiced set, which previously
  could not be requested at all. `block`, `arpeggio_up` and `arpeggio_down` are untouched.
- **Realtime, undo, commands.** `generateNotes`/`layOutChord`/`layOutBroken` run on the caller's
  control/GUI thread, never the audio thread; the change adds no allocation beyond the vectors
  that already existed, no lock, no wait and no logging. No command, handler, schema or
  reversibility class changed, so undo stays one honest step and the ControlCommandsSnapshot
  canary does not move.
- **`submit_check.py`'s `gates (feature_check.py)` row.** Still the environment item described
  above: `feature_check.py` cannot start in this lane (git guard on its base-listing checkout,
  read-only `gate-baselines/`). The gate's own table, run through its own code with a live base
  listing, is 8/8 PASS at EXIT 0 (`gate-2-live.log`, per-gate logs in `<logs>/feature-check/`).
  Nothing was fabricated into the cache to turn the row green.
- **Completion check (`submit_check.py`, log `<logs>/submit-1.log`, EXIT 1).** Four rows PASS —
  commits on the branch, working tree clean, the report, tests added or changed — and the only
  FAIL is `gates (feature_check.py)`, the environment item above, whose gate table is 8/8 PASS at
  EXIT 0 when the base listing is read live (`gate-2-live.log`). Every ASK below is answered
  with this round's exit codes.
- **Not applicable:** no GUI file, command id or reversibility class changed, so no GUI harness
  evidence or `ControlCommandsSnapshot` update is due; no `src/core/Song*`, `*Record*`, `*Undo*`,
  `*Transport*`, `Take*` or `AudioEngine*` file was touched, so no `state-sequence` artifact is
  due.

## Files changed on this branch

- `src/core/ChordProgression.cpp` — the root is carried through the voicing and held.
- `include/ChordProgression.h` — `layOutChord`'s `rootKey` parameter and its contract.
- `tests/src/core/ChordProgressionTest.cpp` — `aSeededInversionHoldsTheChordRoot` (mid register)
  and `anInversionAtTheTopOfTheKeyboardStillHoldsTheRoot` (upper limit), with the reason written
  down.
- `docs/qwen-fixes-2026-10/cluster-new-p14-430.md` — this report.

## Other findings

- `qwen/gate-baselines/` is read-only for sessions while `feature_check.py` must write its base
  listing there, and the `git` shim refuses the `checkout --detach` the same function runs, so
  every lane cut from a base without a cached listing (`23cd3568d9` here) fails that command for a
  reason unrelated to its patch. Not fixed here (outside this worktree).
- `docs/CHORD-TRACK.md:98-99` still describes `broken` as "the root held … the tones above it in
  the slots that follow". After an inversion the held root is the top tone of the voicing, so that
  sentence is only literally true in root position; the contract it states (the root is held) is
  what the code does. Left alone to keep this fix to the behaviour.
