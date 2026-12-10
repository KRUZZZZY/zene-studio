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
 * THE CONTRACT. Stale removal is an atomic rename-claim: the entry at the
 * path is moved to a unique claim name in the same directory, checked there
 * (same (device, inode) as classified, still no live listener), and only
 * that claim name is unlinked. A different inode there - live socket,
 * regular file, anything, whenever it arrived - is restored and refused
 * typed `refused`, never unlinked. An unchanged stale socket is still
 * cleaned up and bound over (the ordinary crash-recovery path). A bare
 * check-then-unlink-by-name is NOT the contract: it leaves the window
 * between the final check and the unlink wide open to a replacement.
 *
 * DETERMINISM. Two synchronous injectors, both on this thread, no sleeps,
 * no wall clock, no second process, no racing threads:
 *   1. the LMMS_TESTING seam ControlServer::setStaleSocketRemovalTestHook —
 *      stage 0 after classification, stage 1 after the final check passes,
 *      immediately before the unlink;
 *   2. on Linux, a --wrap=unlink interposer in this test binary (see
 *      ZENE_STALE_RACE_WRAP_UNLINK in tests/CMakeLists.txt) that injects at
 *      the first unlink() the product performs during listen(). It lives
 *      entirely in the test, so it still injects when the product seam is
 *      reversed away with the fix — the reversed-product run then fails on
 *      the behaviour (listen() succeeding over the replacement), not on a
 *      missing hook.
 * listen() runs unconditionally in every slot: injection failure can never
 * abort a slot before the product behaviour under test is exercised.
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

//! The seam has the one shape every hook in this file uses (context, stage).
using SwapHook = void (*)(void*, int);

void clearInjection();

//! Installs the listen() seam when ControlServer exposes it (LMMS_TESTING).
//! install() returning false (tree without the seam) never aborts a slot:
//! callers ignore the result and always run listen(), so a reversed-product
//! run fails on the listen() outcome. Detection exists only so this file
//! compiles both with and without the seam.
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

//! Clears every injector however the slot leaves (QVERIFY returns on failure).
struct HookClearer
{
	~HookClearer() { clearInjection(); }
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

//! What an injector leaves at the path, for the slot to assert on.
struct SwapContext
{
	QByteArray nativePath;
	FdHolder liveListener;
	quint64 liveDevice = 0;
	quint64 liveInode = 0;
	bool swapped = false;
	int wantStage = 0;       //!< seam stage at which to inject (0 or 1)
	int replacementKind = 0; //!< 0 = live listener, 1 = regular file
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

//! The replacement, live case: the "first instance" unlinks the stale
//! socket, binds its own there and listens - the interleaving in the finding.
void performLiveSwap(SwapContext* context)
{
	::unlink(context->nativePath.constData());
	context->swapped = bindListeningSocket(context->nativePath, context);
}

//! The replacement, third-party case: the stale socket is replaced by a
//! regular file carrying a payload the startup must not destroy.
void performFileSwap(SwapContext* context)
{
	const QByteArray payload("IMPORTANT PROJECT DATA\n");
	::unlink(context->nativePath.constData());
	const int fd = ::open(context->nativePath.constData(), O_CREAT | O_EXCL | O_WRONLY, 0644);
	if (fd < 0) { return; }
	const ssize_t written = ::write(fd, payload.constData(), static_cast<size_t>(payload.size()));
	::close(fd);
	context->swapped = written == static_cast<ssize_t>(payload.size());
}

void performSwap(SwapContext* context)
{
	if (context->swapped) { return; }
	if (context->replacementKind == 1) { performFileSwap(context); }
	else { performLiveSwap(context); }
}

//! The product seam: injects only at the stage the slot asked for.
void seamHook(void* rawContext, int stage)
{
	auto* context = static_cast<SwapContext*>(rawContext);
	if (stage == context->wantStage) { performSwap(context); }
}

#if defined(ZENE_STALE_RACE_WRAP_UNLINK)
//! Linux test-binary interposer (see header comment): the first unlink()
//! the product performs inside listen() first installs the replacement at
//! the socket path, then forwards. Entirely test-side, so it injects even
//! when the product seam was reversed away with the fix. In the fixed
//! code the first unlink is unlink(claimName) after the claim check, so
//! the replacement lands after the check — the check-to-unlink window.
extern "C" int __real_unlink(const char* path);
SwapContext* wrapContext = nullptr;
bool wrapInjecting = false;

void injectReplacementOnce()
{
	if (wrapContext == nullptr || wrapInjecting) { return; }
	wrapInjecting = true;
	performSwap(wrapContext);
	wrapInjecting = false;
}

extern "C" int __wrap_unlink(const char* path)
{
	injectReplacementOnce();
	return __real_unlink(path);
}
#endif

//! Arm every available injector for \p context. Never fails a slot: the
//! seam install result is deliberately ignored (see StaleHookInstaller).
void installInjection(SwapContext* context)
{
#if defined(ZENE_STALE_RACE_WRAP_UNLINK)
	wrapContext = context;
#endif
	StaleHookInstaller<ControlServer>::install(&seamHook, context);
}

void clearInjection()
{
#if defined(ZENE_STALE_RACE_WRAP_UNLINK)
	wrapContext = nullptr;
#endif
	StaleHookInstaller<ControlServer>::clear();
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

//! The replacement live socket is the file at the path, same inode, still
//! accepting, and still there after the refused server's close().
bool liveReplacementSurvived(ControlServer& server, const SwapContext& context, const QByteArray& nativePath)
{
	if (server.isListening()) { return false; }
	quint64 device = 0;
	quint64 inode = 0;
	if (!socketFileIdentity(nativePath, &device, &inode) || inode != context.liveInode) { return false; }
	if (!listenerStillAccepts(context.liveListener.fd, socketFlags(context.liveListener.fd), nativePath))
	{
		return false;
	}
	server.close();
	return socketFileIdentity(nativePath, &device, &inode) && inode == context.liveInode;
}

#endif // defined(Q_OS_UNIX)

} // namespace

class ControlServerStaleSocketRaceTest : public QObject
{
	Q_OBJECT
private Q_SLOTS:
	void staleReplacedByLiveListenerIsNotUnlinked();
	void staleReplacedByRegularFileSurvives();
	void staleSwappedAfterFinalCheckIsNotUnlinked();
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
	context.wantStage = 0;
	context.replacementKind = 0;
	installInjection(&context);
	HookClearer hookClearer;

