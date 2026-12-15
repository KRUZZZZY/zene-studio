FIXED

# cluster new-p14-58 — `settings.set` accepts malformed config keys (BUG 11)

Verdict: **FIXED**. Round 1 fixed the reported bug; round 2 closes the two points that were sent back
(the Unicode names Qt rejects, and valid names with combining marks) and removes the Qt-6.12-only reliance
from the check. Every result below is from a run of this session; the round-1 logs are named where they are
cited.

## The bug (file:line, unchanged since round 1)

- `src/core/ControlCommandsSettings.cpp:58-71` at the base commit: `splitKey()` rejected only a missing
  slash and a slash at either end, so `ui/bad key` and `ui/x/y` reached `ConfigManager` unchanged.
- `src/core/ConfigManager.cpp:676-684`: the writer builds `doc.createElement(it.key())` and
  `n.setAttribute(first, second)` with those strings, verbatim.
- `src/core/ConfigManager.cpp:556-578`: a config file that no longer parses is not loaded, and
  `src/core/ConfigManager.cpp:662-667` then refuses to write it again — every setting in it is lost.

REAL, not a false positive: with the base product code the new test fails with
`settings.set/settings.get accepted: ui/bad key, ui/x/y, ui/a:b, bad class/x, ª/x, ui/a², ui/́a` and the
config file it had just written holding `́a="1"` (`test-5-red.log`, `TEST=8`).

## The fix, as it stands now

`src/core/ControlCommandsSettings.cpp`:

- `isConfigName()` (`:64-83`): the namespace colon is refused outright, and otherwise the **XML parser**
  decides. The candidate is parsed as `<NAME/>` by `QXmlStreamReader` (`:73`) and accepted only when the
  parser read the candidate back unchanged as the element name with no attributes (`:80`). Unicode character
  categories are neither sufficient (U+00AA is a letter but not an XML name character) nor necessary (a
  combining mark is an XML name character although it is neither letter nor number).
- `splitKey()` (`:85-112`): both halves go through it (`:100`) and are refused with
  `ControlErrorKind::InvalidArgs` and a message that names the format (`:101-107`); the outputs are written
  only on success.
- No command id, schema or description changed, so `ControlCommandsSnapshot` is untouched and passes
  (`test-4-green-family.log`).

Why not `QDomDocument::createElement()` (the form of the QA correction at `c35e3a7f92`): the Qt 6.12 docs
say createElement's handling of an invalid name "is governed by `QDomImplementation::InvalidDataPolicy`", and
that `ReturnNullNode` is "the default value since Qt 6.12" while before it `AcceptInvalidChars` was the
default (`qdomdocument.html`, `qdomimplementation.html`, Qt 6.12 docs read through the Qt documentation
tools this session). On the Qt 5.15 CI leg that check accepts every name, so the fix would be a no-op and
the regression test would fail there. `QXmlStreamReader` (`hasError()` / `name()`) behaves the same in Qt 5
and Qt 6 and applies the same name production, and the read-back comparison closes the case where a
candidate is really markup (`a b="1"` parses as an element named `a`).

## Round 2 — the send-back points, each with its evidence

### [not-fixed] the validator accepted Unicode names Qt rejects

Round 1's check was `QChar::isLetterOrNumber()` plus `_-.`, so `ª/x` (U+00AA, a letter) and `ui/a²`
(U+00B2, a number) passed and `saveConfigFile()` silently dropped them from the file. Proven by running the
current test against the round-1 product file (`git show 5bb95af4b4:src/core/ControlCommandsSettings.cpp`,
copied in, rebuilt): `test-2-red-round1.log`, `TEST=8`,
`FAIL! : ... 'accepted.isEmpty()' returned FALSE. (settings.set/settings.get accepted: ª/x, ui/a² ...)`.
The test now lists both (`tests/src/core/CustomAccessTestParts1.h:388-389`) plus a combining mark in the
name-start position (`:390`, a mark cannot start a name), and the current code refuses all three
(`test-3-green.log`, `TEST=0`).

