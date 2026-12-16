FALSE-POSITIVE

# new-p21-94: "raw Mixer* captured across undo/redo" (`src/core/ControlMixerSupport.cpp`)

## Claim

The finding says `Mixer* mixer = Engine::mixer();` is captured by value into the undo/redo closures of
`recordMixerRouteStep` and `recordMixerSidechainStep`, so a step replayed after "a project switch/new
project" would dereference a stale pointer. The code is still where the finding says it is, only further
down the file (historical 289/320 are today's `src/core/ControlMixerSupport.cpp:360` and `:391`; the four
closures are at `:364`, `:376`, `:393`, `:405`).

The premise does not hold on this branch. `Engine::mixer()` is a process-lifetime singleton that a project
switch never replaces, and an undo step cannot outlive the mixer it captured, because the undo stack and the
mixer are created and destroyed together. The part of the state that a project switch *does* replace — the
channels and their positions — is already re-resolved at replay time by persistent id
(`liveRouteEnds`, `src/core/ControlMixerSupport.cpp:280-291`), which is the contract the finding asks for.

## Evidence

### (a) The Mixer is created once and has no replacing path

- `include/Engine.h:66-69` — `static Mixer * mixer() { return s_mixer; }`.
- `src/core/Engine.cpp:74` — `s_mixer = new Mixer;`, inside `Engine::init(bool)`. fff `grep 'new Mixer;'`
  over the worktree returns this line as the only construction of a `Mixer` in the source tree
  (`new MixerModeBar`, `new MixerChannelView` and friends are widgets, not a mixer).
- `src/core/Engine.cpp:120` — `deleteHelper( &s_mixer );`, inside `Engine::destroy()`; `deleteHelper`
  sets the pointer to `nullptr` *before* deleting (`include/Engine.h:133-139`). `s_mixer` is a private
  static (`include/Engine.h:143-148`) with no setter, no `LMMS_TESTING` seam and no other assignment:
  the only other mention is the definition `Mixer * Engine::s_mixer = nullptr;` (`src/core/Engine.cpp:47`).

### (b) A project switch rebuilds the channels in place; it never replaces the Mixer

- New project and project open both run `Song::clearProject()` (`src/core/Song.cpp:1762`). At
  `src/core/Song.cpp:1837` it calls `Engine::mixer()->clear();`.
