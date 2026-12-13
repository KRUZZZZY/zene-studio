/*
 * ControlServerStaleSocketRaceTest.cpp - two starters on one stale control
 * socket path must not unlink each other's live socket (cluster 5012).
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
 * THE DEFECT. listen() classified the socket path (a stale socket left by a
 * crashed instance may be unlinked and bound over) and unlinked it BY NAME
 * later. Two instances starting on the same stale path could both classify it
 * stale; the first unlinked and bound a live socket; the second then
 * unlinked the FIRST instance's live socket and bound its own there. No
 * check made before a by-name unlink can close that window.
 *
 * THE CONTRACT. Concurrent starters on one path are serialized (an advisory
 * lock on a sidecar "<path>.lock" held across classification, removal, bind
 * and listen), so the second starter classifies only after the first has
 * finished, sees a LIVE socket and is refused.
 *
 * DETERMINISM. No sleeps, no wall-clock assertions. The LMMS_TESTING seam
 * ControlServer::setStaleSocketRemovalTestHook fires inside listen() between
 * classification and removal; there the hook starts the competing starter on
 * another thread and waits for an EVENT (the competitor reported the lock as
 * held, or - without the lock - the competitor finished). The seam is a
 * synchronisation point only; it does not implement the fix, so the test
 * still builds and fails on its behaviour assertions with the lock removed.
 */

#include "ControlRegistry.h"
#include "ControlServer.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>

#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>

#if defined(Q_OS_UNIX)
#include <cstring>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

using namespace lmms;

namespace
{

#if defined(Q_OS_UNIX)

struct ReadyStateReset
{
	~ReadyStateReset() { ControlRegistry::setReady(false); }
};

//! A temp directory whose socket path fits sockaddr_un::sun_path.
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

//! Fills \p address for \p nativePath; false when it does not fit.
bool fillAddress(const QByteArray& nativePath, sockaddr_un* address)
{
	std::memset(address, 0, sizeof(*address));
	address->sun_family = AF_UNIX;
	if (nativePath.size() >= static_cast<qsizetype>(sizeof(address->sun_path))) { return false; }
	std::memcpy(address->sun_path, nativePath.constData(), static_cast<size_t>(nativePath.size()));
	return true;
}

//! (device, inode) of the socket file at \p nativePath, or false.
bool socketFileIdentity(const QByteArray& nativePath, quint64* device, quint64* inode)
{
	struct stat info;
	if (::lstat(nativePath.constData(), &info) != 0 || !S_ISSOCK(info.st_mode)) { return false; }
	*device = static_cast<quint64>(info.st_dev);
	*inode = static_cast<quint64>(info.st_ino);
	return true;
}

//! Leaves a crashed instance's socket file at \p nativePath: bound, then closed.
bool makeStaleSocket(const QByteArray& nativePath)
{
	sockaddr_un address;
	if (!fillAddress(nativePath, &address)) { return false; }
	const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0) { return false; }
	const bool bound = ::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0;
	::close(fd);
	return bound;
}

//! True when a client can connect to the listener at \p nativePath.
bool connectsToListener(const QByteArray& nativePath)
{
	sockaddr_un address;
	if (!fillAddress(nativePath, &address)) { return false; }
	const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0) { return false; }
	const bool connected = ::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0;
	::close(fd);
	return connected;
}

//! The interleaving: the first starter's hook runs a second starter here.
struct Race
{
	QString path;
	QByteArray nativePath;
	std::mutex mutex;
	std::condition_variable changed;
	bool entered = false;        //!< the first starter reached the window
	bool secondContended = false; //!< the second starter found the lock held
	bool secondDone = false;     //!< the second starter's listen() returned
	bool secondOk = true;
	ControlErrorKind secondKind = ControlErrorKind::None;
	bool releaseSecond = false;  //!< the test is done: the competitor may close its server
	bool secondHasSocket = false; //!< the competitor's listen() succeeded and bound a file
	quint64 secondDevice = 0;     //!< identity of the file the competitor bound
	quint64 secondInode = 0;
	std::unique_ptr<QThread> second;

