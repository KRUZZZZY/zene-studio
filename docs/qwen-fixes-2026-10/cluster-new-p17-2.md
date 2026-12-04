FIXED

# new-p17-2 - `header_set` accepts hidden entries that cannot identify buttons

## Verdict: REAL, fixed at the cause

`window.header_set`'s handler is `setHeader` in `src/gui/ControlCommandsLayouts.cpp` (now `:289-322`;
before this change the function body sat at `:256-288`, so the finding's `:268` is that function). Before
the change it validated `extra[].command` only (the command exists; it takes no arguments) and then copied
`hidden` and `extra` into `ui/header` verbatim:

```cpp
for (const char* key : {"hidden", "extra"})
{
    if (args.contains(QLatin1String(key))) { doc.insert(QLatin1String(key), args.value(QLatin1String(key))); }
}
```

Nothing checked that a `hidden` entry is a string, so the call the finding names succeeds and persists a
value that cannot name a button. Reproduced on the unfixed binary over the control socket
(`logs/test-05-red-after-revert.log`, ctest EXIT=8):

- `window.header_set {"hidden": ["metronome", false]}` -> `{"ok": true, "result": {"hidden": ["metronome", false], "extra": []}}`
- `window.header_get` -> `hidden: ["metronome", false]`
- `window.header_set {"extra": [{"command": "transport.stop", "label": 5}]}` -> `{"ok": true, "result": {"extra": [{"command": "transport.stop", "label": 5}], "hidden": ["metronome", false]}}`

Why such a value has no effect: `ShellHeader::customise` (`src/gui/shell/ShellChrome.cpp:291-311`) reads
each entry with `name.toString()` (`:304`), so JSON `false` becomes `QString()` and hides nothing; a
non-string `label` becomes `QString()` at `:299` and `:300` silently falls back to the command id, so the
stored label is not the text the button shows. The junk stays in the config file after every start.

## The fix

- `src/gui/ControlCommandsLayouts.cpp:255-271` - `extraButtonProblem(const QJsonValue&)`: an added button
  is an object, its `command` is a string, and its `label`, when present, is a string.
- `src/gui/ControlCommandsLayouts.cpp:273-287` - `headerChoicesProblem(const QJsonObject&)`: every
  `hidden` entry is a string, and every `extra` entry passes `extraButtonProblem`.
- `src/gui/ControlCommandsLayouts.cpp:293-296` - `setHeader` returns `invalid_args` with that reason
  before it reads or writes anything.

Kept deliberately:

- The schema (`arrayProperty()` for both fields, `src/gui/ControlCommandsLayouts.cpp:395-398`) and the
  command description are unchanged. The registry can validate `items`, but the args schema and the
  description are pinned in `tools/mcp-zene-control/zene_control/commands_snapshot.json` for
  `window.header_set`; the fix must not move that canary, so validation lives in the handler.
- Empty arrays, an absent field, a string label, no label, and an empty-string command behave as before.
  `{"extra": [{"command": ""}]}` still answers `not_found` ("no command '' for a header button"), as does
  any `command` string that names no registry command.
- No new control command, no new undo step: the only write is the existing `gui::uistore::write`
  (`src/gui/ControlCommandsLayouts.cpp:318-322`), one step per call.

## Test matrix

| Path | Driven through the real binary (control socket) | Expected |
|---|---|---|
| normal | `{"hidden":["metronome"],"extra":[{"command":"transport.stop","label":"Halt"}]}` | ok; metronome hidden, button added; one `control.undo` restores both (existing `check_header`) |
| failure: hidden entry | `{"hidden":["metronome",false]}` | `invalid_args`; stored `hidden` and the header unchanged |
| failure: added button | `{"extra":[false]}`, `{"extra":[{"label":"Halt"}]}` | `invalid_args`, nothing added |
| failure: command/label type | `{"extra":[{"command":"transport.stop","label":5}]}`, `{"extra":[{"command":5,"label":"Five"}]}` | `invalid_args`, no `extra_transport.stop` button |
| exhaustion | none: the header's lists have no capacity limit (no `MaxLayouts`-style cap for the header) | n/a; empty arrays (`[]`, `{"extra":[]}`) are accepted |
| reconfiguration | after the refusals, `{"hidden":[],"extra":[{"command":"transport.stop","label":"Halt"}]}` | ok: the button comes back, the hide is undone |
| audio thread | not involved: the handler runs on the control thread; no render/process/play code in the diff | nothing allocates, locks or logs on the audio path |
| old data | a stored `ui/header` with junk still loads (`customise` unchanged) and undo restores the previous doc directly (`src/gui/UiConfigStore.cpp:56-58`), not through the handler | loads and restores exactly as before |
| platforms | only `QJsonValue::isString/isObject/isUndefined` (Qt 5.6+); no Qt-6-only API, no platform code | Qt 5.15 / MSVC / macOS unaffected |

