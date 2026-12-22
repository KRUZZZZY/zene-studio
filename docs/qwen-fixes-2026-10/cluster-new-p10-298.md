FIXED

## Verdict and evidence

REAL, now FIXED. Before the fix the only cap was a post-download slice:
`src/core/PortMappingUpnp.cpp` (pre-fix) read `reply->read(MaxDescriptionBytes)`
in `onDescription`, `onAdded` and `onExternalAddress` after `finished`, while
`fetchDescription()` and `soap()` attached no `readyRead` drain/count/abort, so
Qt could buffer the whole reply. The RED run below proves it behaviourally:
with a held-open oversized description the client waited for the 4 s transfer
timeout and reported a generic read error instead of aborting at the cap.

Fix (all in `src/core/PortMappingUpnp.cpp`, no header change):

- `src/core/PortMappingUpnp.cpp:45` — unchanged cap `MaxDescriptionBytes = 256 * 1024`.
- `src/core/PortMappingUpnp.cpp:70` `replyOversized()`, `:73` `appendBoundedChunk()`,
  `:86` `drainBoundedReply()`, `:99` `attachBoundedReply()`, `:107` `boundedBody()` —
  a `readyRead` drain reads 16 KiB chunks as they arrive into a bounded buffer
  (stored as reply properties) and calls `reply->abort()` the moment the
  cumulative count passes the cap. The oversized flag is set before `abort()`,
  so a synchronous `finished` re-entering `boundedBody()` sees it and returns
  immediately (no double-finish/delete). Counting actual arrived bytes covers
  chunked replies; a Content-Length-only check would not. Round 2 (reviewer
  correction): `attachBoundedReply()` also calls
  `reply->setReadBufferSize(16 * 1024)` (`src/core/PortMappingUpnp.cpp:101`),
  so Qt's own receive buffer is finite/throttling too, not only our drained
  copy — per Qt docs `bytesAvailable()` can exceed the size, which is why the
  cumulative count-and-abort above is retained as the authoritative cap.
- Attach points covering every reply family: description GET
  (`src/core/PortMappingUpnp.cpp:202`), the shared SOAP path used by
  AddPortMapping and GetExternalIPAddress (`src/core/PortMappingUpnp.cpp:241`),
  and the fire-and-forget DeletePortMapping POST (`src/core/PortMappingUpnp.cpp:124`).
- `onDescription` (`src/core/PortMappingUpnp.cpp:213`) refuses an oversized
  reply with a "too large" message instead of parsing the first 256 KiB;
  the manual-redirect refusal below it is unchanged.
- `onAdded` (`src/core/PortMappingUpnp.cpp:275` area) refuses an oversized
  reply before the 725 permanent-lease retry, so a padded fault cannot trigger
  a spurious re-add; the stale-generation branch
  (`src/core/PortMappingUpnp.cpp:261`) also requires `!oversized` before
  setting `m_mapped`, preserving the stop/restart behaviour.
- `onExternalAddress` (`src/core/PortMappingUpnp.cpp:305` area) treats an
  oversized lookup reply as a failed lookup only: the mapping already
  succeeded, so it still finishes ok with no (untrusted, truncated) address,
  matching the pre-existing error behaviour for this step.

No audio-thread, undo, command, save-format or project behaviour is touched:
this is network-reply handling on the GUI thread only, and replies at or
under the existing 256 KiB cap parse exactly as before (all pre-existing
UpnpMapperFakeRouterTest cases pass unchanged).

## Regression test

