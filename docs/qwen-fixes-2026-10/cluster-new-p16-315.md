FIXED

# cluster new-p16-315 — the seed uniqueness promise in `ChordProgression.h`

Finding (Luna patrol, BUG 4): `include/ChordProgression.h:22-24` promised "the same request with
a different seed gives a different take, because every drawn choice has more than one outcome".
The draw space is finite, so 32-bit seeds cannot inhabit it injectively and the promise is false.
The fix asked for: document that different seeds may produce different takes, without
guaranteeing uniqueness.

## Verdict: REAL, FIXED on `bugs/qwen-new-p16-315`

The pre-fix text, read from the commit this branch was cut from:

```
$ git show HEAD:include/ChordProgression.h | sed -n '24,25p'
 *   - the same request with a different seed gives a different take, because
 *     every drawn choice has more than one outcome;
```

The engine's own arithmetic refutes it (`src/core/ChordProgression.cpp`):

- `:107` `const int maxInversion = std::min(2, static_cast<int>(step.keys.size()) - 1);` and
  `:112` `*inversion = std::min(maxInversion, static_cast<int>(draw * (maxInversion + 1)));`
  — a three-tone chord has `maxInversion == 2`, i.e. **three** voicing outcomes.
- `:116-118` `*positionJitter = lround(request.variation * kMaxPositionJitterFraction *
  stepTicks * (2*draw - 1))` with `kMaxPositionJitterFraction = 0.125f` (`:57`).
- `:121-122` `*velocity = clampVelocity(*velocity + lround(request.variation *
  kMaxVelocityJitter * (2*draw - 1)))` with `kMaxVelocityJitter = 20.0f` (`:60`).

At `variation = 0.01` and `stepTicks = 1` the position bound is `0.01 * 0.125 * 1 = 0.00125`
tick and the velocity bound is `0.01 * 20 = 0.2` units, so **both round to zero for every
seed**. One block chord then has exactly three takes (one per inversion) for 2\^32 seeds: the
promise is not merely unproven, it is unsatisfiable. `ChordProgressionTest::degenerateDrawsCollideButStillRepeat`
measures the collision (and that the same seed still reproduces its take); it passes on the
fixed tree, i.e. the behaviour the corrected text describes was observed, not assumed.

The same sentence was also published as the current account in four other places, which is why
the fix touches them (definition of done 3, "every sibling"):
`src/core/ControlCommandsChordWrite.cpp:306-307` (the `chord.progression_generate` wire
description), `docs/CHORD-TRACK.md:117-118` (the design document's "what the seed decides"
list), `docs/RELEASE-NOTES-v0.3.0-alpha.md:2402-2403` (the 0.3.0 feature claim),
`docs/CAPABILITIES-0.3.0.md:790` (generated from the description) and
`tools/mcp-zene-control/zene_control/commands_snapshot.json:4167` (the bridge's derived copy
of the description).

## The fix

| file | change |
| --- | --- |
| `include/ChordProgression.h:24-29` | the bullet now says a different seed **may** give a different take, "usually does", `uniqueness is NOT guaranteed`, why (finite draw space; three voicings and zero jitter in the degenerate case), and that reproducibility is what the seed buys |
| `src/core/ControlCommandsChordWrite.cpp:307-309` | the wire description of `chord.progression_generate` states the same thing instead of "a different seed gives a different one" |
| `docs/CHORD-TRACK.md:117-121` | the contract list's second bullet, naming the new regression test as its measurement |
| `docs/RELEASE-NOTES-v0.3.0-alpha.md:2402-2406` | the 0.3.0 feature paragraph |
| `docs/CAPABILITIES-0.3.0.md:790` | the generated row (it prints the description verbatim), same text |
| `tools/mcp-zene-control/zene_control/commands_snapshot.json:4167` | the derived description string, byte-identical to the compiled one (checked below) |

