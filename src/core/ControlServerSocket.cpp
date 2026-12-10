/*
 * ControlServerSocket.cpp - the bind/close lifecycle of the control socket.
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

// The path-safety half of ControlServer: what the path handed to
// --control-socket already holds, whether it may be bound at all, and the inode
// bookkeeping that lets close() unlink only the socket THIS instance bound.
// Split out of ControlServer.cpp, which keeps the wire half (accept, framing,
// dispatch); both halves work on the same private members, so the member
// functions defined here are declared in ControlServer.h. See
// docs/CONTROL-SOCKET-PATH-SAFETY.md.

#include "ControlServer.h"

#include <atomic>
#include <cerrno>
#include <cstring>

#include <QJsonDocument>
#include <QJsonObject>
#include <QSocketNotifier>

#include "ControlEventHub.h"
#include "ControlRegistry.h"

#if defined(Q_OS_UNIX)
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace lmms
{

#if defined(Q_OS_UNIX)
namespace
{

//! What removing the classified stale socket did. Defined with the removal
//! below; declared here so openBoundSocket() can use it.
enum class StaleRemoval
{
	Removed,  //!< the classified stale socket was unlinked: bind now
	Absent,   //!< nothing is at the path any more: bind now, unlink nothing
	Changed,  //!< what is there is not the classified stale socket: touch nothing
};

StaleRemoval removeStaleSocketIfUnchanged(const char* nativePath, quint64 device, quint64 inode, QString* problem);

//! Remove the classified stale socket, but only while the path still holds
//! that very (device, inode) - see removeStaleSocketIfUnchanged(). Returns
//! false, with \p error set, when the path changed under us and must be left
//! alone. Absent is not a failure: the bind that follows is the arbiter.
bool removeClassifiedStaleSocket(const char* nativePath, bool unlinkStale,
	quint64 device, quint64 inode, QString* error)
{
	if (!unlinkStale) { return true; }
	QString problem;
	if (removeStaleSocketIfUnchanged(nativePath, device, inode, &problem) != StaleRemoval::Changed)
	{
		return true;
	}
	if (error) { *error = problem.isEmpty()
		? QStringLiteral("the control socket path changed while this instance was starting")
		: problem; }
	return false;
}

//! socket() + bind() for an absolute path, or -1 with \p error set. It unlinks
//! the path ONLY when \p unlinkStale — the caller has established with lstat()
//! that what is there is a socket left by a crashed instance — and then only
//! when that classified (device, inode) is still what the path holds: two
//! instances classifying the same stale socket must not let the second one
//! unlink the first one's live socket (cluster 5012). Nothing else is ever
//! removed: the previous version unlinked whatever it found, which is how
//! `--control-socket ~/my-song.mmp` destroyed that project (see
//! docs/CONTROL-SOCKET-PATH-SAFETY.md).
int openBoundSocket(const QByteArray& nativePath, bool unlinkStale,
	quint64 staleDevice, quint64 staleInode, QString* error)
{
	sockaddr_un address;
	std::memset(&address, 0, sizeof(address));
	address.sun_family = AF_UNIX;
	if (nativePath.size() >= static_cast<int>(sizeof(address.sun_path)))
	{
		if (error) { *error = QStringLiteral("the control socket path is too long"); }
		return -1;
	}
	std::memcpy(address.sun_path, nativePath.constData(), nativePath.size());

	const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0)
	{
		if (error) { *error = QString::fromLocal8Bit(std::strerror(errno)); }
		return -1;
	}
	::fcntl(fd, F_SETFD, FD_CLOEXEC);

	if (!removeClassifiedStaleSocket(address.sun_path, unlinkStale, staleDevice, staleInode, error))
	{
		::close(fd);
		return -1;
	}
	if (::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0)
	{
		if (error) { *error = QString::fromLocal8Bit(std::strerror(errno)); }
		::close(fd);
		return -1;
	}
	return fd;
}

//! True when something is LISTENING at \p nativePath.
//!
//! A socket file at the path is only evidence that a socket was once created
//! there. `connect()` is what separates a crashed run's leftover from a live
//! listener: a stale socket refuses the connection (`ECONNREFUSED`), a live one
//! accepts it. The probe connection is closed immediately; the listener sees a
//! client that connected and went away, which is what a liveness probe looks like
//! — this repo's own `tests/control_socket_harness.py` waits for a socket the same
//! way.
//!
//! Only `ECONNREFUSED` (and `ENOENT`: the socket vanished under us) mean "nothing
//! is listening". EVERY other outcome is treated as LIVE, because the two ways to
//! be wrong are not symmetric: refusing to start costs an exit code, while
//! unlinking a live socket costs a running program its control channel:
//!   * `EACCES` — a socket owned by another user (`/var/run/docker.sock`, an X11
//!     socket, an ssh-agent's): that is a live foreign socket, not our leftover;
//!   * `EAGAIN`/`EINPROGRESS` — a listener whose accept backlog is full;
//!   * `socket()` failing at all — we cannot even probe.
//! The probe is non-blocking for the same reason: a blocking `connect()` to a
//! listener with a full backlog would HANG the instance at start-up.
bool socketHasLiveListener(const char* nativePath)
{
	const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0) { return true; }
	::fcntl(fd, F_SETFD, FD_CLOEXEC);
	::fcntl(fd, F_SETFL, O_NONBLOCK);

	sockaddr_un address;
	std::memset(&address, 0, sizeof(address));
	address.sun_family = AF_UNIX;
	std::memcpy(address.sun_path, nativePath, std::strlen(nativePath));

	const int connected = ::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address));
	const int probeErrno = errno;
	::close(fd);
	if (connected == 0) { return true; }
	return probeErrno != ECONNREFUSED && probeErrno != ENOENT;
}

//! What the path handed to --control-socket already holds.
enum class PathState
{
	Free,        //!< nothing there: bind normally
	StaleSocket, //!< a socket nothing is listening on: unlink, then bind
	LiveSocket,  //!< a socket something IS listening on: REFUSE, touch nothing
	Conflict,    //!< a regular file, a device, a FIFO or a symlink: REFUSE
	Directory,   //!< a directory: it can never be a socket path
};

//! What a refusal calls the non-socket thing standing at the path.
QString describeNotASocket(const struct stat& info)
{
	if (S_ISLNK(info.st_mode)) { return QStringLiteral("a symbolic link"); }
	if (S_ISREG(info.st_mode)) { return QStringLiteral("a regular file"); }
	if (S_ISFIFO(info.st_mode)) { return QStringLiteral("a FIFO"); }
	if (S_ISCHR(info.st_mode) || S_ISBLK(info.st_mode)) { return QStringLiteral("a device node"); }
	return QStringLiteral("not a socket");
}

//! lstat() \p nativePath — never following a symlink — into \p info. Returns
//! false when it failed, reporting in \p missing whether the path simply is not
//! there and, for every other failure, the reason in \p problem.
bool statSocketPath(const char* nativePath, struct stat* info, bool* missing, QString* problem)
{
	if (::lstat(nativePath, info) == 0) { return true; }
	*missing = errno == ENOENT;
	if (!*missing && problem) { *problem = QString::fromLocal8Bit(std::strerror(errno)); }
	return false;
}

//! Classify \p nativePath for the bind WITHOUT following a symlink (lstat, not
//! stat), describing what was found in \p found and any lstat() failure in
//! \p problem. lstat is deliberate: unlink() on a symlink deletes the LINK, not
//! its target, so a symlink is never treated as a stale socket even when it
//! points at one.
PathState classifySocketPath(const char* nativePath, QString* found, QString* problem,
	quint64* staleDevice, quint64* staleInode)
{
	struct stat info;
	bool missing = false;
	if (!statSocketPath(nativePath, &info, &missing, problem))
	{
		return missing ? PathState::Free : PathState::Conflict;
	}
	if (S_ISSOCK(info.st_mode))
	{
		if (found) { *found = QStringLiteral("a socket"); }
		if (socketHasLiveListener(nativePath)) { return PathState::LiveSocket; }
		// Remember WHICH stale socket this verdict was about: removal is
		// conditional on this (device, inode) still being at the path when
		// openBoundSocket() gets there (cluster 5012).
		*staleDevice = static_cast<quint64>(info.st_dev);
		*staleInode = static_cast<quint64>(info.st_ino);
		return PathState::StaleSocket;
	}
	if (S_ISDIR(info.st_mode))
	{
		if (found) { *found = QStringLiteral("a directory"); }
		return PathState::Directory;
	}
	if (found) { *found = describeNotASocket(info); }
	return PathState::Conflict;
}

//! True when \p info is a socket file and is the very (device, inode) that
//! was classified stale.
bool isClassifiedSocket(const struct stat& info, quint64 device, quint64 inode)
{
	return S_ISSOCK(info.st_mode)
		&& static_cast<quint64>(info.st_dev) == device
		&& static_cast<quint64>(info.st_ino) == inode;
}

void setStaleProblem(QString* problem, const QString& message)
{
	if (problem) { *problem = message; }
}

//! The "the path changed" refusal every Changed outcome below reports.
QString stalePathChangedProblem()
{
	return QStringLiteral("the control socket path changed while this instance was "
		"starting: the stale socket it classified was replaced, so what is there "
		"now will not be unlinked or bound over");
}

//! True when nothing is at \p nativePath.
bool pathIsAbsent(const char* nativePath)
{
	struct stat info;
	return ::lstat(nativePath, &info) != 0 && errno == ENOENT;
}

//! A claim pathname in the same directory as \p nativePath (so the rename
//! stays on one filesystem), absent when generated: the socket's directory
//! plus a short pid-and-counter component, independent of the socket's own
//! basename length. Empty when \p nativePath has no directory part.
QByteArray staleClaimCandidate(const QByteArray& nativePath)
{
	static std::atomic<unsigned long long> counter{0};
	const int slash = nativePath.lastIndexOf('/');
	if (slash < 0) { return {}; }
	const unsigned long long attempt = counter.fetch_add(1, std::memory_order_relaxed);
	return nativePath.left(slash + 1) + ".zstale."
		+ QByteArray::number(static_cast<long long>(::getpid())) + "."
		+ QByteArray::number(static_cast<long long>(attempt));
}

//! The first absent claim candidate for \p nativePath, in \p claimPath.
bool freshStaleClaimPath(const QByteArray& nativePath, QByteArray* claimPath)
{
	for (int attempt = 0; attempt < 8; ++attempt)
	{
		const QByteArray candidate = staleClaimCandidate(nativePath);
		if (candidate.isEmpty()) { return false; }
		if (pathIsAbsent(candidate.constData())) { *claimPath = candidate; return true; }
	}
	return false;
}

//! Put the claimed entry back at \p nativePath after a mismatch, without
//! ever overwriting whatever now holds the path: link() fails rather than
//! replacing an occupant, and only our own claim name is unlinked after a
//! successful link. Where link() refuses the inode outright, fall back to
//! renaming back only while the path is still free. False leaves the entry
//! at its claim name (preserved, unreachable by the socket path — the
//! triple-race case where a third binder took the path during the claim).
bool restoreClaimedEntry(const QByteArray& claimPath, const char* nativePath)
{
	if (::link(claimPath.constData(), nativePath) == 0)
	{
		::unlink(claimPath.constData());
		return true;
	}
	if (errno == EEXIST) { return false; }
	return pathIsAbsent(nativePath) && ::rename(claimPath.constData(), nativePath) == 0;
}

//! True when the claimed entry still is the classified stale socket AND
//! still has no live listener (the classification probe, repeated through
//! the claim pathname — the entry moved, the listener did not). A claim
//! pathname too long for sockaddr_un cannot be probed by path; identity
//! alone then decides (a different inode is still refused).
bool claimedEntryIsUnchangedStale(const QByteArray& claimPath, quint64 device, quint64 inode)
{
	struct stat info;
	if (::lstat(claimPath.constData(), &info) != 0) { return false; }
	if (!isClassifiedSocket(info, device, inode)) { return false; }
	if (claimPath.size() >= static_cast<int>(sizeof(sockaddr_un::sun_path))) { return true; }
	return !socketHasLiveListener(claimPath.constData());
}

//! Atomically claim whatever is at \p nativePath, verify the claim, and
//! remove it ONLY when it still is the (device, inode) classified stale
//! with no live listener. The claim is rename(path, claimName) — one
//! kernel operation moving the directory entry, so there is no
//! check-then-unlink-by-name window: the entry checked is the entry under
//! OUR unique claim name, and only that name is ever unlinked here. A
//! replacement that won the start-up race before the claim is moved back
//! (restoreClaimedEntry) and reported Changed; the caller then refuses and
//! binds nothing. Absent (the stale file already gone) needs no removal,
//! and the bind() that follows arbitrates between concurrent binders.
StaleRemoval removeStaleSocketIfUnchanged(const char* nativePath, quint64 device, quint64 inode, QString* problem)
{
	const QByteArray pathBytes(nativePath);
	QByteArray claimPath;
	if (!freshStaleClaimPath(pathBytes, &claimPath))
	{
		setStaleProblem(problem, stalePathChangedProblem());
		return StaleRemoval::Changed;
	}
	if (::rename(nativePath, claimPath.constData()) != 0)
	{
		if (errno == ENOENT) { return StaleRemoval::Absent; }
		setStaleProblem(problem, QString::fromLocal8Bit(std::strerror(errno)));
		return StaleRemoval::Changed;
	}
	if (!claimedEntryIsUnchangedStale(claimPath, device, inode))
	{
		restoreClaimedEntry(claimPath, nativePath);
		setStaleProblem(problem, stalePathChangedProblem());
		return StaleRemoval::Changed;
	}
#ifdef LMMS_TESTING
	ControlServer::notifyStaleSocketRemovalTestHook(true, 1);
#endif
	if (::unlink(claimPath.constData()) != 0)
	{
		if (errno == ENOENT) { return StaleRemoval::Absent; }
		setStaleProblem(problem, QString::fromLocal8Bit(std::strerror(errno)));
		return StaleRemoval::Changed;
	}
	return StaleRemoval::Removed;
}

//! Pin the socket file to mode 0600 (verified) and listen, non-blocking.
bool pinAndListen(int fd, const char* nativePath, QString* error)
{
	if (::chmod(nativePath, S_IRUSR | S_IWUSR) != 0)
	{
		if (error) { *error = QString::fromLocal8Bit(std::strerror(errno)); }
		return false;
	}
	struct stat info;
	if (::stat(nativePath, &info) != 0 || (info.st_mode & 0777) != (S_IRUSR | S_IWUSR))
	{
		if (error) { *error = QStringLiteral("could not pin the socket file to mode 0600"); }
		return false;
	}
	// The backlog must exceed MaxClients (64): the server's own cap refuses the excess with a close
	// after accept, which is the contract. With 16, macOS refused a burst at the kernel before the
	// server saw it (ECONNREFUSED; hosted run 36733845444, ControlSurfaceHardening's client-cap case)
	// where Linux queued it. SOMAXCONN is the system's own ceiling.
	if (::listen(fd, SOMAXCONN) != 0)
	{
		if (error) { *error = QString::fromLocal8Bit(std::strerror(errno)); }
		return false;
	}
	// The listener must not block: one QSocketNotifier activation drains every
	// pending connection, and a blocking accept() there would freeze the UI thread.
	::fcntl(fd, F_SETFL, O_NONBLOCK);
	return true;
}

//! Decide whether the path may be bound. Returns false with the typed refusal in
//! \p kind and \p message when the path must be left alone; on true,
//! \p unlinkStale says a crashed instance's socket is there and has to be
//! removed first.
//!
//! The refusals are the surface's own vocabulary, and each is decided BEFORE the
//! destructive bind: a stale socket is unlinked and used, a live socket is
//! refused (unlinking it would leave that instance reachable by nobody while it
//! still believes it is listening — docs/CONTROL-SURFACE-FUZZ.md F1/F2), a
//! directory is an argument error (invalid_args: nothing was ever at risk of
//! being deleted), and anything else is refused (refused: unlinking would
//! destroy it). On the stale path, \p staleDevice/\p staleInode carry the
//! identity classified here so the later removal can refuse a path that no
//! longer holds it (cluster 5012).
bool mayBindPath(const QString& path, const char* nativePath, bool* unlinkStale,
	quint64* staleDevice, quint64* staleInode, ControlErrorKind* kind, QString* message)
{
	QString found;
	QString examineError;
	const PathState state = classifySocketPath(nativePath, &found, &examineError, staleDevice, staleInode);
	if (state == PathState::LiveSocket)
	{
		*kind = ControlErrorKind::Refused;
		*message = QStringLiteral("refusing to use %1 as the control socket: a live socket is already "
			"listening there (another instance, or another program); pass a different path, or "
			"stop that process first").arg(path);
		return false;
	}
	if (state == PathState::Conflict)
	{
		*kind = ControlErrorKind::Refused;
		*message = examineError.isEmpty()
			? QStringLiteral("refusing to use %1 as the control socket: %2 already exists there, it is "
				"not a socket, and starting the server would destroy it; remove it yourself or pass "
				"a different path").arg(path, found)
			: QStringLiteral("refusing to use %1 as the control socket: it could not be "
				"examined (%2)").arg(path, examineError);
		return false;
	}
	if (state == PathState::Directory)
	{
		*kind = ControlErrorKind::InvalidArgs;
		*message = QStringLiteral("%1 is a directory, and a directory can never be a control socket path "
			"(nothing was deleted); pass the path of a socket file inside it").arg(path);
		return false;
	}
	if (state == PathState::StaleSocket)
	{
		qWarning("control socket: unlinking the stale socket file %s left by an earlier instance",
			qPrintable(path));
		*unlinkStale = true;
	}
	return true;
}

//! What close() should do with the path it bound.
enum class BoundInode
{
	Absent,   //!< nothing is there (already unlinked): nothing to do
	Ours,     //!< the very inode this instance bound: unlink it
	Replaced, //!< a DIFFERENT file is there now: leave it alone and say so
};

//! Which of the three the path holds NOW, read with lstat() so a symlink is
//! never mistaken for the socket this instance bound.
BoundInode boundInodeState(const char* nativePath, quint64 device, quint64 inode)
{
	struct stat info;
	if (::lstat(nativePath, &info) != 0) { return BoundInode::Absent; }
	if (static_cast<quint64>(info.st_dev) == device
		&& static_cast<quint64>(info.st_ino) == inode)
	{
		return BoundInode::Ours;
	}
	return BoundInode::Replaced;
}

//! Unlink the socket this instance just bound, but only while the path still
//! holds that (device, inode): the failed-pin cleanup in listen(), where a
//! by-name unlink could otherwise delete a replacement the same way the
//! stale removal once could (cluster 5012, sibling of the stale fix).
void unlinkBoundSocketIfStillOurs(const char* nativePath, quint64 device, quint64 inode)
{
	if (boundInodeState(nativePath, device, inode) == BoundInode::Ours)
	{
		::unlink(nativePath);
	}
}

//! (device, inode) of whatever \p nativePath holds now, or false.
bool capturePathIdentity(const char* nativePath, quint64* device, quint64* inode)
{
	struct stat info;
	if (::lstat(nativePath, &info) != 0) { return false; }
	*device = static_cast<quint64>(info.st_dev);
	*inode = static_cast<quint64>(info.st_ino);
	return true;
}

//! openBoundSocket() + pinAndListen(), with the failed-pin cleanup: close the
//! fd and unlink only while the path still holds the socket this instance
//! just bound. -1 with \p error set on either failure.
int openAndPinBoundSocket(const QByteArray& nativePath, bool unlinkStale,
	quint64 staleDevice, quint64 staleInode, QString* error)
{
	const int fd = openBoundSocket(nativePath, unlinkStale, staleDevice, staleInode, error);
	if (fd < 0) { return -1; }
	quint64 boundDevice = 0;
	quint64 boundInode = 0;
	const bool haveBoundIdentity = capturePathIdentity(nativePath.constData(), &boundDevice, &boundInode);
	if (pinAndListen(fd, nativePath.constData(), error)) { return fd; }
	::close(fd);
	if (haveBoundIdentity) { unlinkBoundSocketIfStillOurs(nativePath.constData(), boundDevice, boundInode); }
	return -1;
}

} // namespace
#endif

// ---- the two helpers listen() needs on EVERY platform --------------------------------
// The socket itself is POSIX-only, but the refusal path is not: listen() validates its
// path and reports a typed error BEFORE it reaches the #if !defined(Q_OS_UNIX) branch
// below. Both helpers it uses for that lived inside the Q_OS_UNIX block above, so on
// Windows MSVC compiled those call sites with no definitions in scope and failed the
// release build:
//   ControlServerSocket.cpp(338): error C3861: 'reportTypedError': identifier not found
//   ControlServerSocket.cpp(342): error C3861: 'pathValidationError': identifier not found
// gcc and clang never saw it: Q_OS_UNIX is defined on both, so the definitions were in
// scope for every local build and every other CI job. Neither helper uses a POSIX
// interface -- one builds a JSON line for stderr, the other is pure QString -- so they
// belong outside the guard, where every platform that compiles listen() can see them.
namespace
{

//! The refusal a launcher can read when there is no socket to answer on: the
//! surface's OWN typed error, in the exact shape the protocol uses on the wire
//! ({"id":-1,"ok":false,"error":{"kind":"...","message":"..."}}; -1 is the id
//! the server itself gives a reply that belongs to no request), on stderr.
void reportTypedError(ControlErrorKind kind, const QString& message)
{
	QJsonObject error;
	error.insert(QStringLiteral("kind"), controlErrorKindName(kind));
	error.insert(QStringLiteral("message"), message);
	QJsonObject reply;
	reply.insert(QStringLiteral("id"), -1);
	reply.insert(QStringLiteral("ok"), false);
	reply.insert(QStringLiteral("error"), error);
	const QByteArray line = QJsonDocument(reply).toJson(QJsonDocument::Compact);
	// "%s": the message is a path, which may contain '%'.
	qWarning("control socket: %s", line.constData());
}

//! The invalid_args refusal for a path listen() cannot accept, or an empty
//! string when the path is usable. \p listening is whether this instance already
//! holds a listener, and \p bound is the path it holds.
//!
//! POSIX only: on Windows the path names a pipe, validated by listenWin32().
#if !defined(Q_OS_WIN)
QString pathValidationError(const QString& path, bool listening, const QString& bound)
{
	if (path.isEmpty() || !path.startsWith(QLatin1Char('/')))
	{
		return QStringLiteral("the control socket path must be absolute");
	}
	if (listening) { return QStringLiteral("already listening on %1").arg(bound); }
	return QString();
}
#endif

} // namespace

#ifdef LMMS_TESTING
std::atomic<ControlServer::StaleSocketRemovalTestHook> ControlServer::s_staleSocketRemovalTestHook{nullptr};
std::atomic<void*> ControlServer::s_staleSocketRemovalTestContext{nullptr};
#endif

bool ControlServer::listen(const QString& path, QString* error)
{
	m_lastErrorKind = ControlErrorKind::None;
	// Every failure below is REPORTED twice: as the string the caller prints and
	// as the surface's typed error on stderr, because a launcher whose instance
	// refused to start has no socket to send a request to
	// (docs/CONTROL-SOCKET-PATH-SAFETY.md).
	const auto fail = [this, error](ControlErrorKind kind, const QString& message) {
		m_lastErrorKind = kind;
		if (error) { *error = message; }
		reportTypedError(kind, message);
		return false;
	};

#if defined(Q_OS_WIN)
	// The Windows transport is a named pipe behind the same contract (CODE-9):
	// listenWin32() validates the name and returns the refusal as a KIND, so the
	// `fail` lambda above reports it - the same typed line on both platforms.
	QString win32Detail;
	const ControlErrorKind win32Kind = listenWin32(path, &win32Detail);
	if (win32Kind != ControlErrorKind::None) { return fail(win32Kind, win32Detail); }
	return true;
#else
	const QString pathError = pathValidationError(path, isListening(), m_path);
	if (!pathError.isEmpty())
	{
		return fail(ControlErrorKind::InvalidArgs, pathError);
	}

#if !defined(Q_OS_UNIX)
	Q_UNUSED(path);
	return fail(ControlErrorKind::InvalidArgs,
		QStringLiteral("the control socket is supported on POSIX platforms only"));
#else
	const QByteArray nativePath = path.toLocal8Bit();
	if (nativePath.size() >= static_cast<int>(sizeof(sockaddr_un::sun_path)))
	{
		return fail(ControlErrorKind::InvalidArgs,
			QStringLiteral("the control socket path is too long (%1 bytes; the limit is %2)")
				.arg(nativePath.size()).arg(sizeof(sockaddr_un::sun_path) - 1));
	}

	// The bind UNLINKS the path. Establish what is there first (mayBindPath):
	//   - nothing            -> bind normally;
	//   - a stale socket     -> a socket NOTHING is listening on (a crashed
	//                           instance's leftover): unlinking it is the only way
	//                           to bind, so do it, and say so;
	//   - a live socket      -> someone IS listening there: REFUSE, touch nothing;
	//   - a directory        -> invalid_args: a socket can never live at a
	//                           directory's path, and nothing was at risk;
	//   - anything else      -> REFUSED: unlinking would destroy it.
	ControlErrorKind refusalKind = ControlErrorKind::None;
	QString refusal;
	bool unlinkStale = false;
	quint64 staleDevice = 0;
	quint64 staleInode = 0;
	if (!mayBindPath(path, nativePath.constData(), &unlinkStale, &staleDevice, &staleInode, &refusalKind, &refusal))
	{
		return fail(refusalKind, refusal);
	}
#ifdef LMMS_TESTING
	// Cluster 5012 seam: between the stale classification above and the
	// conditional removal in openBoundSocket(), a test may put a replacement
	// at the path - the exact interleaving of two concurrent starters.
	notifyStaleSocketRemovalTestHook(unlinkStale, 0);
#endif

	QString detail;
	const int fd = openAndPinBoundSocket(nativePath, unlinkStale, staleDevice, staleInode, &detail);
	if (fd < 0) { return fail(ControlErrorKind::Refused, detail); }
	return adoptListener(fd, path, nativePath);
#endif // !defined(Q_OS_UNIX)
#endif // defined(Q_OS_WIN)
}

bool ControlServer::adoptListener(int fd, const QString& path, const QByteArray& nativePath)
{
#if !defined(Q_OS_UNIX)
	Q_UNUSED(fd);
	Q_UNUSED(path);
	Q_UNUSED(nativePath);
	return false;
#else
	m_listenFd = fd;
	m_path = path;
	// Remember WHICH inode this instance bound, so close() can refuse to unlink a
	// path that no longer holds it: if the socket at the path has been replaced
	// while we were listening, the replacement belongs to someone else, and
	// removing it would leave that instance listening where nothing can reach it
	// (docs/CONTROL-SURFACE-FUZZ.md F1).
	struct stat bound;
	if (::lstat(nativePath.constData(), &bound) == 0)
	{
		m_boundDevice = static_cast<quint64>(bound.st_dev);
		m_boundInode = static_cast<quint64>(bound.st_ino);
	}
	// CODE-8: the hook closes THIS object's socket, so it captures `this` and
	// the object must be able to take the hook back out. The id is what makes
	// that possible: the hook must not outlive its owner (see
	// ControlServer::~ControlServer()).
	m_shutdownHookId = m_registry->addShutdownHook([this]() { close(); });
	m_notifier = new QSocketNotifier(m_listenFd, QSocketNotifier::Read, this);
	connect(m_notifier, &QSocketNotifier::activated, this, &ControlServer::onNewConnection);
	return true;
#endif
}

void ControlServer::close()
{
	// CODE-8 (re-listen leak): close() is the STOP-LISTENING path, so the hook
	// that closes THIS listener's socket must go back out here, not only when the
	// owner dies. If it stayed registered, a later listen() would overwrite
	// m_shutdownHookId and orphan the old hook - still capturing `this` - and the
	// destructor (which removes only the newest id) would leave that orphan behind
	// to call close() on freed memory on the forced-exit shutdown path. Hooks
	// outlive registry instances, so removal is static and never calls through
	// m_registry, which may point at a destroyed instance. Id 0 is a safe no-op.
	ControlRegistry::removeShutdownHook(m_shutdownHookId);
	m_shutdownHookId = 0;
	control::ControlEventHub::instance().ownerClosed(this);  // Q050-334.1: its wake functions hold this server
#if !defined(Q_OS_UNIX)
	// Windows: stop the transport - acceptor, then every client thread.
	closeWin32();
#else
	for (const Client& client : m_clients)
	{
		client.retire();
		if (client.fd >= 0) { ::close(client.fd); }
	}
	m_clients.clear();

	if (m_notifier)
	{
		m_notifier->deleteLater();
		m_notifier = nullptr;
	}
	if (m_listenFd >= 0)
	{
		::close(m_listenFd);
		m_listenFd = -1;
	}
	if (!m_path.isEmpty())
	{
		const QByteArray nativePath = m_path.toLocal8Bit();
		const BoundInode state = boundInodeState(nativePath.constData(), m_boundDevice, m_boundInode);
		if (state == BoundInode::Ours)
		{
			::unlink(nativePath.constData());
		}
		else if (state == BoundInode::Replaced)
		{
			// The path was replaced while we were listening: that socket is somebody
			// else's, and unlinking it would leave them listening where nothing can
			// reach them (docs/CONTROL-SURFACE-FUZZ.md F1). Say so instead.
			qWarning("control socket: not unlinking %s: the path now holds a different file "
				"(it was replaced while this instance was listening)",
				qPrintable(m_path));
		}
		m_path.clear();
	}
#endif
}

} // namespace lmms
