/*
 * CollabTransportTest.cpp - two in-process collaboration endpoints on
 *                           127.0.0.1 with TLS-PSK (0.5.0 F6, WF-050/052)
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

// Complete fixture method definitions; included once after the fixture declaration.

void CollabTransportTest::burstOfShortLinesIsReadInBoundedSteps() {
	// Every line is legal and far below the cap; the burst as a whole is several read steps long.
	const QByteArray line(32, 'x');
	const int lineCount = 16 * 1024;  // about 528 KB delivered in one go
	QByteArray burst;
	for (int i = 0; i < lineCount; ++i) { burst += line; burst += '\n'; }
	auto* socket = new BurstSslSocket(burst);
	CollabLink link(socket, MaxPeerLineBytes);
	int dispatched = 0;
	int mismatched = 0;
	qint64 readAtFirstDispatch = -1;
	connect(&link, &CollabLink::received, this, [&](const QJsonObject&, const QByteArray& receivedLine) {
		if (dispatched == 0) { readAtFirstDispatch = socket->bytesRead(); }
		++dispatched;
		if (receivedLine != line) { ++mismatched; }
	});
	QSignalSpy closed(&link, &CollabLink::closed);
	QTRY_COMPARE_WITH_TIMEOUT(dispatched, lineCount, 10000);

	QVERIFY2(readAtFirstDispatch * 2 <= burst.size(),
		qPrintable(QStringLiteral("the link had read %1 of %2 bytes before it dispatched a single line")
			.arg(readAtFirstDispatch).arg(burst.size())));
	QVERIFY2(socket->readBufferSize() > 0,
		"the socket's read buffer is unlimited, so the peer decides how much this connection buffers");
	QCOMPARE(mismatched, 0);
	QCOMPARE(socket->bytesRead(), qint64(burst.size()));
	QCOMPARE(closed.size(), 1);
	QCOMPARE(closed.first().first().toString(), QStringLiteral("the connection closed"));
}
void CollabTransportTest::lineLongerThanTheReadStepIsStillDelivered() {
	// A legal request far larger than one read step must still arrive whole: the read bound is not a line cap.
	const QByteArray longLine(MaxPeerLineBytes / 4, 'y');
	const QByteArray burst = longLine + '\n' + QByteArrayLiteral("tail\n");
	auto* socket = new BurstSslSocket(burst);
	CollabLink link(socket, MaxPeerLineBytes);
	QList<QByteArray> received;
	QSignalSpy closed(&link, &CollabLink::closed);
	connect(&link, &CollabLink::received, this,
		[&](const QJsonObject&, const QByteArray& line) { received.append(line); });
	QTRY_COMPARE_WITH_TIMEOUT(received.size(), 2, 10000);

	QCOMPARE(received.first(), longLine);
	QCOMPARE(received.last(), QByteArrayLiteral("tail"));
	QCOMPARE(closed.size(), 1);
	QCOMPARE(closed.first().first().toString(), QStringLiteral("the connection closed"));
}
void CollabTransportTest::largeLineArrivesOverASocketWithABoundedReadBuffer() {
	// The read bound must not stall a line larger than it: over a real socket the link keeps draining in steps
	// and reassembles the line, instead of waiting for bytes that never arrive.
	QTcpServer server;
	QVERIFY(server.listen(QHostAddress::LocalHost, 0));
	auto socket = std::make_unique<QSslSocket>();
	socket->connectToHost(QHostAddress::LocalHost, server.serverPort());
	QVERIFY(socket->waitForConnected(5000));
	QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 5000);
	auto peer = std::unique_ptr<QTcpSocket>(server.nextPendingConnection());
	CollabLink link(socket.release(), MaxPeerLineBytes);
	QList<QByteArray> received;
	connect(&link, &CollabLink::received, this,
		[&](const QJsonObject&, const QByteArray& line) { received.append(line); });

	const QByteArray longLine(MaxPeerLineBytes / 4, 'z');
	const QByteArray burst = longLine + '\n' + QByteArrayLiteral("tail\n");
	QCOMPARE(peer->write(burst), qint64(burst.size()));
	QVERIFY(peer->waitForBytesWritten(5000));
	QTRY_COMPARE_WITH_TIMEOUT(received.size(), 2, 10000);
	QCOMPARE(received.first(), longLine);
	QCOMPARE(received.last(), QByteArrayLiteral("tail"));
	QVERIFY(link.isOpen());
}