	// Observations taken inside the window.
	bool secondFinishedInWindow = true;
	bool staleStillThere = false;
	quint64 staleDevice = 0;
	quint64 staleInode = 0;
};

//! The competitor. A SUCCESSFUL listen() keeps its server (and so its live
//! listener) open until the test releases it, so the first starter resumes
//! while the competitor's socket is live; a destructor-time close() would
//! otherwise end that listener before the first starter could touch it.
void runSecondStarter(Race* race)
{
	ControlServer server(ControlRegistry::instance());
	QString error;
	const bool ok = server.listen(race->path, &error);
	std::unique_lock<std::mutex> lock(race->mutex);
	race->secondOk = ok;
	race->secondKind = server.lastErrorKind();
	race->secondHasSocket = ok
		&& socketFileIdentity(race->nativePath, &race->secondDevice, &race->secondInode);
	race->secondDone = true;
	race->changed.notify_all();
	race->changed.wait(lock, [race] { return race->releaseSecond; });
}

//! Lets the competitor close its server and joins it, however the slot ends.
struct SecondStarterReleaser
{
	Race* race;
	~SecondStarterReleaser()
	{
		{
			std::lock_guard<std::mutex> guard(race->mutex);
			race->releaseSecond = true;
		}
		race->changed.notify_all();
		if (race->second) { race->second->wait(); }
	}
};

//! Blocks until the competitor's listen() has returned (an event, not a delay):
//! with the start-up lock it returns once the first starter has finished.
void waitForSecondStarter(Race* race)
{
	std::unique_lock<std::mutex> lock(race->mutex);
	race->changed.wait(lock, [race] { return race->secondDone; });
}

//! The competitor's live listener lost its path: it bound a file, and what
//! is at the path now is a different file (or nothing).
bool competitorListenerLostItsPath(const Race& race)
{
	if (!race.secondHasSocket) { return false; }
	quint64 device = 0;
	quint64 inode = 0;
	return !socketFileIdentity(race.nativePath, &device, &inode)
		|| device != race.secondDevice || inode != race.secondInode;
}

//! Stage 0 (first starter, path classified stale): start the competitor and
//! wait until it either hit the lock or completed. Stage 1 (competitor):
//! the start-up lock was held.
void raceHook(void* context, int stage)
{
	auto* race = static_cast<Race*>(context);
	std::unique_lock<std::mutex> lock(race->mutex);
	if (stage == 1)
	{
		race->secondContended = true;
		race->changed.notify_all();
		return;
	}
	if (race->entered) { return; } // the competitor's own classification
	race->entered = true;
	socketFileIdentity(race->nativePath, &race->staleDevice, &race->staleInode);
	race->second.reset(QThread::create([race] { runSecondStarter(race); }));
	race->second->start();
	race->changed.wait(lock, [race] { return race->secondContended || race->secondDone; });
	race->secondFinishedInWindow = race->secondDone;
	quint64 device = 0;
	quint64 inode = 0;
	race->staleStillThere = socketFileIdentity(race->nativePath, &device, &inode)
		&& device == race->staleDevice && inode == race->staleInode;
}

struct HookClearer
{
	~HookClearer() { ControlServer::setStaleSocketRemovalTestHook(nullptr, nullptr); }
};