### [regression] valid names with combining marks were refused

Round 1 rejected them because a combining mark is neither `isLetter()` nor `isLetterOrNumber()`. The test
now writes `ui/a<U+0301>` (a letter followed by a combining acute, a valid XML name), reads it back, and
requires that it reached the file verbatim and that the file still parses
(`tests/src/core/CustomAccessTestParts1.h:413-424`). Green in `test-3-green.log`; the round-1 code fails the
same assertion (its check cannot accept U+0301).

### the check no longer depends on the Qt version

Covered above: `QXmlStreamReader` in both Qt 5 and Qt 6, quoted Qt 6.12 doc evidence for why the QDom form
is not portable. This box is Qt 6.12.0 (`test-1-head.log` header), where both forms agree — HEAD before this
round's change passed here (`test-1-head.log`, `TEST=0`) and passes after it (`test-3-green.log`, `TEST=0`).

## Test matrix

| path | case | covered by |
| --- | --- | --- |
| normal | a well-formed key is written and reads back (`ui/printnotelabels` = `1`) | `aMalformedConfigKeyIsRefused` |
| failure | `ui/bad key`, `ui/x/y`, `ui/a:b`, `bad class/x` refused with `invalid_args`, by `settings.set` **and** `settings.get` | same test |
| failure (structure) | `ui/`, `/x`, `ui` refused as before | same test |
| failure (Unicode) | `ª/x`, `ui/a²`, `ui/<U+0301>a` refused — names Qt's parser rejects or that cannot start a name | same test, `:388-390` |
| valid Unicode | `ui/a<U+0301>` written, read back, present in the file, file still parses | same test, `:413-424` |
| reconfiguration | the config file parses after the refused writes, i.e. the next start can read it | same test |
| exhaustion | none — no count or size limit on the command, nothing to exhaust | — |
| audio thread | none — a control command handler (`requiresEngine=false`, `ConfigManager` only) | — |
| platforms | `QXmlStreamReader` + `QString`/`QChar` only; no Qt-6-only API, no POSIX path, no `windows.h` name; full build of `zene` and `CustomAccessTest` | `build-3-green.log`, `build-6-restore.log` |

Determinism: no clock, no sleep, no thread, no network; the test drives the registered commands and reads
`ConfigManager::inst()->configFile()` back. `initTestCase()` already redirects `HOME` and points
`ConfigManager` at `m_dir/zene.xml` (`tests/src/core/CustomAccessTestParts1.h:30-31`), so the writes the bug
performs land in a throw-away file.

## Commands and EXIT codes (logs: /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-58.r2/logs)

Round 2, in order:

- `cmake --build build --target zene CustomAccessTest -j4` → `build-1-head.log`, `BUILD=0`; then
  `cd build/tests && ctest -R '^CustomAccessTest$' --output-on-failure` → `test-1-head.log`, `TEST=0`
  (HEAD = QA correction `c35e3a7f92`, Qt 6.12).
- round-1 product file copied in, rebuilt (`build-2-red-round1.log`, `BUILD=0`), test run →
  `test-2-red-round1.log`, `TEST=8`, `FAIL! ... accepted: ª/x, ui/a²`, `Loc: [CustomAccessTestParts1.h(402)]`.
- fix + test changes applied, rebuilt (`build-3-green.log`, `BUILD=0`) → `test-3-green.log`, `TEST=0`
  (`1/1 Test #398: CustomAccessTest ... Passed 1.19 sec`).
- `./CustomAccessTest aMalformedConfigKeyIsRefused` → `test-3b-green-slot.log`, `EXIT=0`
  (`Totals: 3 passed, 0 failed`).
- `ctest -R '^(CustomAccessTest|ControlCommandsSnapshot)$' --output-on-failure` →
  `test-4-green-family.log`, `TEST=0` (both Passed). Anchored: the earlier unanchored run is what mixed in
  the unrelated `ControlStableIdsSlice2` failure, and that is not repeated.
