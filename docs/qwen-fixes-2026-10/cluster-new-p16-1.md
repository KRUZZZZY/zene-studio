FALSE-POSITIVE

# Cluster new-p16-1 — "Scaling a linked clip skips content mirroring for link ID zero"

Finding (Luna patrol, historical line): `src/core/ControlCommandsClipArrange.cpp:187`
(now line 197) — the `linkId() > 0` check in `clip.time_scale` allegedly treats
a real link group whose ID is zero as unlinked, because "link IDs start at zero".

## Verdict: FALSE-POSITIVE — 0 is the unlinked sentinel by contract, and no path creates group 0

| Claim | Evidence (seen this session) |
| --- | --- |
| 0 means unlinked, by the recorded contract | `include/ClipLinks.h:45-49` — "`Clip::linkId()` is an int on the clip, 0 meaning \"unlinked\""; `include/Clip.h:218-226` — "0 when it is not linked"; `docs/LINKED-CLIPS.md:27-30` — "`0` meaning \"unlinked\"". Every sibling uses the same test: `src/tracks/MidiClip.cpp:199`, `src/core/ControlCommandsClip.cpp:364`, `src/gui/clips/ClipView.cpp:396`, `src/gui/clips/MidiClipView.cpp:67,140,246,337`. |
| The allocator never hands out 0 | `src/core/ClipLinks.cpp:105-112` — `allocateGroupId()` returns `id > 0 ? id : 1` with the comment "Never 0: 0 is \"unlinked\"". `ProjectIds::allocate()` does start at 0 (`src/core/ProjectIds.cpp:40-45,206-216` — the first object of a document is `<prefix>-0`), which is presumably what the patrol saw; the link allocator maps that first value to 1. The sole product caller is `src/core/ControlCommandsClipLink.cpp:222-224` (`clip.link_create`), which uses `allocateGroupId()` for a fresh group and the anchor's existing positive id otherwise. |
| Group 0 cannot be constructed by loading or saving | Save: `src/core/Clip.cpp:487-490` writes the `link` attribute only when `m_linkId > 0`. Load: `src/core/Clip.cpp:772-776` clamps to `max(0, …)` and observes the counter only when `> 0`. A hand-edited `link="0"` therefore reads back as unlinked everywhere, consistently: `ClipLinks::group(0)` is empty (`src/core/ClipLinks.cpp:83-86`) and `mirrorContent()` returns "the clip is not linked" for `linkId() <= 0` (`src/core/ClipLinks.cpp:220-224`), so no code path treats 0 as a group anywhere — not just at the cited line. |
| The cited guard is redundant-but-correct, not a skip | `src/core/ControlCommandsClipArrange.cpp:197` — `if (midi->linkId() > 0) { ClipLinks::mirrorContent(midi); }`; `mirrorContent()` itself no-ops for `linkId() <= 0`, so removing the guard would change nothing. Real groups (positive ids) do mirror on `clip.time_scale`: the existing regression test `ClipLinkTest::aTimeScaleIsSeenByTheOtherMember` (`tests/src/core/ClipLinkTest.cpp:597-623`, from cluster 3803) creates a group via `clip.link_create`, scales by 2, and asserts the other member's note moves 48→96 and length 24→48 with no divergence — it passes on this tree today (command 2 below). |
| 0-valid is a different field the patrol conflated this with | Take groups explicitly allow 0 and distinguish it with `hasTakeGroup()`: `include/Clip.h:197-212` ("Group id zero is valid, so callers use hasTakeGroup()") and the `takegroup` attribute is written when `>= 0` (`src/core/Clip.cpp:479-482`), unlike `link` (`> 0` only). The link field has no such 0-valid contract. |

So the premise "a clip belongs to the link group whose ID is zero" cannot occur:
creating a group goes through `allocateGroupId()` (never 0), loading `link="0"`
yields the unlinked sentinel, and saving an unlinked clip writes no `link`
attribute at all. There is no member whose scaling is skipped.

## What was and was not changed

No product file, test file, save format or command changed. The cited line keeps
its `> 0` guard, which matches the sentinel contract and every sibling call
site; calling `mirrorContent()` unconditionally would be a no-op refactor, not
a fix. `feature_check.py` confirms "0 changed files".

## Commands and exit codes (copied from this session's logs in the run's log folder)

