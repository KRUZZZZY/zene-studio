FALSE-POSITIVE

# cluster new-p21-63 — "Follow Action optional fields are rejected when omitted"

Reported at `src/core/ControlCommandsSessionFollow.cpp:103` (line unchanged on this branch):

> `numberField`, `boolField` and `intField` test `value.isUndefined()` to detect an absent
> optional field, but Qt 6 delivers a missing JSON field as Null, so omitted
> `chance`/`linked`/`time_bars`/`jump_to` is treated as a present, wrongly typed value and
> refused.

Both halves are wrong: `QJsonObject::value()` answers **Undefined** — not Null — for a key that
is not there, and an entry that omits those four fields is **accepted today**, taking
`FollowAction`'s documented defaults. Nothing was changed in the product.

## Evidence

### 1. The Qt contract the helpers rely on is Undefined, not Null

`QJsonObject::value()` — Qt 6.12.0 documentation (`qjsonobject.html`):

> Returns a QJsonValue representing the value for the key *key*.
> The returned QJsonValue is **QJsonValue::Undefined if the key does not exist**.

Measured on this box (Qt 6.12.0, x86_64), `logs/probe-qt-json.log`, EXIT=0, source kept at
`logs/probe-qt-json.cpp`:

```
missing key: isUndefined=1 isNull=0 type=128        <- parsed {"type":"jump"}, asked for "jump_to"
fresh QJsonValue: isUndefined=0 isNull=1 type=0     <- the default CONSTRUCTOR is Null
explicit null: isUndefined=0 isNull=1
empty object: isUndefined=1 isNull=0 type=128
```

`type=128` is `QJsonValue::Undefined`. The "Qt 6 delivers a missing field as Null" story comes
from `QJsonValue`'s default constructor (row 2), which this code never calls; `QJsonObject::value()`
is what the helpers call, and it answers Undefined.

### 2. `isUndefined()` is therefore the correct "absent" test

`src/core/ControlCommandsSessionFollow.cpp`:

| line | what |
| --- | --- |
| `:103` | `numberField` — `if (value.isUndefined()) { *out = fallback; return true; }` |
| `:118` | `boolField` — same rule |
| `:134` | `intField` — same rule |
| `:168`, `:175`, `:177`, `:198` | the four fields read through those helpers (`chance`, `linked`, `time_bars`, `jump_to`) |
| `:161`, `:194` | `followActionFieldsFromJson` / `followActionTargetFromJson`, the only readers |

The defaults an omitted field keeps are the struct's own (`include/SessionModel.h:113` chance 1.0,
`:115` linked true, `:117` timeBars 1.0, `:119` jumpTo 0). The helpers exist in this file only
(no sibling copy: `bool numberField` has exactly one definition tree-wide), and both command
families reach them through the one parser `followChainFromJson` (`:239`) — `session.set_slot`
(`src/core/ControlCommandsSession.cpp:196`) and `session.follow_set`/`session.scene_follow_set`
(`src/core/ControlCommandsSessionSceneFollow.cpp:75`). There is no second path with different
Null handling to keep in step.

### 3. First-hand: an entry with every optional field omitted is accepted, and takes the defaults

A temporary probe case (`zzProbeOptionalFields`, source kept at
`logs/probe-source-SessionCommandArgsTest.cpp`, **reverted before the commit**, `git status`
clean) drove the production entry point `ControlRegistry::invoke`, which is what the control
socket itself calls: `ControlServer::dispatchLine` parses the wire line with
`QJsonDocument::fromJson` (`src/core/ControlServer.cpp:537`), reads `args` (`:558`) and calls
`m_registry->invoke(cmdValue.toString(), args)` (`:565`) — no default filling, no Null inserted
anywhere between the wire and the helpers. The probe printed the reply.
`logs/probe-optional-fields.log`, EXIT=0:

```
PROBE-OMITTED ok=1 kind=0 message=[] reply={"slot":{...,"follow_actions":[{"chance":1,"jump_to":0,
  "linked":true,"time_bars":1,"type":"next"}],...}}
PROBE-NULL ok=0 kind=3 message=[Follow Action entry 0: 'chance' is a number, not null]
```

