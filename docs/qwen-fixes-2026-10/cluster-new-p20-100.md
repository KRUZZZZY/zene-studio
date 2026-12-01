FIXED

# cluster new-p20-100 — Reset leaves the POSIX fd-set maximum stale

Finding: `src/3rdparty/ableton-link/asio/include/asio/detail/posix_fd_set_adapter.hpp:49`
(historical line; `reset()` is at `:46-54` today): "`reset()` clears the descriptor set but
does not restore `max_descriptor_` to `invalid_socket`. Later `max_descriptor()` calls can
report a descriptor that is no longer in the set."

## Verdict: REAL

The code fact is confirmed on this branch, and the contract it breaks is written down twice in
the same vendored tree:

| Evidence | Where |
| --- | --- |
| `reset()` clears the fd_set and leaves `max_descriptor_` alone | `src/3rdparty/ableton-link/asio/include/asio/detail/posix_fd_set_adapter.hpp:46-54` (before the fix: `FD_ZERO(&fd_set_)` at `:49` and `}` at `:50`, nothing else) |
| The constructor starts from `invalid_socket`, so a reset adapter is *not* in the constructor's state | same file `:39-44` |
| The Windows sibling of the same class **does** restore it in `reset()` | `src/3rdparty/ableton-link/asio/include/asio/detail/win_fd_set_adapter.hpp:53-57` (`max_descriptor_ = invalid_socket;` at `:56`) |
| `max_descriptor()` is pure set state for its one caller, which re-derives `nfds` every pass from it | `impl/select_reactor.ipp:217` (`run`), `:229` (`fd_sets_[i].reset()`), `:231` (`socket_type max_fd = 0`), `:238` (`max_fd = fd_sets_[i].max_descriptor()`), `:265` (`socket_ops::select(static_cast<int>(max_fd + 1), ...)`) |
| The class the reactor holds | `src/3rdparty/ableton-link/asio/include/asio/detail/select_reactor.hpp:234` (`fd_set_adapter fd_sets_[max_select_ops];`), typedef at `fd_set_adapter.hpp:29-33` |

