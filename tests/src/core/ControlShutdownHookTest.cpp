/*
 * ControlShutdownHookTest.cpp - CODE-8: a shutdown hook must survive its owner,
 *                               and must not outlive it.
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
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
 * THE CONTRACT UNDER TEST, in two halves that pull in opposite directions and
 * are both load-bearing:
 *
 *   it must SURVIVE   a hook registered while one registry instance existed
 *                     must still run if the shutdown path reaches a registry
 *                     that was re-created in the meantime. The registry is a
 *                     singleton that main() can destroy, and ControlSession's
 *                     last-resort guard calls
 *                     `ControlRegistry::instance()->runShutdownHooks()` on the
 *                     way out - an instance() call that BUILDS a new, empty
 *                     registry if the old one is gone. Hooks held in a member
 *                     died with the first instance, so the guard ran nothing and
 *                     the control socket was left behind on exactly the route
 *                     the hook exists for.
 *
 *   it must NOT OUTLIVE its owner
 *                     the socket hook is `[this]() { close(); }` - a raw
 *                     pointer into the ControlServer. A server destroyed before
 *                     the shutdown path ran left a call on freed memory behind.
 *                     Un-registering on destruction is what makes the hook's
 *                     lifetime the owner's lifetime; the socket file is still
 *                     removed, by close() in the same destructor.
 */

#include "ControlRegistry.h"
#include "ControlPipePath.h"

// BUG 15 (cluster 3118): the thread owner the Windows acceptor uses, so a body
// that returned on its own is joined before the next one replaces it. When the
// seam is not in the tree, the defect case below drives a plain std::thread over
// the same sequence instead, so its run reports the abort the bug is rather than
// stopping at a compile error.
//
// Included BEFORE the `private`->`public` seam below on purpose: ControlServer.h
// pulls it in on Windows, and this header brings <functional> and <thread> with
// it, which must not be preprocessed with `private` renamed.
#if __has_include("RestartableThread.h")
#	include "RestartableThread.h"
#	define LMMS_HAVE_RESTARTABLE_THREAD 1
#endif

// BUG 6 (cluster new-p21-105): the chunked pipe-write loop behind
// ControlServerWin32::writeAll is portable (include/NamedPipeWrite.h) because the
// Windows half of the control transport is inside `#if defined(Q_OS_WIN)` and this
// host compiles none of it. The case below calls THAT loop - the product's own code,
// with a writer that plays the pipe - so it runs the same assertions whether the
// zero-progress guard is in the tree or has been reversed out of it.
#include "NamedPipeWrite.h"

// The monotonic-deadline case reads the accepted client's stored deadline, which
// is private state. The same `#define private public` seam the collab invite
// tests use, undone right after this header.
#define private public
#include "ControlServer.h"
#undef private

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSemaphore>
#include <QSignalSpy>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#if defined(Q_OS_UNIX)
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#elif defined(Q_OS_WIN)
#include <windows.h>
#endif
#if defined(Q_OS_WIN)
#include <windows.h>

#include <string>
#endif

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

using namespace lmms;

