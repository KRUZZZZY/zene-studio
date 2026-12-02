FIXED

# cluster new-p14-58 — `settings.set` accepts malformed config keys (BUG 11)

Verdict: **FIXED**. `splitKey()` checked only that the key held a slash, so `ui/bad key` and `ui/x/y`
reached `ConfigManager` and its XML writer, which wrote the offending name verbatim — the config file then
no longer parsed at the next start. The class and the attribute are now validated as config names before
any write, and the malformed keys are refused with `invalid_args`.

## The bug, as it was (file:line)

- `src/core/ControlCommandsSettings.cpp:58-71` (pre-fix): `splitKey()` rejected only a missing slash and a
  slash at either end, then handed `key.left(slash)` / `key.mid(slash + 1)` to the caller unchanged.
- `src/core/ControlCommandsSettings.cpp:183-201` (pre-fix): the `settings.set` handler called `splitKey()`,
  then `configValue()` and `writeSetting()` with whatever came back. `settings.get` (line 158) took the same
  path.
- `src/core/ControlCommandsSettings.cpp:99-107`: every write of the group ends in
  `ConfigManager::inst()->setValue(cls, attribute, value)` + `saveConfigFile()`.
- `src/core/ConfigManager.cpp:676-684` (writer, unchanged): `doc.createElement(it.key())` writes the class
  as an element name and `n.setAttribute(first, second)` writes the attribute as an attribute name, with no
  validation of either.
- `src/core/ConfigManager.cpp:556-578`: a config file that does not parse is marked `m_configUnreadable`
  and its settings are **not** loaded; `src/core/ConfigManager.cpp:662-667` then refuses to write the file
  again, so a file broken this way stays broken and every setting in it is lost.

REAL, not a false positive: the pre-fix run below (`test-5-red.log`) shows `settings.set` answering `ok`
for `ui/bad key`, `ui/x/y`, `ui/a:b` and `bad class/x`, and the config file it had just written holding
`x/y="1"`.

## The fix

`src/core/ControlCommandsSettings.cpp`:

- New `isConfigName()` (`:63-74`): empty is not a name; the first character must be a letter or `_`; the rest
  may hold letters, digits, `_`, `-` and `.` — the characters every config key in the codebase uses, and a
  subset of what an XML element/attribute name may hold. A space, a second `/` and a namespace `:` are out.
- `splitKey()` (`:77-104`): after the existing structural check, both halves go through `isConfigName()`; a
  failure is `ControlErrorKind::InvalidArgs` with a message that names the format (`:91-100`). The output
  parameters are only written on success, as before.

Nothing else changed: no command id, schema or description was touched (the `ControlCommandsSnapshot`
canary is unchanged and passes), no new file, no `ConfigManager` change — so GUI code that writes its own
keys through `ConfigManager` directly (`src/gui/ArrangerNavigator.cpp:419`,
`src/gui/ArrangerRulerLanes.cpp:183`, `src/gui/shell/Shell.cpp:506`, `main.geometry`, `shell.layout`) is
untouched.

## Test matrix

| path | case | covered by |
| --- | --- | --- |
| normal | a well-formed key is written and reads back (`ui/printnotelabels` = `1`) | `aMalformedConfigKeyIsRefused` |
| failure | `ui/bad key`, `ui/x/y`, `ui/a:b`, `bad class/x` refused with `invalid_args`, by `settings.set` **and** `settings.get` | same test |
| failure (old) | `ui/`, `/x`, `ui` still refused as before | same test |
| reconfiguration | the config file still parses (`QDomDocument::setContent`) after the refused writes, i.e. the next start can read it | same test |
| exhaustion | none — the command has no count or size limit, so there is nothing to exhaust | — |
| audio thread | none — `settings.*` is a control command, never called from process/render code (`requiresEngine=false`, `ConfigManager` only) | — |
| platforms | `QChar::isLetter()/isLetterOrNumber()` and `QString` only; no Qt-6-only API, no POSIX path, no `windows.h` name | full build of `zene` + `CustomAccessTest` |

## Regression test

`tests/src/core/CustomAccessTest.cpp:208-211` declares the slot; `tests/src/core/CustomAccessTest.cpp:75-87`
adds the two small helpers (`setKeyError`, `getKeyError`); `tests/src/core/CustomAccessTestParts1.h:373-412`
is the test. It uses the test's own config file: `initTestCase()` already redirects `HOME` and calls
`ConfigManager::inst()->loadConfigFile(m_dir/zene.xml)` (`CustomAccessTestParts1.h:30-31`), so the write that
the bug performs lands in a throw-away file, never in a developer's config. Deterministic: no clock, no
sleep, no thread — it calls the registered commands and reads the file back.

## Commands and exit codes (all logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-58.r1/logs)

Baseline before any edit:

- `cmake --build build --target CustomAccessTest -j4` → `build-4-baseline.log`, `BUILD=0`
- `cd build/tests && ctest -R CustomAccessTest --output-on-failure` → `test-4-baseline.log`, `TEST=0`