So the "when" clause in the finding is exact: the reactor resets all three sets on every pass,
re-sets only the descriptors that have pending operations, and then derives `nfds` from the
maxima. One high-numbered descriptor that leaves the set keeps `nfds` at that descriptor for
the rest of the process; `select()` then scans descriptors that are in none of its sets, and a
process `RLIMIT_NOFILE` lowered below that number makes `select()` fail with `EINVAL`
(`man 2 select`, ERRORS: "The `nfds` argument is negative or exceeds the `RLIMIT_NOFILE`
resource limit"). Nothing else in the adapter depends on the stale value: `set()` is
`descriptor > max_descriptor_` guarded, and the constructor proves `invalid_socket` is the
empty state.

Not ALREADY-FIXED: the upstream blob this tree pins is unchanged in `reset()`
(`git hash-object src/3rdparty/ableton-link/asio/include/asio/detail/posix_fd_set_adapter.hpp`
printed `2fc286421ba4a20918e806061db2415da58dd55d`, the pin in `MANIFEST.tsv:227`).

Not FALSE-POSITIVE: the class is inert on Linux/macOS/Windows today because `select_reactor.hpp`
is compiled only when the platform has neither io_uring/IOCP, epoll, kqueue nor dev_poll
(`select_reactor.hpp:20-23`, `asio/detail/config.hpp:909-915` defines `ASIO_HAS_EPOLL` on
Linux), but the header is this product's vendored code, a `-DASIO_DISABLE_EPOLL` build or a
select-only POSIX platform compiles that path unchanged, and the adapter's own sibling already
implements the contract the POSIX one was missing.

## The fix (at the cause, complete)

`posix_fd_set_adapter.hpp:46-54` now stores `invalid_socket` in `max_descriptor_` in `reset()`,
with a `Zene patch (new-p20-100)` comment in the style of the existing patch at
`asio/any_completion_handler.hpp:519`:

```
  void reset()
  {
    using namespace std; // Needed for memset on Solaris.
    FD_ZERO(&fd_set_);
    // Zene patch (new-p20-100): the maximum is part of what reset() clears, as it is in
    // win_fd_set_adapter. A descriptor that has left the set must not keep the nfds the
    // select reactor derives from it high.
    max_descriptor_ = invalid_socket;
  }
```

Callers and siblings checked, and left consistent:

- **Caller:** `select_reactor::run()` is the only reader of `max_descriptor()`
  (`impl/select_reactor.ipp:238`, `:246`, `:249`) and it resets before it sets, so the change
  can only make `nfds` smaller, never larger. `select_reactor` holds its own
  `fd_set_adapter` array (`select_reactor.hpp:234`); no other file in the vendored asio uses
  the class (`fd_set_adapter.hpp:29-33` is the only typedef).
- **Sibling:** `win_fd_set_adapter::reset()` already did this (`win_fd_set_adapter.hpp:56`), so
  the two adapters now agree.
- **Contract:** the constructor (`:39-44`) and the new `reset()` leave the object in the same
  state; `set()` and `is_set()` are untouched.
- **Wider type:** `max_descriptor()` returns `socket_type`; `invalid_socket` is `-1` on POSIX
  (`socket_types.hpp:304-305`), and the reactor floors its own `max_fd` at `0`
  (`impl/select_reactor.ipp:231`), so an empty set yields `nfds = 1` exactly as before.
- **Vendored-tree bookkeeping:** `tests/upstream-modifications.txt` — the row for this file now
  declares the one local change, points to the regression test and says the file differs from
  the `MANIFEST.tsv` pin by that line only (the same shape as the existing
  `any_completion_handler.hpp` row from new-p15-163). `MANIFEST.tsv` keeps the **upstream**
  blob pins, as new-p15-163 also decided.
- **The other copy of this upstream file**, `plugins/CarlaBase/carla/source/modules/hylia/link/
  asio/detail/posix_fd_set_adapter.hpp`, is Carla's own vendoring of asio, not the tree the
  `link.*` commands use (`src/core/AbletonLinkSession.cpp` → `zene_ableton_link` →
  `src/3rdparty/ableton-link`), and it is subject to the same epoll guard on every platform
  this product builds. It is left alone; see Other findings.

## Test matrix (written before the test, all covered)

| Path | Case | Test slot |
| --- | --- | --- |
| normal | a fresh adapter has no maximum; `set()` records the descriptor; the highest of several wins | `aFreshAdapterHasNoMaximum`, `setRecordsTheHighestDescriptor`, `setKeepsTheHighestOfSeveralDescriptors` |
| failure | `reset()` restores `invalid_socket` after a high descriptor | `resetRestoresTheMaximum` |
| failure | `reset()` drops the descriptors and the maximum together | `resetDropsTheDescriptorsItHeld` |
| reconfiguration | the reactor's `nfds` falls back when the high descriptor's operation leaves the set (`nfds` 201 → 4) | `theReactorNfdsShrinksAfterAHighDescriptorLeaves` |
| reconfiguration | repeated resets keep the empty state, and the next `set()` records the new descriptor | `repeatedResetsKeepTheMaximumInvalid` |
| exhaustion / boundary | `FD_SETSIZE - 1` is recorded and cleared | `theLastDescriptorBelowFdSetSizeIsRecorded` |
| exhaustion / refusal | `set(FD_SETSIZE)` returns false, does not raise the maximum, and leaves nothing behind | `aDescriptorAtFdSetSizeIsRefusedAndLeavesTheMaximumAlone` |
| audio thread | not applicable: the adapter is plain `fd_set` bookkeeping on the asio reactor (Link's own worker thread); the change is one store of an already-live member — no allocation, lock, wait, I/O or log | — |
| platforms | the class exists only on POSIX (`posix_fd_set_adapter.hpp:17-20`); the Windows build takes `win_fd_set_adapter`, whose `reset()` already restores the maximum, so the suite compiles to the no-op `main()` there (`AbletonLinkFdSetAdapterTest.cpp:205-213`). No Qt 6-only API, no `QSKIP`/`QEXPECT_FAIL` | — |

The test needs no seam: it drives `set()`/`reset()` directly and compares `max_descriptor()`
and `is_set()` against the contract. No thread, clock, sleep, socket or file descriptor is
involved — the descriptors (`3`, `7`, `200`, `FD_SETSIZE - 1`) are plain integers written into
an `fd_set`.

## RED / GREEN (exact commands and exit codes)

Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p20-100`,
logs `/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-100.r1/logs`.

RED, product change reverted (`fix.patch` holds only the header hunk):

```
$ git diff -- src/3rdparty/ableton-link/asio/include/asio/detail/posix_fd_set_adapter.hpp > .../logs/fix.patch
DIFF_EXIT=0
$ git apply -R .../logs/fix.patch
REVERSE_EXIT=0
$ cmake --build build --target zene AbletonLinkFdSetAdapterTest -j4      # logs/build-9.log
EXIT=0
$ cd build/tests && ctest -R '^AbletonLinkFdSetAdapterTest$' --output-on-failure   # logs/test-7.log
EXIT=8
```

`logs/test-7.log`: `FAIL!` for `resetRestoresTheMaximum`, `resetDropsTheDescriptorsItHeld`,
`theReactorNfdsShrinksAfterAHighDescriptorLeaves` (`Actual 201`, `Expected 4`),
`repeatedResetsKeepTheMaximumInvalid`, `theLastDescriptorBelowFdSetSizeIsRecorded`,
`aDescriptorAtFdSetSizeIsRefusedAndLeavesTheMaximumAlone`;
`Totals: 5 passed, 6 failed, 0 skipped`.

GREEN, fix restored:

```
$ git apply .../logs/fix.patch
APPLY_EXIT=0
$ cmake --build build --target zene AbletonLinkFdSetAdapterTest -j4      # logs/build-10.log
EXIT=0
$ cd build/tests && ctest -R '^AbletonLinkFdSetAdapterTest$' --output-on-failure   # logs/test-8.log
EXIT=0
```

`logs/test-8.log`: `1/1 Test #721: AbletonLinkFdSetAdapterTest ......   Passed`, `100% tests passed out of 1`.

`logs/test-1.log` is the first draft of the test against the unfixed header (`EXIT=8`, 6
failures). Its `aDescriptorAtFdSetSizeIsRefusedAndLeavesTheMaximumAlone` also asserted
`!is_set(FD_SETSIZE)`, which is `FD_ISSET` past the end of the set and therefore undefined;
that assertion was removed (`logs/build-4.log`, `logs/test-2.log`, `EXIT=8`, 6 failures) before
the fix. `logs/build-1.log` (`EXIT=2`, "No rule to make target") and `logs/configure-1.log`
(`EXIT=97`, bunny-guard: "configuring is the parent's job") are the two attempts it took to get
the new test target generated: `cmake --build build --target zene` regenerates the makefiles as
part of the build (`logs/build-2.log`, `EXIT=0`).

## Family run

```
$ cmake --build build --target zene AbletonLinkFdSetAdapterTest AbletonLinkAllocatorTest \
    AbletonLinkContextStopTest AbletonLinkWorkDispatcherTest AbletonLinkEsp32RunnerTest \
    LinkAudioCodecTest LinkAudioStreamTest -j4                 # logs/build-5.log
EXIT=0
$ cmake --build build --target AbletonLinkSessionTest AbletonLinkInteropTest -j4   # logs/build-6.log
EXIT=0
$ cd build/tests && ctest -R 'AbletonLink|LinkAudio' --output-on-failure    # logs/test-6.log
EXIT=8
```

`logs/test-6.log`: `LinkAudioStreamTest`, `LinkAudioCodecTest`, `AbletonLinkAllocatorTest`,
`AbletonLinkFdSetAdapterTest`, `AbletonLinkInteropTest`, `AbletonLinkEsp32RunnerTest`,
`AbletonLinkWorkDispatcherTest`, `AbletonLinkContextStopTest` all **Passed** (8/9).
`AbletonLinkSessionTest` **SegFault** — not mine: `logs/test-5.log` is the same run with the
product change reverted, and it segfaults the same way (in
`AbletonLinkSessionTest::twoParticipantsFormOneSession`, which first `SKIP`s because this host
does not deliver the Link multicast datagram, then dies in
`lmms::AbletonLinkSession::numPeers()` on address 0). It is listed under Other findings.

## Gates

```
$ python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>   # logs/gate-1.log
EXIT=1     (fork-sources FAIL, all-sources-reproduce FAIL: the new test was still untracked,
            so the manifests' git ls-files recipe did not derive it)
$ git add tests/src/core/AbletonLinkFdSetAdapterTest.cpp
$ python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>   # logs/gate-2.log
EXIT=0
```

`logs/gate-2.log`: `PASS` for fork-sources, all-sources-reproduce, no-upstream-regression,
check-namespace, no-tautology, doc-figures, complexity ("no new item in your files"),
file-length ("no new item in your files"); `RESULT: PASS`.

## Files changed

- `src/3rdparty/ableton-link/asio/include/asio/detail/posix_fd_set_adapter.hpp` — the one-line
  fix plus its comment (product change).
- `tests/src/core/AbletonLinkFdSetAdapterTest.cpp` — new regression test (9 slots).
- `tests/CMakeLists.txt` — registers it in the `LMMS_HAVE_ABLETON_LINK` list and links
  `ableton_link` for asio's include directories and `ASIO_STANDALONE` definitions.
- `tests/fork-sources.txt`, `tests/all-sources.txt` — the new test's scope registration.
- `tests/upstream-modifications.txt` — the vendored file's row now declares the local change and
  points at the test; one row for the `tests/CMakeLists.txt` registration.
- `docs/qwen-fixes-2026-10/cluster-new-p20-100.md` — this report.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
   Reverted: `git apply -R logs/fix.patch` → `REVERSE_EXIT=0`, rebuild `logs/build-9.log`
   `EXIT=0`, `ctest -R '^AbletonLinkFdSetAdapterTest$'` → `logs/test-7.log` **EXIT=8** with the
   six failures above. Restored: `git apply logs/fix.patch` → `APPLY_EXIT=0`, rebuild
   `logs/build-10.log` `EXIT=0`, same ctest → `logs/test-8.log` **EXIT=0** (`100% tests passed`).
2. **The test is deterministic: no wall-clock timing, sleeps or races.** It uses no seam because
   none is needed: `posix_fd_set_adapter` is a `fd_set` plus one `socket_type`. Every case calls
   `set()`/`reset()` with literal descriptors and compares `max_descriptor()`/`is_set()`; no
   socket is opened, no descriptor number is taken from the process, and there is no thread,
   clock, sleep, timer or `QTRY_*`. The reactor coupling is modelled by `nfdsFor()`, which
   repeats `max_fd + 1` from `impl/select_reactor.ipp:231-238, :265`, so the test fails on the
   consequence (a stale `nfds`) and not merely on an internal field.
3. **The fix is at the cause and complete: every caller and sibling checked.** The single caller
   is `select_reactor::run()` (`impl/select_reactor.ipp:229-265`) and the single sibling is
   `win_fd_set_adapter::reset()` (`win_fd_set_adapter.hpp:53-57`), which already restores the
   maximum — the two adapters now behave identically, and the constructor, `set()`, `is_set()`
   and `max_descriptor()` are unchanged. The `fd_set_adapter` typedef
   (`fd_set_adapter.hpp:29-33`) and the reactor's array (`select_reactor.hpp:234`) need no
   change. The only behaviour that changes is `max_descriptor()` after `reset()`: `invalid_socket`
   instead of the old high value, i.e. `nfds` can only go down.
4. **No collateral damage.** No project or save format touches this header: it is asio's internal
   `fd_set` adapter, not part of any `<z:...>` section, and nothing serialises
   `max_descriptor_`. No limit or check was added — `set()`'s `FD_SETSIZE` guard is untouched and
   still accepts everything it accepted before; a descriptor at the limit is still recorded, one
   above it is still refused, and the exhaust-path tests pin both. `zene` and every Link target
   were rebuilt (`logs/build-5.log`, `logs/build-6.log`, `logs/build-10.log`, all `EXIT=0`) and
   the `AbletonLink|LinkAudio` family still passes except the pre-existing `AbletonLinkSessionTest`
   segfault, which also fails with the change reverted (`logs/test-5.log`).
5. **Verdict evidence for a not-real claim:** not applicable — the verdict is FIXED, and the
   REAL evidence (the two adapters, the constructor, and the reactor's `nfds` derivation) is in
   the Evidence table above with file:line references.

## Other findings

- `AbletonLinkSessionTest` segfaults on this branch, with and without this change
  (`logs/test-5.log` reverted, `logs/test-6.log` with the fix): `twoParticipantsFormOneSession`
  `SKIP`s for missing multicast and the run then dies in
  `lmms::AbletonLinkSession::numPeers()` on a null address. Pre-existing, not fixed here.
- `plugins/CarlaBase/carla/source/modules/hylia/link/asio/detail/posix_fd_set_adapter.hpp` is
  Carla's own vendored copy of the same upstream file and has the same `reset()`. It is a
  separate third-party tree (never on the `link.*` command path) and is subject to the same
  epoll/kqueue guard on every platform this product builds, so it was deliberately left
  untouched rather than forking a second vendored tree in this fix.
- `src/3rdparty/ableton-link/README.lmms` still says "Local modifications: three, deliberate"
  and "Every other file is a byte-identical copy"; that list already predates new-p15-163's
  three asio allocator guards, so it is stale independently of this change. The divergence
  ledger (`tests/upstream-modifications.txt`), which is what Gate 6 reads, is up to date for
  this file. Worth one docs pass by its owner.
