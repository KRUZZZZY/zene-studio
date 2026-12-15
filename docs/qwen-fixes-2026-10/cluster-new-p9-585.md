FALSE-POSITIVE

# cluster new-p9-585 — the socket streambuf putback area is never filled

Finding: `src/3rdparty/ableton-link/asio/include/asio/basic_socket_streambuf.hpp` (the finding's
location reads `basic_socket_streambuf.h` with line 0; the text says `~296`, which is now inside
`underflow()` at `:284-336`).

Worktree `kads-new-p9-585`, branch `bugs/qwen-new-p9-585`. No product code changed, no test
changed: the defect is upstream asio's, in a class this product never instantiates, so there is no
Zene behaviour to fix and nothing in the product to make fail and then pass.

## What the code does (read in this session)

`underflow()` reserves eight putback bytes and then never fills them:

- `basic_socket_streambuf.hpp:59-66` — the buffers are `std::vector<char>`s value-initialised to
  512 bytes each (`get_buffer_(buffer_size)`), so the whole vector is `'\0'` at construction.
- `:305-306` — `detail::buffer_sequence_adapter<...> bufs(asio::buffer(get_buffer_) + putback_max)`
  receives into `[8, 512)` only.
- `:311-315` — on success `setg(&get_buffer_[0], &get_buffer_[0] + putback_max,
  &get_buffer_[0] + putback_max + bytes)`, i.e. `gptr() = eback() + 8`, which advertises eight
  putback positions in `[0, 8)` that nothing ever writes.
- `:535` — `enum { putback_max = 8 };`.

So the finding's "what" is accurate: the reserved space is never filled with the characters that
were just consumed.

## Why this is not a Zene defect

Three facts, each from a command whose output is in the log folder.

