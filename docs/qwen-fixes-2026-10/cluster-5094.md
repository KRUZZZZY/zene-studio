FIXED

# Cluster 5094 — session revisions crossed a signed wire boundary

## Verdict

REAL, and fixed. Round 1 fixed the signed boundary the finding names. Round 2
replaces that round's saturated counter — which the review showed could not
preserve the session order — with one rule: **a declaration is published only if
it is strictly newer than the one the session holds; otherwise it is refused, not
applied.** The revision counter no longer wraps, no longer saturates into an
unpublishable value, and both sides of the wire are tested for it.

Base evidence (`8e48d6bd3`; the finding's line 113 has moved):

| where | what it did |
| --- | --- |
| `src/core/LinkSyncWire.cpp:123` | `object.insert("revision", static_cast<int>(packet.revision));` — a `quint32` narrowed to a signed 32-bit field |
| `src/core/LinkSyncWire.cpp:87-88` | `parsed.revision = static_cast<quint32>(std::max(0, ....toInt(0)));` — a negative representation became **0**, a real and older revision |
| `src/core/LinkSync.cpp:284` | `m_revision = highestSeenRevision() + 1;` — adopts a peer's `2147483647` and declares `2147483648` |
| `src/core/ControlCommandsLink.cpp:64`, `:149` at base | the same narrowing on the report surface (`peer.revision`, `report.revision`) |

Round 2's defect (present in round 1's commit, found by the review): the counter
saturated at `UINT32_MAX` (`LinkSync.cpp:297`) while `adoptionIsNewer()`
(`LinkSync.cpp:377`) rejects an equal `(revision, owner)` pair. A declaration at
the top was therefore applied here and rejected by every peer: successive
declarations by one owner were not newer, and a declaration by an owner sorting
below the current one lost immediately. Peers then kept different tempos.

## The fix

1. **The wire carries the whole range** (`src/core/LinkSyncWire.cpp`, round 1):
   the revision is a JSON number from the `quint32` itself (`:150`), exact below
   2^53 and byte-identical below 2^31, so an old peer's `toInt()` read is
   unchanged. `readIdAndRevision()` (`:88`) reads it back and **refuses** a
   negative, fractional or above-`UINT32_MAX` value instead of clamping it to 0
   (`:93`, `:124`); an absent field is still the documented default, revision 0.
2. **The order at the top of the range** (`src/core/LinkSync.cpp`,
   round 2): `sessionTempoIsDeclarable()` (`:278`) answers whether a declaration
   by this instance would be strictly newer — always below the top, and at the
   top only when this instance's owner id sorts above the current declaration's,
   which can happen once. `declareTempo()` (`:291`) refuses when it cannot:
   nothing is rebased, no revision or owner changes, and the engine is left on
   the session's tempo (`:301-310`). So a plain `transport.set_tempo` at the top
   is put back on the next service tick instead of playing a tempo no peer can
   adopt, and `m_revision = highest + 1` can no longer overflow.
3. **The command says so** (`src/core/ControlCommandsLink.cpp:516-525`):
   `link.set_session_tempo` refuses with `ControlErrorKind::Refused` and a reason
   naming the revision and the tempo that stays — before `addUndoStep`, so no
   undo step is recorded for a change that did not happen.
4. **The report surface** (`src/core/ControlCommandsLink.cpp:68`, `:153`,
   round 1): `link.get_state` reports the session and peer revisions as the same
   numbers, not narrowed to `int`.

## Regression tests

`tests/src/core/LinkRevisionRangeTest.cpp` — its own binary (the cases take
`ControlLinkCommandsTest` past the file-length ratchet: 471 lines, gate green).

| case | line | what it pins |
| --- | --- | --- |
| `revisionsCrossTheSignedBoundaryIntact` | 250 | a peer's `2147483647`, the local `2147483648` read back off the wire, and both report projections |
| `theRevisionFieldCarriesTheWholeRangeAndRefusesTheRest` | 291 | round trips `0, 7, 2^31-1, 2^31, 2^32-1`; refuses `-1`, `1.5`, `2^32`; an old peer's `toInt()` still reads 7 |
| `aDeclarationBelowTheFrozenOwnerIsNotApplied` | 329 | sender: the current owner sorts above ours, so the command refuses (typed) and the model applies nothing — tempo, revision, owner, engine and the would-be packet all unchanged |
| `aDeclarationAboveTheFrozenOwnerPublishesOnce` | 370 | sender: at the top an owner that sorts above still publishes (takeover), and the **next** declaration by the same owner is refused |
| `aLocalTempoChangeAtTheTopIsPutBack` | 402 | sender, user path: `transport.set_tempo` at the top is put back by the tick's own local-tempo poll (driven alone through the test seam), and the next tick does not retry |
| `aSecondDeclarationByTheSameOwnerAtTheTopIsIgnored` | 430 | **receiver**: two announcements from one owner at the top carry the same `(revision, owner)`, so the second is not adopted and the adopted tempo stays |
| `aDeclarationBelowTheAdoptedOwnerAtTheTopIsIgnored` | 451 | **receiver**: a later declaration whose owner sorts below the adopted one is not adopted |

