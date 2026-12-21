/*
 * SafeStartTest.cpp - safe-start mode after a crash, end to end.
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
 *
 */

// Acceptance proofs for safe-start mode (feature row 77 of
// docs/FEATURE-LIST-0.3.0.md, OWNER-31 item 31, board task #666):
//
//   * a CHILD process that really dies by a signal leaves the crash MARKER for the
//     next launch, which reads the crashed session's record (its pid) and starts
//     safe - SIGKILL too, which no handler can catch: hence the marker is
//     "written at session start, unlinked on the clean path";
//   * the PREDICATE is wired into the real load path (Plugin::instantiate()
//     hands back the engine's DummyPlugin for a THIRD-PARTY module file, and with
//     the session switch off the SAME call really loads it). That half is
//     SafeStartLoadPathTest, the file-length ratchet's reason;
//   * the NEGATIVE CONTROL holds (a clean exit: no marker, no acknowledgement, no
//     skipped instance, no safe start offered), the acknowledgement makes the
//     launch after the next one normal and is consumed by it (so a second crash
//     cannot be masked by the first decision), and the marker stays inside its
//     byte cap even for absurd input.
//
// The signal half is POSIX-only (on Windows these cases are skipped, the state
// machine half still runs); the load-path half is SafeStartLoadPathTest.
//
// THE CRASHING CHILD IS FORKED **AND EXECUTED** (runCrashChild): macOS
// CoreFoundation ABORTS a fork-only child on its first call into the framework
// ("Process ... was forked to ... without calling exec(). This is not supported by
// FileManager. Aborting." - run 35212797698, both mac jobs), and beginSession()
// makes one; child mode is the same engine calls in a process image of its own.

#include "SafeStart.h"
#include "ControlRegistry.h"

#include "src/core/ControlCommandsSafeStartShared.h"

#include <QtTest>
#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QStringList>
#include <QTemporaryDir>

#include <limits>

#ifndef Q_OS_WIN
#include <algorithm>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#else
// The unreadable-marker fixture needs one file handle: the deny-share one that
// makes a second open of the marker fail on Windows (see UnreadableMarker).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <string>
#endif

namespace
{

using namespace lmms::safestart;

//! A path no test machine owns, used for the classification assertions. The
//! file need not exist: the predicate resolves what a path really is when it
//! can and falls back to its absolute form.
const std::string ThirdPartyPath = "/tmp/some-user-drop-in/libtotallythirdparty.so";

//! Plant the marker a crashed run leaves behind, the way the other cases do.
bool plantCrashedMarker(const QString& path)
{
	QFile marker(path);
	if (!marker.open(QIODevice::WriteOnly | QIODevice::Truncate)) { return false; }
	return marker.write("Zene Studio safe-start marker v1\npid=4249\ntime_unix=1700000003\n") > 0;
}

//! True when the object at \a path can be opened for reading. The unreadable
//! marker cases assert this PRECONDITION instead of assuming the machine can
//! produce it.
bool opensForReading(const QString& path)
{
	QFile file(path);
	const bool opened = file.open(QIODevice::ReadOnly);
	if (opened) { file.close(); }
	return opened;
}

//! Put the marker out of reach of a READ for the lifetime of the object, with
//! the fixture each supported platform can actually produce, and lift it again
//! on destruction so the clean-exit half of the case has a marker its unlink can
//! remove. The file itself stays in place the whole time: the case is about a
//! marker that EXISTS and cannot be read, not about a missing one.
//!   * POSIX: take every permission bit away from the file (EACCES).
//!   * Windows: QFile::setPermissions is not a fixture there - Qt's own
//!     documentation (https://doc.qt.io/qt-6/qfile.html, Qt 6.12) says "On
//!     Windows, Qt will set only the legacy read-only flag, and that only when
//!     none of the Write* flags are passed. Qt does not manipulate access
//!     control lists (ACLs)", so the file would stay readable. The Windows
//!     fixture is therefore a handle opened with NO sharing: any other open,
//!     including the read in readMarker(), fails with ERROR_SHARING_VIOLATION.
class UnreadableMarker
{
public:
	explicit UnreadableMarker(const QString& path) : m_path(path)
	{
#ifdef Q_OS_WIN
		const std::wstring native = m_path.toStdWString();
		m_handle = ::CreateFileW(native.c_str(), GENERIC_READ, 0, nullptr,
			OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
#else
		m_restore = QFile::permissions(m_path);
		QFile::setPermissions(m_path, QFileDevice::Permissions());
#endif
	}

	~UnreadableMarker()
	{
#ifdef Q_OS_WIN
		if (m_handle != INVALID_HANDLE_VALUE) { ::CloseHandle(m_handle); }
#else
		QFile::setPermissions(m_path, m_restore);
#endif
	}

	UnreadableMarker(const UnreadableMarker&) = delete;
	UnreadableMarker& operator=(const UnreadableMarker&) = delete;

	//! True when the fixture really took the marker out of reach of a read.
	bool isUnreadable() const
	{
#ifdef Q_OS_WIN
		if (m_handle == INVALID_HANDLE_VALUE) { return false; }
#endif
		return !opensForReading(m_path);
	}

private:
	QString m_path;
#ifdef Q_OS_WIN
	HANDLE m_handle = INVALID_HANDLE_VALUE;
#else
	QFileDevice::Permissions m_restore = QFileDevice::Permissions();
#endif
};

#ifndef Q_OS_WIN

//! A wait() status in words, so the message names the mechanism, not a bare FALSE.
QString describeStatus(int status)
{
	if (status == 0) { return QStringLiteral("no status yet"); }
	if (WIFSTOPPED(status)) { return QStringLiteral("stopped by signal %1").arg(WSTOPSIG(status)); }
	if (WIFSIGNALED(status)) { return QStringLiteral("died by signal %1").arg(WTERMSIG(status)); }
	if (WIFEXITED(status)) { return QStringLiteral("exited with code %1").arg(WEXITSTATUS(status)); }
	return QStringLiteral("unclassified wait status %1").arg(status);
}

//! The child's death must be the KERNEL's disposition for the signal, never a
//! handler a runtime installed over it (qtestlib's turns a crash into SIGABRT).
void resetFatalSignalsToDefault()
{
	const int fatalSignals[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTERM, SIGPIPE, 0 };
	for (int i = 0; fatalSignals[i] != 0; ++i)
	{
		struct sigaction dfl;
		std::memset(&dfl, 0, sizeof(dfl));
		dfl.sa_handler = SIG_DFL;
		sigemptyset(&dfl.sa_mask);
		::sigaction(fatalSignals[i], &dfl, nullptr);
	}
}

//! The child mode's argv[1]: the crash slots fork AND EXEC this binary with it, so
//! the child (argv[2] = the working directory, argv[3] = "segv" or "kill") runs the
//! engine's calls in a process image of its own - see the file header.
const char* const kCrashChildArg = "--safe-start-crash-child";

int runCrashChild(char** argv)
{
	if (!install(argv[2])) { ::_exit(83); }   // no directory, no session: fail loudly
	beginSession();            // begins THIS process's session and writes its marker, with its own pid
	resetFatalSignalsToDefault();
	// Q050-049: die INSIDE the instrumented point. The plug-in file is test-local
	// (never an own plug-in directory, never LMMS_PLUGIN_DIR).
	if (std::strncmp(argv[3], "active-", 7) == 0)
	{
		const std::string file = std::string(argv[2]) + "/test-plugins/libcrashy.so";
		const std::string phase = std::strcmp(argv[3], "active-segv-scan") == 0 ? "scan" : "instantiate";
		ActivePluginScope scope(phase, phase == "scan" ? "" : "crashy", file, "lmms-module");
		if (std::strcmp(argv[3], "active-kill") == 0) { ::kill(::getpid(), SIGKILL); ::_exit(81); }
		volatile int* q = reinterpret_cast<volatile int*>(static_cast<uintptr_t>(1));
		*q = 1;
		::_exit(80);
	}
	// SIGKILL when the slot asks for it: uncatchable by construction.
	if (std::strcmp(argv[3], "kill") == 0) { ::kill(::getpid(), SIGKILL); ::_exit(81); }
	volatile int* p = reinterpret_cast<volatile int*>(static_cast<uintptr_t>(1));
	*p = 1;                            // SIGSEGV with si_addr == 0x1
	::_exit(80);                       // must not be reached
}

//! Fork, then exec THIS binary in child mode: whatever a fork-only child's runtime
//! would do to it, what the parent's wait() sees is death by the intended signal.
//! Returns the pid (or -1); a failed exec shows as "exited with code 82".
pid_t forkCrashChild(const std::string& workDir, const char* mode)
{
	const std::string exe = QCoreApplication::applicationFilePath().toStdString();
	const pid_t pid = ::fork();
	if (pid != 0) { return pid; }
	char* argv[] = { const_cast<char*>(exe.c_str()), const_cast<char*>(kCrashChildArg),
		const_cast<char*>(workDir.c_str()), const_cast<char*>(mode), nullptr };
	::execv(exe.c_str(), argv);
	::_exit(82);                       // exec failed: the parent names this code
}

//! Wait for a child, bounded (the CrashReporterTest helper: the same child-process
//! pattern). A timeout is a HANG, which this module must never cause, and every
//! caller asserts on it. A merely STOPPED child is continued and waited for again -
//! Darwin reports a stopped child to a WNOHANG waitpid, and death is still demanded.
bool waitBounded(pid_t pid, int timeoutMs, int& status)
{
	for (int waited = 0; waited < timeoutMs; waited += 20)
	{
		const pid_t r = ::waitpid(pid, &status, WNOHANG);
		if (r == pid)
		{
			if (WIFSTOPPED(status))
			{
				::kill(pid, SIGCONT);
				continue;
			}
			return true;
		}
		if (r < 0) { return false; }
		usleep(20000);
	}
	return false;
}

#endif // !Q_OS_WIN

//! The marker a crashed run leaves behind, planted the way that run leaves it,
//! so the next beginSession() is the safe start the file asks for. Fixed
//! content: no clock, no process id, nothing the test has to wait for.
bool plantCrashedMarker()
{
	QFile marker(QString::fromStdString(markerPath()));
	if (!marker.open(QIODevice::WriteOnly | QIODevice::Truncate)) { return false; }
	return marker.write("Zene Studio safe-start marker v1\npid=4242\ntime_unix=1700000000\n") > 0;
}

//! The largest count the product can hold: the count is published as a signed
//! 64-bit integer (safestart.get_state's `safe_start_runs`, the only consumer),
//! so the product saturates there rather than at the field's own ceiling - a
//! larger count could only be reported as a negative one.
constexpr unsigned long long MaxSafeStartRuns =
	static_cast<unsigned long long>(std::numeric_limits<long long>::max());

//! The marker on disk as text ("" when it cannot be read). A slot plants a
//! marker to model what a crashed run leaves; reading it back is how "the next
//! launch can see it" is asserted rather than assumed.
QString markerContents()
{
	QFile marker(QString::fromStdString(markerPath()));
	if (!marker.open(QIODevice::ReadOnly)) { return QString(); }
	return QString::fromUtf8(marker.readAll());
}

//! Plant a marker the way an earlier run leaves one, so that a slot can drive
//! beginSession() over a chosen record. The marker's CONTENT is the diagnostic;
//! its PRESENCE is the signal (include/SafeStart.h).
bool plantMarker(const std::string& text)
{
	QFile marker(QString::fromStdString(markerPath()));
	if (!marker.open(QIODevice::WriteOnly | QIODevice::Truncate)) { return false; }
	return marker.write(QByteArray::fromStdString(text)) == static_cast<qint64>(text.size());
}

} // namespace


class SafeStartTest : public QObject
{
	Q_OBJECT

private slots:

	//! The read-only state command must remain addressable before the engine is up.
	void stateCommandAnswersBeforeEngineInitialization()
	{
		lmms::ControlRegistry::setReady(true);
		const bool engineReady = lmms::ControlRegistry::isEngineReady();
		lmms::ControlRegistry* registry = lmms::ControlRegistry::instance();
		const lmms::ControlResult state = registry->invoke(QStringLiteral("safestart.get_state"));
		lmms::ControlRegistry::setReady(false);
		lmms::ControlRegistry::destroy();

		QVERIFY(!engineReady);
		QVERIFY2(state.ok, qPrintable(state.errorMessage));
		QVERIFY(state.result.contains(QStringLiteral("installed")));
	}

	// -----------------------------------------------------------------------
	// 1. THE NEGATIVE CONTROL. A session that exits cleanly leaves nothing: no
	//    marker, no acknowledgement, no skipped instance, no safe start.
	// -----------------------------------------------------------------------
	void cleanExitLeavesNoMarkerAndNoStaleState()
	{
		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		QVERIFY(install(dir.path().toStdString()));
		QVERIFY(isInstalled());

		beginSession();
		QVERIFY2(markerExists(), "beginSession() must write the marker, or the whole "
			"detection rests on a file that is never created");
		QVERIFY2(!safeStartActive(), "a session with no marker behind it must NOT start safe");
		// The predicate is false in a normal session: this is the proof that
		// the feature is inert unless a crash marker was found.
		QVERIFY(!shouldSkipPluginInstance("totallythirdparty", ThirdPartyPath));

		endSession();
		QVERIFY2(!markerExists(), "a clean exit must clear the crash marker");
		QVERIFY2(!acknowledged(), "a clean exit must leave no acknowledgement behind");
		QVERIFY(previousRunExitedCleanly());
		QVERIFY(!safeStartActive());
		QCOMPARE(skippedCount(), 0);
		QVERIFY2(!shouldSkipPluginInstance("totallythirdparty", ThirdPartyPath),
			"a clean run must not skip anything");
		QVERIFY2(QDir(dir.path()).entryList(QDir::Files).isEmpty(),
			"a clean run must leave no file of ours in the working directory");
	}

	// The production startup path begins SafeStart once before GuiApplication,
	// then installs and begins it again after GuiApplication may create the
	// working directory. Both calls belong to one process session: the GUI offer
	// must still see the suspect read by the first call.
	void startupSequenceKeepsSuspectAcrossBothBeginCalls()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString plugin = dir.filePath(QStringLiteral("plugins/libcrashed.so"));
		QVERIFY(QDir().mkpath(QFileInfo(plugin).absolutePath()));
		QFile marker(dir.filePath(QString::fromLatin1(kMarkerName)));
		QVERIFY(marker.open(QIODevice::WriteOnly));
		QVERIFY(marker.write(("Zene Studio safe-start marker v1\npid=4242\ntime_unix=1\n"
			"active_phase=scan\nactive_format=lmms-module\nactive_plugin=crashy\nactive_file="
			+ plugin + "\n").toUtf8()) > 0);
		marker.close();

		const std::string workDir = dir.path().toStdString();
		QVERIFY(install(workDir));
		beginSession(); // main.cpp: safe-start setup before GuiApplication
		QVERIFY(crashSuspect().present);

		QVERIFY(install(workDir));
		beginSession(); // main.cpp: safe-start setup after GuiApplication
		const ActivePlugin suspect = crashSuspect();
		QVERIFY2(suspect.present, "the GUI startup offer must retain the first beginSession() suspect");
		QCOMPARE(QString::fromStdString(suspect.file), plugin);
		QCOMPARE(QString::fromStdString(suspect.phase), QStringLiteral("scan"));
		endSession();
	}