`oversizedRepliesAreAbortedWhileTheyArrive`
(`tests/src/core/UpnpMapperFakeRouterTestParts1.h:141`, declared at
`tests/src/core/UpnpMapperFakeRouterTest.cpp:394`): the fake router gains
`Mode::OversizedDescription` and `Mode::OversizedAddReply`
(`tests/src/core/UpnpMapperFakeRouterTest.cpp:86`). Each streams a valid reply
padded to >256 KiB with Content-Length claiming still more, and deliberately
holds the TCP socket open. The test asserts `finished(!ok)` with a "too
large" message, that no `AddPortMapping` was sent for the oversized
description (and no `GetExternalIPAddress` for the oversized Add reply), and
that the client disconnected the held server socket. No sleeps: synchronisation
is the existing QSignalSpy `finished` wait and `QTRY_VERIFY_WITH_TIMEOUT` on
the socket-disconnect flag.

Round 2/3 adds `repliesHaveAFiniteReadBufferSize`
(`tests/src/core/UpnpMapperFakeRouterTestParts1.h:164`): with the router
holding replies in flight, it reads each live reply's `readBufferSize()` via
the mapper's `QNetworkAccessManager` and requires 16384 — first for the
in-flight description GET reply, then (after releasing it) for the held
AddPortMapping SOAP reply, covering both families that share
`attachBoundedReply()`. Without the `setReadBufferSize` line the value is 0
(Qt unlimited) and the test fails at the description assert, while the
cumulative-abort test still passes — proving the buffer limit is its own,
separately necessary layer. The fake router gained `holdDescriptions`
(rows held exactly like SOAP actions) so the GET assert is deterministic,
not a poll race.

## Commands and EXIT codes (logs in the run log folder)

RED (test written first, no product change):

- `cmake --build build --target UpnpMapperFakeRouterTest -j4 > .../logs/build-1.log 2>&1` — EXIT=0
- `ctest -R '^UpnpMapperFakeRouterTest$' --output-on-failure > .../logs/test-red.log 2>&1` (from `build/tests`) — EXIT=8.
  Failure: `'result.message.contains("too large")' returned FALSE. (the UPnP
  router's description could not be read (Operation timed out))` — exactly the
  unbounded-wait behaviour.

GREEN:

- `cmake --build build --target UpnpMapperFakeRouterTest -j4 > .../logs/build-2.log 2>&1` — EXIT=0
- `ctest -R '^UpnpMapperFakeRouterTest$' --output-on-failure > .../logs/test-green.log 2>&1` — EXIT=0
- `cmake --build build --target zene -j4 > .../logs/build-zene.log 2>&1` — EXIT=0
- First family run failed only because `PortMappingCodecTest` /
  `PortMappingOrchestratorTest` executables were not built yet (EXIT=8,
  "Not Run"); after `cmake --build build --target PortMappingCodecTest PortMappingOrchestratorTest -j4`
  (EXIT=0, `build-family.log`), `ctest -R 'PortMapping|UpnpMapper' --output-on-failure`
  — EXIT=0 (`test-family2.log`, 3/3 passed).

Procedure step 4b (prove the test catches the bug):

- `git diff -- src/core/PortMappingUpnp.cpp include/PortMapping.h > .../logs/fix.patch` — EXIT=0
- `git apply -R .../logs/fix.patch` — EXIT=0; rebuild — EXIT=0 (`build-red2.log`);
  `ctest -R '^UpnpMapperFakeRouterTest$'` — EXIT=8 (`test-red4b.log`, must FAIL without fix: confirmed)
- `git apply .../logs/fix.patch` — EXIT=0; rebuild test + `zene` — EXIT=0 (`build-green4b.log`);
  `ctest -R '^UpnpMapperFakeRouterTest$'` — EXIT=0 (`test-green4b.log`, PASS with fix: confirmed)

Round 2 (r2 log folder, numbered files; the QA one-liner
`setReadBufferSize(16 * 1024)` was already merged on this branch as
95176e2a4a, so the round-2 product proof is targeted at that line):

- Targeted RED: removed only the `setReadBufferSize` line, rebuilt
  (`01-build-red-buffer.log`, EXIT=0), ctest EXIT=8 (`02-test-red-buffer.log`):
  `repliesHaveAFiniteReadBufferSize` FAIL — Actual `readBufferSize()` 0,
  Expected 16384 — while `oversizedRepliesAreAbortedWhileTheyArrive` PASSED.
  Line restored (`git checkout -- src/core/PortMappingUpnp.cpp`, EXIT=0).
