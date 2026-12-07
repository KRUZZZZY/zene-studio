FALSE-POSITIVE

# cluster new-p17-198: "VST3 output event list can grow on the audio thread"

new-p17-198: FALSE-POSITIVE

## The claim

`plugins/Vst3Effect/Vst3HostInternals.h:108` (historically :100) declares
`EventList outputEvents{kMaxMidiEventsPerBlock};`. The finding says the SDK `EventList` is
"constructed with a reserve of 256", so a plug-in that writes more than 256 events into
`ProcessData::outputEvents` during `processor->process()` makes the list grow (allocate) on the audio
thread, and the later cap in `collectOutputEvents()` comes too late.

## Why it is not real

The premise is wrong: the SDK `EventList` is not a reserving/growing container. It is a fixed array
allocated once, and `addEvent` refuses events beyond its capacity without allocating.

Evidence, from the SDK the build uses (`build/vst3sdk`, `git describe` = `v3.8.1_build_84`, commit
`3cdf9ca5d1f5b1b21e0a86832aa4abe55607bd96`, which is exactly the pin in
`cmake/modules/Vst3Sdk.cmake:6` and `:28`):

- `build/vst3sdk/public.sdk/source/vst/hosting/eventlist.h`: storage is `Event* events {nullptr};
  int32 maxSize {0}; int32 fillCount {0};` and `void clear () { fillCount = 0; }` (no free, no
  allocation).
- `build/vst3sdk/public.sdk/source/vst/hosting/eventlist.cpp`, constructor:
  `EventList::EventList (int32 inMaxSize) { FUNKNOWN_CTOR setMaxSize (inMaxSize); }`, and
  `setMaxSize` does `events = new Event[newMaxSize]; maxSize = newMaxSize;`: the only allocation,
  made when `HostedPlugin::Impl` is constructed (off the audio thread).
- same file, `addEvent`:
  ```cpp
  tresult PLUGIN_API EventList::addEvent (Event& e)
  {
  	if (maxSize > fillCount)
  	{
  		memcpy (&events[fillCount], &e, sizeof (Event));
  		fillCount++;
  		return kResultTrue;
  	}
  	return kResultFalse;
  }
  ```
  An event past `maxSize` (256 = `kMaxMidiEventsPerBlock`) is refused with `kResultFalse`; nothing
  grows, nothing is allocated. `docs/INSTRUMENT-HOSTING-SPEC.md:522` already records this contract
  ("`EventList::addEvent` returns `kResultFalse` when full - SDK `eventlist.cpp:65-74`").

Host side, nothing re-sizes the list on the audio thread:
- `plugins/Vst3Effect/Vst3Host.cpp:713-716` (`Impl::runChunk`): `outputEvents.clear();
  processData.outputEvents = &outputEvents; processor->process(processData);
  collectOutputEvents(offset);`. `clear()` only resets `fillCount`.
- `setMaxSize` is never called by the host: an fff search for `setMaxSize` in
  `plugins/Vst3Effect/` returns no matches (the only hits for `outputEvents`/`droppedOutput` are
  `Vst3Host.cpp:516,713,714,803,808,809`, `Vst3HostInternals.h:107,108,112`,
  `Vst3HostReports.cpp:78,80`).
- `plugins/Vst3Effect/Vst3Host.cpp:799-811` (`collectOutputEvents`) copies what the list holds into
  the fixed `std::array blockOutput` and counts overflow in `droppedOutput`; it never allocates.

So the "host-owned bounded `IEventList`" the finding proposes is what the SDK `EventList` already is.
No product change was made, so there is no regression test (there is no defect for one to fail on).

## What the host cannot see (not the reported bug)

Events a plug-in tries to add past 256 in one chunk are refused by `addEvent` and returned to the
plug-in as `kResultFalse`; the host does not count those refusals in `droppedOutput`. That is a
diagnostics gap, not an allocation on the audio thread; it is listed under Other findings and not
changed here (changing it would be a behaviour change outside this bug).