1. **The file is a byte-identical vendored copy of upstream asio 1.38.2, not fork code.**
   `git hash-object src/3rdparty/ableton-link/asio/include/asio/basic_socket_streambuf.hpp`
   prints `5c940e8f2c5b62c53eef6decb7c599a44d743da1`, exactly the blob sha `MANIFEST.tsv:29`
   records for `chriskohlhoff/asio@8806a68…`. `README.lmms:58-64` states the contract ("every
   vendored file is a byte-identical copy", with the verification loop) and `:66` starts the list of
   the only deliberate local modifications — all four are in Link's own
   `link/include/ableton/` adaptation layer, none in `asio/`. The same shape exists a second time,
   independently, in another vendored asio:
   `plugins/CarlaBase/carla/source/modules/hylia/link/asio/basic_socket_streambuf.hpp:436,443-444`.
   It is upstream's code, unmodified by this fork.

2. **No Zene translation unit instantiates the type, so `underflow()` is never emitted into a
   binary.** `nm -C --defined-only build/zene` has asio symbols (positive control in
   `nm-streambuf.log`) and zero matches for `socket_streambuf` or `socket_iostream` — the class and
   its member templates are only instantiated by `basic_socket_iostream`, and nothing constructs
   one. Source-level search for `socket_iostream`, `basic_socket_iostream` and `tcp::iostream`
   over the whole worktree matches only asio's own headers (both vendored copies) plus the
   registration/README lines; Link's asio use is `ip::udp::socket`
   (`link/include/ableton/discovery/AsioTypes.hpp:32`) and timers. The asio headers are parsed
   (`link/include/ableton/platforms/asio/AsioWrapper.hpp:61`, `#include <asio.hpp>`), but a parsed
   template emits nothing until it is used.

3. **The reported trigger is half wrong, and the bytes handed back are not stale input.** A scratch
   probe (source kept with the run logs as `probe/streambuf-probe.cpp`, built outside the tree with
   the command below) drives a real loopback TCP pair
   through the vendored `basic_socket_streambuf<ip::tcp>`, drains the first 504-byte get area, reads
   one byte after the refill, and then ungets twice. `probe-run.log`:

   ```
   first get area: consumed=504 last='J' gap=512 avail=0
   after refill: char='K' gap=9 avail=195
   unget #1 -> 75 'K': the expected character (expected the char just read 'K')
   unget #2 -> 0 '\u0000': a NUL that was never sent (expected the previous buffer's last char 'J')
   read after unget #2 -> 0 '\u0000': a NUL that was never sent
   sputbackc(previous buffer's last char) -> -1 (eof: refused, failbit would be set)
   ```

   `putback()` (`std::streambuf::sputbackc`) checks `gptr()[-1]` against its argument and refuses a
   pre-refill character with `eof` (asio does not override `pbackfail`), so it cannot restore a byte
   the caller did not pass in — the only reserved byte it can accept is the `'\0'` a caller itself
   supplies; and the one-character `unget()` that parsers use right after a refill is correct. Only
   a second putback past the refill reaches the reserved region, and what it returns is `'\0'` from
   the value-initialised vector (`:59-66`), not an indeterminate or previous-buffer byte. That
   residual upstream defect has no Zene caller — see Other findings.

## Commands and exit codes

All output is in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-585.r1/logs/`.

```
git hash-object src/3rdparty/ableton-link/asio/include/asio/basic_socket_streambuf.hpp
   -> 5c940e8f2c5b62c53eef6decb7c599a44d743da1   EXIT=0   (== MANIFEST.tsv:29)

cmake --build build --target zene -j4 > logs/build-zene.log 2>&1
   -> "Built target zene" (nothing to do; build/zene mtime unchanged)   BUILD_EXIT=0

nm -C --defined-only build/zene > logs/nm-zene.log 2>&1                  EXIT=0   (49245 lines)
nm ... | sed -n '/socket_stream/p;/socket_iostream/p' > logs/nm-streambuf.log
   -> asio symbols present (control), 0 socket_streambuf/socket_iostream  NM_EXIT=0

g++ -std=c++20 -O1 -DASIO_STANDALONE=1 -DASIO_NO_TYPEID=1 \
    -DASIO_VERSION_NAMESPACE=zene_link_asio_1_38_2 \
    -I<worktree>/src/3rdparty/ableton-link/asio/include \
    $TMPDIR/streambuf-probe.cpp -o $TMPDIR/streambuf-probe -pthread > logs/probe-build.log
   BUILD_EXIT=0
timeout 60 $TMPDIR/streambuf-probe > logs/probe-run.log 2>&1            RUN_EXIT=0

python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log
   -> every row PASS, "RESULT: PASS"                                     GATES_EXIT=0
```

No build or `ctest` of the test suite was needed: no product or test file changed. `git status
--porcelain` is empty in this tree apart from this report before it was committed.

## Re-verification in a second session

Every load-bearing fact above was re-checked from scratch in a second session on this branch before
the report was committed again; the new logs are in the same folder (`build-2.log`, `nm-zene-2.log`,
`nm-streambuf-2.log`, `probe-build-2.log`, `probe-run-2.log`, `gates-3.log`).

```
git hash-object src/3rdparty/ableton-link/asio/include/asio/basic_socket_streambuf.hpp
   -> 5c940e8f2c5b62c53eef6decb7c599a44d743da1                          HASH_EXIT=0
sed -n '29p' src/3rdparty/ableton-link/MANIFEST.tsv
   -> asio/include/asio/basic_socket_streambuf.hpp\tchriskohlhoff/asio@8806a68…\
      include/asio/basic_socket_streambuf.hpp\t5c940e8f2c5b62c53eef6decb7c599a44d743da1
sed -n '280,340p' src/3rdparty/ableton-link/asio/include/asio/basic_socket_streambuf.hpp
   -> underflow() unchanged: bufs(asio::buffer(get_buffer_) + putback_max) (:305-306),
      setg(&get_buffer_[0], &get_buffer_[0] + putback_max, &get_buffer_[0] + putback_max + bytes)

fff multi_grep  'ip::tcp', 'tcp::iostream', 'basic_socket_iostream', 'socket_streambuf'
   over 'src/ !3rdparty/'      -> 0 matches
   over 'plugins/ !CarlaBase/' -> 0 matches
   over 'tests/'               -> only tests/upstream-modifications.txt:1521-1522 (registration)

cmake --build build --target zene -j4 > build-2.log 2>&1
   -> "Built target zene", nothing rebuilt, build/zene mtime unchanged   EXIT=0
nm -C --defined-only build/zene > nm-zene-2.log 2>&1                      NM_EXIT=0  (49245 lines)
sed -n '/asio/p' nm-zene-2.log | wc -l                                    -> 711 (control)
sed -n '/socket_stream/p;/socket_iostream/p' nm-zene-2.log > nm-streambuf-2.log
   -> 0 lines                                                            SED_EXIT=0

g++ -std=c++20 -O1 -Wall -DASIO_STANDALONE=1 -DASIO_NO_TYPEID=1 \
    -DASIO_VERSION_NAMESPACE=zene_link_asio_1_38_2 \
    -I<worktree>/src/3rdparty/ableton-link/asio/include \
    logs/probe/streambuf-probe.cpp -o $TMPDIR/.../streambuf-probe -pthread
   -> PROBE_BUILD_EXIT=0   (src/3rdparty/ableton-link/asio/include/asio/version.hpp:
                            "#define ASIO_VERSION 103802 // 1.38.2", matching the repo's defines at
                            src/3rdparty/ableton-link/CMakeLists.txt:35-37)
timeout 60 $TMPDIR/.../streambuf-probe > probe-run-2.log 2>&1              PROBE_RUN_EXIT=0

python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gates-3.log
   -> every row PASS, "RESULT: PASS"                                      EXIT=0

python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p9-585 \
   > submit-check-3.log 2>&1
   -> every row PASS, "RESULT: PASS - submit"; the five ASK items are answered in
      the "## Self-check" section below                                 SUBMIT_EXIT=0
```

The probe's second run reproduces the first run exactly:

```
first get area: consumed=504 last='J' gap=512 avail=0
after refill: char='K' gap=9 avail=195
unget #1 -> 75 'K': the expected character (expected the char just read 'K')
unget #2 -> 0 '\u0000': a NUL that was never sent (expected the previous buffer's last char 'J')
read after unget #2 -> 0 '\u0000': a NUL that was never sent
sputbackc(previous buffer's last char) -> -1 (eof: refused, failbit would be set)
```

The vendoring contract's modification list was re-read too: `README.lmms:66-95` enumerates all four
deliberate local modifications (two ESP32 port files, the asio `Context.hpp` stop/join fix, the
Windows `ScanIpIfAddrs.hpp` fix), all under `link/include/ableton/`, and closes with "Every other
file is a byte-identical copy" (`:94-95`); `README.lmms:58-60` is the byte-identity contract itself.
Nothing under `asio/` is on that list, and `tests/upstream-modifications.txt:1522` registers this
header as fork-ADDED vendoring, not as a change to inherited code.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  There is no product change to revert — the verdict is FALSE-POSITIVE, and the pre-submit check
  accepts a claim-only closure for it. The evidence for the claim is the probe above
  (`probe-build.log` BUILD_EXIT=0, `probe-run.log` RUN_EXIT=0) and the `nm`/hash evidence; a test
  that asserted the probe's expectations would be a test of vendored third-party code that no
  product caller reaches, so it is deliberately not added.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The probe has no sleep or
  timer: it writes a fixed 700-byte payload (`byte i = 'A' + i%26`) to a loopback socket, drains the
  first get area by reading until `gptr() == egptr()` through a subclass seam, reads exactly one
  more byte, then ungets twice; assertions are on logical characters, not on receive boundaries.
  Its observations are recorded verbatim above.
- **The fix is at the cause and complete: every caller and sibling checked.** Nothing was changed.
  The callers/siblings checked: Link's asio surface (`AsioTypes.hpp:29-33` — address/UDP
  socket/endpoint only, `AsioWrapper.hpp:61-62` — `asio.hpp` and `system_timer.hpp`), the second
  vendored copy in `plugins/CarlaBase/.../hylia/link/asio/basic_socket_streambuf.hpp:436,443-444`
  (same unfilled reservation), and the ledger entry `tests/upstream-modifications.txt:1522` (the
  file is registered as fork-ADDED vendoring, not as a change to inherited code).
- **No collateral damage.** No product file, save format, project file or command surface was
  touched; the vendored file's `git hash-object` still equals `MANIFEST.tsv:29`, so the vendoring
  contract and every saved project are exactly as before. No audio-thread code, undo step or command
  was touched.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
  contract that shows it.** `basic_socket_streambuf.hpp:59-66,305-315,535` is upstream asio
  1.38.2 verbatim (`MANIFEST.tsv:29` == `git hash-object`), the vendoring contract at
  `README.lmms:58-66` keeps `asio/` byte-identical (all four local modifications are in
  `link/include/ableton/`), and no Zene TU instantiates the class (`nm` on the HEAD build has zero
  `socket_streambuf`/`socket_iostream` symbols; the only in-tree references are asio's own headers
  and the registration list). The product therefore has no behaviour this finding can change.

## Other findings

- **Upstream asio defect, for the owner of the next vendor bump.** The reserved putback region is
  never filled, so a putback deeper than the characters read since the last refill cannot reach the
  stream's characters: `sungetc()` returns `'\0'` and `sputbackc()` fails. The minimal upstream
  change is to copy `min(putback_max, egptr() - (eback() + putback_max))` bytes ending at `egptr()`
  into `[eback() + putback_max - n, eback() + putback_max)` before the `recv` in `underflow()`, so
  `setg` at `:313-314` advertises only characters that really were read. It is not applied here: it
  would be the first local modification to `src/3rdparty/ableton-link/asio/`, whose whole contract
  is byte identity with the pinned upstream blob (`README.lmms:58-64`), for a class no Zene target
  instantiates, and its only possible test would instantiate vendored third-party code that no
  product caller reaches. Recommended: report upstream (`chriskohlhoff/asio`) and take the fix with
  the next asio pin, or open a follow-up cluster if the owner wants the fork to carry it.
- **The patrol's location is imprecise** (`basic_socket_streambuf.h`, line 0): the file is `.hpp`
  and the function is at `:284-336`. Worth fixing in the scanner so the next pass cites a line.