	// -----------------------------------------------------------------------
	// 2. THE KEY ARTEFACT. A child that REALLY faults leaves the marker for the
	//    next launch, which reads the crashed session's own record and starts
	//    safe - and the predicate follows it.
	// -----------------------------------------------------------------------
	void realSignalLeavesTheMarkerAndTheNextLaunchStartsSafe()
	{
#ifdef Q_OS_WIN
		QSKIP("a Windows test host cannot load plugin modules, and this case is "
			"about the POSIX signal path (the module is a documented no-op there)");
#else
		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		const std::string workDir = dir.path().toStdString();
		const std::string project = "/tmp/safe start test.mmp";

		// The session BEFORE the crash: clean, and it does not skip anything.
		QVERIFY(install(workDir));
		beginSession();
		QVERIFY(!safeStartActive());
		QVERIFY(!shouldSkipPluginInstance("totallythirdparty", ThirdPartyPath));
		// The open project, recorded the way main() records it - the crash marker
		// that is left behind then names the file the user was working on.
		setProjectPath(project);
		QCOMPARE(QString::fromStdString(projectPath()), QString::fromStdString(project));
		// ... and it dies abnormally, exactly as the product would: the child (a
		// fork AND exec of this binary, child mode) installs over the same working
		// directory, begins ITS OWN session - rewriting the marker with its pid.
		::fflush(nullptr);
		const pid_t pid = forkCrashChild(workDir, "segv");
		QVERIFY2(pid >= 0, "fork failed");
		int status = 0;
		QVERIFY2(waitBounded(pid, 15000, status),
			qPrintable(QString("the crashing child neither died nor resumed inside 15s (%1): "
				"safe-start mode must not deadlock a dying process").arg(describeStatus(status))));
		QVERIFY2(WIFSIGNALED(status) && WTERMSIG(status) == SIGSEGV,
			qPrintable(QString("the child must still die by SIGSEGV, as it would without any "
				"of this: %1").arg(describeStatus(status))));

		// THE NEXT LAUNCH: a fresh install + beginSession over the same directory.
		QVERIFY(install(workDir));
		beginSession();
		QVERIFY2(!previousRunExitedCleanly(),
			"a signal death must leave the marker, so the next launch can tell it from a quit");
		QVERIFY2(safeStartActive(), "the launch after a crash must start safe");
		const SessionRecord previous = lastSession();
		QVERIFY2(previous.present, "the marker's own record must be readable");
		// The count is "How many consecutive sessions have started safe; 1 for the
		// first", counted by the engine as previous.safeStartRuns + 1 over an
		// unacknowledged marker. THIS test builds: the parent's session (runs 0,
		// normal) -> the child's session (starts over the parent's marker, counted
		// as safe start 1, then dies by SIGSEGV) -> this session (starts over the
		// child's marker, safe start 2). The child HAS to run beginSession() to
		// write its own pid into the marker, which is what makes it a safe start -
		// so 2 is the engine's own answer.
		QCOMPARE(safeStartRunCount(), previous.safeStartRuns + 1);
		QCOMPARE(safeStartRunCount(), 2ULL);
		QVERIFY2(previous.processId == static_cast<unsigned long long>(pid),
			"the record must be the CRASHED session's, not a leftover of the test process");
		QCOMPARE(QString::fromStdString(previous.projectPath), QString::fromStdString(project));

		// THE PREDICATE, in the state the feature actually creates: a third-party
		// module file is skipped, and the record proves it was not a load failure.
		QVERIFY2(shouldSkipPluginInstance("totallythirdparty", ThirdPartyPath),
			"the launch after a crash must skip third-party plugin instances");
		noteSkippedInstance("totallythirdparty", ThirdPartyPath, "test");
		QCOMPARE(skippedCount(), 1);
		QCOMPARE(QString::fromStdString(skippedInstances().front().pluginName),
			QStringLiteral("totallythirdparty"));

		// A clean exit from the safe session clears everything for the next launch.
		endSession();
		QVERIFY(!markerExists());
		QVERIFY(!safeStartActive());
#endif
	}

	// -----------------------------------------------------------------------
	// 3. SIGKILL: the case that decides the marker's design. Nothing can run on the
	//    way out, so the file must have been written at session START - and it is
	//    therefore still there for the next launch.
	// -----------------------------------------------------------------------
	void sigkillAlsoLeavesTheMarker()
	{
#ifdef Q_OS_WIN
		QSKIP("POSIX signal path; the module is a documented no-op on Windows");
#else
		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		const std::string workDir = dir.path().toStdString();
		QVERIFY(install(workDir));
		beginSession();

		::fflush(nullptr);
		const pid_t pid = forkCrashChild(workDir, "kill");
		QVERIFY2(pid >= 0, "fork failed");
		int status = 0;
		QVERIFY2(waitBounded(pid, 15000, status),
			qPrintable(QString("the killed child neither died nor resumed inside 15s (%1)")
				.arg(describeStatus(status))));
		QVERIFY2(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL,
			qPrintable(QString("the child must die by SIGKILL: %1 (marker on disk: %2)")
				.arg(describeStatus(status)).arg(markerExists() ? "yes" : "no")));

		QVERIFY(install(workDir));
		beginSession();
		QVERIFY2(safeStartActive(),
			"an uncatchable death must still leave the marker: it was written at session start");
		QCOMPARE(lastSession().processId, static_cast<unsigned long long>(pid));
		endSession();
#endif
	}

	// -----------------------------------------------------------------------
	// 3b. Q050-049: the marker names the plug-in the dead session was inside.
	//     A child dies (SIGSEGV while scanning; SIGKILL while instantiating)
	//     inside an instrumented scope over a test-local plug-in path; the next
	//     start reads that file, phase and format back as the crash suspect.
	// -----------------------------------------------------------------------
	void aCrashInsideAPluginScopeNamesThePlugin_data()
	{
		QTest::addColumn<QString>("mode");
		QTest::addColumn<int>("signal");
		QTest::addColumn<QString>("phase");
		QTest::addColumn<QString>("name");
#ifndef Q_OS_WIN
		QTest::newRow("segv while scanning") << "active-segv-scan" << int(SIGSEGV) << "scan" << "";
		QTest::newRow("sigkill while instantiating") << "active-kill" << int(SIGKILL) << "instantiate" << "crashy";
#else
		QTest::newRow("POSIX signal cases unavailable") << QString() << 0 << QString() << QString();
#endif
	}

	void aCrashInsideAPluginScopeNamesThePlugin()
	{
#ifdef Q_OS_WIN
		QSKIP("POSIX signal path; the module is a documented no-op on Windows");
#else
		QFETCH(QString, mode);
		QFETCH(int, signal);
		QFETCH(QString, phase);
		QFETCH(QString, name);
		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		const std::string workDir = dir.path().toStdString();
		QVERIFY(install(workDir));
		beginSession();
		endSession();
		QVERIFY(!crashSuspect().present);

		::fflush(nullptr);
		const pid_t pid = forkCrashChild(workDir, mode.toStdString().c_str());
		QVERIFY2(pid >= 0, "fork failed");
		int status = 0;
		QVERIFY2(waitBounded(pid, 15000, status), "the child neither died nor resumed inside 15s");
		QVERIFY2(WIFSIGNALED(status) && WTERMSIG(status) == signal,
			qPrintable(QString("the child must die by the intended signal: %1").arg(describeStatus(status))));

		QVERIFY(install(workDir));
		beginSession();
		QVERIFY(safeStartActive());
		const ActivePlugin suspect = crashSuspect();
		QVERIFY2(suspect.present, "the marker must name the plug-in the session died inside");
		QCOMPARE(QString::fromStdString(suspect.file), dir.path() + "/test-plugins/libcrashy.so");
		QCOMPARE(QString::fromStdString(suspect.phase), phase);
		QCOMPARE(QString::fromStdString(suspect.name), name);
		QCOMPARE(QString::fromStdString(suspect.format), QStringLiteral("lmms-module"));
		QVERIFY2(!currentActivePlugin().present, "THIS session is not inside any plug-in");
		// The agent surface reports the same suspect and the registered command that quarantines it.
		const lmms::ControlResult state = lmms::control::safeStartHandleGetState();
		QVERIFY(state.ok);
		const QJsonObject wire = state.result.value(QStringLiteral("crash_suspect")).toObject();
		QVERIFY(wire.value(QStringLiteral("present")).toBool());
		QCOMPARE(wire.value(QStringLiteral("file")).toString(), dir.path() + "/test-plugins/libcrashy.so");
		QCOMPARE(wire.value(QStringLiteral("phase")).toString(), phase);
		const QJsonObject offerQ = state.result.value(QStringLiteral("offer")).toObject()
			.value(QStringLiteral("quarantine")).toObject();
		QCOMPARE(offerQ.value(QStringLiteral("accept_with")).toString(),
			QStringLiteral("plugin.scan_cache_quarantine_add"));
		QCOMPARE(offerQ.value(QStringLiteral("accept_args")).toObject().value(QStringLiteral("path")).toString(),
			dir.path() + "/test-plugins/libcrashy.so");
		endSession();
#endif
	}

