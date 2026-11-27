FALSE-POSITIVE

# Cluster 4796: "Sends into buses default to post-fader"

## Verdict

The finding says `mixer.send_to` turns an omitted `pre_fader` into `false`, and that this
defeats the engine's pre-fader default for sends into a bus. The handler does pass
`false`, but the engine does not treat that value as a request for post-fader. The engine
applies the bus rule itself, on every call, whatever flag it is given. A send into a bus
ends up pre-fader when `pre_fader` is omitted. No product code was changed.

## Evidence (file:line, read this session)

- Handler: `src/core/ControlCommandsMixerRoutes.cpp:145` reads
  `args.value("pre_fader").toBool(false)`, and `:149` calls
  `mixer->createChannelSend(fromIndex, toIndex, amount, preFader)`.
- The engine rule: `src/core/Mixer.cpp:1656-1658`:
  `// Phase D: sends to a parallel bus are pre-fader by default ... (spec 5.5)` and
  `const bool routePreFader = preFader || to->isBus();`.
  The caller's flag only widens the result. It can never make a bus send post-fader.
  That `routePreFader` is used on both paths: `Mixer.cpp:1670` (update of an existing
  route) and `Mixer.cpp:1677` (a new route). So `false` and "not given" give the same
  result. The engine's own default for `createChannelSend` is also `false`, so the
  handler's explicit `false` is identical to the omitted-argument case.
- The documented contract matches: `src/core/ControlCommandsMixerRoutes.cpp:31-35`
  ("A send to a bus is pre-fader by default, which is the engine's own rule
  (Mixer::createChannelSend)") and `docs/RELEASE-NOTES-v0.3.0-alpha.md:556`.
- The wire test states the same thing: `tests/control-routing-commands.py:306-324`,
  `check_bus_prefader_rule`, calls `mixer.send_to` with no `pre_fader` into a bus and
  asserts `pre_fader is True`. I did not get a usable run of this script (see below).
- The undo record is not affected: the recorded step carries `preFader=false`
  (`ControlCommandsMixerRoutes.cpp:148`), but redo goes through the same
  `Mixer::createChannelSend` (`ControlReversibilityTableRouting.cpp:134`), so it is
  forced pre-fader again by the same rule.
- Engine-level test of exactly the reported scenario:
  `tests/src/core/MixerRoutingBackwardCompatTest.cpp:520-532`
  (`aPostFaderSendToABusSurvivesSaveLoad`) calls `mixer->createChannelSend(1, bus, 0.8f)`
  with the default `preFader=false` into a bus and asserts
  `send->preFader()` ("a new bus send is pre-fader by default (spec 5.5)").

Not covered by a change: an explicit `pre_fader:false` into a bus is also forced
pre-fader by the engine. That is the engine's rule and is outside this finding. A
post-fader bus send exists only if set on the route directly, as that test does at `:533`.

## Commands run (copied from my logs)

- `cmake --build build --target MixerRoutingBackwardCompatTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?`
  -> EXIT=0
- `cd build/tests && ctest -R MixerRoutingBackwardCompat --output-on-failure -V > .../logs/test-1.log 2>&1; echo EXIT=$?`
  -> EXIT=0. 1 of 1 test passed, and `aPostFaderSendToABusSurvivesSaveLoad` shows PASS
  (log line 32).
- `cd tests && QT_QPA_PLATFORM=offscreen python3 control-routing-commands.py ../build/zene > .../logs/routing-py-1.log 2>&1; echo EXIT=$?`
  -> EXIT=1. The script died with an `IndexError` in `check_chain_fallback`
  (`control-routing-commands.py:213`, `loaded[0]`, an empty device list on this box)
  before it reached the bus check. This is unverified for that check. It is an
  environment problem unrelated to this finding. The verdict rests on the code lines
  above and on the C++ test.

No regression test was added and no fix was made, because there is no defect. No product
file changed, so no registration or proof-of-red/green step applies.

## Other findings

- `tests/control-routing-commands.py` can crash with `IndexError` at line 213 when the
  device load returns an empty list (in this environment). Not touched.

Delegation: Haiku ran the python script and the build + ctest runs (and reported their exit
codes, which I confirmed against the logs); I did the reading, the verdict and this report.
