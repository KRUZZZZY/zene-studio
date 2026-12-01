ALREADY-FIXED

# cluster new-p12-13 — clip.join checked moved note starts but not their ends

Reported: `joinedContentFits` verified a moved note's start but not `start + length`, so a join
could store a note whose `Note::endPos()` wraps through `int`.

## Verdict evidence (what the code does today)

`src/core/ControlCommandsClipArrange.cpp`, on this branch's HEAD (`23cd3568d9`):

- `:262` — the preflight checks **both** ends of the move in 64-bit arithmetic:

  ```cpp
  const long long moved = static_cast<long long>(note->pos().getTicks()) + delta;
  if (!fitsTick(moved) || !fitsTick(moved + note->length().getTicks())) { return false; }
  ```

- `:253-254` — the first clip's own end (`wideSongEnd`, `:242-245`) is held to a storable tick.
- `:271-273` — the joined clip's end (the widest later clip end) is held to a storable tick and
  returned through `joinedEnd`; `joinClips` writes that value (`:331`
  `first->changeLength(TimePos(static_cast<tick_t>(wideEnd - first->startPosition().getTicks())))`).
- `:307-312` — the preflight runs **before** `addUndoStep` and before any note move, so a refused
  join changes nothing (no journal step, no note, no clip).
- `:268` — the same delta check on each moved controller point, unchanged.

The contract the check exists for is `Note::endPos()` at `include/Note.h:344-348`
(`return pos() + l;` — an `int` add), and `Clip::endPosition()` at `include/Clip.h:130-134`
(the same `int` sum, which the join used to feed `changeLength`).

The fix is commit `ea213c3bfd` ("fix(review-d589f2288): join preflights moved note ends and the
joined clip end"), and it is an ancestor of this branch's HEAD:

```
$ git merge-base --is-ancestor ea213c3bfd HEAD; echo ANCESTOR_EXIT=$?
ANCESTOR_EXIT=0
```

`git log -- src/core/ControlCommandsClipArrange.cpp` lists `ea213c3bfd` as the newest commit
touching the file, and `git diff ea213c3bfd HEAD -- src/core/ControlCommandsClipArrange.cpp`
is empty (0 lines), so HEAD carries exactly that version.

## The regression test already exists — and it catches this bug

`tests/src/core/ClipJoinRippleTest.cpp:253` `joiningRefusesANoteEndPastTheLargestTick`:
first clip at 0, later clip at 192 with a note at `tick_t::max()-200`, length 12. The join moves
it by 192 → start `top-8` (representable), end `top+4` (not). The test asserts the join is refused
with `ControlErrorKind::Refused`, `journal->undoDepth()` unchanged, both clips and both notes
untouched at their original ticks.

I proved it still catches the bug by reverting only the product hunk of `ea213c3bfd`, rebuilding
and running it: it fails. With the hunk restored: it passes.

## Commands and EXIT codes (all run in this session)

Worktree: `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p12-13`
Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-13.r1/logs`

| step | command | EXIT | log |
|---|---|---|---|
| baseline build | `cmake --build build --target ClipJoinRippleTest -j4` | 0 | `build-1.log` |
| baseline test | `cd build/tests && ctest -R ClipJoinRippleTest --output-on-failure` | 0 | `test-1.log` (1/1 passed) |
| RED: revert the product hunk | `git show ea213c3bfd -- src/core/ControlCommandsClipArrange.cpp > logs/fix.patch` then `git apply -R logs/fix.patch` | 0 (`SHOW_EXIT=0`, `APPLY_REVERSE_EXIT=0`) | `fix.patch` |
| RED build | `cmake --build build --target ClipJoinRippleTest -j4` | 0 | `build-2.log` |
| RED test | `cd build/tests && ctest -R ClipJoinRippleTest --output-on-failure` | **8** | `test-2.log` |
| GREEN: restore | `git apply logs/fix.patch` | 0 (`APPLY_EXIT=0`) | — |
| GREEN build | `cmake --build build --target ClipJoinRippleTest zene -j4` | 0 | `build-3.log` |
| GREEN test | `cd build/tests && ctest -R 'ClipJoinRippleTest\|ClipArrange' --output-on-failure` | 0 | `test-3.log` (1/1 passed) |

The RED run's failure line, quoted from `test-2.log`:

```
FAIL!  : ClipJoinRippleTest::joiningRefusesANoteEndPastTheLargestTick() '!joined.ok' returned FALSE. ()
   Loc: [../../tests/src/core/ClipJoinRippleTest.cpp(265)]
Totals: 16 passed, 1 failed, 0 skipped, 0 blacklisted, 541ms
```

That is the reported defect exactly: with the end check removed the join **succeeds** and stores
the wrapped note. Only that one test changes verdict between the two runs (`ClipJoinRippleTest`
is the whole `-R` family here; `ctest -R 'ClipJoinRippleTest|ClipArrange'` runs the same 1 test).

After GREEN, `git status --short` is empty (`APPLY_EXIT=0` printed no modified paths), so the
branch is back at HEAD `23cd3568d9` for product code.

## Gates

`python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` **cannot run in this
lane** — it dies before printing its table, in both environments this session offers:

```
$ python3 .../feature_check.py <worktree>                      # EXIT=1   (logs/gate-1.log)
bunny-guard: 'git -C .../qwen/gate-baselines/tree checkout -q --detach 23cd3568d9...' is not
allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12).
CalledProcessError: ... returned non-zero exit status 97.

