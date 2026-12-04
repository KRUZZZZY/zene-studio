FIXED

# Cluster new-p11-56 - settings search did not split a query on all whitespace

## This round: what the review sent back and what changed

Round 1 shipped an ASCII-only split (`QRegularExpression("\\s+")`), which separated a tab, a newline and runs of
ASCII spaces but NOT a non-breaking space (U+00A0): `Audio<NBSP>Buffer` still answered nothing. The review item
`[not-fixed] A non-breaking space between search words was not treated as a separator` is that defect, and it is
correct - with the round-1 code the split leaves U+00A0 inside the word, because Qt's `\s` matches ASCII whitespace
only unless `QRegularExpression::UseUnicodePropertiesOption` is set.

The correction is on the branch as commit `8790133d23` (`qa-fix(new-p11-56): split Unicode whitespace in settings
search`): the split now carries `QRegularExpression::UseUnicodePropertiesOption`, and the regression's separator list
has `QStringLiteral("\u00a0")` and `QStringLiteral("\u2003")`. This round verifies that state end to end, proves the
Unicode cases are what makes the difference (a targeted ASCII-only run below), finishes the diagnostics of the
regression (the failure message now spells the separator out instead of printing an invisible character), and brings
this report up to date. Product code is unchanged from `8790133d23`.

## Verdict evidence (REAL)

- Pre-fix handler at the branch point (`8e48d6bd35`), `src/core/ControlCommandsSettingsPresets.cpp:196-198`
  (`git show 8e48d6bd35:src/core/ControlCommandsSettingsPresets.cpp | sed -n '194,200p'`):

  ```
  ControlResult search(const QJsonObject& args)
  {
  	const QStringList words = args.value(QStringLiteral("text")).toString().split(QLatin1Char(' '), Qt::SkipEmptyParts);
  ```

  `Qt::SkipEmptyParts` removes EMPTY parts only; a tab, a newline or a non-breaking space stays inside the word.
  `Audio<TAB>Buffer` therefore split into the single word `audio\tbuffer`, and `matchesAll` (`:190-194` then)
  requires every word to be `contains()`-ed in the haystack `"<key> <page> <title>"` - which never holds a tab - so
  the search answered `count: 0`.
- The setting the finding names is in the catalogue (`src/core/ControlCommandsSettingsPresets.cpp:101` at
  `8e48d6bd35`, `:102` now): `{"audioengine/framesperaudiobuffer", "Audio", "Buffer size (frames per period)"}`, with
  the haystack `audioengine/framesperaudiobuffer Audio Buffer size (frames per period)` - `Audio` and `Buffer` both
  occur, but only as two separate words.
- The command's own contract says it searches by words: the description registered at
  `src/core/ControlCommandsSettingsPresets.cpp:310` ("Find settings by **any words** of their name, page or key") and
  the file header at `:26-27`.
- The user path passes typed text straight through: the Settings list's find field is bound to this command with
  `filterArg = "text"` (`src/gui/CommandListsCustom.cpp:88-95`), and the menu entry `Settings > Find a Setting...`
  runs `settings.search` (`src/gui/WorkspaceMenus.cpp:236`). Pasting `Audio<TAB>Buffer` - or text copied from a web
  page with a non-breaking space - into that field is the finding's case.
- Observed: round 1, test only, product change not made (`new-p11-56.r1/logs/test-1-red.log`):
  `FAIL!  : CustomAccessTest::aSettingsSearchSplitsOnAnyWhitespace() ... ('Audio\tBuffer' did not find what 'Audio
  Buffer' finds)`, ctest EXIT=8. This round, product change reverted (`new-p11-56.r2/logs/test-2-red-r2.log`): same
  assertion at `tests/src/core/CustomAccessTestParts1.h:340`, `Totals: 25 passed, 1 failed`, EXIT=8. And the r1
  defect alone, reproduced on purpose this round (`test-4-ascii-red-r2.log`):
  `FAIL!  : ... ('Audio\u00a0Buffer' did not find what 'Audio Buffer' finds)`, EXIT=8.

## Fix

`src/core/ControlCommandsSettingsPresets.cpp:199-202` - the query is split on runs of whitespace, Unicode whitespace
included:

```cpp
const QStringList words = args.value(QStringLiteral("text")).toString()
	.split(QRegularExpression(QStringLiteral("\\s+"), QRegularExpression::UseUnicodePropertiesOption), Qt::SkipEmptyParts);
```