	void theMarkerNamesOnlyThePluginThatIsActive()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QVERIFY(install(dir.path().toStdString()));
		beginSession();
		const std::string outer = ThirdPartyPath;
		const std::string inner = "/tmp/some-user-drop-in/libinner.so";
		QVERIFY(!QString::fromStdString(markerPath()).isEmpty());
		auto markerBytes = [] {
			QFile f(QString::fromStdString(markerPath()));
			return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
		};
		QVERIFY(!markerBytes().contains("active_file"));
		{
			ActivePluginScope a("scan", "", outer, "lmms-module");
			QVERIFY(markerBytes().contains(QByteArray::fromStdString("active_file=" + outer)));
			{
				ActivePluginScope b("instantiate", "inner", inner, "lmms-module");
				QVERIFY(markerBytes().contains(QByteArray::fromStdString("active_file=" + inner)));
				QCOMPARE(QString::fromStdString(currentActivePlugin().file), QString::fromStdString(inner));
			}
			// leaving the inner scope restores the enclosing plug-in
			QVERIFY(markerBytes().contains(QByteArray::fromStdString("active_file=" + outer)));

			// An engine-owned module nested inside a third-party load does not push
			// an entry, so its scope must not pop the outer plug-in on destruction.
			QTemporaryDir ownNested;
			QVERIFY(ownNested.isValid());
			const QByteArray savedPluginDir = qgetenv("LMMS_PLUGIN_DIR");
			qputenv("LMMS_PLUGIN_DIR", ownNested.path().toLocal8Bit());
			{
				ActivePluginScope engineOwned("scan", "shipped", ownNested.path().toStdString()
					+ "/libshipped.so", "lmms-module");
				QCOMPARE(QString::fromStdString(currentActivePlugin().file), QString::fromStdString(outer));
			}
			if (savedPluginDir.isNull()) { qunsetenv("LMMS_PLUGIN_DIR"); }
			else { qputenv("LMMS_PLUGIN_DIR", savedPluginDir); }
			QCOMPARE(QString::fromStdString(currentActivePlugin().file), QString::fromStdString(outer));
			QVERIFY(markerBytes().contains(QByteArray::fromStdString("active_file=" + outer)));
		}
		QVERIFY2(!markerBytes().contains("active_file"), "no stale plug-in may outlive its scope");
		QVERIFY(markerBytes().size() <= static_cast<int>(kMaxMarkerBytes));

		// An engine-shipped module is never recorded: no cost, no false suspect.
		QTemporaryDir own;
		QVERIFY(own.isValid());
		const QByteArray saved = qgetenv("LMMS_PLUGIN_DIR");
		qputenv("LMMS_PLUGIN_DIR", own.path().toLocal8Bit());
		{
			ActivePluginScope s("scan", "", own.path().toStdString() + "/libshipped.so", "lmms-module");
			QVERIFY(!markerBytes().contains("active_file"));
		}
		if (saved.isNull()) { qunsetenv("LMMS_PLUGIN_DIR"); } else { qputenv("LMMS_PLUGIN_DIR", saved); }