- Full 4b: `git diff f014192e80 HEAD -- src/core/PortMappingUpnp.cpp >
  .../new-p10-298.r2/logs/fix.patch` (EXIT=0; the round-1 working-tree diff
  is empty because QA merged the line, so the patch is taken against the
  pre-fix base), `git apply -R` EXIT=0, rebuild EXIT=0
  (`03-build-red-full.log`), ctest EXIT=8 (`04-test-red-full.log`: both new
  tests FAIL). `git apply` EXIT=0, rebuild test+family+`zene` EXIT=0
  (`05-build-green.log`), `ctest -R 'PortMapping|UpnpMapper'` EXIT=0
  (`06-test-green-family.log`, 3/3 passed).

Round 3 (diagnostic checkpoint: extend the buffer test to the description
GET; same r2 log folder, numbered 10-18; both layers are in the one shared
`attachBoundedReply()` at `src/core/PortMappingUpnp.cpp:99-105` — buffer
limit at :101 before the `readyRead` connect at :104, cumulative
count-and-abort over the 256 KiB cap at :45 retained as the hard cap):

- Targeted RED: removed only the `setReadBufferSize` line, rebuilt
  (`10-build-red-buffer2.log`, EXIT=0), ctest from `build/tests` EXIT=8
  (`11-test-red-buffer2.log`): FAIL at the description assert — Actual
  `descriptionReply->readBufferSize()` 0, Expected 16384
  (`UpnpMapperFakeRouterTestParts1.h:182`), all other slots passed.
  Line restored (`git checkout -- src/core/PortMappingUpnp.cpp`, EXIT=0);
  focused rebuild/run EXIT=0 (`12-build-green-focused.log`,
  `13-test-green-focused.log`).
