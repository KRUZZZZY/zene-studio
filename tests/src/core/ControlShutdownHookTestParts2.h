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

// Complete fixture method definitions; included once after the fixture declaration.

void ControlShutdownHookTest::removalIsTargetedAndTheStoreIsDrainedOnce() {
	ControlRegistry* registry = ControlRegistry::instance();
	int first = 0;
	int second = 0;
	const ControlRegistry::ShutdownHookId firstId =
		registry->addShutdownHook([&first]() { ++first; });
	const ControlRegistry::ShutdownHookId secondId =
		registry->addShutdownHook([&second]() { ++second; });
	QVERIFY(firstId != secondId);
	QCOMPARE(registry->shutdownHookCount(), 2);

	QVERIFY2(registry->removeShutdownHook(firstId), "the first hook could not be removed");
	QVERIFY2(!registry->removeShutdownHook(firstId), "an id was removed twice");
	QVERIFY2(!registry->removeShutdownHook(0), "the 'no hook' id removed something");
	QCOMPARE(registry->shutdownHookCount(), 1);

	registry->runShutdownHooks();
	QCOMPARE(first, 0);
	QCOMPARE(second, 1);

	registry->runShutdownHooks();
	QCOMPARE(second, 1);
	QCOMPARE(registry->shutdownHookCount(), 0);
}

// Cluster new-p21-99: one hook that throws must not take the rest of the exit
// path with it. runShutdownHooks() drains the store before it runs anything, so
// an exception that escapes the loop drops every hook after the throwing one
// with no later pass that could run them; the route this exists for is
// ControlSession.cpp's last-resort guard, where the socket hook is the only
// thing that unlinks the control socket's file before std::_Exit(). The case
// asserts the two neighbours of the throwing hook each ran exactly once and that
// nothing escaped, in registration order, with no timing involved.
void ControlShutdownHookTest::aThrowingHookDoesNotAbortTheRemainingHooks() {
	ControlRegistry* registry = ControlRegistry::instance();
	int before = 0;
	int throwing = 0;
	int after = 0;
	registry->addShutdownHook([&before]() { ++before; });
	registry->addShutdownHook([&throwing]() { ++throwing; throw std::runtime_error("hook failed"); });
	registry->addShutdownHook([&after]() { ++after; });
	QCOMPARE(registry->shutdownHookCount(), 3);

	QVERIFY2(!runShutdownHooksEscapingException(), "a hook's exception escaped runShutdownHooks()");
	QCOMPARE(before, 1);
	QCOMPARE(throwing, 1);
	QCOMPARE(after, 1);
	QCOMPARE(registry->shutdownHookCount(), 0);
}

// Exhaustion: the worst case is every hook failing. Nothing may escape, each one
// still gets its single run, and the store must not be left holding a hook the
// exited process would never run.
void ControlShutdownHookTest::everyThrowingHookIsContainedAndTheStoreIsDrainedOnce() {
	ControlRegistry* registry = ControlRegistry::instance();
	int first = 0;
	int second = 0;
	registry->addShutdownHook([&first]() { ++first; throw std::runtime_error("first hook failed"); });
	registry->addShutdownHook([&second]() { ++second; throw std::runtime_error("second hook failed"); });
	QCOMPARE(registry->shutdownHookCount(), 2);

	QVERIFY2(!runShutdownHooksEscapingException(), "a hook's exception escaped runShutdownHooks()");
	QCOMPARE(first, 1);
	QCOMPARE(second, 1);
	QCOMPARE(registry->shutdownHookCount(), 0);

	// Drained once even though every hook threw: a second pass runs nothing.
	QVERIFY2(!runShutdownHooksEscapingException(), "the drained store raised on a second pass");
	QCOMPARE(first, 1);
	QCOMPARE(second, 1);
}

// Reconfiguration: a hook that re-registers (a re-listen) and then throws. The
// take-and-clear rule keeps its new hook out of the pass it was added in, so it
// must be sitting in the store for the next one - the throw must not lose it or
// the sibling that follows.
void ControlShutdownHookTest::aThrowingHookThatReregistersLeavesTheNewHookForTheNextPass() {
	ControlRegistry* registry = ControlRegistry::instance();
	reregisteredHookRuns = 0;
	int after = 0;
	registry->addShutdownHook([registry]() {
		registry->addShutdownHook([]() { ++reregisteredHookRuns; });
		throw std::runtime_error("hook failed after re-registering");
	});
	registry->addShutdownHook([&after]() { ++after; });
	QCOMPARE(registry->shutdownHookCount(), 2);

	QVERIFY2(!runShutdownHooksEscapingException(), "a hook's exception escaped runShutdownHooks()");
	QCOMPARE(after, 1);
	QCOMPARE(reregisteredHookRuns, 0);
	QCOMPARE(registry->shutdownHookCount(), 1);

	// The hook registered during the failed pass belongs to the next one, and runs.
	QVERIFY2(!runShutdownHooksEscapingException(), "the next pass raised");
	QCOMPARE(reregisteredHookRuns, 1);
	QCOMPARE(registry->shutdownHookCount(), 0);
}