- `Mixer::clear()` (`src/core/Mixer.cpp:2668-2686`) resets the object it is called on: it deletes the
  non-master channels (`:2676-2679` `while( m_mixerChannels.size() > 1 ) { deleteChannel(1); }`), clears
  channel 0 and resets the mixer-level submix state. The `Mixer` itself — and therefore the address every
  closure captured — is untouched. The loaded project then creates its channels in that same object.
  (`src/gui/MixerView.cpp:27` states the same thing from the view side: "`Mixer::clear()` on a project
  load".)
- Consequently the scenario the finding describes — "a project switch/new project occurs while a route undo
  step is still on the stack, then `control.undo`/redo runs it" — leaves the captured pointer valid. What
  changed underneath it is the channel vector, and that is exactly what the closures already re-resolve
  when they run: `liveRouteEnds` (`src/core/ControlMixerSupport.cpp:280-291`) resolves both persistent
  `ch-<n>` ids through `resolveMixerChannel` and returns the *current* indices, and `findMixerRoute`
  (`:191-202`) re-resolves `Engine::mixer()` and re-checks the sender index before returning a route.

### (c) A step cannot outlive the mixer: the stack and the mixer share a lifetime

- `control::addUndoStep` (`src/core/ControlReversibility.cpp:147-152`) stores the closures in
  `Engine::projectJournal()`, and `ProjectJournal::addJournalAction` (`src/core/ProjectJournal.cpp:314-329`)
  pushes them onto `m_undoCheckPoints` (`:326`), a member of the journal. An undo step's lifetime is the
  `ProjectJournal`'s lifetime, and nothing else owns it.
- The journal and the mixer are created in the same function (`src/core/Engine.cpp:71`
  `s_projectJournal = new ProjectJournal;`, `:74` `s_mixer = new Mixer;`) and destroyed in the same function
  (`:120` the mixer, `:129` the journal). `deleteHelper` nulls both. After the mixer is deleted,
  `Engine::destroy()` deletes the audio engine (`:121`), the LV2/LADSPA managers (`:124-126`) and then the
  journal (`:129`); none of them replays an undo action (the steps are plain `std::function`s held by the
  journal, and it declares no destructor that would run them).
- With the journal gone, `addUndoStep` is a no-op (`ControlReversibility.cpp:150`) and `control.undo` has
  no stack to unwind. So no step can execute against a destroyed or replaced mixer, and there is no way to
  get a *new* mixer while an *old* journal (the only holder of a step) survives: both are replaced only by
  `Engine::init`, which replaces both.

### (d) The capture is the house pattern; callers and siblings were checked

- The same shape is the accepted pattern in this tree: `src/core/ControlCommandsVca.cpp:155`
  (`auto mixerRef = mixer;`) with closures at `:157-161`, `:205-208` and `:289-299`, and
  `src/core/ControlCommandsVcaEditSet.cpp:76-89` and `:139-`. Every one of them dereferences the captured
  mixer inside an undo/redo closure and is safe for the same reason.
- The sibling that resolves at replay instead of capturing — `mixer.send_pan`
  (`src/core/ControlCommandsMixerListen.cpp:115-116` → `setSendPan(fromId, toId, …)`) — is equivalent:
  the object it finds on replay is the same object the capture would have held.
- The only two entry points into the functions under review are `src/core/ControlCommandsMixerRoutes.cpp:148`
  (`recordMixerRouteStep`) and `:212` (`recordMixerSidechainStep`). Both run `resolveRoutingEnds` first, which
  resolves live channels through `Engine::mixer()`, so the pointer is non-null and current when it is
  captured as well.

## Not changed

No product code and no test. Procedure steps 4/4b do not apply to this verdict: there is no fix to revert,
and no deterministic test can make the captured pointer stale without adding a way to replace the mixer,
which does not exist (`s_mixer` is a private static with no setter or test seam, `include/Engine.h:143-148`).
Adding one would be a product API change for a state the engine cannot reach. A test asserting "the pointer
is the same object before and after the project switch" would pass on the unmodified tree — that is the
point of the verdict, not a regression test. Nothing was weakened: no test, gate or ratchet was touched.

## Test matrix

| path | what it covers | evidence |
| --- | --- | --- |
| normal | route/send creation, then undo and redo replay through `liveRouteEnds` | `MixerListenTest` and `MixerToolsTest` PASS, `test-1.log` (2/2) |
| failure | an endpoint removed between record and replay: `liveRouteEnds` returns false and the step is a no-op (`:367`, `:379`, `:396`, `:408`) | code read; the endpoint-removal regressions already in `MixerToolsTest`/`MixerListenTest` pass above |
| exhaustion | none added; the mixer's channels are an unbounded vector (AGENTS.md verified fact) and nothing in this area has a cap | no change made |
| reconfiguration | project switch: `Song::clearProject()` → `Engine::mixer()->clear()` on the same Mixer object (`Song.cpp:1837`, `Mixer.cpp:2668-2686`); the step re-resolves ids | code read |
| audio thread | both closures run only from `control.undo` / `control.redo` on the control thread, never from `processImpl`/`play`; no code changed | code read |
| platforms | no code changed, so no Qt 5/6 or MSVC constraint is added | n/a |

## Commands and results

All commands ran in
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-94` (branch
`bugs/qwen-new-p21-94`, HEAD `8e48d6bd35` before the report commit). Logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-94.r1/logs`.

| Command | Log | EXIT |
| --- | --- | --- |
| `cmake --build build --target zene MixerListenTest MixerToolsTest -j4` | `build-1.log` | 0 — `Built target MixerToolsTest` / `Built target MixerListenTest`, `EXIT=0` |
| `cd build/tests && ctest -R '^(MixerListenTest\|MixerToolsTest)$' --output-on-failure` | `test-1.log` | 0 — `1/2 MixerListenTest … Passed`, `2/2 MixerToolsTest … Passed`, `100% tests passed out of 2` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (before the report: 0 changed files) | `gates-1.log` | 0 — `RESULT: PASS`, all eight rows PASS |
| same command with this report as the only changed file (1 changed file) | `gates-2.log` | 0 — `RESULT: PASS`, all eight rows PASS (`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity` "no new item in your files", `file-length` "no new item in your files") |

The two tests above are the existing registered regressions for the code under review: they drive
`recordMixerRouteStep` / the send family through `control.undo` after a channel reorder, after an endpoint
removal and across a stale position, i.e. the replay path this finding is about, on this build.

## Self-check

Answers to `submit_check.py`'s ASK list for `new-p21-94`:

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** — Not
   applicable: the verdict is FALSE-POSITIVE and this session changed no product code, so there is no
   change to revert and no RED/GREEN pair to produce. What a reviewer can re-run instead is the existing
   family (`test-1.log`, EXIT 0) and check the code references in (a)-(d).
2. **"The test is deterministic."** — No new test. The two that were run contain no clock, sleep, thread or
   random input in the assertions the report relies on: fixed channel ids, fixed send amounts, synchronous
   `Mixer::moveChannelLeft` and `control.undo` calls.
3. **"The fix is at the cause and complete; every caller and sibling checked."** — No fix. Callers
   (`ControlCommandsMixerRoutes.cpp:148`, `:212`), the replay helper (`liveRouteEnds`,
   `ControlMixerSupport.cpp:280-291`), the route lookup (`findMixerRoute`, `:191-202`) and the sibling
   closures (`ControlCommandsMixerListen.cpp:115-116`, `ControlCommandsVca.cpp:155-161/205-208/289-299`)
   were all read; all are consistent with "`Engine::mixer()` is the same object for the life of the stack".
4. **"No collateral damage."** — No product file changed, so no saved project, undo step, command reply or
   audio-thread path can change. `feature_check.py` passes with the report as the only changed file (`gates-2.log`, EXIT 0),
   including `no-upstream-regression` and `fork-sources`.
5. **"FALSE-POSITIVE: the code (file:line) that shows it."** — `include/Engine.h:66-69` and `:133-148`
   (singleton accessor, nulling helper, private static with no setter); `src/core/Engine.cpp:47,71,74,120,129`
   (the only assignments and the paired destruction of mixer and journal); `src/core/ControlReversibility.cpp:147-152`
   and `src/core/ProjectJournal.cpp:314-329` (the step lives on the journal's stack); `src/core/Song.cpp:1762,1837`
   and `src/core/Mixer.cpp:2668-2686` (a project switch clears the same mixer in place); `src/core/ControlMixerSupport.cpp:280-291`
   (the replay-time id resolution that handles the state a project switch really changes).

## Other findings

- Undo steps are *not* dropped by `Song::clearProject()`: it only suspends journalling for the clear
  (`src/core/Song.cpp:1775-1776`) and clears the mixer (`:1837`); the fff search for `clearJournal` found
  callers only under `tests/`. A route step recorded before a project replacement can
  therefore be replayed afterwards, where `ch-<n>` may name a different channel of the new document. That is
  still not the pointer bug reported here (the mixer object is the same and `liveRouteEnds` stays in bounds),
  but whether a document replacement should empty the stack is a design question for the undo contract, not
  something this finding establishes. Not changed here.
- The capture style is mixed in this family: some mixer closures capture `Engine::mixer()` (`recordMixerRouteStep`,
  `recordMixerSidechainStep`, the VCA closures) and some resolve it by id at replay (`setSendPan`). If a future
  change makes the mixer per-document, every one of them has to change together; a narrowly scoped follow-up
  could state that invariant in the header of `ControlMixerSupport.h` rather than in code. I did not add such a
  rule here: it would flag accepted, working code and this unit does not have evidence that a per-document mixer
  is planned.