The regression test is in the existing test for this area, `tests/control-customisation.py`
(`check_header_arguments`, `:227-257`, called at `:507`); the ctest is `ControlCustomisation`
(`tests/CMakeLists.txt:8213-8220`). It is deterministic: it asserts command replies and the stored state,
with no sleeps or wall-clock bounds.

## Commands and EXIT codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-2.r1/logs`.

| Command | Log | EXIT |
|---|---|---|
| baseline `ctest -R ControlCustomisation --output-on-failure` from `build/tests` | `test-01-baseline.log` | 0 (before any change) |
| RED: same ctest with the new test, no product change | `test-02-red.log` (ctest summary: 0% passed) / process output | 8 |
| `cmake --build build --target zene -j4` (fix) | `build-01-green.log` | 0 |
| `ctest -R ControlCustomisation --output-on-failure` | `test-03-green.log` | 0 |
| `QT_QPA_PLATFORM=offscreen python3 tests/control-customisation.py build/zene` (shows the 4 new checks `ok`) | `test-04-green-checks.log` | 0 |
| `git diff -- src/gui/ControlCommandsLayouts.cpp > logs/fix.patch` / `git apply -R logs/fix.patch` / `git apply logs/fix.patch` | `red-green-apply.log` | 0 / 0 / 0 |
| 4b RED: rebuild the reverted tree `cmake --build build --target zene -j4` | `build-02-reverted.log` | 0 |
| 4b RED: `ctest -R ControlCustomisation --output-on-failure` | `test-05-red-after-revert.log` | 8 |
| 4b GREEN: rebuild the restored tree | `build-03-restored.log` | 0 |
| 4b GREEN: `ctest -R ControlCustomisation --output-on-failure` | `test-06-green-restored.log` | 0 |
| GUI harness: `python3 logs/header_driver.py build/zene` (screenshots below) | `gui-harness-01.log` | 0 |
| gates: `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-01-feature-check.log` | 0 |
| `cmake --build build --target ShellHomesTest -j4` (header-button test, not built in this tree) | `build-04-shellhomes.log` | 0 |
| `ctest -R "^ShellHomesTest$" --output-on-failure` | `test-08-shellhomes.log` | 0 |

The first post-fix ctest run happened before the 4b round trip; the 4b RED (`test-05`) and GREEN
(`test-06`) runs are the ones the manifest names.

## GUI evidence

`logs/header_driver.py` starts the real `build/zene` through `tests/control_socket_harness.py`, drives
`window.header_set` over the socket, and captures the main window with the product's own
`window.screenshot` (`src/gui/ControlCommandsShell.cpp:392-430`):

