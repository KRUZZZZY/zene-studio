FALSE-POSITIVE

# Cluster new-p20-34: track modulation targets are discarded by the route parser

Finding (Luna patrol, "BUG 1"): `modulationRouteFromArgs()` at `src/core/ControlModulationSupport.cpp:346`
never reads `track`, so a track-target route keeps the default `route.track` (-1) and the resolver follows the
mixer-channel path instead of resolving the instrument parameter. "When: a command passes a route with a
`track` ID through this helper."

## Decision: FALSE-POSITIVE

No command can pass a `track` through this helper. The only caller is `modulator.target_set`, whose closed
args schema refuses `track` before the handler runs, and the command that does address a track is a different
command with its own route builder. The helper matching its documented scope is therefore correct, and no
product code was changed.

## Evidence (read this session)

1. **One caller, documented as the target_set parser.** `grep modulationRouteFromArgs(` returns exactly three
   hits: the declaration `include/ControlModulationSupport.h:68`, the definition
   `src/core/ControlModulationSupport.cpp:346`, and one call site
   `src/core/ControlCommandsModulatorRoutes.cpp:250`. The declaration's comment is "The route a target_set
   call describes" (`include/ControlModulationSupport.h:67`).
2. **`modulator.target_set` cannot carry a track.** Its address properties are built by `routeSchema(true)`
   (`src/core/ControlCommandsModulatorRoutes.cpp:142-158`: modulator, target, depth, channel, chain, effect,
   parameter, per_sample — no `track`) and wired at `:226-228`. `objectSchema` closes every schema it builds
   (`"additionalProperties": false`, `src/core/ControlVocabulary.cpp:60-67`), `ControlRegistry::dispatch`
   validates before the handler (`src/core/ControlRegistry.cpp:255-259`), and `checkObjectMembers` →
   `checkProperties` refuses an undeclared key with "unexpected property '<name>'"
   (`src/core/ControlSchema.cpp:150-166`, `:129-148`). A `track` key therefore never reaches the handler, and
   the parser is never given one.
3. **The helper could not bind a track route even if it were given one.** `refusedRoute` refuses any route
   with `route.channel < 0` (`src/core/ControlCommandsModulatorRoutes.cpp:179-185`), which is the exact shape
   of a track route (`channel = -1`, `track = id`), so the failure would be a typed InvalidArgs, never a silent
   mixer-channel bind.
4. **Track routes are a different command, complete on this branch.** `modulator.instrument_target_set`
   (`src/core/ControlCommandsModulatorVoices.cpp:248-268`) builds its route in `instrumentRoute`
   (`:187-196`): `route.channel = -1; route.track = track->id();`. That is the MX-120 F2 contract
   (`docs/RELEASE-NOTES-v0.3.0-alpha.md:953-955`), and `modulator.target_remove` advertises
   `modulator.instrument_target_set` — not `target_set` — as the inverse for a track route
   (`src/core/ControlCommandsModulatorRoutes.cpp:452-463`).
5. **The resolver already follows `route.track`.** `modulationTargetModel` branches to `trackRouteModel` when
   `route.track >= 0` (`src/core/ControlModulationSupport.cpp:133`), and `modulationRouteJson` reports the
   track id in `get_state` (`:238`). Saved track routes round-trip and stay distinct from the same rack
   address: `tests/src/core/InstrumentRoutingTestParts1.h:426-450` (`perVoiceFieldsRoundTrip`).

## Executed evidence (this session)

I drove the built binary through its control socket to see what the command actually does with a track
address. Driver: `logs/probe_target_set.py`; transcript: `logs/probe-target-set.log`; app output:
`logs/probe-app.log`.

```text
>> control.version {}
<< {"id": 1, "ok": true, "result": {"proto": 1, "version": "0.4.0-alpha.8987+34b5e30"}}
>> track.add {"name": "Route probe", "type": "instrument"}
<< {"id": 2, "ok": true, "result": {... "track": "trk-10", ...}}
>> modulator.target_set {"depth": 0.5, "modulator": "modulator-0", "parameter": "Volume", "track": "trk-10"}
<< {"error": {"kind": "invalid_args", "message": "args: missing required property 'channel'"}, "id": 4, "ok": false}
>> modulator.target_set {"chain": 0, "channel": "ch-0", "depth": 0.5, "effect": 0, "modulator": "modulator-0", "parameter": "Volume", "track": "trk-10"}
<< {"error": {"kind": "invalid_args", "message": "args: unexpected property 'track'"}, "id": 5, "ok": false}
>> modulator.get_state {}
<< {"id": 6, "ok": true, "result": {... "modulator-0" ... "target_count": 0, "targets": [] ...}}
```

The refusal names the extra key, and the modulator keeps zero targets: no route is created and no
mixer-channel parameter is bound in the track's place. Both calls were made against the binary built from this
branch's product code (`0.4.0-alpha.8987+34b5e30`; the gate below also resolves the base as `34b5e30a2`).

