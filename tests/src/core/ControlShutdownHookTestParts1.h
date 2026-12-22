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

void ControlShutdownHookTest::init() {
	// Each case starts from an empty hook store. Draining is safe: the hooks
	// this test registers are counters it owns, and a case that failed
	// before its own runShutdownHooks() must not leak into the next one.
	ControlRegistry* registry = ControlRegistry::instance();
	registry->runShutdownHooks();
	QCOMPARE(registry->shutdownHookCount(), 0);
}
void ControlShutdownHookTest::windowsCapsActivePipeClientsAndReusesFreedSlot() {
#if !defined(Q_OS_WIN)
	QSKIP("the named-pipe client limit is enforced by the Windows transport");
#else
	ControlServer server(ControlRegistry::instance());
	const QString pipeName = QStringLiteral("\\\\.\\pipe\\zene-client-cap-%1-%2")
		.arg(static_cast<qulonglong>(GetCurrentProcessId()))
		.arg(static_cast<qulonglong>(GetTickCount64()));
	QString error;
	QVERIFY2(server.listen(pipeName, &error), qPrintable(error));

	std::vector<TestPipe> clients;
	clients.reserve(ControlServer::MaxClients);
	for (int index = 0; index < ControlServer::MaxClients; ++index)
	{
		TestPipe client = connectTestPipe(pipeName, 5000);
		QVERIFY2(client.isValid(), "could not connect one of the 64 allowed pipe clients");
		clients.push_back(std::move(client));
	}

	TestPipe excess = connectTestPipe(pipeName, 5000);
	QVERIFY2(excess.isValid(), "the listener stopped while refusing an excess pipe client");
	QByteArray response;
	QVERIFY2(sendMalformedRequest(excess, &response) == PipeExchange::Closed,
		"an excess pipe client received a response instead of being disconnected");

	clients.front().close();
	QElapsedTimer reuseTimeout;
	reuseTimeout.start();
	bool reused = false;
	while (!reused && reuseTimeout.elapsed() < 5000)
	{
		TestPipe replacement = connectTestPipe(pipeName, 1000);
		if (!replacement.isValid()) { QTest::qWait(10); continue; }
		response.clear();
		const PipeExchange exchange = sendMalformedRequest(replacement, &response);
		if (exchange == PipeExchange::Replied)
		{
			clients.push_back(std::move(replacement));
			reused = true;
		}
		else if (exchange == PipeExchange::Failed || exchange == PipeExchange::TimedOut)
		{
			QFAIL("the freed client slot produced neither a reply nor a closed pipe");
		}
		QTest::qWait(10);
	}
	QVERIFY2(reused, "a freed pipe-client slot was not reusable");
#endif
}
void ControlShutdownHookTest::everyNonblankRequestEmitsItsExchange() {
	ControlServer server(ControlRegistry::instance());
	QSignalSpy exchanged(&server, &ControlServer::exchanged);
	QVERIFY(exchanged.isValid());

	const QByteArray malformedRequest = QByteArrayLiteral("{");
	const QByteArray malformedResponse = server.dispatchLine(malformedRequest);
	QCOMPARE(exchanged.size(), 1);
	QCOMPARE(exchanged.at(0).at(0).toByteArray(), malformedRequest);
	QCOMPARE(exchanged.at(0).at(1).toByteArray(), malformedResponse);

	const QByteArray missingIdRequest = QByteArrayLiteral("{\"cmd\":\"mixer.get_state\"}");
	const QByteArray missingIdResponse = server.dispatchLine(missingIdRequest);
	QCOMPARE(exchanged.size(), 2);
	QCOMPARE(exchanged.at(1).at(0).toByteArray(), missingIdRequest);
	QCOMPARE(exchanged.at(1).at(1).toByteArray(), missingIdResponse);
}
#if defined(Q_OS_WIN)
void ControlShutdownHookTest::anIdleNamedPipePeerIsDisconnected() {
	ControlServer server(ControlRegistry::instance());
	const QString path = QStringLiteral("\\\\.\\pipe\\zene-control-idle-%1-%2")
		.arg(GetCurrentProcessId()).arg(GetTickCount64());
	QString error;
	QVERIFY2(server.listen(path, &error), qPrintable(error));

	TestWinHandle pipe;
	pipe.handle = connectToNamedPipe(path);
	QVERIFY2(pipe.handle != INVALID_HANDLE_VALUE, "could not connect to the test named pipe");
	QElapsedTimer idleWait;
	idleWait.start();
	TestWinHandle event;
	event.handle = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	QVERIFY(event.handle != nullptr);

	char byte = 0;
	DWORD bytesRead = 0;
	OVERLAPPED operation{};
	operation.hEvent = event.handle;
	if (ReadFile(pipe.handle, &byte, sizeof(byte), &bytesRead, &operation))
	{
		QCOMPARE(bytesRead, DWORD{0});
		QVERIFY(idleWait.elapsed() >= ControlServer::ClientIdleTimeoutMs - 5000);
		return;
	}
	const DWORD startError = GetLastError();
	if (startError == ERROR_BROKEN_PIPE || startError == ERROR_PIPE_NOT_CONNECTED)
	{
		QVERIFY(idleWait.elapsed() >= ControlServer::ClientIdleTimeoutMs - 5000);
		return;
	}
	QVERIFY2(startError == ERROR_IO_PENDING, "the named-pipe read did not pend");

	const DWORD wait = WaitForSingleObject(event.handle,
		static_cast<DWORD>(ControlServer::ClientIdleTimeoutMs + 5000));
	if (wait != WAIT_OBJECT_0)
	{
		CancelIoEx(pipe.handle, &operation);
		GetOverlappedResult(pipe.handle, &operation, &bytesRead, TRUE);
		QVERIFY2(false, "the idle named-pipe client was not disconnected before the deadline");
	}

	QVERIFY(idleWait.elapsed() >= ControlServer::ClientIdleTimeoutMs - 5000);
	const BOOL completed = GetOverlappedResult(pipe.handle, &operation, &bytesRead, FALSE);
	const DWORD completionError = completed ? ERROR_SUCCESS : GetLastError();
	const bool disconnected = (completed && bytesRead == 0)
		|| (!completed && (completionError == ERROR_BROKEN_PIPE
			|| completionError == ERROR_PIPE_NOT_CONNECTED));
	QVERIFY2(disconnected, "the idle named-pipe read completed without a disconnect");
}
#endif
#if defined(Q_OS_WIN)
void ControlShutdownHookTest::aTrickledIncompleteNamedPipeRequestDoesNotExtendTheDeadline() {
	ControlServer server(ControlRegistry::instance());
	const QString path = QStringLiteral("\\\\.\\pipe\\zene-control-trickle-%1-%2")
		.arg(GetCurrentProcessId()).arg(GetTickCount64());
	QString error;
	QVERIFY2(server.listen(path, &error), qPrintable(error));

	TestWinHandle pipe;
	pipe.handle = connectToNamedPipe(path);
	QVERIFY2(pipe.handle != INVALID_HANDLE_VALUE, "could not connect to the test named pipe");
	TestWinHandle writeEvent;
	writeEvent.handle = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	QVERIFY(writeEvent.handle != nullptr);

	QElapsedTimer trickleWait;
	trickleWait.start();
	bool disconnected = false;
	while (trickleWait.elapsed() < ControlServer::ClientIdleTimeoutMs + 5000)
	{
		DWORD writeError = ERROR_SUCCESS;
		if (!writeIncompletePipeByte(pipe.handle, writeEvent.handle, &writeError))
		{
			QVERIFY2(isNamedPipeDisconnect(writeError),
				"the incomplete-request trickle write failed unexpectedly");
			disconnected = true;
			break;
		}
		Sleep(250);
	}

	QVERIFY(trickleWait.elapsed() >= ControlServer::ClientIdleTimeoutMs - 5000);
	QVERIFY2(disconnected,
		"trickling an incomplete request kept the named-pipe client alive past its deadline");
}
#endif
void ControlShutdownHookTest::anEmptyPipeNameIsRefusedAtListenTime() {
	// The behavioural half, on every platform: the shape rules are pure Qt
	// (include/ControlPipePath.h) and listenWin32() calls this very function
	// on Windows, so the empty-name refusal is executed here, not scanned
	// for. An empty component, a too-short path, or a bare-namespace-shaped
	// name with a different case must all be refused; a one-character name
	// and a longest-legal name must pass; one past the bound must refuse.
	const QString bareNamespace = QStringLiteral("\\\\.\\pipe\\");
	QVERIFY2(!control::pipePathShapeError(bareNamespace).isEmpty(),
		"the bare namespace (empty pipe name) was accepted");
	QVERIFY2(!control::pipePathShapeError(QStringLiteral("\\\\.\\PIPE\\")).isEmpty(),
		"the bare namespace in another case was accepted");
	QVERIFY2(!control::pipePathShapeError(QString()).isEmpty(),
		"an empty path was accepted");
	QVERIFY(control::pipePathShapeError(QStringLiteral("\\\\.\\pipe\\x")).isEmpty());
	QVERIFY(control::pipePathShapeError(
		bareNamespace + QString(256 - bareNamespace.size(), QLatin1Char('x'))).isEmpty());
	QVERIFY2(!control::pipePathShapeError(
		bareNamespace + QString(257 - bareNamespace.size(), QLatin1Char('x'))).isEmpty(),
		"a name past the 256-character bound was accepted");

#if defined(Q_OS_WIN)
	// The end-to-end half, Windows only: the refusal reaches listen() as the
	// typed InvalidArgs kind, leaves no listener and no hook behind, and a
	// valid name on the same server still listens afterwards.
	ControlRegistry* registry = ControlRegistry::instance();
	ControlServer server(registry);
	QString error;
	QVERIFY2(!server.listen(bareNamespace, &error),
		"listen() accepted the bare namespace with an empty pipe name");
	QCOMPARE(server.lastErrorKind(), ControlErrorKind::InvalidArgs);
	QVERIFY2(!server.isListening(), "the empty pipe name left the server listening");
	QCOMPARE(registry->shutdownHookCount(), 0);
	const QString pipeName = QStringLiteral("\\\\.\\pipe\\zene-empty-name-%1-%2")
		.arg(static_cast<qulonglong>(GetCurrentProcessId()))
		.arg(static_cast<qulonglong>(GetTickCount64()));
	QVERIFY2(server.listen(pipeName, &error), qPrintable(error));
	QVERIFY2(server.isListening(), "listen() refused a valid pipe name after the refusal");
	QCOMPARE(registry->shutdownHookCount(), 1);
	server.close();
	QCOMPARE(registry->shutdownHookCount(), 0);
#endif
}
void ControlShutdownHookTest::aHookSurvivesTheRegistryInstanceItWasRegisteredOn() {
	ControlRegistry* registry = ControlRegistry::instance();
	int ran = 0;
	const ControlRegistry::ShutdownHookId id = registry->addShutdownHook([&ran]() { ++ran; });
	QVERIFY2(id != 0, "the first registered hook was given the 'no hook' id");
	QCOMPARE(registry->shutdownHookCount(), 1);

	// The instance that comes back must be a NEW object, and the observable
	// is the destroyed instance's own state - NOT its address. `new` is
	// allowed to hand back the bytes `delete` has just freed, and on
	// linux-x86_64 run 35126160372 it did: the pointer comparison this slot
	// used to make reported "destroy() did not build a new instance for
	// instance()" on CI while every other fact in that run shows the
	// recreation happening (the hook count is 1 over a store that outlives
	// the instance, and the hook is run below by the instance that came
	// back). A rebuilt registry cannot carry the destroyed one's marker; an
	// instance() that did NOT destroy-and-rebuild - the failure this case is
	// here for - cannot lose it.
	const QString marker = QStringLiteral("registered-on-the-destroyed-instance");
	registry->setObjectName(marker);
	QCOMPARE(registry->objectName(), marker);   // the marker is observable at all

	ControlRegistry::destroy();
	ControlRegistry* recreated = ControlRegistry::instance();
	QVERIFY2(recreated->objectName() != marker,
		"destroy() did not build a new instance for instance(): the registry it "
		"handed back still carries the state of the one that was destroyed");

	// The guard's own call, on the re-created instance, with no argument
	// pointing at the old one: the hook still has to run.
	recreated->runShutdownHooks();
	QCOMPARE(ran, 1);
	QCOMPARE(recreated->shutdownHookCount(), 0);
}
void ControlShutdownHookTest::aLiveServerHookRunsThroughARecreatedRegistry() {
#if !defined(Q_OS_UNIX)
	QSKIP("the control socket is AF_UNIX only; listen() refuses on this platform");
#else
	ControlRegistry* registry = ControlRegistry::instance();
	QTemporaryDir dir(QDir::tempPath() + QStringLiteral("/zene-hook-XXXXXX"));
	QVERIFY2(dir.isValid(), "no temporary directory for the socket path");
	const QString path = dir.filePath(QStringLiteral("recreated-registry.sock"));
	const QString marker = QStringLiteral("old-registry-instance");

	ControlServer server(registry);
	QString error;
	QVERIFY2(server.listen(path, &error), qPrintable(error));
	registry->setObjectName(marker);
	QCOMPARE(registry->shutdownHookCount(), 1);

	ControlRegistry::destroy();
	ControlRegistry* recreated = ControlRegistry::instance();
	QVERIFY2(recreated->objectName() != marker,
		"destroy() did not replace the registry used by the live server");
	QCOMPARE(recreated->shutdownHookCount(), 1);

	recreated->runShutdownHooks();
	QVERIFY(!server.isListening());
	QVERIFY2(!QFile::exists(path), "the live server hook left its socket behind");
	QCOMPARE(recreated->shutdownHookCount(), 0);
#endif
}
void ControlShutdownHookTest::shutdownHookRemovalDoesNotRequireARegistryInstance() {
	using RemovalFunction = decltype(&ControlRegistry::removeShutdownHook);
	QVERIFY2((std::is_invocable_r_v<bool, RemovalFunction, ControlRegistry::ShutdownHookId>),
		"shutdown hook removal still requires a registry instance");
}
void ControlShutdownHookTest::theOwnerTakesItsHookWithItWhenItDies() {
#if !defined(Q_OS_UNIX)
	QSKIP("the control socket is AF_UNIX only; listen() refuses on this platform");
#else
	ControlRegistry* registry = ControlRegistry::instance();
	QTemporaryDir dir(QDir::tempPath() + QStringLiteral("/zene-hook-XXXXXX"));
	QVERIFY2(dir.isValid(), "no temporary directory for the socket path");
	const QString path = dir.filePath(QStringLiteral("shutdown-hook.sock"));

	{
		ControlServer server(registry);
		QString error;
		QVERIFY2(server.listen(path, &error), qPrintable(error));
		QVERIFY2(server.isListening(), "listen() succeeded without a listener");
		QVERIFY2(QFile::exists(path), "listen() bound no socket file");
		QCOMPARE(registry->shutdownHookCount(), 1);
	}

	// The server is gone. Its hook closed over `this`, so it must be gone
	// too: a hook left behind is a call on freed memory, and the shutdown
	// path is the one route where it might be that hook alone.
	QCOMPARE(registry->shutdownHookCount(), 0);
	QVERIFY2(!QFile::exists(path),
		"the server died and left its socket file behind - the shutdown contract is "
		"\"gone on exit\", and a live server's close() removes it");
	// And the shutdown path still runs cleanly with nothing registered.
	registry->runShutdownHooks();
#endif
}
void ControlShutdownHookTest::aSingleOversizedReplyDoesNotExceedTheQueueCap() {
#if !defined(Q_OS_UNIX)
	QSKIP("the control socket is AF_UNIX only; listen() refuses on this platform");
#else
	ControlRegistry::setReady(true);
	ReadyStateReset readyStateReset;
	ControlRegistry* registry = ControlRegistry::instance();
	const QString payload(ControlServer::MaxQueuedReplyBytes + 1024 * 1024,
		QLatin1Char('x'));
	ControlCommand command;
	command.id = QStringLiteral("test.oversized_reply");
	command.group = QStringLiteral("test");
	command.verb = QStringLiteral("oversized_reply");
	command.description = QStringLiteral("test reply larger than the socket queue cap");
	command.requiresEngine = false;
	command.resultSchema = QJsonObject{
		{QStringLiteral("type"), QStringLiteral("object")},
		{QStringLiteral("required"), QJsonArray{QStringLiteral("payload")}},
		{QStringLiteral("properties"), QJsonObject{
			{QStringLiteral("payload"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}}}}};
	command.handler = [payload](const QJsonObject&) {
		return ControlResult::success(QJsonObject{{QStringLiteral("payload"), payload}});
	};
	registry->registerCommand(command);

	QTemporaryDir dir(QDir::tempPath() + QStringLiteral("/zene-reply-XXXXXX"));
	QVERIFY2(dir.isValid(), "no temporary directory for the socket path");
	const QString path = dir.filePath(QStringLiteral("oversized-reply.sock"));
	ControlServer server(registry);
	QString error;
	QVERIFY2(server.listen(path, &error), qPrintable(error));
	QSignalSpy exchanged(&server, &ControlServer::exchanged);
	QVERIFY(exchanged.isValid());

	TestSocket client;
	client.fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
	QVERIFY(client.fd >= 0);
	int receiveBufferBytes = 1024;
	QVERIFY(::setsockopt(client.fd, SOL_SOCKET, SO_RCVBUF, &receiveBufferBytes,
		sizeof(receiveBufferBytes)) == 0);
	sockaddr_un address{};
	address.sun_family = AF_UNIX;
	const QByteArray nativePath = QFile::encodeName(path);
	QVERIFY(nativePath.size() < static_cast<qsizetype>(sizeof(address.sun_path)));
	std::memcpy(address.sun_path, nativePath.constData(), static_cast<size_t>(nativePath.size() + 1));
	QVERIFY(::connect(client.fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
	const int flags = ::fcntl(client.fd, F_GETFL, 0);
	QVERIFY(flags >= 0);
	QVERIFY(::fcntl(client.fd, F_SETFL, flags | O_NONBLOCK) == 0);
	const QByteArray request =
		"{\"id\":1,\"cmd\":\"test.oversized_reply\"}\n";
	QCOMPARE(::write(client.fd, request.constData(), static_cast<size_t>(request.size())),
		static_cast<ssize_t>(request.size()));
	QTRY_COMPARE_WITH_TIMEOUT(exchanged.count(), 1, 10000);
	const qint64 expectedBytes = exchanged.first().at(1).toByteArray().size() + 1;
	const ReplyDrain drain = drainReplyUntilClosedOrComplete(client.fd, expectedBytes);
	QVERIFY2(!drain.failed, "reading the oversized reply failed");
	QVERIFY2(drain.closed && drain.bytes > 0 && drain.bytes < expectedBytes,
		"the server did not retire the client after sending a prefix with an over-cap tail");
#endif
}
void ControlShutdownHookTest::aLargeReplyWithBoundedTailIsSentCompletely() {
#if !defined(Q_OS_UNIX)
	QSKIP("the control socket is AF_UNIX only; listen() refuses on this platform");
#else
	ControlRegistry::setReady(true);
	ReadyStateReset readyStateReset;
	ControlRegistry* registry = ControlRegistry::instance();
	const QString payload(ControlServer::MaxQueuedReplyBytes + 1024,
		QLatin1Char('x'));
	ControlCommand command;
	command.id = QStringLiteral("test.bounded_tail_reply");
	command.group = QStringLiteral("test");
	command.verb = QStringLiteral("bounded_tail_reply");
	command.description = QStringLiteral("test reply larger than the socket queue cap");
	command.requiresEngine = false;
	command.resultSchema = QJsonObject{
		{QStringLiteral("type"), QStringLiteral("object")},
		{QStringLiteral("required"), QJsonArray{QStringLiteral("payload")}},
		{QStringLiteral("properties"), QJsonObject{
			{QStringLiteral("payload"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}}}}};
	command.handler = [payload](const QJsonObject&) {
		return ControlResult::success(QJsonObject{{QStringLiteral("payload"), payload}});
	};
	registry->registerCommand(command);

	QTemporaryDir dir(QDir::tempPath() + QStringLiteral("/zene-reply-XXXXXX"));
	QVERIFY2(dir.isValid(), "no temporary directory for the socket path");
	const QString path = dir.filePath(QStringLiteral("bounded-tail-reply.sock"));
	ControlServer server(registry);
	QString error;
	QVERIFY2(server.listen(path, &error), qPrintable(error));
	QSignalSpy exchanged(&server, &ControlServer::exchanged);
	QVERIFY(exchanged.isValid());

	TestSocket client;
	client.fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
	QVERIFY(client.fd >= 0);
	int receiveBufferBytes = 128 * 1024;
	QVERIFY(::setsockopt(client.fd, SOL_SOCKET, SO_RCVBUF, &receiveBufferBytes,
		sizeof(receiveBufferBytes)) == 0);
	sockaddr_un address{};
	address.sun_family = AF_UNIX;
	const QByteArray nativePath = QFile::encodeName(path);
	QVERIFY(nativePath.size() < static_cast<qsizetype>(sizeof(address.sun_path)));
	std::memcpy(address.sun_path, nativePath.constData(), static_cast<size_t>(nativePath.size() + 1));
	QVERIFY(::connect(client.fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
	const int flags = ::fcntl(client.fd, F_GETFL, 0);
	QVERIFY(flags >= 0);
	QVERIFY(::fcntl(client.fd, F_SETFL, flags | O_NONBLOCK) == 0);
	const QByteArray request =
		"{\"id\":1,\"cmd\":\"test.bounded_tail_reply\"}\n";
	QCOMPARE(::write(client.fd, request.constData(), static_cast<size_t>(request.size())),
		static_cast<ssize_t>(request.size()));
	QTRY_COMPARE_WITH_TIMEOUT(exchanged.count(), 1, 10000);
	const qint64 expectedBytes = exchanged.first().at(1).toByteArray().size() + 1;
	QVERIFY(expectedBytes > ControlServer::MaxQueuedReplyBytes);
	int bufferedBytes = 0;
	QVERIFY(::ioctl(client.fd, FIONREAD, &bufferedBytes) == 0);
	QVERIFY(static_cast<qint64>(bufferedBytes) >
		expectedBytes - ControlServer::MaxQueuedReplyBytes);
	QVERIFY(static_cast<qint64>(bufferedBytes) < expectedBytes);
	const ReplyDrain drain = drainReplyUntilClosedOrComplete(client.fd, expectedBytes);
	QVERIFY2(!drain.failed, "reading the bounded-tail oversized reply failed");
	QVERIFY2(!drain.closed && drain.bytes == expectedBytes,
		"the server dropped an oversized reply even though its queued tail fit the cap");
#endif
}
void ControlShutdownHookTest::aClosedListenerTakesItsHookWithItBeforeTheNextListen() {
#if !defined(Q_OS_UNIX)
	QSKIP("the control socket is AF_UNIX only; listen() refuses on this platform");
#else
	ControlRegistry* registry = ControlRegistry::instance();
	QTemporaryDir dir(QDir::tempPath() + QStringLiteral("/zene-hook-XXXXXX"));
	QVERIFY2(dir.isValid(), "no temporary directory for the socket path");
	const QString path = dir.filePath(QStringLiteral("relisten.sock"));

	{
		ControlServer server(registry);
		QString error;

		// First listen: exactly one hook.
		QVERIFY2(server.listen(path, &error), qPrintable(error));
		QVERIFY2(server.isListening(), "listen() succeeded without a listener");
		QCOMPARE(registry->shutdownHookCount(), 1);

		// Stop listening: the hook that closes THIS listener must go with it,
		// not stay behind waiting for the next listen() to overwrite its id.
		server.close();
		QVERIFY2(!server.isListening(), "close() left the listener running");
		QCOMPARE(registry->shutdownHookCount(), 0);

		// Re-listen: a fresh hook, not a second one orphaned behind the old.
		QVERIFY2(server.listen(path, &error), qPrintable(error));
		QCOMPARE(registry->shutdownHookCount(), 1);
	}

	// The owner died: the newest hook is removed by the destructor; the old
	// one must already be gone. A hook left behind captures freed `this`.
	QCOMPARE(registry->shutdownHookCount(), 0);
#endif
}
void ControlShutdownHookTest::closingListenerDisablesNotifierBeforeDeferredDeletion() {
#if !defined(Q_OS_UNIX)
	return;
#else
	ControlRegistry* registry = ControlRegistry::instance();
	QTemporaryDir dir(QDir::tempPath() + QStringLiteral("/zene-notifier-XXXXXX"));
	QVERIFY2(dir.isValid(), "no temporary directory for the socket path");
	const QString path = dir.filePath(QStringLiteral("notifier.sock"));
	int oldActivations = 0;
	{
		ControlServer server(registry);
		QString error;
		QVERIFY2(server.listen(path, &error), qPrintable(error));
		QSocketNotifier* oldNotifier = server.m_notifier;
		QVERIFY(oldNotifier != nullptr);
		QVERIFY(oldNotifier->isEnabled());
		QObject::connect(oldNotifier, &QSocketNotifier::activated, &server,
			[&oldActivations](int) { ++oldActivations; });

		server.close();
		// Before any processEvents() can run the DeferredDelete, close() must
		// already have disabled the notifier: it is still registered on the
		// (now closed) fd integer until the event loop deletes it.
		QVERIFY(server.m_notifier == nullptr);
		QVERIFY2(!oldNotifier->isEnabled(),
			"close() left the listener notifier enabled until deferred deletion");
		QCOMPARE(oldActivations, 0);
		QVERIFY(!server.isListening());

		// Same-turn re-listen reuses the fd integer; the stale notifier must
		// stay disabled while the fresh one is enabled.
		QVERIFY2(server.listen(path, &error), qPrintable(error));
		QVERIFY(server.m_notifier != nullptr);
		QVERIFY(server.m_notifier != oldNotifier);
		QVERIFY(server.m_notifier->isEnabled());
		QVERIFY(!oldNotifier->isEnabled());

		TestSocket client;
		client.fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
		QVERIFY(client.fd >= 0);
		sockaddr_un address{};
		address.sun_family = AF_UNIX;
		const QByteArray nativePath = QFile::encodeName(path);
		QVERIFY(nativePath.size() < static_cast<qsizetype>(sizeof(address.sun_path)));
		std::memcpy(address.sun_path, nativePath.constData(), static_cast<size_t>(nativePath.size() + 1));
		QVERIFY(::connect(client.fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
		QCoreApplication::processEvents(QEventLoop::AllEvents, 1);
		// The deferred deletion may have run by now; do not touch oldNotifier.
		QCOMPARE(oldActivations, 0);
		QVERIFY(server.isListening());

		server.close();
		server.close();
		QVERIFY(!server.isListening());
	}
	QCOMPARE(oldActivations, 0);
#endif
}