- `logs/header-2-after-refused.png` (sha256
  `f17856110349d151c72462604f95b2bab9e43f46494ddd5469b9fb0db4b290c5`): the call the finding names,
  `{"hidden": ["metronome", false]}`, answered `invalid_args` ("'hidden' holds a value that is not a
  button name") and the metronome button is still in the header.
- `logs/header-3-after-hide.png` (sha256
  `e6504a52a70db9298aee26088d9815d501e7103e3c182464f110d3130b90c12e`): after the legitimate
  `{"hidden": ["metronome"]}` the same strip no longer shows the metronome button - the command still
  works, so picture 2 shows a refusal and not a broken header.
- The same two states as crops of the header strip:
  `logs/header-strip-2-after-refused.png` (sha256
  `3a9dc131242e89ef536e2ad7dc39ac559d8e80537191664a0a58fb8465a65f0a`) and
  `logs/header-strip-3-after-hide.png` (sha256
  `93356ef7bb3e1bf441b7b2b5e514574df6d474d87174faae42de2fb32d19a133`), both `magick header-N.png
  -crop 1600x80+0+0 +repage` of the files named above.

I opened all four images: in picture 2 the metronome icon is the right-most header icon; in picture 3 it
is gone and the export icon is last.

The header's own menu (`src/gui/shell/ShellChrome.cpp:392-415`) sends only `QJsonArray::fromStringList`
names (`:412-413`), so it cannot produce the value in the finding; the socket is the only path that can.
The changed entry point is the command handler, and the harness drives exactly that against the real
binary.

## Gates

`feature_check.py` (`gate-01-feature-check.log`, exit 0):

```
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

This table is `gate-01-feature-check.log`, run before the report file existed. After the commit,
`submit_check.py` re-ran the same gates and reported `PASS gates (feature_check.py)`
(`logs/submit-02-after-commit.log`, SUBMIT_EXIT=0).

Registration: `src/gui/ControlCommandsLayouts.cpp` is already fork-new in `tests/fork-sources.txt:2396`;
`tests/control-customisation.py` is an existing fork test (no new file). No `tests/upstream-modifications.txt`
row is needed: no inherited file is touched.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted with
  `git apply -R logs/fix.patch` (EXIT=0), rebuilt (`build-02-reverted.log`, EXIT=0),
  `ctest -R ControlCustomisation` -> `test-05-red-after-revert.log` EXIT=8 with
  `a hidden entry that is not a button name is refused and the choices are kept (...)` and
  `an added button whose command or label is not a string ...` failing. Re-applied with
  `git apply logs/fix.patch` (EXIT=0), rebuilt (`build-03-restored.log`, EXIT=0), same ctest ->
  `test-06-green-restored.log` EXIT=0.
- **The test is deterministic.** It asserts command replies and stored state only: no sleeps, no
  timestamps, no wall-clock bounds. The harness's readiness wait (`H.wait_ready`) is the existing seam
  every socket test uses, not a timing assertion in this check. `logs/test-02-red.log` and
  `logs/test-05-red-after-revert.log` fail on the same three checks, and `test-03`/`test-04`/`test-06`
  pass on every rerun.
- **The fix is at the cause and complete; callers and siblings checked.** The only production caller of
  `window.header_set` is `src/gui/shell/ShellChrome.cpp` (`:371-372` add a button, `:382-383` remove one,
  `:408-413` the header menu's hide toggle) and it always sends strings (`QJsonArray::fromStringList`) and
  `{command, label}` objects, so it keeps passing. The other path into the same function is the command
  undo: the inverse carries the previous arrays and `control.undo` restores them by writing the previous
  doc directly (`src/gui/UiConfigStore.cpp:56-58`), so it does not go through the new checks. The wider
  type is free-form (`objectProperty()` result), and `window.header_get` returns the stored doc plus
  `buttons` unchanged. The sibling commands in the same file (`window.layout_*`, `window.detach/attach`,
  `window.header_get`) take no arrays of names and are untouched; `window.*` has 49 commands, so it is not
  a small sibling set to reconcile.
- **No collateral damage.** Old configs load as before: `ShellHeader::customise`
  (`src/gui/shell/ShellChrome.cpp:291-311`) is unchanged and still coerces whatever `ui/header` holds, and
  undo restores the previous doc directly (`src/gui/UiConfigStore.cpp:56-58`), bypassing the handler. The
  check only refuses NEW writes through the command, and nothing in the tree sends a non-string `hidden`
  entry or a non-string `label` (the only callers are the ones listed above and the test). No limit was
  added, so no caller can exceed it.
- **ALREADY-FIXED / FALSE-POSITIVE do not apply:** the verdict is FIXED; the unfixed behaviour is shown
  above from `logs/test-05-red-after-revert.log` and the pre-fix code.

## Other findings

- `ctest -R "^ShellHomesTest$"` cannot run until the target is built: the binary is not present in this
  build tree (`logs/test-07-shellhomes.log`, ctest "Not Run", EXIT=8). After
  `cmake --build build --target ShellHomesTest -j4` it passes (`test-08-shellhomes.log`, EXIT=0). This is
  a build-tree fact, not a regression from this fix.
- `{"extra": [{}]}` used to answer `not_found` ("no command '' for a header button"); it now answers
  `invalid_args` ("an added header button needs a 'command' naming a registry command"). Both refuse and
  write nothing, but the error kind for a missing command field changed with the validation the finding
  asked for.
