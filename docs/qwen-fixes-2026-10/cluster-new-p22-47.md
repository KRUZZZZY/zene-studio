FALSE-POSITIVE

# Cluster new-p22-47 - "oop.restart bypasses the no-client refusal for AlwaysSeparate families with no client"

## The finding

`src/core/ControlCommandsOutOfProcessEdit.cpp:227` (the line the finding names, still the
guard on this branch):

```cpp
const Family family = familyFor(device.pluginKey);                              // :226
if (family.availability != Availability::AlwaysSeparate && family.client.isEmpty())  // :227
{
    return noClientRefusal(device, family, QStringLiteral("restart"));          // :229
}
```

The claim: the `!= AlwaysSeparate` half lets a family that is `AlwaysSeparate` and has no
client executable reach `reloadHostedDevice()`. Proposed fix: refuse whenever
`family.client` is empty.

## Verdict: FALSE-POSITIVE

A `Family` with `availability == Availability::AlwaysSeparate` and an empty `client`
cannot be produced in this process. `AlwaysSeparate` means, by the enum's own contract,
that the family's only path *is* a client process; the table that classifies families
gives both `AlwaysSeparate` rows a client executable unconditionally, and the fallback
that answers an unlisted plugin key is `NoClientInBuild` with an empty client. For every
reachable `Family`, therefore, `availability != AlwaysSeparate && client.isEmpty()` is
exactly `client.isEmpty()`: the refusal the finding says is bypassed is not bypassed.

Evidence (every line read this session, at `HEAD` = `8e48d6bd35`, the branch commit):