RED — the test, no product change:

- `cmake --build build --target CustomAccessTest -j4` → `build-5-red.log`, `BUILD=0`
- `cd build/tests && ctest -R CustomAccessTest --output-on-failure` → `test-5-red.log`, `TEST=8`:
  `FAIL! : CustomAccessTest::aMalformedConfigKeyIsRefused() 'accepted.isEmpty()' returned FALSE.
  (settings.set/settings.get accepted: ui/bad key, ui/x/y, ui/a:b, bad class/x; the config file now holds:
  ... x/y="1"/> ...)`
- `./CustomAccessTest aMalformedConfigKeyIsRefused` (same tree, for the bare slot) — not needed: ctest's
  output above names the slot.

GREEN — fix applied:

- `cmake --build build --target zene CustomAccessTest -j4` → `build-6-green.log`, `BUILD=0`
- `cd build/tests && ctest -R CustomAccessTest --output-on-failure` → `test-6-green.log`, `TEST=0`
  (`1/1 Test #398: CustomAccessTest ... Passed 1.48 sec`)
- `./CustomAccessTest aMalformedConfigKeyIsRefused` → `test-6b-green-slot.log`, `EXIT=0`
  (`PASS : CustomAccessTest::aMalformedConfigKeyIsRefused()`)

4b — prove the test catches the bug (product hunk only):

- `git diff -- src/core/ControlCommandsSettings.cpp > .../fix.patch` → `EXIT_DIFF=0` (53 lines)
- `git apply -R .../fix.patch` → `EXIT_REVERSE_APPLY=0`
- `cmake --build build --target zene CustomAccessTest -j4` → `build-7-revert.log`, `BUILD=0`
- `cd build/tests && ctest -R "CustomAccessTest|ControlStableIdsSlice2" --output-on-failure` →
  `test-8-revert.log`, `TEST=8`; `FAIL! : CustomAccessTest::aMalformedConfigKeyIsRefused() ... (Loc:
  [../../tests/src/core/CustomAccessTestParts1.h(400)])`
- `git apply .../fix.patch` → `EXIT_APPLY=0`
- `cmake --build build --target zene CustomAccessTest -j4` → `build-8-restore.log`, `BUILD=0`
- `cd build/tests && ctest -R "CustomAccessTest|ControlStableIdsSlice2" --output-on-failure` →
  `test-9-restore.log`, `TEST=8`: `1/2 Test #398: CustomAccessTest ... Passed 1.39 sec`; the only failure
  is `ControlStableIdsSlice2`, which fails identically with and without the patch (see Other findings).

Family:

- `cd build/tests && ctest -R "CustomAccessTest|ControlCommandsSnapshot|ControlStableIds" -j2
  --output-on-failure` → `test-7-green-family.log`, `TEST=8`: `CustomAccessTest` Passed,
  `ControlCommandsSnapshot` Passed, `ControlStableIds` Passed; `ControlStableIdsSlice2` Failed (pre-existing,
  LADSPA host plugin not in this build tree).

Gates:

