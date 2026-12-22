/*
 * CrashReporter.h - minimal, offline, local-only crash reporter
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of Zene Studio (an LMMS-derived product); it is derived
 * from LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#ifndef ZENE_CRASH_REPORTER_H
#define ZENE_CRASH_REPORTER_H

#include <string>

namespace lmms::crashreporter
{

// ---------------------------------------------------------------------------
// What this is
// ---------------------------------------------------------------------------
// The smallest honest crash reporter: a POSIX signal handler writes ONE
// bounded text file next to the user's working directory, forwards the crash
// to the handler that was there before install() (if that was a real handler
// - SIG_DFL/SIG_IGN have nothing to forward to), and the process then dies
// exactly as it would have without us when that handler returns.  The next
// launch notices the file and offers it to the user, who can attach it to a
// bug report by hand.
//
// There is no upload, no socket, no DNS, no telemetry and no network code of
// any kind in this translation unit.  If it ever needs a network, that is a
// different product decision (see the opt-in telemetry design) and a fail here.
//
// ---------------------------------------------------------------------------
// Async-signal-safety (the design, stated so it can be checked)
// ---------------------------------------------------------------------------
// The handler runs on the failing thread, which may be the audio thread, while
// arbitrary state is corrupt.  It therefore calls ONLY functions on POSIX's
// async-signal-safe list:
//
//     openat(), mkdirat(), unlinkat(), write(), close(), raise(), sigaction(),
//     sigemptyset(), sigprocmask(), getpid(), time()
// plus two calls that are NOT on that list and are named here rather than
// glossed over:
//
//   * the raw syscall gettid(), which allocates nothing and takes no lock;
//     on Darwin the same value comes from the thread's Mach port
//     (mach_thread_self()/mach_port_deallocate(), two direct traps - NOT the
//     lock-taking pthread_mach_thread_np(), which is not signal-safe);
//   * the raw frame-pointer walk (Q050-224.2).  It dereferences only the
//     crashing thread's saved frame pointers inside stack bounds recorded
//     OUTSIDE the signal, and writes the addresses raw - no unwinder, so no
//     loader object lookup, no unwind-table query, no allocation, no lock and
//     no I/O.  The first version called _Unwind_Backtrace() here; that was the
//     defect this pass removes (the unwinder's work is not bounded by its frame
//     budget).  Bounds are the recorded stack region, a strictly increasing
//     frame-pointer chain and kMaxCrashFrames.  A build that omits frame
//     pointers, or a thread that never registered a stack, yields fewer
//     callers (the faulting PC is always frame 0) - fewer frames, never a
//     different contract. Windows installs no handler, so it captures none.
//   * the module rows (Q050-224.3): integer compares of the frames against a
//     table recorded OUTSIDE the signal (include/CrashReporterModules.h), and the
//     matching rows copied into the report. No loader call, allocation or lock;
//     the names are worked out by the next process, never here.
//
// There is no malloc, no C++ object construction, no stdio, no mutex, no Qt
// call and no unbounded loop in the handler path.  The report is assembled in
// a fixed-size stack buffer and written with a bounded number of write() calls.
//
// A pre-opened *report* fd would avoid even openat(), but it would create the
// report file on every clean run, which this task forbids (behaviour-
// preserving: a clean run must leave no crash state behind).  Instead the
// report *directory* fd is opened once on the main thread at install time and
// reused in the handler with openat(); the file itself is created only when a
// crash actually happens.
//
// ---------------------------------------------------------------------------
// Bounds
// ---------------------------------------------------------------------------
// kMaxReportBytes is a hard cap.  The writer stops at the cap, so the report
// file can never exceed it no matter what the crash looks like.  The project
// path is truncated to kMaxProjectPathBytes when it is copied on the main
// thread, so the cap is reachable only in principle, never by long input.
//
// ---------------------------------------------------------------------------
// Re-entrancy
// ---------------------------------------------------------------------------
// A crash while handling a crash (e.g. SIGSEGV inside the SIGABRT handler) must
// not recurse and must not hang.  A single `volatile sig_atomic_t` guard makes
// the second entry refuse to write and go straight to re-raise-and-die.  The
// signal being handled is also masked for the duration, so the same signal
// cannot re-enter; a different signal can, and is caught by the guard.
//
// ---------------------------------------------------------------------------
// Which signals, and why
// ---------------------------------------------------------------------------
//   SIGSEGV, SIGBUS, SIGILL, SIGFPE  - synchronous faults; si_addr is the
//                                      faulting address.  A DAW's classic
//                                      crashes (bad plugin, bad buffer) land
//                                      here.  SIGFPE is skipped when the
//                                      debug-only LMMS_DEBUG_FPE build flag
//                                      has already claimed it with a
//                                      backtrace handler.
//   SIGABRT                          - abort().  This is how the C++ runtime
//                                      reports an unhandled exception
//                                      (std::terminate -> abort) and how
//                                      Qt's qFatal() dies, so it is the
//                                      "unhandled exception" case.
// Deliberately NOT handled, with reasons:
//   SIGINT, SIGTERM - a shutdown *request*, not a crash; SIGINT already has a
//                     clean-quit path (GuiApplication::sigintHandler).
//   SIGKILL, SIGSTOP - uncatchable by definition.
//   SIGPIPE - already SIG_IGN at startup (main.cpp).
// On Windows this whole file is a no-op (see the implementation); the alpha
// ships the same handler everywhere it is meaningful and says so.

// Report / marker file names, relative to the report directory.
// The report lives in <working dir>/crash-reports/ and that directory is
// created lazily, by the handler, only when a crash is actually written — so a
// run that never crashes creates no crash state at all.
constexpr const char* kReportDirName = "crash-reports";
constexpr const char* kReportFileName = "zene-crash-report.txt";
constexpr const char* kOfferedMarkerName = "zene-crash-report.offered";
constexpr const char* kSessionMarkerName = "zene-session-open.marker";

// Hard cap on the bytes ever written to a report file.  Proven by
// CrashReporterTest.bounds_*.
constexpr unsigned long kMaxReportBytes = 4096;

// Hard cap on the "currently open project" hint kept for the handler.
constexpr unsigned long kMaxProjectPathBytes = 512;

// Hard cap on the raw frame addresses one report carries (Q050-224.2).  The
// frame-pointer walk stops at this budget, which - with the recorded stack
// bounds and the strictly-increasing chain - keeps a corrupt or cyclic chain
// bounded: 24 lines of at most 29 bytes fit kMaxReportBytes with every other
// field at its widest, so the byte cap stays reachable only in principle.
// Proven by CrashReporterFramesTest::frames_are_capped_on_a_deep_crash.
constexpr int kMaxCrashFrames = 24;

// POD snapshot of a crash.  Trivially copyable on purpose: it is filled in
// inside the handler and passed by const reference.
struct CrashInfo
{
	int signal = 0;
	// si_addr for the synchronous signals; 0 for signals that carry no address.
	unsigned long long faultAddress = 0;
	// Instruction pointer from the signal ucontext where the architecture
	// exposes it (x86_64, aarch64); 0 elsewhere.
	unsigned long long programCounter = 0;
	// Raw instruction addresses, nearest frame first, captured in the handler
	// with NO symbol or module resolution (that belongs to whoever reads the
	// report, off the crashing process).  frame[0] is the faulting instruction
	// itself where the architecture exposes one, so the sequence always starts
	// at the crash site; the rest are the saved frame chain's return addresses,
	// and a recursive chain repeats one address per depth on purpose.  Kept
	// addresses are never 0.
	unsigned long long frames[kMaxCrashFrames] = {};
	int frameCount = 0;
	unsigned long long threadId = 0;
	unsigned long long processId = 0;
	unsigned long long unixTime = 0;
};

// Install the handlers.  `workingDirectory` must already exist (the reporter
// never creates it, so it cannot pre-empt the first-run "create the working
// directory?" prompt); an fd to it is kept open for the handler.  Safe to call
// again (re-points the fd; the dispositions saved by the first install are
// kept, never overwritten with our own handler).  The disposition each
// signal carried beforehand - a sanitizer's handler, SIG_IGN, SIG_DFL - is
// saved: the handler forwards crashes to a real prior handler while armed,
// and uninstall() puts the saved dispositions back.  Returns false if the
// directory cannot be opened, in which case nothing at all is installed or
// created; a sigaction() failure part-way rolls the signals already claimed
// back to their saved dispositions.
// No-op on Windows.
bool install(const std::string& workingDirectory);

// Register the reporter's alternate signal stack for the calling thread.
// Signal dispositions are process-wide, but sigaltstack() is per-thread, so
// each thread that may need crash handling must register its own stack.
// Repeated calls on one thread are harmless. Returns false if registration
// fails; this does not prevent the reporter from handling other signals.
// No-op on Windows (returns false).
bool installAlternateStackForCurrentThread();

// --- arming and disarming (crash.enable / crash.disable, board task #643) ---
// install() is the ARM half and this is its inverse.  It restores, for exactly
// the signals install() claimed (one shared list in the .cpp, so the two
// directions cannot drift), the disposition install() saved - so a handler
// the host process had installed before us (a sanitizer's, say) is back in
// place, not discarded for SIG_DFL, and its mask/flags come back with it.
// A signal somebody else has since replaced ours on is left alone:
// uninstall() removes only what install() put there.  It drops the
// report-directory fd and leaves s_installed false.  It does NOT delete
// anything and does NOT touch the remembered directory - so crash.enable
// can re-arm to the same place with no arguments (re-saving the restored
// dispositions as the new prior ones).  The handler's alternate stack stays
// registered and is inert once no handler is installed with SA_ONSTACK.
// While armed, a crash is forwarded to the saved handler after the report
// is written (see the top of this header); a saved SIG_DFL/SIG_IGN has no
// handler to forward to, and the reporter then dies by the signal as before.
//
// Returns false when the reporter was not installed: that is not a state
// change, and the caller says so rather than reporting a success.
// No-op on Windows.
bool uninstall();

// Is the handler ACTUALLY armed?  Reads the kernel's own dispositions
// (sigaction(sig, nullptr, &current)) and asks whether every signal install()
// claims is set to the crash handler - not whether a flag says it should be.
// False after uninstall(), false if a later install overwrote one signal with
// something else.  No-op on Windows (always false).
bool handlersArmed();

// The working directory the reporter was last handed, or empty when it has
// never been installed.  Never creates anything.  This is what lets a caller
// re-arm with no arguments; crash.list_reports exposes the report paths
// derived from the same value.
std::string reportDirectory();

// The signals the reporter claims, as text, in the order install() sets them:
// "SIGSEGV, SIGBUS, SIGILL, SIGABRT, SIGFPE" (SIGFPE absent under the debug-only
// LMMS_DEBUG_FPE build flag, whose handler owns it).  Built from the same list
// install()/uninstall()/handlersArmed() read, so an agent asking "what does
// arming mean?" is answered from the one definition rather than from a second
// copy at the call site.  Empty on Windows, where nothing is ever installed.
std::string handledSignalList();

// Re-point the working directory (main thread, safe points only, after the
// user's real working directory is known).  Does not create anything.
bool setReportDirectory(const std::string& workingDirectory);

// True once install() has succeeded.
bool isInstalled();

// The "currently open project" hint, shown in the report so a maintainer knows
// which file was loaded.  Main thread only; the handler only reads the copy.
void setProjectPath(const std::string& path);

// --- session marker ---------------------------------------------------------
// beginSession() creates the marker; endSession() removes it on the clean exit
// path.  A marker left behind means the previous run did not exit cleanly.
void beginSession();
void endSession();
bool sessionMarkerExists();

// --- pending report ---------------------------------------------------------
// A report is "pending" until the user has been offered it once.  Offering
// writes an `offered` sentinel so the dialog is not repeated every launch;
// the report file itself stays on disk so it can still be attached.
bool hasPendingReport();
std::string pendingReportPath();
void acknowledgePendingReport();
void discardPendingReport();

// --- handler body (also the test entry point) -------------------------------
// Writes one bounded report.  Async-signal-safe.  Returns true when a report
// was written; false when the re-entrancy guard refused or no directory fd is
// open (in which case nothing is written at all).
bool writeReportIfIdle(const CrashInfo& info);

// Test seam for the re-entrancy guard: lets a test drive the "a second crash
// arrives while the first is being handled" case deterministically.  The test
// build proves the real guard; the real nesting is also exercised by
// CrashReporterTest.no_hang_on_repeated_signal.
bool reentrancyGuardActive();
void setReentrancyGuardForTest(bool active);

} // namespace lmms::crashreporter

#endif // ZENE_CRASH_REPORTER_H
