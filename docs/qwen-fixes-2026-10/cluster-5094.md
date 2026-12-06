FIXED

# Cluster 5094 — session revisions crossed a signed wire boundary

## Verdict

REAL, and fixed. The zene-link-style announcement is JSON over UDP. Its revision
field — the counter that orders tempo declarations — was written through a signed
`int` and read back with `QJsonValue::toInt()`, then clamped with
`std::max(0, ...)`, while the model's counter is a `quint32`
(`include/LinkSync.h:115`). A peer could therefore make the next local
declaration land past 2^31-1, where the encoder wrapped it to a negative number
and every reader turned that into revision **0**: the declaring instance held the
newest revision and its peers the oldest. The finding named
`src/core/LinkSyncWire.cpp:113`; the encode line is now `:123` at the base commit
`8e48d6bd3` (line numbers have moved).

Evidence at base `8e48d6bd3`:

| where | what it does |
| --- | --- |
| `src/core/LinkSyncWire.cpp:123` | `object.insert("revision", static_cast<int>(packet.revision));` — a `quint32` narrowed to a signed 32-bit field |
| `src/core/LinkSyncWire.cpp:87-88` | `parsed.revision = static_cast<quint32>(std::max(0, object.value("revision").toInt(0)));` — a negative representation becomes **0**, a real and older revision |
| `src/core/LinkSync.cpp:284` | `m_revision = highestSeenRevision() + 1;` — adopts a peer's `2147483647` and declares `2147483648` |
| `src/core/ControlCommandsLink.cpp:64`, `:149` | the same narrowing on the report surface (`peer.revision`, `report.revision`) |

The trigger the finding describes is reachable in two steps: `observePacket()` of
a packet with revision `2147483647` is accepted (`adoptionIsNewer`, LinkSync.cpp:344),
then any local tempo change takes `highestSeenRevision() + 1 = 2147483648`, which
the encoder could not represent.

## The fix (three files, cause and its two projections)

1. `src/core/LinkSyncWire.cpp`
   - Encode: the revision is now a JSON number from the `quint32` itself
     (`:150`), so the whole range travels exactly (a `quint32` is far below
     2^53, the first double that cannot hold every integer).
   - Decode: `readIdAndRevision()` (`:88`) reads the field as a number and
     **refuses** a value the model cannot order — negative, fractional, or above
     `UINT32_MAX` — instead of clamping it to 0 (`:93`). An absent field stays
     the model's documented default, revision 0; a present but unreadable field
     makes the announcement unusable, the same rule the other fields follow
     (`readPacketFields`, `:124`).
   - The reader is a helper rather than three more `&&` terms inside
     `readPacketFields`, which keeps that function's CCN at 10 (the complexity
     ratchet's target — it sat exactly on it).
2. `src/core/LinkSync.cpp:84, :297` — `nextRevision()` saturates at
   `UINT32_MAX` instead of wrapping to 0. Without it, a peer at the top of the
   range would make the next local declaration revision 0 — the same
   "peers disagree about order" symptom at the other end of the field. At the cap
   the designed `(revision, owner)` total order (`adoptionIsNewer`) decides, as it
   already does for any same-revision pair.
3. `src/core/ControlCommandsLink.cpp:66, :151` — `link.get_state` reports both
   revisions as the same numbers. Qt stores every JSON number as a double, so for
   everything the old field could carry this is the same JSON it always wrote; for
   values past 2^31 it is the revision instead of a negative number.

Wire compatibility: the field is still an integral JSON number, so an older peer
reading it with `toInt()` reads exactly what it always read below 2^31 (the test
asserts that read path explicitly).

## Regression tests

New binary `LinkRevisionRangeTest` (`tests/src/core/LinkRevisionRangeTest.cpp`,
registered in `tests/CMakeLists.txt`, `tests/fork-sources.txt` and
`tests/all-sources.txt` in the same commit). It is a companion to
`ControlLinkCommandsTest` because the cases took that file past the file-length
ratchet (Gate 7, 500 code lines) — the split the train itself used for
`ExportWavDitherInterleavedTest`.

