/*
 * PortMappingGrantTest.h - split-out cases for PortMappingCodecTest: a gateway's
 *                          success answer that grants no mapping, and the nonce a
 *                          PCP renewal must keep (0.5.0 F6)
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

// Definitions split from PortMappingCodecTest.cpp to keep that file under the per-file length ratchet, as
// ExportWavDitherInterleavedTest.h is split from ExportWavDitherTest.cpp. They are the fake gateway's answer,
// with the lease and external port a test injects, and the tests that drive a success answer granting neither.

namespace
{

QByteArray be16(quint16 value)
{
	return be32(value).right(2);
}

} // namespace

QByteArray PortMappingCodecTest::replyTo(const QByteArray& request) const
{
	if (m_mode == Gateway::Silent) { return QByteArray(); }
	if (request.at(0) == 2)
	{
		if (m_mode == Gateway::Pcp) { return pcpSuccess(request); }
		if (m_mode == Gateway::PcpShortError) { return hex("02810002") + be32(300) + hex("000003e8") + QByteArray(12, '\0'); }
		return hex("00810001000003e8");
	}
	if (request.size() == 2) { return hex("00800000000003e8cb007107"); }  // external 203.0.113.7
	// A TCP map: external is 40000 for the recorded 41740, and one higher for every port above it.
	const quint16 internal = (static_cast<quint8>(request.at(4)) << 8) | static_cast<quint8>(request.at(5));
	const quint16 external = grantedPort(static_cast<quint16>(40000 + internal - 41740));
	return hex("00820000000003e8") + request.mid(4, 2) + be16(external) + be32(m_grantedLifetime);
}

//! The external port a success answer names: the recorded one, unless a test injects the one to grant.
quint16 PortMappingCodecTest::grantedPort(quint16 recorded) const
{
	return m_grantedExternalPort >= 0 ? static_cast<quint16>(m_grantedExternalPort) : recorded;
}

QByteArray PortMappingCodecTest::pcpSuccess(const QByteArray& request) const
{
	QByteArray reply = hex("02810000") + be32(m_grantedLifetime) + hex("000003e8") + QByteArray(12, '\0');
	reply += request.mid(24, 12);                       // the nonce
	reply += hex("06000000") + request.mid(40, 2);       // protocol, reserved, internal port
	reply += be16(grantedPort(40001)) + hex("00000000000000000000ffffcb007108");  // 40001 on 203.0.113.8
	return reply;
}

//! A success answer that grants a zero lifetime grants the mapping's deletion, not a mapping (RFC 6886 3.3 lets
//! the gateway shorten the lease to nothing), and PortMapping never renews a zero lease, so reporting it as open
//! would name a port the router shut. A deletion request (lifetime 0) expects exactly that answer and stays ok.
void PortMappingCodecTest::pcpZeroLeaseIsNotAMapping()
{
	m_mode = Gateway::Pcp;
	m_grantedLifetime = 0;
	const MappingResult rejected = runMapper();
	QVERIFY(!rejected.ok);
	QVERIFY2(rejected.message.contains(QStringLiteral("zero lifetime")), qPrintable(rejected.message));
	QVERIFY(rejected.method.isEmpty());  // PCP granted nothing, and NAT-PMP gave the same answer

	m_grantedExternalPort = 0;  // the answer to a delete: lifetime 0 and no port
	const MappingResult deleted = runMapper(0, 0);
	QVERIFY2(deleted.ok, qPrintable(deleted.message));
	QCOMPARE(deleted.method, QStringLiteral("pcp"));
}

//! The same zero lease over NAT-PMP: the attempt fails there and then instead of being retried or reported open.
void PortMappingCodecTest::natPmpZeroLeaseIsNotAMapping()
{
	m_mode = Gateway::PmpOnly;
	m_grantedLifetime = 0;
	const MappingResult result = runMapper();
	QVERIFY(!result.ok);
	QVERIFY2(result.message.contains(QStringLiteral("zero lifetime")), qPrintable(result.message));
	QVERIFY(result.method.isEmpty());
	QCOMPARE(m_requests.size(), 3);  // PCP refused, address, the map answer: a granted nothing is final
}

//! A refusal may carry only the common header (24 bytes, RFC 6887 7.2 marks opcode data optional): the result
//! code is the answer, it must not be read as no response at all. A header-only success grants nothing and so
//! is invalid, and a response shorter than the header is not a PCP response. NAT-PMP's refusal is its 8-byte
//! common header with the same rule, while a short NAT-PMP success stays invalid (truncated, not granted).
void PortMappingCodecTest::pcpShortErrorDecode()
{
	QVERIFY(decodePmpReply(hex("0082000200000064")).valid);
	QVERIFY(decodePmpReply(hex("0080000200000064")).valid);
	QVERIFY(!decodePmpReply(hex("0082000000000064")).valid);
	QVERIFY(!decodePmpReply(hex("0080000000000064")).valid);
	const QByteArray nonce = hex("0102030405060708090a0b0c");
	QByteArray headerOnly = hex("02810002") + be32(300) + hex("000003e8") + QByteArray(12, '\0');
	QCOMPARE(headerOnly.size(), 24);
	const PcpReply refused = decodePcpReply(headerOnly, nonce);
	QVERIFY(refused.valid);
	QCOMPARE(refused.result, quint8(2));
	headerOnly[3] = char(0);
	QVERIFY(!decodePcpReply(headerOnly, nonce).valid);
	headerOnly[3] = char(2);
	QVERIFY(!decodePcpReply(headerOnly.left(23), nonce).valid);
}

//! A header-only PCP refusal is a refusal, not silence: the mapper falls back to NAT-PMP at once instead of
//! spending the PCP retries on a gateway that already answered.
void PortMappingCodecTest::pcpShortErrorFallsBackToNatPmp()
{
	m_mode = Gateway::PcpShortError;
	const MappingResult result = runMapper();
	QVERIFY2(result.ok, qPrintable(result.message));
	QCOMPARE(result.method, QStringLiteral("nat-pmp"));
	QCOMPARE(m_requests.size(), 3);
	QCOMPARE(m_requests.at(1), encodePmpAddressRequest());
}

//! A success answer without an external port opens nothing either, on both protocols.
void PortMappingCodecTest::grantedPortZeroIsNotAMapping()
{
	m_mode = Gateway::PmpOnly;
	m_grantedExternalPort = 0;
	const MappingResult natPmp = runMapper();
	QVERIFY(!natPmp.ok);
	QVERIFY2(natPmp.message.contains(QStringLiteral("external port")), qPrintable(natPmp.message));
	QVERIFY(natPmp.method.isEmpty());

	m_mode = Gateway::Pcp;
	const MappingResult pcp = runMapper();
	QVERIFY(!pcp.ok);
	QVERIFY2(pcp.message.contains(QStringLiteral("external port")), qPrintable(pcp.message));
	QVERIFY(pcp.method.isEmpty());
}

//! Endpoints that keep every socket on the loopback: the fake gateway, the UPnP search and this host.
PortMapping::TestEndpoints PortMappingCodecTest::loopbackEndpoints()
{
	PortMapping::TestEndpoints endpoints;
	endpoints.gateway = QHostAddress(QHostAddress::LocalHost);
	endpoints.gatewayPort = m_gateway.localPort();
	endpoints.local = QHostAddress(QStringLiteral("192.168.1.20"));
	endpoints.upnpSearch = QHostAddress(QHostAddress::LocalHost);
	endpoints.upnpSearchPort = m_gateway.localPort();
	return endpoints;
}

//! Drops datagrams an earlier test left queued on the gateway (a PortMapping destructor's delete), so a test
//! can count exactly the requests it sends.
void PortMappingCodecTest::discardQueuedGatewayDatagrams()
{
	while (m_gateway.hasPendingDatagrams()) { m_gateway.receiveDatagram(); }
	m_requests.clear();
}

//! A PCP renewal must extend the same mapping: the nonce is part of a PCP mapping's identity, so a renewal with
//! a new one makes the router create a second mapping and leaves the first until its lease ends. The delete on
//! stop must name the renewed mapping too, and a distinct mapping after stop must get a new nonce.
void PortMappingCodecTest::pcpRenewalKeepsTheMappingNonce()
{
	m_mode = Gateway::Pcp;
	discardQueuedGatewayDatagrams();
	PortMapping mapping;
	mapping.setTestEndpoints(loopbackEndpoints());
	mapping.findChild<PmpMapper*>()->setRetrySchedule({60000});
	QSignalSpy finished(&mapping, &PortMapping::finished);
	mapping.start(41740);
	QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 5000);
	QCOMPARE(m_requests.size(), 1);
	const QByteArray nonce = m_requests.first().mid(24, 12);
	QCOMPARE(nonce.size(), 12);
	auto* renew = mapping.m_renew;
	QVERIFY(renew);
	QVERIFY(renew->isActive());  // armed at half the lease; the test never waits for its real-time timeout
	renew->stop();
	mapping.renew();
	QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 2, 5000);
	QCOMPARE(m_requests.size(), 2);
	QCOMPARE(m_requests.at(1).left(2), hex("0201"));
	QCOMPARE(m_requests.at(1).mid(24, 12), nonce);  // the same PCP mapping, extended
	mapping.stop();
	QTRY_COMPARE_WITH_TIMEOUT(m_requests.size(), 3, 5000);
	QCOMPARE(m_requests.at(2).left(2), hex("0201"));
	QCOMPARE(m_requests.at(2).mid(4, 4), be32(0));  // the lifetime-0 delete ...
	QCOMPARE(m_requests.at(2).mid(24, 12), nonce);  // ... names the mapping that was renewed
	mapping.start(41740);  // a distinct mapping is a new identity
	QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 3, 5000);
	QCOMPARE(m_requests.size(), 4);
	QVERIFY(m_requests.at(3).mid(24, 12) != nonce);
}

//! A renewal whose PCP step is refused falls back to NAT-PMP, whose result has no nonce: the PCP mapping the
//! renewal was extending must be expired first, or nothing can ever delete it and it stays until its lease ends.
void PortMappingCodecTest::pcpRenewalFallingBackExpiresTheOldMapping()
{
	m_mode = Gateway::Pcp;
	discardQueuedGatewayDatagrams();
	PortMapping mapping;
	mapping.setTestEndpoints(loopbackEndpoints());
	mapping.findChild<PmpMapper*>()->setRetrySchedule({60000});
	QSignalSpy finished(&mapping, &PortMapping::finished);
	mapping.start(41740);
	QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 5000);
	const QByteArray nonce = m_requests.first().mid(24, 12);
	m_mode = Gateway::PmpOnly;  // the gateway stops speaking PCP: the renewal falls back
	auto* renew = mapping.m_renew;
	QVERIFY(renew);
	renew->stop();
	mapping.renew();
	QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 2, 5000);
	const MappingResult renewed = finished.last().first().value<MappingResult>();
	QVERIFY2(renewed.ok, qPrintable(renewed.message));
	QCOMPARE(renewed.method, QStringLiteral("nat-pmp"));
	QCOMPARE(m_requests.size(), 5);  // the PCP renewal, its delete, then NAT-PMP's address and map
	QCOMPARE(m_requests.at(1).mid(24, 12), nonce);  // the renewal asked for the same PCP mapping
	QCOMPARE(m_requests.at(2).left(2), hex("0201"));
	QCOMPARE(m_requests.at(2).mid(4, 4), be32(0));  // and expired it before NAT-PMP took over
	QCOMPARE(m_requests.at(2).mid(24, 12), nonce);
}
