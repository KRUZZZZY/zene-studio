/*
 * ControlServerStaleSocketRaceTest.cpp - a stale-socket verdict must not be
 * applied to whatever replaced the path after the verdict (cluster 5012).
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * distributed under the terms of the GNU General Public
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 * THE DEFECT. listen() classified the socket path first (a stale socket left
 * by a crashed instance may be unlinked and bound over), and openBoundSocket()
 * unlinked the path later, by name, without rechecking. Two instances
 * starting on the same stale path could both classify it stale; the first
 * unlinked, bound and listened; the second then unlinked the FIRST
 * instance's live socket and bound its own there, leaving the first
 * listening on a path nothing can reach.
 *
 * THE CONTRACT. Stale removal is conditional on the path still holding the
 * very (device, inode) that was classified stale. A different inode there -
 * live socket, regular file, anything - is refused typed `refused`, is not
 * unlinked, and is left exactly as it was. An unchanged stale socket is
 * still cleaned up and bound over (the ordinary crash-recovery path).
 *
 * DETERMINISM. The interleaving is injected through the LMMS_TESTING seam
 * ControlServer::setStaleSocketRemovalTestHook, which listen() invokes after
 * classification and before stale removal: the hook unlinks the stale socket
 * and puts the replacement at the path, synchronously on this thread. No
 * sleeps, no wall clock, no second process, no racing threads. Detection of
 * the seam fails closed (see StaleHookInstaller), so against a tree without
 * the seam this test fails at run time instead of failing to compile.
 */

#include "ControlRegistry.h"
#include "ControlServer.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

#include <type_traits>
#include <utility>

#if defined(Q_OS_UNIX)
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <optional>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

using namespace lmms;

namespace
{

struct ReadyStateReset
{
	~ReadyStateReset() { ControlRegistry::setReady(false); }
};

#if defined(Q_OS_UNIX)

//! The seam has the one shape every hook in this file uses.
using SwapHook = void (*)(void*);

//! Installs the listen() seam when ControlServer exposes it (LMMS_TESTING).
//! Against a tree without the seam - the unfixed one - install() reports
//! false and the slot fails its QVERIFY2 at run time, instead of the test
//! failing to compile in both states (the RemotePluginAudioPortsTest shape).
template<typename T, typename = void>
struct StaleHookInstaller
{
	static bool install(SwapHook, void*) { return false; }
	static void clear() {}
};

template<typename T>
struct StaleHookInstaller<T, std::void_t<decltype(T::setStaleSocketRemovalTestHook(nullptr, nullptr))>>
{
	static bool install(SwapHook hook, void* context)
	{
		T::setStaleSocketRemovalTestHook(hook, context);
		return true;
	}
	static void clear() { T::setStaleSocketRemovalTestHook(nullptr, nullptr); }
};

//! Clears the seam however the slot leaves (QVERIFY returns on failure).
struct HookClearer
{
	~HookClearer() { StaleHookInstaller<ControlServer>::clear(); }
};

//! An fd closed on destruction: the replacement listener outlives listen().
struct FdHolder
{
	int fd = -1;
	~FdHolder() { if (fd >= 0) { ::close(fd); } }
};

//! A temp directory pair whose socket path fits sockaddr_un::sun_path.
struct TempSocketPath
{
	QTemporaryDir primaryDir{QDir::tempPath() + QStringLiteral("/zs-XXXXXX")};
	std::optional<QTemporaryDir> fallbackDir;
	QString path;

	TempSocketPath()
	{
		path = primaryDir.filePath(QStringLiteral("stale.sock"));
		if (QFile::encodeName(path).size() >= 100)
		{
			fallbackDir.emplace(QStringLiteral("/tmp/zs-XXXXXX"));
			path = fallbackDir->filePath(QStringLiteral("stale.sock"));
		}
	}
	bool isValid() const
	{
		return primaryDir.isValid() && (!fallbackDir.has_value() || fallbackDir->isValid());
	}
};

//! What a seam hook leaves at the path, for the slot to assert on.
struct SwapContext
{
	QByteArray nativePath;
	FdHolder liveListener;
	quint64 liveDevice = 0;
	quint64 liveInode = 0;
	bool swapped = false;
};

//! (device, inode) of the socket file at \p nativePath, or false.
bool socketFileIdentity(const QByteArray& nativePath, quint64* device, quint64* inode)
{
	struct stat info;
	if (::lstat(nativePath.constData(), &info) != 0 || !S_ISSOCK(info.st_mode)) { return false; }
	*device = static_cast<quint64>(info.st_dev);
	*inode = static_cast<quint64>(info.st_ino);
	return true;
}

//! Leaves a crashed instance's socket file at \p path: bound, then closed.
bool makeStaleSocket(const QByteArray& nativePath)
{
	const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0) { return false; }
	sockaddr_un address{};
	address.sun_family = AF_UNIX;
	if (nativePath.size() >= static_cast<qsizetype>(sizeof(address.sun_path))
		|| std::strlen(nativePath.constData()) >= sizeof(address.sun_path))
	{
		::close(fd);
		return false;
	}
	std::memcpy(address.sun_path, nativePath.constData(), static_cast<size_t>(nativePath.size()));
	const bool bound = ::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0;
	::close(fd);
	return bound;
}

