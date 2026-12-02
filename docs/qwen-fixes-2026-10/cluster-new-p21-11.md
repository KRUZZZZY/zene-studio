FALSE-POSITIVE

Cluster new-p21-11, bug 4 of 4: "bus.create uses createBusChannel result without validation" (`src/core/ControlCommandsBus.cpp`, historical line 114).

## Claim

The finding says that "if `Mixer::createBusChannel()` returns an invalid index, `mixer->mixerChannel(index)` is called and dereferenced without a null/validity check", reachable "when bus creation fails or returns -1 under an unusual mixer state".

That premise does not hold on this branch. `Mixer::createBusChannel()` has no failure path and no sentinel: it returns exactly the index `Mixer::createChannel()` returned, and `Mixer::createChannel()` computes that index as the current vector size *before* pushing the new channel and has a single `return`. The index is therefore always the position of a live channel, and `mixerChannel(index)` is that channel. The dereference at `src/core/ControlCommandsBus.cpp:121` cannot be on an invalid pointer.

Line numbers today (the finding's 114 has moved): the two lines in question are `src/core/ControlCommandsBus.cpp:120` (`const int index = mixer->createBusChannel();`) and `src/core/ControlCommandsBus.cpp:121` (`MixerChannel* channel = mixer->mixerChannel(index);`).

## Evidence

### (a) `Mixer::createBusChannel()` returns `createChannel()`'s index unchanged, and only that

- `src/core/Mixer.cpp:1720-1722`: `int Mixer::createBusChannel()` opens with `const int index = createChannel();` and after the `setIsBus(true)` / display-name work ends with `Engine::audioEngine()->doneChangeInModel();` (`:1741`) and `return index;` (`:1743`). No other return, no branch that rewrites `index`, no `-1`.
- The contract in the header says the same: `include/Mixer.h:706-709` "Create a parallel bus channel and return its index." — no failure result documented, no sentinel declared.

### (b) `Mixer::createChannel()` cannot fail and cannot return an index that names no channel

`src/core/Mixer.cpp:1107-1140`:

- `:1118` `const int index = m_mixerChannels.size();` — taken **before** the push.
- `:1120` `m_mixerChannels.push_back( new MixerChannel( index, this ) );` — the channel at that index is created here.
- `:1123-1137` connect / resizeLatencyScratch / `clearChannel( index )` / the solo mute — all operate on that same, already-existing channel.
- `:1139` `return index;` — the function's **only** return statement; there is no early return, no `if (...) return -1;`, no `try`/`catch` that could turn a failure into a return value.

`numChannels()` is `m_mixerChannels.size()` (`include/Mixer.h:809-811`), and `clearChannel()` (`src/core/Mixer.cpp:2620-2684`) resets a channel in place (fader, pan, sends, receives, bus flag); the vector it belongs to is not touched, so the index cannot be invalidated by the creation path itself.

### (c) `mixerChannel(index)` for that index is a valid, non-null channel

- `include/Mixer.h:663-669`: `mixerChannel(int _ch)` returns `m_mixerChannels[_ch]`; in an `LMMS_TESTING` build it first refuses `_ch < 0 || _ch >= size` through the new-p14-29 seam. With `index` produced by (b), neither condition is true: the pointer returned is the `MixerChannel` just created.
- Consequence for the finding's two scenarios: "returns -1" cannot happen; "returns an index without a channel" cannot happen either, so there is no state in which `channel->m_name` / `channel->isBus()` / `control::channelIdOf(channel)` is a null dereference.
- The handler cannot even be the first consumer of a bad index: `createBusChannel()` itself dereferences it before returning — `m_mixerChannels[index]->setIsBus(true);` at `src/core/Mixer.cpp:1730`, plus the four `setDisplayName` calls that follow on the same element. An invalid index would already have been dereferenced inside the mixer, before `ControlCommandsBus.cpp:121` ever runs. Only one removal path exists (`Mixer::deleteChannel`, `src/core/Mixer.cpp:1488`, under the change mutex at `:1388`), and the two handler statements are adjacent on the control thread.

### (d) No exhaustion path exists to make creation fail

The mixer's channels are an unbounded `std::vector`; there is no `MAX_MIXER_CHANNELS` and no "mixer is full" refusal anywhere in `createChannel()` / `createBusChannel()` (this is the project's own verified fact: "Mixer channels are an unbounded vector; there is no MAX_MIXER_CHANNELS", AGENTS.md).

