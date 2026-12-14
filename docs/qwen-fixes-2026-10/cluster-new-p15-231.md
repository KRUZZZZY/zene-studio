FALSE-POSITIVE

# Cluster new-p15-231: "Frozen playback copies the tempo map on the audio thread"

## The claim

`Track::playFrozenTake()` assigns `m_frozenLastMap = map` inside the `withRealtimeMap` callback, on the
render thread. The finding says: *if* `TempoMap` owns dynamically sized event storage, this copy could
allocate or free on the audio thread, especially after an edit that adds events. Its own confidence is
"low".

## Why it is not a defect

The condition doesn't hold. `TempoMap` owns no dynamic storage, so the copy can't allocate or free:

- `include/TempoMap.h:160-161`: `//! A fixed capacity is what keeps every operation allocation-free.`
  `static constexpr int MaxEvents = 128;`
- `include/TempoMap.h:267-269`: the only data members are `std::array<TempoMapEvent, MaxEvents> m_events{}`,
  `int m_count` and `bool m_active`.
- `include/TempoMap.h:86-96`: `TempoMapEvent` holds only `tick_t`, `bool` and `int` fields. It has no
  container, no `QString` and no pointer.
- `TempoMap` declares no copy constructor, copy assignment or destructor. Its `operator==` (`:234`) is a
  comparison, not a copy.
- "Increases the map's event count" can't grow storage. The capacity is a compile-time constant, and
  `addEvent`/`set` return false for a full map (`include/TempoMap.h:196-207`).
- The audio-thread read side is already the fixed realtime storage that the finding's "fix:" line asks for.
  `withRealtimeMap` (`include/TempoMap.h:354-371`) pins one of the two preallocated `m_rtSlots`
  (`:403`) and does not lock, wait or allocate. The control thread fills the idle slot in `publishRealtime`
  (`:387-397`).
- The call site is `src/core/Track.cpp:1634-1637` (`m_frozenLastMap = map;` at `:1636`). The member is
  `TempoMap m_frozenLastMap{}` (`include/Track.h:615`), a value of that same fixed-size type held inside
  `Track`.
- The other writer of the same member, `adoptTempoMapForFrozenTake` (`src/core/Track.cpp:1563-1570`),
  runs on the control thread under `requestChangesGuard()`. Both calls come from the publish hook
  (`src/core/Song.cpp:164-171`) and the take load (`src/core/Track.cpp:1546-1549`). So it doesn't race the
  audio-thread pass, and it is the same allocation-free copy.

The assignment is therefore a trivially copyable, fixed-size copy of about 3.6 KB. The header's own
comment already accounts for a copy of this size on the audio thread (`include/TempoMap.h:280-281`, "one
fixed 128-event copy (about 3 KiB on the stack)").

## Evidence run this session (round 2)

Round 1 was sent back because its second session ended without a commit. The verdict is unchanged. In
round 2 every file:line cited in this report was re-read on the branch and still matches. The checks
below were rerun into the r2 log folder (`logs/` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-231.r2/logs`).
This commit carries the refreshed report.

The compile-time check is a scratch file in the log folder and is not committed:
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-231.r2/logs/trivial_check.cpp`. It checks
`std::is_trivially_copyable_v` for `TempoMapEvent` and `TempoMap`, and
`is_trivially_copy_assignable_v`, `is_trivially_destructible_v` and `is_nothrow_copy_assignable_v` for
`TempoMap`.

```
g++ -std=c++20 -fsyntax-only -Iinclude -Ibuild -Ibuild/src $(pkg-config --cflags Qt6Core) -fPIC logs/trivial_check.cpp > logs/01-trivial-check.log 2>&1; echo EXIT=$?
EXIT=0
```

Negative control (the same file with `!std::is_trivially_copyable_v<lmms::TempoMap>`). It proves the
asserts are really evaluated:

```
g++ ... logs/trivial_check_neg.cpp > logs/02-trivial-check-negative.log 2>&1; echo EXIT=$?
EXIT=1
trivial_check_neg.cpp:4:15: error: static assertion failed
```

A trivially copyable type with no user-provided copy operation is copied memberwise, here a fixed
`std::array` plus two scalars. That copy can't call an allocator.

No product code was changed, so there is no regression test and no red/green pair. Nothing was fixed.

## Gates

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/03-feature-check.log 2>&1; echo EXIT=$?
EXIT=0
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

- **The regression test fails without the product change and passes with it:** not applicable. The verdict
  is FALSE-POSITIVE, so no product file was changed and there is nothing to revert. The evidence is the
  compile-time check above: positive asserts EXIT=0, and the negated assert EXIT=1 with
  `static assertion failed`.
- **Deterministic test:** no test was added. The evidence is `static_assert` evaluated by the compiler, with
  no runtime, timing or threads involved.
- **Fix at the cause and complete / callers and siblings:** nothing was changed. Every writer of
  `m_frozenLastMap` was checked:
  - `src/core/Track.cpp:1636` is the audio thread, inside `withRealtimeMap`.
  - `src/core/Track.cpp:1568` is `adoptTempoMapForFrozenTake`. It is reached from `src/core/Song.cpp:170`
    (the publish hook, under `requestChangesGuard()` at `:169`) and from `src/core/Track.cpp:1459` and
    `:1549` (take install, under `requestChangesGuard()` at `:1546`).

  All of them copy the same trivially copyable fixed-size `TempoMap`.
- **No collateral damage:** no product code, data format or limit changed. The only change is this report.
- **FALSE-POSITIVE evidence (file:line / contract):**
  - `include/TempoMap.h:160-161`: the fixed `MaxEvents = 128`, with the stated contract "A fixed capacity
    is what keeps every operation allocation-free".
  - `include/TempoMap.h:267-269`: storage is `std::array` + `int` + `bool`.
  - `include/TempoMap.h:86-96`: `TempoMapEvent` is all scalars.
  - `include/TempoMap.h:354-371,403`: preallocated realtime slots.
  - Compile-time proof of `std::is_trivially_copyable_v<TempoMap>` (logs `01-trivial-check.log` EXIT=0,
    `02-trivial-check-negative.log` EXIT=1).

Delegation: in round 2, Haiku ran `feature_check.py` into `logs/03-feature-check.log` and returned EXIT=0 with
an all-PASS table, which I checked against the log tail myself. Sonnet and DeepSeek were not used. This verdict
needed no test, fix or build. The work was re-reading the cited lines and rerunning one 8-line compile check
and its negative control, which was smaller than writing a request for it.

## Other findings

None.