`#include <QRegularExpression>` is at `:39`. `UseUnicodePropertiesOption` is what makes `\s` Unicode-aware: Qt's
documentation for `QRegularExpression::PatternOption` (qregularexpression.html, read this session from the Qt 6.12.0
docs and present identically in the 5.15.18 docs) says the option changes `\w`, `\d`, "etc." and their counterparts
"from matching ASCII characters only to matching any character with the corresponding Unicode property" and
corresponds to Perl's `/u`. With it, `\s` separates on the Unicode space separators (U+00A0 NO-BREAK SPACE, U+2003
EM SPACE, ...) as well as `\t`, `\n`, `\r`, `\f`, `\v`.

Nothing else in the handler changed: `matchesAll` (`:191-195`), the catalogue, the reply shape and the "every setting
when empty" rule are untouched, so an empty query still returns all 39 settings. No new command (the
`commands_snapshot.json` canary is untouched - no id, no description change), `settings.search` stays `NotMutating`
(`src/core/ControlReversibilityTableW3Custom.cpp:109`), no undo step is involved (the command writes nothing), and no
audio-thread code changed.

The two sibling searches in the command surface (`note.lyrics` `src/core/ControlCommandsNotePlayback.cpp:133`,
`app.ask` `src/core/ControlCommandsAssistant.cpp:86`) use the same `\s+` pattern without the option. They are
different commands with their own contracts; this finding is about `settings.search`, so they were left exactly as
they are (changing them would be behaviour outside this bug).

## Regression test

`tests/src/core/CustomAccessTestParts1.h:331-349` `CustomAccessTest::aSettingsSearchSplitsOnAnyWhitespace`, declared at
`tests/src/core/CustomAccessTest.cpp:188-191`, in the existing settings area beside `theSettingsAreFoundBackedUpAndKept`
(the only test file that already drives `settings.search`). Two helpers live in the fixture's anonymous namespace:
`settingKeys()` (`tests/src/core/CustomAccessTest.cpp:111-121`), which returns the keys a search answers with, and
`visibleWhitespace()` (`:122-130`), which only makes a failure message readable - this round it also spells out
U+00A0 and U+2003, so a failure names `'Audio\u00a0Buffer'` instead of printing an invisible character.

The test drives `ControlRegistry::invoke`, no sleeps, no timing, no threads, and asserts:

1. premise: `"Audio Buffer"` finds `audioengine/framesperaudiobuffer`;
2. the tab, LF, CRLF, a mixed run of spaces/tabs/newlines, **U+00A0** and **U+2003** (`Parts1.h:337-343`) each answer
   the *same* key list as `"Audio Buffer"` - one separator, or a run of them, is one separator;
3. words are still ANDed: `"Audio<TAB>Buffer<TAB>zene-no-such-word"` finds nothing;
4. a query of whitespace alone (`"<TAB> <LF>"`) answers exactly as the empty query does - the answer a single space
   already gave before the fix, because `Qt::SkipEmptyParts` drops empty parts.

## Test matrix

| Path | Exercised by | Result |
| --- | --- | --- |
| Normal | "Audio Buffer" (space) in the new test; the existing `theSettingsAreFoundBackedUpAndKept` ("note names", empty query) | PASS (`test-7-final-self.log` EXIT 0, `test-6-final-slot-r2.log` Totals: 3 passed) |
| Failure | tab / LF / CRLF / mixed run / U+00A0 / U+2003 between the words - the cases that used to answer nothing | PASS with the fix; FAIL without it (`test-2-red-r2.log` EXIT 8 on the tab case) and FAIL on U+00A0 alone when only the Unicode option is missing (`test-4-ascii-red-r2.log` EXIT 8) |
| Exhaustion | the catalogue (39 entries) is walked in full for every query; the command has no limit/resource argument | PASS (count assertions in the existing test still pass) |
| Reconfiguration | no state involved: the command is config-read-only and declares `requiresEngine = false` (`src/core/ControlCommandsSettingsPresets.cpp:296-301`); nothing to reconfigure | not applicable |
| Audio thread | not on it: the handler runs on the UI thread through `ControlRegistry::invoke` and only reads `ConfigManager`; the change adds a `QRegularExpression` split on that same UI-thread path, as the sibling searches already do. No allocation, lock, log or signal added to any audio-path function - the diff touches no render/process code | reasoned from the diff; no RT test applies |
| Platform | `QString::split(const QRegularExpression&, Qt::SplitBehavior)` exists in Qt 5.5+ and Qt 6; `QRegularExpression::UseUnicodePropertiesOption` (= 0x0040) is documented in both the Qt 6.12.0 and the Qt 5.15.18 docs (qregularexpression.html, read this session); no platform API, no new file | built with Qt 6.12.0 / GCC 16.2.1 here; Qt 5/MSVC not built in this session |
| Registration | all three touched files are already registered fork files (`tests/fork-sources.txt` lists `tests/src/core/CustomAccessTest.cpp` at `:2902` and `tests/src/core/CustomAccessTestParts1.h` at `:814`; the gate that fails on an unlisted fork file passes for the product file too) | `fork-sources` gate PASS (`gates-1-r2.log`) |