1. **The contract.** `include/OutOfProcessHosting.h:92-97`:
   `ClientAvailable` ("a client executable is part of this build AND the family has an
   in-process path"), `AlwaysSeparate` ("the family's only path IS a client process; there
   is no in-process alternative to offer"), `NoClientInBuild` ("no client executable for
   this family is part of this build"). The field agrees:
   `include/OutOfProcessHosting.h:108` `QString client; //!< client executable name, empty
   when the family has none`.
2. **The only table.** `src/core/OutOfProcessHosting.cpp:77` `buildFamilies()` is one
   unconditional initializer list (`:79` `return {` ... `:139` `};`, function closes at `:140`), with no
   preprocessor conditional anywhere in it (checked this session). Exactly two rows are
   `AlwaysSeparate`, and both name a client executable:
   `:87` and `:92` `Availability::AlwaysSeparate, QString::fromLatin1(Vst2ClientToken)`,
   with `Vst2ClientToken = "RemoteVstPlugin"` at `:67`. The one `ClientAvailable` row
   names `"RemoteZynAddSubFx"` (`:81`). Every other row is `NoClientInBuild` with
   `QString()`. So `AlwaysSeparate` and an empty client never co-occur in the table.
3. **The only readers of that table.** `families()` (`:168-173`) returns it;
   `familyFor()` (`:175-192`) either returns a row unchanged (`:179`) or builds
   `Family unknown;` (`:185`), sets `availability = NoClientInBuild` (`:188`) and leaves
   `client` default-constructed, i.e. empty. There is no setter and no other producer of
   `Family` in `src/`, `include/` or `plugins/`. The no-client family is therefore always
   `NoClientInBuild`, which the guard at `:227` refuses.
4. **The siblings assume the same invariant.** `oop.set_mode` in the same file refuses on
   `availability == NoClientInBuild` (`:155-158`) and refuses the in-process direction for
   `AlwaysSeparate` (`:165-170`). The read side only consults the crash record when the
   client is non-empty (`src/core/ControlCommandsOutOfProcessSupport.cpp:239`, `:262`,
   `:301`), reports `RefusedNoClient` only for `NoClientInBuild` (`:249-252`), and
   `familyRecord()` returns a default record for an empty client (`:102-107`). No caller
   in the group pairs `AlwaysSeparate` with an empty client.
5. **Even in the hypothetical, nothing unsafe happens.** With an empty client,
   `HostTracker::refusedByCrashLoop("")` answers false and cannot answer otherwise:
   `noteStarted`/`noteExited`/`noteShutdown`/`noteRestart` all return early on an empty
   client (`src/core/OutOfProcessHosting.cpp:218`, `:231`, `:250`, `:263`), so no
   empty-key record is ever created, and `constFind` misses (`:273-275`). The only other
   effect would be `"client": ""` in the success result. Nothing is reloaded that should
   not be: an `AlwaysSeparate` device without a live client is exactly what
   `oop.restart` exists to re-host.

The proposed change would be a no-op for every input the product can produce, which is
also why no regression test can exist for it (see the test matrix).

## Runtime evidence on this build

The two existing oop tests were built and run this session:

- `tests/src/core/OutOfProcessHostTest.cpp:146-190` `familiesAreClassifiedHonestly` -
  asserts that each `AlwaysSeparate` (VST2) family carries `Vst2Client` (`:158-163`) and
  that each empty-client family is `NoClientInBuild` (`:167-180`). PASS, and it reports
  15 classified families (`logs/test-3.log`).
- `tests/src/core/OutOfProcessHostTest.cpp:343-361` `restartWithoutAClientIsRefused` -
  drives `oop.restart` on a device whose family has no client and asserts
  `errorKind == Refused`. PASS, not skipped (`logs/test-3.log`).
- `tests/src/core/OutOfProcessHostTest.cpp:292-339` `aFamilyWithNoClientIsRefusedTyped` -
  the same refusal through `oop.set_mode`, quoting the family's own reason. PASS
  (`logs/test-3.log`).
- `tests/src/core/OutOfProcessHostClientLoopTest.cpp` - the normal path: a real
  `RemoteZynAddSubFx` client is hosted, killed through the crash bound, refused, and
  re-hosted after `oop.reset_crashes`. PASS (`logs/test-2.log`).

## Test matrix (and why no regression test ships with this report)

| path | what a test would need | result |
|---|---|---|
| normal path | a device whose family has a client | `OutOfProcessHostClientLoopTest` re-hosts a real client - green, `logs/test-2.log` |
| failure (no client) | a device whose family ships none | `restartWithoutAClientIsRefused` - green, `logs/test-3.log`; the refusal names the family |
| the finding's state (`AlwaysSeparate` + empty client) | a way to make `familyFor()` answer that pair | **missing by construction**: the table has no such row (`OutOfProcessHosting.cpp:87`, `:92` carry the token), the fallback is `NoClientInBuild` (`:188`), and nothing outside `families()`/`familyFor()` creates a `Family`. A test would have to edit the product's family table to create the state, which is the bug being tested - not a regression test |
| exhaustion | the crash-loop bound | covered by `OutOfProcessHostClientLoopTest` (three deaths, then a typed refusal) - green |
| reconfiguration | a build option that empties an `AlwaysSeparate` family's client | none exists: `buildFamilies()` has no conditional (`OutOfProcessHosting.cpp:77-140`) |
| audio thread | n/a | the handler runs on the control thread and this report changes no code; nothing new can run anywhere |
| platform builds | n/a | no code changed; the code involved is plain `QString`/`QVector` and already builds with Qt 5.15 and Qt 6 |

The prerequisite for a red test is a `Family{AlwaysSeparate, client=""}`. The product
cannot build one, so a test asserting the finding's behaviour would pass before and after
any "fix". That is why the closure is a code-reference claim rather than a regression
test - and it is also the positive proof that the defect is not real.

## What was run

| # | command | log | EXIT |
|---|---|---|---|
| 1 | `ctest -R 'OutOfProcessHostTest\|OutOfProcessHostClientLoopTest' --output-on-failure` (from `build/tests`, before building them) | `test-1.log` | 8 - both `Not Run`: the test binaries were not in this tree yet, only `zene` was |
| 2 | `cmake --build build --target OutOfProcessHostTest OutOfProcessHostClientLoopTest -j4` | `build-1.log` | 0 |
| 3 | `ctest -R 'OutOfProcessHostTest\|OutOfProcessHostClientLoopTest' --output-on-failure` (from `build/tests`) | `test-2.log` | 0 - 2/2 passed |
| 4 | `./OutOfProcessHostTest familiesAreClassifiedHonestly restartWithoutAClientIsRefused aFamilyWithNoClientIsRefusedTyped` (from `build/tests`) | `test-3.log` | 0 - 5 passed, 0 failed, 0 skipped |
| 5 | gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-1.log` | 0 - `RESULT: PASS`, all eight rows PASS |
| 6 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p22-47` | `submit-check-1.log` | 0 - `RESULT: PASS - submit` (5 PASS, 0 FAIL) |
| 7 | gates again, on the committed branch state (1 changed file, this report) | `gate-2.log` | 0 - `RESULT: PASS`, all eight rows PASS |
| 8 | `submit_check.py` again, on the committed branch state | `submit-check-2.log` | 0 - `RESULT: PASS - submit` (5 PASS, 0 FAIL) |

`git diff --stat -- src include plugins` is empty (0 lines of product diff), so step 4b
(the reverse-patch red/green proof) has nothing to revert: there is no product change to
prove. `git status --porcelain` is empty after the report commit.

## Self-check

The completion check's five questions for a fix, answered in order (item 6 answers the
sibling-command question, which the check only asks when a command file changed):