No executable code changed. `generateNotes`, `drawVariation`, `layOutChord`, the schemas and the
seed's reach are untouched: the bug was the promise, not the generator. Nothing was added to the
audio thread, no command was added (`ControlCommandsSnapshot` still reports the same 940 ids /
78 groups, `desc-equal.log`), no undo step and no save format changed.

The two generated copies are string-identical to the compiled description — the property a
regeneration would restore:

```
$ python3 ... > <logs>/desc-equal.log 2>&1; echo EXIT=$?
snapshot description == binary description: True
capability row carries the same description: True
snapshot commands: 940 surface ids: 940 groups: 78
EXIT=0
```

## Test matrix

Target and dependencies confirmed first: `ChordProgressionTest` is a registered QTest target
(`tests/CMakeLists.txt:278`), it includes `ChordProgression.h`, and this job needed one seam —
the source root — which `tests/CMakeLists.txt:2909-2915` now compiles in as `ZENE_SOURCE_DIR`
(the `MidiWinMMShortMessageTest` shape), with the inherited-file entry in
`tests/upstream-modifications.txt`.

| path | case | how |
| --- | --- | --- |
| normal | the same seed is the same take | `degenerateDrawsCollideButStillRepeat` re-generates seed 0 and compares `keysOf`; `theSameSeedIsTheSameTake` (existing) unchanged |
| failure | a different seed lands on the SAME take | `degenerateDrawsCollideButStillRepeat`: seeds 0..7 of the degenerate request, fewer takes than seeds (pigeonhole over three voicings) |
| exhaustion | the draw space itself | seeds 0..7 with `variation = 0.01`, `stepTicks = 1`, `steps = 1`, `Block` — both jitters round to 0, so 3 outcomes exist; the test also asserts more than one take occurs, so it is not "all equal" |
| reconfiguration | none applies | the generator holds no state between calls (`NoteRandom::rollUnit` is a pure hash); `variation 0` is covered by the existing `withNoVariationTheSeedDecidesNothing` |
| audio thread | none | comment and description text only; no per-period code path changed, so nothing allocates, locks or logs on the audio thread |
| supported platforms | plain QTest text reads | `QFile`/`QString` only, phrases matched within lines after comment markers are stripped, so CRLF and wrapping cannot change the verdict; no Qt-6-only API, no `ZENE_SOURCE_DIR` fallback (the `#error` guard at `tests/src/core/ChordProgressionTest.cpp:49-51` fails loudly if the define is missing) |

The regression itself:

- `tests/src/core/ChordProgressionTest.cpp:466` `degenerateDrawsCollideButStillRepeat`
- `tests/src/core/ChordProgressionTest.cpp:514` `seedUniquenessIsNotPromised` — reads the promise
  back out of the tree (the shape `tests/automation-docs-agree.py` uses for docs: a render test
  cannot see a document revert), over the five files that state it
  (`kSeedPromises`, `:138`): the forbidden sentence must be gone and
  `uniqueness is NOT guaranteed` must be stated.

Determinism: no clock, sleep, thread or wall-clock ordering. The only inputs are the compiled-in
source root and `NoteRandom::rollUnit`'s own stateless hash of `(seed, degree, root, stepTicks,
salt)`; the seeds are injected literally (`0..7`).

## Commands and exit codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-315.r1/logs`.

RED, before any product change (test only):

```
cmake --build build --target ChordProgressionTest -j4 > <logs>/build-1.log 2>&1        EXIT=0  (build-1.log)
cd build/tests && ctest -R '^ChordProgressionTest$' --output-on-failure > <logs>/test-red-1.log 2>&1   EXIT=8
FAIL!  : ChordProgressionTest::seedUniquenessIsNotPromised() ... (include/ChordProgression.h still promises uniqueness: 'gives a different take, because')
PASS   : ChordProgressionTest::degenerateDrawsCollideButStillRepeat()
Totals: 15 passed, 1 failed, 0 skipped
```

GREEN, with the fix:

