/*
 * ControlServer.h - the opt-in, local-only JSON-RPC control socket (SPEC A12).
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

#ifndef LMMS_CONTROL_SERVER_H
#define LMMS_CONTROL_SERVER_H

#if defined(LMMS_TESTING) && !defined(Q_OS_WIN)
#include <atomic>
#endif

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QString>
#include <QVector>

// The Windows named-pipe transport (CODE-9) runs one thread per accepted
// connection, so the server needs the threading and shared-state primitives the
// POSIX half gets from QSocketNotifier and the kernel.  Guarded: on POSIX this
// header is what it always was.
#if defined(Q_OS_WIN)
#include <atomic>
#include <memory>
#include <thread>
#include <vector>

//! BUG 15: the accept thread is a body that can finish on its own (the loop
//! stops when CreateNamedPipeW fails), so it is owned by a thread that joins the
//! finished body before starting the next one. A plain std::thread cannot hold
//! that pair: assigning over a joinable one calls std::terminate.
#include "RestartableThread.h"
#endif

#include "ControlRegistry.h"

class QSocketNotifier;
class QTimer;

namespace lmms
{

//! A local (AF_UNIX on POSIX, named pipe on Windows) socket speaking
//! line-delimited JSON-RPC, one request and one response per line:
//!
//!   -> {"id":1,"cmd":"mixer.get_state","args":{},"proto":1}
//!   <- {"id":1,"ok":true,"result":{...}}
//!   <- {"id":1,"ok":false,"error":{"kind":"invalid_args","message":"..."}}
//!
//! A connection that called events.subscribe also receives unsolicited lines carrying "event" and no "id"
//! (ControlEventHub.h, Q050-334.1); one that did not never sees one.
//!
//! Off unless the instance is started with --control-socket <path>. The POSIX
//! socket file is mode 0600, is unlinked on exit, and the listener is AF_UNIX
//! only: nothing ever listens on the network (SPEC A12 / AGENT-TOOLING.md #9.1).
//!
//! The bind is destructive to the path it uses, so it is refused rather than
//! performed when the path already holds something that is not a socket, or
//! holds a socket something is still listening on (a liveness probe separates a
//! crashed run's leftover from a live listener; see listen()); close() unlinks
//! only the socket THIS instance bound. See docs/CONTROL-SOCKET-PATH-SAFETY.md.
//!
//! Implemented with POSIX sockets plus QSocketNotifier rather than Qt Network,
//! so the audio application gains no new Qt module dependency.  The Windows
//! half uses a named pipe behind the same JSON-RPC contract (CODE-9).
class ControlServer : public QObject
{
	Q_OBJECT
public:
	//! Largest request LINE accepted, in bytes. The per-client buffer used to be
	//! unbounded: a client that never sent a newline could make the instance
	//! allocate without limit. Over the cap the request is refused with
	//! `invalid_args` and the connection is dropped.
	static constexpr int MaxRequestLineBytes = 1024 * 1024;

	//! Largest reply tail held for one client while its socket buffer is full
	//! (Client::pending). A peer that stops reading must not be able to make the
	//! instance buffer replies without limit; past this the client is retired the
	//! way an over-cap request line is (partial line, then EOF - never a spliced
	//! line). The bound is far above any legitimate answer: the largest reply on
	//! this surface (control.commands_list) is a few hundred kilobytes.
	static constexpr int MaxQueuedReplyBytes = 8 * 1024 * 1024;
	//! Largest number of bytes read from one client in one readable activation:
	//! the per-activation drain bound. A peer that keeps its socket full must not
	//! hold the event loop inside one drain; the rest waits for the next activation.
	static constexpr int DrainBytesPerActivation = 64 * 1024;
	//! Maximum simultaneous local peers. Excess accepted sockets are refused and
	//! closed before they can allocate a per-client buffer.
	static constexpr int MaxClients = 64;
	//! Idle/read/write activity deadline for one peer.
	static constexpr int ClientIdleTimeoutMs = 30000;

	explicit ControlServer(ControlRegistry* registry, QObject* parent = nullptr);
	~ControlServer() override;

	//! Listen on \p path (must be absolute on POSIX, or a \\.\pipe\ name on
	//! Windows). Returns false and sets \p error on failure.
	bool listen(const QString& path, QString* error);

	//! The typed error kind of the last listen() that FAILED; ControlErrorKind::None
	//! after a success. It is the same closed set the protocol answers with, and
	//! listen() reports the refusal on stderr in the wire shape, so a launcher that
	//! never got a socket (and so can never send a request) can still read why.
	ControlErrorKind lastErrorKind() const { return m_lastErrorKind; }

	//! Stop listening, drop every client and unlink the socket file. Idempotent.
	void close();

#ifdef LMMS_TESTING
	//! Test seam (cluster 5012): listen() calls the installed hook from the
	//! window between classifying a stale socket path and removing it, so a
	//! test can run a competing starter exactly there. Stage 0: path
	//! classified stale, removal not yet done. Stage 1: a starter found the
	//! start-up lock held by another starter (it will keep waiting). Shipping
	//! builds have no seam.
	using StaleSocketRemovalTestHook = void (*)(void* context, int stage);
	static void setStaleSocketRemovalTestHook(StaleSocketRemovalTestHook hook, void* context)
	{
		s_staleSocketRemovalTestContext.store(context, std::memory_order_relaxed);
		s_staleSocketRemovalTestHook.store(hook, std::memory_order_release);
	}
	//! Fires the installed hook for \p stage when \p unlinkStale (a stale socket
	//! is about to be removed); public so the socket helpers in
	//! ControlServerSocket.cpp can reach it.
	static void notifyStaleSocketRemovalTestHook(bool unlinkStale, int stage)
	{
		if (!unlinkStale) { return; }
		if (const auto hook = s_staleSocketRemovalTestHook.load(std::memory_order_acquire))
		{
			hook(s_staleSocketRemovalTestContext.load(std::memory_order_relaxed), stage);
		}
	}
#endif

#if defined(Q_OS_WIN)
	bool isListening() const { return m_win32Listening.load(); }
#else
	bool isListening() const { return m_listenFd >= 0; }
#endif
	QString socketPath() const { return m_path; }
	ControlRegistry* registry() const { return m_registry; }

	//! Process one request line and return the response line (empty for a blank
	//! request). Public so the framing can be unit-tested without a socket.
	QByteArray dispatchLine(const QByteArray& line);

signals:
	//! Emitted for every request/response pair, for logging and tests.
	void exchanged(const QByteArray& request, const QByteArray& response);

private:
	//! One POSIX connection.  Windows keeps no per-connection struct here: its
	//! transport (below) is a thread per accepted pipe and needs no fd map.
	struct Client
	{
		int fd = -1;
		QSocketNotifier* notifier = nullptr;
		//! Armed only while `pending` holds the tail of a reply the socket would
		//! not take in one go (see sendBytes): a NON-BLOCKING write of a reply
		//! larger than the socket buffer is not an error, and treating it as one
		//! loses the answer to a legitimate request.
		QSocketNotifier* writeNotifier = nullptr;
		//! The bytes of a reply not accepted by the socket yet, in wire order.
		//! A line already partially written stays FIRST here, so the peer reads
		//! each line whole and in order.
		QByteArray pending;
		QByteArray buffer;
		qint64 deadlineMs = 0;
		//! This connection's key on the project-change event hub (Q050-334.1); never reused, unlike fd.
		quint64 eventConnection = 0;

		//! Retire this connection's notifiers (either may never have been armed).
		//! Defined in ControlServer.cpp, where QSocketNotifier is complete.
		void retire() const;
		//! True after an over-cap request line was refused: the rest of what the
		//! peer sends is read and DISCARDED (bounded, per chunk) until EOF, so the
		//! connection closes with nothing queued. Closing while unread bytes sit on
		//! the socket sends RST, and an RST makes the peer's kernel throw away the
		//! typed refusal already in its receive buffer.
		bool draining = false;
	};

	void onNewConnection();
	void retireIdleClients();
	void onClientReadable(int fd);
	//! The socket is writable again: flush the tail of a reply that did not fit
	//! earlier (Client::pending). Defined in ControlServer.cpp beside sendBytes.
	void onClientWritable(int fd);
	//! Dispatch every complete line already in \p buffer. Returns false when a
	//! reply hit a REAL write error and the client was dropped (see sendBytes's
	//! contract).
	bool dispatchPendingLines(int fd, QByteArray& buffer);
	//! Refuse the ONE request line left in the buffer that passed
	//! MaxRequestLineBytes without ending, then retire the connection: \p closed
	//! says EOF is already in hand, so the client can be dropped at once.
	void refuseOverCapLine(int fd, bool closed);
	void dropClient(int fd);
	//! Q050-334.1 (ControlServerEvents.cpp): write this subscriber's queued events while its socket takes them.
	void flushClientEvents(int fd, quint64 connection);
	void postEventFlush(int fd, quint64 connection);
	//! BUGS 11.31: at the client cap, drop the peers whose sockets report they have hung up.
	void reapHungUpClients();
	//! new-p20-38 (round 3): true when fd's peer has hung up, detected without
	//! reading it (poll HUP/ERR, plus the old peek==0/fatal-error test for
	//! EOF-with-no-data portability). Live peers — idle or with queued data —
	//! are never candidates, so the sweep never reads or refreshes them.
	bool hangupCandidate(int fd) const;
	//! new-p20-38: drive one hangup candidate to removal through the normal
	//! readable handler, looping while each pass makes progress (consumes
	//! queued bytes or transitions to draining) so draining/over-cap tails
	//! are fully reaped within the accept activation.
	void processHungUpClient(int fd);
	//! Hand one whole reply line to \p fd: write what the socket takes now and
	//! queue the tail for onClientWritable. Returns false ONLY when the peer is
	//! gone (a real write error) - a full socket buffer is not an error, and a
	//! reply must never be truncated because the peer's buffer was small (macOS
	//! AF_UNIX buffers are 8 KiB; control.commands_list answers with far more).
	bool sendBytes(int fd, const QByteArray& bytes);

	//! Take ownership of a fd that is bound, pinned to mode 0600 and listening:
	//! record the inode this instance bound (so close() unlinks only that one),
	//! register the shutdown hook and start the accept notifier. Defined in
	//! ControlServerSocket.cpp beside listen().
	bool adoptListener(int fd, const QString& path, const QByteArray& nativePath);

	ControlRegistry* m_registry;
#if defined(Q_OS_WIN)
	//! One connection's event path: the outbox between the server's thread and its worker (Q050-334.1).
	struct Win32EventLink;
	//! The Windows transport: a named pipe behind the SAME JSON-RPC contract -
	//! the same framing, the same command ids, the same refusal shapes
	//! (CODE-9).  Defined in ControlServerWin32.cpp.
	//!
	//! listenWin32() creates the pipe namespace and the event the transport is
	//! cancellable through, registers the shutdown hook and starts the accept
	//! loop.  It returns the typed error KIND rather than reporting it, so the
	//! caller (listen(), in ControlServerSocket.cpp) reports it through the same
	//! `fail` lambda the POSIX path uses and a launcher reads the same refusal
	//! shape on both platforms.  closeWin32() stops the acceptor and joins every
	//! client thread: those joins are what make `this` safe to destroy.
	ControlErrorKind listenWin32(const QString& path, QString* detail);
	void closeWin32();
	//! Create the next pipe instance and wait for a client.  The wait is on a
	//! ConnectNamedPipe wait-handle and m_win32QuitEvent, never on a blocking
	//! ConnectNamedPipe: that is what lets closeWin32() stop this loop without
	//! closing a handle a thread is inside.  \p pipeName is a by-value copy made
	//! before the thread starts (cluster 4089): the loop never reads m_pipeName,
	//! so closeWin32() clearing that member cannot race it.
	void win32AcceptLoop(QString pipeName);
	//! Serve ONE accepted connection to its end: read lines, dispatch each
	//! complete one on the server's thread (win32Dispatch) and write its reply
	//! back. Owns its pipe handle. The acceptor marks its worker complete after
	//! this returns, then reaps it on a later accept; closeWin32() joins workers
	//! still present after stopping the acceptor.
	void win32ClientLoop(void* hPipe);
	//! Join and remove client workers that have completed, keeping the worker list
	//! bounded by MaxClients instead of retaining every historical connection.
	void reapWin32ClientThreads();
	//! Run dispatchLine() for one request line on the SERVER's thread and wait
	//! for the answer, bounded.  Empty when the instance started closing before
	//! the request could be answered.
	QByteArray win32Dispatch(const QByteArray& line, const std::shared_ptr<Win32EventLink>& link);
	//! Q050-334.1: on the server's thread, move this subscriber's queued events to its worker while the worker's
	//! outbox is empty, so a client that stops reading overflows the hub's bounded queue and nothing else.
	void win32PumpEvents(const std::shared_ptr<Win32EventLink>& link);
	//! The worker's half of the same: write what the pump left in the outbox and ask for more.
	bool win32WriteEvents(void* hPipe, void* hIoEvent, void* hQuitEvent, const std::shared_ptr<Win32EventLink>& link,
		quint64* idleDeadlineMs);
	//! Serve every COMPLETE line already in \p buffer, in wire order: dispatch it
	//! on the server's thread and write its reply back.  Returns false when the
	//! connection is over (the peer is gone, or the instance is closing).  The
	//! 1 MiB cap is applied here too, because a line that never ends is exactly
	//! what is left once every complete one is gone: \p overCap is set once that
	//! refusal has been sent, and the caller then reads and discards the rest.
	bool win32ServeBuffer(void* hPipe, void* hIoEvent, void* hQuitEvent, QByteArray& buffer,
		bool* overCap, quint64* idleDeadlineMs, const std::shared_ptr<Win32EventLink>& link);

	//! The full \\.\pipe\<name> this instance listens on; empty when it is not.
	QString m_pipeName;
	//! Set by closeWin32() and watched by every thread in the transport: it is
	//! how the acceptor and each client thread learn to stop, with no handle
	//! closed underneath them.
	std::atomic<bool> m_win32Quit{false};
	//! Non-null between listenWin32() and closeWin32(): what isListening()
	//! answers on this platform.
	std::atomic<bool> m_win32Listening{false};
	void* m_win32QuitEvent = nullptr;    // HANDLE, manual-reset
	void* m_win32ConnectEvent = nullptr; // HANDLE, manual-reset, the accept wait
	//! The accept loop's thread. Joins the body it ran last before starting
	//! another one: the loop can return on its own (CreateNamedPipeW failed) and
	//! clear m_win32Listening, and a retried listen() must not assign over the
	//! joinable thread it leaves behind (BUG 15).
	RestartableThread m_acceptThread;
	struct Win32ClientWorker
	{
		std::thread thread;
		std::atomic<bool> finished{false};
	};
	//! Active workers plus finished workers awaiting accept-loop reaping. The
	//! acceptor joins completed entries before counting toward MaxClients; after
	//! it is joined, closeWin32() joins whatever remains here.
	std::vector<std::unique_ptr<Win32ClientWorker>> m_win32ClientThreads;
#else
	int m_listenFd = -1;
	QSocketNotifier* m_notifier = nullptr;
#endif
	QString m_path;
	ControlErrorKind m_lastErrorKind = ControlErrorKind::None;
	//! The (device, inode) this instance bound with listen(), so close() can tell
	//! its own socket file from a replacement at the same path. quint64 rather than
	//! dev_t/ino_t: this header is cross-platform and those types are POSIX.
	quint64 m_boundDevice = 0;
	quint64 m_boundInode = 0;
	//! The id of the shutdown hook this instance registered (0 = none), so the
	//! destructor can un-register it: the hook closes THIS object's socket and
	//! must never outlive it (CODE-8).
	ControlRegistry::ShutdownHookId m_shutdownHookId = 0;
#ifdef LMMS_TESTING
	static std::atomic<StaleSocketRemovalTestHook> s_staleSocketRemovalTestHook;
	static std::atomic<void*> s_staleSocketRemovalTestContext;
#endif
	QHash<int, Client> m_clients;
	QTimer* m_clientSweep = nullptr;
};

} // namespace lmms

#endif // LMMS_CONTROL_SERVER_H