1. **Regression test red/green:** not applicable, and deliberately so. This report
   changes no product code (`git diff` against the base has no `src/`, `include/` or
   `plugins/` path), so there is no change to revert and no red run to show. The test the
   finding would need has to fabricate `Family{AlwaysSeparate, client=""}`; the only
   producer of `Family` values cannot make one (`src/core/OutOfProcessHosting.cpp:87`,
   `:92`, `:175-192`), so such a test would pass before and after any "fix" - a test that
   proves nothing. Step 4b is therefore unsatisfiable for this finding, which is itself
   the evidence that it is not a live defect.
2. **Determinism:** no test added; nothing here depends on time, sleeps or races. The
   tests run as evidence are the existing deterministic ones: `OutOfProcessHostTest`
   (2.10 s) and `OutOfProcessHostClientLoopTest` (1.83 s). The crash bound is reached by
   counting real client exits and the wait for a live pid is the test's own
   `QTRY_VERIFY_WITH_TIMEOUT` poll (`OutOfProcessHostClientLoopTest.cpp:144`), not a fixed
   sleep added by this session (`logs/test-2.log`).
3. **Cause and completeness:** the guard's two siblings in the same file (`oop.set_mode`'s
   `NoClientInBuild` refusal at `:155-158` and its `AlwaysSeparate` refusal at `:165-170`),
   the read side (`hostedDeviceState`, `hostedDeviceJson`, `familyRecord` in
   `src/core/ControlCommandsOutOfProcessSupport.cpp:102-107`, `:220-253`, `:262`, `:301`)
   and the two producers of `Family` (`families()`, `familyFor()`) were all read this
   session; every one of them assumes `AlwaysSeparate` implies a client, so no path is
   left inconsistent.
4. **No collateral damage:** no code changed, so old projects and saved data load exactly
   as before, and no limit or check was added that could reject another caller. The
   `ControlCommandsSnapshot` canary is untouched (no command added or changed).
5. **FALSE-POSITIVE evidence:** `include/OutOfProcessHosting.h:92-97` and `:108` (the
   contract), `src/core/OutOfProcessHosting.cpp:67`, `:87`, `:92` (the token on both
   `AlwaysSeparate` rows), `:77-140` (no conditionals in the table), `:175-192` (the
   fallback is `NoClientInBuild`), `src/core/ControlCommandsOutOfProcessEdit.cpp:226-230`
   (the guard), plus the passing runtime checks `familiesAreClassifiedHonestly` and
   `restartWithoutAClientIsRefused` (`logs/test-3.log`).
6. **Sibling commands in the changed command files:** no command file changed, so the
   check lists no siblings. For the record, the group's other verb `oop.set_mode` and the
   read verbs `oop.get_state`/`oop.list_families` were read and stay consistent with the
   invariant above; `oop.reset_crashes` keys on a client executable and is unaffected.

## Other findings

- The `!= Availability::AlwaysSeparate` half of the guard at
  `ControlCommandsOutOfProcessEdit.cpp:227` is redundant today: for every reachable
  `Family` the condition reduces to `family.client.isEmpty()`. It is defensive coding for
  an invariant the enum already states, not a defect, and it is left unchanged (change
  only the buggy behaviour; an edit here would move no behaviour and would need a test
  that cannot be written).
- `familyFor()`'s fallback (`src/core/OutOfProcessHosting.cpp:185-191`) leaves
  `unknown.client` default-constructed rather than setting it to `QString()`. Correct by
  the `Family` member initialiser, but implicit; unrelated to this finding, not changed.