//! Holds an exclusive flock on "<path>.lock" - another starter mid-start.
struct ForeignLockHolder
{
	int fd = -1;
	~ForeignLockHolder() { if (fd >= 0) { ::close(fd); } }
	bool take(const QByteArray& nativePath)
	{
		fd = ::open((nativePath + ".lock").constData(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
		return fd >= 0 && ::flock(fd, LOCK_EX | LOCK_NB) == 0;
	}
};

#endif // defined(Q_OS_UNIX)

} // namespace

class ControlServerStaleSocketRaceTest : public QObject
{
	Q_OBJECT
private Q_SLOTS:
	void competingStarterCannotUnlinkLiveSocket();
	void startupLockHeldElsewhereRefusesWithoutTouchingPath();
	void unchangedStaleSocketIsStillCleanedUp();
};

#if defined(Q_OS_UNIX)

void ControlServerStaleSocketRaceTest::competingStarterCannotUnlinkLiveSocket()
{
	ControlRegistry::setReady(true);
	ReadyStateReset readyReset;

	TempSocketPath temp;
	QVERIFY2(temp.isValid(), "no temporary directory for the socket path");
	Race race;
	race.path = temp.path;
	race.nativePath = QFile::encodeName(temp.path);
	QVERIFY(makeStaleSocket(race.nativePath));

	ControlServer::setStaleSocketRemovalTestHook(&raceHook, &race);
	HookClearer hookClearer;

	SecondStarterReleaser releaser{&race};

	ControlServer first(ControlRegistry::instance());
	QString error;
	const bool firstOk = first.listen(temp.path, &error);
	ControlServer::setStaleSocketRemovalTestHook(nullptr, nullptr);

	// The competitor's server is still open here (releaser): its listener, if
	// it got one, is live while the first starter has run on through
	// unlink+bind. Nothing below depends on thread timing.
	waitForSecondStarter(&race);
	QVERIFY2(race.entered, "the stale-removal window was never reached");
	QVERIFY2(!competitorListenerLostItsPath(race),
		"the first starter unlinked the second starter's LIVE socket: the second "
		"listens on a path nothing can reach");
	QVERIFY2(!race.secondFinishedInWindow,
		"a second starter completed while the first was between classifying the "
		"stale socket and removing it: nothing serializes the two starters");
	QVERIFY2(race.staleStillThere, "the second starter removed the stale socket the first was handling");
	QVERIFY2(firstOk, qPrintable(error));
	QVERIFY2(!race.secondOk, "the second starter bound over the first starter's live socket");
	QVERIFY(race.secondKind == ControlErrorKind::Refused);

	quint64 device = 0;
	quint64 inode = 0;
	QVERIFY(socketFileIdentity(race.nativePath, &device, &inode));
	QVERIFY2(inode != race.staleInode, "the first starter's socket is not at the path");
	QVERIFY2(first.isListening(), "the first starter lost its listener");
	QVERIFY2(connectsToListener(race.nativePath), "the first starter's socket does not accept connections");
	first.close();
}

void ControlServerStaleSocketRaceTest::startupLockHeldElsewhereRefusesWithoutTouchingPath()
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

	ForeignLockHolder holder;
	QVERIFY(holder.take(nativePath));

	ControlServer server(ControlRegistry::instance());
	QString error;
	QVERIFY2(!server.listen(temp.path, &error),
		"listen() proceeded while another starter holds the start-up lock");
	QVERIFY(server.lastErrorKind() == ControlErrorKind::Refused);
	QVERIFY(!error.isEmpty());

	quint64 device = 0;
	quint64 inode = 0;
	QVERIFY2(socketFileIdentity(nativePath, &device, &inode) && device == staleDevice && inode == staleInode,
		"a refused starter touched the socket path");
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
	quint64 device = 0;
	quint64 inode = 0;
	QVERIFY(socketFileIdentity(nativePath, &device, &inode));
	QVERIFY(inode != staleInode);
	QVERIFY(connectsToListener(nativePath));

	server.close();
	struct stat info;
	QVERIFY(::lstat(nativePath.constData(), &info) != 0 && errno == ENOENT);
}

#else // !defined(Q_OS_UNIX)
// The control socket is AF_UNIX; listen() refuses before any path handling on
// this platform, so the concurrent-startup interleaving does not exist here.
void ControlServerStaleSocketRaceTest::competingStarterCannotUnlinkLiveSocket() {}
void ControlServerStaleSocketRaceTest::startupLockHeldElsewhereRefusesWithoutTouchingPath() {}
void ControlServerStaleSocketRaceTest::unchangedStaleSocketIsStillCleanedUp() {}
#endif

QTEST_GUILESS_MAIN(ControlServerStaleSocketRaceTest)
#include "ControlServerStaleSocketRaceTest.moc"