$ env PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin python3 .../feature_check.py <worktree>
                                                                # EXIT=1   (logs/gate-2.log)
OSError: [Errno 30] Read-only file system:
  '/home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/23cd3568d9...-complexity.log'
```

The whole `qwen` package (including `gate-baselines/`) is on a read-only mount in this session
(`touch .../qwen/gate-baselines/.writetest` → `Read-only file system`, `ls` of the expected
`23cd3568d9....json` → `No such file or directory`), and no cache entry exists for this branch's
base, so `base_listings()` has to write and cannot. Other lanes hit the same wall today
(`runs/5408.r1/logs/gates-1.log`, `runs/new-p14-195.r2/logs/gates-1.log` carry the identical
guard traceback).

I did **not** touch the gate, its limits or its cache. Instead I ran the same eight gate commands
in the worktree with `feature_check.py`'s own row rules (`feature_check.py:74-88`), and computed
the base listing the only way this environment allows: `git archive 23cd3568d9 | tar -x` into this
run's scratch (`tmp/base-tree`, 303 MB, no write to the gate package, no branch switch) and the
two ratchet gates run there (`gate-base-complexity.log`, `gate-base-file-length.log`).
Table (`logs/gate_table.py` → `logs/gate-3.log`, EXIT=0):

```
gate table kads-new-p12-13 (base 23cd3568d: committed+uncommitted changes, 0 files)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files (gate exit 2, 0 base items)
  PASS  file-length             no new item in your files (gate exit 0, 0 base items)
