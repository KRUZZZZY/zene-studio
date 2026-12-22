FIXED

## Verdict
REAL. `missingdevices::describe()` built `MissingDevice::identity` by concatenating the raw module
name, each key attribute as `key=value`, and format tokens (`plugin=`/`component=`/`file=`) joined
with `;` — a non-injective encoding. Two different key-attribute maps (or a path/component carrying
delimiters) therefore produced the same identity string, which is exposed to external consumers via
`MissingDevice::toJson()` → `project.open`/`project.get_state` `missing_devices`.

## Evidence (current code, before fix)
- `src/core/MissingDevices.cpp:192` (pre-fix) — `QStringList identity{moduleName};` raw module name.
- `src/core/MissingDevices.cpp:193` (pre-fix) — `identity << it.key() + QLatin1Char('=') + it.value();`
- `src/core/MissingDevices.cpp:198` (pre-fix) — `d.identity = identity.join(QLatin1Char(';'));`
  → `{a="x;b=y"}` and `{a="x",b="y"}` both yield `mod;a=x;b=y`.
- `src/core/MissingDevices.cpp:145,157,163` (pre-fix) — `plugin=`/`component=`/`file=` tokens appended
  equally unescaped; `include/MissingDevices.h:52` documents `identity` as the recovery identifier,
  and `src/core/MissingDevices.cpp:57` + `src/core/ControlCommandsProjectFiles.cpp:55` emit it in JSON.

Red run (before fix, final test form): `identityIsUnambiguous` failed with
`'a=x;b=y collided with a=x,b=y'` / AU-token collision; identities equalled e.g. `mod;a=x;b=y`.

## Fix
`src/core/MissingDevices.cpp` — one `identityField()` helper (length-prefixed field: `<len>:<field>`),
applied at the single construction site in `describe()` and in every `namedFor`/`namedVst` token:
- module name: `identityField(moduleName)` (`src/core/MissingDevices.cpp:200`)
- key attributes: `identityField(key) + '=' + identityField(value)` (`:201`) — key and value encoded
  separately, so `a=b`/`x` vs `a`/`b=x` also differ (a whole-field prefix alone still collides there).
- appended tokens: `identityField("plugin="+file)`, `identityField("component="+component)`,
  `identityField("file="+attrs["file"])` (`:153,:165,:171`).

Length-prefixed fields are uniquely parseable, so distinct (module, attrs, tokens) triples map to
distinct identity strings. `identity` is derived on demand and only surfaced in JSON
(`MissingDevices.cpp:57`, `ControlCommandsProjectFiles.cpp:55`); it is never written into the `.mmp`
(original XML preserved separately), so saved projects load exactly as before. The GUI notice path
(`noticeText`, `MissingDevices.cpp:262`) never reads `identity`. No realtime-thread, undo or
control-command changes; no header change.

## Regression test
`tests/src/core/MissingDevicesPreserveTest.cpp` — `identityIsUnambiguous()` calls
`missingdevices::describe()` directly on parsed `<instrument>` elements and asserts the four
collision pairs differ: value (`a="x;b=y"` vs `a="x",b="y"`), name (`a=b="x"` vs `a="b=x"`),
AU `component=` token, and VST `plugin=` path. Deterministic; no sleeps/timing; no project load.

Note on iterations (for honesty): an earlier whole-field length-prefix draft still collided on the
name case (`3:mod;5:a=b=x` both sides) — that failure is what forced the separate key/value encoding.
Two intermediate test forms were also broken (a `Q_ASSERT`-guarded `setContent`, which compiles out,
and a `QString::arg` template form) and were corrected; the final form was re-proven RED/GREEN below.

## Commands and EXIT codes
Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-79.r1/logs`

- RED (initial test form, before fix): `cmake --build build --target MissingDevicesPreserveTest -j4` → EXIT=0 (`build-2.log`); `ctest -R '^MissingDevicesPreserveTest$' --output-on-failure` (from `build/tests`) → CTEST_EXIT=8 (`test-red-3.log`): `identityIsUnambiguousForKeyAttributes` and `…ForAttributeNames` FAIL (`mod;a=x;b=y`, `mod;a=b=x`).
- GREEN (whole-field draft): test still failed the name case (`3:mod;5:a=b=x`) → separate key/value encoding.
- GREEN (final): `cmake --build build --target zene MissingDevicesPreserveTest -j4` → EXIT=0 (`build-3.log`/`build-4.log`); `ctest -R '^MissingDevicesPreserveTest$' --output-on-failure` → CTEST_EXIT=0 (`test-green-3.log`, `test-green-7.log`, `test-green-8.log`, `test-green-9.log`).
- Family: `ctest -R '^(MissingDevicesPreserveTest|MissingDevicesRound2Test)$' --output-on-failure` → CTEST_EXIT=0 (`test-family-5.log`; `MissingDevicesRound2Test` target built first, `build-round2.log` EXIT=0).
- 4b proof (final test form): `git diff -- src/core/MissingDevices.cpp > logs/fix.patch` → DIFF_EXIT=0; `git apply -R logs/fix.patch` → APPLY_REV_EXIT=0 (`apply-rev4.log`); rebuild → BUILD_EXIT=0 (`build-4b-red4.log`); `ctest -R '^MissingDevicesPreserveTest$'` → CTEST_EXIT=8 (`test-4b-red4.log`, new identity cases FAIL without fix); `git apply logs/fix.patch` → APPLY_FWD_EXIT=0 (`apply-fwd4.log`); rebuild `zene MissingDevicesPreserveTest MissingDevicesRound2Test` → BUILD_EXIT=0 (`build-4b-green4.log`); family ctest → CTEST_EXIT=0 (`test-family-5.log`).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` → EXIT=1 first (`feature-check-1.log`/`feature-check-2.log`/`feature-check-3.log`: only `file-length` FAIL on the test file at 532→512→508 code lines), then EXIT=0 after consolidating the test (`feature-check-4.log`: all 8 rows PASS, `RESULT: PASS`).

## Self-check
- Verdict with evidence: REAL, cited above (`MissingDevices.cpp:192-198` pre-fix; RED log).
- Fails-without-fix / passes-with-fix: proven by the 4b revert/reapply cycle with the final test (CTest_EXIT=8 red, 0 green) — see commands.
- Cause fixed, siblings consistent: module name, every key attribute (key and value separately), and
  the three appended tokens all go through `identityField()` at the single `describe()` construction
  site; `collect()` routes all callers through `describe()`, so no sibling path remains unescaped.
- Collateral: `identity` is on-demand only and never saved into `.mmp` (original XML preserved
  separately); old projects load unchanged. External JSON consumers see the new length-prefixed form
  instead of the legacy `mod;k=v;…` string — intended, as the legacy string was ambiguous.
- Realtime/undo/commands: none touched (pure string construction on load/control path; no new
  control commands).
- Gates: `feature_check.py` EXIT=0, all rows PASS (`feature-check-4.log`).
- Registration: no new product file; test file already registered (`tests/fork-sources.txt:3483`),
  product/header unchanged in registration terms (`.cpp` body only), so nothing to add.

## Other findings
None.