## Commands run and their exit codes (this round)

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p11-56.r2/logs/`; the worktree root is
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p11-56` unless stated. Round 1's cycle
of the same shape is in `.../new-p11-56.r1/logs/`.

| # | Command | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target CustomAccessTest zene -j4` (complete fix in the tree) | 0 | `build-1-green-r2.log` |
| 2 | `cd build/tests && ctest -R '^CustomAccessTest$' --output-on-failure` | 0 | `test-1-green-r2.log` |
| 3 | `git diff 8e48d6bd35 -- src/core/ControlCommandsSettingsPresets.cpp > <logs>/fix.patch` (the product change is committed, so the patch is taken against the branch point) | 0 | `fix.patch` |
| 4 | `git apply -R <logs>/fix.patch` (revert the product change) | 0 | - |
| 5 | `cmake --build build --target CustomAccessTest -j4` | 0 | `build-2-red-r2.log` |
| 6 | `cd build/tests && ctest -R '^CustomAccessTest$' --output-on-failure` (must FAIL) | 8 | `test-2-red-r2.log` |
| 7 | `git apply <logs>/fix.patch` (restore the fix) | 0 | - |
| 8 | `cmake --build build --target CustomAccessTest -j4` | 0 | `build-3-green-r2.log` |
| 9 | `cd build/tests && ctest -R '^CustomAccessTest$' --output-on-failure` (must PASS) | 0 | `test-3-green-r2.log` |
| 10 | product line temporarily reduced to ASCII `\s+` (the round-1 defect) + `cmake --build build --target CustomAccessTest -j4` | 0 | `build-4-ascii-red-r2.log` |
| 11 | `cd build/tests && ctest -R '^CustomAccessTest$' --output-on-failure` (must FAIL on U+00A0) | 8 | `test-4-ascii-red-r2.log` |
| 12 | product line restored to `UseUnicodePropertiesOption`; `git diff --stat` shows only the test file | 0 | - |
| 13 | `cmake --build build --target CustomAccessTest zene -j4` | 0 | `build-5-final-green-r2.log`, `build-6-final-self.log` |
| 14 | `cd build/tests && ctest -R '^CustomAccessTest$' --output-on-failure` (must PASS) | 0 | `test-5-final-green-r2.log`, `test-7-final-self.log` |
| 15 | `cd build/tests && ./CustomAccessTest aSettingsSearchSplitsOnAnyWhitespace` | 0 | `test-6-final-slot-r2.log` |
| 16 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1-r2.log` |

Rows 3-6 are the reverse-patch RED proof, rows 7-9 the restore proof, rows 10-11 the proof that the extended
regression catches the round-1 defect (U+00A0) on its own. Rows 13-14 were rerun after row 12 with the exit code
appended to the log by the shell (`build-6-final-self.log`, `test-7-final-self.log` both end in `EXIT=0`). `fix.patch`
contains only `src/core/ControlCommandsSettingsPresets.cpp`; the working tree is back to HEAD apart from the test file
helper change.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`, EXIT=0 (`gates-1-r2.log`):

