FALSE-POSITIVE

new-p22-83: FALSE-POSITIVE

# Cluster new-p22-83: "track.set_icon refuses an empty icon although empty is documented to remove it"

## Verdict

The handler does not refuse an empty icon. Its only name check is
`TrackLooks::knowsIcon()` (`src/core/ControlCommandsTrackLooks.cpp:175`), and that function
answers true for an empty name *before* it consults the interface's own icon test
(`include/TrackLooks.h:58`). The removal then happens in `TrackLooks::setIcon`, which erases
the entry for an empty name (`src/core/TrackLooks.cpp:58-62`). So an empty icon is accepted
and removes the icon, exactly as the command's description promises
(`src/core/ControlCommandsTrackLooks.cpp:280-282`). The finding's premise ("empty icon is
validated with knowsIcon(after) instead of being allowed explicitly") is true only in the
sense that `knowsIcon` is the function that allows it - and it is the right place for that
judgement, because it is one function shared by every caller. No product code was changed.

## Evidence (file:line, read this session)

### The handler

`src/core/ControlCommandsTrackLooks.cpp:165-185`:

- `:170` `const QString after = args.value("icon").toString().trimmed();`
- `:171-174` the only length rule: `if (after.size() > MaxIconLength)` refuse. `MaxIconLength`
  is 40 (`:68`), so an empty name passes this gate (`0 > 40` is false).
- `:175-178` the only name rule: `if (!TrackLooks::instance().knowsIcon(after))` refuse.
- `:181` `TrackLooks::instance().setIcon(id, after);` and `:182` one undo step.
- The registry's schema validation (`src/core/ControlRegistry.cpp:255` -> `validateArgs`,
  `src/core/ControlSchema.cpp:178`) checks type/required/properties/additionalProperties/
  minimum/maximum/enum only; `stringProperty()` is `{"type":"string"}`
  (`src/core/ControlVocabulary.cpp:70-73`) and `ControlSchema.cpp` has no empty-string rule,
  so nothing upstream refuses `""` either.

### The documented contract, and where it is kept

- `include/TrackLooks.h:51`: `//! Give track @a trackId the icon @a icon (empty removes it) and tell the interface.`
- `src/core/ControlCommandsTrackLooks.cpp:280-282`: the command description says
  "... empty removes it. Saved with the project; one undo step."
- `include/TrackLooks.h:58`:
  `bool knowsIcon(const QString& name) const { return name.isEmpty() || !m_iconCheck || m_iconCheck(name); }`
  The first term IS the "allow empty before the interface's check" that the finding asks for.
- `src/core/TrackLooks.cpp:58-62`: `TrackLooks::setIcon` does
  `if (icon.isEmpty()) { m_icons.remove(trackId); } else { m_icons.insert(trackId, icon); }`
  and then `changed()`.

### Why the interface's check cannot swallow it

- The interface installs its own predicate at `src/gui/WorkspaceMenus.cpp:246`:
  `TrackLooks::instance().setIconCheck([](const QString& name) { return !shellicons::svg(name).isEmpty(); });`
  `knowsIcon` short-circuits on `name.isEmpty()` first, so that predicate is never asked about
  an empty name. With the check installed, unknown names are still refused (proven below).
- The header painter treats a missing icon as "no chosen icon, use the type's glyph":
  `src/gui/TrackIcons.cpp:64` (`if (!chosen.isEmpty() && !shellicons::svg(chosen).isEmpty())`).
  An empty name is "none" everywhere in the feature, consistently.

### History: the refusal never existed on this branch

- `git log --oneline -S 'knowsIcon' -- .` returns exactly one commit,
  `b34f580c14` ("0.5.0 W3: ... fixes from the reviews of the four agent lanes"), and that
  commit *introduced* `knowsIcon` already carrying the `name.isEmpty() ||` clause (visible in
  `git show b34f580c14 -- include/TrackLooks.h`).
- Before that commit the handler had no icon-name check at all: `git show b34f580c14^:src/core/ControlCommandsTrackLooks.cpp`
  shows `setIcon` with only the 40-character gate, so `""` was accepted then too, and the
  same commit's diff (`git show b34f580c14 -- src/core/ControlCommandsTrackLooks.cpp`) adds
  the `knowsIcon` gate while `git show b34f580c14 -- include/TrackLooks.h` adds
  `knowsIcon` already carrying the `name.isEmpty() ||` clause. There is therefore no revision
  on this branch in which `track.set_icon` refused `""`; this is not an ALREADY-FIXED either,
  the reported behaviour never existed.

