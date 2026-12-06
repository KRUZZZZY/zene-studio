FALSE-POSITIVE

# Cluster new-p9-245: LV2 extra-output cache does not dangle on reload

The finding says `m_extraOutPorts` stores non-owning pointers into `m_ports`, `addExtraPort()`
only appends, and a reload that recreates `m_ports` would leave dangling pointers that
`deliverOutputBuses()` dereferences. On this branch the precondition is false: `Lv2Proc::reload()`
never recreates the ports. The port objects are created once, in the constructor, and a reload
only destroys and re-instantiates the LV2 instance around them. The extra-output pointers therefore
stay valid for the whole lifetime of the `Lv2Proc`, and no dangling dereference is reachable from
the named path. No product code was changed; the suggested clear-in-reload would break the feature
(see "What the suggested fix would do").

## Evidence (file:line on this branch)

1. **Ports are created only in the constructor.** `src/core/lv2/Lv2Proc.cpp:204-211` is the
   `Lv2Proc` constructor; it calls `createPorts();` (line 209) then `initPlugin();` (line 210).
   A repository search for `createPorts` finds only that call (line 209), the definition
   (`src/core/lv2/Lv2Proc.cpp:1027`), and the declaration (`include/Lv2Proc.h:250`). No other
   call site exists in `src`, `include`, `plugins` or `tests`.
2. **`m_ports` is resized and filled only inside `createPorts()`.** `src/core/lv2/Lv2Proc.cpp:1102`
   (`m_ports.resize(maxPorts)`) and `:766` (`m_ports[portNum].reset(port)` in `createPort`) are the
   only places the owned vector is (re)populated; both run only from that one constructor-time call.
3. **`reload()` only suspends and restarts the instance.** `src/core/lv2/Lv2Proc.cpp:221` is
   `void Lv2Proc::reload() { Lv2ProcSuspender(this); }`. The suspender (`:183-199`) calls
   `shutdownPlugin()` on construction and `initPlugin()` on destruction. Neither calls
   `createPorts()`, and neither destroys or replaces any `Lv2Ports::Audio` object.
4. **`shutdownPlugin()` does not touch the port objects.** `src/core/lv2/Lv2Proc.cpp:516-524`
   deactivates and frees the Lilv instance and clears features/options; `m_ports` is untouched.
5. **`initPlugin()` reconnects the existing port objects.** `src/core/lv2/Lv2Proc.cpp:466-511`
   instantiates the plug-in and loops over the existing `m_ports.size()` (`:496-499`), calling
   `connectPort(portNum)` for each. `connectPort` visits the same port object, so the addresses
   cached in `m_extraOutPorts` remain the connected buffer owners after a reload.
6. **The sample-rate path is the same reload.** `plugins/Lv2Instrument/Lv2Instrument.cpp:170-176`
   (`onSampleRateChanged()` calls `reload()`), `:139-144` (`Lv2Instrument::reload()` calls
   `Lv2ControlBase::reload()`), and `src/core/lv2/Lv2ControlBase.cpp:127-130`
   (`for (const auto& c : m_procs) { c->reload(); }`) all funnel into the suspender above. No
   sample-rate path recreates ports either.
7. **The extra list is built only from those same objects, once.** `addExtraPort`
   (`src/core/lv2/Lv2Proc.cpp:380-383`) pushes `&audio`; its only caller is the `RegisterPort`
   visitor at `:1069`, inside `createPorts()`. The readers — `extraOutputCount()` (`:388-391`) and
   `copyExtraOutputToCore()` (`:396-399`) — dereference entries that were never invalidated.
   The owning vector is declared at `include/Lv2Proc.h:213` and the cache at `:219`; a vector of
   raw pointers frees nothing, and the cache is destroyed with the `Lv2Proc` that owns the ports.
8. **Sibling pointer caches share the same lifetime.** `m_inPorts`/`m_outPorts`
   (`include/Lv2Proc.h:215`), `m_midiIn`/`m_midiOut` (`:220`) and `m_latencyPort` (`:222`) are
   assigned only inside `createPorts()`/`createPort()` (`Lv2Proc.cpp:1066-1069`, `:1083`, `:1094`,
   `:763`) and are likewise never invalidated by `reload()`. The finding's mechanism, if it existed,
   would have to invalidate all of them; it invalidates none.