//! socket()+bind()+listen() at \p nativePath into \p holder; records identity.
bool bindListeningSocket(const QByteArray& nativePath, SwapContext* context)
{
	const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0) { return false; }
	sockaddr_un address{};
	address.sun_family = AF_UNIX;
	std::memcpy(address.sun_path, nativePath.constData(), static_cast<size_t>(nativePath.size()));
	if (::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0
		|| ::listen(fd, 8) != 0)
	{
		::close(fd);
		return false;
	}
	context->liveListener.fd = fd;
	return socketFileIdentity(nativePath, &context->liveDevice, &context->liveInode);
}

//! The seam, live case: the "first instance" unlinks the stale socket, binds
//! its own there and listens - exactly the interleaving in the finding.
void swapStaleForLiveListener(void* rawContext)
{
	auto* context = static_cast<SwapContext*>(rawContext);
	::unlink(context->nativePath.constData());
	context->swapped = bindListeningSocket(context->nativePath, context);
}

//! The seam, third-party case: the stale socket is replaced by a regular
//! file carrying a payload the startup must not destroy.
void swapStaleForRegularFile(void* rawContext)
{
	auto* context = static_cast<SwapContext*>(rawContext);
	const QByteArray payload("IMPORTANT PROJECT DATA\n");
	::unlink(context->nativePath.constData());
	const int fd = ::open(context->nativePath.constData(), O_CREAT | O_EXCL | O_WRONLY, 0644);
	if (fd < 0) { return; }
	const ssize_t written = ::write(fd, payload.constData(), static_cast<size_t>(payload.size()));
	::close(fd);
	context->swapped = written == static_cast<ssize_t>(payload.size());
}

//! True when a client can still connect to the replacement listener and the
//! listener still accepts it. connect() completes against the kernel queue,
//! so accept() on the same thread afterwards is not a race.
bool listenerStillAccepts(int listenFd, int flags, const QByteArray& nativePath)
{
	FdHolder client;
	client.fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
	if (client.fd < 0) { return false; }
	sockaddr_un address{};
	address.sun_family = AF_UNIX;
	std::memcpy(address.sun_path, nativePath.constData(), static_cast<size_t>(nativePath.size()));
	if (::connect(client.fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0)
	{
		return false;
	}
	if (::fcntl(listenFd, F_SETFL, flags | O_NONBLOCK) != 0) { return false; }
	const int accepted = ::accept(listenFd, nullptr, nullptr);
	if (accepted < 0) { return false; }
	::close(accepted);
	return true;
}

int socketFlags(int fd)
{
	return ::fcntl(fd, F_GETFL, 0);
}

#endif // defined(Q_OS_UNIX)

} // namespace

class ControlServerStaleSocketRaceTest : public QObject
{
	Q_OBJECT
private Q_SLOTS:
	void staleReplacedByLiveListenerIsNotUnlinked();
	void staleReplacedByRegularFileSurvives();
	void unchangedStaleSocketIsStillCleanedUp();
};

#if defined(Q_OS_UNIX)