### Runtime proof against the real binary

A scratch driver (`.../logs/probe-set-icon.py`, not a repo test) started the built
`build/zene` headless with the shared harness (`tests/control_socket_harness.py`,
`tests/freeze_bounce_evidence.py`) and drove the product command. Full transcript in
`.../logs/probe-set-icon-1.log`, EXIT=0, `FAILURES: []`. The checks that decided this verdict:

```
PASS set_icon drums is ok :: {'id': 2, 'ok': True, 'result': {'icon': 'drums', 'track': 'trk-9'}}
PASS overview shows drums :: 'drums'
PASS set_icon EMPTY is ok (not refused) :: {'id': 5, 'ok': True, 'result': {'icon': '', 'track': 'trk-9'}}
PASS set_icon EMPTY replies icon='' :: {'id': 5, 'ok': True, 'result': {'icon': '', 'track': 'trk-9'}}
PASS overview shows no icon after the empty set :: ''
PASS control.undo is ok :: {'id': 8, 'ok': True, 'result': {'can_redo': True, 'can_undo': True, 'mechanism': 'lmms::ProjectJournal', 'undone': True, 'undone_command': 'track.set_icon', 'undone_commands': 1}}
PASS undo puts drums back :: 'drums'
PASS set_icon refuses an unknown name :: {'error': {'kind': 'invalid_args', 'message': "there is no icon called 'no-such-icon'"}, 'id': 11, 'ok': False}
PASS the refusal is InvalidArgs :: {'error': {'kind': 'invalid_args', 'message': "there is no icon called 'no-such-icon'"}, 'id': 11, 'ok': False}
PASS set_icon whitespace-only is empty: ok and removes :: {'id': 12, 'ok': True, 'result': {'icon': '', 'track': 'trk-9'}}
```

The `no-such-icon` refusal is also the proof that the interface's icon check WAS installed in
that run: `knowsIcon` accepts every name when no check is installed
(`include/TrackLooks.h:58`'s `!m_iconCheck` term), so a refusal means the predicate was there -
and `""` was still accepted in the same session.

## Test matrix considered (procedure step 3)

The prerequisite for a regression test exists (the command, its registration, the
`CustomAccessTest` target that already drives this handler), but a regression test cannot
exist for a false positive: the case would pass before and after, which is the
"test-proves-nothing" send-back. So no test was added and no RED/GREEN/4b run applies.

- Normal path (set a name): pinned already by `tests/src/core/CustomAccessTestParts1.h:77-79`
  (set `drums`, overview reports it, save writes `<track-looks>`).
- Failure path (unknown / too long): pinned by
  `tests/src/core/CustomAccessTestParts1.h:85` (41 characters refused). The unknown-name
  refusal is pinned by the runtime probe above.
- Reconfiguration / empty removal: NOT pinned by a committed test. The handler covers it and
  the probe above exercises it, but no repo test asserts it (see Other findings).
- Audio thread: the handler runs on the UI thread (`ControlRegistry::dispatch` ->
  `runOnUiThread`) and touches nothing the render thread reads; no change was made.
- Supported platforms: no code changed, so nothing to build for Qt 5/MSVC.

## Commands and exit codes

There is no product change, so there is no patch to reverse (step 4b does not apply).

| Command | Exit |
| --- | --- |
| `git log --oneline -S 'knowsIcon' -- .` (in the worktree; prints `b34f580c14 ...` only) | 0 |
| `QT_QPA_PLATFORM=offscreen timeout 280 python3 /home/kruzzzzy/.config/kads/zene/state/runs/new-p22-83.r1/logs/probe-set-icon.py build/zene > /home/kruzzzzy/.config/kads/zene/state/runs/new-p22-83.r1/logs/probe-set-icon-1.log 2>&1; echo EXIT=$?` | EXIT=0, 12 PASS, `FAILURES: []` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-83 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p22-83.r1/logs/gates-1.log 2>&1; echo EXIT=$?` (before the commit) | EXIT=0, `RESULT: PASS` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-83 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p22-83.r1/logs/gates-2.log 2>&1; echo EXIT=$?` (after the commit) | EXIT=0, `RESULT: PASS` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-83 new-p22-83 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p22-83.r1/logs/submit-check-1.log 2>&1; echo EXIT=$?` | EXIT=0, `RESULT: PASS - submit` |

The first submit-check run (`submit-check-0.log`, EXIT=1) only missed the report and the
commit; it is kept for the record.

## Gates

`feature_check.py` on the committed tree, `.../logs/gates-2.log` (unpiped exit code 0):

```
feature-check kads-new-p22-83 (base 8e48d6bd3, 1 changed files; logs in .../build/feature-check)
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

The same run before the commit (`.../logs/gates-1.log`) was identical with `0 changed files`;
this session's only change is this report file, which adds no product, test, header or
registration entry, so the complexity and file-length rows have nothing new to judge.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit
  codes).** Not applicable, and deliberately so: the verdict is FALSE-POSITIVE, there is no
  product change to revert, and a test for this case would pass both ways - the
  test-proves-nothing rejection. The evidence is instead the code references and the runtime
  probe above.
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or
  injected values it uses).** The probe uses no sleep and no clock value: it drives the
  product's own command socket and asserts on the replies and on `track.overview`, whose
  values are set by the command it just sent (the harness bounds every read, and a hang is a
  failure). It reads no timing figure.
