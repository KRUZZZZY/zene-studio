/*
 * ControlServerDrainTest.cpp - the per-activation drain bound of ControlServer.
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
 * THE CONTRACT UNDER TEST: one readable activation of a client's socket reads
 * at most ControlServer::DrainBytesPerActivation bytes. A peer that keeps its
 * socket full must not hold the event loop inside one drain; whatever is left
 * waits for the next activation.
 *
 * The path is the real one: a ControlServer's QSocketNotifier -> onClientReadable
 * -> drainPeer, driven by a real AF_UNIX peer. One QCoreApplication::processEvents
 * call is one activation, and the bytes the peer can write right after it are the
 * bytes that activation consumed. There are no sleeps and no wall-clock deadlines:
 * every loop is capped in iterations.
 */

#include "ControlRegistry.h"

// The cap-sweep deadline case reads the accepted clients' stored deadlines,
// which are private state. The same `#define private public` seam
// ControlShutdownHookTest uses, undone right after this header.
#define private public
#include "ControlServer.h"
#undef private

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSocketNotifier>
#include <QTemporaryDir>
#include <QtTest>

#if defined(Q_OS_UNIX)
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <optional>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <utility>
#include <vector>
#endif

using namespace lmms;

namespace
{

struct ReadyStateReset
{
	~ReadyStateReset() { ControlRegistry::setReady(false); }
};

#if defined(Q_OS_UNIX)

//! Upper bound on every loop in the test. A loop that never reaches its condition
//! fails the test; it does not wait on a clock.
constexpr int MaxActivations = 4096;
//! Upper bound on write attempts while filling one peer's send queue.
constexpr int MaxWritesPerFill = 1 << 16;
//! Bytes handed to each send() while filling; the kernel takes what it can.
constexpr int WriteChunkBytes = 64 * 1024;
//! Slack above the bound that one activation may consume (kernel accounting).
constexpr qint64 ConsumedSlackBytes = 8192;
//! Text the server writes back for an over-cap request line.
constexpr char RefusalText[] = "the request line exceeds";

#if defined(MSG_NOSIGNAL)
constexpr int SendFlags = MSG_NOSIGNAL;
#else
constexpr int SendFlags = 0;
#endif

struct TestSocket
{
	int fd = -1;
	~TestSocket() { if (fd >= 0) { ::close(fd); } }
};

struct WriteResult
{
	qint64 bytes = 0;
	int error = 0; // non-zero: a write failed for a reason other than a full queue
};

//! Writes unterminated data until the kernel refuses more. Never blocks.
WriteResult writeUntilWouldBlock(int fd)
{
	const QByteArray chunk(WriteChunkBytes, 'x');
	WriteResult result;
	for (int attempt = 0; attempt < MaxWritesPerFill; ++attempt)
	{
		const ssize_t n = ::send(fd, chunk.constData(), static_cast<size_t>(chunk.size()), SendFlags);
		if (n > 0)
		{
			result.bytes += n;
			continue;
		}
		if (n < 0 && errno == EINTR)
		{
			continue;
		}
		if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)
		{
			result.error = errno;
		}
		return result;
	}
	return result;
}

void receiveUntilEof(int fd, QByteArray& received, bool& sawEof, int& receiveError)
{
	for (int i = 0; i < MaxActivations && !sawEof && receiveError == 0; ++i)
	{
		QCoreApplication::processEvents(QEventLoop::AllEvents);
		char buffer[4096];
		const ssize_t n = ::recv(fd, buffer, sizeof(buffer), 0);
		if (n > 0)
		{
			received.append(buffer, static_cast<qsizetype>(n));
		}
		else if (n == 0)
		{
			sawEof = true;
		}
		else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
		{
			receiveError = errno;
		}
	}
}

//! One accepted connection's notifiers (found via findChildren so a test can
//! hold that client's read callback off — the ordering under test).
struct ClientSurface
{
	int fd = -1;
	QSocketNotifier* readNotifier = nullptr;
	QSocketNotifier* writeNotifier = nullptr;
};

