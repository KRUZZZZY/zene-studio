/*
 * CrashReporterArmTest.cpp - the ARM/DISARM proof for the crash reporter
 *                            (board task #643: crash.enable / crash.disable).
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of Zene Studio (an LMMS-derived product).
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
 */

/*
 * WHAT THIS PROVES, and why it is not CrashReporterTest.
 *
 * CrashReporterTest proves the reporter itself: the report's fields, its bounds,
 * the re-entrancy guard, the clean-run negative control and the offer on the next
 * launch. This file proves the ARM STATE: the pair the control surface drives as
 * crash.enable / crash.disable is crashreporter::install() / uninstall(), so the
 * engine-level claim the socket transcript rests on has to be measured here, in
 * process, with REAL signals:
 *
 *   1. install() arms the handler AND handlersArmed() - the predicate that asks
 *      the kernel rather than a flag - agrees; uninstall() disarms both, and the
 *      report directory the reporter remembers survives it.
 *   2. armed: a real SIGSEGV in a forked child writes a report and the child
 *      still dies by SIGSEGV.
 *   3. THE NEGATIVE CONTROL: with the reporter disarmed, the SAME crash writes NO
 *      report - and still kills the child by the signal, so the absence of a
 *      report is "the handler is gone", not "the signal was swallowed". Measured
 *      for SIGSEGV and for SIGABRT, so it is the SET and not one signal.
 *   4. re-arming is a real arming: the next crash is reported again.
 *   5. a second uninstall() is not a state change (it returns false), which is
 *      what makes crash.disable's refusal honest.
 *
 * The signal half is POSIX-only; on Windows the reporter is a documented no-op
 * and the tests assert that instead of pretending to exercise signals.
 */

#include "CrashReporter.h"

#include <QtTest>
#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#ifndef Q_OS_WIN
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

namespace
{

int s_failSigactionForTest = 0;
int s_injectedSigactionFailures = 0;
constexpr bool sigactionIsNoexcept = noexcept(::sigaction(0, nullptr, nullptr));

} // namespace

extern "C" int sigaction(int signum, const struct sigaction* action,
	struct sigaction* oldAction) noexcept(sigactionIsNoexcept)
{
	if (action != nullptr && signum == s_failSigactionForTest)
	{
		s_failSigactionForTest = 0;
		++s_injectedSigactionFailures;
		errno = EINVAL;
		return -1;
	}

	using SigactionFunction = decltype(&::sigaction);
	static const auto nextSigaction = reinterpret_cast<SigactionFunction>(
		::dlsym(RTLD_NEXT, "sigaction"));
	return nextSigaction(signum, action, oldAction);
}
#endif

namespace
{

using namespace lmms::crashreporter;

#ifndef Q_OS_WIN

QString reportPathIn(const QTemporaryDir& dir)
{
	return dir.filePath(QStringLiteral("%1/%2")
		.arg(QString::fromUtf8(kReportDirName), QString::fromUtf8(kReportFileName)));
}

//! Wait for a child, bounded. A timeout is a HANG, and the reporter must never
//! cause one; every caller asserts on it (the same helper CrashReporterTest uses).
bool waitBounded(pid_t pid, int timeoutMs, int& status)
{
	for (int waited = 0; waited < timeoutMs; waited += 20)
	{
		const pid_t r = ::waitpid(pid, &status, WNOHANG);
		if (r == pid) { return true; }
		if (r < 0) { return false; }
		usleep(20000);
	}
	return false;
}

/*! Fork a child that really raises \p sig, and report how it died.
 *
 * The child inherits the parent's dispositions and the report-directory fd, so
 * whatever the parent armed is what decides whether a report appears. `diedBy`
 * is the signal that killed it, or -1 when it was not killed by one.
 */
bool childRaises(int sig, int* diedBy)
{
	::fflush(nullptr);
	const pid_t pid = ::fork();
	if (pid < 0) { *diedBy = -1; return false; }
	if (pid == 0)
	{
		::raise(sig);
		::_exit(90);          // reached only if the signal did nothing at all
	}
	int status = 0;
	const bool done = waitBounded(pid, 15000, status);
	*diedBy = done && WIFSIGNALED(status) ? WTERMSIG(status) : -1;
	return done;
}

//! The report's bytes, or empty when it is not there.
QByteArray slurp(const QString& path)
{
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly)) { return QByteArray(); }
	return f.readAll();
}