```
cmake --build build --target zene ChordProgressionTest ControlChordCommandsTest ControlChordWriteTest ChordTrackTest ChordDetectTest -j4   EXIT=0  (build-2.log)
cd build/tests && ctest -R 'Chord' --output-on-failure > <logs>/test-green-1.log 2>&1                 EXIT=8  (ChordProgressionPanelTest binary not built: "Not Run"; the other 6 passed)
cmake --build build --target ChordProgressionPanelTest -j4 > <logs>/build-3.log 2>&1                  EXIT=0
cd build/tests && ctest -R 'Chord' --output-on-failure > <logs>/test-green-2.log 2>&1                 EXIT=0  (7/7: ChordTrackTest, ChordDetectTest, ChordProgressionTest, ControlChordCommandsTest, ControlChordWriteTest, ChordProgressionPanelTest, ControlChordProgression)
```

4b, on the final patch (cycle 2; cycle 1 ran the same commands on the same five product files
before the generated capability page joined the guard — `test-red-2.log` EXIT=8,
`test-green-3.log` EXIT=0):

```
git diff -- include/ChordProgression.h src/core/ControlCommandsChordWrite.cpp docs/CHORD-TRACK.md docs/RELEASE-NOTES-v0.3.0-alpha.md docs/CAPABILITIES-0.3.0.md tools/mcp-zene-control/zene_control/commands_snapshot.json > <logs>/fix.patch   DIFF_EXIT=0   (step4b-reverse-2.log)
git apply -R <logs>/fix.patch                                                                    REVERSE_EXIT=0
cmake --build build --target ChordProgressionTest -j4 > <logs>/build-7.log 2>&1                   BUILD_EXIT=0
cd build/tests && ctest -R '^ChordProgressionTest$' --output-on-failure > <logs>/test-red-3.log 2>&1   EXIT=8
FAIL!  : ChordProgressionTest::seedUniquenessIsNotPromised() ... (include/ChordProgression.h still promises uniqueness: 'gives a different take, because')
git apply <logs>/fix.patch                                                                        APPLY_EXIT=0  (step4b-reapply-2.log)
cmake --build build --target ChordProgressionTest -j4 > <logs>/build-8.log 2>&1                   BUILD_EXIT=0
cd build/tests && ctest -R 'Chord' --output-on-failure > <logs>/test-green-5.log 2>&1              EXIT=0  (7/7)
```

The description mirror and the command surface:

```
cd build/tests && ctest -R '^ControlCommandsSnapshot$' --output-on-failure > <logs>/test-snapshot-1.log 2>&1   EXIT=0
python3 <desc-equal check> > <logs>/desc-equal.log 2>&1; echo EXIT=$?                                          EXIT=0
```

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` on the final
tree (`feature-check-2.log`), unpiped exit code:

```
feature-check kads-new-p16-315 (base 8e48d6bd3, 9 changed files; ...)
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
  Yes: `test-red-3.log` EXIT=8 (`seedUniquenessIsNotPromised`, message naming
  `include/ChordProgression.h` and the forbidden sentence) after `git apply -R fix.patch`;
  `test-green-5.log` EXIT=0 (7/7 chord family) after `git apply fix.patch`; rebuilds in
  `build-7.log` (BUILD_EXIT=0) and `build-8.log` (BUILD_EXIT=0). The RED run before any product
  change existed, `test-red-1.log` EXIT=8, shows the same failure.
- **The test is deterministic: no wall-clock timing, sleeps or races.** It injects the seeds
  literally (`0..7`) and reads the tree through the compiled-in `ZENE_SOURCE_DIR`
  (`tests/CMakeLists.txt:2909-2915`, `#error` guard at `ChordProgressionTest.cpp:45`); the only
  generator input is `NoteRandom::rollUnit`, a stateless hash of `(seed, degree, root,
  stepTicks, salt)` (`src/core/ChordProgression.cpp:110,114,119`). No thread, timer, sleep or
  ordering dependency; repeated ctest runs gave identical results (exit 8 / exit 0 above).
