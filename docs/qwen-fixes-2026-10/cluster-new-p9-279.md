ALREADY-FIXED

# Cluster new-p9-279: MIDI worker shutdown flags have data races

Verdict: **ALREADY-FIXED**. The three worker flags the finding describes as
`volatile bool m_quit` are `std::atomic<bool>` on this branch, written with
`store()` and read with `load()` on both sides of the thread boundary, and each
has an existing `quitFlagIsAtomic` regression case in its own test binary. No
product code was changed. To prove the existing regression cases are real, I
temporarily put the finding's `volatile` form back into the three declarations
(and the matching writes and reads), and the tests failed; restoring the branch's
atomic form made them pass. The tree was restored byte-for-byte (`git status
--porcelain` empty).

## The finding and the code

The finding names three declarations (line numbers are historical, they have
moved) and says each worker reads the flag while another thread writes it.

| File and line now | Declaration | Destructor write | `run()` read |
|---|---|---|---|
| `include/MidiOss.h:79` | `std::atomic<bool> m_quit;` | `src/core/midi/MidiOss.cpp:128` `m_quit.store( true );` | `src/core/midi/MidiOss.cpp:278` `while( m_quit.load() == false && m_fd >= 0 )` |
| `include/MidiSndio.h:99` | `std::atomic<bool> m_quit;` | `src/core/midi/MidiSndio.cpp:239` `m_quit.store(true);` | `src/core/midi/MidiSndio.cpp:370` `while( !m_quit.load() && m_hdl )` |
| `include/MidiJack.h:136` | `std::atomic<bool> m_quit;` | `src/core/midi/MidiJack.cpp:149` `m_quit.store(true, std::memory_order_relaxed);` | `src/core/midi/MidiJack.cpp:280` `while( !m_quit.load(std::memory_order_relaxed) )` |

All three headers `#include <atomic>` (`include/MidiOss.h:32`,
`include/MidiSndio.h:33`, `include/MidiJack.h:41`). There is no plain or
`volatile` access to any of the three members left: the only occurrences of
`m_quit` in the three `.cpp` files are the three constructor initialisers, the
three `store()` calls above and the three `load()` calls above.

Siblings of the same worker family, checked so the answer is complete:
`include/MidiAlsaRaw.h:169` and `include/MidiAlsaSeq.h:226` both declare
`std::atomic_bool m_quit;`. `MidiWinMM` and `MidiApple` have no worker loop and no
quit flag; their input is refused through `MidiInputGate` (`include/MidiWinMM.h:55`,
`include/MidiApple.h:54`). So the whole raw-MIDI worker set is atomic.

The fix is on this branch. Three commits are ancestors of `HEAD`
(`git merge-base --is-ancestor <commit> HEAD` printed nothing and exited 0 for
each):

- `342df12175` "Fix JACK MIDI quit flag race (cluster new-p12-139)":
  `include/MidiJack.h` `- volatile bool m_quit;` / `+ std::atomic<bool> m_quit;`
  (plus the `.cpp` store/load and `MidiJackOutScheduleTest::quitFlagIsAtomic`).
- `178d2dbb4d` "fix: make sndio MIDI shutdown atomic (cluster new-p12-126-port)":
  the same change for `include/MidiSndio.h` / `src/core/midi/MidiSndio.cpp`
  (plus `MidiSndioTest::quitFlagIsAtomic`).
- `06e8e33d9e` "fix(cluster-new-p16-131): queue OSS MIDI output to a worker thread":
  `include/MidiOss.h` `- volatile bool m_quit;` / `+ std::atomic<bool> m_quit;`
  (plus `MidiOssTest::quitFlagIsAtomic`).