// ---- dispositions installed BEFORE the reporter (cluster new-p10-93) ----
// A host/sanitizer handler the reporter used to shadow on install() and then
// discard on uninstall(), leaving SIG_DFL behind it.
void priorHandlerPlain(int) {}
void priorHandlerPlainOther(int) {}
void priorHandlerSiginfo(int, siginfo_t*, void*) {}
void priorHandlerReplacement(int) {}

int s_priorForwardFd = -1;
void priorHandlerForwarding(int)
{
	if (s_priorForwardFd >= 0)
	{
		const char marker = 'F';
		const ssize_t ignored = ::write(s_priorForwardFd, &marker, 1);
		(void) ignored;
	}
}

struct sigaction makePlainAction(sighandler_t handler)
{
	struct sigaction action;
	std::memset(&action, 0, sizeof(action));
	action.sa_handler = handler;
	sigemptyset(&action.sa_mask);
	return action;
}

struct sigaction makeSiginfoAction()
{
	struct sigaction action;
	std::memset(&action, 0, sizeof(action));
	action.sa_sigaction = &priorHandlerSiginfo;
	action.sa_flags = SA_SIGINFO;
	sigemptyset(&action.sa_mask);
	return action;
}

struct sigaction makeIgnoreAction()
{
	struct sigaction action;
	std::memset(&action, 0, sizeof(action));
	action.sa_handler = SIG_IGN;
	sigemptyset(&action.sa_mask);
	return action;
}

bool queryAction(int sig, struct sigaction& out)
{
	std::memset(&out, 0, sizeof(out));
	return ::sigaction(sig, nullptr, &out) == 0;
}

void applyAction(int sig, const struct sigaction& action)
{
	::sigaction(sig, &action, nullptr);
}

#endif // !Q_OS_WIN

} // namespace


class CrashReporterArmTest : public QObject
{
	Q_OBJECT

private slots:

#ifdef Q_OS_WIN
	// Windows: the arm pair must degrade honestly, not pretend.
	void windows_build_arms_nothing()
	{
		QVERIFY(!install("C:/does/not/matter"));
		QVERIFY(!isInstalled());
		QVERIFY(!handlersArmed());
		QVERIFY(reportDirectory().empty());
		QVERIFY(handledSignalList().empty());
		QVERIFY2(!uninstall(), "uninstall() must report that there was nothing to disarm");
	}
#else

	// -----------------------------------------------------------------------
	// 1. A failed sigaction must roll back earlier handlers and report failure.
	// -----------------------------------------------------------------------
	void install_failure_rolls_back_partial_handlers()
	{
		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");

		if (isInstalled()) { QVERIFY(uninstall()); }

		struct sigaction originalSegv;
		struct sigaction originalBus;
		QVERIFY(::sigaction(SIGSEGV, nullptr, &originalSegv) == 0);
		QVERIFY(::sigaction(SIGBUS, nullptr, &originalBus) == 0);

		struct sigaction ignored;
		std::memset(&ignored, 0, sizeof(ignored));
		ignored.sa_handler = SIG_IGN;
		QVERIFY(sigemptyset(&ignored.sa_mask) == 0);
		QVERIFY(::sigaction(SIGSEGV, &ignored, nullptr) == 0);

		s_injectedSigactionFailures = 0;
		s_failSigactionForTest = SIGBUS;
		const bool installed = install(dir.path().toStdString());
		s_failSigactionForTest = 0;

		struct sigaction afterSegv;
		struct sigaction afterBus;
		const bool queriedSegv = ::sigaction(SIGSEGV, nullptr, &afterSegv) == 0;
		const bool queriedBus = ::sigaction(SIGBUS, nullptr, &afterBus) == 0;
		const bool wasInstalled = isInstalled();
		const bool wereHandlersArmed = handlersArmed();

		if (isInstalled()) { uninstall(); }
		::sigaction(SIGSEGV, &originalSegv, nullptr);
		::sigaction(SIGBUS, &originalBus, nullptr);

		QCOMPARE(s_injectedSigactionFailures, 1);
		QVERIFY2(!installed, "install() must fail when one signal handler cannot be installed");
		QVERIFY2(!wasInstalled, "a partial installation must not set the installed flag");
		QVERIFY2(!wereHandlersArmed, "partial handlers must be rolled back before returning");
		QVERIFY(queriedSegv);
		QVERIFY(queriedBus);
		QVERIFY2(afterSegv.sa_handler == SIG_IGN,
			"rollback must restore the earlier SIGSEGV disposition");
		QVERIFY2(afterBus.sa_handler == originalBus.sa_handler,
			"the signal whose installation failed must keep its prior disposition");
	}