namespace
{

struct ReadyStateReset
{
	~ReadyStateReset() { ControlRegistry::setReady(false); }
};

#if defined(Q_OS_UNIX)
struct TestSocket
{
	int fd = -1;
	~TestSocket() { if (fd >= 0) { ::close(fd); } }
};

struct ReplyDrain
{
	qint64 bytes = 0;
	bool closed = false;
	bool failed = false;
};

ReplyDrain drainReplyUntilClosedOrComplete(int fd, qint64 expectedBytes)
{
	ReplyDrain result;
	QElapsedTimer timeout;
	timeout.start();
	while (!result.closed && result.bytes < expectedBytes && timeout.elapsed() < 10000)
	{
		QCoreApplication::processEvents(QEventLoop::AllEvents, 1);
		char buffer[64 * 1024];
		const ssize_t count = ::recv(fd, buffer, sizeof(buffer), 0);
		if (count > 0) { result.bytes += count; }
		else if (count == 0) { result.closed = true; }
		else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
		{
			result.failed = true;
		}
	}
	return result;
}
#endif

#if defined(Q_OS_WIN)
struct TestPipe
{
	HANDLE handle = INVALID_HANDLE_VALUE;
	TestPipe() = default;
	explicit TestPipe(HANDLE value) : handle(value) {}
	TestPipe(const TestPipe&) = delete;
	TestPipe& operator=(const TestPipe&) = delete;
	TestPipe(TestPipe&& other) noexcept : handle(other.handle) { other.handle = INVALID_HANDLE_VALUE; }
	TestPipe& operator=(TestPipe&& other) noexcept
	{
		close();
		handle = other.handle;
		other.handle = INVALID_HANDLE_VALUE;
		return *this;
	}
	~TestPipe() { close(); }
	bool isValid() const { return handle != INVALID_HANDLE_VALUE; }
	void close()
	{
		if (isValid()) { CloseHandle(handle); handle = INVALID_HANDLE_VALUE; }
	}
};

TestPipe connectTestPipe(const QString& name, int timeoutMs)
{
	QElapsedTimer timer;
	timer.start();
	while (timer.elapsed() < timeoutMs)
	{
		HANDLE pipe = CreateFileW(reinterpret_cast<LPCWSTR>(name.utf16()),
			GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
		if (pipe != INVALID_HANDLE_VALUE) { return TestPipe(pipe); }
		const DWORD error = GetLastError();
		if (error == ERROR_PIPE_BUSY) { WaitNamedPipeW(reinterpret_cast<LPCWSTR>(name.utf16()), 50); }
		else if (error == ERROR_FILE_NOT_FOUND) { Sleep(10); }
		else { break; }
	}
	return TestPipe();
}

enum class PipeExchange { Replied, Closed, TimedOut, Failed };

bool isPipeClosedError(DWORD error)
{
	return error == ERROR_BROKEN_PIPE || error == ERROR_PIPE_NOT_CONNECTED;
}

PipeExchange pipeError(DWORD error)
{
	return isPipeClosedError(error) ? PipeExchange::Closed : PipeExchange::Failed;
}

PipeExchange readPipeResponse(TestPipe& pipe, QByteArray* response)
{
	QElapsedTimer timer;
	timer.start();
	while (timer.elapsed() < 5000)
	{
		QCoreApplication::processEvents(QEventLoop::AllEvents, 1);
		DWORD available = 0;
		if (!PeekNamedPipe(pipe.handle, nullptr, 0, nullptr, &available, nullptr))
		{
			return pipeError(GetLastError());
		}
		if (available == 0)
		{
			Sleep(1);
			continue;
		}
		char bytes[4096];
		DWORD count = 0;
		if (!ReadFile(pipe.handle, bytes, sizeof(bytes), &count, nullptr)) { return pipeError(GetLastError()); }
		response->append(bytes, static_cast<int>(count));
		if (response->contains('\n')) { return PipeExchange::Replied; }
	}
	return PipeExchange::TimedOut;
}

PipeExchange sendMalformedRequest(TestPipe& pipe, QByteArray* response)
{
	const QByteArray request = QByteArrayLiteral("{\n");
	DWORD written = 0;
	if (!WriteFile(pipe.handle, request.constData(), static_cast<DWORD>(request.size()), &written, nullptr))
	{
		return pipeError(GetLastError());
	}
	if (written != static_cast<DWORD>(request.size())) { return PipeExchange::Failed; }
	return readPipeResponse(pipe, response);
}
#endif

#if defined(Q_OS_WIN)
struct TestWinHandle
{
	HANDLE handle = INVALID_HANDLE_VALUE;
	~TestWinHandle()
	{
		if (handle != nullptr && handle != INVALID_HANDLE_VALUE) { CloseHandle(handle); }
	}
};

HANDLE connectToNamedPipe(const QString& path)
{
	const std::wstring nativePath = path.toStdWString();
	QElapsedTimer timeout;
	timeout.start();
	while (timeout.elapsed() < 5000)
	{
		const HANDLE pipe = CreateFileW(nativePath.c_str(), GENERIC_READ | GENERIC_WRITE, 0,
			nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
		if (pipe != INVALID_HANDLE_VALUE) { return pipe; }
		const DWORD error = GetLastError();
		if (error == ERROR_PIPE_BUSY) { WaitNamedPipeW(nativePath.c_str(), 100); }
		else if (error == ERROR_FILE_NOT_FOUND) { Sleep(10); }
		else { return INVALID_HANDLE_VALUE; }
	}
	return INVALID_HANDLE_VALUE;
}

bool writeIncompletePipeByte(HANDLE pipe, HANDLE event, DWORD* error)
{
	const char byte = '{';
	OVERLAPPED operation{};
	ResetEvent(event);
	operation.hEvent = event;
	DWORD written = 0;
	if (!WriteFile(pipe, &byte, 1, nullptr, &operation))
	{
		*error = GetLastError();
		if (*error != ERROR_IO_PENDING) { return false; }
		if (WaitForSingleObject(event, 5000) != WAIT_OBJECT_0)
		{
			*error = ERROR_TIMEOUT;
			return false;
		}
	}
	if (GetOverlappedResult(pipe, &operation, &written, FALSE)) { return written == 1; }
	*error = GetLastError();
	return false;
}

bool isNamedPipeDisconnect(DWORD error)
{
	return error == ERROR_BROKEN_PIPE || error == ERROR_PIPE_NOT_CONNECTED;
}

#endif

// Code-only view of one source file, for the Windows-build scan below. Block
// comments are replaced by the newlines they contain and a `//` tail is dropped,
// but every line and its number are kept, so an offender is reported where a
// reviewer can open it.
QString withoutBlockComments(const QString& text)
{
	static const QRegularExpression comment(QStringLiteral(R"(/\*.*?\*/)"),
		QRegularExpression::DotMatchesEverythingOption);
	QString code;
	int copied = 0;
	QRegularExpressionMatchIterator matches = comment.globalMatch(text);
	while (matches.hasNext())
	{
		const QRegularExpressionMatch match = matches.next();
		code += text.mid(copied, match.capturedStart() - copied);
		code += QString(match.captured().count(QLatin1Char('\n')), QLatin1Char('\n'));
		copied = match.capturedEnd();
	}
	code += text.mid(copied);
	return code;
}

QStringList mingwSourceCodeLines(const QString& text)
{
	QStringList lines = withoutBlockComments(text).split(QLatin1Char('\n'));
	for (QString& line : lines)
	{
		const int comment = line.indexOf(QLatin1String("//"));
		if (comment >= 0) { line.truncate(comment); }
	}
	return lines;
}

// Code-only view of one source file for the Windows-build scan below. Comment
// characters become spaces and a `//` tail is dropped, but every line keeps its
// number, so a failure names the same line a Windows compiler would name.
QStringList sourceCodeLines(const QString& text)
{
	QStringList lines = text.split(QLatin1Char('\n'));
	bool inBlockComment = false;
	for (QString& line : lines)
	{
		// One trailing sentinel keeps the lookahead in bounds without a branch.
		const QString source = line + QLatin1Char(' ');
		QString code;
		code.reserve(line.size());
		for (int index = 0; index < line.size(); ++index)
		{
			const QChar current = source.at(index);
			const QChar next = source.at(index + 1);
			if (inBlockComment)
			{
				if (current == QLatin1Char('*') && next == QLatin1Char('/'))
				{
					inBlockComment = false;
					++index;
				}
				code += QLatin1Char(' ');
				continue;
			}
			if (current == QLatin1Char('/'))
			{
				if (next == QLatin1Char('/')) { break; }
				if (next == QLatin1Char('*'))
				{
					inBlockComment = true;
					++index;
					code += QLatin1Char(' ');
					continue;
				}
			}
			code += current;
		}
		line = code;
	}
	return lines;
}

//! Counts the hook the re-registration case adds from inside a hook that then
//! throws. File scope, so it cannot dangle: the hook store is process-lifetime,
//! and a case that failed before its own runShutdownHooks() must leave nothing
//! behind for init() to run later.
int reregisteredHookRuns = 0;

/*! Runs the registry's shutdown hooks and reports whether a hook's exception
 *  made it out to the caller. The shutdown path runs this from a
 *  QTimer::timeout slot (ControlSession.cpp's last-resort guard) and on the way
 *  out of main(), where an escaping exception ends the process; the store is
 *  drained before the hooks run, so an escape also loses every hook that had not
 *  run yet - the control socket's close() is one of them.
 */
bool runShutdownHooksEscapingException()
{
	try
	{
		ControlRegistry::instance()->runShutdownHooks();
	}
	catch (...)
	{
		return true;
	}
	return false;
}

} // namespace

class ControlShutdownHookTest : public QObject
{
	Q_OBJECT
private slots:

	void init();

	void windowsCapsActivePipeClientsAndReusesFreedSlot();
	void mingwPipeCasesNameTheIdleDeadlineThroughTheServer();

	//! The named-pipe cases are compiled only on Windows, so this host cannot
	//! observe an unqualified ControlServer constant in them. Read the part
	//! headers and require the qualifier the windows-arm64 build needs.
	void windowsPipeCasesNameTheIdleDeadlineThroughTheServer();

	void everyNonblankRequestEmitsItsExchange();

#if defined(Q_OS_WIN)
	void anIdleNamedPipePeerIsDisconnected();

	void aTrickledIncompleteNamedPipeRequestDoesNotExtendTheDeadline();
#endif

	//! The first half: the hook survives a registry instance it was not
	//! registered on. destroy() then instance() is exactly the sequence that
	//! used to lose it.
	void aHookSurvivesTheRegistryInstanceItWasRegisteredOn();

	//! A live server's hook survives registry destruction and closes the socket
	//! when the recreated registry runs it. Removal must not use the server's
	//! stale pointer to the registry that was destroyed.
	void aLiveServerHookRunsThroughARecreatedRegistry();

	//! Removal acts on process-lifetime state and must be callable without a
	//! ControlRegistry instance that may already have been destroyed.
	void shutdownHookRemovalDoesNotRequireARegistryInstance();

	//! The second half: the owner's death takes the hook with it, and the socket
	//! file is gone either way (close() removes it in the same destructor).
	void theOwnerTakesItsHookWithItWhenItDies();

	//! A single oversized reply must not leave a tail larger than the queue cap.
	void aSingleOversizedReplyDoesNotExceedTheQueueCap();

	//! A reply may exceed the cap when its first write leaves a bounded tail.
	void aLargeReplyWithBoundedTailIsSentCompletely();

	//! Re-listening must not orphan a hook: close() stops THIS listener, so the
	//! hook that closes THIS listener's socket goes with it. A later listen()
	//! registers a fresh hook and overwrites m_shutdownHookId; if close() had
	//! left the old hook registered, the destructor (which removes only the
	//! newest id) would leave the orphan behind - still capturing `this` - and
	//! the forced-exit shutdown path would call close() on freed memory.
	void aClosedListenerTakesItsHookWithItBeforeTheNextListen();

	//! new-p9-89: close() must disable the listener notifier before its
	//! deferred deletion and before closing the fd, so a same-turn
	//! re-listen() reusing the fd integer cannot be woken by the stale
	//! notifier still registered on that integer.
	void closingListenerDisablesNotifierBeforeDeferredDeletion();

	//! BUG 15 (cluster 3118): re-listening after the Windows acceptor stopped on
	//! its own. The acceptor breaks out of its loop when CreateNamedPipeW fails
	//! and clears m_win32Listening on the way out, so the server is "not
	//! listening" while it still owns a joinable std::thread. The retried
	//! listen() used to assign the new acceptor over it - std::terminate - so a
	//! pipe that could not be created plus one retry killed the process.
	//! RestartableThread owns the join; the case drives it through one retry, 64
	//! restarts with no join between them, a double join and the destructor.
	void aFinishedAcceptThreadIsJoinedBeforeTheNextStart();

	//! BUG 6 (cluster new-p21-105): a pipe write that COMPLETES with zero bytes used
	//! to be treated as progress. The chunked write loop added the reported count to
	//! its offset and retried the remainder, so a completion that reported nothing
	//! re-offered the same range with the same size and could never end - on the
	//! client's thread, with the connection's idle deadline never refreshed (only a
	//! positive count refreshed it). WriteFile documents lpNumberOfBytesWritten as
	//! "potentially erroneous" for an asynchronous handle and zeroes it before doing
	//! any work, so a TRUE return with zero is a documented outcome.
	//! The loop is portable and this case drives it through the normal, refused,
	//! zero-byte, one-byte-at-a-time and changing-appetite paths; a zero-byte
	//! completion ends the write as a stall after ONE offer of the range.
	void namedPipeWriteStopsWhenAChunkTakesNothing();

	//! Removal is targeted, ids are never reused, and running twice runs once:
	//! the store is the process's, so a second pass must not re-run what the
	//! first already did.
	void removalIsTargetedAndTheStoreIsDrainedOnce();

	//! Cluster new-p21-99: a hook that throws must not abort the hooks after it.
	//! The store is drained before the loop runs, so an escape loses every later
	//! hook for good - and on the forced-exit route the socket hook is the only
	//! thing that unlinks the control socket's file.
	void aThrowingHookDoesNotAbortTheRemainingHooks();

	//! Exhaustion: when every hook throws, nothing escapes and the store is still
	//! drained once, so a second pass runs nothing.
	void everyThrowingHookIsContainedAndTheStoreIsDrainedOnce();

	//! Reconfiguration: a hook that re-registers and then throws. The hook it
	//! added must survive to the next pass (the take-and-clear rule), and the
	//! later hook of this pass must still have run.
	void aThrowingHookThatReregistersLeavesTheNewHookForTheNextPass();

	//! The socket path the hook exists to remove: with the server alive, the
	//! shutdown path (not the destructor) is what unlinks it. This is the
	//! behaviour main.cpp's normal exit and the last-resort guard both rely on.
	void theShutdownPathUnlinksALiveServersSocket();

	//! Cluster 4083: the bare namespace `\\.\pipe\` (an empty pipe-name
	//! component) must be refused at start-up, not reported as listening.
	//! listenWin32() used to check only the prefix and the maximum length, so
	//! exactly `\\.\pipe\` passed both, success was returned, and
	//! CreateNamedPipeW failed later on the accept thread - the listener
	//! silently died after startup had already reported success. The shape
	//! rules are pure Qt (include/ControlPipePath.h), so this slot executes
	//! the very function listenWin32() calls on every platform; on Windows
	//! it also drives the real listen().
	void anEmptyPipeNameIsRefusedAtListenTime();

	//! BUG 8: a POSIX client's idle deadline is anchored to the MONOTONIC clock,
	//! not the adjustable wall clock. `QDateTime::currentMSecsSinceEpoch()` moves
	//! when the system clock is stepped (NTP, a user change), so a forward step
	//! dropped an active client early and a backward step let an idle one outlive
	//! its timeout. The deadline a fresh connection stores must be measured from
	//! steady_clock: the values the two clocks report are days apart, so the
	//! elapsed-from-steady assertion below is deterministic and fails on the
	//! wall-clock behaviour.
	void aClientDeadlineIsAnchoredToTheMonotonicClock();
};

// The windows-arm64 lane compiles the named-pipe cases that a POSIX host
// preprocesses away. Read them (the same source seam that
// windowsBuildHasNoUnusedTestHelpers uses) and require
// ControlServer::ClientIdleTimeoutMs, so a missing qualifier fails here
// instead of only on the Windows runner.
void ControlShutdownHookTest::windowsPipeCasesNameTheIdleDeadlineThroughTheServer()
{
	const QStringList parts = {
		QStringLiteral("src/core/ControlShutdownHookTestParts1.h"),
		QStringLiteral("src/core/ControlShutdownHookTestParts2.h"),
	};
	QStringList unqualified;
	for (const QString& part : parts)
	{
		QFile file(QDir(QStringLiteral(QT_TESTCASE_SOURCEDIR)).filePath(part));
		QVERIFY2(file.open(QIODevice::ReadOnly | QIODevice::Text), qPrintable(file.fileName()));
		const QStringList lines = sourceCodeLines(QString::fromUtf8(file.readAll()));
		for (int line = 0; line < lines.size(); ++line)
		{
			const QString& code = lines.at(line);
			for (int at = code.indexOf(QLatin1String("ClientIdleTimeoutMs")); at >= 0;
				at = code.indexOf(QLatin1String("ClientIdleTimeoutMs"), at + 1))
			{
				if (!code.left(at).endsWith(QLatin1String("ControlServer::")))
				{
					unqualified << QStringLiteral("%1:%2").arg(part).arg(line + 1);
				}
			}
		}
	}
	QVERIFY2(unqualified.isEmpty(), qPrintable(QStringLiteral(
		"these idle-deadline references would fail the windows-arm64 build because "
		"ClientIdleTimeoutMs is a ControlServer member, not a free name:\n")
		+ unqualified.join(QLatin1Char('\n'))));
}

// The mingw64 lane compiles the named-pipe cases that a POSIX host preprocesses
// away. Read them through the source seam the build already defines and require
// ControlServer::ClientIdleTimeoutMs, so a missing qualifier fails here instead
// of only on the Windows runner: ClientIdleTimeoutMs is a static member of
// ControlServer (include/ControlServer.h), and a using-directive never imports a
// class member into the test function's scope.
void ControlShutdownHookTest::mingwPipeCasesNameTheIdleDeadlineThroughTheServer()
{
	const QStringList parts = {
		QStringLiteral("src/core/ControlShutdownHookTestParts1.h"),
		QStringLiteral("src/core/ControlShutdownHookTestParts2.h"),
	};
	QStringList unqualified;
	int references = 0;
	for (const QString& part : parts)
	{
		QFile file(QDir(QStringLiteral(QT_TESTCASE_SOURCEDIR)).filePath(part));
		QVERIFY2(file.open(QIODevice::ReadOnly | QIODevice::Text), qPrintable(file.fileName()));
		const QStringList lines = mingwSourceCodeLines(QString::fromUtf8(file.readAll()));
		for (int line = 0; line < lines.size(); ++line)
		{
			const QString& code = lines.at(line);
			for (int at = code.indexOf(QLatin1String("ClientIdleTimeoutMs")); at >= 0;
				at = code.indexOf(QLatin1String("ClientIdleTimeoutMs"), at + 1))
			{
				++references;
				if (!code.left(at).endsWith(QLatin1String("ControlServer::")))
				{
					unqualified << QStringLiteral("%1:%2").arg(part).arg(line + 1);
				}
			}
		}
	}
	QVERIFY2(references >= 6, qPrintable(QStringLiteral(
		"expected the Windows idle-deadline references, found %1").arg(references)));
	QVERIFY2(unqualified.isEmpty(), qPrintable(QStringLiteral(
		"these idle-deadline references would fail the mingw64 build because "
		"ClientIdleTimeoutMs is a ControlServer member, not a free name:\n")
		+ unqualified.join(QLatin1Char('\n'))));
}

#include "ControlShutdownHookTestParts1.h"
#include "ControlShutdownHookTestParts2.h"

QTEST_GUILESS_MAIN(ControlShutdownHookTest)
#include "ControlShutdownHookTest.moc"