The inherited-file ledger records the same two files:
`tests/upstream-modifications.txt:5028` "include/MidiOss.h —
cluster new-p16-131/new-p9-281: ... make shutdown flag atomic" and
`tests/upstream-modifications.txt:2786` for `include/MidiSndio.h`
("cluster new-p12-126-port: the sndio MIDI shutdown flag is declared
std::atomic<bool> instead of volatile bool").

## Regression cases (existing, run here)

- `tests/src/core/MidiOssTest.cpp:122` `MidiOssTest::quitFlagIsAtomic`
- `tests/src/core/MidiSndioTest.cpp:240` `MidiSndioTest::quitFlagIsAtomic`
- `tests/src/core/MidiJackOutScheduleTest.cpp:97` `MidiJackOutScheduleTest::quitFlagIsAtomic`
  (it `QSKIP`s only when JACK is disabled; `build/lmmsconfig.h` defines
  `LMMS_HAVE_JACK`, `LMMS_HAVE_OSS` and `LMMS_HAVE_SNDIO`, so all three run)

Each one is a static assertion on the member type:
`QVERIFY((std::is_same_v<decltype(lmms::MidiOss::m_quit), std::atomic_bool>))`.
It is deterministic: no threads, no timers, no injected timing; it reads the
declared type of the class the target already links.

## Reversal proof run this session

The first reversal put the finding's own code back into the OSS client: the
declaration to `volatile bool m_quit;`, the destructor write to `m_quit = true;`
and the `run()` read to `while( m_quit == false && m_fd >= 0 )`. The second
reversal did the same for the sndio and JACK clients. The original files were
saved in the log folder (`control-MidiOss.h.bak`, `control-MidiOss.cpp.bak`,
`control-MidiSndio.h.bak`, `control-MidiSndio.cpp.bak`, `control-MidiJack.h.bak`,
`control-MidiJack.cpp.bak`) and the temporary diffs are `control.patch` and
`control-2.patch`, all in the log folder. Builds and tests ran from the worktree
root and from `build/tests` as the brief requires; every log is in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-279.r1/logs`.

| Phase | Exact command | Log | EXIT |
|---|---|---|---:|
| Build the three tests on the branch as it is | `cmake --build build --target MidiOssTest MidiSndioTest MidiJackOutScheduleTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?` | `build-1.log` | 0 |
| **GREEN, branch as it is** | `cd build/tests && ctest -R '^(MidiOssTest\|MidiSndioTest\|MidiJackOutScheduleTest)$' --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?` | `test-1.log` | **0** (3/3 passed) |
| Save the OSS files and write the reversed patch | `cp include/MidiOss.h .../logs/control-MidiOss.h.bak && cp src/core/midi/MidiOss.cpp .../logs/control-MidiOss.cpp.bak` then edits, then `git diff -- include/MidiOss.h src/core/midi/MidiOss.cpp > .../logs/control.patch` | `control.patch` | 0 |
| Build with the finding's `volatile` code | `cmake --build build --target MidiOssTest -j4 > .../logs/build-2.log 2>&1; echo EXIT=$?` | `build-2.log` | 0 |
| **RED, OSS flag reverted** | `cd build/tests && ctest -R '^MidiOssTest$' --output-on-failure > .../logs/test-2.log 2>&1; echo EXIT=$?` | `test-2.log` | **8** |
| Restore the OSS files | `cp .../logs/control-MidiOss.h.bak include/MidiOss.h && cp .../logs/control-MidiOss.cpp.bak src/core/midi/MidiOss.cpp` | — | 0 |
| Build everything again | `cmake --build build --target zene MidiOssTest MidiSndioTest MidiJackOutScheduleTest -j4 > .../logs/build-3.log 2>&1; echo EXIT=$?` | `build-3.log` | 0 |
| **GREEN, restored** | `cd build/tests && ctest -R '^(MidiOssTest\|MidiSndioTest\|MidiJackOutScheduleTest)$' --output-on-failure > .../logs/test-3.log 2>&1; echo EXIT=$?` | `test-3.log` | **0** |
| Save the sndio and JACK files and write the second reversed patch | four `cp` commands, edits, then `git diff -- include/MidiSndio.h include/MidiJack.h src/core/midi/MidiSndio.cpp src/core/midi/MidiJack.cpp > .../logs/control-2.patch` | `control-2.patch` | 0 |
| Build with the finding's `volatile` code | `cmake --build build --target MidiSndioTest MidiJackOutScheduleTest -j4 > .../logs/build-4.log 2>&1; echo EXIT=$?` | `build-4.log` | 0 |
| **RED, sndio and JACK flags reverted** | `cd build/tests && ctest -R '^(MidiSndioTest\|MidiJackOutScheduleTest)$' --output-on-failure > .../logs/test-4.log 2>&1; echo EXIT=$?` | `test-4.log` | **8** |
| Restore the four files | four `cp ...bak` commands back | — | 0 |
| Build everything again | `cmake --build build --target zene MidiOssTest MidiSndioTest MidiJackOutScheduleTest -j4 > .../logs/build-5.log 2>&1; echo EXIT=$?` | `build-5.log` | 0 |
| **GREEN, restored** | `cd build/tests && ctest -R '^(MidiOssTest\|MidiSndioTest\|MidiJackOutScheduleTest)$' --output-on-failure > .../logs/test-5.log 2>&1; echo EXIT=$?` | `test-5.log` | **0** |

The failures are the regression cases themselves, quoted from the logs:

- `test-2.log`: `FAIL!  : MidiOssTest::quitFlagIsAtomic() '(std::is_same_v<decltype(lmms::MidiOss::m_quit), std::atomic_bool>)' returned FALSE. ()`,
  then `Totals: 11 passed, 1 failed, 0 skipped` and `0% tests passed, 1 tests failed out of 1`.
- `test-4.log`: `FAIL!  : MidiJackOutScheduleTest::quitFlagIsAtomic() '(std::is_same_v<decltype(MidiJack::m_quit), std::atomic<bool>>)' returned FALSE. ()`
  and `FAIL!  : MidiSndioTest::quitFlagIsAtomic() '(std::is_same_v<decltype(lmms::MidiSndio::m_quit), std::atomic_bool>)' returned FALSE. ()`,
  then `0% tests passed, 2 tests failed out of 2`.
- `test-3.log` and `test-5.log`: `100% tests passed out of 3`.

After each restore `git status --porcelain` printed nothing, and the three
declarations read `std::atomic<bool> m_quit;` again
(`include/MidiOss.h:79`, `include/MidiSndio.h:99`, `include/MidiJack.h:136`).

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-1.log 2>&1; echo EXIT=$?`
gave **EXIT=0** on the unmodified tree, and again after this report was added
(`gates-2.log`). The table:

```
feature-check kads-new-p9-279 (base 8e48d6bd3, 0 changed files)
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

- **"The regression test FAILS with your product change reverted and PASSES with
  it (exit codes)."** No product change of mine exists to revert, so I reverted
  the fix that is already on the branch, in the exact form the finding describes
  (`volatile bool` plus plain `=` writes and reads). `test-2.log` EXIT=8 and
  `test-4.log` EXIT=8 are the RED runs; `test-3.log` and `test-5.log` EXIT=0 are
  the GREEN runs, each after a rebuild of `zene` and the three test targets. The
  failing assertions are quoted above.
- **"The test is deterministic: no wall-clock timing, sleeps or races."** All
  three cases are `QVERIFY` on `std::is_same_v<decltype(member), std::atomic_bool>`,
  evaluated once on the main thread: no seam, no injected time, no second thread,
  no sleep. The rest of `MidiOssTest` and `MidiSndioTest` use the fake device hooks
  (`zeneOssDeviceWrite/Close/Poll`, `mio_*`) and QSemaphore gates, not timers.
- **"The fix is at the cause and complete: every caller and sibling."** The flag
  is a private member of each client; the only accesses are the constructor, the
  destructor's `store()` and `run()`'s `load()` (three sites each, listed in the
  table above). Siblings checked: `MidiAlsaRaw` (`include/MidiAlsaRaw.h:169`) and
  `MidiAlsaSeq` (`include/MidiAlsaSeq.h:226`) are atomic too, and `MidiWinMM` /
  `MidiApple` have no worker flag at all. No caller outside these classes touches
  `m_quit`.
- **"No collateral damage."** Nothing was changed in the end: `git status
  --porcelain` is empty after the two reversals were restored, and the only file
  this job adds is this report. Old projects, saved data and command behaviour are
  untouched; no limit, check, undo step or control command was added.
- **"ALREADY-FIXED: the code (file:line) that shows it."** `include/MidiOss.h:79`,
  `include/MidiSndio.h:99`, `include/MidiJack.h:136` are `std::atomic<bool>`;
  commits `342df12175`, `178d2dbb4d`, `06e8e33d9e` (all ancestors of `HEAD`) made
  the change; `tests/upstream-modifications.txt:5028` and `:2786` record it for
  the two inherited headers.
- **Realtime, undo, commands.** No render or audio-thread code changed; no undo
  step and no control command was added, so the `ControlCommandsSnapshot` canary
  is untouched.

## Other findings (not fixed here)

- The finding's suggested fix also asks for "a shutdown path that joins the worker
  without relying on `terminate()`". That half is still open: `~MidiOss()`
  (`src/core/midi/MidiOss.cpp:128-135`), `~MidiSndio()`
  (`src/core/midi/MidiSndio.cpp:239-245`) and `~MidiJack()`
  (`src/core/midi/MidiJack.cpp:147-152`) set the flag, wait 1000 ms and then call
  `QThread::terminate()`. It is not a data race and not what this finding's "what"
  describes, so I did not redesign it here; the accepted sibling fixes
  (`new-p12-126-port`, `new-p16-131`) deliberately left those sequences alone. The
  ALSA clients show the shape such a fix would take: `MidiAlsaRaw::stopWorker()`
  wakes the poll through a pipe and never terminates
  (`src/core/midi/MidiAlsaRaw.cpp:160-190`), as does `MidiAlsaSeq`
  (`src/core/midi/MidiAlsaSeq.cpp:246-304`).
- `~MidiJack()` calls `terminate()` unconditionally after its `wait( 1000 )`
  (`src/core/midi/MidiJack.cpp:150-151`), where the OSS and sndio destructors only
  terminate when the wait times out. `MidiJack::run()` also sleeps a whole second
  between flag checks (`src/core/midi/MidiJack.cpp:284`), so a spurious timeout is
  plausible. Same family, separate decision.