- `revisionsCrossTheSignedBoundaryIntact` (`:189`) — the finding's own scenario:
  a peer declares `2147483647`, the local declaration is `2147483648`, a peer
  reads it back at `2147483648` (newer than what the session held), and
  `link.get_state` reports the session and peer revisions at their real values.
- `theRevisionFieldCarriesTheWholeRangeAndRefusesTheRest` (`:230`) — round trips
  `0, 7, 2^31-1, 2^31, 2^32-1`; `-1`, `1.5` and `2^32` are refused rather than
  clamped; revision 7 still reads through `toInt()`, the old reader's path.
- `theRevisionCounterDoesNotWrapAtTheTopOfTheRange` (`:267`) — a peer at
  `4294967295` followed by a local declaration stays at `4294967295`, not 0, and
  the tempo change still applies.

No skip was added (`QSKIP`/`QEXPECT_FAIL` are not used); the binary has 5 passing
cases. Determinism: no sleeps, no timers, no sockets; packets are built and
observed in-process (`packetFrom`, `observe`) and every assertion is on model
state — revision numbers, tempo, the encoded bytes — never on elapsed time.

## Commands and exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/5094.r1/logs`.
`WT` = `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-5094`,
`LOG` = the log folder.

### Red — the three tests fail with the product change reverted

```
cd $WT && git diff -- src/core/LinkSyncWire.cpp src/core/LinkSync.cpp src/core/ControlCommandsLink.cpp > $LOG/fix.patch
    EXIT 0   (DIFF_EXIT=0)
cd $WT && git apply -R $LOG/fix.patch
    EXIT 0   (REVERT_EXIT=0)
cmake --build $WT/build --target zene LinkRevisionRangeTest -- -j4 > $LOG/build-14-reverted.log 2>&1
    EXIT 0   (BUILD_REVERTED_EXIT=0)
cd $WT/build/tests && ctest -R LinkRevisionRangeTest --output-on-failure > $LOG/test-14-reverted.log 2>&1
    EXIT 8   (RED_EXIT=8 -> test-14-reverted.log)
```

`test-14-reverted.log` — `Totals: 2 passed, 3 failed`:

```
FAIL!  : LinkRevisionRangeTest::revisionsCrossTheSignedBoundaryIntact()
   Actual   (peerView.revision): 0      Expected (declared): 2147483648   [LinkRevisionRangeTest.cpp(212)]
FAIL!  : LinkRevisionRangeTest::theRevisionFieldCarriesTheWholeRangeAndRefusesTheRest()
   Actual   (decoded): 0                Expected (revision): 2147483648   [LinkRevisionRangeTest.cpp(238)]
FAIL!  : LinkRevisionRangeTest::theRevisionCounterDoesNotWrapAtTheTopOfTheRange()
   Actual   (published.revision): 0     Expected (4294967295u): 4294967295 [LinkRevisionRangeTest.cpp(281)]
```

### Green — the same tests pass with the fix restored

```
cd $WT && git apply $LOG/fix.patch
    EXIT 0   (REAPPLY_EXIT=0)
cmake --build $WT/build --target zene LinkRevisionRangeTest -- -j4 > $LOG/build-15-restored.log 2>&1
    EXIT 0   (BUILD_RESTORED_EXIT=0)
cd $WT/build/tests && ctest -R "LinkRevisionRangeTest|ControlLinkCommandsTest" -V > $LOG/test-15-green.log 2>&1
    EXIT 0   (GREEN_EXIT=0 -> test-15-green.log)
```