		// A marker that names no plug-in leaves no suspect.
		endSession();
		QVERIFY(install(dir.path().toStdString()));
		beginSession();
		endSession();
		QVERIFY(install(dir.path().toStdString()));
		beginSession();
		QVERIFY(!crashSuspect().present);
		endSession();
	}

	// -----------------------------------------------------------------------
	// 4. The acknowledgement: "the NEXT launch is the normal one", consumed by it
	//    so a second crash cannot be masked by the first decision.
	// -----------------------------------------------------------------------
	void normalSessionCannotAcknowledgeAFutureCrash()
	{
		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		QVERIFY(install(dir.path().toStdString()));

		beginSession();
		QVERIFY(!safeStartActive());
		acknowledge();

		// The current marker now represents a crash. An acknowledgement made in
		// this ordinary session must not hide it from the next launch.
		beginSession();
		QVERIFY2(safeStartActive(),
			"a normal session cannot acknowledge a crash offer it did not receive");
		endSession();
	}

	// The same rule on the surface the user actually calls: the offer is made
	// in a safe session and nowhere else (safestart.get_state's `offer` block
	// and the stderr line main() prints are both gated on safeStartActive()),
	// so accepting it in an ordinary session must be REFUSED - and must leave
	// no file behind, because the next launch would consume that file and skip
	// the safe start its crash marker asks for.
	void theAcknowledgeCommandRefusesOutsideASafeStart()
	{
		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		QVERIFY(install(dir.path().toStdString()));

		beginSession();
		QVERIFY(!safeStartActive());

		const lmms::ControlResult reply = lmms::control::safeStartHandleAcknowledge();
		QVERIFY2(!reply.ok, "the command must refuse when there is no offer to accept");
		QVERIFY2(reply.errorKind == lmms::ControlErrorKind::NotFound,
			"the refusal must be typed as 'not found': there is no offer, not a busy file");
		QVERIFY2(!reply.errorMessage.isEmpty(), "a refusal must say why it refused");
		QVERIFY2(!acknowledged(), "a refused acknowledgement must not leave a file behind");

		// The crash this session would leave behind is still honoured by the next
		// launch: nothing was written that could hide it.
		beginSession();
		QVERIFY2(safeStartActive(),
			"the next launch after a crash must start safe, whatever was called in between");
		endSession();
	}

	// A failed acknowledgement WRITE must be reported, not assumed. The engine
	// operation returns the write's own result and the command reads the file it
	// claims to have written back, because "something is at that path" is not
	// "the regular file this module wrote": a directory occupying the
	// acknowledgement's name blocks the write, and the NEXT launch cannot
	// consume it either - so a caller told the offer was accepted would go on
	// believing the next launch is normal when it is not. The sibling writer
	// crash.acknowledge_report reads its sentinel back the same way
	// (src/core/ControlCommandsCrash.cpp, isOfferedMarker).
	void theAcknowledgeCommandReportsAFailedWrite()
	{
		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		QVERIFY(install(dir.path().toStdString()));
		QVERIFY2(plantCrashedMarker(), "could not plant the marker a crashed run leaves");
		beginSession();
		QVERIFY2(safeStartActive(), "a marker behind the session must make it a safe start");

		// The name the acknowledgement is written to is occupied by a DIRECTORY:
		// the write cannot happen, and QFileInfo::exists() answers true for a
		// directory, so a read-back that only asks "is something there" cannot
		// tell that apart from the file this module wrote.
		QVERIFY2(QDir().mkpath(QString::fromStdString(acknowledgedPath())),
			"could not occupy the acknowledgement's name with a directory");

		const lmms::ControlResult reply = lmms::control::safeStartHandleAcknowledge();
		QVERIFY2(!reply.ok, "a failed acknowledgement write was reported as an accepted offer");
		QVERIFY2(reply.errorKind == lmms::ControlErrorKind::Busy,
			qPrintable(QStringLiteral("the refusal must be typed 'busy': %1").arg(reply.errorMessage)));

		// What the reply claims, proved on the launch it is a claim about: nothing
		// was consumed, so it still starts safe.
		beginSession();
		QVERIFY2(safeStartActive(),
			"the next launch must still start safe when the acknowledgement could not be written");
		endSession();
	}

	void acknowledgeMakesTheNextLaunchNormal()
	{
		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		QVERIFY(install(dir.path().toStdString()));

		// A marker left by a previous run, written the way a crashed session would
		// have (the cases above prove that path for real; this needs the state).
		{
			QFile marker(QString::fromStdString(markerPath()));
			QVERIFY(marker.open(QIODevice::WriteOnly | QIODevice::Truncate));
			marker.write("Zene Studio safe-start marker v1\npid=4242\ntime_unix=1700000000\n"
				"safe_start_runs=0\nproject=/tmp/a crashed session.mmp\n");
		}

		beginSession();
		QVERIFY(safeStartActive());
		QCOMPARE(lastSession().processId, 4242ULL);
		QCOMPARE(QString::fromStdString(lastSession().projectPath),
			QStringLiteral("/tmp/a crashed session.mmp"));

		// The offer is accepted.
		acknowledge();
		QVERIFY2(acknowledged(), "accepting the offer must write the acknowledgement");
		QVERIFY2(markerExists(), "accepting the offer must NOT delete the marker");
		QVERIFY2(safeStartActive(), "the CURRENT session is still the safe one");

		// The NEXT launch consumes it and is a normal one - and it does so even
		// though the marker of this session is still there after its abnormal
		// exit, because the definition of a safe start is "a marker and no
		// acknowledgement".
		beginSession();
		QVERIFY2(!acknowledged(),
			"the acknowledgement must be CONSUMED by the launch it was written for");
		QVERIFY2(!safeStartActive(), "the acknowledged launch must be a normal one");
		QVERIFY2(!shouldSkipPluginInstance("totallythirdparty", ThirdPartyPath),
			"a normal launch must not skip third-party plugin instances");
		// A crash of that normal launch is still a crash: the marker stays.
		QVERIFY(markerExists());
		beginSession();
		QVERIFY2(safeStartActive(),
			"the consumed acknowledgement must not mask a later crash");

		// clear() is the "the cause is fixed" verb.
		clear();
		QVERIFY(!markerExists());
		QVERIFY(!acknowledged());
		QVERIFY(!safeStartActive());
	}

	// -----------------------------------------------------------------------
	// 4b. A FAILED CONSUMPTION IS NOT A CONSUMPTION. An acknowledgement that
	//     cannot be unlinked stays on disk, where every later launch reads it
	//     again - so treating the decision as taken would mask the crash it was
	//     meant to answer, and every crash after it (cluster 5298). The launch
	//     that cannot consume it runs SAFE, the reading this module takes
	//     everywhere else, and the launches after it keep starting safe until
	//     the file is really gone.
	// -----------------------------------------------------------------------
	void acknowledgementThatCannotBeRemovedDoesNotMaskLaterCrashes()
	{
		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		QVERIFY(install(dir.path().toStdString()));

		// A marker left by a crashed run, planted the way the cases above do.
		{
			QFile marker(QString::fromStdString(markerPath()));
			QVERIFY(marker.open(QIODevice::WriteOnly | QIODevice::Truncate));
			marker.write("Zene Studio safe-start marker v1\npid=4248\ntime_unix=1700000003\n");
		}
		const QString acknowledgedFile = QString::fromStdString(acknowledgedPath());

		// The safe session that accepts the offer.
		beginSession();
		QVERIFY2(safeStartActive(), "the precondition broke: this launch is not the safe one");
		acknowledge();
		QVERIFY2(acknowledged(), "the precondition broke: the offer was not accepted");

		// The acknowledgement cannot be unlinked: a NON-EMPTY DIRECTORY sits at
		// its path, which unlink() (EISDIR) cannot remove and rmdir() refuses
		// (ENOTEMPTY). That failure is the same for every uid and on every
		// platform, unlike a read-only parent directory, whose unlink root is
		// still allowed to perform.
		QVERIFY(QFile::remove(acknowledgedFile));
		QVERIFY(QDir().mkpath(acknowledgedFile + QStringLiteral("/blocker")));
		QVERIFY2(QFileInfo(acknowledgedFile).isDir(),
			"the precondition broke: the obstruction is not a directory");
		QVERIFY2(!QFile::remove(acknowledgedFile),
			"the precondition broke: this uid CAN remove a non-empty directory");

		// THE ACKNOWLEDGED LAUNCH. It could not consume the decision, so it must
		// not act as if it had.
		beginSession();
		QVERIFY2(safeStartActive(),
			"an acknowledgement that could not be removed must not suppress the safe start");
		QVERIFY2(acknowledged(), "the file that could not be removed is still on disk");
		QVERIFY2(shouldSkipPluginInstance("totallythirdparty", ThirdPartyPath),
			"a launch that could not consume the acknowledgement must skip third-party plugins");

		// The launch above crashed: its marker is on disk, and so is the
		// acknowledgement that was never consumed. Every launch after it must
		// still start safe - this masking is what the finding describes.
		for (int launch = 0; launch < 2; ++launch)
		{
			beginSession();
			QVERIFY2(safeStartActive(),
				"an unconsumed acknowledgement must not mask the crash of a later launch");
		}

		// The obstruction goes away and the machine behaves exactly as it did: a
		// safe session may still accept the offer, and the next launch consumes it.
		QVERIFY2(QDir(acknowledgedFile).removeRecursively(),
			"the obstruction must be removable for the recovery half to mean anything");
		acknowledge();
		QVERIFY2(acknowledged(), "the acknowledgement must be writable again");
		beginSession();
		QVERIFY2(!acknowledged(), "a removable acknowledgement is CONSUMED by its launch");
		QVERIFY2(!safeStartActive(), "the acknowledged launch must be a normal one");
		endSession();
		QVERIFY(!markerExists());
		QVERIFY(!acknowledged());

		// The narrower rule must not become a wider one: an unremovable
		// acknowledgement with no marker behind it is not a crash, so it makes no
		// safe start - the marker is still the signal.
		QVERIFY(QDir().mkpath(acknowledgedFile + QStringLiteral("/blocker")));
		beginSession();
		QVERIFY2(!safeStartActive(),
			"no marker was behind it: an unconsumed acknowledgement alone is not a safe start");
		endSession();
		QVERIFY(QDir(acknowledgedFile).removeRecursively());
		QVERIFY2(QDir(dir.path()).entryList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot).isEmpty(),
			"the session left a file of its own behind");
	}

	// -----------------------------------------------------------------------
	// 5. THE PREDICATE'S CLASSIFICATION. "Third-party" is a definition, so it is
	//    asserted: a file under a directory this build ships from is NOT
	//    third-party (LMMS_PLUGIN_DIR is how the build tree names one), anything
	//    else is, and an empty path is not (a missing plugin is not this feature's
	//    business).
	// -----------------------------------------------------------------------
	void thePredicateOnlySkipsThirdPartyFiles()
	{
		QTemporaryDir ownDirectory;   // stands in for the packager's plugin directory
		QVERIFY2(ownDirectory.isValid(), "could not create a temporary own-plugin directory");
		const std::string own = ownDirectory.path().toStdString();

		// The environment override the product honours, as the build tree uses it.
		const QByteArray saved = qgetenv("LMMS_PLUGIN_DIR");
		qputenv("LMMS_PLUGIN_DIR", QByteArray::fromStdString(own));
		const std::vector<std::string> ownDirectories = ownPluginDirectories();
		const bool known = std::find(ownDirectories.begin(), ownDirectories.end(), own)
			!= ownDirectories.end();
		QVERIFY2(known, "LMMS_PLUGIN_DIR must be one of the directories treated as this build's own");

		QVERIFY2(!isThirdPartyPluginFile(own + "/libtripleoscillator.so"),
			"a module this build ships is not third-party");
		QVERIFY2(isThirdPartyPluginFile(ThirdPartyPath),
			"a module outside every directory this build ships is third-party");
		QVERIFY2(!isThirdPartyPluginFile(""),
			"an empty path is not third-party: a plugin that resolved to no file at all is the "
			"missing-plugin case Plugin::instantiate already handles");
		// The component-wise rule: a SIBLING whose name merely starts with the own
		// directory's name is not inside it ("/a/lib" does not own
		// "/a/lib-sibling/x.so"), which a bare startsWith() would get wrong.
		QVERIFY2(isThirdPartyPluginFile(own + "-sibling/libtripleoscillator.so"),
			"a sibling directory with a shared name prefix is not inside an own directory");
		// And a file in a SUBdirectory of an own directory IS under it: "A plugin
		// file under one of these is a file this build ships" - the rule the
		// predicate is built on, a directory rule not a file list. (The factory's
		// discovery scan is flat - PluginFactory.cpp reads each search path with
		// QDir::entryInfoList - so the tree rule is the absence's only meaning.)
		QVERIFY2(!isThirdPartyPluginFile(own + "/subdir/libtripleoscillator.so"),
			"a module under an own plugin directory is a file this build ships");

		if (saved.isEmpty()) { qunsetenv("LMMS_PLUGIN_DIR"); }
		else { qputenv("LMMS_PLUGIN_DIR", saved); }
	}

	// -----------------------------------------------------------------------
	// 6. The session-scoped switch - the ONLY cause of a skip in this state.
	// -----------------------------------------------------------------------
	void setSkipTurnsThePredicateOffForThisSession()
	{
		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		QVERIFY(install(dir.path().toStdString()));
		{
			QFile marker(QString::fromStdString(markerPath()));
			QVERIFY(marker.open(QIODevice::WriteOnly | QIODevice::Truncate));
			marker.write("Zene Studio safe-start marker v1\npid=4244\n");
		}
		beginSession();
		QVERIFY(safeStartActive());
		QVERIFY2(skipEnabled(), "the skip is armed by the session, not by the caller");
		QVERIFY(shouldSkipPluginInstance("totallythirdparty", ThirdPartyPath));

		setSkipEnabled(false);
		QVERIFY(!skipEnabled());
		QVERIFY2(!shouldSkipPluginInstance("totallythirdparty", ThirdPartyPath),
			"with the session switch off, nothing is skipped");
		QVERIFY2(safeStartActive(), "the switch does not end the safe-start state, it lifts one half of it");
		QVERIFY(markerExists());

		// A new session re-arms it: the switch is session-scoped.
		beginSession();
		QVERIFY(skipEnabled());
		QVERIFY(shouldSkipPluginInstance("totallythirdparty", ThirdPartyPath));
		endSession();
	}

	// -----------------------------------------------------------------------
	// 7. Bounds: the marker cannot be grown past its cap by anything.
	// -----------------------------------------------------------------------
	void boundsTheMarkerCannotExceedItsCap()
	{
		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		QVERIFY(install(dir.path().toStdString()));

		// A marker written by something else, with an absurd project path: the reader
		// must bound it too, and this session's own marker must stay inside the cap.
		{
			QFile marker(QString::fromStdString(markerPath()));
			QVERIFY(marker.open(QIODevice::WriteOnly | QIODevice::Truncate));
			marker.write("Zene Studio safe-start marker v1\npid=1\nproject=");
			marker.write(QByteArray(8192, 'A'));
			marker.write("\n");
		}

		beginSession();
		QVERIFY(safeStartActive());
		const QFileInfo written(QString::fromStdString(markerPath()));
		QVERIFY(written.exists());
		QVERIFY2(static_cast<unsigned long>(written.size()) <= kMaxMarkerBytes,
			"the marker exceeded kMaxMarkerBytes");
		QVERIFY2(lastSession().projectPath.size() <= kMaxProjectPathBytes,
			"the project hint exceeded kMaxProjectPathBytes");
		endSession();
	}

	// -----------------------------------------------------------------------
	// 7b. A COUNT AT THE FIELD'S MAXIMUM SATURATES; IT NEVER WRAPS.
	//     `safe_start_runs` is read from a file THIS build may not have written
	//     (an older build, a packager's wrapper, a hand-edited marker), so the
	//     field really does hold any 64-bit value. The increment was a plain
	//     `previous + 1` on `unsigned long long`: a marker carrying the field's
	//     maximum made this session's count wrap to zero, and zero is the
	//     documented spelling of "this session did NOT start safe" while
	//     safeStartActive() said it did (cluster 3498-port).
	// -----------------------------------------------------------------------
	void aCountAtTheFieldsMaximumSaturatesInsteadOfWrappingToZero()
	{
		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		QVERIFY(install(dir.path().toStdString()));

		// The ordinary path is untouched: yesterday's count plus one, written
		// into this session's marker for the next launch to read.
		QVERIFY(plantMarker("Zene Studio safe-start marker v1\npid=5001\ntime_unix=1700000010\n"
			"safe_start_runs=41\n"));
		beginSession();
		QVERIFY2(safeStartActive(), "a marker behind the session must make it a safe start");
		QCOMPARE(lastSession().safeStartRuns, 41ULL);
		QCOMPARE(safeStartRunCount(), 42ULL);
		QVERIFY2(markerContents().contains(QStringLiteral("safe_start_runs=42\n")),
			"the marker this session writes must carry the count the next launch reads");

		// The failure path stays tolerant: a count that does not parse leaves the
		// field at its default and the session still starts safe. Saturation must
		// not turn the module's tolerant reader into a refusing one.
		QVERIFY(plantMarker("Zene Studio safe-start marker v1\npid=5002\ntime_unix=1700000011\n"
			"safe_start_runs=18446744073709551616\n"));
		beginSession();
		QVERIFY(safeStartActive());
		QCOMPARE(lastSession().safeStartRuns, 0ULL);
		QCOMPARE(safeStartRunCount(), 1ULL);

		// THE BOUNDARY: the field's own maximum, exactly as the finding plants it.
		QVERIFY(plantMarker("Zene Studio safe-start marker v1\npid=5003\ntime_unix=1700000012\n"
			"safe_start_runs=18446744073709551615\n"));
		beginSession();
		QVERIFY(safeStartActive());
		QCOMPARE(lastSession().safeStartRuns, std::numeric_limits<unsigned long long>::max());
		QVERIFY2(safeStartRunCount() != 0,
			"the count wrapped to zero - the documented spelling of 'this session did not start "
			"safe' - although this session did start safe");
		QCOMPARE(safeStartRunCount(), MaxSafeStartRuns);
		// The only consumer publishes the count as a signed 64-bit JSON number, so
		// the count must still read as a positive number there.
		const lmms::ControlResult state = lmms::control::safeStartHandleGetState();
		QVERIFY2(state.ok, qPrintable(state.errorMessage));
		QVERIFY2(state.result.value(QStringLiteral("safe_start_runs")).toDouble() > 0.0,
			"safestart.get_state must not report a zero or negative count for a session that "
			"started safe");

		// Reconfiguration: the next launch reads the ceiling back from the marker
		// this one wrote, and stays there - saturation is stable, it does not drift.
		beginSession();
		QVERIFY(safeStartActive());
		QCOMPARE(lastSession().safeStartRuns, MaxSafeStartRuns);
		QCOMPARE(safeStartRunCount(), MaxSafeStartRuns);

		// A clean exit still resets the count: the reset is not part of this fix.
		endSession();
		QCOMPARE(safeStartRunCount(), 0ULL);
	}

	// -----------------------------------------------------------------------
	// 8. THE COMMAND'S REPORT IS CHECKED AGAINST THE DISK, NOT AGAINST THE CALL
	//    IT MADE. The engine operation used to ignore both QFile::remove results
	//    and lift safe-start mode regardless, so a marker that could not be
	//    unlinked stayed on disk while the reply said `cleared: true` (cluster
	//    4879 for the report, cluster new-p17-156 for the engine half, case 8b).
	// -----------------------------------------------------------------------
