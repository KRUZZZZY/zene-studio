ALREADY-FIXED

# Cluster 5378: the declared MIDI track count is checked

Verdict: **ALREADY-FIXED** on this branch. Commit `5e404cc47c` ("fix(midi): a file carrying fewer
tracks than its header declares is refused") is an ancestor of HEAD and the check it added is still in
the tree, unchanged by the later reader commits (`200d25eb44`, `8e28942642`, `cf028c0faa`,
`dbc049d209`). Nothing in this report changes product code; no product change was needed.

Why the patrol reported it again: the earlier attempt's note is `"verdict": "UNREPORTED"` - that
attempt's log was never written to the branch as a report, so the patrol had no record of the fix and
filed the bug again. This document is that record. No `docs/qwen-fixes-2026-10/cluster-5378.md`
existed before this commit.

## Where the fix is

- `src/core/SmfInterchangeReader.cpp:451`: `parseHeader()` records the header's count
  (`report->trackCount = trackCount;`).
- `src/core/SmfInterchangeReader.cpp:457`: `readTracks()` counts the `MTrk` chunks it walks
  (`(*tracksRead)++`), and skips chunks whose id is not `MTrk` without counting them (`:485`).
- `src/core/SmfInterchangeReader.cpp:601-607`: `trackCountMatches()` - `:603` is the comparison, and
  the refusal message is `:604-605` ("the MThd chunk declares %1 track(s) but the file carries %2 - a
  track is missing from the file").
- `src/core/SmfInterchangeReader.cpp:623`: `readAllTracks()` refuses the file when the count does not
  match (`if (!trackCountMatches(report, tracksRead, error)) { return false; }`), after the
  no-`MTrk`-at-all refusal at `:618` and before the merge (`mergeCandidates`, `:627`). A refusal
  therefore merges nothing and imports nothing.
- Regression test: `tests/src/core/SmfInterchangeRoundTripTest.cpp:591-615`,
  `aFileWithFewerTracksThanItDeclaresIsRefused()`. It writes a one-track file, overwrites bytes 10-11
  of `MThd` so the header declares two tracks (`:594-595`), and requires that `interchange.smf_read`
  refuses it (`:600`, `InvalidArgs`, message contains "track"), that `interchange.smf_import` refuses
  it too and leaves the map empty (`:605-607`), and - the control - that the same file declaring the
  one track it carries is read (`:609-614`).

## Caller chain (every caller checked)

`interchange::readConductorTrack` (`src/core/SmfInterchangeReader.cpp:635`) is called from exactly two
places, both control commands: `src/core/ControlCommandsInterchange.cpp:329` (`interchange.smf_read`)
and `:405` (`interchange.smf_import`). Both go through `readAllTracks`, so both inherit the refusal;
the regression test asserts both.

Sibling reader: the note importer reaches the same conclusion independently -
`src/core/SmfNoteRead.cpp:331-334` refuses `tracksRead != read->trackCount` ("the MIDI file declares %1
tracks but holds %2"). The two SMF readers therefore agree on the contract.

Contract in the documentation: `docs/SMF-INTERCHANGE.md` section 4 - "A track the format itself
describes wrongly is refused, not repaired." A header that declares a track the file does not carry is
that case: the count is the file's own statement of what follows.

## Evidence from this session

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/5378.r1/logs/`. Each log ends with the
`EXIT=` line of the command it holds.

| Step | Command | Result | Exit |
|---|---|---|---|
| Fix present | read of `src/core/SmfInterchangeReader.cpp:601-607,623` | `trackCountMatches` defined and called | n/a |
| Fix is on the branch | `git merge-base --is-ancestor 5e404cc47c HEAD` | ancestor | `EXIT=0` |
| Baseline build | `cmake --build build --target SmfInterchangeRoundTripTest SmfInterchangeTest -j4` (`build-1.log`) | both targets built | `EXIT=0` |
| Baseline test | `ctest -R '^(SmfInterchangeRoundTripTest\|SmfInterchangeTest)$' --output-on-failure` (`test-1-baseline.log`) | `100% tests passed out of 2` | `EXIT=0` |
| Reintroduce the bug | removed `:601-607` and `:623`; `git diff -- src/core/SmfInterchangeReader.cpp > logs/bug-reintroduced.patch` | patch written, 2 hunks (see `bug-reintroduced.patch`) | n/a |
| Red build | `cmake --build build --target SmfInterchangeRoundTripTest -j4` (`build-2-red.log`) | `Built target SmfInterchangeRoundTripTest` | `EXIT=0` |
| Red named test | `./SmfInterchangeRoundTripTest aFileWithFewerTracksThanItDeclaresIsRefused` (`test-2-red.log`) | `FAIL! ... '!read.ok' returned FALSE. (a file carrying fewer tracks than it declares was accepted)`; `2 passed, 1 failed` | `EXIT=1` |
| Red family | `ctest -R '^(SmfInterchangeRoundTripTest\|SmfInterchangeTest)$' --output-on-failure` (`test-3-red-family.log`) | `50% tests passed, 1 tests failed out of 2` | `EXIT=8` |
| Restore | `git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/5378.r1/logs/bug-reintroduced.patch` (`restore.log`) | `APPLY_R_EXIT=0`, `git status --porcelain` empty, `git diff --stat` empty | `EXIT=0` |
| Green build | `cmake --build build --target SmfInterchangeRoundTripTest SmfInterchangeTest -j4` (`build-3-green.log`) | both targets built | `EXIT=0` |
| Green named test | `./SmfInterchangeRoundTripTest aFileWithFewerTracksThanItDeclaresIsRefused` (`test-4-green.log`) | `PASS`, `3 passed, 0 failed` | `EXIT=0` |
| Green family | `ctest -R '^(SmfInterchangeRoundTripTest\|SmfInterchangeTest)$' --output-on-failure` (`test-5-green-family.log`) | `100% tests passed out of 2` | `EXIT=0` |
| Gates | `python3 .../feature_check.py <worktree>` (`gates-1.log`) | **blocked in this jail**, see below | `EXIT=1` |

### The gates cannot run inside this lane (environment, not this change)

`feature_check.py` computes the base ratchet listing by checking the base commit out into
`~/.local/share/zene-bunny-fix/qwen/gate-baselines/tree`. In this lane that fails twice over, and the
output is in `gates-1.log`:

```
bunny-guard: 'git -C .../qwen/gate-baselines/tree checkout -q --detach 23cd3568d9...' is not allowed in a Bunny lane
subprocess.CalledProcessError: ... returned non-zero exit status 97.
EXIT=1
```

and the cache directory is read-only (`touch .../gate-baselines/.writetest` -> `Read-only file
system`, `TOUCH_EXIT=1`), so the missing `<base>.json` cannot be produced here either. No
`23cd3568d9*` cache file exists. The owner's own tool documents this exact gap:
`warm_feature_baselines.py` - "Inside a lane jail that directory is read-only and the bunny git guard
refuses the checkout, so every review whose base was not yet cached got feature_check.py exited 1 ...
This runs outside the jail (kads-feature-baselines.timer)". The same traceback at the same base is in
another lane's log: `.../runs/5400.r1/logs/gates.log`.

Nothing in this branch is product code: `git diff --name-only <merge-base with 050/m0-train-54>..HEAD`
lists this report only, so the complexity and file-length rows have no item in a file this branch
changed. The gate still cannot print its table until the owner's timer warms the cache for
`23cd3568d9` (or a session outside the jail runs `warm_feature_baselines.py`).

The six gates that do not need the base cache ran and passed on this tree; each wrote its own log
under `build/feature-check/`:

- `fork-sources.log`: "PASS: every tracked source in scope is registered (2818 fork-NEW, 1214 inherited, 49 tooling)."
- `all-sources-reproduce.log`: "REPRODUCES: the entry list in all-sources.txt is the recipe's own output."
- `no-upstream-regression.log`: "PASS: every change to upstream-inherited code since 01148947ea4d... is declared (3494 changed path(s) declared; the ledger holds 5864 entries)"
- `check-namespace.log`: "0 errors."
- `no-tautology.log`: "PASS: every registered test file has test slots and real assertions, no literal tautologies"
- `doc-figures.log`: "RESULT: PASS"

The abort happens before `base_listings` returns, so the complexity and file-length rows were never
evaluated in this session. Run directly in this worktree (`ratchet-*.log`):

- `bash tests/file-length-gate.sh --check`: `PASS (check mode: no regressions; baseline not written)`,
  `EXIT=0` - no new file over 500 lines, this report included.
- `bash tests/complexity-gate.sh --check`: `complexity-gate: lizard is not installed - run: pip
  install lizard`, `EXIT=2` - lizard is absent from this jail, so the complexity ratchet could not be
  evaluated here. This branch adds no function, so no new complexity item can come from it.

## Completion check

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> 5378` - full
output in `submit-1.log`, unpiped `EXIT=1`:

```
PRE-SUBMIT CHECK for 5378
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-5378.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  FAIL  gates (feature_check.py)
RESULT: FAIL - 1 item(s) to fix before submitting
```

The one FAIL is the environment blocker described above (the gate's own `git checkout` of its
read-only baseline cache), not a defect of this branch; the four other rows PASS and all five ASK items
are answered in Self-check.

## Test matrix

| Case | Covered by | Result |
|---|---|---|
| Normal path (declared count matches the chunks) | `aFileWithFewerTracksThanItDeclaresIsRefused` control, `:609-614`; whole family | Green: `test-5-green-family.log`, `EXIT=0` |
| Failure: declares two tracks, carries one | the same test, `:594-607` | Red without the check: `EXIT=1` (`test-2-red.log`); green with it: `EXIT=0` (`test-4-green.log`) |
| Exhaustion / malformed tail | no `MTrk` at all refuses at `:618`; a truncated chunk refuses earlier in `readTracks`; the count check runs after `readTracks` returns | Read of the code this session; family green |
| Reconfiguration | N/A - a pure reader with no runtime state | - |
| Audio thread | N/A - the control handler runs on the caller's thread; no audio path is touched | - |
| Platforms | plain `int`, `QString`, `QStringLiteral`; no platform-specific call | Qt 5.15 / MSVC were not built in this session - unverified |

## Self-check

Answers to the five ASK items of `submit_check.py`, with the evidence I saw this session.

1. **The regression test fails with the product change reverted and passes with it.**
   Red: `test-2-red.log` - `FAIL! ... '!read.ok' returned FALSE. (a file carrying fewer tracks than it
   declares was accepted)`, `EXIT=1`; `test-3-red-family.log` - `ctest ... EXIT=8`; both after
   `build-2-red.log` rebuilt the mutated reader (`EXIT=0`). Green: `test-4-green.log` - `PASS`,
   `EXIT=0`; `test-5-green-family.log` - `100% tests passed out of 2`, `EXIT=0`, after
   `build-3-green.log` (`EXIT=0`). The revert/restore pair is `bug-reintroduced.patch` and
   `git apply -R` (`APPLY_R_EXIT=0` in `restore.log`).
2. **Deterministic.** The fixture is fixed bytes: `plainFile(480, {{0, 120, 4, 4}})` builds one track
   and the test overwrites `MThd`'s track-count bytes 10-11 to `0x0002` (`:594-595`). No clock, sleep,
   thread or random value; the file is written under the test's `QTemporaryDir` and driven through the
   real control surface (`interchange.smf_read`, `interchange.smf_import`). Repeated runs for
   flakiness were not done; the test passed on each of the two times it ran green this session.
3. **Fix at the cause and complete.** One entry point, `readConductorTrack` (`:635`), one check site,
   `readAllTracks` (`:623`), and both callers are the two control commands
   (`ControlCommandsInterchange.cpp:329,405`). Non-`MTrk` chunks are skipped uncounted (`:485`), so a
   legitimately extra alien chunk cannot trip the count; a file with no `MTrk` at all is refused before
   the check (`:618`). The sibling note reader enforces the same equality (`SmfNoteRead.cpp:331-334`),
   so the two readers are consistent.
4. **No collateral damage.** This branch changes no product file: the diff against the `FIX-BASE`
   merge-base is this report only, and the product tree is byte-identical to the train tip
   (`git status` clean, `git diff` empty after the restore). The reader only reads external files -
   there is no project-file, save or load path involved - so old projects and saved data are untouched.
   Other test suites were not run this session, so collateral elsewhere is unverified.
5. **ALREADY-FIXED: the code and the contract.** Code, verified this session:
   `SmfInterchangeReader.cpp:451` (record), `:457` and `:485` (count the `MTrk` chunks, skip the
   rest), `:601-607` (compare and refuse), `:623` (called from `readAllTracks`). Commit `5e404cc47c`
   is an ancestor of HEAD (`git merge-base --is-ancestor` -> `EXIT=0`). Test:
   `SmfInterchangeRoundTripTest.cpp:591-615`, red `EXIT=1` / green `EXIT=0` this session. Contract:
   `docs/SMF-INTERCHANGE.md` section 4 (a track the format describes wrongly is refused), and the note
   reader's identical refusal at `SmfNoteRead.cpp:331-334`.

## Other findings

- The refusal message is written for one direction only: a file carrying MORE `MTrk` chunks than its
  header declares is refused with "... the file carries 2 - a track is missing from the file", where
  no track is missing. Both directions are refused (the equality is symmetric), so the defect the
  finding describes is closed; only the wording of the over-count case is inaccurate. Not changed
  here - it is outside the finding and would need its own test.
- `feature_check.py` cannot run inside this lane (guard + read-only cache, traceback above). The
  completion check therefore reports `FAIL gates (feature_check.py)`. It needs the owner's
  `kads-feature-baselines.timer` to warm `23cd3568d9`, or a run of `warm_feature_baselines.py`
  outside the jail. This is not caused by, and cannot be fixed from, this branch.