`test-15-green.log`: `LinkRevisionRangeTest` `Totals: 5 passed, 0 failed`;
`ControlLinkCommandsTest` `Totals: 16 passed, 0 failed, 1 skipped` (the skip is
that file's pre-existing `enablingJoinsAndDisablingLeaves`, unchanged).

### Each hunk is load-bearing (report surface reverted, wire and counter fixed)

```
cd $WT && git diff -- src/core/ControlCommandsLink.cpp > $LOG/report-only.patch   EXIT 0
cd $WT && git apply -R $LOG/report-only.patch                                     EXIT 0
cmake --build $WT/build --target ControlLinkCommandsTest -- -j4 > $LOG/build-6-report-reverted.log 2>&1   EXIT 0
cd $WT/build/tests && ctest -R ControlLinkCommandsTest --output-on-failure > $LOG/test-6-report-reverted.log 2>&1   EXIT 8
cd $WT && git apply $LOG/report-only.patch                                        EXIT 0
cmake --build $WT/build --target zene ControlLinkCommandsTest -- -j4 > $LOG/build-7-green.log 2>&1         EXIT 0
cd $WT/build/tests && ctest -R ControlLinkCommandsTest -V > $LOG/test-7-green-verbose.log 2>&1            EXIT 0
```

`test-6-report-reverted.log` fails on both narrowed projections:
`peerRevisionNumber("peer-above")` was `-2147483647` instead of `2147483649`
(the peer row) and `revisionNumber(state())` was `-1` instead of `4294967295`
(the session revision). Restored: 19 passed, 0 failed (`test-7-green-verbose.log`).

### Neighbours and family

```
cd $WT/build/tests && ctest -R "ControlLinkCommandsTest|LinkPhaseLockTest|ControlResultSchemaTest" --output-on-failure > $LOG/test-11-siblings.log 2>&1
    EXIT 0   (3/3 passed)
```

`ctest -R "Link|ResultSchema"` (`test-10-family.log`, EXIT 8) listed the family;
the binaries not built in this tree report "Not Run" (build only `zene`, the
library and the named tests here) and `ControlLinkSync`/`ControlLinkInterop`
reported **Skipped** (ctest return code 77): this host cannot start multicast, the
same environment limit those tests declare. So the two-instance socket proof was
not exercised on this box; the byte path is covered by the codec cases above.

### Gates

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $WT > $LOG/gates-3.log 2>&1
    EXIT 0
```

```
feature-check kads-5094 (base 8e48d6bd3, 7 changed files; logs in .../build/feature-check)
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

The two earlier runs are part of the record: `gates-1.log` (EXIT 1) failed
`file-length` — the new cases took `tests/src/core/ControlLinkCommandsTest.cpp` to
572 code lines — which is why they moved to the companion binary; `gates-2.log`
(EXIT 1) failed `fork-sources` and `all-sources-reproduce` because both manifests
are derived from `git ls-files` and the new file was not yet tracked (staging it
is the fix, never hand-editing the derived list).

## Self-check

**ASK — the regression test FAILS with the product change reverted and PASSES with
it (exit codes).** Reverted: `git apply -R fix.patch` (EXIT 0), build EXIT 0,
`ctest -R LinkRevisionRangeTest` **EXIT 8**, `Totals: 2 passed, 3 failed`, each
failure quoted above. Restored: `git apply fix.patch` (EXIT 0), build EXIT 0,
`ctest -R "LinkRevisionRangeTest|ControlLinkCommandsTest"` **EXIT 0**. Evidence:
`test-14-reverted.log`, `test-15-green.log`.

**ASK — the test is deterministic: no wall-clock timing, sleeps or races.** The
test binary opens no socket and starts no timer; it calls the model directly.
Packets are built by `packetFrom()` and handed to `observePacket()` with a
received stamp taken at the call site, exactly as the shared fixture already does,
so the transit interval is sub-millisecond and is not asserted anywhere. Every
assertion is a function of written values: revision numbers, `session_tempo`, and
the bytes `encodePacket()` produces. The test file's own header states this.

**ASK — the fix is at the cause and complete: every caller and sibling checked.**
Callers of the changed code: `encodePacket` is reached from `publish()`
(`LinkSync.cpp:515`) with `buildPacket()`; `decodePacket` from `handleDatagram()`
(`LinkSync.cpp:404`); `report()`/`modelReport()` from `linkStateJson()` and
`peerJson()`. All three now agree on the field's type. Siblings checked: the
report's two revision fields (fixed), `link.get_state`'s callers (all setters
return the same payload), `LinkPeerView::revision` and `LinkSessionReport::revision`
(`include/LinkSync.h:131,152`, both `quint32`), and `highestSeenRevision()`
(`LinkSync.cpp:462`), which is the only reader of the counter that feeds the
declaration. Nothing else in the tree reads the wire's `revision` key (a search
for `"revision"` in `src/core` finds these four sites plus the unrelated
`ProjectRevisions.cpp`, which is a different feature). Behaviour outside the bug
is unchanged: an absent revision field is still 0, a valid small revision is
still the same JSON, and the tempo/peer logic is untouched.

