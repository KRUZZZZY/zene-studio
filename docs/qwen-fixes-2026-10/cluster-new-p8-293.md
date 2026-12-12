FIXED

Cluster new-p8-293 — "Deeply nested paths bypass collaboration path checks"
(`src/core/CollabPolicy.cpp:139-155`, `pathLike()`).

## Verdict and evidence

REAL. `pathLike()` returned `false` once `depth > 4`, so a `path`-like key
nested deeper than four levels was reported path-free by
`hasPathLikeArgument()` (`src/core/CollabPolicy.cpp:192-195`) and the three
security gates that consume it let it through:

- `peerRoute()` (`src/core/CollabPolicy.cpp:220-224`) — a joined peer's
  command with a deeply nested path was forwarded instead of refused.
- `hostBroadcast()` (`src/core/CollabPolicy.cpp:232-240`) — the host streamed
  the command instead of resyncing.
- `editorRefusal()`/`hostRefusal()` (`src/core/CollabPolicy.cpp:267`,
  `:273-286`) — the host ran a peer's command naming a file.

`hasPathLikeArgument` is also consulted by the OSC bridge
(`src/core/OscBridge.cpp:370`) and controller scripts
(`src/core/ControllerScript.cpp:444`), so the one fix there closes the class
everywhere.

The finding's premise — "when a schema permits a nested argument" — was
audited: no registered command's schema currently accepts a path key at
depth > 4 (`objectSchema()` sets `additionalProperties: false`,
`src/core/ControlVocabulary.cpp:60-68`; nested `objectProperty()`/`arrayProperty()`
args are typed or opaque containers whose handlers re-validate, e.g.
`workflow.save` steps via `stepsRefusal`/`validateArgs`
`src/gui/ControlCommandsMacros.cpp:117`, `session.set_slot`
`follow_actions` via `followChainFromJson`
`src/core/ControlCommandsSessionFollow.cpp:239`). `browser.browse` forwards
`args` to a subcommand (`src/core/ControlCommandsBrowserNavigation.cpp:82-83`)
but its subcommands reject unknown keys. So no live exploit is claimed — but
the failing-open walk contradicts its own contract ("True when an argument
names a file", `include/CollabPolicy.h:86-87`) and is one wrapper command
away from a live bypass. The fix is fail-closed as the finding prescribes.

## Fix

`src/core/CollabPolicy.cpp:146`: `if (depth > 4) { return true; }`
(was `return false`), with the comment rewritten to state the contract.
Inspection still stops at four levels (cost bound unchanged); only
uninspectable input changes — treated as path-like rather than waved
through. Shallow arguments, including deeply-nested-but-inspectable
path-free ones, behave exactly as before. No control commands added;
nothing on the audio thread (this is control/socket/OSC plumbing);
no saved-data format touched.

## Regression test

`tests/src/core/CollabPolicyTest.cpp` — new slot `deepPathsFailClosed()`
(plus a small `nest()` builder helper), covering all three gates with the
finding's shape `{"a":{"b":{"c":{"d":{"e":{"path":...}}}}}}`, a shallow
path-free control case (still forwarded), and the deep path-free case
(past inspection, now refused). Deterministic, no timing.

## Commands and exit codes (copied from logs)

Builds and tests logged under
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-293.r1/logs/`:

- `cmake --build build --target CollabPolicyTest -j4` (RED, test written first,
  before the fix) → EXIT=0 (`build-2.log`)
- `ctest -R CollabPolicyTest --output-on-failure` from `build/tests` →
  EXIT=8 (`test-red.log`: `FAIL! CollabPolicyTest::deepPathsFailClosed()
  'hasPathLikeArgument(deepPath)' returned FALSE`, CollabPolicyTest.cpp:152)
- `cmake --build build --target CollabPolicyTest -j4` (after fix) → EXIT=0
  (`build-4.log`)
- `ctest -R CollabPolicyTest --output-on-failure` → EXIT=0 (`test-green2.log`)
- Step 4b proof: `git diff -- src/core/CollabPolicy.cpp > .../logs/fix.patch &&
  git apply -R .../logs/fix.patch` → EXIT=0; rebuild EXIT=0
  (`build-red2.log`); `ctest -R CollabPolicyTest` → EXIT=8 (`test-red2.log`);
  `git apply .../logs/fix.patch` → EXIT=0; rebuild EXIT=0 (`build-green3.log`);
  `ctest -R CollabPolicyTest` → EXIT=0 (`test-green3.log`)
- Sibling families (built first, then run): `cmake --build build --target
  ControlOscServerTest ControllerScriptTest CollabTransportTest -j4` →
  EXIT=0 (`build-siblings.log`); `ctest -R
  "CollabPolicyTest|CollabTransportTest|ControlOscServerTest|ControllerScriptTest|ControlCollab"
  --output-on-failure` → EXIT=0 (`test-siblings2.log`, 5/5 passed)
- `cmake --build build --target zene -j4` → EXIT=0 (`build-zene.log`)
- `python3 .../feature_check.py <worktree>` → EXIT=0 (`feature-check.log`):
  all 8 gates PASS (fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures,
  complexity, file-length), RESULT: PASS.

One intermediate note: the first GREEN run failed my own deep-clean
assertion ("forwarded" expected) because fail-closed semantics refuse
uninspectable shapes regardless of content — the test was corrected to
assert the designed behaviour (shallow-clean forwards, deep refuses);
the fail-before/pass-after proof above uses the corrected test.

## Self-check

Completion check `python3 .../submit_check.py <worktree> new-p8-293` →
RESULT: PASS (`submit-check-1.log`, EXIT=0); all five items PASS, nothing
left to fix. The "?" items, answered with evidence:

- **Red/green (exit codes).** Without the product change the test fails:
  `test-red.log` EXIT=8 and the step-4b pair `test-red2.log` EXIT=8
  (`'hasPathLikeArgument(deepPath)' returned FALSE`, CollabPolicyTest.cpp:152).
  With it: `test-green2.log` / `test-green3.log` EXIT=0. The 4b commands were
  `git apply -R fix.patch` → rebuild EXIT=0 → ctest EXIT=8; `git apply
  fix.patch` → rebuild EXIT=0 → ctest EXIT=0 (logs in the run folder).
- **Deterministic.** The test builds fixed `QJsonObject` shapes with a
  `nest()` helper and asserts pure policy functions
  (`hasPathLikeArgument`, `peerRoute`, `hostBroadcast`, `hostRefusal`) —
  no clocks, sleeps, threads, files or engine. Same inputs, same verdict.
- **At the cause, complete.** The only fail-open site is the `depth > 4`
  early return in `pathLike()` (`src/core/CollabPolicy.cpp:146`); all five
  callers of `hasPathLikeArgument` were checked — `peerRoute` (:220),
  `hostBroadcast` (:238), `editorRefusal` (:267) in this file, plus OSC
  (`src/core/OscBridge.cpp:370`) and controller scripts
  (`src/core/ControllerScript.cpp:444`) — and all benefit unchanged from
  the one-line fix. Sibling nested-replay paths (`workflow.save` steps,
  `browser.browse` forwards, `session.set_slot` follow actions) were
  audited and already re-validate per command (see audit above).
- **No collateral damage.** No files, formats or saved data are read or
  written; the change is one branch in an in-memory JSON walk.
  `ControlCollab` (full socket round-trip), `CollabTransportTest`,
  `ControlOscServerTest` and `ControllerScriptTest` all pass with the fix
  (`test-siblings2.log` EXIT=0), and `zene` rebuilds clean
  (`build-zene.log` EXIT=0). Shallow path-free arguments still forward —
  asserted in the test (`shallowClean` → `PeerRoute::Forward`); only
  shapes past the four-level inspection bound change, by design.
- **Verdict items.** Not ALREADY-FIXED/FALSE-POSITIVE — the bug is real at
  `src/core/CollabPolicy.cpp:143` (fail-open) pre-fix, fixed at :146.

## Other findings

None observed.