//! Clients own BOTH notifiers; the listener owns only a read one, which is
//! how clients are identified here without a listen-fd accessor.
QVector<ClientSurface> clientSurfacesOf(const ControlServer& server)
{
	QHash<int, ClientSurface> byFd;
	for (QSocketNotifier* notifier : server.findChildren<QSocketNotifier*>())
	{
		ClientSurface& surface = byFd[notifier->socket()];
		surface.fd = notifier->socket();
		if (notifier->type() == QSocketNotifier::Read) { surface.readNotifier = notifier; }
		else { surface.writeNotifier = notifier; }
	}
	QVector<ClientSurface> surfaces;
	for (const ClientSurface& surface : byFd)
	{
		if (surface.readNotifier && surface.writeNotifier) { surfaces.append(surface); }
	}
	return surfaces;
}

void setClientNotifiersEnabled(const QVector<ClientSurface>& surfaces, bool enabled)
{
	for (const ClientSurface& surface : surfaces)
	{
		if (surface.readNotifier) { surface.readNotifier->setEnabled(enabled); }
		if (surface.writeNotifier) { surface.writeNotifier->setEnabled(enabled); }
	}
}

//! One raw client socket; -1 on failure.
int connectClient(const QByteArray& nativePath)
{
	int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0) { return -1; }
	sockaddr_un address{};
	address.sun_family = AF_UNIX;
	if (nativePath.size() >= static_cast<qsizetype>(sizeof(address.sun_path)))
	{
		::close(fd);
		return -1;
	}
	std::memcpy(address.sun_path, nativePath.constData(), static_cast<size_t>(nativePath.size() + 1));
	if (::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0)
	{
		::close(fd);
		return -1;
	}
	const int flags = ::fcntl(fd, F_GETFL, 0);
	if (flags >= 0) { ::fcntl(fd, F_SETFL, flags | O_NONBLOCK); }
	return fd;
}

//! Non-blocking send of \p bytes; true when all of them went out.
bool sendAll(int fd, const QByteArray& bytes)
{
	qsizetype sent = 0;
	for (int i = 0; i < MaxActivations && sent < bytes.size(); ++i)
	{
		const ssize_t n = ::send(fd, bytes.constData() + sent,
			static_cast<size_t>(bytes.size() - sent), SendFlags);
		if (n > 0) { sent += n; continue; }
		if (n < 0 && errno == EINTR) { continue; }
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
		{
			QCoreApplication::processEvents(QEventLoop::AllEvents);
			continue;
		}
		return false;
	}
	return sent == bytes.size();
}

//! Scans whole lines already in \p received for the reply to \p id. -1 means
//! "not seen yet"; otherwise the reply's ok flag (0/1).
int pingReplyOk(QByteArray& received, int id)
{
	for (;;)
	{
		const int newline = received.indexOf('\n');
		if (newline < 0) { return -1; }
		const QByteArray line = received.left(newline);
		received.remove(0, newline + 1);
		const QJsonObject reply = QJsonDocument::fromJson(line).object();
		if (reply.value(QStringLiteral("id")).toInt(-2) == id)
		{
			return reply.value(QStringLiteral("ok")).toBool(false) ? 1 : 0;
		}
	}
}

//! Sends one ping (\p id); true only when its ok:true reply arrives.
bool pingRoundTrip(int fd, int id)
{
	const QByteArray request = QByteArrayLiteral("{\"id\":") + QByteArray::number(id)
		+ QByteArrayLiteral(",\"cmd\":\"control.ping\",\"args\":{},\"proto\":1}\n");
	if (!sendAll(fd, request)) { return false; }
	QByteArray received;
	for (int i = 0; i < MaxActivations; ++i)
	{
		QCoreApplication::processEvents(QEventLoop::AllEvents);
		char chunk[4096];
		const ssize_t n = ::recv(fd, chunk, sizeof(chunk), MSG_DONTWAIT);
		if (n > 0)
		{
			received.append(chunk, static_cast<qsizetype>(n));
			const int ok = pingReplyOk(received, id);
			if (ok >= 0) { return ok == 1; }
		}
		else if (n == 0)
		{
			return false; // EOF: refused or dropped
		}
		else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
		{
			return false;
		}
	}
	return false;
}

#endif

} // namespace

class ControlServerDrainTest : public QObject
{
	Q_OBJECT
private Q_SLOTS:
	void drainIsBoundedPerActivation();
	void hungUpClientsAreReapedAtTheCap();
	void liveClientsStillRefuseThe65th();
	void capSweepPreservesIdleDeadlines();
};