- **The fix is at the cause and complete: every caller and sibling checked.** The cause is the
  false promise, so it was corrected where the product states it: the header (the finding's
  target), the wire description (`src/core/ControlCommandsChordWrite.cpp:307-309`), the design
  document (`docs/CHORD-TRACK.md:117-121`), the 0.3.0 feature claim
  (`docs/RELEASE-NOTES-v0.3.0-alpha.md:2402-2406`), the generated capability row
  (`docs/CAPABILITIES-0.3.0.md:790`) and the derived description copy
  (`commands_snapshot.json:4167`, string-equal check in `desc-equal.log`). The generator itself
  (`generateNotes`, `drawVariation`, `layOutChord`, `trackEventsFor`) and its callers
  (`ControlCommandsChordWrite.cpp:193` and the chord-track write verb) are untouched — they never
  implemented the promise, they only behaved as the corrected text now describes. The tree search
  for the sentence family (`a different seed gives a different one`, `with a different seed is a
  different take`, `gives a different take, because`) now finds it only inside the test's
  forbidden-phrase table (`kSeedPromises`, `ChordProgressionTest.cpp:138-151`) and this report.
- **No collateral damage.** No project/save format, schema, enum, default or bound changed: the
  files touched are four prose documents, one header comment, one description string and the
  derived copy of that string. `ControlCommandsSnapshot` passes (ids unchanged: 940 commands /
  78 groups, same `ids_sha256`), `ControlChordCommandsTest` and `ControlChordWriteTest` pass, and
  the chord family (7 targets) is green. No limit or check was added, so nothing else can be
  rejected.
- **Sibling commands in the command file I changed.** `src/core/ControlCommandsChordWrite.cpp`
  registers exactly two of the ten ids: `chord.track_write` (`:266`) and
  `chord.progression_generate` (`:294`). The other eight live elsewhere and their files were not
  touched: `chord.get_state`, `chord.detect`, `chord.progression_list` in
  `ControlCommandsChord.cpp:281,301,335`, and `chord.set`, `chord.remove`, `chord.clear`,
  `chord.detect_to_track`, `chord.follow_set` in
  `ControlCommandsChordEdit.cpp:377,401,423,441,472`. Only
  `chord.progression_generate` has a seed at all (args `:325`, result `:339`, the echoed value
  `:227`); `chord.track_write` has no seed field and draws nothing — it lays the track's chords
  out through `ChordProgression::layOutChord`, the deterministic half — so its description
  (`:269-276`) makes no seed claim and stays as it was. A scan for `seed`/`Seed` finds nothing in
  `ControlCommandsChordEdit.cpp` and only the file-header comment naming
  `include/ChordProgression.h` at `ControlCommandsChord.cpp:12`. No sibling needed a copy change,
  and none was made.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable — the verdict is REAL, and the
  refuting arithmetic plus the measured collision are quoted under "Verdict" above
  (`src/core/ChordProgression.cpp:107,112,116-118,121-122` with `:57,:60`).

## Other findings

- The same phrasing exists for a different generator: `docs/RELEASE-NOTES-v0.3.0-alpha.md:1755`
  and `commands_snapshot.json:18379` say `note.randomize` "a different seed produces a different
  one". That is another feature's contract (its draw space is much larger and the assertion is
  about one pair of seeds), outside this cluster; not touched.
- `tests/control-groove-commands.py:259`, `tests/src/core/ControlNoteScaleVerbsTest.cpp:342` and
  `tests/src/core/GrooveTemplateTest.cpp:341` assert "a different seed produces a different take"
  for other generators' specific seed pairs. Those assertions measure actual pairs and stay true;
  untouched, and no test in the chord family was weakened.
- The generated copies (`docs/CAPABILITIES-0.3.0.md`, `commands_snapshot.json`) were edited to the
  exact text their generators would emit rather than regenerated: `scripts/capabilities-dump.py`
  and `tools/mcp-zene-control/snapshot_commands.py --socket` need a live instance (the latter would
  also rewrite its provenance block). The equality check above is the evidence they match.
