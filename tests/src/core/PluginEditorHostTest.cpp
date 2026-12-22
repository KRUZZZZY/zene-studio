/*
 * PluginEditorHostTest.cpp - R4.1: a plugin's descriptors fire and its timers run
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
 */

/*! The plan's acceptance for R4.1: "a fake plugin's fd fires its handler, and a timer fires at
 *  its interval". The fake plugin is a pipe and a counter - exactly what an editor does with
 *  its X11 connection and its repaint timer - driven through the real Qt event loop.
 */

#include <QtTest>

#include <QtGlobal>

#ifndef Q_OS_WIN
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <limits>

#include <QElapsedTimer>

#include "PluginEditorHost.h"

using namespace lmms;

class PluginEditorHostTest : public QObject
{
	Q_OBJECT

private slots:
	void aReadableDescriptorFiresItsHandler()
	{
#ifdef Q_OS_WIN
		QSKIP("file descriptors are the POSIX half of the host (the Linux run loops of VST3 and CLAP); "
			"Windows editors bring their own message loop");
#else
		int fds[2] = {-1, -1};
		QVERIFY(::pipe(fds) == 0);
		PluginEditorHost host;
		int fired = 0;
		unsigned seen = 0;
		QVERIFY(host.registerFd(fds[0], PluginEditorHost::Read, [&](int fd, unsigned flags) {
			char byte = 0;
			QCOMPARE(::read(fd, &byte, 1), ssize_t{1});
			++fired;
			seen = flags;
		}));
		QVERIFY2(!host.registerFd(fds[0], PluginEditorHost::Read, [](int, unsigned) {}), "a second registration was merged");
		QTest::qWait(30);
		QCOMPARE(fired, 0);  // nothing to read yet
		QCOMPARE(::write(fds[1], "x", 1), ssize_t{1});
		QTRY_COMPARE(fired, 1);
		QCOMPARE(seen, unsigned{PluginEditorHost::Read});

		// Unregistered, the descriptor fires nothing more.
		QVERIFY(host.unregisterFd(fds[0]));
		QCOMPARE(::write(fds[1], "y", 1), ssize_t{1});
		QTest::qWait(50);
		QCOMPARE(fired, 1);
		QVERIFY(!host.unregisterFd(fds[0]));
		::close(fds[0]);
		::close(fds[1]);
#endif
	}

	//! new-p20-97: a hangup (all writers gone) reports Error to an Error-only
	//! watcher, and an error must not be delivered for unread normal data.
	//! POSIX-only case, compiled out on Windows (no skip: the case simply does
	//! not exist there, like the rest of the fd half of this host).
#ifndef Q_OS_WIN
	//! new-p20-97 (QA regression): switching a suspended Error-only watch to
	//! Read must re-enable the shared notifier - the pending byte, unread while
	//! only errors were watched for, must be delivered as Read.
	void changingErrorOnlyWatchToReadRestoresNotifications()
	{
		int fds[2] = {-1, -1};
		QVERIFY(::pipe(fds) == 0);
		PluginEditorHost host;
		unsigned seen = 0;
		QVERIFY(host.registerFd(fds[0], PluginEditorHost::Error, [&](int, unsigned flags) { seen |= flags; }));
		QCOMPARE(::write(fds[1], "x", 1), ssize_t{1});
		QTest::qWait(50);
		QVERIFY(host.modifyFd(fds[0], PluginEditorHost::Read));
		QTRY_VERIFY_WITH_TIMEOUT((seen & PluginEditorHost::Read) != 0, 500);
		QVERIFY(host.unregisterFd(fds[0]));
		::close(fds[0]);
		::close(fds[1]);
	}

	void aHangupReportsErrorToAnErrorOnlyWatcher()
	{
		int fds[2] = {-1, -1};
		QVERIFY(::pipe(fds) == 0);
		PluginEditorHost host;
		unsigned seen = 0;
		QVERIFY(host.registerFd(fds[0], PluginEditorHost::Error, [&](int, unsigned flags) { seen |= flags; }));
		// Unread normal data is not an error: a level-triggered watcher gets its
		// chance in the wait below and must not report Error for it.
		QCOMPARE(::write(fds[1], "x", 1), ssize_t{1});
		QTest::qWait(50);
		QVERIFY2((seen & PluginEditorHost::Error) == 0, "unread data was reported as an error");
		// The peer going away is the error condition: hangup must reach the watcher.
		::close(fds[1]);
		fds[1] = -1;
		QTRY_VERIFY_WITH_TIMEOUT((seen & PluginEditorHost::Error) != 0, 3000);
		QVERIFY(host.unregisterFd(fds[0]));
		::close(fds[0]);
	}