void ControlServerDrainTest::drainIsBoundedPerActivation()
{
#if !defined(Q_OS_UNIX)
	QSKIP("the control socket is AF_UNIX only; listen() refuses on this platform");
#else
	ControlRegistry::setReady(true);
	ReadyStateReset readyStateReset;
	ControlRegistry* registry = ControlRegistry::instance();

	// The socket path must fit sun_path (108 bytes on Linux). Use the harness temp
	// directory when it does; otherwise fall back to a short directory under /tmp.
	QTemporaryDir primaryDir(QDir::tempPath() + QStringLiteral("/zd-XXXXXX"));
	QVERIFY2(primaryDir.isValid(), "no temporary directory for the socket path");
	QString path = primaryDir.filePath(QStringLiteral("drain.sock"));
	std::optional<QTemporaryDir> fallbackDir;
	if (QFile::encodeName(path).size() >= 100)
	{
		fallbackDir.emplace(QStringLiteral("/tmp/zd-XXXXXX"));
		QVERIFY2(fallbackDir->isValid(), "no /tmp directory for the socket path");
		path = fallbackDir->filePath(QStringLiteral("drain.sock"));
	}

	ControlServer server(registry);
	QString error;
	QVERIFY2(server.listen(path, &error), qPrintable(error));

	TestSocket client;
	client.fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
	QVERIFY(client.fd >= 0);
	int sendBufferBytes = 4 * 1024 * 1024;
	QVERIFY(::setsockopt(client.fd, SOL_SOCKET, SO_SNDBUF, &sendBufferBytes, sizeof(sendBufferBytes)) == 0);
	sockaddr_un address{};
	address.sun_family = AF_UNIX;
	const QByteArray nativePath = QFile::encodeName(path);
	QVERIFY(nativePath.size() < static_cast<qsizetype>(sizeof(address.sun_path)));
	std::memcpy(address.sun_path, nativePath.constData(), static_cast<size_t>(nativePath.size() + 1));
	QVERIFY(::connect(client.fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
	const int flags = ::fcntl(client.fd, F_GETFL, 0);
	QVERIFY(flags >= 0);
	QVERIFY(::fcntl(client.fd, F_SETFL, flags | O_NONBLOCK) == 0);

	// (b) An unterminated request line past the cap. The server refuses it and
	// keeps draining the peer. Peek, do not read, so the refusal stays queued.
	const QByteArray refusal(RefusalText);
	bool refusalSeen = false;
	for (int i = 0; i < MaxActivations && !refusalSeen; ++i)
	{
		const WriteResult pushed = writeUntilWouldBlock(client.fd);
		QVERIFY2(pushed.error == 0, "a write to the control socket failed before the refusal");
		QCoreApplication::processEvents(QEventLoop::AllEvents);
		char peek[4096];
		const ssize_t peeked = ::recv(client.fd, peek, sizeof(peek), MSG_PEEK);
		refusalSeen = peeked > 0 && QByteArray(peek, static_cast<qsizetype>(peeked)).contains(refusal);
	}
	QVERIFY2(refusalSeen, "the server never refused the over-cap request line");

	// (c) Fill the peer's send queue with no activation in between.
	const WriteResult fill = writeUntilWouldBlock(client.fd);
	QVERIFY2(fill.error == 0, "a write to the control socket failed while filling");
	qInfo() << "fill bytes:" << fill.bytes
		<< "DrainBytesPerActivation:" << static_cast<int>(ControlServer::DrainBytesPerActivation);
	QVERIFY2(fill.bytes >= 2 * ControlServer::DrainBytesPerActivation,
		qPrintable(QStringLiteral("fill = %1 bytes; the test needs >= 2 * DrainBytesPerActivation = %2")
			.arg(fill.bytes).arg(2 * ControlServer::DrainBytesPerActivation)));

	// (d) One activation, then the peer refills the queue. The bytes it can write
	// after that are what the single activation consumed. (e) repeats it with the
	// peer still supplying data. After round 0 the queue is already full again, so
	// a separate refill step would add nothing; each later round is the activation
	// plus the refill that follows it.
	constexpr int Rounds = 4;
	for (int round = 0; round < Rounds; ++round)
	{
		QCoreApplication::processEvents(QEventLoop::AllEvents);
		const WriteResult consumed = writeUntilWouldBlock(client.fd);
		QVERIFY2(consumed.error == 0, "a write to the control socket failed after the activation");
		qInfo() << "round" << round << "consumed bytes:" << consumed.bytes;
		QVERIFY2(consumed.bytes > 0, "one activation consumed nothing from a full queue");
		QVERIFY2(consumed.bytes <= ControlServer::DrainBytesPerActivation + ConsumedSlackBytes,
			qPrintable(QStringLiteral(
				"round %1: consumed = %2 bytes in ONE activation; limit = DrainBytesPerActivation (%3) + %4")
				.arg(round).arg(consumed.bytes)
				.arg(ControlServer::DrainBytesPerActivation).arg(ConsumedSlackBytes)));
	}

	// (f) Normal path: the peer finishes its write side. The server keeps draining
	// until the FIN, then drops the client. The refusal must still be readable,
	// and the end must be a clean EOF, never ECONNRESET.
	QVERIFY(::shutdown(client.fd, SHUT_WR) == 0);
	QByteArray received;
	bool sawEof = false;
	int receiveError = 0;
	receiveUntilEof(client.fd, received, sawEof, receiveError);
	QVERIFY2(receiveError != ECONNRESET, "the server reset the connection instead of closing it cleanly");
	QVERIFY2(receiveError == 0, qPrintable(QStringLiteral("recv failed with errno %1").arg(receiveError)));
	QVERIFY2(sawEof, "the server never closed the connection after the peer's FIN");
	QVERIFY2(received.contains(refusal), "the refusal line was not readable before EOF");
#endif
}

//! new-p20-38: 64 peers send a byte and close before their read callbacks run;
//! a 65th connection must still be admitted (the dead slots reaped at the cap).
void ControlServerDrainTest::hungUpClientsAreReapedAtTheCap()
{
#if !defined(Q_OS_UNIX)
	// Omitted off-POSIX (no equivalent race there; no skip is added).
#else
	ControlRegistry::setReady(true);
	ReadyStateReset readyStateReset;
	ControlRegistry* registry = ControlRegistry::instance();
	if (!registry->hasCommand(QStringLiteral("control.ping"))) { registerControlGroupCommands(*registry); }
	QVERIFY(registry->hasCommand(QStringLiteral("control.ping")));

	QTemporaryDir primaryDir(QDir::tempPath() + QStringLiteral("/zd-XXXXXX"));
	QVERIFY2(primaryDir.isValid(), "no temporary directory for the socket path");
	QString path = primaryDir.filePath(QStringLiteral("cap.sock"));
	std::optional<QTemporaryDir> fallbackDir;
	if (QFile::encodeName(path).size() >= 100)
	{
		fallbackDir.emplace(QStringLiteral("/tmp/zd-XXXXXX"));
		QVERIFY2(fallbackDir->isValid(), "no /tmp directory for the socket path");
		path = fallbackDir->filePath(QStringLiteral("cap.sock"));
	}
	const QByteArray nativePath = QFile::encodeName(path);

	ControlServer server(registry);
	QString error;
	QVERIFY2(server.listen(path, &error), qPrintable(error));

	// Fill all 64 slots and prove each one answers (normal path).
	std::vector<int> peers;
	for (int i = 0; i < ControlServer::MaxClients; ++i)
	{
		const int fd = connectClient(nativePath);
		QVERIFY2(fd >= 0, "connect refused while filling the cap");
		peers.push_back(fd);
	}
	for (int i = 0; i < ControlServer::MaxClients; ++i)
	{
		QVERIFY2(pingRoundTrip(peers[static_cast<size_t>(i)], 1000 + i),
			"a peer inside the cap did not answer control.ping");
	}

	// Hold off the 64 read callbacks: only the listener activation may act.
	const QVector<ClientSurface> surfaces = clientSurfacesOf(server);
	QCOMPARE(surfaces.size(), ControlServer::MaxClients);
	setClientNotifiersEnabled(surfaces, false);

	// Each peer sends one byte and closes (queued data hides the EOF).
	for (int fd : peers)
	{
		QVERIFY2(sendAll(fd, QByteArrayLiteral("x")), "failed to queue the hiding byte");
		QVERIFY(::close(fd) == 0);
	}
	peers.clear();

	// The 65th connects; one activation runs the accept path at the cap.
	const int latecomer = connectClient(nativePath);
	QVERIFY2(latecomer >= 0, "the 65th connect() itself failed");
	QCoreApplication::processEvents(QEventLoop::AllEvents);

	setClientNotifiersEnabled(surfaces, true);
	QVERIFY2(pingRoundTrip(latecomer, 7777),
		"the 65th peer was refused: hung-up clients holding slots were not reaped at the cap");
	::close(latecomer);
#endif
}

//! Negative control for new-p20-38: 64 LIVE idle peers must still refuse the
//! 65th, so the reap cannot become a blanket eviction at the cap.
void ControlServerDrainTest::liveClientsStillRefuseThe65th()
{
#if !defined(Q_OS_UNIX)
	// Omitted off-POSIX (see hungUpClientsAreReapedAtTheCap).
#else
	ControlRegistry::setReady(true);
	ReadyStateReset readyStateReset;
	ControlRegistry* registry = ControlRegistry::instance();
	if (!registry->hasCommand(QStringLiteral("control.ping"))) { registerControlGroupCommands(*registry); }
	QVERIFY(registry->hasCommand(QStringLiteral("control.ping")));

	QTemporaryDir primaryDir(QDir::tempPath() + QStringLiteral("/zd-XXXXXX"));
	QVERIFY2(primaryDir.isValid(), "no temporary directory for the socket path");
	QString path = primaryDir.filePath(QStringLiteral("cap.sock"));
	std::optional<QTemporaryDir> fallbackDir;
	if (QFile::encodeName(path).size() >= 100)
	{
		fallbackDir.emplace(QStringLiteral("/tmp/zd-XXXXXX"));
		QVERIFY2(fallbackDir->isValid(), "no /tmp directory for the socket path");
		path = fallbackDir->filePath(QStringLiteral("cap.sock"));
	}
	const QByteArray nativePath = QFile::encodeName(path);

	ControlServer server(registry);
	QString error;
	QVERIFY2(server.listen(path, &error), qPrintable(error));

	std::vector<int> peers;
	for (int i = 0; i < ControlServer::MaxClients; ++i)
	{
		const int fd = connectClient(nativePath);
		QVERIFY2(fd >= 0, "connect refused while filling the cap");
		peers.push_back(fd);
	}
	for (int i = 0; i < ControlServer::MaxClients; ++i)
	{
		QVERIFY2(pingRoundTrip(peers[static_cast<size_t>(i)], 2000 + i),
			"a live peer inside the cap did not answer control.ping");
	}

	const int latecomer = connectClient(nativePath);
	QVERIFY2(latecomer >= 0, "the 65th connect() itself failed");
	QVERIFY2(!pingRoundTrip(latecomer, 8888),
		"a 65th peer was admitted past MaxClients alongside 64 live peers");
	::close(latecomer);
	for (int fd : peers) { ::close(fd); }
#endif
}

//! Fill every slot of \p server with live ping-answering peers; empty on failure.
std::vector<int> fillCapWithLivePeers(ControlServer& server, const QByteArray& nativePath, int firstId)
{
	std::vector<int> peers;
	for (int i = 0; i < ControlServer::MaxClients; ++i)
	{
		const int fd = connectClient(nativePath);
		if (fd < 0) { return {}; }
		peers.push_back(fd);
	}
	for (int i = 0; i < ControlServer::MaxClients; ++i)
	{
		if (!pingRoundTrip(peers[static_cast<size_t>(i)], firstId + i)) { return {}; }
	}
	Q_ASSERT(server.m_clients.size() == static_cast<qsizetype>(ControlServer::MaxClients));
	return peers;
}

//! Queue one complete control.ping (not yet read by the server) on each peer.
bool queueHeldPings(const std::vector<int>& peers, int firstId)
{
	for (int i = 0; i < static_cast<int>(peers.size()); ++i)
	{
		const QByteArray request = QByteArrayLiteral("{\"id\":") + QByteArray::number(firstId + i)
			+ QByteArrayLiteral(",\"cmd\":\"control.ping\",\"args\":{},\"proto\":1}\n");
		if (!sendAll(peers[static_cast<size_t>(i)], request)) { return false; }
	}
	return true;
}

bool noReplyYet(int fd)
{
	char probeByte = 0;
	return ::recv(fd, &probeByte, 1, MSG_PEEK | MSG_DONTWAIT) < 0
		&& (errno == EAGAIN || errno == EWOULDBLOCK);
}
bool waitForRefusal(int latecomer)
{
	for (int i = 0; i < MaxActivations; ++i)
	{
		QCoreApplication::processEvents(QEventLoop::AllEvents);
		char probeByte = 0;
		if (::recv(latecomer, &probeByte, 1, MSG_PEEK | MSG_DONTWAIT) == 0) { return true; }
	}
	return false;
}

//! Round-3 regression: an excess connection at the cap must not refresh live
//! peers' idle deadlines or dispatch their queued lines. All 64 peers are
//! live with a queued ping held off; deadlines are poisoned to 1 (the
//! `#define private public` seam above); the sweep is driven directly; no
//! deadline may move and no ping may dispatch. A peek-driven sweep fails
//! here; the original peek-only sweep fails the hung-up test instead.
void ControlServerDrainTest::capSweepPreservesIdleDeadlines()
{
#if !defined(Q_OS_UNIX)
	// Omitted off-POSIX (see hungUpClientsAreReapedAtTheCap).
#else
	ControlRegistry::setReady(true);
	ReadyStateReset readyStateReset;
	ControlRegistry* registry = ControlRegistry::instance();
	if (!registry->hasCommand(QStringLiteral("control.ping"))) { registerControlGroupCommands(*registry); }
	QVERIFY(registry->hasCommand(QStringLiteral("control.ping")));

	QTemporaryDir primaryDir(QDir::tempPath() + QStringLiteral("/zd-XXXXXX"));
	QVERIFY2(primaryDir.isValid(), "no temporary directory for the socket path");
	QString path = primaryDir.filePath(QStringLiteral("cap.sock"));
	std::optional<QTemporaryDir> fallbackDir;
	if (QFile::encodeName(path).size() >= 100)
	{
		fallbackDir.emplace(QStringLiteral("/tmp/zd-XXXXXX"));
		QVERIFY2(fallbackDir->isValid(), "no /tmp directory for the socket path");
		path = fallbackDir->filePath(QStringLiteral("cap.sock"));
	}
	// (nativePath/server setup unchanged below)
	const QByteArray nativePath = QFile::encodeName(path);

	ControlServer server(registry);
	QString error;
	QVERIFY2(server.listen(path, &error), qPrintable(error));

	const std::vector<int> peers = fillCapWithLivePeers(server, nativePath, 3000);
	QVERIFY2(peers.size() == static_cast<size_t>(ControlServer::MaxClients),
		"could not fill the cap with live ping-answering peers");
	QCOMPARE(server.m_clients.size(), ControlServer::MaxClients);

	// Hold read callbacks off, then queue one complete ping per peer.
	const QVector<ClientSurface> surfaces = clientSurfacesOf(server);
	QCOMPARE(surfaces.size(), ControlServer::MaxClients);
	setClientNotifiersEnabled(surfaces, false);
	QVERIFY2(queueHeldPings(peers, 5000), "failed to queue a live peer's ping");

	// Poison deadlines, then drive the sweep directly (accept delivery is
	// coalesced by the event loop, so it would be timing dependent).
	for (auto it = server.m_clients.begin(); it != server.m_clients.end(); ++it)
	{
		it->deadlineMs = 1;
	}
	server.reapHungUpClients();

	// A correct sweep touched nothing: no deadline moved, nothing dispatched.
	QCOMPARE(server.m_clients.size(), ControlServer::MaxClients);
	for (auto it = server.m_clients.cbegin(); it != server.m_clients.cend(); ++it)
	{
		QCOMPARE(it->deadlineMs, qint64{1});
	}
	for (int fd : peers)
	{
		QVERIFY2(noReplyYet(fd),
			"a live peer's queued ping was dispatched during the cap sweep");
	}

	// The 65th is refused at accept, still without touching the 64.
	const int latecomer = connectClient(nativePath);
	QVERIFY2(latecomer >= 0, "the 65th connect() itself failed");
	QVERIFY2(waitForRefusal(latecomer),
		"the 65th peer was left hanging instead of refused at the cap");
	::close(latecomer);
	QCOMPARE(server.m_clients.size(), ControlServer::MaxClients);
	for (auto it = server.m_clients.cbegin(); it != server.m_clients.cend(); ++it)
	{
		QCOMPARE(it->deadlineMs, qint64{1});
	}
	setClientNotifiersEnabled(surfaces, true);
	for (int fd : peers) { ::close(fd); }
#endif
}

QTEST_GUILESS_MAIN(ControlServerDrainTest)
#include "ControlServerDrainTest.moc"