## History: the port-rebuilding reload predates the vector

`git show 5c37aa2e2e` (2023-10-21) removed port rebuilding from reload: its diff replaces the old
placement-new `reload()` (`this->~Lv2Proc(); new (this) Lv2Proc(...)`) with `Lv2ProcSuspender`,
moves `createPorts()` from `initPlugin()` into the constructor, and removes the `createPorts()`
call from `initPlugin()` (`logs/003-history.log`, EXIT 0). The `m_extraOutPorts` cache was
introduced later by `009f591b27` (the multi-output catch-up; `git log -S m_extraOutPorts`, EXIT 0),
and `git merge-base --is-ancestor` confirms `5c37aa2e2e` is an ancestor of `009f591b27` and
`009f591b27` is an ancestor of HEAD (both EXIT 0). No revision of this branch ever had both a
port-rebuilding reload and the extra-output vector, so the reported mechanism never existed here.
The same finding was previously adjudicated on a sibling branch in
`docs/qwen-fixes-2026-10/cluster-new-p15-104.md`; the code it cites is unchanged on this branch
except for line drift, re-verified above.

## What the suggested fix would do

`Lv2Instrument::publishOutputBuses()` runs once from the constructor
(`plugins/Lv2Instrument/Lv2Instrument.cpp:115`, definition `:243-253`) and counts
`control(0)->extraOutputCount()`. The published bus layout survives a reload. Clearing
`m_extraOutPorts` in `reload()`/`shutdownPlugin()` without rebuilding the ports would make
`extraOutputCount()` return 0 while the layout still exposes the auxiliary buses, so
`deliverOutputBuses()` (`:258-272`) would stop writing every extra bus after any sample-rate
change — a regression, not a fix. A clear at the top of `createPorts()` would be unreachable
(no second caller exists) and, taken alone, would still leave the sibling caches in point 8
stale if a second call ever appeared; that hypothetical is not this finding. The claim was
therefore not applied.

## Test matrix

No product change, so there is no RED/GREEN pair. The refuted path is the only one the finding names:

| Path | Evidence | Result |
| --- | --- | --- |
| Normal construction | `Lv2Proc.cpp:209`, `:1102`, `:1069` | Ports allocated once; extra pointers valid |
| Reload / sample-rate change | `Lv2Proc.cpp:221`, `:183-199`, `:516-524`, `:466-511`; `Lv2Instrument.cpp:170-176` | Instance recreated only; port objects untouched |
| Port-count change / exhaustion | `:1102` is the only `m_ports` resize, reachable only from the constructor | Not reachable after construction |
| Audio thread | No product change; `copyExtraOutputToCore` (`:396-399`) unchanged | No new allocation, lock, wait or I/O |
| Platforms | No header or source change | No platform-specific effect |

A test that forces a second `createPorts()` would have to use a seam that does not exist, against a
path no caller can reach; a test that merely reloads would pass identically with and without the
suggested clear (except that the clear would then report `extraOutputCount() == 0`, i.e. it would
fail the correct behaviour). Such a test would prove nothing about a dangling pointer, so none was
added. The existing LV2 fixture (`tests/data/lv2-test-instrument/lv2-test-instrument.ttl`) has only a
stereo output, so it cannot exercise extra buses either.