| # | Command | Exit | Log |
| --- | --- | ---: | --- |
| 1 | `cmake --build build --target ClipLinkTest -j4` | 0 | `logs/build-1.log` |
| 2 | `cd build/tests && ctest -R '^ClipLinkTest$' --output-on-failure` (includes `aTimeScaleIsSeenByTheOtherMember`) | 0 — `1/1 Test #66: ClipLinkTest ... Passed` | `logs/test-1.log` |
| 3 | `cmake --build build --target RangeEditsTest ClipLinkPersistenceTest -j4` | 0 | `logs/build-2.log` |
| 4 | `cd build/tests && ctest -R '^(RangeEditsTest\|ClipLinkPersistenceTest)$' --output-on-failure` (time_scale paths; link save/load round-trip) | 0 — both passed | `logs/test-2.log` |
| 5 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 — `RESULT: PASS` (all 8 gates, "0 changed files") | `logs/gates-1.log` |
| 6 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p16-1` | see `## Self-check` | `logs/submit-1.log` |

Note on command 2: the first attempt (`ctest --test-dir build/tests …` from the
worktree root) exited 97 with bunny-guard's "run ctest from `<lane>/build/tests`"
message and ran no test; it was rerun from `build/tests` as shown. That earlier
output was overwritten in `logs/test-1.log` by the successful rerun.

## Self-check

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   Not applicable: verdict FALSE-POSITIVE, no product change, so there is no
   RED/GREEN pair. The existing `aTimeScaleIsSeenByTheOtherMember` test
   (`tests/src/core/ClipLinkTest.cpp:597-623`) already covers the real-group
   mirroring path and passes unmodified (command 2, exit 0).
2. **"The test is deterministic: no wall-clock timing, sleeps or races."**
   No test was added or changed. The tests run above are the tree's existing
   deterministic Qt tests (no sleeps/timing in the cited test; it drives
   `clip.link_create`/`note.add`/`clip.time_scale` synchronously and asserts
   positions).
3. **"The fix is at the cause and complete: every caller and sibling was checked."**
   No fix. Completeness of the claim: every `linkId()` consumer was checked —
   `ClipLinks::group/groupOf/mirrorContent/mirrorPresentation`
   (`src/core/ClipLinks.cpp:83-103,220,271`), the save/load pair
   (`src/core/Clip.cpp:487,772`), `clip.link_create`/`clip.link_remove`
   (`src/core/ControlCommandsClipLink.cpp:128,134,152,222,254`), the other
   mirror call site (`src/tracks/MidiClip.cpp:199`), split reporting
   (`src/core/ControlCommandsClip.cpp:364`) and the GUI views
   (`src/gui/clips/ClipView.cpp:396`, `src/gui/clips/MidiClipView.cpp:67,140,246,337,503,994`)
   — all treat `> 0` as linked and `0` as unlinked. `mirrorContent()` is itself
   a no-op for `linkId() <= 0`, so even the cited guard's presence/absence
   cannot change behaviour.
4. **"No collateral damage: old projects and saved data load as before; no limit or check hits other callers."**
   Nothing changed: no code, save format, command surface or gate was touched,
   so old projects load exactly as before. `feature_check.py`: all gates PASS,
   0 changed files (command 5).
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract."**
   Contract: `include/ClipLinks.h:45-49` and `docs/LINKED-CLIPS.md:27-30`
   (0 = unlinked). Allocator: `src/core/ClipLinks.cpp:105-112` (never returns
   0). Persistence: `src/core/Clip.cpp:487-490` (save) and `:772-776` (load).
   Runtime: `src/core/ClipLinks.cpp:83-86,220-224` (group 0 empty; mirror
   no-op). Behaviour today: `logs/test-1.log` (time_scale mirroring passes for
   a real group), `logs/test-2.log` (link persistence passes).

Submit check on this branch (`logs/submit-1.log`, exit 0):

    PRE-SUBMIT CHECK for new-p16-1
      PASS  commits on the branch
      PASS  working tree clean
      PASS  report docs/qwen-fixes-2026-10/cluster-new-p16-1.md
      PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
      PASS  gates (feature_check.py)
    ASK (answer each in the report's 'Self-check' section, with the evidence): all five answered above (items 1-5)
    RESULT: PASS - submit

## Other findings

- **Latent allocator collision, unreachable in product flow (not this finding):**
  `allocateGroupId()` maps a `0` from `ProjectIds::allocate()` to `1`
  (`src/core/ClipLinks.cpp:110-111`) without burning `1`, so if it were ever
  called twice with the counter still at 0/1, both groups would be numbered 1.
  In product flow the counter is far past 1 before `clip.link_create` can run
  (creating the Song, tracks and the two clips being linked each allocate ids;
  `ProjectIds::reset()` at `src/core/Song.cpp:2167` is immediately followed by
  track/instrument creation). Noted here only; not fixed in this cluster
  because it is not the reported defect and no product-reachable trigger was
  demonstrated.
- The patrol's premise matches the *take-group* field, where 0 is valid
  (`include/Clip.h:197-212`). A future patrol pass should not transfer that
  contract to `linkId()`.
