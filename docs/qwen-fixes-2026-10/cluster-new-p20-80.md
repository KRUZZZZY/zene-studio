FALSE-POSITIVE

# Cluster new-p20-80 — nested tracks missing from strip descriptions (`src/gui/MixerStripInfo.cpp:144`)

## Verdict

FALSE-POSITIVE. The premise does not hold on this branch: a folder's children are not a second
list that `Song::tracks()` omits — they are rows of the same flat container list, so
`buildContext()` already walks them. The reported symptom (a strip of a track inside a folder
reading "Channel" with no input name) does not reproduce on the unmodified product code.

## Evidence: the code

| what | where |
|---|---|
| The walk the finding points at | `src/gui/MixerStripInfo.cpp:145-150` — `for (Track* track : Engine::getSong()->tracks())` inserts every folder's channel into `folderChannels` and every track's channel + name into `tracksInto`. |
| `tracks()` is the flat list, unfiltered | `include/TrackContainer.h:61` (`using TrackList = std::vector<Track*>`); `include/TrackContainer.h:86-89` (`tracks()` returns `m_tracks`). |
| `Song` adds no filter | `include/Song.h:84` — `class LMMS_EXPORT Song : public TrackContainer`; `Song` declares no `tracks()` of its own. |
| Every track registers itself, children included | `src/core/Track.cpp:285-317` — `Track::Track` calls `m_trackContainer->addTrack(this)`. |
| Children are rows of that same list | `include/TrackFolder.h:44-55` — a folder is "one more row of the SAME flat `TrackContainer::m_tracks` list, so iteration … and every existing consumer of `tracks()` keep working untouched"; children are REFERENCED, never owned, and membership derives from `Track::parentFolder()`. |
| `children()` cannot return anything outside it | `src/tracks/TrackFolder.cpp:220-230` — it walks `container->tracks()` and keeps `track->parentFolder() == this`. |
| The intended contract | `docs/TRACK-FOLDER-DESIGN.md:54-56` — "`Song` is itself the flat list". |
| The strip text the finding describes | `src/gui/MixerStripTags.cpp:121` and `:136` — the badge is `badgeText(describe(...))`, i.e. exactly the value the reproduction below reads. |

A recursive `TrackFolder::children()` walk added on top of that loop would collect every nested
track twice (`"<- Kick, Kick"`), so the suggested fix is not merely unnecessary — it would
introduce a defect in the same descriptions.

## Reproduction, product code unmodified

A temporary slot `aTrackInsideAFolderIsNamedOnItsStrip()` was appended to
`tests/src/gui/MixerModesTest.cpp`, built and run, then reverted with
`git checkout -- tests/src/gui/MixerModesTest.cpp`; the committed tree does not contain it. It

1. creates its own mixer channel, a sample track and a folder, and moves the track into the
   folder with `track.set_folder`; gives the track that channel;
2. asserts `buildContext().tracksInto.value(channel) == {child name}` — present, not missing;
3. asserts `describe(...).type == ChannelType::Track` and `badgeText(...) == "Track"`;
4. asserts the user-visible badge `strip(channel)->typeBadge()->text() == "Track"` and
   `window.mixer_view` `strips[channel].type == "track"`;
5. puts a second folder inside the first, gives it a child, switches it to routing
   (`track.set_routing`), and asserts `folderChannels` contains the nested folder's channel,
   `describe(...).type == ChannelType::Group`, badge `"Group"`, and the nested track is named as
   that channel's input.

Result: `514: PASS   : MixerModesTest::aTrackInsideAFolderIsNamedOnItsStrip()` on the unmodified
product code (`test-4.log`), `100% tests passed`, exit `0`. The reported symptom does not exist.

### Why a strip can legitimately read "Channel"

`typeOf()` (`src/gui/MixerStripInfo.cpp:55-61`) answers `Channel` when nothing plays into that
channel. A track still bound to master (the default binding value) feeds channel 0, and a channel
no track feeds is described as "Channel" — correctly, and independently of nesting. The
reproduction first hit a related, also-correct clamp: a track constructed before its channel
exists cannot hold the larger index in its model (`include/InstrumentTrack.h:360-363`,
`include/SampleTrack.h:73-76` model ranges are set from the channel count), which is why
`TrackFolder::routeChild` widens the range before routing
(`src/tracks/TrackFolder.cpp:352-362`). That clamp, not nesting, is what can leave a strip with no
input name; it is existing, intended behaviour and unchanged here.