- `FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3
  /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` → `gates-1.log`, `GATES=0`,
  `RESULT: PASS` (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
  no-tautology, doc-figures, complexity "no new item in your files", file-length "no new item in your
  files").

## Completeness: every caller and sibling

- **`splitKey()` callers**: `settings.get` (`:189`), `settings.set` (`:232`), and `settingJson()`
  (`:113`, used by `settings.get`/`settings.set`/`midi.device_list`, its call at `:119`). All three get the
  same rule; the only literals `settingJson()` is called with are `audioengine/mididev` and the key the two
  commands pass in.
- **`settings.get`**: previously answered `present:false` for `ui/bad key`; it now refuses it the same way
  `settings.set` does. That is the consistency the shared splitter is for, and no legitimate key is
  affected — no config key in the tree holds a space, a second slash or a colon.
- **`settings.import` / `settings.preset_*`** (`src/core/ControlCommandsSettingsPresets.cpp:168-182`, the
  `known()` filter at `:118-122`, applied at `:174`): they
  only accept keys from the fixed catalogue (`known()`), so a malformed name from a backup file was already
  rejected; unchanged.
- **`audio.device_set`** (`:343-423`) writes the literal pair `audioengine` / `audiodev` and never calls
  `splitKey()`; unchanged.
- **`midi.device_list`** reads `audioengine/mididev` through `settingJson()` — a well-formed literal that
  passes the new check.
- **`app.whats_new`, `app.update_check_set`, `midi.retro_capture_*`, browser/assistant writes**: literals
  like `ui/whatsnewseen`, `ui/updatecheck...`, `midi/retrocapture`, written straight through
  `ConfigManager`; not on this path.
- **Siblings in the command files** (`settings.*`, `audio.*`, `midi.*`, `app.*` as listed by the submit
  check): `app.about/ask/help/online_help/task_cancel/tasks/tour/tours/update_check_get/run/set/version/
  whats_new` and `audio.device_list/device_set` do not take a config key from the client (or take it as a
  validated device name), `audio.io_*`, `audio.test_tone*`, `midi.clients_list`, `midi.reconnect_*`,
  `midi.retro_capture_*`, `settings.search/export/import/preset_*` likewise never split a client-supplied
  key. Only `settings.get`/`settings.set` do, and both are covered.

## No collateral damage

- `ConfigManager` is untouched, so saved config files, old projects and the `paths`/`recentfiles`/
  `favoriteitems` sections load and save exactly as before; the new test additionally asserts a real key
  (`ui/printnotelabels`) still writes and reads back.
- No limit was added — only a character rule for names that the XML format cannot hold. No legitimate key in
  the tree is refused (the whole suite still passes, including the settings and preset tests that write
  `ui/printnotelabels`, `ui/scale`, `undohistory/persist` and the catalogue).
- Undo: the refusal happens before `control::addUndoStep`, so a refused write records no step and the
  successful path is unchanged (still one action step).
- No control command was added, so `ControlCommandsSnapshot` is unchanged and passes.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
   `git apply -R fix.patch` (EXIT 0), rebuild (BUILD=0), `ctest -R CustomAccessTest` → `TEST=8`, and the
   slot fails at `CustomAccessTestParts1.h(400)` (`test-5-red.log`, `test-8-revert.log`). Restored:
   `git apply fix.patch` (EXIT 0), rebuild (BUILD=0), `ctest -R CustomAccessTest` → `TEST=0`
   (`test-6-green.log`, `test-9-restore.log`).
2. **The test is deterministic.** It injects nothing time-based: no `QTest::qWait`, no sleep, no thread, no
   network. It drives the registered commands and reads `ConfigManager::inst()->configFile()` back; the
   ConfigManager redirection to `m_dir/zene.xml` is done once in `initTestCase()` (line 30-31) and the temp
   dir comes from `QTemporaryDir m_dir`. Values are compared as strings; the only mutable input
   (`ui/printnotelabels`) is saved and restored inside the test.
3. **The fix is at the cause and complete.** `splitKey()` is the one function that turns a client key into a
   class and an attribute, and it now validates both halves for every caller (`settings.get`,
   `settings.set`, `settingJson()`); the catalogue-based writers cannot receive a client key at all. See
   "Completeness" above for each caller and sibling.
4. **No collateral damage.** `ConfigManager`, the config format and every saved file are unchanged; the
   check refuses only names the XML writer cannot hold, and the test proves a real setting still round-trips.
   The full `CustomAccessTest` suite (25 slots, including the settings backup/restore/preset and scale-file
   cases) passes.
5. **ALREADY-FIXED / FALSE-POSITIVE**: not claimed — the verdict is FIXED, with the pre-fix run as evidence.
6. **Sibling commands** (`app.about`, `app.ask`, `app.help`, `app.online_help`, `app.task_cancel`,
   `app.tasks`, `app.tour`, `app.tours`, `app.update_check_get/run/set`, `app.version`, `app.whats_new`,
   `audio.device_list`, `audio.device_set`): none of them splits a client-supplied config key. `app.*` write
   their own literal `ui/*` keys through `ConfigManager` or read only; `audio.device_set` validates the
   *device name* (`AudioEngine::isAudioDevNameValid`) and writes the literal `audioengine/audiodev`; the
   remaining `audio.*`/`midi.*`/`settings.*` commands are listed in "Completeness". All of them are also
   swept by the passing `CustomAccessTest` and `ControlCommandsSnapshot`.

## Other findings

- `ControlStableIdsSlice2` fails in this build tree both with and without this patch:
  `plugin.load` answers `not_found` — "the LADSPA host plugin 'ladspaeffect' is not in this build"
  (`build/plugins/ladspaeffect.so` does not exist in the configured build tree). Reproduced in
  `test-7-green-family.log` and `test-8-revert.log`. Not touched here.
- The run's log folder already held `build-1..3` and `test-1..3` from an earlier, different attempt
  (`CustomAccessTest` / `CustomAccess` work). This job's logs start at `build-4` / `test-4`.

## Completion check

`FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3
/home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-58` →
`submit-1.log`, `SUBMIT=0`:

```
PRE-SUBMIT CHECK for new-p14-58
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p14-58.md
  PASS  tests added or changed - tests/src/core/CustomAccessTest.cpp, tests/src/core/CustomAccessTestParts1.h
  PASS  gates (feature_check.py)
RESULT: PASS - submit
```

No FAIL item; the six ASK items are answered in `## Self-check` above (items 1-6; item 6 answers the sibling
list `app.about, app.ask, app.help, app.online_help, app.task_cancel, app.tasks, app.tour, app.tours,
app.update_check_get, app.update_check_run, app.update_check_set, app.version, app.whats_new,
audio.device_list, audio.device_set`).
