FALSE-POSITIVE

new-p22-102: FALSE-POSITIVE

# Cluster new-p22-102: "browser.tag.* and browser.category.* commands are never registered"

## Verdict

The finding says `registerBrowserTagCommands` is declared but never called, so
`browser.tag.add` / `browser.tag.remove` / `browser.category.set` /
`browser.category.clear` answer `not_found`. The call exists and has existed since the
browser group was introduced: `registerBrowserCommands` ends with
`registerBrowserTagCommands(registry);`. The four ids are registered, resolve to their
handlers at runtime, and are in the agent-surface snapshot. The finding is a false
positive, and the fix it proposes would abort the process at startup, because the
registry `qFatal`s on a duplicate id. No product code was changed.

## Evidence (file:line, read this session)

- Declaration: `include/ControlRegistryGroups.h:103`,
  `LMMS_EXPORT void registerBrowserTagCommands(ControlRegistry& registry);`. The comment
  above it (`:99-102`) describes the four ids; what it does not say is that it is called
  from `registerBrowserCommands`, which is the only thing the finding got right - and a
  missing comment is not a defect.
- Definition and the four ids: `src/core/ControlCommandsBrowserTags.cpp:277`
  (`void registerBrowserTagCommands(ControlRegistry& registry)`), with
  `browser.tag.add` at `:281`, `browser.tag.remove` at `:308`,
  `browser.category.set` at `:336`, `browser.category.clear` at `:365`.
- THE CALL THE FINDING SAYS IS MISSING: `src/core/ControlCommandsBrowser.cpp:413`,
  `registerBrowserTagCommands(registry);`, the last statement of
  `registerBrowserCommands` (defined at `:244`, closing brace at `:414`).
- The chain into the composition: `src/core/ControlRegistryRegistrations.cpp:306`,
  `registerBrowserCommands(registry);`, inside `registerControlCommands`. Unconditional -
  no `#ifdef` around it.
- Why "not registered" would be visible: `src/core/ControlRegistry.cpp:241-246`,
  `dispatch()` returns `ControlErrorKind::NotFound` ("no command '%1'") only when
  `command(id)` is a null pointer.
- Why the proposed fix would be harmful: `src/core/ControlRegistry.cpp:150-153`,
  `registerCommand` calls `qFatal("ControlRegistry: duplicate or empty command id ...")`
  when the id is already present. Adding `registerBrowserTagCommands(registry);` after
  `registerBrowserCommands(registry);` would therefore register all four ids twice and
  abort at startup.
- Not ALREADY-FIXED, i.e. nothing was ever missing on this branch:
  `git log --oneline -S 'registerBrowserTagCommands(registry);' -- src/core/ControlCommandsBrowser.cpp`
  lists exactly one commit, `47b0c4d480` (2026-09-13), the commit that introduced the
  browser group; `git blame -L 408,415 src/core/ControlCommandsBrowser.cpp` attributes
  line 413 to that same commit. There is no later repair commit.

## Runtime evidence (this session)

`ControlBrowserCommandsTest` drives the registry's own entry point
(`ControlRegistry::instance()->invoke`, the same one the control socket dispatches to):

- `tests/src/core/ControlBrowserCommandsTest.cpp:137` `requiredCommandsAreRegistered()`
  asserts `hasCommand` for every id in `kMutating` (`browser.tag.add`,
  `browser.tag.remove`, listed at `:63`) plus the read-only ids.
- `tests/src/core/ControlBrowserCommandsTest.cpp:389` asserts `hasCommand` for
  `browser.category.set` and `browser.category.clear`; `:403` then invokes
  `browser.category.set` and requires `set.ok`.
- `tagCommandsWriteTheStore()` invokes `browser.tag.add` (`:287`, `:293`) and requires
  `.ok`; `browser.tag.remove` at `:373-376` likewise.
- Result: `14 passed, 0 failed, 0 skipped` (test-1.log, test-2.log). A `not_found` reply
  would have failed every one of those `QVERIFY2(..., .ok)` lines.
- `tools/mcp-zene-control/zene_control/commands_snapshot.json` (939 commands) contains
  all four ids, so the agent surface advertises them too.

## Commands and exit codes