	// -----------------------------------------------------------------------
	// 1b. uninstall() restores the dispositions that were there BEFORE
	//     install(): a plain handler (with its mask), a SA_SIGINFO handler,
	//     another plain handler and SIG_IGN each come back exactly - not
	//     SIG_DFL. A repeat install() while armed must not recapture (it
	//     would save the reporter's own handler), and a second
	//     install/uninstall cycle restores the same originals again.
	// -----------------------------------------------------------------------
	void uninstall_restores_prior_handlers()
	{
		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		const std::string workDir = dir.path().toStdString();

		struct sigaction origSegv, origBus, origIll, origAbrt;
		QVERIFY(queryAction(SIGSEGV, origSegv));
		QVERIFY(queryAction(SIGBUS, origBus));
		QVERIFY(queryAction(SIGILL, origIll));
		QVERIFY(queryAction(SIGABRT, origAbrt));
		if (isInstalled()) { uninstall(); }

		struct sigaction segv = makePlainAction(&priorHandlerPlain);
		sigaddset(&segv.sa_mask, SIGTERM);
		const struct sigaction bus = makePlainAction(&priorHandlerPlainOther);
		const struct sigaction abrt = makeSiginfoAction();
		applyAction(SIGSEGV, segv);
		applyAction(SIGBUS, bus);
		applyAction(SIGILL, makeIgnoreAction());
		applyAction(SIGABRT, abrt);

		const bool armed1 = install(workDir) && handlersArmed();
		const bool armed2 = install(workDir);
		const bool disarmed1 = uninstall();
		struct sigaction afterSegv, afterBus, afterIll, afterAbrt;
		const bool queried1 = queryAction(SIGSEGV, afterSegv) && queryAction(SIGBUS, afterBus)
			&& queryAction(SIGILL, afterIll) && queryAction(SIGABRT, afterAbrt);
		const bool rearmed = install(workDir) && handlersArmed();
		const bool disarmed2 = uninstall();
		struct sigaction againSegv, againBus, againIll, againAbrt;
		const bool queried2 = queryAction(SIGSEGV, againSegv) && queryAction(SIGBUS, againBus)
			&& queryAction(SIGILL, againIll) && queryAction(SIGABRT, againAbrt);

		if (isInstalled()) { uninstall(); }
		applyAction(SIGSEGV, origSegv);
		applyAction(SIGBUS, origBus);
		applyAction(SIGILL, origIll);
		applyAction(SIGABRT, origAbrt);

		QVERIFY(armed1);
		QVERIFY(armed2);
		QVERIFY(disarmed1);
		QVERIFY(queried1);
		QVERIFY2(afterSegv.sa_handler == &priorHandlerPlain,
			"uninstall() must restore the pre-install SIGSEGV handler, not SIG_DFL");
		QVERIFY2(sigismember(&afterSegv.sa_mask, SIGTERM) == 1,
			"uninstall() must restore the pre-install SIGSEGV mask too");
		QVERIFY2(afterBus.sa_handler == &priorHandlerPlainOther,
			"uninstall() must restore the pre-install SIGBUS handler");
		QVERIFY2(afterAbrt.sa_sigaction == &priorHandlerSiginfo
			&& (afterAbrt.sa_flags & SA_SIGINFO) != 0,
			"uninstall() must restore the pre-install SA_SIGINFO SIGABRT handler with its flag");
		QVERIFY2(afterIll.sa_handler == SIG_IGN,
			"uninstall() must restore a pre-install SIG_IGN, not replace it with SIG_DFL");
		QVERIFY(rearmed);
		QVERIFY(disarmed2);
		QVERIFY(queried2);
		QVERIFY2(againSegv.sa_handler == &priorHandlerPlain && againAbrt.sa_sigaction == &priorHandlerSiginfo,
			"a second install/uninstall cycle must restore the same original handlers");
		QVERIFY2(againIll.sa_handler == SIG_IGN,
			"a second cycle must still restore the original SIG_IGN");
	}