### (e) The engine lifecycle keeps the audio engine alive across that call

`createChannel()` starts with `Engine::audioEngine()->requestChangeInModel()` (`src/core/Mixer.cpp:1116`). `Engine::init` creates `s_audioEngine` (`src/core/Engine.cpp:72`) **before** `s_mixer` (`src/core/Engine.cpp:74`), and `Engine::destroy` deletes the mixer (`src/core/Engine.cpp:120`) before the audio engine (`src/core/Engine.cpp:121`). So whenever a mixer exists, the audio engine it is asked to lock does too.

### (f) Siblings and callers are consistent — none of them validate the created index either, because none can get a bad one

- The command that shares this shape, `mixer.add_channel`, does exactly the same: `src/core/ControlCommandsMixer.cpp:287` `const int index = mixer->createChannel();` then `:293` `control::channelIdOf(mixer->mixerChannel(index))` with no check, and its undo lambda `:286` `[mixer]() { mixer->createChannel(); }`.
- Product callers of `createBusChannel` (fff `grep createBusChannel`, files: `include/Mixer.h`, `src/core/Mixer.cpp`, `src/core/ControlCommandsBus.cpp`, `src/tracks/TrackFolder.cpp` = a comment, `include/ControlRegistryGroups.h` = group text): the only product call site is this handler, `src/core/ControlCommandsBus.cpp:119-120`. Every other hit is a test (`tests/src/core/PhaseDSidechainTest.cpp:910-911` and friends assert `isBusChannel(bus)`, i.e. they already rely on the returned index naming a bus).
- The bus family's other handler does validate, at the point where validation is meaningful: `handleBusRemove` resolves the caller's `ch-<n>` through `resolveMixerChannel(...)` and returns the typed error when the id names no channel (`src/core/ControlCommandsBus.cpp:152-154`). Creation takes no caller-supplied id, so there is nothing to resolve.
- `handleBusCreate` does guard the one input it has: `mixer == nullptr` returns `ControlErrorKind::NotFound` (`src/core/ControlCommandsBus.cpp:99-104`).

## Not changed

No product code was changed. Adding an index/pointer check after `createBusChannel()` would be dead code — the guarantee in (a)-(d) is unconditional — and the sibling close-out of the identical pattern, `docs/qwen-fixes-2026-10/cluster-new-p21-42.md` (FALSE-POSITIVE, `createChannelFor` / `mixer.add_channel` shape), reached the same conclusion.

Consequently procedure steps 4/4b (write a failing test first, then prove it catches the regression by reverting the product change) are not applicable to this verdict: with no product change there is no RED run to produce, and a test asserting "the created index is valid" would pass on the unmodified tree — which is precisely the point of the verdict, not a regression test. Nothing was weakened: no test, gate or ratchet was touched.

## Commands and results

All commands were run in this worktree (`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-11`, branch `bugs/qwen-new-p21-11`, HEAD `3436a808b6` before the report commit). Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-11.r1/logs`.

| Command | Log | EXIT |
| --- | --- | --- |
| `cd build/tests && ctest -R '^ControlBusCommands$' --output-on-failure` | `test-1-control-bus-commands.log` | 0 — `1/1 Test #917: ControlBusCommands ... Passed 2.84 sec`, `100% tests passed out of 1`. This is the area's existing registered end-to-end test: it drives the real `zene` binary over the control socket and asserts `bus.create` returns a channel the engine itself calls a bus (`tests/control-bus-commands.py:158-175`), so the handler's normal path is proven on this build. |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log` | 0 — `RESULT: PASS`, all eight rows PASS (`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity` "no new item in your files", `file-length` "no new item in your files"). |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p21-11` | `submit-check-1.log` | 0 — `RESULT: PASS - submit`; rows: commits on the branch PASS, working tree clean PASS, report PASS, "tests added or changed" PASS (`claim-only closure`), gates PASS. |

