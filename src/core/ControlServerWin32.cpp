/*
 * ControlServerWin32.cpp - the Windows half of the control transport: the same
 * JSON-RPC contract served over a named pipe (CODE-9).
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
 */

// The POSIX control transport is an AF_UNIX socket (ControlServerSocket.cpp owns
// its bind/close lifecycle, ControlServer.cpp the wire half).  On Windows the
// transport is a NAMED PIPE behind exactly the same contract: the same
// line-delimited JSON-RPC framing, one request and one response per line, the
// same command ids, the same typed refusal shapes, the same opt-in flag
// (--control-socket <name>) - only the kernel object under it differs.  A client
// cannot tell the difference from the wire; docs/CONTROL-NAMED-PIPE.md states
// what IS different and what is CI-only evidence.
//
// Every line of this file is inside `#if defined(Q_OS_WIN)`, and the Windows
// branch of the two lifecycle functions it uses lives in
// ControlServerSocket.cpp: on POSIX this file compiles to nothing and the
// listener is the socket it always was.
//
// Shape of the transport, and why:
//   * one thread per accepted connection (the POSIX path is one event loop with
//     a QSocketNotifier per connection; a Windows thread is the equivalent
//     per-connection driver, and it keeps the blocking pipe calls off the
//     server's thread);
//   * every wait is on an event this file owns, and every pipe operation is
//     OVERLAPPED, so closeWin32() can stop any thread without closing a handle
//     that thread is inside (a blocking ConnectNamedPipe or ReadFile cannot be
//     stopped that way, and closing the handle underneath it is undefined);
//     pending client operations also wait only to that client's idle deadline;
//   * dispatchLine() ALWAYS runs on the server's thread (the object's own
//     thread), through a queued call - the control surface, the engine and the
//     journal are not thread-safe and the POSIX path dispatches from the event
//     loop for the same reason;
//   * the client thread waits for that answer with a BOUND, because closeWin32()
//     joins it: an answer that cannot arrive (the instance is closing) must turn
//     into a closed connection, never into a shutdown that cannot finish.

#include "ControlServer.h"

#if defined(Q_OS_WIN)

#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QMutex>
#include <QMutexLocker>
#include <QSemaphore>
#include <QString>

#include <windows.h>

#include <atomic>
#include <cstring>
#include <functional>
#include <memory>
#include <string>

#include "ControlEventHub.h"
#include "ControlPipePath.h"
#include "ControlRegistry.h"
#include "NamedPipeWrite.h"