RESULT: PASS
```

`complexity` exits 2 here because `lizard` is not installed (`gate-base-complexity.log:
"complexity-gate: lizard is not installed"`), on the base tree and in the worktree alike, so both
listings are empty and the comparison is like for like; this change set touches no code file.

## Self-check

**? Each new test FAILS with your product change reverted (reverse the non-test hunks, rebuild,
run: exit code?), then PASSES restored.**
No new test was added: the branch already carries the regression from `ea213c3bfd`. I verified it
still proves the bug — reverted product hunk (`git apply -R logs/fix.patch`, EXIT=0), rebuilt
(`build-2.log` EXIT=0), ran: **EXIT=8**, `ClipJoinRippleTest::joiningRefusesANoteEndPastTheLargestTick()
'!joined.ok' returned FALSE` at `ClipJoinRippleTest.cpp(265)`. Restored (`git apply logs/fix.patch`,
EXIT=0), rebuilt (`build-3.log` EXIT=0), ran: **EXIT=0**. Adding a second test for the same line
would duplicate the existing assertion, and the brief forbids unnecessary extras.

**? The test is deterministic: no wall-clock timing, sleeps or races.**
It uses no timing at all: fixed clip positions (0 and 192), a fixed note (`tick_t::max()-200`,
length 12), the value-driven `clip.join` command through `ControlRegistry`, and asserts on
`ProjectJournal::undoDepth()` and the notes' stored ticks. No sleeps, no threads, no timestamps.

**? The fix is at the cause and complete: every caller and sibling checked.**
- Caller of `joinedContentFits`: one — `joinClips` (`:307`), and `clip.join` has one registration
  (`registerClipArrangeCommands`). No other path into the preflight.
- Siblings in the same file that write a narrowed note tick: `scaleFits` (`:129-142`) already
  checks start **and** end (`:139 if (!fitsTick(pos) || !fitsTick(pos + length))`), and
  `scaleFilters`' controller guard (`:117`) matches `joinedContentFits`' point check (`:268`). The
  two preflights are consistent.
- `clip.consolidate` (`src/core/ControlCommandsConsolidate.cpp`) does not move notes — it renders
  sample-track clips — so it is not a sibling of this hazard.
- The stored value is the checked one: `joinClips` copies the note (`Note moved = *note;`), sets
  only the position, and `MidiClip::rearrangeAllNotes()` (`src/tracks/MidiClip.cpp:266-270`) only
  sorts, so `moved + length` is exactly the `Note::endPos()` the project will read.

**? No collateral damage: old projects load as before; the check does not reject legitimate callers.**
The check refuses only joins whose moved note end would exceed `tick_t::max()` — a value that
cannot be stored (`Note::endPos()` would wrap, `include/Note.h:344-348`). Everything at or below
that tick is accepted, including the existing green cases in the same test file
(`joiningFromANonZeroOriginKeepsEveryNoteAtItsSongPosition`, `joiningGluesTheNotesIntoTheFirstClip`)
and the whole file passes (EXIT=0). No file format, no default, no load path changed; nothing in
this cluster changes product code at all.

**? If your verdict is ALREADY-FIXED: the code (file:line) that shows it.**
`src/core/ControlCommandsClipArrange.cpp:262` (start **and** end), `:253-254` and `:271-273`
(clip ends), with the contract at `include/Note.h:344-348`; fix commit `ea213c3bfd` is an ancestor
of HEAD (`git merge-base --is-ancestor ea213c3bfd HEAD` → EXIT=0).

## Pre-submit check

`python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p12-13`
(`logs/submit-1.log`, EXIT=1):

```
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p12-13.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  FAIL  gates (feature_check.py)
```

The one FAIL is the `feature_check.py` crash described above, not a gate row: it happens before
any gate runs (git shim exit 97, then `[Errno 30] Read-only file system` on the gate's own cache),
and every gate command passes when run directly (`logs/gate-4.log`, EXIT=0). A lane cannot make
that row green: the `qwen` package is read-only, and no cache entry exists for base `23cd3568d9`.

Re-run against the committed tree (`cf579e03d1`): `logs/gate-5.log` EXIT=0, same eight PASS rows;
`logs/submit-2.log` EXIT=1, same single FAIL on `gates (feature_check.py)`.

## Other findings

1. `feature_check.py` cannot run in a lane today: its `gate-baselines/` cache is on a read-only
   mount, the lane's git shim denies the `checkout --detach` it needs for a cold base, and no cache
   entry exists for base `23cd3568d9`. Affects every lane (`runs/5408.r1`, `runs/new-p14-195.r2`).
   Fix belongs to the harness (pre-warm the cache for the train tip, or write `<base>.json` from
   the loop), not to a bug lane.
2. `lizard` is not installed, so `complexity-gate.sh --check` exits 2 everywhere here.
3. Untouched, same overflow family, **not** this finding: `clip.repeat`
   (`src/core/ControlCommandsClipArrange.cpp:70`) seeds its next copy from
   `ref.clip->endPosition()`, an `int` sum of clip start and length (`include/Clip.h:130-134`);
   a clip near the top tick can wrap there. No preflight exists for it.