No product change, so there is no RED/GREEN regression run and no `fix.patch` reversal;
step 4b does not apply to a not-real verdict. Every command below was run this session;
the logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-102.r1/logs`.

| Command | Exit |
| --- | --- |
| `cd <worktree> && cmake --build build --target ControlBrowserCommandsTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?` | `EXIT=0` (`[100%] Built target ControlBrowserCommandsTest`) |
| `cd <worktree>/build/tests && ctest -R '^ControlBrowserCommandsTest$' --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?` | `EXIT=0` (`1/1 Test #72: ControlBrowserCommandsTest .... Passed 0.76 sec`) |
| `cd <worktree>/build/tests && ./ControlBrowserCommandsTest requiredCommandsAreRegistered categoryCommandsWriteTheStoreAndUndoThroughTheRecordedInverse tagCommandsWriteTheStore -v1 > .../logs/test-2.log 2>&1; echo EXIT=$?` | `EXIT=0` (`Totals: 5 passed, 0 failed, 0 skipped`) |
| `cd <worktree>/build/tests && ./ControlBrowserCommandsTest -v1 2>&1 \| tail -25` | `Totals: 14 passed, 0 failed, 0 skipped, 0 blacklisted, 598ms` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-1.log 2>&1; echo EXIT=$?` | `EXIT=0`, `RESULT: PASS` (all eight rows PASS) |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-2.log 2>&1; echo EXIT=$?` (with this report added, `1 changed files`) | `EXIT=0`, `RESULT: PASS` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p22-102 > .../logs/submit-1.log 2>&1; echo EXIT=$?` | `EXIT=0`, `RESULT: PASS - submit` (5 PASS, 0 FAIL; the five ASK items are answered in the Self-check section below) |

## Gates

`feature-check kads-new-p22-102 (base 34b5e30a2, 0 changed files)` - every row PASS:
fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
no-tautology, doc-figures, complexity (`no new item in your files`), file-length
(`no new item in your files`). `RESULT: PASS`, `EXIT=0` (gates-1.log). Rerun with this
report added: `RESULT: PASS`, `EXIT=0` (gates-2.log). `submit_check.py` for
`new-p22-102`: `RESULT: PASS - submit`, `EXIT=0` (submit-1.log).

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it:** not
  applicable. The verdict is FALSE-POSITIVE, so no product change was made and there is
  no patch to reverse. The commit for this cluster touches only this report.
- **The test is deterministic:** not applicable in the sense above, but the evidence I
  ran is deterministic: `ControlBrowserCommandsTest` uses a `QTemporaryDir` tag store and
  injected command arguments, with no sleeps, no wall-clock assertions and no races. Its
  ctest run needs no plugin directory and no display (`offscreen`).
- **The fix is at the cause and complete (every caller and sibling checked):** there is no
  fix to place. The chain is complete and I walked it end to end:
  `registerControlCommands` -> `registerBrowserCommands`
  (`ControlRegistryRegistrations.cpp:306`) -> `registerBrowserTagCommands`
  (`ControlCommandsBrowser.cpp:413`) -> the four ids
  (`ControlCommandsBrowserTags.cpp:281/308/336/365`). The siblings are consistent with
  this split: the browser groups that are NOT called from inside another registrar are
  registered directly in the composition file -
  `registerBrowserCollectionCommands`, `registerBrowserIndexCommands`,
  `registerBrowserMediaCommands`, `registerBrowserNavigationCommands`
  (`ControlRegistryRegistrations.cpp:150`, `:186-188`). The tag/category group is the one
  internal split, and it is called by its parent.
- **No collateral damage:** no product, schema or test file changed. Separately, the fix
  the finding proposes WOULD be collateral damage: it would register the same four ids
  twice and `qFatal` at startup (`ControlRegistry.cpp:150-153`). I did not apply it.
- **FALSE-POSITIVE evidence (the code that shows it):**
  `src/core/ControlCommandsBrowser.cpp:413` is the call, and
  `src/core/ControlRegistryRegistrations.cpp:306` is its caller. Runtime proof:
  `ControlBrowserCommandsTest` passes 14/14 with `browser.tag.add`, `browser.tag.remove`,
  `browser.category.set` and `browser.category.clear` all invoked and all `.ok`
  (test-1.log, test-2.log).
- **Sibling commands in the command files you changed:** I changed no command file. No
  command file appears in this cluster's diff, so the check's sibling list is empty.

No delegation: the whole investigation is a sequence of line reads and one build plus
three test runs, and I read every log cited here myself.

## Other findings

- `include/ControlRegistryGroups.h:99-102` documents the four ids but, unlike some
  internally-called splits, does not say "called by `registerBrowserCommands`". That
  missing sentence is what the patrol misread as a missing call. Comment-only; not
  changed here, because a comment edit would move nothing and this job's scope is the
  reported behaviour.
- The patrol's suggested one-line fix is unsafe as written (duplicate registration ->
  `qFatal`, `ControlRegistry.cpp:150-153`). Worth remembering for other findings that
  propose adding a `register*Commands` call next to a group that already calls its split
  internally.