void ControlShutdownHookTest::theShutdownPathUnlinksALiveServersSocket() {
#if !defined(Q_OS_UNIX)
	QSKIP("the control socket is AF_UNIX only; listen() refuses on this platform");
#else
	ControlRegistry* registry = ControlRegistry::instance();
	QTemporaryDir dir(QDir::tempPath() + QStringLiteral("/zene-hook-XXXXXX"));
	QVERIFY2(dir.isValid(), "no temporary directory for the socket path");
	const QString path = dir.filePath(QStringLiteral("live.sock"));

	ControlServer server(registry);
	QString error;
	QVERIFY2(server.listen(path, &error), qPrintable(error));
	QCOMPARE(registry->shutdownHookCount(), 1);

	registry->runShutdownHooks();
	QVERIFY2(!QFile::exists(path), "the shutdown path left the socket file behind");
	QCOMPARE(registry->shutdownHookCount(), 0);

	// The owner is still alive, and still owns a closed server: destroying it
	// now must be safe (the hook it would remove is already gone).
	QVERIFY(!server.isListening());
	QVERIFY2(!registry->removeShutdownHook(0), "0 removed something");
#endif
}
void ControlShutdownHookTest::aClientDeadlineIsAnchoredToTheMonotonicClock() {
#if !defined(Q_OS_UNIX)
	QSKIP("the control socket is AF_UNIX only; listen() refuses on this platform");
#else
	ControlRegistry* registry = ControlRegistry::instance();
	QTemporaryDir dir(QDir::tempPath() + QStringLiteral("/zene-deadline-XXXXXX"));
	QVERIFY2(dir.isValid(), "no temporary directory for the socket path");
	const QString path = dir.filePath(QStringLiteral("deadline.sock"));

	ControlServer server(registry);
	QString error;
	QVERIFY2(server.listen(path, &error), qPrintable(error));

	TestSocket client;
	client.fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
	QVERIFY(client.fd >= 0);
	sockaddr_un address{};
	address.sun_family = AF_UNIX;
	const QByteArray nativePath = QFile::encodeName(path);
	QVERIFY(nativePath.size() < static_cast<qsizetype>(sizeof(address.sun_path)));
	std::memcpy(address.sun_path, nativePath.constData(), static_cast<size_t>(nativePath.size() + 1));
	QVERIFY(::connect(client.fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);

	// The reference the deadline must be measured from, and the wall clock it
	// must NOT be measured from.
	const qint64 monotonicBase = std::chrono::duration_cast<std::chrono::milliseconds>(
		std::chrono::steady_clock::now().time_since_epoch()).count();
	const qint64 wallBase = QDateTime::currentMSecsSinceEpoch();

	server.onNewConnection();
	QCOMPARE(server.m_clients.size(), 1);
	const qint64 deadline = server.m_clients.constBegin()->deadlineMs;

	const qint64 fromMonotonic = deadline - monotonicBase;
	QVERIFY2(fromMonotonic >= ControlServer::ClientIdleTimeoutMs - 1000,
		"the stored deadline is shorter than the idle timeout");
	QVERIFY2(fromMonotonic <= ControlServer::ClientIdleTimeoutMs + 1000,
		"the stored deadline is not anchored to the monotonic clock");
	QVERIFY2(std::llabs(deadline - wallBase) > 1000000000LL,
		"the stored deadline is anchored to the adjustable wall clock");

	// An accept at the client cap must not count as activity on idle peers.
	server.m_clients.begin()->deadlineMs = 1;
	server.reapHungUpClients();
	QCOMPARE(server.m_clients.constBegin()->deadlineMs, qint64{1});
#endif
}

// ---------------------------------------------------------------------------------------
// BUG 15 (cluster 3118): the accept thread is retired before the next one starts
// ---------------------------------------------------------------------------------------
//
// std::thread's move assignment calls std::terminate() when the target is still
// joinable, and a body that returned on its own leaves its std::thread joinable
// until someone joins it. The Windows acceptor is exactly that shape: it breaks
// out of its loop when CreateNamedPipeW fails, clears m_win32Listening on the way
// out, and leaves the joinable thread owned by the server. Assigning the next
// acceptor over it - the pre-fix `m_acceptThread = std::thread(...)` in
// listenWin32() - therefore ended the process on the retry path.
//
// RestartableThread owns that join. This case drives it through the sequence the
// transport uses, including 64 restarts with no join in between - the accept
// loop's failure-and-retry path. No timing decides a result: every body signals a
// semaphore as its last statement and the test waits for that signal. The 30 s
// cap only turns a body that never ran into a failure with a message instead of a
// hang.
void ControlShutdownHookTest::aFinishedAcceptThreadIsJoinedBeforeTheNextStart() {
#if defined(LMMS_HAVE_RESTARTABLE_THREAD)
	RestartableThread acceptThread;
	// close(), closeWin32() and the destructor all call it, the first two on a
	// server that may never have listened.
	acceptThread.join();
	QVERIFY2(!acceptThread.joinable(), "joining nothing made the thread joinable");

	QSemaphore firstBodyRan;
	acceptThread.start([&firstBodyRan]() { firstBodyRan.release(); });
	QVERIFY2(firstBodyRan.tryAcquire(1, 30000), "the first accept body never ran");
	// The body RETURNED on its own - the state a failed acceptor leaves behind.
	// Its std::thread is still joinable, so the next start has to retire it
	// instead of assigning over it.
	QVERIFY2(acceptThread.joinable(),
		"a body that returned left no thread to join: the hazard state was not reached");

	QSemaphore secondBodyRan;
	acceptThread.start([&secondBodyRan]() { secondBodyRan.release(); });  // pre-fix: std::terminate here
	QVERIFY2(secondBodyRan.tryAcquire(1, 30000), "the retried listen body never ran");

	std::atomic<int> bodies{0};
	for (int attempt = 0; attempt < 64; ++attempt)
	{
		QSemaphore ran;
		// No join between attempts: each start() is the one that has to retire the
		// previous, already-finished body - the accept-loop failure and retry path.
		acceptThread.start([&ran, &bodies]() {
			bodies.fetch_add(1);
			ran.release();
		});
		QVERIFY2(ran.tryAcquire(1, 30000), "an accept body did not run");
	}
	acceptThread.join();
	acceptThread.join();  // idempotent, like close() on a listener that already stopped
	QVERIFY2(!acceptThread.joinable(), "the second join made the accept thread joinable");
	QCOMPARE(bodies.load(), 64);

	std::atomic<int> shortLivedBodies{0};
	{
		// The owner's death retires a body that already returned: a destructor that
		// destroyed a still-joinable thread would abort this case.
		RestartableThread shortLived;
		QSemaphore ran;
		shortLived.start([&ran, &shortLivedBodies]() {
			shortLivedBodies.fetch_add(1);
			ran.release();
		});
		QVERIFY2(ran.tryAcquire(1, 30000), "the short-lived body never ran");
	}
	QCOMPARE(shortLivedBodies.load(), 1);
#else
	// The seam is not in this tree: this is the pre-fix shape of the very defect
	// the finding names. A body returns on its own (its std::thread stays
	// joinable) and the next body is moved into the same std::thread object.
	std::thread acceptThread;
	QSemaphore firstBodyRan;
	acceptThread = std::thread([&firstBodyRan]() { firstBodyRan.release(); });
	QVERIFY2(firstBodyRan.tryAcquire(1, 30000), "the first accept body never ran");
	QVERIFY2(acceptThread.joinable(),
		"a body that returned left no thread to join: the hazard state was not reached");

	acceptThread = std::thread([]() {});  // BUG 15: std::terminate, not an exception
	QFAIL("moving a new std::thread over the finished acceptor did not end the process");
#endif
}

// ---------------------------------------------------------------------------------------
// BUG 6 (cluster new-p21-105): a pipe write that takes nothing must end the connection
// ---------------------------------------------------------------------------------------
//
// ControlServerWin32::writeAll chunks a reply into whatever the pipe's buffer accepts:
// `sent += written`, then the tail is offered again. A completion that reports ZERO
// bytes adds nothing to `sent`, so the next iteration offered the SAME range with the
// SAME size - and because only a positive count refreshed the connection's idle
// deadline, not even that bound could end it. WriteFile documents
// lpNumberOfBytesWritten as "potentially erroneous" for an asynchronous handle and
// zeroes it before doing any work, so a TRUE return with zero is a documented outcome,
// not an impossible one. The read side of the same transport already treats a
// zero-byte completion as the end (`readChunk`: `if (got == 0) { return false; }`).
//
// The loop is portable (include/NamedPipeWrite.h) because the Windows half of the
// transport is inside `#if defined(Q_OS_WIN)` and this host compiles none of it. Every
// phase below drives the real loop with a writer that plays the pipe: no timing, no
// sleeps, no threads and no pipe, so a result cannot depend on the clock. A completion
// that takes nothing must end the write as a stall after ONE offer of the range.
//
// There is no fallback branch and no second spelling of the loop here: this case calls
// the product's own function in every configuration. With the zero-progress guard in
// include/NamedPipeWrite.h it passes; with that guard removed - the pre-fix product
// behaviour, which is what step 4b reverses - the SAME assertions run and fail, because
// the loop then re-offers the same range. The stall phase's writer is bounded so such a
// loop reports through those assertions instead of hanging the run.

namespace
{

//! "0,128,256" - the offsets a case offered, as one comparable value.
QString namedPipeWriteOffsets(const QVector<int>& offsets)
{
	QStringList parts;
	for (int offset : offsets) { parts.append(QString::number(offset)); }
	return parts.join(QLatin1Char(','));
}

} // namespace

void ControlShutdownHookTest::namedPipeWriteStopsWhenAChunkTakesNothing() {
	// Normal path: a byte-mode pipe takes what fits, and the tail goes out next call.
	{
		QVector<int> offsets;
		int progress = 0;
		const PipeWriteEnd end = writeAllChunked(300,
			[&offsets](int offset, unsigned int size, unsigned int* written) {
				offsets.append(offset);
				*written = size < 128u ? size : 128u;
				return true;
			},
			[&progress]() { ++progress; });
		QVERIFY2(end == PipeWriteEnd::Complete, "a chunked write did not finish");
		QCOMPARE(namedPipeWriteOffsets(offsets), QStringLiteral("0,128,256"));
		QCOMPARE(progress, 3);
	}

	// Failure: the pipe is gone on the second chunk. A refused chunk is not progress,
	// so it must not refresh the idle deadline either.
	{
		QVector<int> offsets;
		int progress = 0;
		const PipeWriteEnd end = writeAllChunked(300,
			[&offsets](int offset, unsigned int size, unsigned int* written) {
				offsets.append(offset);
				if (offset != 0) { return false; }
				*written = size < 128u ? size : 128u;
				return true;
			},
			[&progress]() { ++progress; });
		QVERIFY2(end == PipeWriteEnd::PeerGone, "a refused chunk was not reported as a lost peer");
		QCOMPARE(namedPipeWriteOffsets(offsets), QStringLiteral("0,128"));
		QCOMPARE(progress, 1);
	}

	// THE BUG: WriteFile returns TRUE and reports zero bytes. The write must end as a
	// stall after ONE offer; the pre-fix loop offered the same range again, and again.
	// The writer refuses the peer after three identical offers, so a loop without the
	// guard stops and reports through the assertions below instead of spinning: with the
	// guard the FIRST offer ends the write, without it the fourth call is what ends it.
	{
		QVector<int> offsets;
		int progress = 0;
		const PipeWriteEnd end = writeAllChunked(300,
			[&offsets](int offset, unsigned int size, unsigned int* written) {
				offsets.append(offset);
				if (offsets.size() > 3) { return false; }  // the bound, for a loop that retries
				*written = 0;
				return size > 0u;  // the pipe accepted the request and completed it
			},
			[&progress]() { ++progress; });
		QVERIFY2(end == PipeWriteEnd::Stalled,
			"a completed zero-byte chunk was not reported as a stall: the same range was "
			"offered again instead of the write ending");
		QCOMPARE(namedPipeWriteOffsets(offsets), QStringLiteral("0"));
		QCOMPARE(progress, 0);
	}

	// Exhaustion: a pipe that takes one byte per call still finishes, and an empty
	// payload asks for no write at all.
	{
		QVector<int> offsets;
		const PipeWriteEnd end = writeAllChunked(4,
			[&offsets](int offset, unsigned int size, unsigned int* written) {
				offsets.append(offset);
				*written = size > 1u ? 1u : size;
				return true;
			},
			[]() {});
		QVERIFY2(end == PipeWriteEnd::Complete, "a pipe that takes one byte per call did not finish");
		QCOMPARE(namedPipeWriteOffsets(offsets), QStringLiteral("0,1,2,3"));

		int attempts = 0;
		const PipeWriteEnd empty = writeAllChunked(0,
			[&attempts](int, unsigned int, unsigned int* written) {
				++attempts;
				*written = 0;
				return true;
			},
			[]() {});
		QVERIFY2(empty == PipeWriteEnd::Complete, "an empty payload was not a complete write");
		QCOMPARE(attempts, 0);
	}

	// Reconfiguration: the pipe's appetite changes while the write is in flight.
	{
		QVector<int> offsets;
		const unsigned int sizes[4] = {1u, 2u, 3u, 4u};
		size_t call = 0;
		const PipeWriteEnd end = writeAllChunked(10,
			[&offsets, &sizes, &call](int offset, unsigned int size, unsigned int* written) {
				offsets.append(offset);
				const unsigned int take = sizes[call % 4];
				*written = size < take ? size : take;
				++call;
				return true;
			},
			[]() {});
		QVERIFY2(end == PipeWriteEnd::Complete,
			"a write did not finish as the pipe's appetite changed");
		QCOMPARE(namedPipeWriteOffsets(offsets), QStringLiteral("0,1,3,6"));
	}
}
