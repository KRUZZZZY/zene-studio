ALREADY-FIXED

# Cluster 5651 - MIDI clip export writes invalid long delta times

## Evidence
The finding (five-byte delta from `putVarLen`) was fixed before this branch by commit `1064e85d26`
("a MIDI delta time of five bytes was written; SMF allows four (cluster 5651)"), which is an ancestor of HEAD
(`git merge-base --is-ancestor 1064e85d26 HEAD` printed ANCESTOR).

Current code, `src/core/ControlCommandsLibraryClips.cpp`:
- `:88` `constexpr quint32 MaxVarLen = 0x0FFFFFFF;`
- `:91-107` `putVarLen` returns false, appending nothing, when `value > MaxVarLen` (`:93`); `groups[4]` holds at most four groups.
- `:156-161` `smfOf` returns empty and sets `failedTick` when a delta does not fit.
- `:196-202` `writeClip` turns that into a refusal; nothing is written (the save is an atomic write, refused before it).
- Other `putVarLen` callers (`:150`, `:166`) pass the constant 0, which always fits. There are no other callers (fff grep `putVarLen`).

Regression test already present: `tests/src/core/LibraryBrowserTest.cpp:228`
`aNoteNearTheTopOfTheRangeIsRefusedOrWrittenExactly`: a note at tick 2^28 (first delta one past four bytes) is Refused with
"tick 268435456" in the message and no file; a note at 0x0FFFFFFF is written, and the test's decoder reads at most four
bytes and fails on a fifth continuation byte.

## Commands
```
cmake --build build --target LibraryBrowserTest -j4 > logs/build-1.log 2>&1     EXIT=0
cd build/tests && ctest -R LibraryBrowserTest --output-on-failure > logs/test-1.log 2>&1     EXIT=0
```
test-1.log: `Test #393: LibraryBrowserTest ... Passed`, `100% tests passed out of 1`.

Not verified this session: that the test is red without the fix. The fix commit message states red 8 / green 0; I did not
re-run the reverse-apply because no product change is made here.

## Other findings
None.

## Self-check
- Verdict backed by code (file:line above) and a green run of the covering test this session.
- No product code or test changed; no skips added; no new functions; no control commands added.

Delegation: Haiku built LibraryBrowserTest and ran its ctest (both EXIT=0); I read the logs and the code myself.
- Red without the fix / green with it: no fix made here. Green EXIT=0 seen this session; the red (8 failures pre-fix) is claimed only by commit 1064e85d26's message and is unverified by me.
- Determinism: the test uses fixed tick values (2^28, 2^28-1, INT32_MAX) and a temp dir; no timing, sleeps or threads.
- Cause and completeness: the only encoder is `putVarLen` (`ControlCommandsLibraryClips.cpp:91`); all four call sites checked (`:150`, `:156`, `:166`; definition `:91`). The delta of the first event is from tick 0, covered by the test.
- Collateral: no change in this session. The existing cap rejects only deltas an SMF cannot hold; nothing else calls it.
- ALREADY-FIXED evidence: `src/core/ControlCommandsLibraryClips.cpp:88,93,156,196`, commit 1064e85d26 (ancestor of HEAD).