```
feature-check kads-new-p11-56 (base 8e48d6bd3, 5 changed files; logs in .../build/feature-check)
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

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** This round: revert EXIT=0
  (row 4), build EXIT=0 (`build-2-red-r2.log`), ctest EXIT=8 (`test-2-red-r2.log`, failing at
  `tests/src/core/CustomAccessTestParts1.h:340`, `('Audio\tBuffer' did not find what 'Audio Buffer' finds)`,
  `Totals: 25 passed, 1 failed`). Restored: apply EXIT=0, build EXIT=0 (`build-3-green-r2.log`), ctest EXIT=0
  (`test-3-green-r2.log`, `100% tests passed out of 1`). Round 1's test-only RED (no fix ever applied) is
  `new-p11-56.r1/logs/test-1-red.log`, EXIT=8, same assertion.
- **The Unicode half is proven, not assumed.** With the product line reduced to ASCII `\s+` and everything else
  identical (row 10-11), the tab/LF/CRLF/mixed cases pass and the test fails on the non-breaking space:
  `FAIL!  : ... ('Audio\u00a0Buffer' did not find what 'Audio Buffer' finds)`, `Loc: [...CustomAccessTestParts1.h(340)]`,
  ctest EXIT=8 (`test-4-ascii-red-r2.log`). That is exactly the review item, caught by the regression.
- **The test is deterministic.** It calls `ControlRegistry::invoke` with fixed strings and compares the returned key
  order; no clock, no sleeps, no threads, no files. The separators are literal characters in the source - `\t`, `\n`,
  `\r\n`, `"  \t\t\n"`, U+00A0 and U+2003 - so the test injects the values it needs instead of depending on timing or
  on locale input methods.
- **The fix is at the cause and complete.** `search()` is the only place that turns the query text into words:
  `matchesAll()` (`src/core/ControlCommandsSettingsPresets.cpp:191-195`) takes the list and does not split, and the
  handler is registered once (`:310-312`). Callers: the command surface (agent path) and the GUI find field
  (`src/gui/CommandListsCustom.cpp:88-95`) plus the menu entry (`src/gui/WorkspaceMenus.cpp:236`) - both pass the raw
  text into `text`, so both get the fix. Siblings in the same command file: `settings.export` / `settings.import` take
  a file path and `settings.preset_save` / `_apply` / `_list` / `_remove` take a preset name - none splits free text
  into words. The two other searches in the command surface (`note.lyrics`, `app.ask`) are different commands and are
  unchanged. The remaining literal-space splits in the core are not searches and were left alone:
  `src/core/EditLocks.cpp:82` parses the id list `joined()` wrote itself (a tab cannot enter it) and
  `src/core/DawProjectModel.cpp:184` parses a MIME type's parameters.
- **No collateral damage.** No saved data, project format or config key changes: the diff adds no persistence and no
  validation. No limit or check was added, so no other caller can be rejected by one. Behaviour the bug does not cover
  is unchanged: a query of ASCII spaces keeps the same word list (`\s+` with Unicode properties still splits on a
  single space), the empty query still returns every setting (asserted by the existing
  `theSettingsAreFoundBackedUpAndKept`, `settings.search` count > 30, PASS in `test-7-final-self.log`), and the reply
  shape is untouched. The boundary the fix moves is a query of whitespace ONLY: a single space already answered every
  setting before the change (its parts were all empty, so `Qt::SkipEmptyParts` dropped them); a tab - and now a
  non-breaking space - answers like a space, which point 4 of the new test pins.
- **Verdict evidence** is the pre-fix code quoted above (`src/core/ControlCommandsSettingsPresets.cpp:196-198` at
  `8e48d6bd35`) together with the observed failing runs (`new-p11-56.r1/logs/test-1-red.log`,
  `new-p11-56.r2/logs/test-2-red-r2.log`, both EXIT=8), so this is REAL, not ALREADY-FIXED or FALSE-POSITIVE.
- **Every `settings.*` sibling, one by one** (submit check's list):
  - `settings.search` - the command fixed here; `search()` is its only handler (`:310-312`).
  - `settings.export` and `settings.import` - take `file` only (registered `:313-316`); the path is handed to
    `jsonfile::write`/`jsonfile::read` unchanged. No text is split into words, so nothing to keep consistent.
  - `settings.preset_save`, `settings.preset_apply` and `settings.preset_remove` - take `name`, which
    `presetSave()` `trimmed()`s and uses as ONE JSON object key (`:253-255`); a tab inside a preset name stays part
    of that name, as before. Not a search, unaffected.
  - `settings.preset_list` - takes no arguments at all (registered `:320-321`). Unaffected.
  - `settings.get` and `settings.set` - declared in a different file, `src/core/ControlCommandsSettings.cpp` (not
    touched by this diff); both take ONE `key` (and `set` a `value`) and never split text, so the change cannot reach
    them. Their `requiresEngine = false` treatment is what this file's `add()` copies (`:296-301`) and it is unchanged.

## Other findings

- `src/core/ControlCommandsSettingsPresets.cpp:310` describes the search as "name, page or key" while the file header
  at `:26-27` says "name, page or description" and `matchesAll` searches key, page and title. A wording mismatch, not
  a defect in behaviour; not touched here.
- `src/core/EditLocks.cpp:82` splits a stored lock set on a literal space. It parses only text that `joined()`
  produced itself, so no tab can reach it; left as is.
- `note.lyrics` (`src/core/ControlCommandsNotePlayback.cpp:133`) and `app.ask`
  (`src/core/ControlCommandsAssistant.cpp:86`) still split their text on ASCII `\s` only. Out of scope for this
  finding (they are other commands), listed in case the same review applies to them.