The two receiver cases go through `encodePacket`/`decodePacket` as well as the
model, so they are not vacuous: against the whole branch's product reverted they
fail too (see the negative controls below). Determinism: no sleeps, no timers, no
sockets — packets are built in-process, the timestamp is the call-site
`monotonicMicros()`, and every assertion is on revision/tempo/owner state.

## Commands and exit codes

`WT` = the worktree, `LOG` = `/home/kruzzzzy/.config/kads/zene/state/runs/5094.r2/logs`.

### RED — the three sender-side cases fail without round 2's rule

```
cmake --build $WT/build --target LinkRevisionRangeTest -- -j4 > $LOG/build-1-red.log 2>&1        EXIT 0
cd $WT/build/tests && ctest -R LinkRevisionRangeTest --output-on-failure > $LOG/test-1-red.log 2>&1   EXIT 8
```

`test-1-red.log`, `Totals: 6 passed, 3 failed`:

```
aDeclarationBelowTheFrozenOwnerIsNotApplied   refused.ok 1 != false                [LinkRevisionRangeTest.cpp(343)]
aDeclarationAboveTheFrozenOwnerPublishesOnce  session tempo 155 != 140             [LinkRevisionRangeTest.cpp(391)]
aLocalTempoChangeAtTheTopIsPutBack            engineTempo() 150 != 126             [LinkRevisionRangeTest.cpp(416)]
```

### GREEN — the same binary with the fix

```
cmake --build $WT/build --target zene LinkRevisionRangeTest ControlLinkCommandsTest -- -j4 > $LOG/build-2-green.log 2>&1   EXIT 0
cd $WT/build/tests && ctest -R "LinkRevisionRangeTest|ControlLinkCommandsTest" --output-on-failure > $LOG/test-2-green.log 2>&1   EXIT 0
cmake --build $WT/build --target LinkPhaseLockTest ControlResultSchemaTest -- -j4 > $LOG/build-3-siblings.log 2>&1        EXIT 0
cd $WT/build/tests && ctest -R "LinkRevisionRangeTest|ControlLinkCommandsTest|LinkPhaseLockTest|ControlResultSchemaTest" -V > $LOG/test-3-green-verbose.log 2>&1   EXIT 0
```

`test-3-green-verbose.log`: `LinkRevisionRangeTest` 9 passed; `ControlLinkCommandsTest`
16 passed, 1 skipped (its pre-existing `enablingJoinsAndDisablingLeaves`);
`ControlResultSchemaTest` 9 passed; `LinkPhaseLockTest` 18 passed.

### Negative control A — round 2's product hunks reverted only

```
cd $WT && git diff -- include/LinkSync.h src/core/LinkSyncWire.cpp src/core/LinkSync.cpp src/core/ControlCommandsLink.cpp > $LOG/fix.patch   EXIT 0
cd $WT && git apply -R $LOG/fix.patch                                                    EXIT 0
cmake --build $WT/build --target zene LinkRevisionRangeTest -- -j4 > $LOG/build-4-reverted.log 2>&1   EXIT 0
cd $WT/build/tests && ctest -R LinkRevisionRangeTest --output-on-failure > $LOG/test-4-reverted.log 2>&1   EXIT 8 (6 passed, 3 failed)
cd $WT && git apply $LOG/fix.patch                                                       EXIT 0
cmake --build $WT/build --target zene LinkRevisionRangeTest -- -j4 > $LOG/build-5-restored.log 2>&1  EXIT 0
cd $WT/build/tests && ctest -R LinkRevisionRangeTest --output-on-failure > $LOG/test-5-green.log 2>&1    EXIT 0
```

