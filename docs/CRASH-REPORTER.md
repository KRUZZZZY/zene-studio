# Crash reporter (offline, local-only)

**Status:** implemented and proven on `post-alpha/crash-report` (first commit
`98a706dbe`). Scope: the smallest honest version — detect a crash, write one
bounded local report, offer that file on the next launch.
**Arm/disarm added 2026-09-15** (`030/crash-enable`, board task #643): the
reporter can now be disarmed and re-armed — `crashreporter::uninstall()` /
`handlersArmed()` and the `crash.enable` / `crash.disable` verbs — with the
engine-level negative control (a crash while disarmed writes NO report and still
kills the process by the signal) proven in `CrashReporterArmTest`. See §6 and §7.

**There is no upload, no socket, no DNS, no telemetry and no network code of any
kind in this feature.** The only output is one text file inside the user's own
working directory, which the user attaches to a bug report by hand. Anything
that phones home unasked would be a failure of this task, not a feature of it.
The separate, boarded opt-in telemetry work (task #617, default-off) is a
different thing and is not touched here.

Dependencies added: **none**. No third-party library, no vendored code, nothing
to licence-check. GPLv2-clean by construction.

---

## 1. Today's behaviour, established before changing anything

All greps below are run against the base commit's tree (`git grep … 0c23587d2`),
so the new files cannot contaminate the result. Commands are reproduced verbatim.

### 1.1 What crash handling already existed: effectively none

```sh
git grep -n -iE "set_terminate|std::terminate|std::set_unexpected|Breakpad|crashpad|core_pattern|__asan" 0c23587d2 -- src include plugins
# (no matches)
```

So: no `std::set_terminate`, no `std::terminate` hook, no Breakpad/Crashpad,
no core-pattern handling, no sanitiser hooks. **The base commit has no crash
reporter — confirmed.**

Everything that does exist is in `src/core/main.cpp` (note: the app starts in
**`src/core/main.cpp`**, not `src/main.cpp`):

```sh
git grep -nE "\bsignal\s*\(\s*SIG|sigaction" 0c23587d2 -- src include
# 0c23587d2:src/core/main.cpp:318:  signal(SIGFPE, sigfpeHandler);
# 0c23587d2:src/core/main.cpp:320:  signal(SIGINT, gui::GuiApplication::sigintHandler);
# 0c23587d2:src/core/main.cpp:715:  struct sigaction sa;
# 0c23587d2:src/core/main.cpp:722:  if ( sigaction( SIGPIPE, &sa, nullptr ) )
```

- `main.cpp:82-100` — a SIGFPE handler that calls `backtrace()` +
  `backtrace_symbols_fd()` to stderr and `exit(signum)`. It is inside
  `#ifdef LMMS_DEBUG_FPE`, which is a **debug-only, off-by-default** build flag,
  and it only installs on the `LMMS_DEBUG_FPE` path (`main.cpp:308-319`).
- `main.cpp:320` — `SIGINT` → `GuiApplication::sigintHandler`, which writes one
  byte to a socketpair (`src/gui/GuiApplication.cpp:266-275`, socket created in
  `createSocketNotifier()`, `GuiApplication.cpp:278-291`) so Qt can quit cleanly.
  This is a shutdown request path, not a crash path.
- `main.cpp:714-726` — `SIGPIPE` set to `SIG_IGN`.
- **No handler for SIGSEGV, SIGBUS, SIGILL or SIGABRT anywhere. No SIGTERM either.**

The `backtrace`/`execinfo.h` search therefore finds only that one debug block
(`main.cpp:77`, `main.cpp:91`, `main.cpp:93`).

### 1.2 Where the app starts and how the event loop is set up

`src/core/main.cpp`:

- `main.cpp:379-381` — `QCoreApplication` (headless modes) or
  `gui::MainApplication` (GUI) is constructed.
- `main.cpp:688/694` — command line is checked, then
  `ConfigManager::inst()->loadConfigFile(configFile)`. From here the user's
  working directory is known.
- `main.cpp:808-961` — the GUI branch: `new GuiApplication()` (`:812`), the
  optional project-recovery dialog for `recover.mmp` (`:819-890`), the project
  load (`:908-952`), autosave setup (`:954-960`).
- `main.cpp:963` — `const int ret = app->exec();` — the Qt event loop; the app
  lives inside this call and returns on quit.

### 1.3 How the app reports an unhandled exception or a failed project load today

- **Unhandled exception:** it does not. `std::terminate` → `abort()` →
  `SIGABRT` with no handler installed, so the process dies and nothing records
  anything. (This is why the new reporter handles SIGABRT — see §2.1.)
- **Failed project load:** two paths, both in `src/core/Song.cpp`.
  `loadProject()` (`Song.cpp:1008`) sets the file name at `:1019`, and on
  failure (`:1053-1059`) calls `createNewProject()` and reverts the name to the
  previous value; the "malicious local plugins" case shows a
  `QMessageBox::critical` (`:1040`). There is a diagnostic
  `QTextStream(stderr)` line for the headless case (`:1046`).
- **Unclean exit:** the closest thing that exists is autosave recovery —
  `ConfigManager::recoveryFile()` is `<working dir>/recover.mmp`
  (`include/ConfigManager.h:205-208`), written by the autosave timer
  (`src/gui/MainWindow.cpp:1466`) and deleted by
  `MainWindow::sessionCleanup()` (`MainWindow.cpp:1318-1323`). The next launch
  sees it and offers to recover (`main.cpp:819-890`). That is a *project*
  recovery mechanism, not a crash reporter: it says nothing about the crash.

### 1.4 Where a "last session" marker could live (config / data directory helpers)

- `include/ConfigManager.h:62-69` — `ConfigManager::inst()` singleton.
- `include/ConfigManager.h:72-75` — `workingDir()`; the per-user data root.
- `include/ConfigManager.h:109-127, 165-183` — `userProjectsDir()`,
  `userTemplateDir()`, `userPresetsDir()`, `userVstDir()`, … all built as
  `workingDir() + <PATH>` from the constants at `ConfigManager.h:43-53`.
- `include/ConfigManager.h:205-208` — `recoveryFile()` follows exactly that
  pattern, which is the precedent the crash reporter reuses.
- `src/core/ConfigManager.cpp:303-315` — `createWorkingDir()` makes those
  subdirectories.
- Where the working directory comes from:
  `ConfigManager.cpp:704-706` (portable mode: next to the binary),
  `:708-714` (installed: `QStandardPaths::writableLocation(DocumentsLocation) +
  "/lmms/"`, with `$HOME/lmms/` as a courtesy fallback),
  `:716-752` (development: only the `.lmmsrc.xml` location is taken from
  `CMakeCache.txt`). An explicit `workingdir` value in `.lmmsrc.xml` wins
  (`ConfigManager.cpp:525` → `setWorkingDir`).

**Conclusion for the design:** the report belongs in the working directory,
because that is the only per-user location the app already owns and already
knows at the moment handlers can be installed.

---

## 2. Design

Files: `include/CrashReporter.h`, `src/core/CrashReporter.cpp`, wired into
`src/core/main.cpp`. Unit test: `tests/src/core/CrashReporterTest.cpp`.

### 2.1 Which signals, and why

| Signal | Why it is handled |
|---|---|
| `SIGSEGV` | Bad pointer / bad buffer — the classic DAW crash (plugin, buffer). `si_addr` carries the faulting address. |
| `SIGBUS` | Misaligned / mapped-memory fault; same family, same `si_addr`. |
| `SIGILL` | Bad instruction — usually a mis-built or corrupted plugin. |
| `SIGFPE` | Integer division by zero, etc. *Not* installed when `LMMS_DEBUG_FPE` is defined, because that debug flag has already claimed the signal with its own backtrace handler (`main.cpp:308-319`); the reporter does not steal it. |
| `SIGABRT` | `abort()`. This is how the C++ runtime delivers an **unhandled exception** (`std::terminate` → `abort`) and how Qt's `qFatal()` dies, so it is the "unhandled exception" case from §1.3. |

Deliberately **not** handled, with reasons:

- `SIGINT`, `SIGTERM` — a shutdown *request*, not a crash. `SIGINT` already has
  a clean-quit path (§1.1); treating it as a crash would turn every Ctrl-C in a
  terminal into a crash report.
- `SIGKILL`, `SIGSTOP` — uncatchable by definition.
- `SIGPIPE` — already `SIG_IGN` at startup (`main.cpp:722`).

Windows: the whole feature is a documented no-op (`CrashReporter.cpp`,
`#else // LMMS_BUILD_WIN32`). A Windows crash reporter is a different
implementation (minidumps, `SetUnhandledExceptionFilter`); shipping a `SIGSEGV`
handler the Windows CRT does not deliver would look like coverage while
providing none. The test asserts the no-op instead of pretending.

### 2.2 Async-signal-safety: the explicit argument

The handler runs **on the failing thread**, which may be the audio thread, with
arbitrary state already corrupt. It therefore calls only entry points on POSIX's
async-signal-safe list:

```
openat(), mkdirat(), write(), close(), sigaction(), sigemptyset(),
sigprocmask(), raise(), getpid(), time()
```

plus `syscall(SYS_gettid)`, a raw kernel entry that allocates nothing, takes no
lock and only writes thread-local `errno`. (This is the same call Breakpad and
Crashpad make from their handlers; it is *not* on the POSIX list, and that is
stated rather than glossed over — the alternative was to drop the thread id.)

There is **no `malloc`, no C++ object construction, no `std::string`, no
`stdio`, no `mutex`, no Qt call and no unbounded loop** on the handler path. The
report is assembled in a fixed 4096-byte stack buffer with hand-written bounded
decimal/hex formatters, then written with at most 8 `write()` calls.

**Why not the "pre-opened fd" ideal?** A pre-opened *report* fd is the textbook
answer, but it would create the report file on every clean run, which this task
forbids (behaviour-preserving: a clean run must leave no crash state behind).
The compromise, which keeps the same syscall-only property, is that **the
directory fd is opened once on the main thread at install time** and the handler
reuses it with `openat()`; the report *file* is created only when a crash
actually happens. For the same reason the `crash-reports/` directory itself is
created **inside the handler** with `mkdirat()`, so a clean run creates no
directory at all.

For the audio-thread rule: the reporter adds nothing to any audio-thread path.
The handler is not a processing callback — it is the last thing that runs on a
thread that is already dying, and it does at most four syscalls before
re-raising. That is the honest reading of the rule, and it is why the design is
write-only-to-one-fd rather than "log a line" via a Qt or stdio path that would
allocate or lock.

### 2.3 Bounds

- `kMaxReportBytes = 4096` is a hard cap enforced by the writer itself: the
  append helpers stop at the cap, so the file cannot exceed it.
- The project-path hint is truncated to `kMaxProjectPathBytes = 512` when
  copied on the main thread, so the cap is only reachable in principle.
- The write loop is capped at 8 `write()` calls; a short write cannot spin.
- Real report size in the end-to-end run: **215–311 bytes**.

### 2.4 Re-entrancy (a crash while handling a crash)

One `volatile sig_atomic_t` guard. A second entry finds the guard set, refuses
to write, and goes straight to re-raise — no recursion, no hang, no extra
syscalls. The signal being handled is also masked for the handler's duration, so
the *same* signal cannot re-enter; a *different* signal can, and the guard
catches it. After writing, the handler forwards the crash to the handler that
was in place before `install()` claimed the signal, if that was a real handler
(a host's or a sanitizer's), with its original siginfo/context; a prior handler
that terminates the process ends it there. The handler then restores the default
disposition, unblocks the signal and re-raises it, so the process **still dies
by the signal** exactly as it would have without the reporter (verified: exit
status 139 for SIGSEGV). `uninstall()` restores the saved pre-`install()`
dispositions (leaving a handler someone installed over the reporter's alone),
so disabling the reporter hands the signal back to its original owner.

### 2.5 Files, lifecycle, and the offer

Everything lives in the user's working directory:

| Path | Written by | Purpose |
|---|---|---|
| `<working dir>/zene-session-open.marker` | `beginSession()`, removed by `endSession()` | Tells the next launch the previous session did not close cleanly. |
| `<working dir>/crash-reports/zene-crash-report.txt` | the signal handler (`mkdirat`+`openat`) | The report. |
| `<working dir>/crash-reports/zene-crash-report.offered` | `acknowledgePendingReport()` | Makes the offer happen once, without deleting the file. |

- `install()` is called in `main.cpp` right after the config is loaded
  (`main.cpp:704`; the base-commit equivalent is `:694`), so the modes that
  continue past startup — GUI, `render`, `--run-script` — are covered. The
  one-shot conversion actions (`upgrade`, `dump`, `compress`, `makebundle`)
  deliberately `return` before that point (base `main.cpp:391-465`) and are not
  covered: they open no session and load no project.
- It is called a second time right after `new GuiApplication()`
  (`main.cpp:844`), because that constructor may have just created the working
  directory after the first-run prompt. `install()` never creates the working
  directory itself, so it cannot answer that prompt on the user's behalf.
- `beginSession()` / `endSession()` bracket the session: the marker is created
  after install and removed after `app->exec()` returns (`main.cpp:1058`), plus
  explicitly on the three early-return/exit paths that happen after it
  (`main.cpp:765`, `main.cpp:962`, `main.cpp:1005`). **A clean exit therefore
  removes the marker and leaves no report and no `crash-reports/` directory** —
  proven in §3.4.
- Next launch: if a report is pending, the GUI shows one modal that gives the
  path and offers *Keep report* (default), *Open folder* and *Discard*; headless
  runs print one line to stderr instead and treat that as the offer. Either way
  nothing is transmitted anywhere.

### 2.6 What the report contains

```
Zene Studio crash report v1
signal=SIGSEGV(11)
fault_addr=0x1
pc=0x55f0…            # instruction pointer from the signal ucontext (x86_64/aarch64)
thread=4242
pid=77
time_unix=1700000000  # seconds since the epoch; no localtime() (unsafe in a handler)
version=0.1.0-alpha
platform=Linux x86_64
compiler=GCC 13.3.0
project=/path/to/the/project.mmp
frames=10             # 0..kMaxCrashFrames raw addresses, nearest frame first (Q050-224.2)
frame[0]=0x5589894369b0
frame[1]=0x55898943981b
...
frame[9]=0x5589894368d5
```

- `fault_addr` comes from `si_addr` and is only meaningful for the synchronous
  signals (SIGSEGV/SIGBUS/SIGILL/SIGFPE); for SIGABRT it is written as `0x0`.
  A `kill`-delivered signal carries the sender's pid/uid in that union, which
  is why a report from an externally-sent SIGSEGV can show a number that is not
  a real faulting address — that is `si_addr` semantics, not a bug, and it is
  why the test asserts on a *real* bad write instead.
- `pc` is only filled on `aarch64` and on `x86_64` when the toolchain exposes
  `REG_RIP`; otherwise `0x0`, never a guess.
- `project` is the "currently open project" hint: set at launch after the load
  (`main.cpp:1039`) and followed on `Song::projectFileNameChanged`
  (`main.cpp:1042`), and also set immediately after `Song::loadProject()` in
  each load path — the argv load (`main.cpp:996`), the render load
  (`main.cpp:760`) and the script load (`main.cpp:814`) — so a crash inside a
  modal dialog raised during the load still names the file.
- `frames`/`frame[i]` are the RAW STACK (§2.7): instruction addresses, never
  symbolised in the handler (the next start names their modules, §2.8), up to `kMaxCrashFrames = 24` of them,
  nearest first. `frame[0]` is the faulting instruction itself where the
  architecture exposes one, so the sequence always starts at the crash site. The
  block is additive: a reader that only wants the named fields below/above is
  unaffected, and a `frames=` line that is absent means this build or platform
  captured none.
- `modules`/`module[j]` follow the frames (§2.8): the loaded modules the frames
  fall in, as raw ranges, at most `kMaxReportModules = 12` rows.

### 2.7 Raw stack context (Q050-224.2, stage 2 of Q050-224)

The report preserves context and refuses to interpret it. `captureFrames()`
(`src/core/CrashReporterFormat.cpp`) is called from the handler with the signal
context; it writes the faulting instruction first and then walks the crashing
thread's **saved frame-pointer chain**, keeping at most `kMaxCrashFrames`
addresses. `appendFrames()` writes them through the same capped appenders as
every other field. There is no `dladdr`, no `backtrace_symbols`, no `.symtab`
read, no `maps` parse and no loader module lookup anywhere in the handler: the
addresses are raw. The one module-related step the handler takes is an integer
range compare against a table recorded outside the signal (§2.8). A reader
resolves the offsets with debug symbols for the build the report names in
`version=`/`platform=`/`compiler=`.

Why the walk is safe here, and where the argument stops:

- **No unwinder, therefore no loader and no allocator.** The first version used
  `_Unwind_Backtrace()`; a frame budget bounded its steps, not the FDE lookup
  the unwinder does through the loader, and the unwinder can allocate. That is
  the defect this pass removes. The walk now dereferences only the stack's own
  saved frame pointers: no loader object lookup (`dl_iterate_phdr`/
  `_dl_find_object`), no unwind-table query, no allocation, no lock and no I/O.
  `CrashReporterFramesTest::fatal_handler_enters_neither_allocator_nor_loader`
  interposes the allocator, `dl_iterate_phdr` and (glibc 2.35+)
  `_dl_find_object` in a forked real-fault child: any entry exits the child with
  a distinct code, and the test requires death by `SIGSEGV` plus a written
  report.
- **Bounded, not merely finite.** Every dereference lies in
  `[interrupted SP, recorded stack ceiling]`. The exact ceiling comes from
  `pthread_getattr_np()` in `install()` on Linux (main or
  control thread, never the audio callback); the render/JACK paths only raise a
  cheap ceiling to the current frame with `noteThreadStackMarker()` (a local's
  address, no allocation, lock or I/O). Each saved frame pointer must be
  16-byte aligned and strictly increase, so a corrupt or cyclic chain stops
  instead of spinning, and the 24-frame budget caps the report lines so
  `kMaxReportBytes` still holds.
  On macOS the handler reads the stack top itself with
  `pthread_get_stackaddr_np(pthread_self())` (a field read for the current
  thread) and never touches a `thread_local`, because Darwin allocates TLV
  storage lazily through `malloc` on a thread's first access.
- **What it cannot promise.** A build compiled with frame pointers omitted
  yields fewer callers (the PC is still frame 0); a crash reached after
  registration returned but above the recorded ceiling (a very shallow frame)
  yields the PC but no walk; a thread that never registered yields the PC only.
  Windows captures nothing, as everywhere else in this module.

### 2.8 Module attribution (Q050-224.3, stage 3 of Q050-224)

A raw address means nothing in the next process (ASLR maps the same file
elsewhere), so the report carries what it needs to be read later, and the naming
happens after the crash, off the signal. Three steps never share a context
(`include/CrashReporterModules.h`, `src/core/CrashReporterModules.cpp`):

1. **Outside a signal, `recordLoadedModules()`.** `dl_iterate_phdr()` on Linux
   (`_dyld_*` on macOS) fills a fixed table of the executable mappings: start,
   end, load bias and the path (the last 79 bytes of it; a longer path keeps its
   tail behind `...`). It takes the loader lock and allocates, so it runs only
   from `install()` and after `Plugin::instantiate()` has mapped a plug-in, on the
   caller's (GUI/control) thread, never on the audio thread and never in the
   handler. Two tables are used: the writer fills the one the handler is not
   reading and publishes it with a release store.
2. **In the handler, `appendModules()`.** For each captured frame it compares the
   address against the table (raw loads and integer compares, no loader call, no
   allocation, no lock) and writes `modules=<n>` and one
   `module[j]=0x<start> 0x<end> 0x<bias> <path>` row per distinct module hit, at
   most 12. Frames after the first are probed at `address - 1`, since a return
   address points one past the call and can land on the next module's first byte;
   frame 0 is the faulting instruction and is exact. The rows follow the frames,
   so the byte cap would cut a row, never a frame.
3. **After the crash, `resolvePendingReport()`.** `main()` calls it right after
   `install()`/`beginSession()`, before anything offers the report. It reads the
   file (at most `kMaxResolvableReportBytes`), runs the pure text function
   `resolveReportText()` and replaces the file through a temporary file and a
   rename. Each `frame[i]=0x<addr>` becomes `frame[i]=0x<addr> <file>+0x<offset>`
   (offset = address - recorded bias) or `frame[i]=0x<addr> unresolved`, and
   `resolution=v1`, `frames_resolved=<n>` and `frames_unresolved=<n>` are
   appended. The `offered` sentinel is not touched.

What is left unchanged on purpose: a report with no frame data, a report with
frames but no `modules=` line (written before this step), a report that already
carries `resolution=`, anything over 4096 bytes, and a row the byte cap cut
(only newline-terminated lines are believed). Names are shown as the file name
only, with unprintable bytes replaced by `?` and at most 63 bytes kept, because
a report is a file anyone can edit.

Limits, stated: the table is as current as the last `install()` or plug-in
instantiation, so a library loaded some other way (a plug-in's own `dlopen`, a
graphics driver) is `unresolved`; more than 384 executable mappings drop the
surplus; the file name is not a function name (the offset is what a maintainer
resolves with the build's debug symbols); a refresh that starts while a handler
is still reading the previous table could tear one row, which the handler's
clamped indexes and bounded string reads turn into a wrong row and never an
out-of-range access. TSan does not run on this box, so the table hand-off is an
argument (one writer under a mutex, release/acquire publication), not a
measurement. macOS (`getsegmentdata`) is compile-only here; Windows records
nothing, like the rest of the module.

Proofs: `CrashReporterModulesTest` (real forked faults in the test binary and in
libc; both range edges and the return-address rule; old, frame-less, already
resolved, oversized and cut reports unchanged; the file rewrite).
`ControlCrashReportResolution` (`tests/control-crash-report-resolution.py`) is
the end-to-end leg: the running application is sent SIGSEGV, and a second real
instance on the same working directory resolves the report before offering it.

---

## 3. Proofs

All commands run from the worktree root
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/lmms-fl-research/zene-pa-crash`.
Exit codes are measured unpiped (`cmd > log 2>&1; echo EXIT=$?`).

### 3.1 Build and full test suite

```sh
JOBS=4 bash tools/local-ci.sh --build-dir build --jobs 4 > build-final2.log 2>&1; echo EXIT=$?
```

```
configure EXIT=0   (log: build/configure.log)
build EXIT=0   (log: build/build.log)
ctest EXIT=0   (log: build/ctest.log)
ctest totals: 100% tests passed, 0 tests failed out of 26
  deviation: Qt5 development files not found: added -DWANT_QT6=ON (CI's runner installs qtbase5-dev; this box has Qt6 only)
local-ci: overall exit=0 (0 = every executed step passed)
```

The printed deviation is exactly the one `tools/local-ci.sh` documents for this
box. `-DUSE_WERROR=ON` is in effect, so the new code is warning-clean.

Baseline for comparison, on the pristine base commit with the new files not yet
referenced by the build (also `EXIT=0`): `100% tests passed, 0 tests failed out
of 25`. The delta is the one new test executable.

From `build/ctest.log`:

```
17/26 Test  #8: CrashReporterTest ................   Passed    0.64 sec
```

### 3.2 The reporter's own suite — it really is crashed

```sh
cd build/tests && QT_QPA_PLATFORM=offscreen ./CrashReporterTest > log 2>&1; echo EXIT=$?
# EXIT=0
```

```
PASS   : CrashReporterTest::writeReport_writes_expected_fields()
PASS   : CrashReporterTest::bounds_report_cannot_exceed_cap()
PASS   : CrashReporterTest::reentrancy_second_crash_is_refused()
PASS   : CrashReporterTest::child_real_sigsegv_is_reported()
PASS   : CrashReporterTest::child_abort_is_reported()
PASS   : CrashReporterTest::repeated_signal_does_not_hang()
PASS   : CrashReporterTest::clean_run_leaves_no_state()
PASS   : CrashReporterTest::next_launch_detects_and_offers_once()
Totals: 10 passed, 0 failed, 0 skipped, 0 blacklisted, 612ms
```

What each one really exercises:

- `child_real_sigsegv_is_reported` forks a child that does
  `*(volatile int*)0x1 = 1` — a **genuine** fault — and asserts the child died
  **by SIGSEGV** (`WIFSIGNALED`) and that the report contains
  `signal=SIGSEGV(11)`, `fault_addr=0x1`, `time_unix=`, `version=<build>`,
  `project=<the path that was set>`, `thread=`, `pid=`.
- `child_abort_is_reported` forks a child that calls `abort()` and asserts the
  same for `signal=SIGABRT(6)` (the unhandled-exception route).
- `bounds_report_cannot_exceed_cap` hands the writer a 4096-character project
  path and maximum-width numeric fields and asserts the file is `<=
  kMaxReportBytes` **and** `> 400` bytes, i.e. that the cap is a real cap rather
  than a coincidence of short input.
- `repeated_signal_does_not_hang` forks a child that raises SIGSEGV twice in a
  row after `beginSession()`, and fails if the child does not exit inside a
  bounded 15-second wait.
- `next_launch_detects_and_offers_once` produces the on-disk state with a real
  crashing child (not by poking at files), then asserts the marker is present,
  `hasPendingReport()` is true, acknowledging stops the offer **without**
  deleting the report, and discarding removes it.

### 3.3 The same thing through the **real product binary** (not the library)

The unit test calls the library directly. These runs drive the built `lmms`
executable through `main.cpp`, with a throwaway `--config` so the user's real
working directory is not touched:

```sh
mkfifo "$T/out.wav"                       # no reader -> the offline render blocks in write()
lmms -c "$T/lmmsrc.xml" render tests/emptyproject.mmp -o "$T/out.wav" &
# wait for "Loading project..." (which is after crashreporter::install()), then:
kill -SEGV $PID ; wait $PID ; echo exit=$?      # exit=139  (128+SIGSEGV)
```

Report written by the real process:

```
Zene Studio crash report v1
signal=SIGSEGV(11)
fault_addr=0x3e800100126
pc=0x76e2cf91b315
thread=1048880
pid=1048880
time_unix=1789159402
version=0.1.0-alpha
platform=Linux x86_64
compiler=GCC 13.3.0
project=/home/…/zene-pa-crash/tests/emptyproject.mmp
```

Next launch, headless, offers the file and does not send it anywhere:

```
1:A crash report from an earlier session is pending: /tmp/…/crash-reports/zene-crash-report.txt
```

and after that clean run:

```
marker after a clean run: ABSENT
-rw------- zene-crash-report.offered
-rw-r--r-- zene-crash-report.txt
```

A GUI run (`QT_QPA_PLATFORM=offscreen lmms -c … tests/emptyproject.mmp`) was
also SIGSEGV'd and died 139 with a report written; see the caveat in §4.

### 3.4 Negative control, and the proof that it is load-bearing

`clean_run_leaves_no_state` opens a session, closes it the way `main.cpp` does,
and asserts: **no report file, no session marker, not pending, and the
`crash-reports/` directory was never even created.** Before the close it also
asserts the marker *does* exist, so the test cannot pass by being vacuous.

The check is load-bearing — inverting both assertions makes the test fail:

```sh
# invert the two negative-control assertions, rebuild only that test, run it
test EXIT=1
FAIL!  : CrashReporterTest::clean_run_leaves_no_state() 'QFileInfo::exists(dir.filePath(…kSessionMarkerName…))' returned FALSE. (INVERTED CHECK (must fail): a clean exit must clear the session marker)
   Loc: [tests/src/core/CrashReporterTest.cpp(348)]
Totals: 9 passed, 1 failed, 0 skipped, 0 blacklisted, 761ms

# restored
test EXIT=0
Totals: 10 passed, 0 failed, 0 skipped, 0 blacklisted, 779ms
```

### 3.5 Gate registration

- `src/core/CrashReporter.cpp` → `src/core/CMakeLists.txt`.
- `src/core/CrashReporterTest.cpp` → `tests/CMakeLists.txt` (`LMMS_TESTS`), so
  ctest, the no-tautology gate and the coverage gate all see it.
- `include/CrashReporter.h` + `src/core/CrashReporter.cpp` →
  `tests/fork-sources.txt` (fork-new scope).
- All three → `tests/all-sources.txt` (whole-tree scope). Regenerating with the
  documented command produces exactly those three additions; the file's header
  comment block is preserved.

No third-party dependency, so there is nothing to pin and nothing to licence
check. No new CMake option: the feature is always on where it is meaningful
(POSIX) and a documented no-op where it is not (Windows).

---

## 4. What is NOT proven / limitations

Stated plainly, because a crash reporter that oversells itself is worse than
none:

1. **Windows is not implemented.** The test asserts the documented no-op.
   Nothing about this feature is exercised on Windows, macOS or Haiku builds.
2. **The true nesting of one handler inside another is simulated, not
   provoked.** Provoking it deterministically would need a fault-injection hook
   in the product, which is not worth shipping. The guard itself is proven
   through the documented test seam (`setReentrancyGuardForTest`), and the
   "second signal must not hang" case is proven end to end with a real child.
   What is *not* covered is a genuine fault occurring inside the handler body.
3. **The alternate stack is registered per thread.** `sigaltstack()` is a
   per-thread attribute (POSIX), while the signal dispositions are
   process-wide. `install()` registers the calling thread, and audio render
   and capture threads register at their entry points or callbacks; the
   engine's `renderNextPeriod()` is also a backstop for every render path.
   Since Q050-224.1 the four Zene-owned DSP worker threads started by this
   tree also register as the first statement of their `std::thread` launch
   lambda, before their entry function runs: the LV2 plug-in worker
   (`src/core/lv2/Lv2Worker.cpp`, proven at runtime by `WorkerAltStackTest`),
   the Rubber Band voice recycler (`src/core/RubberBandStretch.cpp`), the stem
   separation worker (`src/core/StemJobManager.cpp`) and every wasm DSP lane
   (`src/wasm/WasmWorkerPool.cpp`); a source gate
   (`tests/worker-altstack-registration-check.py`) holds all four in place.
   Deliberately not covered in that stage, and why: the recorder family's own
   disk-writer threads (`src/core/audio/TrackRecorder.cpp` and
   `src/core/TakeRecorder.cpp`, `sndfile` I/O for an armed take) and the
   diagnostics-only profiler writer are not audio render or DSP workers; the
   Windows control-server accept/worker threads are not either; the
   Ableton-Link audio stream's thread (`src/core/LinkAudioStream.cpp`) is
   network I/O; the transport owns no long-running thread of its own; the
   wavetable threads in `src/core/Oscillator.cpp` are one-shot start-up work
   joined before any render; MIDI I/O threads are started by their backends
   (ALSA/OSS/JACK/Sndio) as `QThread`s rather than by a Zene launch lambda; and
   GUI `QThreadPool` jobs do file work, not DSP. A thread that never reaches a
   registration point (for example, a plugin's private thread) still has no
   alternate stack, so a stack-overflow crash on that thread is not covered.
4. **`pc` is architecture-dependent.** It is read from the signal `ucontext` on
   `aarch64` and on `x86_64` when `REG_RIP` is visible to the toolchain;
   elsewhere it is `0x0`. Only `x86_64` was exercised here.
5. **`fault_addr` is meaningless for a `kill`-delivered signal** (it is the
   sender's pid/uid in the `si_addr` union) and for SIGABRT. The report prints
   what the kernel gives; it does not invent an address.
6. **The report is a single file, overwritten by the next crash.** There is no
   history and no rotation. A second crash before the user reads the first
   overwrites it. This is a deliberate scope decision, not an oversight.
7. **No core dump.** The reporter does not change the core-pattern behaviour of
   the system; a core dump is produced (or not) exactly as before.
8. **In one GUI run on this box, `project=` read `(none)`.** The GUI process was
   alive, had definitely reached its event loop (SIGINT quit it cleanly and
   `endSession()` cleared the marker), but the report's project field was empty.
   The same field is populated in the headless path (§3.3) and in the unit test,
   and the hint is set immediately after `Song::loadProject()` in every load
   path, so the likely cause is that this audio-less machine failed the GUI
   project load (`ALSA: Couldn't open audio device: Host is down` in the run
   log) and `Song::loadProject` reverted the name on the failure path
   (`Song.cpp:1053-1059`). **This is an unexplained observation, not a proven
   cause**, and it is recorded here rather than smoothed over.
9. **`systemd-coredump`/AppImage sandboxing, `prctl(PR_SET_DUMPABLE)`, seccomp
   filters and hardened kernels** can prevent a handler from writing. Not
   tested; there is no fallback, and the reporter fails silently by design
   (it must never be a source of crashes).

## 5. Where the change lives

| File | What |
|---|---|
| `include/CrashReporter.h` | The API, and the design argument in comments (signals, safety, bounds, re-entrancy). |
| `src/core/CrashReporter.cpp` | The handler + the bounded writer + the main-thread bookkeeping, and the arm/disarm pair (`install()` / `uninstall()` / `handlersArmed()` / `reportDirectory()` / `handledSignalList()`). |
| `src/core/CrashReporterFormat.cpp`, `include/CrashReporterFormat.h` | The async-signal-safe formatters and the signal-context readers, moved out of `CrashReporter.cpp` so the arm/disarm code had room inside its zero-tolerance line ratchet (§6). |
| `src/core/CrashReporterModules.cpp`, `include/CrashReporterModules.h` | Module attribution (§2.8): the table recorded outside signals, the handler's range compare and rows, and the next start's text resolution. |
| `src/core/CrashReporterWindows.cpp` | The module's Windows no-op half, moved out of the same file's `#else`. |
| `src/core/ControlCommandsCrash.cpp` | The read (`crash.list_reports`) and the two writers the module really has. |
| `src/core/ControlCommandsCrashControl.cpp` | The arm pair (`crash.enable` / `crash.disable`). |
| `src/core/main.cpp` | Install/begin/end session hooks, the headless offer, the GUI offer dialog, the project-path hint. |
| `tests/src/core/CrashReporterTest.cpp` | The proofs in §3.2, §3.4. |
| `tests/src/core/CrashReporterArmTest.cpp` | The arm/disarm proof, including the negative control (§7). |
| `tests/control-crash-reporter.py` | The socket transcript (§3.3 and §7). |
| `src/core/CMakeLists.txt`, `tests/CMakeLists.txt`, `tests/fork-sources.txt`, `tests/all-sources.txt` | Registration. |

---

## 6. The arm/disarm path (board task #643, 2026-09-15)

`main()` arms the reporter before the control socket exists, and that stays right:
a crash with no socket must still be reported. What was missing was the other
direction, and it is now there.

**Engine** (`include/CrashReporter.h`, `src/core/CrashReporter.cpp`):

* `uninstall()` — restores `SIG_DFL` for exactly the signals `install()` claimed,
  closes the report-directory fd, clears the installed flag. It deletes nothing
  and KEEPS the remembered directory, which is what lets a re-arm return to the
  same place rather than guess at one. A second `uninstall()` returns `false`:
  a no-op is reported as a no-op.
* `handlersArmed()` — the honest predicate. It asks the kernel
  (`sigaction(sig, nullptr, &current)`) whether every claimed signal names the
  crash handler, instead of reporting a flag that says it should. After
  `uninstall()` it is false; if some later code replaced our handler it is false
  too, which is the useful answer.
* `reportDirectory()` and `handledSignalList()` — the remembered directory, and
  the signal set as text, both built from the one list
  (`handlerSignals()`) that `install()`, `uninstall()` and `handlersArmed()` read.
  A second copy of the set is how a surface comes to promise protection from a
  signal the handler does not catch.
* **What "disarmed" does not mean.** The handler's alternate stack stays
  registered (it is inert once no `SA_ONSTACK` handler is installed, and
  un-registering one another module installed would be a change nobody asked
  this module for), and no file is touched: the report, the `offered` sentinel
  and the session marker are all still there and still named by
  `crash.list_reports`.

**Surface** (`src/core/ControlCommandsCrashControl.cpp`):

* `crash.enable [directory?]` — arms. No arguments: the remembered directory.
  An explicit `directory`: that one, which is `install()`'s own argument and the
  only way to arm a directory the process has never been handed. Refused, typed,
  when the reporter is ALREADY armed (so a success always means a state change,
  which is what makes the recorded inverse exact) and when the directory does not
  exist (`install()` never creates it — the reporter must not answer the
  first-run "create the working directory?" prompt for the user).
* `crash.disable` — disarms. Refused, typed, when it is not armed. Deletes
  nothing.
* Both report `armed` (kernel), `installed` (the module's flag) and `agree`, and
  both fail typed `Busy` if `install()`/`uninstall()` reported success while the
  read-back says the state did not change.
* A16: two `snapshot` rows whose recorded inverse is the PAIRED COMMAND
  (`applies: command`), the shape `plugin.scan_cache_quarantine_add/remove` carry
  — a signal disposition is process state, not project state, so no
  `ProjectJournal` checkpoint can hold it. `control.undo` after a `crash.disable`
  dispatches `crash.enable` with the directory captured before the write, and
  that dispatch records its own inverse, so the pair is a faithful toggle.

### 6.1 Proving it, and the negative control

The claim is not "the command returned". It is "a crash while disarmed is not
reported, and the process still dies of it":

* `tests/src/core/CrashReporterArmTest.cpp` (ctest `CrashReporterArmTest`) — a
  real `SIGSEGV` and `SIGABRT` raised in forked children: while armed a report is
  written and the child dies by the signal; DISARMED, the same crash writes no
  report and creates not even the `crash-reports` directory, and the child STILL
  dies by the signal — so the absence of a report is "the handler is gone" and
  not "the signal was swallowed". Re-arming reports again; a second `uninstall()`
  reports no change.
* `tests/control-crash-reporter.py` (ctest `ControlCrashReporter`) — the wire
  half: the typed refusal to enable an armed reporter, the disarm and the state
  it leaves, the refusal to disarm twice, the report file still on disk after a
  disarm, and `control.undo` re-arming (`restored_by: crash.enable`) and
  disarming again on the second undo.

### 6.2 The length ratchet was paid, not moved

`src/core/CrashReporter.cpp` is grandfathered at 564 lines with a zero-line
tolerance in `tests/file-length-baseline.tsv`, and the arm/disarm code needed
room. The room came from splitting the file along the seam that was already
there — the pure async-signal-safe formatters into
`src/core/CrashReporterFormat.cpp` (`include/CrashReporterFormat.h`), and the
Windows no-op half into `src/core/CrashReporterWindows.cpp` — after which
`CrashReporter.cpp` is 490 lines: under the 500-line limit, so its baseline entry
is one the ratchet retires rather than one it moves.

---

## 7. Feature row 54: the declared ids and the registry

`docs/FEATURE-LIST-0.3.0.md` lives on `030/audit`, not on this lane's branch, so
the row cannot be edited from here. It must be folded in there, and this is the
field it must carry:

> **Command group / ids** — `crash.*`, **6 ids**: `crash.list_reports`,
> `crash.acknowledge_report`, `crash.discard_report`, `crash.upload_report`,
> `crash.enable`, `crash.disable`.

and its "Stated limits" clause must lose the sentence that reads *"there is no
`crash.enable` / `crash.disable` (`main()` installs the reporter before the socket
exists and the module has no uninstall)"* — the module HAS an uninstall since
2026-09-15, and the pair exists, is registered, and is proven by
`CrashReporterArmTest` (engine, real signals) and `ControlCrashReporter` (socket).

The registry on this branch declares exactly those six ids. Anything a reader
checks against the list should compare the six, not the four.