void ControlServerStaleSocketRaceTest::staleReplacedByLiveListenerIsNotUnlinked()
{
	ControlRegistry::setReady(true);
	ReadyStateReset readyReset;

	TempSocketPath temp;
	QVERIFY2(temp.isValid(), "no temporary directory for the socket path");
	const QByteArray nativePath = QFile::encodeName(temp.path);
	QVERIFY(makeStaleSocket(nativePath));
	quint64 staleDevice = 0;
	quint64 staleInode = 0;
	QVERIFY(socketFileIdentity(nativePath, &staleDevice, &staleInode));

	SwapContext context;
	context.nativePath = nativePath;
	QVERIFY2(StaleHookInstaller<ControlServer>::install(&swapStaleForLiveListener, &context),
		"the ControlServer stale-removal test seam is missing: the interleaving "
		"cannot be injected, so the race cannot be exercised");
	HookClearer hookClearer;

	ControlServer server(ControlRegistry::instance());
	QString error;
	QVERIFY2(!server.listen(temp.path, &error),
		"listen() bound over a live socket that replaced the classified stale "
		"socket after classification");
	QVERIFY(context.swapped);
	QVERIFY(!error.isEmpty());
	QVERIFY(server.lastErrorKind() == ControlErrorKind::Refused);
	QVERIFY(!server.isListening());

	// The replacement is the same file, still listening, still reachable.
	quint64 device = 0;
	quint64 inode = 0;
	QVERIFY(socketFileIdentity(nativePath, &device, &inode));
	QCOMPARE(inode, context.liveInode);
	QVERIFY(inode != staleInode);
	QVERIFY(listenerStillAccepts(context.liveListener.fd, socketFlags(context.liveListener.fd), nativePath));

	// And our refused startup owns nothing at the path: close() touches nothing.
	server.close();
	QVERIFY(socketFileIdentity(nativePath, &device, &inode));
	QCOMPARE(inode, context.liveInode);
}

void ControlServerStaleSocketRaceTest::staleReplacedByRegularFileSurvives()
{
	ControlRegistry::setReady(true);
	ReadyStateReset readyReset;

	TempSocketPath temp;
	QVERIFY2(temp.isValid(), "no temporary directory for the socket path");
	const QByteArray nativePath = QFile::encodeName(temp.path);
	QVERIFY(makeStaleSocket(nativePath));

	QByteArray payload("IMPORTANT PROJECT DATA\n");
	SwapContext context;
	context.nativePath = nativePath;
	QVERIFY2(StaleHookInstaller<ControlServer>::install(&swapStaleForRegularFile, &context),
		"the ControlServer stale-removal test seam is missing: the interleaving "
		"cannot be injected, so the race cannot be exercised");
	HookClearer hookClearer;

	ControlServer server(ControlRegistry::instance());
	QString error;
	QVERIFY2(!server.listen(temp.path, &error),
		"listen() unlinked a regular file that replaced the classified stale "
		"socket after classification");
	QVERIFY(context.swapped);
	QVERIFY(server.lastErrorKind() == ControlErrorKind::Refused);

	struct stat info;
	QVERIFY(::lstat(nativePath.constData(), &info) == 0);
	QVERIFY(S_ISREG(info.st_mode));
	QFile file(temp.path);
	QVERIFY(file.open(QIODevice::ReadOnly));
	QCOMPARE(file.readAll(), payload);
}

void ControlServerStaleSocketRaceTest::unchangedStaleSocketIsStillCleanedUp()
{
	ControlRegistry::setReady(true);
	ReadyStateReset readyReset;

	TempSocketPath temp;
	QVERIFY2(temp.isValid(), "no temporary directory for the socket path");
	const QByteArray nativePath = QFile::encodeName(temp.path);
	QVERIFY(makeStaleSocket(nativePath));
	quint64 staleDevice = 0;
	quint64 staleInode = 0;
	QVERIFY(socketFileIdentity(nativePath, &staleDevice, &staleInode));

	ControlServer server(ControlRegistry::instance());
	QString error;
	QVERIFY2(server.listen(temp.path, &error), qPrintable(error));
	QVERIFY(server.isListening());

	quint64 device = 0;
	quint64 inode = 0;
	QVERIFY(socketFileIdentity(nativePath, &device, &inode));
	QVERIFY(inode != staleInode);

	// close() still unlinks only the socket THIS instance bound.
	server.close();
	struct stat info;
	QVERIFY(::lstat(nativePath.constData(), &info) != 0 && errno == ENOENT);
}

#else // !defined(Q_OS_UNIX)
// The control socket is AF_UNIX; listen() refuses before any path handling on
// this platform, so the stale-socket interleaving does not exist here.
void ControlServerStaleSocketRaceTest::staleReplacedByLiveListenerIsNotUnlinked() {}
void ControlServerStaleSocketRaceTest::staleReplacedByRegularFileSurvives() {}
void ControlServerStaleSocketRaceTest::unchangedStaleSocketIsStillCleanedUp() {}
#endif

QTEST_GUILESS_MAIN(ControlServerStaleSocketRaceTest)
#include "ControlServerStaleSocketRaceTest.moc"