	ControlServer server(ControlRegistry::instance());
	QString error;
	QVERIFY2(!server.listen(temp.path, &error),
		"listen() bound over a live socket that replaced the classified stale "
		"socket after classification");
	QVERIFY(context.swapped);
	QVERIFY(!error.isEmpty());
	QVERIFY(server.lastErrorKind() == ControlErrorKind::Refused);
	QVERIFY(context.liveInode != staleInode);
	QVERIFY2(liveReplacementSurvived(server, context, nativePath),
		"the replacement live socket was unlinked, replaced or left unreachable");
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
	context.wantStage = 0;
	context.replacementKind = 1;
	installInjection(&context);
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

void ControlServerStaleSocketRaceTest::staleSwappedAfterFinalCheckIsNotUnlinked()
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

	// Stage 1: the replacement lands AFTER the final identity/liveness
	// check passed, immediately before the unlink — the interleaving a
	// check-then-unlink-by-name implementation cannot survive. (On Linux
	// the wrap injector fires at that same unlink; first injector wins.)
	SwapContext context;
	context.nativePath = nativePath;
	context.wantStage = 1;
	context.replacementKind = 0;
	installInjection(&context);
	HookClearer hookClearer;

	ControlServer server(ControlRegistry::instance());
	QString error;
	QVERIFY2(!server.listen(temp.path, &error),
		"listen() unlinked a live socket that replaced the stale socket "
		"between the final check and the unlink");
	QVERIFY(context.swapped);
	QVERIFY(server.lastErrorKind() == ControlErrorKind::Refused);
	QVERIFY(context.liveInode != staleInode);
	QVERIFY2(liveReplacementSurvived(server, context, nativePath),
		"the replacement live socket was unlinked, replaced or left unreachable");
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
void ControlServerStaleSocketRaceTest::staleSwappedAfterFinalCheckIsNotUnlinked() {}
void ControlServerStaleSocketRaceTest::unchangedStaleSocketIsStillCleanedUp() {}
#endif

QTEST_GUILESS_MAIN(ControlServerStaleSocketRaceTest)
#include "ControlServerStaleSocketRaceTest.moc"