### Negative control B — every product change since the base (`8e48d6bd3`) reverted

This is the whole branch (round 1 + round 2), so it exercises the signed-boundary
cases and the two receiver cases as well:

```
cd $WT && git diff 8e48d6bd3 -- include/LinkSync.h src/core/LinkSyncWire.cpp src/core/LinkSync.cpp src/core/ControlCommandsLink.cpp > $LOG/fix.patch   EXIT 0
cd $WT && git apply -R $LOG/fix.patch                                                    EXIT 0
cmake --build $WT/build --target zene LinkRevisionRangeTest -- -j4 > $LOG/build-6-base-reverted.log 2>&1   EXIT 0
cd $WT/build/tests && ctest -R LinkRevisionRangeTest --output-on-failure > $LOG/test-6-base-reverted.log 2>&1   EXIT 8 (2 passed, 7 failed)
cd $WT && git apply $LOG/fix.patch                                                       EXIT 0
cmake --build $WT/build --target zene LinkRevisionRangeTest ControlLinkCommandsTest -- -j4 > $LOG/build-7-base-restored.log 2>&1   EXIT 0
cd $WT/build/tests && ctest -R "LinkRevisionRangeTest|ControlLinkCommandsTest" --output-on-failure > $LOG/test-7-green.log 2>&1   EXIT 0
```

`test-6-base-reverted.log` fails all seven contract cases, including
`aSecondDeclarationByTheSameOwnerAtTheTopIsIgnored` (session tempo 150, expected
126) and `aDeclarationBelowTheAdoptedOwnerAtTheTopIsIgnored` (150 vs 126): at the
base wire the top revision decodes as 0, so the receiver never sees the
declaration it is supposed to keep.

### Gates

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $WT > $LOG/gates-1.log 2>&1   EXIT 0
bash tests/file-length-gate.sh --check > $LOG/file-length-check.log 2>&1                              EXIT 0
```

```
feature-check kads-5094 (base 8e48d6bd3, 9 changed files; logs in .../build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

Round 1's own records (the signed boundary's first red/green and the per-hunk
report-surface experiment) are in `/home/kruzzzzy/.config/kads/zene/state/runs/5094.r1/logs`:
`test-14-reverted.log` (EXIT 8), `test-15-green.log` (EXIT 0), `test-6-report-reverted.log`
(EXIT 8, both narrowed report fields), `gates-3.log` (EXIT 0).

## Self-check

**Review point 1 — "revision exhaustion must preserve a consistent session order
or explicitly handle exhaustion without applying an unpublishable local tempo."**
Both, and one rule does it: `sessionTempoIsDeclarable()`
(`src/core/LinkSync.cpp:278`) is exactly "the declaration I would send is strictly
newer than the one the session holds" under the model's `(revision, owner)` order.
Below the top that is always true; at the top only an owner id above the current
declaration's still wins, and only once (afterwards the owner is this instance's
own id). Otherwise `declareTempo()` refuses (`:301`) and keeps the session's
tempo — including putting back a `transport.set_tempo` made by the user
(`aLocalTempoChangeAtTheTopIsPutBack`, red before the fix with 150 vs 126,
`test-1-red.log`/`test-4-reverted.log`; green in `test-5-green.log`). The command
refuses before recording an undo step (`ControlCommandsLink.cpp:516`), so no
unpublishable tempo is applied through any path.

**Review point 2 — "successive declarations by the same owner at the maximum."**
Sender: `aDeclarationAboveTheFrozenOwnerPublishesOnce` (`:370`) proves the first
declaration at the top still publishes when the owner outranks the current one and
the second is refused (red before the fix: session tempo 155 instead of 140).
Receiver: `aSecondDeclarationByTheSameOwnerAtTheTopIsIgnored` (`:430`) proves the
second announcement from one owner is not adopted and the adopted tempo stays
(through the wire codec; fails against the base wire, `test-6-base-reverted.log`).

**Review point 3 — "a later declaration whose owner sorts below the previous
owner."** Sender: `aDeclarationBelowTheFrozenOwnerIsNotApplied` (`:329`) — the
current owner is `peerId() + "-zz"`, so the command refuses (typed) and the model
applies nothing (tempo, revision, owner, engine tempo and the would-be packet
unchanged). Receiver: `aDeclarationBelowTheAdoptedOwnerAtTheTopIsIgnored`
(`:451`) — the lower owner's later declaration is not adopted.