#ifndef Q_OS_WIN
	void clearRefusesWhenTheMarkerCannotActuallyBeRemoved()
	{
		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		QVERIFY(install(dir.path().toStdString()));

		// A marker left by a crashed run, planted the way test 4 plants one: the
		// session starts SAFE, so the acknowledgement below is written by the
		// offer it was offered. An acknowledgement is only ever written in a safe
		// session - an ordinary session has no offer to accept.
		{
			QFile marker(QString::fromStdString(markerPath()));
			QVERIFY(marker.open(QIODevice::WriteOnly | QIODevice::Truncate));
			marker.write("Zene Studio safe-start marker v1\npid=4247\ntime_unix=1700000002\n");
		}

		beginSession();
		QVERIFY(markerExists());
		QVERIFY2(safeStartActive(), "a marker behind the session must make it a safe start");
		acknowledge();
		QVERIFY(acknowledged());

		// A read-only working directory: unlink of a file inside it cannot
		// succeed for a non-privileged uid, so the handler's engine operation
		// runs for real and removes nothing.
		QFile probe(dir.filePath(QStringLiteral("probe")));
		QVERIFY(probe.open(QIODevice::WriteOnly));
		probe.close();

		const QFile::Permissions writable = QFile::permissions(dir.path());
		QVERIFY(QFile::setPermissions(dir.path(),
			QFile::ReadOwner | QFile::ReadGroup | QFile::ReadOther |
				QFile::ExeOwner | QFile::ExeGroup | QFile::ExeOther));
		if (QFile::remove(probe.fileName()))
		{
			// This uid can unlink from a directory it cannot write (root): the
			// condition cannot be produced here, so the case says so instead of
			// asserting a failure the machine is incapable of showing.
			QFile::setPermissions(dir.path(), writable);
			QSKIP("this uid ignores directory write permissions; the failure cannot be produced");
		}

		const lmms::ControlResult reply = lmms::control::safeStartHandleClear();
		// Whatever the reply says, the files are still there - so a `cleared:
		// true` in it would be a lie a caller acts on.
		QVERIFY2(markerExists(), "the precondition broke: the marker was removed after all");
		QVERIFY2(acknowledged(), "the precondition broke: the acknowledgement was removed after all");
		QVERIFY2(!reply.ok, "safestart.clear reported success although neither file was removed");
		QVERIFY2(!reply.errorMessage.isEmpty(), "a refusal must name what is still on disk");

		QVERIFY(QFile::setPermissions(dir.path(), writable));
		endSession();
		QVERIFY(!markerExists());
		QVERIFY(!acknowledged());
	}
