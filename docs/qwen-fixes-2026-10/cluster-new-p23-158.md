FALSE-POSITIVE

# Cluster new-p23-158 — `MidiPlayback::tickPlayed` "counts a seek as loop passes via unsigned underflow"

## The finding and what I checked

The finding (`src/core/MidiPlayback.cpp:84`) claims two things:

1. a backward seek makes `Song::loopWraps()` smaller than `MidiPlayback::m_lastWraps`, so
   `wraps = loopWraps - m_lastWraps` wraps to ~2^64 and `m_pass` becomes enormous;
2. a forward seek past a loop counts a pass, "though the comment says seeks count none".

Both are false on this branch, and the arithmetic is only safe *because* the counter they feed it from
cannot go down — which is exactly what the code guarantees:

- **The contract says the counter only rises**: `include/Song.h:386-390` — "It only counts up and starts
  at 0 with the song." (accessor `:390`). The member is `std::atomic<std::uint64_t> m_loopWraps{0};` at
  `include/Song.h:868`, inside the `private:` section that starts at `include/Song.h:745`, so no other
  class can write it.
- **The only product writer is an increment**: `src/core/Song.cpp:708`
  `m_loopWraps.fetch_add(1, std::memory_order_release)` inside `Song::enforceLoop`
  (`src/core/Song.cpp:702-711`). The only other writer in the tree is the test seam
  `setLoopWrapsForTest` (`include/Song.h:392`), which no product code calls.
- **A seek never touches the counter.** `Song::setPlayPos` only sets the timeline tick
  (`include/Song.h:372-379`); the seek correction at the top of `processNextBuffer`
  (`src/core/Song.cpp:568-570`) runs `enforceLoop(loopBegin, loopEnd, /*wrapping=*/false)`, and with
  `wrapping == false` the counter is not touched. That is also the answer to claim 2: a forward seek
  past the loop end (Song play mode) is put back inside the loop *before* the tick that calls
  `tickPlayed` (`src/core/Song.cpp:651`), so `tickPlayed` sees the same counter it saw last tick.
- **`m_lastWraps` only ever holds a value of that same counter**: assigned in the restart branch
  (`src/core/MidiPlayback.cpp:80`) and at the end of every tick (`src/core/MidiPlayback.cpp:87`).
  So at the subtraction (`src/core/MidiPlayback.cpp:85`) `loopWraps >= m_lastWraps` always holds and
  the unsigned subtraction cannot wrap. The guard the finding proposes (`count only when
  loopWraps >= m_lastWraps`) would be dead code on every reachable path, and it could not change
  claim 2 either, because there the counter genuinely *did* rise.
- **Exhaustion was already handled**: the counter was widened from `unsigned` to `std::uint64_t` by
  cluster new-p16-232 (commit `527d072b40`), and `docs/qwen-fixes-2026-10/cluster-new-p16-232.md:10-13`
  records that the subtraction was already written for modular arithmetic at the old 2^32 rollover —
  i.e. even a rollover produced the right delta, not an underflow.

The one real behaviour behind claim 2 lives in `Song`, not here: in `PlayMode::Pattern` and for a
looped `MidiClip` the loop is enforced inside the tick loop with `wrapping=true`
(`src/core/Song.cpp:604-611`), so a position that is at or past the end — whether it played there or a
seek put it there — is a wrap by the documented rule at `include/Song.h:848-851`. That counter is also
what `MidiTakeCapture` stamps (`src/core/Song.cpp:523`), and `MidiPlayback` merely mirrors it. Changing
it is out of this finding's scope and is not what the finding describes.

## Evidence the behaviour is already correct (existing tests, run this session)

`NotePlaybackTest` already asserts exactly the paths the finding names, and all passed:

- `tests/src/core/NotePlaybackTestParts1.h:379-404` `aLoopWrapIsAPassAndASeekBackIsNot`: one loop wrap
  makes `pass() == 1`; a seek back to tick 4 with the loop at 0..48 keeps `loopWraps()` and `pass()`
  unchanged (`:393-396`); a seek to tick 100 with the same loop is put back inside and keeps both
  unchanged (`:397-401`).
- `tests/src/core/NotePlaybackTestParts1.h:341-365` `aRecurrenceSkipsThePassesItIsNotOn` feeds
  `tickPlayed` directly: a start with 5 wraps is pass 0 (`:352-354`), a seek back with the counter
  unchanged is pass 0 (`:357-359`), one wrap is pass 1 (`:360-361`), a stop restarts at 0
  (`:362-364`).
- `tests/src/core/NotePlaybackTestParts1.h:405-435` `aLoopWrapCountPassesTheThirtyTwoBitLimit`: the
  counter starts at `0xFFFFFFFF` through the seam, one wrap reads `0x100000000` and pass 1 — the
  exhaustion path.

The only caller and the only writer were checked (DoD 3): `src/core/Song.cpp:651` is the sole product
call to `tickPlayed`, `src/core/Song.cpp:708` the sole product write to the counter, and the sibling
reader `MarkerActions::movedBetween` (`src/core/MarkerActions.cpp:92`) subtracts the same counter under
the same "only counts up" contract.

## Commands run and exit codes

All output under `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-158.r1/logs/`. Worktree
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-158`.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| build the covering test (not previously built) | `cmake --build build --target NotePlaybackTest -j4` | 0 | `build-1.log` |
| run it from the build test dir | `cd build/tests && ctest -R '^NotePlaybackTest$' --output-on-failure` | 0 | `test-1.log` (1/1 passed) |
| per-function results (the three tests cited above) | `cd build/tests && ctest -R '^NotePlaybackTest$' -V --output-on-failure` | 0 | `test-2.log:35,37,38` PASS |
| gates wrapper (see below) | `FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 1 | `gates-1.log` |
| each gate run directly | `bash <logs>/run_gates.sh` | per row below | `gate-*.log`, `gates-direct.log` |