- **The fix is at the cause and complete: every caller and sibling of what you changed was
  checked and stays consistent.** Nothing was changed. I still walked the family for the
  verdict: the one name judgement is `knowsIcon` (`include/TrackLooks.h:58`), shared by the
  handler (`src/core/ControlCommandsTrackLooks.cpp:175`), so an empty name cannot be refused
  in one path and allowed in another; the interface predicate installed at
  `src/gui/WorkspaceMenus.cpp:246` is only consulted for non-empty names; the header painter
  (`src/gui/TrackIcons.cpp:64`) and the project section (`src/core/TrackLooks.cpp:58-62`,
  `save`/`load` at `:83-95` and `:97-108`) all read empty as "no icon". The command's siblings
  `track.set_color` (`:127-145`) and `track.set_visible` (`:147-163`) use the same
  "empty / value means the default" shape, so the family is consistent.
- **No collateral damage: old projects and saved data still load as before, and any limit or
  check you added does not hit other callers that legitimately exceed it.** No file under
  `src/`, `include/` or `tests/` changed (the session's commit adds this report only), so no
  load, save or limit behaviour changed. The 40-character limit is untouched.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
  contract that shows it.** `include/TrackLooks.h:58` (empty allowed before the interface's
  check), `src/core/TrackLooks.cpp:58-62` (empty removes the entry),
  `src/core/ControlCommandsTrackLooks.cpp:165-185` with the length gate at `:171-174` and the
  name gate at `:175-178`, the documented contract at `include/TrackLooks.h:51` and
  `src/core/ControlCommandsTrackLooks.cpp:280-282`; plus the runtime proof in
  `.../logs/probe-set-icon-1.log` (EXIT=0) and the history check
  `git log -S 'knowsIcon'` returning only `b34f580c14`, which added the empty allowance with
  the check itself.
- **Sibling commands in the command files you changed.** None changed; the session's diff is
  this document alone, so no sibling list applies.

## Other findings

- The empty-removal path has no committed test: `tests/src/core/CustomAccessTestParts1.h:72-88`
  covers setting an icon, the undo and the 41-character refusal, but never `icon: ""`. I did
  not add one, because a test that passes before and after any change proves nothing (see the
  test matrix). If the owner wants the documented removal pinned, it belongs in that existing
  test function.
- `src/core/ControlCommandsTrackLooks.cpp:182` records an undo step and `:183` marks the song
  modified even when the icon did not change (setting `""` on a track with no icon, or setting
  the icon it already has). `set_visible` guards on a real change with
  `if (after != before)` (`:155`) and reports `changed`; `track.set_color` records its step
  unconditionally too (`:141-142`), so `set_icon` matches its colour sibling and differs only
  from `set_visible`. That is a real inconsistency, but it is not the reported finding and
  changing it would alter undo behaviour outside this job, so it is reported, not fixed.