	//! new-p20-97: out-of-band data is data, not an error - an Error-only
	//! watcher must not be told an error arrived when the peer merely sent
	//! an urgent byte. (Pre-fix the Error flag watched QSocketNotifier's
	//! Exception condition, which is POLLPRI: urgent data fires it.)
	void outOfBandDataIsNotReportedAsError()
	{
		// Loopback TCP, not an AF_UNIX pair: macOS rejects MSG_OOB on
		// Unix-domain sockets (EOPNOTSUPP), TCP urgent data is portable.
		const int listener = ::socket(AF_INET, SOCK_STREAM, 0);
		QVERIFY(listener >= 0);
		sockaddr_in address{};
		address.sin_family = AF_INET;
		address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		QVERIFY(::bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
		QVERIFY(::listen(listener, 1) == 0);
		socklen_t length = sizeof(address);
		QVERIFY(::getsockname(listener, reinterpret_cast<sockaddr*>(&address), &length) == 0);
		int sv[2] = {-1, -1};
		sv[1] = ::socket(AF_INET, SOCK_STREAM, 0);
		QVERIFY(sv[1] >= 0);
		QVERIFY(::connect(sv[1], reinterpret_cast<sockaddr*>(&address), length) == 0);
		sv[0] = ::accept(listener, nullptr, nullptr);
		QVERIFY(sv[0] >= 0);
		::close(listener);
		PluginEditorHost host;
		unsigned errorSeen = 0;
		QVERIFY(host.registerFd(sv[0], PluginEditorHost::Error, [&](int, unsigned flags) { errorSeen |= flags; }));
		const char urgent = '!';
		QCOMPARE(::send(sv[1], &urgent, 1, MSG_OOB), ssize_t{1});
		QTest::qWait(100);
		QVERIFY2((errorSeen & PluginEditorHost::Error) == 0,
			"out-of-band data was reported as an error (the Exception notifier watches POLLPRI)");
		// The urgent byte is still there to be read as urgent data.
		char byte = 0;
		QCOMPARE(::recv(sv[0], &byte, 1, MSG_OOB | MSG_DONTWAIT), ssize_t{1});
		QCOMPARE(byte, '!');
		QVERIFY(host.unregisterFd(sv[0]));
		::close(sv[0]);
		::close(sv[1]);
	}
#endif // Q_OS_WIN

	void aCallbackMayUnregisterItsOwnDescriptor()
	{
#ifdef Q_OS_WIN
		QSKIP("file descriptors are the POSIX half of the host (the Linux run loops of VST3 and CLAP); "
			"Windows editors bring their own message loop");
#else
		int fds[2] = {-1, -1};
		QVERIFY(::pipe(fds) == 0);
		PluginEditorHost host;
		int fired = 0;
		QVERIFY(host.registerFd(fds[0], PluginEditorHost::Read, [&](int fd, unsigned) {
			++fired;
			host.unregisterFd(fd);
		}));
		QCOMPARE(::write(fds[1], "x", 1), ssize_t{1});
		QTRY_COMPARE(fired, 1);
		QCOMPARE(host.fdCount(), 0);
		QTest::qWait(50);  // the unread byte must not fire a destroyed entry
		QCOMPARE(fired, 1);
		::close(fds[0]);
		::close(fds[1]);
#endif
	}

	void aTimerFiresAtItsIntervalAndStopsWhenUnregistered()
	{
		PluginEditorHost host;
		std::uint32_t id = 0;
		int ticks = 0;
		QElapsedTimer clock;
		clock.start();
		QVERIFY(host.registerTimer(20, [&](std::uint32_t timer) { QCOMPARE(timer, id); ++ticks; }, &id));
		QVERIFY(id != 0);
		// Five ticks, however long a loaded runner's event loop takes to deliver them (the hosted
		// macOS VM delivered 2-4 in a fixed 150-210 ms window) - and never FASTER than the interval.
		QTRY_VERIFY_WITH_TIMEOUT(ticks >= 5, 3000);
		const qint64 elapsed = clock.elapsed();
		std::printf("EDITOR_HOST_EVIDENCE 20 ms timer: %d ticks in %lld ms\n", ticks, static_cast<long long>(elapsed));
		QVERIFY2(ticks <= elapsed / 20 + 1, qPrintable(QStringLiteral("%1 ticks in %2 ms: faster than 20 ms").arg(ticks).arg(elapsed)));
		QVERIFY(host.unregisterTimer(id));
		const int stopped = ticks;
		QTest::qWait(80);
		QCOMPARE(ticks, stopped);
		std::uint32_t second = 0;
		QVERIFY(host.registerTimer(20, [](std::uint32_t) {}, &second));
		QVERIFY2(second != id, "a timer id was reused");
		QCOMPARE(host.timerCount(), 1);
	}

	/*! Cluster 5218: the run loop takes a uint32 period and QTimer's interval is a signed int, so a
	 *  period past INT_MAX reached Qt as a negative interval - which Qt answers with a timer that
	 *  never starts, or (6.10 and later) with a warning and a 1 ms timer, so a repaint timer of
	 *  days became a spin. registerTimer() answered true and handed out an id either way. A period
	 *  the run loop cannot honour is refused now, and the widest one Qt can run still registers. */
	void aPeriodPastQtsSignedIntervalIsRefused()
	{
		PluginEditorHost host;
		std::uint32_t id = 0;
		int ticks = 0;
		const auto widest = static_cast<std::uint32_t>(std::numeric_limits<int>::max());
		QVERIFY2(!host.registerTimer(widest + 1u, [&](std::uint32_t) { ++ticks; }, &id),
			"a period past Qt's signed interval was accepted");
		QVERIFY2(!host.registerTimer(std::numeric_limits<std::uint32_t>::max(), [&](std::uint32_t) { ++ticks; }, &id),
			"the longest uint32 period was accepted");
		QCOMPARE(host.timerCount(), 0);
		QCOMPARE(id, std::uint32_t{0});  // a refused timer hands out no id
		QCOMPARE(ticks, 0);

		// The widest period Qt can run (about 24.8 days) is still accepted, and takes the first id:
		// a refusal consumed none. It cannot fire inside a case.
		QVERIFY(host.registerTimer(widest, [&](std::uint32_t) { ++ticks; }, &id));
		QCOMPARE(id, std::uint32_t{1});
		QCOMPARE(host.timerCount(), 1);
		QCOMPARE(ticks, 0);
		QVERIFY(host.unregisterTimer(id));
		QCOMPARE(host.timerCount(), 0);
	}
};

QTEST_GUILESS_MAIN(PluginEditorHostTest)
#include "PluginEditorHostTest.moc"