## Commands run and EXIT codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-245.r1/logs/`.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| Suspender/reload/constructor/init/shutdown code | `sed -n '183,224p'`, `'380,399p'`, `'466,524p' src/core/lv2/Lv2Proc.cpp` | 0 | `001-suspender-reload.log` |
| `createPorts`, control-base reload, instrument reload/publish/deliver | `sed -n '1027,1117p' src/core/lv2/Lv2Proc.cpp`, `'127,130p' src/core/lv2/Lv2ControlBase.cpp`, `'139,176p'` and `'243,272p' plugins/Lv2Instrument/Lv2Instrument.cpp`, `'210,225p' include/Lv2Proc.h` | 0 | `002-createPorts.log` |
| History of the cache and of the reload change | `git log --oneline -S m_extraOutPorts -- src/core/lv2/Lv2Proc.cpp include/Lv2Proc.h`; `git show 5c37aa2e2e -- src/core/lv2/Lv2Proc.cpp`; `git merge-base --is-ancestor 5c37aa2e2e 009f591b27`; `git merge-base --is-ancestor 009f591b27 HEAD` | 0 (all) | `003-history.log` |
| Call-site and reader searches | fff `multi_grep` for `createPorts`, `m_extraOutPorts`, `addExtraPort`, `deliverOutputBuses`, `onSampleRateChanged` over the worktree | 0 | cited inline above |
| Feature gate | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-245 > logs/004-feature-check.log 2>&1` | 0 | `004-feature-check.log`: all rows PASS, `RESULT: PASS` |

No build or ctest was run because the verdict required no product or test change; the only change
in this session is this report. Rebuilding `zene` could not bear on a code-path fact.

## Other findings

- `createPorts()` is not idempotent (it does not reset `m_inPorts`, `m_outPorts`, `m_midiIn`,
  `m_midiOut`, `m_latencyPort`, `m_connectedModels` or the model links before refilling). It is
  `private` (`include/Lv2Proc.h:250`) with exactly one caller, the constructor, so the
  non-idempotency is unreachable today; making it idempotent would be a defensive change for a
  hypothetical future caller, outside this finding.
- `reload()` does not take `requestChangeInModel()` around `shutdownPlugin()`/`initPlugin()`;
  whether the suspender is adequately synchronised with the audio thread is a separate concurrency
  question, outside this finding, and is not claimed either way here.

## Self-check

1. **Regression test fails without the fix, passes with it.** Not applicable: the verdict is
   FALSE-POSITIVE and no product change was made, so there is nothing to revert and no RED/GREEN
   pair. The finding's own suggested change (clear in reload) is a regression, as shown above;
   a test asserting `extraOutputCount()` survives a reload would pass on the current code and
   fail under that suggested change.
2. **Determinism.** Not applicable; no test was added. The verdict rests on call-graph facts
   (the single `createPorts()` call site and the suspender body), not on any timing observation.
3. **Fix at the cause, every caller and sibling checked.** The named cause (reload rebuilds
   `m_ports`) does not exist: `Lv2Proc.cpp:221` and `:183-199` show reload only suspends/restarts
   the instance, and `:1102` is the only `m_ports` resize. Every caller of the cache was walked:
   `addExtraPort` (sole caller `:1069`, inside the constructor-only `createPorts`),
   `extraOutputCount`/`copyExtraOutputToCore` (`:388-399`, read by
   `plugins/Lv2Instrument/Lv2Instrument.cpp:246` and `:268-269`), and the sibling raw-pointer
   caches `m_inPorts`/`m_outPorts`/`m_midiIn`/`m_midiOut`/`m_latencyPort`, which share the same
   constructor-only assignment and the same reload immunity.
4. **No collateral damage.** No code changed, so old projects, saved bus layouts and rendered
   output are exactly as before. No limit or check was added, so no legitimate caller can be
   newly rejected.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Code references: `src/core/lv2/Lv2Proc.cpp:209`
   (sole `createPorts()` call, in the constructor), `:221` (`reload()` is only the suspender),
   `:183-199` (suspender calls `shutdownPlugin()`/`initPlugin()` only), `:516-524`
   (`shutdownPlugin()` leaves `m_ports` alone), `:466-511` (`initPlugin()` reconnects the existing
   ports), `:380-383` and `:1069` (`addExtraPort` and its sole caller), `:1102` (only `m_ports`
   resize), `include/Lv2Proc.h:213` and `:219` (owned ports and the non-owning cache), plus the
   history in `logs/003-history.log` showing the port-rebuilding reload was removed in
   `5c37aa2e2e` before the cache existed (`009f591b27`).
6. **Realtime, undo and commands.** No product change: nothing was added to the audio thread, no
   allocation/lock/log was introduced, undo is untouched, and no control command was added or
   altered (the diff is this report only).
7. **Registration and gates.** No product or inherited file changed, so no `fork-sources.txt` or
   `upstream-modifications.txt` entry is needed. The gate run is `004-feature-check.log`, EXIT 0,
   `RESULT: PASS` (all eight rows PASS).