Commands and exit codes:

```text
QT_QPA_PLATFORM=offscreen ./build/zene --control-socket <logs>/probe.sock > <logs>/probe-app.log 2>&1
  (background process, answered control.version, then stopped)                      EXIT=stopped by me
python3 probe_target_set.py probe.sock > probe-target-set.log 2>&1                  EXIT=0
```

The probe's EXIT=0 is the driver's own status; the two refusals above are the product's replies, copied from
`logs/probe-target-set.log`.

## Gates

```text
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gate-2.log 2>&1
```

Unpiped EXIT=0, run against the committed tree (`logs/gate-2.log`; `logs/gate-1.log` is the same table before the
report existed):

```text
feature-check kads-new-p20-34 (base 34b5e30a2, 1 changed files; logs in .../build/feature-check)
  PASS  fork-sources              exit 0
  PASS  all-sources-reproduce     exit 0
  PASS  no-upstream-regression    exit 0
  PASS  check-namespace           exit 0
  PASS  no-tautology              exit 0
  PASS  doc-figures               exit 0
  PASS  complexity                no new item in your files
  PASS  file-length               no new item in your files
RESULT: PASS
```

The one changed file is this report: no product file, header, test or list file was modified.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** Not
  applicable: this report changes no product file (0 changed files in the gate run above; the commit holds
  only this report). There is no product change to revert, and the executable evidence is the control-socket
  probe above, which shows the described call being refused by the shipped code.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The probe is not a test; it sends four
  newline-delimited requests and reads the replies on one socket connection, in order. It uses no timers,
  sleeps only to wait for the socket to exist, and asserts nothing about time. The cited regression coverage
  in `tests/src/core/InstrumentRoutingTestParts1.h:426-450` is synchronous save/load and lookup code with no
  timing.
- **The fix is at the cause and complete: every caller and sibling checked.** No fix was needed. Caller audit:
  `modulationRouteFromArgs` has one call site (`ControlCommandsModulatorRoutes.cpp:250`). Sibling audit of the
  same command family: `modulator.target_set` (rack addresses, `:210-228`), `modulator.depth_set` and
  `modulator.per_sample_set` (edit an existing route by index, `:326`, `:381`), `modulator.target_remove`
  (re-advertises the matching command per route kind, `:452-463`), `modulator.instrument_target_set`
  (`ControlCommandsModulatorVoices.cpp:248-268`), `modulator.formula_set` / `modulator.trigger_set`
  (`ControlCommandsModulatorTools.cpp`, no route creation). All stay consistent: rack routes go through
  `target_set` + `modulationRouteFromArgs`, track routes through `instrument_target_set` + `instrumentRoute`,
  and the two are told apart by `route.track >= 0` in the resolver (`ControlModulationSupport.cpp:133`) and in
  the inverse record (`ControlCommandsModulatorRoutes.cpp:452`).
- **No collateral damage: old projects and saved data still load as before, and no new limit or check hits
  other callers.** No product file, header or schema was touched, so loading, saving and every caller behave
  exactly as before. The saved-route path is unchanged and is covered by
  `InstrumentRoutingTestParts1.h:426-450`: a `track` route round-trips and `findRoute` still distinguishes it
  from the equivalent rack address.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract.** See
  `src/core/ControlCommandsModulatorRoutes.cpp:142-158` (the closed schema with no `track`),
  `src/core/ControlVocabulary.cpp:60-67` and `src/core/ControlRegistry.cpp:255-259` (that schema is enforced
  before the handler), `src/core/ControlCommandsModulatorRoutes.cpp:179-185` (a track-shaped route is refused
  anyway), `src/core/ControlCommandsModulatorVoices.cpp:187-196` and `:248-268` (the track route's own builder
  and command), and `src/core/ControlModulationSupport.cpp:133` (the resolver already honours `route.track`).
  The executed control-socket probe above is the same fact seen at the wire.

## Unverified / limits

- I could not exercise the positive half live (`modulator.instrument_target_set` binding a track route) in the
  probe session: the run-foreground binary found no plug-ins, so `track.add type=instrument` produced a track
  with no instrument and `plugin.param_get` answered "target trk-10 carries no instrument" (logged in
  `logs/probe-target-set.log` from the first probe attempt). I did not set `LMMS_PLUGIN_DIR` (forbidden for
  this session). The positive half is therefore argued from code (`ControlCommandsModulatorVoices.cpp:187-196`,
  `:248-268`; `ControlModulationSupport.cpp:133`) and from the existing engine test
  `InstrumentRoutingTestParts1.h:426-450`, not from a live bind.
- No TSan run: not available on this box, and no concurrency-relevant code was changed.

## Other findings

- `tests/src/core/ControlModulatorCommandsTest.cpp:510-521` only checks the depth range of
  `modulator.instrument_target_set`; there is no command-level test that binds a track route end to end. Not
  fixed here (a bug-fix job must not add tests beyond its finding), but worth a separate task.