namespace lmms
{

namespace
{

//! The named-pipe namespace.  Compared case-insensitively because Windows
//! resolves pipe names that way, and required in full: CreateNamedPipeW wants
//! \\.\pipe\<name>, not a bare <name>.
const QString kPipeNamespace = QStringLiteral("\\\\.\\pipe\\");

//! The shape rules past the prefix live in control::pipePathShapeError()
//! (ControlPipePath.h): pure Qt, compiled on every platform so the
//! regression test drives the same function this listener calls. [4083]
//! Factoring them out also keeps listenWin32() within the complexity
//! budget the third added branch would have broken (CCN 11).

//! nOutBufferSize/nInBufferSize of every instance.  The out side is the one that
//! matters: control.commands_list answers with a few hundred kilobytes, and a
//! small buffer would stall the writer for no reason.  This is a throughput
//! knob, not a limit on reply size - writes are chunked and completed by the
//! peer's reads.
constexpr DWORD kPipeBufferBytes = 256 * 1024;

//! Read chunk for one connection.  A request line is dispatched as soon as its
//! newline arrives, so this only bounds the per-read allocation.
constexpr DWORD kReadChunkBytes = 64 * 1024;

//! How long a client thread waits for the server's thread to answer ONE request
//! before it gives up and drops the connection, and the slice it re-checks the
//! quit flag between waits.  Both are bounds on purpose: closeWin32() joins this
//! thread, so no wait here may outlive the quit flag (see the header of this file).
//! A deferred command's client waits on past the bound (awaitAnswer).
constexpr int kDispatchWaitMs = 30000;
constexpr int kQuitPollMs = 100;

//! A stored handle as the Windows type it is.  The members hold `void*` so the
//! header needs no <windows.h>; HANDLE is `void*` in the SDK, and the cast
//! compiles whichever way it is spelled.
HANDLE asHandle(void* stored) { return reinterpret_cast<HANDLE>(stored); }

//! A manual-reset event, or nullptr.
void* createEvent() { return CreateEventW(nullptr, TRUE, FALSE, nullptr); }

//! GetLastError() as a readable fragment.
QString win32ErrorText(DWORD error)
{
	return QStringLiteral("Windows error %1").arg(error);
}

//! One request in flight between a client thread and the server's thread.
//! Shared, because either side may finish first: the client thread stops waiting
//! when the instance is closing, and the queued call still owns its own
//! reference when it finally runs (touching freed memory is the alternative).
struct Win32Dispatch
{
	QByteArray request;
	QByteArray response;
	bool answeredOk = false;
	//! The command was taken and answers later (ControlDeferred.h): the engine owes this client an answer.
	std::atomic<bool> deferred{false};
	QSemaphore answered;
};

//! Wait on the client's thread for \a dispatch's answer; false when there is none: the server's thread did not take
//! the request in time, or the server quits. A deferred command (a render, a question to the front end) has no bound
//! of its own, as on POSIX, where an awaiting client is never idle.
bool awaitAnswer(Win32Dispatch& dispatch, const std::atomic<bool>& quit)
{
	for (int slice = 0; slice < kDispatchWaitMs / kQuitPollMs || dispatch.deferred.load(); ++slice)
	{
		if (dispatch.answered.tryAcquire(1, kQuitPollMs)) { return true; }
		if (quit.load()) { return false; }
	}
	return false;
}

//! Wait for ONE overlapped pipe operation, bounded by its client idle deadline
//! (or the infinite accept wait), or for the listener to go away.  On either
//! timeout or shutdown, cancel and complete it before its caller releases the
//! stack OVERLAPPED and buffer.
bool waitForIo(HANDLE pipe, OVERLAPPED* operation, HANDLE quitEvent, DWORD timeoutMs,
	DWORD* transferred)
{
	*transferred = 0;
	const HANDLE waits[2] = { operation->hEvent, quitEvent };
	if (WaitForMultipleObjects(2, waits, FALSE, timeoutMs) != WAIT_OBJECT_0)
	{
		// CancelIoEx only REQUESTS the cancel: until the operation completes the kernel
		// may still write the OVERLAPPED and the buffer, both in the caller's frame.
		// GetOverlappedResult(TRUE) joins that completion, including the race where
		// the I/O finished as its deadline expired and CancelIoEx found no operation.
		CancelIoEx(pipe, operation);
		GetOverlappedResult(pipe, operation, transferred, TRUE);
		return false;
	}
	return GetOverlappedResult(pipe, operation, transferred, TRUE) != FALSE;
}

//! Remaining wait for this client's absolute idle deadline.  A fresh deadline
//! is published after an empty request buffer or reply bytes move, so pending
//! I/O and incomplete request data cannot hold an otherwise idle connection forever.
DWORD clientIdleWaitMs(quint64 deadlineMs)
{
	const ULONGLONG now = GetTickCount64();
	const ULONGLONG deadline = static_cast<ULONGLONG>(deadlineMs);
	return deadline <= now ? 0 : static_cast<DWORD>(deadline - now);
}

quint64 nextClientIdleDeadlineMs()
{
	return static_cast<quint64>(GetTickCount64())
		+ static_cast<quint64>(ControlServer::ClientIdleTimeoutMs);
}

//! Write every byte of \p bytes to \p pipe, or return false when the peer is
//! gone, the instance is closing, or a completed chunk takes no bytes.  Chunked:
//! a byte-mode pipe completes a write when its buffer takes what it can, so the
//! tail is written by the next call.  The loop itself is portable
//! (NamedPipeWrite.h) so a POSIX host can drive it; a chunk that completes with
//! zero bytes is a stall, not progress (BUG 6), and ends the connection instead
//! of re-offering the same range for ever.
bool writeAll(HANDLE pipe, HANDLE ioEvent, HANDLE quitEvent, const QByteArray& bytes,
	quint64* idleDeadlineMs)
{
	const auto writeChunk = [&](int offset, unsigned int size, unsigned int* written) {
		OVERLAPPED operation;
		std::memset(&operation, 0, sizeof(operation));
		ResetEvent(ioEvent);
		operation.hEvent = ioEvent;
		DWORD transferred = 0;
		if (!WriteFile(pipe, bytes.constData() + offset, static_cast<DWORD>(size),
				&transferred, &operation))
		{
			const DWORD error = GetLastError();
			if (error != ERROR_IO_PENDING) { return false; }
			if (!waitForIo(pipe, &operation, quitEvent,
				clientIdleWaitMs(*idleDeadlineMs), &transferred)) { return false; }
		}
		*written = static_cast<unsigned int>(transferred);
		return true;
	};
	return writeAllChunked(static_cast<int>(bytes.size()), writeChunk,
		[&]() { *idleDeadlineMs = nextClientIdleDeadlineMs(); }) == PipeWriteEnd::Complete;
}

//! The over-cap refusal, in the surface's own vocabulary: the SAME line, byte
//! for byte, that ControlServer::refuseOverCapLine() sends on POSIX (id -1,
//! invalid_args, the same sentence).  Kept here as a second spelling of one
//! sentence rather than a call into POSIX-only code; the Windows smoke test
//! (tests/control-named-pipe-smoke.py) asserts the shape a client reads.
QByteArray overCapRefusalLine()
{
	QJsonObject error;
	error.insert(QStringLiteral("kind"), controlErrorKindName(ControlErrorKind::InvalidArgs));
	error.insert(QStringLiteral("message"),
		QStringLiteral("the request line exceeds the %1-byte limit and was refused")
			.arg(ControlServer::MaxRequestLineBytes));
	QJsonObject reply;
	reply.insert(QStringLiteral("id"), -1);
	reply.insert(QStringLiteral("ok"), false);
	reply.insert(QStringLiteral("error"), error);
	return QJsonDocument(reply).toJson(QJsonDocument::Compact);
}

//! A client worker's own events (Q050-334.1): a read stays pending while events are written, so it needs its own.
struct WorkerEvents
{
	const HANDLE io = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	const HANDLE read = CreateEventW(nullptr, TRUE, FALSE, nullptr);