	// -----------------------------------------------------------------------
	// 1c. uninstall() removes only what install() put there: a handler some
	//     other code installed OVER the reporter's while it was armed is
	//     not this uninstall's to discard - the other signals still get
	//     their pre-install dispositions back.
	// -----------------------------------------------------------------------
	void uninstall_does_not_clobber_replacement_handler()
	{
		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		const std::string workDir = dir.path().toStdString();

		struct sigaction origSegv, origAbrt;
		QVERIFY(queryAction(SIGSEGV, origSegv));
		QVERIFY(queryAction(SIGABRT, origAbrt));
		if (isInstalled()) { uninstall(); }

		applyAction(SIGSEGV, makePlainAction(&priorHandlerPlain));
		applyAction(SIGABRT, makePlainAction(&priorHandlerPlainOther));
		const bool armed = install(workDir) && handlersArmed();
		applyAction(SIGSEGV, makePlainAction(&priorHandlerReplacement));
		const bool disarmed = uninstall();
		struct sigaction afterSegv, afterAbrt;
		const bool queried = queryAction(SIGSEGV, afterSegv) && queryAction(SIGABRT, afterAbrt);

		if (isInstalled()) { uninstall(); }
		applyAction(SIGSEGV, origSegv);
		applyAction(SIGABRT, origAbrt);

		QVERIFY(armed);
		QVERIFY(disarmed);
		QVERIFY(queried);
		QVERIFY2(afterSegv.sa_handler == &priorHandlerReplacement,
			"uninstall() must leave a handler installed over the reporter's alone");
		QVERIFY2(afterAbrt.sa_handler == &priorHandlerPlainOther,
			"uninstall() must still restore signals the reporter still owns");
	}

	// -----------------------------------------------------------------------
	// 1d. While installed, a crash is forwarded to the handler that was
	//     there before install() - after the report is written - and the
	//     process still dies by the signal. A forked child raises SIGSEGV;
	//     the prior handler writes one byte to a pipe, which the parent
	//     reads only after the child is reaped (no sleeps, no races).
	// -----------------------------------------------------------------------
	void crash_forwards_to_prior_handler()
	{
		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		const std::string workDir = dir.path().toStdString();

		struct sigaction origSegv;
		QVERIFY(queryAction(SIGSEGV, origSegv));
		if (isInstalled()) { uninstall(); }

		int pipeFds[2] = {-1, -1};
		const bool piped = ::pipe(pipeFds) == 0
			&& ::fcntl(pipeFds[0], F_SETFL, O_NONBLOCK) == 0;
		applyAction(SIGSEGV, makePlainAction(&priorHandlerForwarding));
		s_priorForwardFd = pipeFds[1];
		const bool armed = install(workDir) && handlersArmed();

		int diedBy = -2;
		const bool waited = piped && armed && childRaises(SIGSEGV, &diedBy);
		char marker = '\0';
		const ssize_t got = ::read(pipeFds[0], &marker, 1);
		const bool reported = !slurp(reportPathIn(dir)).isEmpty();
		::close(pipeFds[0]);
		::close(pipeFds[1]);
		s_priorForwardFd = -1;
		if (isInstalled()) { uninstall(); }
		applyAction(SIGSEGV, origSegv);

		QVERIFY(piped);
		QVERIFY(armed);
		QVERIFY2(waited, "the crashing child hung");
		QVERIFY2(diedBy == SIGSEGV, "after forwarding, the child must still die by SIGSEGV");
		QVERIFY2(got == 1 && marker == 'F',
			"the pre-install SIGSEGV handler must be called while the reporter is installed");
		QVERIFY2(reported, "the reporter must still write its own report before forwarding");
	}

	// -----------------------------------------------------------------------
	// 2. The arm state itself: install arms, uninstall disarms, and the
	//    predicate that asks the kernel agrees with both.
	// -----------------------------------------------------------------------
	void install_arms_and_uninstall_disarms()
	{
		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		const std::string workDir = dir.path().toStdString();

		QVERIFY2(!handlersArmed(), "nothing may be armed before install()");

		QVERIFY(install(workDir));
		QVERIFY2(isInstalled(), "install() must set the module's installed flag");
		QVERIFY2(handlersArmed(),
			"install() must leave every claimed signal naming the crash handler (asked of the kernel)");
		QCOMPARE(QString::fromStdString(reportDirectory()), dir.path());
		// The set the surface reports is the set that is armed - one definition.
		QVERIFY2(!QString::fromStdString(handledSignalList()).isEmpty(),
			"an armed reporter must name the signals it claims");
		QVERIFY(QString::fromStdString(handledSignalList()).contains(QStringLiteral("SIGSEGV")));

		QVERIFY2(uninstall(), "uninstall() must report the change it made");
		QVERIFY2(!isInstalled(), "uninstall() must clear the installed flag");
		QVERIFY2(!handlersArmed(),
			"after uninstall() no claimed signal may still name the crash handler");
		QVERIFY2(reportDirectory() == workDir,
			"the reporter must REMEMBER its directory across a disarm: that is what crash.enable re-arms to");
	}