No test was added, so no RED/GREEN pair exists; no build was needed because no compiled file changed (the gate run above is on the untouched build tree, and the branch's `zene` binary was already built).

Re-runs after the report edits gave the same tables: `gates-3.log` (`RESULT: PASS`, `GATES_EXIT=0`) and `submit-check-3.log` (`RESULT: PASS - submit`, `EXIT=0`), with the report as the one changed file.

## Self-check

Answers to `submit_check.py`'s ASK list for this unit (`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p21-11` → `RESULT: PASS - submit`, EXIT 0, log `submit-check-1.log`):

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** — Not applicable: the verdict is FALSE-POSITIVE, so there is no product change to revert and nothing to regress. The claim is closed by the code references in (a)-(f), which a reviewer can check with `sed -n '1107,1140p;1720,1748p' src/core/Mixer.cpp` and `sed -n '663,669p;706,709p' include/Mixer.h`. No RED/GREEN exit codes exist and none are claimed.
2. **"The test is deterministic: no wall-clock timing, sleeps or races."** — No test was written. The one test I ran, `ControlBusCommands`, is the pre-existing registered ctest (control socket, fixed request ids, no sleeps in the assertions this report relies on); its result was EXIT 0 above. The verdict itself rests on static code, which is deterministic by nature.
3. **"The fix is at the cause and complete: every caller and sibling checked and stays consistent."** — No fix was made, so nothing to keep consistent. I did check every product caller of `createBusChannel` (only `src/core/ControlCommandsBus.cpp:119-120`), the shared creation primitive's callers shape (`mixer.add_channel`, `src/core/ControlCommandsMixer.cpp:287-293`, same unvalidated use, same guarantee), and the one handler in this family that does validate (`bus.remove` → `resolveMixerChannel`, `src/core/ControlCommandsBus.cpp:152-154`). All are consistent with "creation cannot return a bad index".
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it."** — No product file changed, so no saved data, project load, undo step or command surface can change. `feature_check.py` ran on the unchanged sources with `RESULT: PASS` (EXIT 0), including `no-upstream-regression` and `fork-sources`.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it."** — Given in (a)-(f): `src/core/Mixer.cpp:1720-1722` (bus creation returns `createChannel()`'s index), `src/core/Mixer.cpp:1118-1139` (index = size before push, single `return index;`), `include/Mixer.h:663-669` (`mixerChannel` returns that element), `include/Mixer.h:706-709` (the documented contract: "return its index"), `include/Mixer.h:809-811` (`numChannels()` = vector size), plus the sibling `src/core/ControlCommandsMixer.cpp:287-293` which relies on the same guarantee.

## Other findings

- `Mixer::createBusChannel()` takes the change mutex twice (`createChannel()` releases it at `src/core/Mixer.cpp:1137`, then `:1728` re-acquires). That is deliberate per the D3 comment, but the window between them is not protected against a concurrent `Mixer::clear()`; it is a design question about concurrent mixer topology edits, not this finding, and by design no command path in this build reaches it: the control server dispatches from a `QSocketNotifier` on the main thread (`src/core/ControlServerSocket.cpp`), the same thread project load/close calls `Mixer::clear()` from, so a handler and a `clear()` do not overlap. Not fixed here. (I did not run TSan: local TSan does not run on this box, so this is reasoning about the design, not a measured result.)
- The finding's suggestion (a null check on the created channel) would be dead code in every build, including `LMMS_TESTING`, where the out-of-range branch of `mixerChannel()` can only be taken by a caller that passes an index it did not get from creation.