	WorkerEvents() = default;
	~WorkerEvents()
	{
		if (io != nullptr) { CloseHandle(io); }
		if (read != nullptr) { CloseHandle(read); }
	}
	WorkerEvents(const WorkerEvents&) = delete;
	WorkerEvents& operator=(const WorkerEvents&) = delete;
	bool created() const { return io != nullptr && read != nullptr; }
};

//! Wait out one pending read, serving event wake-ups meanwhile (Q050-334.1): the read stays pending in its own
//! OVERLAPPED and event while \p writeEvents writes on the worker's I/O event. The idle deadline ends a read only for
//! a connection that is not \p subscribed. False means cancelled and completed, or failed: the connection is over.
bool waitForRead(HANDLE pipe, OVERLAPPED* operation, HANDLE quitEvent, HANDLE wakeEvent,
	quint64* idleDeadlineMs, const std::function<bool()>& writeEvents, const std::atomic<bool>& subscribed,
	DWORD* got)
{
	const HANDLE waits[3] = { operation->hEvent, quitEvent, wakeEvent };
	while (true)
	{
		const DWORD woken = WaitForMultipleObjects(3, waits, FALSE, clientIdleWaitMs(*idleDeadlineMs));
		if (woken == WAIT_OBJECT_0) { return GetOverlappedResult(pipe, operation, got, TRUE) != FALSE; }
		if (woken == WAIT_OBJECT_0 + 2)
		{
			ResetEvent(wakeEvent);
			if (writeEvents()) { continue; }
		}
		else if (woken == WAIT_TIMEOUT && subscribed.load())
		{
			*idleDeadlineMs = nextClientIdleDeadlineMs();
			continue;
		}
		// See waitForIo: the kernel may still write the OVERLAPPED and the buffer until this completes.
		CancelIoEx(pipe, operation);
		GetOverlappedResult(pipe, operation, got, TRUE);
		return false;
	}
}

//! One overlapped read: whatever the peer has sent is appended to \p buffer.
//! Returns false when this connection is over - the peer closed its end, the pipe
//! failed, or the instance is closing (the quit event cancels the pending read).
bool readChunk(HANDLE pipe, HANDLE readEvent, HANDLE quitEvent, HANDLE wakeEvent, QByteArray* buffer,
	quint64* idleDeadlineMs, const std::function<bool()>& writeEvents, const std::atomic<bool>& subscribed)
{
	char chunk[kReadChunkBytes];
	OVERLAPPED operation;
	std::memset(&operation, 0, sizeof(operation));
	ResetEvent(readEvent);
	operation.hEvent = readEvent;
	DWORD got = 0;
	if (!ReadFile(pipe, chunk, sizeof(chunk), &got, &operation))
	{
		if (GetLastError() != ERROR_IO_PENDING) { return false; } // the peer is gone
		if (!waitForRead(pipe, &operation, quitEvent, wakeEvent, idleDeadlineMs, writeEvents, subscribed, &got))
		{
			return false;
		}
	}
	if (got == 0) { return false; } // a clean EOF: the peer closed its end
	buffer->append(chunk, static_cast<int>(got));
	return true;
}

} // namespace

struct ControlServer::Win32EventLink
{
	explicit Win32EventLink(HANDLE wakeHandle) :
		key(control::ControlEventHub::nextConnectionKey()), wake(wakeHandle) {}
	~Win32EventLink() { CloseHandle(wake); }
	Win32EventLink(const Win32EventLink&) = delete;
	Win32EventLink& operator=(const Win32EventLink&) = delete;