## Commands run (EXIT codes as seen this session)

- `git -C build/vst3sdk describe --tags` -> `v3.8.1_build_84`; `git -C build/vst3sdk log -1
  --format=%H` -> `3cdf9ca5d1f5b1b21e0a86832aa4abe55607bd96` (read with `sed -n` of
  `eventlist.cpp`/`eventlist.h`, EXIT 0).
- Gates and the completion check: see `## Gates` below.

## Gates

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> >
  logs/gates-1.log 2>&1; echo EXIT=$?` -> `EXIT=1`. The gate did not run: it died before printing
  its table, because the session's bunny-guard refused the script's own baseline checkout:
  ```
  bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 9913d36d5397025d1b7092097f50f6d50c652dc4' is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12). ...
    File ".../feature_check.py", line 60, in base_listings
  subprocess.CalledProcessError: Command '['git', '-C', '.../gate-baselines/tree', 'checkout', '-q', '--detach', '9913d36d...']' returned non-zero exit status 97.
  ```
  **Gates step: BLOCKED by the environment** (the gate needs a `git checkout` in a tree outside this
  worktree, which this lane may not run; not worked around, per the run rules). The diff of this
  branch is this report only (no product, test, CMake or list file changed), so no complexity,
  file-length or registration item can be new in it; this is reasoning, not a gate result.
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p17-198 >
  logs/submit-1.log 2>&1; echo EXIT=$?` -> `EXIT=1` (FAIL: missing Self-check section, which this
  revision adds; FAIL: gates, for the reason above).

## Self-check

- *Regression test fails without the fix and passes with it:* not applicable. The verdict is
  FALSE-POSITIVE and no product code changed, so there is no fix to revert and no test that could
  fail on the current code. A test that adds >256 events to an SDK `EventList` would pass on this
  branch; it would only pin the third-party SDK, not a Zene defect.
- *Deterministic test:* not applicable (no test added), for the same reason.
- *Fix at the cause and complete, callers and siblings checked:* no fix. The siblings of the cited
  member were checked: `inputEvents`, `chunkEvents`, `deferredEvents` and `outputEvents` are all the
  same SDK `EventList` with capacity `kMaxMidiEventsPerBlock` (`Vst3HostInternals.h:99,103,106,108`),
  so the same fixed-array argument covers all four; `setMaxSize` is never called in
  `plugins/Vst3Effect/` (fff search, no matches).
- *No collateral damage:* nothing in the product changed; projects and saved data are untouched.
- *FALSE-POSITIVE evidence:* SDK `build/vst3sdk/public.sdk/source/vst/hosting/eventlist.cpp`
  (`EventList::addEvent`: copies into `events[fillCount]` only while `maxSize > fillCount`, else
  returns `kResultFalse`; `setMaxSize` is the only `new`) at the pinned `v3.8.1_build_84` /
  `3cdf9ca5d1f5b1b21e0a86832aa4abe55607bd96` (`cmake/modules/Vst3Sdk.cmake:6,28`); host use at
  `plugins/Vst3Effect/Vst3Host.cpp:713-716` and `:799-811`; contract recorded at
  `docs/INSTRUMENT-HOSTING-SPEC.md:522`.

Delegation: Haiku ran `feature_check.py` and `submit_check.py` and summarised both logs (I re-read
`gates-1.log` myself to confirm the guard refusal). Sonnet and DeepSeek were not used: the verdict
needed no product change, test or build, so there was no engineering to hand down.

## Other findings

- `plugins/Vst3Effect/Vst3Host.cpp:713-716`: output events a plug-in emits beyond 256 per chunk are
  refused by the SDK `EventList::addEvent` and are invisible to `droppedOutputEvents()`
  (`Vst3HostReports.cpp:78`). A host-owned `IEventList` whose `addEvent` bumps a counter when full
  would make them visible. Diagnostics only; not changed here.