## Commands and exit codes (as run this session)

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-80.r1/logs`. Builds were run with
`-j4`; ctest was run from `build/tests`.

| # | command | exit | log |
|---|---|---|---|
| 1 | `cmake --build build --target MixerModesTest -j4` (with the temporary reproduction slot) | 0 | `build-1.log` |
| 2 | `cd build/tests && ctest -R MixerModesTest --output-on-failure` (first version of the slot) | **8** | `test-1.log` — the slot's own setup bug: the channel was created after the track, so the track's model clamped 9 to 8 (`Actual 8 / Expected 9`); no product behaviour involved |
| 3 | `cmake --build build --target MixerModesTest -j4` (channel created first) | 0 | `build-2.log` |
| 4 | `cd build/tests && ctest -R MixerModesTest --output-on-failure` | 0 | `test-2.log` |
| 5 | `cd build/tests && ctest -R MixerModesTest -V` (shows the slot's line) | 0 | `test-3.log` — `514: PASS : MixerModesTest::aTrackInsideAFolderIsNamedOnItsStrip()` |
| 6 | `cmake --build build --target MixerModesTest -j4` (nested routing folder added to the slot) | 0 | `build-3.log` |
| 7 | `cd build/tests && ctest -R MixerModesTest -V` | 0 | `test-4.log` — the slot with all assertions PASS, 32 passed / 0 failed |
| 8 | `git checkout -- tests/src/gui/MixerModesTest.cpp` (revert the temporary slot) | 0 | `git status --short` empty |
| 9 | `cmake --build build --target MixerModesTest -j4` (tree as committed) | 0 | `build-4.log` |
| 10 | `cd build/tests && ctest -R MixerModesTest -V` (family unchanged) | 0 | `test-5.log` — 100% tests passed |
| 11 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` |
| 12 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p20-80` | 0 | `submit-1.log` |

Step 4b of the procedure (reverse the product patch, rebuild, watch the regression test fail)
does not apply: there is no product change to reverse. `git diff -- src include plugins` is empty
at the commit, which is itself the statement of the verdict. The reproduction run in rows 5 and 7
is the equivalent evidence in the other direction: the behaviour the finding calls broken passes
with no change at all.

## Registration

No product file changed — only this report. Nothing to add to `tests/fork-sources.txt` or
`tests/upstream-modifications.txt`, and the registration gate passes (`gates-1.log`).

## Self-check

**? The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
Not applicable to this verdict and stated as such: there is no product change to revert
(`git diff --stat -- src include plugins` is empty at the commit). The check that does exist was
run: a temporary reproduction slot written to assert the finding's own symptom PASSES on the
unmodified product code — ctest exit `0` (`test-4.log`), where a real defect would have produced a
failing assertion. The slot was reverted (row 8), so the tree carries no test that passes for a
change that is not there.

**? The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
values it uses).** The reproduction built its state through registered commands and model
setters (`track.set_folder`, `track.set_routing`, `Engine::mixer()->createChannel()`,
`mixerChannelModel()->setValue()`), waited on no timer and started no thread; every assertion is
an exact-value comparison (`QStringList`, `ChannelType`, badge text, `window.mixer_view` JSON).
The only ordering requirement is that the channel exists before the track that binds to it, which
the slot does explicitly.

**? The fix is at the cause and complete: every caller and sibling of what you changed was checked
and stays consistent.** Nothing was changed, so nothing can drift. All four consumers of
`buildContext()` were read and take the same `Context`: `src/gui/MixerView.cpp:584`
(`mixerstriptags::applyAll`), `src/gui/MixerModeBar.cpp:153`, `src/gui/MixerRoutingMatrix.cpp:182`
and `src/gui/ControlCommandsMixerView.cpp:79` (`window.mixer_view`) — which is why the reproduction
checks both the strip widget and the agent answer, and both already name the nested track.

**? No collateral damage: old projects and saved data still load as before, and any limit or check
you added does not hit other callers that legitimately exceed it.** No file that loads, saves or
describes a project was touched; the diff is this report. The one test family this area owns was
rebuilt from the reverted tree and re-run green (rows 9-10).

**? If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
contract that shows it.** FALSE-POSITIVE, with `src/tracks/TrackFolder.cpp:220-230` (children are
derived from `container->tracks()`), `include/TrackContainer.h:61,86-89` (that list is the flat
`std::vector<Track*>` `tracks()` returns), `include/TrackFolder.h:44-55` (folders are rows of the
same list; children referenced, not owned), `include/Song.h:84` (no override), and the intended
contract in `docs/TRACK-FOLDER-DESIGN.md:54-56` ("`Song` is itself the flat list"). The strip text
those facts produce was observed directly (rows 5 and 7).

## Other findings

- Pre-existing, not touched: `tests/src/gui/MixerStripFeaturesTest.cpp:242` skips a block when the
  build has no `console` module (`QSKIP("this build has no console module")`). It is unrelated to
  this cluster and was left exactly as it is.
- The `Channel` badge is reachable for a strip nothing feeds (a track still bound to master, or a
  routing folder's channel after its children were moved away). That is the intended description,
  not a defect, and it is the likeliest source of the patrol's observation.