- 4b, the product change against the base commit:
  `git diff e7d694fc07 -- src/core/ControlCommandsSettings.cpp > .../fix.patch` → `EXIT_DIFF=0` (69 lines);
  `git apply -R .../fix.patch` → `EXIT_REVERSE_APPLY=0` (the file then equals the base content:
  `git diff --stat e7d694fc07 -- src/core/ControlCommandsSettings.cpp` printed nothing);
  rebuild → `build-5-red.log`, `BUILD=0`; `ctest -R '^CustomAccessTest$'` → `test-5-red.log`, `TEST=8`
  (`FAIL! ... accepted: ui/bad key, ui/x/y, ui/a:b, bad class/x, ª/x, ui/a², ui/́a`);
  `git apply .../fix.patch` → `EXIT_APPLY=0`; rebuild → `build-6-restore.log`, `BUILD=0`;
  `ctest -R '^CustomAccessTest$'` → `test-6-restore.log`, `TEST=0` (`Passed 1.23 sec`).
- gates: `FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3 .../feature_check.py <worktree>` →
  `gates-1.log`, `GATES=0`:

```
feature-check kads-new-p14-58 (base e7d694fc0, 5 changed files)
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

Round 1 (the base fix, logs kept at .../new-p14-58.r1/logs and re-read this session): `test-5-red.log`
`TEST=8` (the test with no product change), `test-6-green.log` `TEST=0`, `test-8-revert.log` `TEST=8`
(product hunk reversed), `gates-1.log` `GATES=0`, `submit-1.log` `SUBMIT=0`. `test-9-restore.log` there was
`TEST=8` only because that run was unanchored and swept in `ControlStableIdsSlice2` (missing LADSPA host
plugin in this build tree); `CustomAccessTest` itself was `Passed` in it. Round 2 uses anchored patterns
throughout.

## Completeness: every caller and sibling

- `splitKey()` callers: `settings.get` (`:198`), `settings.set` (`:241`) and `settingJson()` (`:122`, call at
  `:128`, used by `settings.get`, `settings.set` and `midi.device_list`). All three get the same rule; the
  only literals `settingJson()` receives are `audioengine/mididev` and the key the two commands pass in.
- `settings.get`: previously answered `present:false` for a malformed name; it now refuses it the same way
  `settings.set` does, which is what the shared splitter is for. No legitimate key is affected — every key
  in the tree is an XML name without a colon.
- `settings.import` / `settings.preset_*` (`src/core/ControlCommandsSettingsPresets.cpp:168-182`, the
  `known()` filter at `:118-122`, applied at `:174`): only catalogue keys are accepted, so a malformed name
  from a backup file was already rejected; unchanged.
- `audio.device_set` (`:352-432`) writes the literal pair `audioengine` / `audiodev` and never calls
  `splitKey()`; unaffected. `audio.device_list`, `midi.device_list` and the `app.*` commands read or write
  literal keys through `ConfigManager`.
- Siblings in the command files (`settings.*`, `audio.*`, `midi.*`, `app.*`): `app.about`, `app.ask`,
  `app.help`, `app.online_help`, `app.task_cancel`, `app.tasks`, `app.tour`, `app.tours`,
  `app.update_check_get/run/set`, `app.version`, `app.whats_new`, `audio.device_list`, `audio.device_set` do
  not split a client-supplied config key (they write their own literal `ui/*` keys, or validate a device
  name); `audio.io_*`, `audio.test_tone*`, `midi.clients_list`, `midi.reconnect_*`,
  `midi.retro_capture_*`, `settings.search/export/import/preset_*` likewise. Only `settings.get` and
  `settings.set` do, and both are covered.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reverted (whole
   product change against the base commit): `git apply -R fix.patch` `EXIT=0`, rebuild `BUILD=0`,
   `ctest -R '^CustomAccessTest$'` → `TEST=8` (`test-5-red.log`). Restored: `git apply fix.patch`
   `EXIT=0`, rebuild `BUILD=0`, `ctest` → `TEST=0` (`test-6-restore.log`). Narrower revert against round 1's
   validator: `TEST=8` (`test-2-red-round1.log`), covering the send-back points themselves.
2. **The test is deterministic.** No `qWait`, sleep, thread or network; it drives the registered commands and
   reads `ConfigManager::inst()->configFile()` back. The seam is the test-local config redirection already
   done in `initTestCase()` (`:30-31`) to `m_dir/zene.xml`; values are compared as strings; the one mutable
   input (`ui/printnotelabels`) is saved and restored inside the test.
3. **The fix is at the cause and complete.** `splitKey()` is the only place a client key becomes a class and
   an attribute, and both halves are validated for every caller (`settings.get`, `settings.set`,
   `settingJson()`); the catalogue-based writers cannot receive a client key. The validation is the XML
   name production itself, so it cannot drift from what the writer and reader accept — for both Qt 5 and
   Qt 6.
4. **No collateral damage.** `ConfigManager`, the config format and every saved file are unchanged; the check
   refuses only names the XML format cannot hold, and the test proves a real setting
   (`ui/printnotelabels`) and a Unicode-named setting both round-trip and that the file parses. The whole
   `CustomAccessTest` suite (25 slots, including the settings backup/restore/preset and scale-file cases)
   passes, and `ControlCommandsSnapshot` is unchanged.
5. **ALREADY-FIXED / FALSE-POSITIVE**: not claimed; the verdict is FIXED and the base-code failure is in
   `test-5-red.log`.
6. **Sibling commands** (`app.about`, `app.ask`, `app.help`, `app.online_help`, `app.task_cancel`,
   `app.tasks`, `app.tour`, `app.tours`, `app.update_check_get`, `app.update_check_run`,
   `app.update_check_set`, `app.version`, `app.whats_new`, `audio.device_list`, `audio.device_set`): none
   takes a config key from the client. `app.*` read or write their own literal `ui/*` keys through
   `ConfigManager`; `audio.device_set` validates the *device name* and writes the literal
   `audioengine/audiodev`; all of them are swept by the passing `CustomAccessTest` and
   `ControlCommandsSnapshot`. (The full list, including the other `audio.*`/`midi.*`/`settings.*` siblings,
   is in "Completeness" above.)
7. **Portability (Qt 5.15 / MSVC / macOS).** The check uses `QXmlStreamReader` and `QString`, documented and
   identical in Qt 5.15 and Qt 6; it deliberately no longer uses `QDomDocument::createElement()`, whose
   name rejection only became the default in Qt 6.12 (`qdomimplementation.html`). No windows.h names, no
   `std::filesystem`. Only this box's Qt 6.12 could be built here; the Qt 5 leg is a code review of the
   documented API, not a run, and that is the one unverified item in this report.

## Other findings

- `ControlStableIdsSlice2` fails in this build tree with and without this patch: `plugin.load` answers
  `not_found` — "the LADSPA host plugin 'ladspaeffect' is not in this build"
  (`build/plugins/ladspaeffect.so` does not exist here). Not part of this fix and not run unanchored again.
- The QA correction this round builds on is commit `c35e3a7f92`; its QDom form is replaced for the Qt 5
  reason above, its two test cases are kept and extended.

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

No FAIL item. The six ASK items are answered in `## Self-check` above (1: red/green exit codes; 2:
determinism and the seam; 3: the cause and every caller; 4: collateral damage; 5: no ALREADY-FIXED claim;
6: the sibling list `app.about, app.ask, app.help, app.online_help, app.task_cancel, app.tasks, app.tour,
app.tours, app.update_check_get, app.update_check_run, app.update_check_set, app.version, app.whats_new,
audio.device_list, audio.device_set`), and item 7 records the one item that is a code review rather than a
run (the Qt 5.15 leg).