First line: `{"type":"next"}` with `chance`/`linked`/`time_bars`/`jump_to` omitted →
`ok=1`, and the stored entry comes back as chance 1, linked true, time_bars 1, jump_to 0 — the
documented defaults, from the very helpers the finding says refuse them. The reported symptom
does not reproduce.

### 4. The repository already had a regression test for this, and it passes

`tests/src/core/SessionCommandArgsTest.cpp` (the area's existing test file):

- `:189-192` — `{"type":"jump","jump_to":2}` with `chance`/`linked`/`time_bars` omitted must be
  `ok` ("a well-typed jump was refused" is the failure the author expected from the *other*
  direction, a wrong-typed field).
- `:209`, `:210-214` — `[{"type":"stop"}]`, all four optional fields omitted, must be `ok`.

`ctest -R '^SessionCommandArgsTest$' --output-on-failure` → `1/1 Test #737 ... Passed`, EXIT=0
(`logs/test-1.log`). If omitted fields were refused, both assertions would fail on this branch.

## Why the proposed fix is not harmless (and is not the reported bug)

Treating Null as absent would change what an **explicitly sent** `null` does. Today it is a typed
refusal, measured above: `kind=3` (`ControlErrorKind::InvalidArgs`,
`include/ControlRegistry.h:52-63`), message `'chance' is a number, not null`. That refusal is
deliberate and documented in the parser's own comment (`:152-157`): "a present-but-wrong-typed
value is refused here instead of being converted into the entry's default", the guarantee added for
cluster 4933 (`docs/bunny-fixes-2026-10-05/cmds2/batch-14.md`, commit `4ec3067be`). The proposed
change would loosen that for a case the finding does not describe, while fixing nothing about
omission.

## Test matrix

| path | expectation | status on this branch |
| --- | --- | --- |
| normal — every optional field omitted | accepted, defaults applied | proved: probe row 1, `SessionCommandArgsTest:189-192`, `:209` |
| normal — every field present and well typed | accepted, values stored | `SessionCommandArgsTest::aWrongTypedActionFieldIsRefused` tail, `FollowActionEditor` path writes all five |
| failure — present, wrong JSON type | `InvalidArgs` | `SessionCommandArgsTest:140-193`, green |
| failure — present, explicit `null` | `InvalidArgs` (deliberate; see above) | measured, probe row 2 |
| failure — number out of range (`chance`, `time_bars`, `jump_to`) | `InvalidArgs` | `:169-183`, `:199-203`; pinned by the same test |
| exhaustion — chain longer than `MaxFollowChainEntries` | refused, never truncated | `:248-253`, untouched |
| reconfiguration — `session.set_grid` shrinks the grid | out-of-grid `jump_to` refused at parse time | `:199-203`, untouched |
| audio thread | the helpers run on the control/UI thread inside the command handler, never per period | no change made, so no new audio-path work |
| platforms | Qt 5.15 / MSVC / macOS build the same code | no code changed; `isUndefined()`/`isNull()` exist in both Qt 5 and Qt 6 |

Not checked: `SessionFollowTest`, `SessionSceneFollowTest`, `SessionTransitionsTest`,
`SessionMalformedAttributeTest` are not built in this worktree's `build/tests`, so they report
"Not Run" in `logs/test-2-family.log`; a verdict that changes no product byte does not depend on
them.

## Commands run (copied from the logs)

| command | exit |
| --- | --- |
| `cmake --build build --target SessionCommandArgsTest -j4` (`logs/build-1.log`) | 0 |
| `cd build/tests && ctest -R '^SessionCommandArgsTest$' --output-on-failure` (`logs/test-1.log`) | 0 (1/1 passed) |
| `cmake --build build --target SessionCommandArgsTest -j4` with the probe case (`logs/build-2-probe.log`) | 0 |
| `cd build/tests && ./SessionCommandArgsTest zzProbeOptionalFields` (`logs/probe-optional-fields.log`) | 0 |
| `git checkout -- tests/src/core/SessionCommandArgsTest.cpp` (probe reverted) | 0 — `git status --porcelain` empty |
| `cmake --build build --target zene SessionCommandArgsTest -j4` (`logs/build-3-clean.log`) | 0 |
| `cd build/tests && ctest -R 'SessionFollow\|SessionCommandArgs\|SessionSceneFollow\|SessionMalformedAttribute\|SessionTransitions' --output-on-failure` (`logs/test-2-family.log`) | 8 (4 "Not Run": binaries not built; `ControlSessionTransitions` fails on two audio-sounding checks — see Other findings) |
| `cd build/tests && ctest -R '^ControlSessionTransitions$' --output-on-failure` (`logs/test-3-transitions-rerun.log`) | 8 (same two checks, reproducible on a clean tree) |
| `g++ -std=c++20 probe.cpp -o probe $(pkg-config --cflags --libs Qt6Core) && ./probe` (`logs/probe-qt-json.log`) | 0 |
| `python3 .../qwen/feature_check.py <worktree>` (`logs/gates-1.log`) | 0 — 8/8 PASS |

## Registration and gates

No product file changed: no `tests/fork-sources.txt` entry and no
`tests/upstream-modifications.txt` entry is owed, and the `ControlCommandsSnapshot` canary does
not move. `feature_check.py` on the branch tip: `RESULT: PASS` (exit 0, `logs/gates-1.log`).

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  No product change was made, so there is no red/green pair to run; none is claimed. The existing
  regression for this exact code (`SessionCommandArgsTest`) passes at HEAD: EXIT=0 above. The
  finding is not real (evidence 1-3), which is why the closure is a `code-reference`, not a test.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The evidence used is
  deterministic: a JSON-key probe with no clock, and the QtTest case in `SessionCommandArgsTest`
  (no timers, no sleeps; `ControlRegistry::invoke` is called synchronously). No test was added or
  altered, so nothing new can be flaky.
- **The fix is at the cause and complete.** Nothing was fixed because nothing is broken. The
  three helpers were read in full (`:99-150`), their four call sites (`:168`, `:175`, `:177`,
  `:198`), their single parser (`followChainFromJson`, `:239`) and both command families that
  reach it (`ControlCommandsSession.cpp:196`, `ControlCommandsSessionSceneFollow.cpp:75`). The
  helpers have no other definition tree-wide.
- **No collateral damage.** Zero product bytes changed, so old projects, saved data and every
  other caller behave exactly as before. The one edge the finding's proposed change would have
  touched — an explicit `null` — was measured and is deliberately refused; leaving it alone is
  the no-collateral-damage choice.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
  contract that shows it.** Both are given: the Qt 6.12 `QJsonObject::value()` contract plus the
  probe (`logs/probe-qt-json.log`), and the code at
  `src/core/ControlCommandsSessionFollow.cpp:103`/`:118`/`:134` with the acceptance already
  pinned at `tests/src/core/SessionCommandArgsTest.cpp:189-192` and `:209`.

## Completion check

`python3 .../qwen/submit_check.py <worktree> new-p21-63` (`logs/submit-check-1.log`), EXIT=0:

```
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p21-63.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  PASS  gates (feature_check.py)
RESULT: PASS - submit
```

Its five ASK items are answered in the Self-check section below.

## Other findings

- `ControlSessionTransitions` fails in this worktree on two *audio-sounding* checks, identically
  on two runs (`logs/test-2-family.log`, `logs/test-3-transitions-rerun.log`, EXIT=8):
  "the launched MIDI cell sounds" and "the landed clip sounds in the arrangement", with
  `render midi-landed -400.0 dBFS` and the opened fixture reporting
  `missing_devices: [{"identity":"tripleoscillator","reason":"the instrument plug-in module was not
  found or could not be created"}]`. Nothing to do with Follow Action argument parsing (this
  verdict changes no code), and `LMMS_PLUGIN_DIR` must not be set to paper over it (it breaks
  `PluginScanCacheTest`). Left for a separate look.
- A client that serialises *unset* optional fields as JSON `null` instead of omitting them still
  gets `InvalidArgs` (`'chance' is a number, not null`). That is the documented typed-field
  contract, not this finding; accepting Null-as-absent would be a contract change and should be
  decided on its own, not smuggled in through a bug fix.
