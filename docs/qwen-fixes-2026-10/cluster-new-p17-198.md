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

(filled in after the gate run)

## Other findings

- `plugins/Vst3Effect/Vst3Host.cpp:713-716`: output events a plug-in emits beyond 256 per chunk are
  refused by the SDK `EventList::addEvent` and are invisible to `droppedOutputEvents()`
  (`Vst3HostReports.cpp:78`). A host-owned `IEventList` whose `addEvent` bumps a counter when full
  would make them visible. Diagnostics only; not changed here.