**ASK — no collateral damage; added checks do not hit legitimate callers.** The
only new refusal is for a revision that is negative, fractional or above
`UINT32_MAX`; nothing in this model produces such a value (`m_revision` is a
`quint32`, peers encode `quint32`). The revision is not persisted anywhere — it
lives only on the wire and in `link.get_state` — so old projects load exactly as
before (no save/load path names it). Existing coverage stays green:
`ControlLinkCommandsTest` (16 passed; its packet round trip, foreign-producer
refusals, revision order and A16 undo rows all unchanged), `ControlResultSchemaTest`
and `LinkPhaseLockTest` (3/3, `test-11-siblings.log`), and the complexity and
file-length ratchets are untouched (`gates-3.log`).

**ASK — ALREADY-FIXED / FALSE-POSITIVE code reference.** Not applicable: the
verdict is FIXED.

**ASK — sibling commands in the command file changed (`ControlCommandsLink.cpp`).**
`link.get_state` — fixed: `session_revision` and each peer's `revision` are the
model's numbers, not narrowed to `int`. `link.set_enabled`, `link.set_quantum`,
`link.set_start_stop_sync`, `link.set_session_tempo` — they return that same
`linkStateJson()` payload as their result, so they inherit the corrected numbers;
none of them reads or writes a revision itself. `link.audio_get_state` /
`link.audio_set_enabled` live in `ControlCommandsLinkAudio.cpp` (not changed) and
report the audio follower's counters, not revisions. No command was added, and
`link.set_session_tempo`'s reversibility row and recorded inverse are untouched.

**Realtime.** None of the changed code runs on the audio thread: the facade and
both wire projections are UI-thread only (`include/LinkSync.h:21-24`). The diff
adds no allocation, lock, wait, I/O or logging to any process/render path.

**Undo.** No control command was added and no recorded step changed; the fixture's
`theGroupIsReversibleThroughTheRecordedStep` still passes (16 passed in
`test-15-green.log`).

## Other findings

- `ControlLinkCommandsTest::enablingJoinsAndDisablingLeaves` skips on this host
  ("this platform cannot carry announcements", `test-7-green-verbose.log`) and
  `ControlLinkSync` skips for the same reason (`test-10-family.log`, ctest 77):
  multicast is unavailable here, so the two-instance socket proof could not run.
  Pre-existing, not caused by this change.
- `tests/file-length-baseline.tsv` and the complexity baseline are untouched; the
  new test file is 307 lines. The companion split is the same remedy the train's
  tip commit used for the interleaved-WAV dither test.
- Follow-up worth considering (not done here, out of scope): a single helper for
  "a `quint32` as a JSON number" used by the wire and the report would have made
  this class of narrowing impossible to repeat; there are three sites now and a
  fourth would be the point to extract it.