No product file was changed, so there is no RED/GREEN revert pair to record: this is a claim-only
closure, and the manifest carries `code-reference` artifacts instead of a regression test.

## Gates

`feature_check.py` cannot print its table in this session: it lazily computes the base commit's
baseline by checking the base out into `gate-baselines/tree`, that directory is mounted read-only here
(`touch …/gate-baselines/.probe-r1` → `Read-only file system`), there is no cached
`23cd3568d9….json` for this base, and the bunny git guard refuses `git checkout --detach`
(`gates-1.log`, EXIT=1). `warm_feature_baselines.py:5-9` documents exactly this: "Inside a lane jail
that directory is read-only and the bunny git guard refuses the checkout, so every review whose base
was not yet cached got `feature_check.py exited 1`", and it fills the cache from a timer outside the
jail. That is the missing capability, not a finding of this change.

The gates it can run were run directly and recorded (`gates-direct.log`, one log each):

| Gate | EXIT | Log |
| --- | --- | --- |
| fork-sources | 0 | `gate-fork-sources.log` |
| all-sources-reproduce | 0 | `gate-all-sources-reproduce.log` |
| no-upstream-regression | 0 | `gate-no-upstream-regression.log` |
| check-namespace | 0 | `gate-check-namespace.log` |
| no-tautology | 0 | `gate-no-tautology.log` |
| doc-figures | 0 | `gate-doc-figures.log` |
| complexity | 2 | `gate-complexity.log` — `lizard is not installed`, so it lists nothing |
| file-length | 0 | `gate-file-length.log` — `PASS (check mode: no regressions; baseline not written)` |

The two ratchet rows only fail on an item listed in a file this branch changed; the branch's only
change is this report, and the complexity gate produced no listing at all, so neither row has a new
item. No gate script, limit or baseline was edited.

The pre-submit check shows that one row as its only FAIL and nothing else
(`python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p23-158`, EXIT=1,
`submit-check-1.log`):

    PASS  commits on the branch
    PASS  working tree clean
    PASS  report docs/qwen-fixes-2026-10/cluster-new-p23-158.md
    PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
    FAIL  gates (feature_check.py)
    RESULT: FAIL - 1 item(s) to fix before submitting

The FAIL is the wrapper's missing baseline above, not a gate that failed: every gate it can run is at
EXIT=0 (or unmeasurable for complexity) in the table, and the report-only change cannot add a ratchet
item.

## Self-check

1. **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
   Not applicable: there is no product change. The verdict is a claim backed by code references and by
   the existing tests above, which pass at `test-2.log` EXIT=0. No test was added, weakened or
   re-anchored.
2. **The test is deterministic.** The existing tests I cite use no wall clock and no sleeps: they
   render a bounded number of periods and stop on a counter condition
   (`NotePlaybackTestParts1.h:389,392` — `for (int period = 0; period < 2000 && song->loopWraps() ==
   before; ++period)`), and the direct feeds at `:352-364` pass injected tick and wrap values. My runs
   collected no timestamp or duration into any assertion.
3. **The fix is at the cause and complete: every caller and sibling checked.** No fix was written
   because the state the finding describes is unreachable. The single product caller is
   `src/core/Song.cpp:651`; the single product writer of the argument is `src/core/Song.cpp:708`; the
   counter is private (`include/Song.h:745,868`); the sibling subtractor is
   `src/core/MarkerActions.cpp:92`. The proposed guard would be unreachable code, and it would leave
   the forward-seek case it claims to fix untouched, since there the counter rises legitimately.
4. **No collateral damage.** No product or data file changed in this commit — the commit contains this
   report only — so old projects load and saved data round-trips exactly as before. No limit or check
   was added.
5. **The code (file:line) or intended contract showing FALSE-POSITIVE.** `include/Song.h:386-390`
   (contract: only counts up), `include/Song.h:392` (test-only writer), `include/Song.h:745,868`
   (private member), `src/core/Song.cpp:708` (sole product writer, an increment),
   `src/core/Song.cpp:568-570` (seek correction with `wrapping=false`),
   `src/core/MidiPlayback.cpp:80,85,87` (both assignments of `m_lastWraps` take the same counter).
   Live: `test-2.log` lines 35, 37, 38 — the three covering tests PASS.
6. **The pre-submit check's one FAIL.** It is `gates (feature_check.py)`, and the script cannot reach
   its table in this session: `gates-1.log` holds
   `CalledProcessError: … 'git' '-C' '…/gate-baselines/tree' 'checkout' '-q' '--detach' '23cd3568…'`
   `returned non-zero exit status 97` (the bunny git guard), preceded by
   `Read-only file system: '…/gate-baselines/23cd3568…-complexity.log'` from the same cache. The
   package's own `warm_feature_baselines.py` (lines 5-9) calls this the lane-jail limitation and fills
   the cache from a timer outside the jail. All six simple gates were run directly and are EXIT=0;
   file-length is EXIT=0 (PASS) and complexity is unmeasurable (`lizard is not installed`). Nothing in
   the gate scripts, limits or baselines was changed.

## Other findings

- `feature_check.py`'s lazy baseline cannot run inside the lane jail for an uncached base (see Gates);
  `warm_feature_baselines.py` is the designated outside-the-jail filler. Left untouched.
- The complexity gate is unmeasurable on this box (`lizard is not installed`); it reports no listing,
  so it cannot flag anything for this change. Left untouched.