**ASK — the regression test FAILS with the product change reverted and PASSES
with it (exit codes).** Round 2's hunks reverted: `git apply -R` EXIT 0, build
EXIT 0, `ctest -R LinkRevisionRangeTest` **EXIT 8** (3 failed). Restored: EXIT 0
build, **EXIT 0** test. Whole branch reverted: **EXIT 8** (7 failed), restored
**EXIT 0**. Evidence: `test-1-red.log`, `test-4-reverted.log`, `test-5-green.log`,
`test-6-base-reverted.log`, `test-7-green.log`.

**ASK — the test is deterministic: no wall-clock timing, sleeps or races.** The
binary opens no socket and starts no timer. Packets are built in-process and
observed with the call-site monotonic stamp, so the transit interval is
sub-millisecond and never asserted; the local-tempo path is driven by calling
`pollLocalTempo()` directly through the friend seam rather than waiting for a
tick. Every assertion is a function of revision, tempo and owner values.

**ASK — the fix is at the cause and complete.** The cause is "a declaration that
is not strictly newer than the session's must not be applied"; it lives once in
`sessionTempoIsDeclarable()` and is used by `declareTempo()` and by the command
handler, so the model and the surface cannot disagree. Callers checked:
`setSessionTempo` (public, the command's door), `pollLocalTempo` (the user's
tempo dial / `transport.set_tempo`), `setEnabled` (the join declaration),
`decodePacket`→`handleDatagram`→`observePacket`, `report()`→`link.get_state`, and
`highestSeenRevision()` (the only reader that feeds the declaration). Siblings:
the report's two revision fields and both peer/session projections now agree with
the wire (round 1). `nextRevision()` (round 1's saturating helper) is gone, so
there is no second rule to drift.

**ASK — no collateral damage; added checks do not hit legitimate callers.** The
new refusal only fires at the top of the revision range when this instance's owner
cannot outrank the current declaration — no other declaration is affected (every
call below the top still publishes; `ControlLinkCommandsTest`'s revision-order,
phase, refusal and A16 undo cases all pass: 16 passed). The wire still refuses
only values outside the field's type. The revision is not persisted (no save/load
path names it), so old projects load exactly as before. `ControlResultSchemaTest`
(9 passed) covers `link.get_state`'s result type after the number change.

**ASK — ALREADY-FIXED / FALSE-POSITIVE code reference.** Not applicable: FIXED.

**ASK — sibling commands in the command file changed (`ControlCommandsLink.cpp`).**
`link.get_state` — fixed (round 1): `session_revision` and every peer's `revision`
are the model's numbers. `link.set_session_tempo` — round 2: refuses with a typed
reason at the top of the range instead of returning success for a change that did
not reach anyone; below the top unchanged. `link.set_enabled`, `link.set_quantum`,
`link.set_start_stop_sync` — they return the same `linkStateJson()` payload, so
they inherit the corrected numbers, and none of them reads or writes a revision.
`link.audio_get_state` / `link.audio_set_enabled` live in
`ControlCommandsLinkAudio.cpp` (unchanged) and report the audio follower's
counters, not revisions. No command was added.

**Realtime.** None of the changed code runs on the audio thread: the facade and
both wire projections are UI-thread only (`include/LinkSync.h:21-24`). The diff
adds no allocation, lock, wait, I/O or logging to a process/render path.

**Undo.** No command was added. `link.set_session_tempo`'s recorded step is
unchanged and is recorded only after the refusal checks (`ControlCommandsLink.cpp:516`
runs before `addUndoStep`), so undo stays one honest step;
`theGroupIsReversibleThroughTheRecordedStep` still passes.

## Other findings

- `ControlLinkCommandsTest::enablingJoinsAndDisablingLeaves` skips on this host
  ("this platform cannot carry announcements") and `ControlLinkSync` skips with
  ctest's 77 for the same reason: multicast is unavailable here, so the
  two-instance socket proof cannot run. Pre-existing, not caused by this change.
- The round-1 log folder was not writable for independent runs; this round's
  `5094.r2/logs` is created world-writable (mode 777) so a reviewer can add logs.
- Follow-up worth considering (not done, out of scope): the "strictly newer than
  the session's declaration" rule would be easier to keep honest if the
  declaration comparison lived in one small `newerThan()` predicate used by both
  `adoptionIsNewer()` and `sessionTempoIsDeclarable()`; they agree today by
  construction, but a future edit to one could drift from the other.