#endif

	// -----------------------------------------------------------------------
	// 8b. A CLEAR THAT CANNOT REMOVE THE MARKER CHANGES NOTHING. clear() is the
	//     "the cause is known and fixed" verb, and what it claims is "the next
	//     launch is a normal one". When the marker cannot be unlinked it must
	//     leave the decision it could not lift alone: the marker on disk is still
	//     the crash signal the NEXT launch reads, so THIS session stays the safe
	//     one instead of loading the third-party instances that killed the last
	//     one - and the session switch keeps the value the operator gave it
	//     (cluster new-p17-156).
	// -----------------------------------------------------------------------
	void clearThatCannotRemoveTheMarkerChangesNothing()
	{
		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		QVERIFY(install(dir.path().toStdString()));

		// A marker left by a crashed run, planted the way test 4 plants one.
		{
			QFile marker(QString::fromStdString(markerPath()));
			QVERIFY(marker.open(QIODevice::WriteOnly | QIODevice::Truncate));
			marker.write("Zene Studio safe-start marker v1\npid=4251\ntime_unix=1700000004\n");
		}

		beginSession();
		QVERIFY2(safeStartActive(), "the precondition broke: this launch is not the safe one");
		QVERIFY2(shouldSkipPluginInstance("totallythirdparty", ThirdPartyPath),
			"the precondition broke: the safe session does not skip third-party instances");

		// The marker cannot be unlinked: a NON-EMPTY DIRECTORY sits at its path,
		// which unlink() (EISDIR) cannot remove and rmdir() refuses (ENOTEMPTY).
		// That failure is the same for every uid and on every platform, unlike a
		// read-only parent directory, whose unlink root may still perform.
		const QString markerFile = QString::fromStdString(markerPath());
		QVERIFY(QFile::remove(markerFile));
		QVERIFY(QDir().mkpath(markerFile + QStringLiteral("/blocker")));
		QVERIFY2(QFileInfo(markerFile).isDir(),
			"the precondition broke: the obstruction is not a directory");
		QVERIFY2(!QFile::remove(markerFile),
			"the precondition broke: this uid CAN remove a non-empty directory");

		clear();

		// The removal did not happen, so no part of the decision may have moved:
		// the marker is still the signal, this session is still the safe one, and
		// third-party instances are still skipped.
		QVERIFY2(markerExists(), "the marker that could not be removed is still on disk");
		QVERIFY2(safeStartActive(),
			"a clear that removed nothing must not leave safe-start mode in this session");
		QVERIFY2(skipEnabled(), "a clear that removed nothing must not re-arm the session switch");
		QVERIFY2(shouldSkipPluginInstance("totallythirdparty", ThirdPartyPath),
			"a clear that removed nothing must not start loading third-party plugin instances");

		// The switch is the operator's, and a failed call has earned no right to
		// turn it back on: this is state the clear did not change.
		setSkipEnabled(false);
		clear();
		QVERIFY2(safeStartActive(),
			"a repeated clear that removes nothing must not lift the decision either");
		QVERIFY2(!skipEnabled(),
			"a clear that removed nothing must not re-arm a switch the operator turned off");

		// The obstruction goes away and the verb behaves exactly as it did: the
		// marker goes, and this session leaves safe-start mode.
		QVERIFY2(QDir(markerFile).removeRecursively(), "the obstruction must be removable");
		clear();
		QVERIFY2(!markerExists(), "a clear that can unlink the marker removes it");
		QVERIFY2(!acknowledged(), "a clear that can unlink the marker leaves no acknowledgement");
		QVERIFY2(!safeStartActive(), "a clear that removed the marker leaves safe-start mode");
		QVERIFY2(skipEnabled(), "a clear that succeeded re-arms the session switch");

		endSession();
		QVERIFY2(QDir(dir.path()).entryList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot).isEmpty(),
			"the session left a file of its own behind");
	}

	// 8. THE STATUS QUESTION. previousRunExitedCleanly() is about the session
	//    BEFORE this one, so beginSession() must not turn THIS session's own
	//    marker into "the previous run crashed": a clean predecessor stays
	//    clean for the whole session. Before beginSession() the disk marker
	//    still IS the predecessor's, and that half must not move either.
	// -----------------------------------------------------------------------
	void previousRunStatusSurvivesThisSessionsMarker()
	{
		// A predecessor that died: before beginSession() the marker on disk is
		// the previous run's, and the answer is "not clean" from the disk.
		QTemporaryDir crashedDir;
		QVERIFY2(crashedDir.isValid(), "could not create a temporary working directory");
		QVERIFY(install(crashedDir.path().toStdString()));
		{
			QFile marker(QString::fromStdString(markerPath()));
			QVERIFY(marker.open(QIODevice::WriteOnly | QIODevice::Truncate));
			// A marker left by a crashed run, planted the way test 4 plants one.
			// The marker's PRESENCE is the signal; its content is the diagnostic.
			marker.write("Zene Studio safe-start marker v1\npid=4245\ntime_unix=1700000000\n");
		}
		// Before beginSession() the disk marker IS the previous run's: the disk
		// answers, and that half of the documented contract must not move.
		QVERIFY2(!previousRunExitedCleanly(),
			"before beginSession() a marker on disk means the previous run did not exit cleanly");
		beginSession();
		QVERIFY2(!previousRunExitedCleanly(),
			"the launch after a crash must report the previous run as unclean");
		QVERIFY(safeStartActive());
		endSession();

		// A clean predecessor: beginSession() rewrites the marker with THIS
		// session's, and the status must still say the previous run exited
		// cleanly - for the whole session, not just before the marker is written.
		QTemporaryDir cleanDir;
		QVERIFY2(cleanDir.isValid(), "could not create a temporary working directory");
		QVERIFY(install(cleanDir.path().toStdString()));
		beginSession();
		QVERIFY2(markerExists(), "beginSession() writes this session's marker");
		QVERIFY2(!safeStartActive(), "no marker was behind it: not a safe start");
		QVERIFY2(previousRunExitedCleanly(),
			"the previous run exited cleanly; this session's own marker must not change that");
		endSession();
		QVERIFY2(previousRunExitedCleanly(), "a clean exit leaves the status clean");
	}

	// -----------------------------------------------------------------------
	// 9. THE STATUS SNAPSHOT IS LATCHED. clear() lifts safe-start state for
	//    THIS session; it must not rewrite the history of the run that just
	//    ended. After a crashed predecessor, clearing safe-start mid-session
	//    still reports the previous run as unclean, for as long as the session
	//    lives: the marker found at beginSession() is a fact, not a switch.
	// -----------------------------------------------------------------------
	void clearingSafeStartDoesNotRewritePreviousRunHistory()
	{
		// A predecessor that died, planted the way test 4 plants one.
		QTemporaryDir crashedDir;
		QVERIFY2(crashedDir.isValid(), "could not create a temporary working directory");
		QVERIFY(install(crashedDir.path().toStdString()));
		{
			QFile marker(QString::fromStdString(markerPath()));
			QVERIFY(marker.open(QIODevice::WriteOnly | QIODevice::Truncate));
			marker.write("Zene Studio safe-start marker v1\npid=4245\ntime_unix=1700000000\n");
		}
		beginSession();
		QVERIFY2(!previousRunExitedCleanly(),
			"the launch after a crash must report the previous run as unclean");
		QVERIFY(safeStartActive());

		// "The cause is known and fixed": safe-start is lifted for THIS session...
		clear();
		QVERIFY2(!safeStartActive(), "clear() leaves safe-start mode in this session");
		QVERIFY2(!markerExists(), "clear() unlinks the marker for the next launch");
		// ... but the previous run's history is a fact, not a switch: the status
		// must keep reporting the marker found at beginSession() all session.
		QVERIFY2(!previousRunExitedCleanly(),
			"clearing safe-start mid-session must not rewrite the previous run's history");
	}

	// -----------------------------------------------------------------------
	// 10. A FAILED install() must not leave the previous session's snapshot
	//     answering. The session lifecycle state resets at the START of
	//     install(), so even a failed install puts the module back to "nothing
	//     has begun": the disk answers the previous-run question again, and
	//     with no working directory there is no marker anywhere.
	// -----------------------------------------------------------------------
	void failedInstallLeavesNoStaleSessionSnapshot()
	{
		// A crashed predecessor, a session begun over it...
		QTemporaryDir crashedDir;
		QVERIFY2(crashedDir.isValid(), "could not create a temporary working directory");
		QVERIFY(install(crashedDir.path().toStdString()));
		{
			QFile marker(QString::fromStdString(markerPath()));
			QVERIFY(marker.open(QIODevice::WriteOnly | QIODevice::Truncate));
			marker.write("Zene Studio safe-start marker v1\npid=4246\ntime_unix=1700000000\n");
		}
		beginSession();
		QVERIFY2(!previousRunExitedCleanly(), "the session over the crash reports the crash");
		QVERIFY2(sessionBegunForTests(), "precondition: this session has begun over the crashed marker");

		// ... then an install that FAILS: the module owns no working directory,
		// so no session snapshot may survive it - the disk answers again, and
		// there is no marker anywhere.
		QVERIFY2(!install(crashedDir.path().toStdString() + "/definitely-not-a-directory"),
			"install() into a path that does not exist must fail");
		QVERIFY2(!isInstalled(), "a failed install leaves the module uninstalled");
		// The session context itself is gone. install() resets it on BOTH of its
		// outcomes (src/core/SafeStart.cpp:307-321), and this is the assertion
		// that detects the failed half: a successful install resets the same flag,
		// and previousRunExitedCleanly() answers false while uninstalled for the
		// install() contract anyway, so neither can show it. The flag is read
		// through the module's test seam (sessionBegunForTests) for exactly that
		// reason. Without this reset the session that no longer exists keeps
		// answering as the current one (cluster 4398).
		QVERIFY2(!sessionBegunForTests(),
			"a failed install must drop the previous session's context, or the session that no longer exists answers");
		// Not installed is not the same question as "the disk is clean": with no
		// working directory there is no marker to read, so the module reports the
		// SAFE reading (include/SafeStart.h: every predicate below install() is
		// false when it fails).
		QVERIFY2(!previousRunExitedCleanly(),
			"with no working directory there is no marker to read, so the previous run is not reported clean");
		QTemporaryDir cleanDir;
		QVERIFY2(cleanDir.isValid(), "could not create a temporary working directory");
		QVERIFY2(install(cleanDir.path().toStdString()), "a fresh install into an existing directory must succeed");
		QVERIFY2(!markerExists(), "the directory a fresh install points at holds no marker");
		QVERIFY2(previousRunExitedCleanly(),
			"a fresh install into an untouched directory answers from THAT directory's disk");
	}

	// -----------------------------------------------------------------------
	// 11. NOT INSTALLED AT ALL. There is no marker location, so the module has
	//     nothing to read; include/SafeStart.h promises that a failed install()
	//     leaves "every predicate below" false, and the module's failure rule
	//     reads a marker it cannot check as the SAFE reading ("the previous run
	//     did not exit cleanly"). Reporting "clean" here was a false all-clear
	//     with no file behind it (cluster new-p9-397).
	// -----------------------------------------------------------------------
	void uninstalledModuleDoesNotReportThePreviousRunClean()
	{
		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");

		// The route the finding names: install() with a nonexistent directory.
		QVERIFY2(!install(dir.path().toStdString() + "/definitely-not-a-directory"),
			"install() into a path that does not exist must fail");
		QVERIFY2(!isInstalled(), "a failed install leaves the module uninstalled");
		QVERIFY2(markerPath().empty(), "an uninstalled module has no marker location to check");
		QVERIFY2(!markerExists(), "an uninstalled module cannot see a marker");
		QVERIFY2(!previousRunExitedCleanly(),
			"an empty marker path is not a clean previous run: the answer must be the safe reading");

		// The other route into the same state: an empty working directory. The
		// answer must not depend on which failed install produced it.
		QVERIFY2(!install(std::string()), "install() with an empty directory must fail");
		QVERIFY2(!isInstalled(), "an empty directory leaves the module uninstalled");
		QVERIFY2(!previousRunExitedCleanly(),
			"an uninstalled module must not report the previous run as clean");
	}

	// -----------------------------------------------------------------------
	// 11. AN UNREADABLE MARKER IS STILL A MARKER (cluster 5297). The marker's
	//     PRESENCE is the signal and its content is only the diagnostic, so a
	//     marker that is on disk and cannot be opened must NOT be read as "the
	//     previous run exited cleanly": that reading is the one failure mode the
	//     whole feature exists to prevent (include/SafeStart.h, SessionRecord).
	//     The unreadable state is produced by UnreadableMarker, which uses the
	//     fixture each platform can really produce (POSIX permissions, a
	//     deny-share handle on Windows) and asserts it took effect.
	// -----------------------------------------------------------------------
	void anUnreadableMarkerStillMakesTheSessionSafe()
	{
		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		QVERIFY(install(dir.path().toStdString()));
		const QString path = QString::fromStdString(markerPath());
		QVERIFY2(plantCrashedMarker(path), "could not plant a crashed run's marker");
		{
			const UnreadableMarker unreadable(path);
			QVERIFY2(unreadable.isUnreadable(),
				"the fixture could not put the marker out of reach of a read on this platform");

			beginSession();

			QVERIFY2(lastSession().present,
				"the marker is on disk, so its record is real even when its content cannot be read");
			QVERIFY2(safeStartActive(),
				"an unreadable marker must not be read as 'the previous run exited cleanly'");
			QVERIFY2(!previousRunExitedCleanly(),
				"the launch after a crash must report the previous run as unclean, readable or not");
			QCOMPARE(safeStartRunCount(), 1ULL);
		}

		// The degraded reading is not sticky: a clean exit still clears the
		// state, so the next launch is a normal one. The fixture is lifted by
		// now, so the unlink succeeds on every platform.
		endSession();
		QVERIFY2(previousRunExitedCleanly(), "a clean exit clears the marker, unreadable or not");
	}

	// -----------------------------------------------------------------------
	// 12. The same contract without depending on the uid: with a NON-EMPTY
	//     DIRECTORY in the marker's place the object exists and cannot be
	//     opened for reading on every platform this build supports (a
	//     privileged uid does not bypass EISDIR), so a context that ignores
	//     permissions still exercises "exists, unopenable".
	// -----------------------------------------------------------------------
	void anUnopenableMarkerStillMakesTheSessionSafe()
	{
		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		QVERIFY(install(dir.path().toStdString()));
		const QString path = QString::fromStdString(markerPath());
		QVERIFY2(QDir().mkpath(path + QStringLiteral("/occupied")),
			"could not plant an unopenable object at the marker's path");
		QVERIFY2(!opensForReading(path),
			"the precondition broke: a directory at the marker's path opened for reading");

		beginSession();

		QVERIFY2(lastSession().present,
			"whatever is at the marker's path, its existence is what the module reads as a crash");
		QVERIFY2(safeStartActive(), "an unopenable marker must still make the session a safe start");
		QVERIFY2(!previousRunExitedCleanly(),
			"an unopenable marker must not be reported as a clean previous run");
	}

};

int main(int argc, char** argv)
{
#ifndef Q_OS_WIN
	// Child mode (kCrashChildArg): the crash slots re-exec this binary; never returns.
	if (argc == 4 && std::strcmp(argv[1], kCrashChildArg) == 0) { return runCrashChild(argv); }
#endif
	QCoreApplication app(argc, argv);
	app.setAttribute(Qt::AA_Use96Dpi, true);
	SafeStartTest tc;
	QTEST_SET_MAIN_SOURCE_PATH
	return QTest::qExec(&tc, argc, argv);
}
#include "SafeStartTest.moc"