	// -----------------------------------------------------------------------
	// 2. Armed: a real crash is reported.
	// -----------------------------------------------------------------------
	void armed_crash_is_reported()
	{
		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		QVERIFY(install(dir.path().toStdString()));
		QVERIFY(handlersArmed());

		int diedBy = -1;
		QVERIFY2(childRaises(SIGSEGV, &diedBy), "the crashing child hung: a crash must not deadlock the process");
		QVERIFY2(diedBy == SIGSEGV, "the child must still die by SIGSEGV, as it would without the reporter");

		const QByteArray report = slurp(reportPathIn(dir));
		QVERIFY2(!report.isEmpty(), "no report was written for a real SIGSEGV while armed");
		QVERIFY(report.contains("signal=SIGSEGV(11)\n"));
	}

	// -----------------------------------------------------------------------
	// 3. THE NEGATIVE CONTROL: disarmed, the same crash reports NOTHING and
	//    still kills the process by the signal. This is the leg that makes
	//    crash.disable's claim a measurement rather than a promise.
	// -----------------------------------------------------------------------
	void disarmed_crash_writes_no_report()
	{
		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		const std::string workDir = dir.path().toStdString();
		QVERIFY(install(workDir));
		QVERIFY(handlersArmed());
		QVERIFY(uninstall());
		QVERIFY2(!handlersArmed(), "the negative control is vacuous unless the disarm really happened");
		QVERIFY2(!isInstalled(), "the negative control is vacuous unless the flag was cleared");

		// The directory is REMOVED first, so the assertion below cannot pass
		// because a report from an earlier leg was already lying there.
		QVERIFY(!QDir(dir.path()).exists(QString::fromUtf8(kReportDirName)));

		int diedBy = -1;
		QVERIFY2(childRaises(SIGSEGV, &diedBy), "the disarmed child hung");
		QVERIFY2(diedBy == SIGSEGV,
			"the signal must NOT be swallowed by a disarmed reporter: the child still dies by SIGSEGV");
		QVERIFY2(!QFileInfo::exists(reportPathIn(dir)),
			"DISARMED: a real SIGSEGV wrote a report - the disarm does not hold");
		QVERIFY2(!QDir(dir.path()).exists(QString::fromUtf8(kReportDirName)),
			"DISARMED: the crash-reports directory was created, so something is still handling the signal");

		// The same for SIGABRT: the claim is about the SET, not one signal.
		int abortedBy = -1;
		QVERIFY2(childRaises(SIGABRT, &abortedBy), "the disarmed child hung on SIGABRT");
		QVERIFY2(abortedBy == SIGABRT, "the child must still die by SIGABRT while disarmed");
		QVERIFY2(!QFileInfo::exists(reportPathIn(dir)),
			"DISARMED: a real SIGABRT wrote a report");
	}

	// -----------------------------------------------------------------------
	// 4. Re-arming is a real arming: the next crash is reported again, which is
	//    what makes control.undo of a crash.disable meaningful.
	// -----------------------------------------------------------------------
	void rearm_reports_again()
	{
		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		QVERIFY(install(dir.path().toStdString()));
		QVERIFY(uninstall());
		QVERIFY2(!handlersArmed(), "the disarm before the re-arm must have taken");

		// Re-arm the way crash.enable does with no arguments: to the directory
		// the reporter remembers, not to a new one.
		QVERIFY(install(reportDirectory()));
		QVERIFY(handlersArmed());

		int diedBy = -1;
		QVERIFY2(childRaises(SIGABRT, &diedBy), "the re-armed child hung");
		QVERIFY(diedBy == SIGABRT);
		const QByteArray report = slurp(reportPathIn(dir));
		QVERIFY2(!report.isEmpty(), "after a re-arm the same crash must be reported again");
		QVERIFY(report.contains("signal=SIGABRT(6)\n"));
	}

	// -----------------------------------------------------------------------
	// 5. The no-op calls report themselves as no-ops: this is what lets
	//    crash.disable refuse a disable of a disarmed reporter and crash.enable
	//    refuse an enable of an armed one, instead of recording an inverse of a
	//    call that changed nothing.
	// -----------------------------------------------------------------------
	void a_second_uninstall_is_not_a_state_change()
	{
		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		QVERIFY(install(dir.path().toStdString()));
		QVERIFY2(uninstall(), "the first uninstall() IS a state change and must say so");
		QVERIFY2(!uninstall(), "the second uninstall() is not, and must say so");
		QVERIFY(!handlersArmed());
	}

#endif // Q_OS_WIN
};

QTEST_GUILESS_MAIN(CrashReporterArmTest)
#include "CrashReporterArmTest.moc"