	const quint64 key;
	const HANDLE wake;  //!< manual-reset: the outbox has lines for the worker
	QMutex mutex;
	QByteArray outbox;  //!< lines on their way to the worker, at most one pump's worth
	std::atomic<bool> subscribed{false};
};

ControlErrorKind ControlServer::listenWin32(const QString& path, QString* detail)
{
	// Every refusal below comes back as a KIND, and the caller (listen(), in
	// ControlServerSocket.cpp) reports it through its own `fail` lambda - so a
	// launcher that never got a listener reads the same typed line on Windows as
	// on POSIX.  \p detail is filled when it is asked for, or not at all.
	const auto refuse = [detail](ControlErrorKind kind, const QString& message) {
		if (detail) { *detail = message; }
		return kind;
	};

	if (isListening())
	{
		return refuse(ControlErrorKind::InvalidArgs,
			QStringLiteral("already listening on %1").arg(m_path));
	}
	if (!path.startsWith(kPipeNamespace, Qt::CaseInsensitive))
	{
		return refuse(ControlErrorKind::InvalidArgs,
			QStringLiteral("the control socket path must name a Windows named pipe "
				"(\"\\\\.\\pipe\\<name>\") on this platform; got \"%1\"").arg(path));
	}
	const QString shapeError = control::pipePathShapeError(path);
	if (!shapeError.isEmpty())
	{
		return refuse(ControlErrorKind::InvalidArgs, shapeError);
	}

	// BUG 15: a previous acceptor can have stopped on its own. It breaks out of
	// its loop when CreateNamedPipeW fails - the one failure listen() cannot
	// report, because it has already returned by the time the pipe is created -
	// and it clears m_win32Listening on the way out. This object then still owns
	// that thread, its two events and its shutdown hook, so a retry has to retire
	// them before it starts another acceptor: assigning a std::thread over the
	// joinable one is std::terminate, and registering the hook again over an id
	// that is never removed leaves a hook that calls close() on a destroyed
	// server. close() is the ordinary teardown and does all three; its join cannot
	// block, because the loop clears the flag only on its way out and closeWin32()
	// joins whatever it started.
	if (m_acceptThread.joinable()) { close(); }

	void* quitEvent = createEvent();
	void* connectEvent = createEvent();
	if (quitEvent == nullptr || connectEvent == nullptr)
	{
		const DWORD error = GetLastError();
		if (quitEvent != nullptr) { CloseHandle(asHandle(quitEvent)); }
		if (connectEvent != nullptr) { CloseHandle(asHandle(connectEvent)); }
		return refuse(ControlErrorKind::Refused,
			QStringLiteral("cannot create the named pipe's events (%1)").arg(win32ErrorText(error)));
	}

	m_win32QuitEvent = quitEvent;
	m_win32ConnectEvent = connectEvent;
	m_win32Quit.store(false);
	m_pipeName = path;
	m_path = path;
	m_win32Listening.store(true);
	// CODE-8: the same shutdown-hook bookkeeping the POSIX listener registers in
	// adoptListener(), for the same reason - the hook closes THIS object's
	// listener and must never outlive it (see ControlServer::~ControlServer()).
	m_shutdownHookId = m_registry->addShutdownHook([this]() { close(); });
	// Cluster 4089: hand the acceptor its OWN copy of the pipe name, captured
	// by value here on this thread (thread creation is the happens-before edge).
	// The loop must never read m_pipeName: closeWin32() clears that member, and
	// a close immediately after listen would race the loop's first read - and
	// its CreateNamedPipeW error report - on an unsynchronized QString.
	m_acceptThread.start([this, path]() { win32AcceptLoop(path); });
	return ControlErrorKind::None;
}

void ControlServer::reapWin32ClientThreads()
{
	auto worker = m_win32ClientThreads.begin();
	while (worker != m_win32ClientThreads.end())
	{
		if (!(*worker)->finished.load(std::memory_order_acquire))
		{
			++worker;
			continue;
		}
		if ((*worker)->thread.joinable()) { (*worker)->thread.join(); }
		worker = m_win32ClientThreads.erase(worker);
	}
}

void ControlServer::win32AcceptLoop(QString pipeName)
{
	const std::wstring name = pipeName.toStdWString();
	while (!m_win32Quit.load())
	{
		// One instance per connection, created as the previous one is taken:
		// PIPE_UNLIMITED_INSTANCES is the named pipe's equivalent of listen(2)'s
		// pending-connection queue.  PIPE_REJECT_REMOTE_CLIENTS is the Windows
		// spelling of "local only" (SPEC A12 / AGENT-TOOLING.md #9.1): the pipe
		// refuses a client that reaches it over \\<host>\pipe\... , which is the
		// one way a named pipe could ever be reached from off the machine.
		//
		// It goes in the PIPE mode, not the open mode: CreateNamedPipe "fails
		// if dwOpenMode specifies anything other than 0 or the flags listed",
		// and the remote-client modes are listed under dwPipeMode (0x8 sits in
		// the pipe-mode bit space: NOWAIT 0x1, READMODE_MESSAGE 0x2,
		// TYPE_MESSAGE 0x4).  OR'ed into dwOpenMode it returned
		// ERROR_INVALID_PARAMETER (87) in the first msvc-x64 run that reached
		// this line (35126160372).  Qt's QLocalServer and Rust's std pass it
		// here too.
		const HANDLE pipe = CreateNamedPipeW(name.c_str(),
			PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
			PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
			PIPE_UNLIMITED_INSTANCES,
			kPipeBufferBytes, kPipeBufferBytes, 0, nullptr);
		if (pipe == INVALID_HANDLE_VALUE)
		{
			// Read the code FIRST: the argument conversions below are Qt's, and
			// the order arguments are evaluated in is the compiler's - MSVC and
			// GCC pick opposite ends, so GetLastError() inside the call reports
			// whatever the last conversion did on one of them.
			const DWORD error = GetLastError();
			// The listener is down (the name belongs to a pipe this process
			// cannot use, or the process is out of handles).  Say so once and
			// stop; connections already established keep their own instance.
			qWarning("control socket: cannot create a named-pipe instance for %s (%s)",
				qPrintable(pipeName), qPrintable(win32ErrorText(error)));
			break;
		}

		BOOL connected = FALSE;
		OVERLAPPED operation;
		std::memset(&operation, 0, sizeof(operation));
		ResetEvent(asHandle(m_win32ConnectEvent));
		operation.hEvent = asHandle(m_win32ConnectEvent);
		if (ConnectNamedPipe(pipe, &operation))
		{
			connected = TRUE;
		}
		else
		{
			const DWORD error = GetLastError();
			if (error == ERROR_PIPE_CONNECTED)
			{
				// A client was already waiting when this instance was created:
				// the connection is complete and the event is never signalled.
				connected = TRUE;
			}
			else if (error == ERROR_IO_PENDING)
			{
				// Connected, or closeWin32() cancelled the pending connect: waitForIo
				// waits the cancel out, and the quit check below closes the instance.
				DWORD transferred = 0;
				connected = waitForIo(pipe, &operation, asHandle(m_win32QuitEvent),
					INFINITE, &transferred);
			}
		}

		if (!connected || m_win32Quit.load())
		{
			DisconnectNamedPipe(pipe);
			CloseHandle(pipe);
			break;
		}

		// Reap completed workers before applying the live-client cap, so a client
		// that has disconnected frees its slot and its thread resources promptly.
		reapWin32ClientThreads();
		if (m_win32ClientThreads.size() >= MaxClients)
		{
			DisconnectNamedPipe(pipe);
			CloseHandle(pipe);
			continue;
		}

		// The connection is complete: give it a worker only when a live slot is
		// available. Its completion flag lets the acceptor reap it on a later
		// connection; closeWin32() joins the workers still present at shutdown.
		m_win32ClientThreads.emplace_back(std::make_unique<Win32ClientWorker>());
		Win32ClientWorker* const worker = m_win32ClientThreads.back().get();
		worker->thread = std::thread([this, pipe, worker]() {
			win32ClientLoop(pipe);
			worker->finished.store(true, std::memory_order_release);
		});
	}
	m_win32Listening.store(false);
}

void ControlServer::win32ClientLoop(void* hPipe)
{
	const HANDLE pipe = asHandle(hPipe);
	const HANDLE quitEvent = asHandle(m_win32QuitEvent);
	// This thread's own I/O event: one at a time, because a client thread issues
	// one pipe operation at a time (read, then reply, then read again), which is
	// also what keeps a reply line whole and in order on the wire.
	WorkerEvents events;
	if (!events.created())
	{
		DisconnectNamedPipe(pipe);
		CloseHandle(pipe);
		return;
	}
	const HANDLE ioEvent = events.io;
	const HANDLE readEvent = events.read;
	const HANDLE wakeEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	if (wakeEvent == nullptr)
	{
		DisconnectNamedPipe(pipe);
		CloseHandle(pipe);
		return;
	}
	const auto link = std::make_shared<Win32EventLink>(wakeEvent);
	const auto connectionClosed = [this, &link]() {
		const quint64 key = link->key;
		QMetaObject::invokeMethod(this, [key]() {
			control::ControlEventHub::instance().connectionClosed(key);
		}, Qt::QueuedConnection);
	};

	QByteArray buffer;
	bool draining = false;
	quint64 idleDeadlineMs = nextClientIdleDeadlineMs();
	const std::function<bool()> writeEvents = [&]() {
		return win32WriteEvents(hPipe, ioEvent, quitEvent, link, &idleDeadlineMs);
	};
	while (!m_win32Quit.load())
	{
		if (!readChunk(pipe, readEvent, quitEvent, wakeEvent, &buffer, &idleDeadlineMs, writeEvents, link->subscribed))
		{
			break;
		}
		if (draining)
		{
			// The over-cap line was refused: the rest of what this peer sends is
			// read and DISCARDED, exactly as the POSIX path drains it, so the
			// connection was never allowed to buffer an unbounded line.
			buffer.clear();
			continue;
		}
		if (!win32ServeBuffer(hPipe, ioEvent, quitEvent, buffer, &draining,
			&idleDeadlineMs, link)) { break; }
		if (draining) { connectionClosed(); }  // it can no longer be told anything but the refusal
		if (buffer.isEmpty()) { idleDeadlineMs = nextClientIdleDeadlineMs(); }
	}

	connectionClosed();
	DisconnectNamedPipe(pipe);
	CloseHandle(pipe);
}

void ControlServer::win32PumpEvents(const std::shared_ptr<Win32EventLink>& link)
{
	control::ControlEventHub& hub = control::ControlEventHub::instance();
	QMutexLocker locker(&link->mutex);
	if (link->outbox.isEmpty())
	{
		QByteArray line;
		// One line's worth at a time keeps this hand-off as small as the POSIX path's Client::pending.
		while (link->outbox.size() < control::ControlEventHub::MaxEventLineBytes && hub.nextLine(link->key, &line))
		{
			link->outbox.append(line);
			link->outbox.append('\n');
		}
		if (!link->outbox.isEmpty()) { SetEvent(link->wake); }
	}
	link->subscribed.store(hub.isSubscribed(link->key));
}

bool ControlServer::win32WriteEvents(void* hPipe, void* hIoEvent, void* hQuitEvent,
	const std::shared_ptr<Win32EventLink>& link, quint64* idleDeadlineMs)
{
	QByteArray lines;
	{
		QMutexLocker locker(&link->mutex);
		lines.swap(link->outbox);
	}
	if (lines.isEmpty()) { return true; }
	// The deadline bounds THIS write now: a peer that stopped reading long ago still gets a full period.
	*idleDeadlineMs = nextClientIdleDeadlineMs();
	if (!writeAll(asHandle(hPipe), asHandle(hIoEvent), asHandle(hQuitEvent), lines, idleDeadlineMs)) { return false; }
	QMetaObject::invokeMethod(this, [this, link]() { win32PumpEvents(link); }, Qt::QueuedConnection);
	return true;
}

bool ControlServer::win32ServeBuffer(void* hPipe, void* hIoEvent, void* hQuitEvent,
	QByteArray& buffer, bool* overCap, quint64* idleDeadlineMs, const std::shared_ptr<Win32EventLink>& link)
{
	const HANDLE pipe = asHandle(hPipe);
	const HANDLE ioEvent = asHandle(hIoEvent);
	const HANDLE quitEvent = asHandle(hQuitEvent);

	// Every COMPLETE line, in wire order.  dispatchLine() runs on the server's
	// thread (win32Dispatch), never here.
	int newline = buffer.indexOf('\n');
	while (newline >= 0)
	{
		const QByteArray line = buffer.left(newline);
		buffer.remove(0, newline + 1);
		// A COMPLETE line over the cap is refused, exactly like one that never
		// ended: the read loop stops appending once the BUFFER passes the cap,
		// but a line that arrived whole inside those last bytes is already
		// complete and would otherwise be dispatched. The refusal goes out and
		// the caller drains from here, which is the same shape as the
		// never-ended case below.
		if (line.size() > MaxRequestLineBytes)
		{
			if (!writeAll(pipe, ioEvent, quitEvent, overCapRefusalLine() + '\n',
				idleDeadlineMs)) { return false; }
			buffer.clear();
			buffer.squeeze();
			*overCap = true;
			return true;
		}
		const QByteArray reply = win32Dispatch(line, link);
		if (m_win32Quit.load()) { return false; }
		if (!reply.isEmpty() && !writeAll(pipe, ioEvent, quitEvent, reply + '\n',
			idleDeadlineMs)) { return false; }
		newline = buffer.indexOf('\n');
	}

	// A buffer still over the cap is ONE request line that never ended: refuse it
	// in the surface's own vocabulary, then read and discard the rest (the POSIX
	// rule, and the same sentence).
	if (buffer.size() > MaxRequestLineBytes)
	{
		if (!writeAll(pipe, ioEvent, quitEvent, overCapRefusalLine() + '\n',
			idleDeadlineMs)) { return false; }
		buffer.clear();
		buffer.squeeze();
		*overCap = true;
	}
	return true;
}

QByteArray ControlServer::win32Dispatch(const QByteArray& line, const std::shared_ptr<Win32EventLink>& link)
{
	auto pending = std::make_shared<Win32Dispatch>();
	pending->request = line;
	const bool posted = QMetaObject::invokeMethod(this, [this, pending, link]() {
		// The server's thread, which is the whole point: dispatchLine() touches
		// the registry, the engine and the journal, and the control surface has
		// always been served from one thread (the POSIX path dispatches from the
		// event loop).  A queued call - not a blocking one - is what keeps a
		// closing instance from deadlocking on a thread it is about to join.
		if (!m_win32Quit.load())
		{
			// Q050-334.1: events.* commands act for this connection while it is dispatched.
			control::ControlEventHub::Connection connection;
			connection.key = link->key;
			connection.owner = this;
			connection.wake = [this, link]() {
				QMetaObject::invokeMethod(this, [this, link]() { win32PumpEvents(link); }, Qt::QueuedConnection);
			};
			const control::ControlEventHub::ConnectionScope eventScope(connection);
			// Q050-518: a deferred command's answer arrives later, on this thread; the worker that
			// sent the request keeps waiting on `answered` while this thread serves the others.
			dispatchLineAsync(pending->request, [pending, link](const QByteArray& response) {
				pending->response = response;
				link->subscribed.store(control::ControlEventHub::instance().isSubscribed(link->key));
				pending->answeredOk = true;
				pending->answered.release();
			});
			if (!pending->answeredOk) { pending->deferred.store(true); }
			return;
		}
		pending->answered.release();
	}, Qt::QueuedConnection);
	if (!posted) { return QByteArray(); }

	if (!awaitAnswer(*pending, m_win32Quit)) { return QByteArray(); }
	return pending->answeredOk ? pending->response : QByteArray();
}

void ControlServer::closeWin32()
{
	// Order matters.  Quit first: every thread in the transport watches this
	// flag, and the event wakes the two that are parked in a kernel wait.
	m_win32Quit.store(true);
	if (m_win32QuitEvent != nullptr) { SetEvent(asHandle(m_win32QuitEvent)); }
	m_win32Listening.store(false);

	// Then the acceptor, so nothing can append to the client list below. Its join
	// retires a body that already returned and is a no-op on a server that never
	// started one (BUG 15). Join BEFORE clearing m_pipeName (cluster 4089): the
	// member is cleared with m_path below, once no thread can touch either -
	// clearing it here raced the acceptor's own read of it.
	m_acceptThread.join();

	// Then every client thread.  Each one exits on its own: the quit event
	// cancels its pending read or write, and its wait for an answer from this
	// thread is bounded (win32Dispatch).  Joining them here is what makes it
	// safe for `this` to be destroyed - a client thread holds this object.
	for (const std::unique_ptr<Win32ClientWorker>& worker : m_win32ClientThreads)
	{
		if (worker->thread.joinable()) { worker->thread.join(); }
	}
	m_win32ClientThreads.clear();

	// Only now, with nobody waiting on them, do the events go.
	if (m_win32QuitEvent != nullptr)
	{
		CloseHandle(asHandle(m_win32QuitEvent));
		m_win32QuitEvent = nullptr;
	}
	if (m_win32ConnectEvent != nullptr)
	{
		CloseHandle(asHandle(m_win32ConnectEvent));
		m_win32ConnectEvent = nullptr;
	}
	m_pipeName.clear();
	m_path.clear();
}

} // namespace lmms

#endif // Q_OS_WIN