- Full 4b again: `git diff f014192e80 HEAD -- src/core/PortMappingUpnp.cpp >
  fix.patch` EXIT=0, `git apply -R` EXIT=0, rebuild EXIT=0
  (`14-build-red-full2.log`), ctest EXIT=8 (`15-test-red-full2.log`: both
  new tests FAIL). `git apply` EXIT=0, rebuild test+family+`zene` EXIT=0
  (`16-build-green-full2.log`), `ctest -R 'PortMapping|UpnpMapper'` from
  `build/tests` EXIT=0 (`17-test-green-family2.log`, 3/3 passed). No
  `Testing/` directory exists in the worktree (checked; tree clean apart
  from this round's test/report edits).

Round 4 re-verification (same checkpoint text re-sent; numbered logs 21-29):
baseline build/ctest EXIT=0 (`21-build-verify.log`, `22-test-verify.log`);
targeted RED with only the `setReadBufferSize` line removed: build EXIT=0
(`23-build-red-buffer4.log`), ctest from `build/tests` EXIT=8
(`24-test-red-buffer4.log`, FAIL at the description-GET assert
`UpnpMapperFakeRouterTestParts1.h:182`, Actual 0 vs Expected 16384, all
other slots passed), line restored EXIT=0; full 4b patch revert: build
EXIT=0 (`25-build-red-full4.log`), ctest EXIT=8 (`26-test-red-full4.log`),
re-applied EXIT=0, rebuild incl. `zene` EXIT=0 (`27-build-green-full4.log`),
family ctest EXIT=0 3/3 (`28-test-green-family4.log`); `feature_check.py`
EXIT=0 PASS (`29-feature-check4.log`); no `Testing/` directory present.

Gates:

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
  — EXIT=0, RESULT: PASS (fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures,
  complexity and file-length all PASS; `feature-check.log`; round 2 rerun
  EXIT=0 RESULT PASS in `new-p10-298.r2/logs/07-feature-check.log`).

## Self-check

`submit_check.py` RESULT: PASS (all rows PASS; its one EXIT=0 run is in
`submit-check-1.log`). Answers to its ASK items, with evidence:

- Regression test fails without / passes with the fix: procedure 4b above —
  product patch reverted (`git apply -R .../logs/fix.patch`, EXIT=0), rebuild
  EXIT=0, ctest EXIT=8 (`test-red4b.log`); patch re-applied (EXIT=0), rebuild
  EXIT=0, ctest EXIT=0 (`test-green4b.log`). The initial RED run before any
  product change also failed with EXIT=8 (`test-red.log`).
- Deterministic, no sleeps/races: the fake router on 127.0.0.1
  (the existing `UpnpMapper::setSearchEndpoint` test seam) streams a padded
  reply and holds the socket open with Content-Length claiming more than was
  sent, so completion can only come from the client's cumulative-bytes abort;
  synchronisation is the existing QSignalSpy `finished` wait and
  `QTRY_VERIFY_WITH_TIMEOUT` on the server socket's disconnect flag. No
  wall-clock assertions.
- Fix at the cause, siblings consistent: one bounded drain attached at the
  three reply-creation sites (description GET, shared `soap()` used by
  AddPortMapping/GetExternalIPAddress, DeletePortMapping POST); all three
  finished-handlers plus the stale-Add generation branch consume the bounded
  body/oversized flag. Generation checks, the manual-redirect refusal, the
  725 retry and the stale-Add delete behaviour are preserved (existing
  stale-add and permanent-lease tests pass unchanged).
- No collateral damage: no saved-data, project, undo, command or audio-thread
  surface changes; the 256 KiB cap is the pre-existing cap, now enforced
  during transfer instead of after it, and the normal-path, refusal,
  redirect, permanent-lease, stale-add and renewal cases in
  UpnpMapperFakeRouterTest plus PortMappingCodecTest and
  PortMappingOrchestratorTest all pass (EXIT=0, `test-family2.log`).
  GetExternalIPAddress oversized replies keep the pre-existing "mapping ok,
  address unknown" outcome rather than failing a succeeded mapping.
- ALREADY-FIXED / FALSE-POSITIVE: not applicable — verdict is FIXED on a
  REAL defect (evidence at the top).
- Round 4 re-verification: identical checkpoint re-sent; fresh targeted
  RED (EXIT=8, description-GET assert, `24-test-red-buffer4.log`), fresh
  full-revert RED (EXIT=8, `26-test-red-full4.log`), fresh GREEN family
  (EXIT=0, `28-test-green-family4.log`), gates EXIT=0
  (`29-feature-check4.log`), both buffer asserts present
  (`UpnpMapperFakeRouterTestParts1.h:182` description, `:192` AddPortMapping),
  no `Testing/` directory.
- Round 3 additions: the buffer-size test now asserts the finite 16384
  buffer on the in-flight description GET reply as well as the held
  AddPortMapping reply (both via the single shared `attachBoundedReply()`);
  targeted RED without the line fails at the GET assert (EXIT=8,
  `11-test-red-buffer2.log`), full revert fails both new tests (EXIT=8,
  `15-test-red-full2.log`), re-apply passes the family (EXIT=0,
  `17-test-green-family2.log`); `feature_check.py` round-3 rerun EXIT=0
  PASS (`18-feature-check2.log`); no `Testing/` directory present.
- Round 2 additions to the above: the finite read-buffer layer fails/passes
  on its own (targeted RED EXIT=8 with the line removed, oversized test still
  passing; GREEN EXIT=0 in `06-test-green-family.log`), the full-patch revert
  fails both new tests (EXIT=8, `04-test-red-full.log`) and re-apply passes
  (EXIT=0). The previously flagged untracked `Testing/` directory is no
  longer present (`git status` clean, no such path in the worktree).

## Other findings

None.
