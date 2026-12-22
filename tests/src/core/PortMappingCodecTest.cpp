/*
 * PortMappingCodecTest.cpp - NAT-PMP/PCP against a fake gateway, and the UPnP
 *                            formats against recorded bytes (0.5.0 F6)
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

/*! No router is needed. The fake gateway is a QUdpSocket on 127.0.0.1 that answers the way RFC 6886 / 6887
 *  gateways do; the UPnP description and SOAP replies are recorded shapes of a miniupnpd IGD. */

#include "lmmsconfig.h"

#include <QtTest>

#ifdef ZENE_HAVE_COLLAB

#include <QNetworkDatagram>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUdpSocket>

#include "PortMapping.h"
#include "PortMappingCodec.h"

using namespace lmms::portmap;

namespace lmms::portmap
{

struct UpnpMapperTestAccess
{
	static void setService(UpnpMapper& mapper, const IgdService& service) { mapper.m_service = service; }
	static bool searching(const UpnpMapper& mapper) { return mapper.m_searching; }
};

} // namespace lmms::portmap

namespace
{

QByteArray hex(const char* text)
{
	return QByteArray::fromHex(text);
}

QByteArray be32(quint32 value)
{
	QByteArray bytes(4, '\0');
	for (int i = 0; i < 4; ++i) { bytes[3 - i] = static_cast<char>((value >> (8 * i)) & 0xff); }
	return bytes;
}

//! How the fake gateway answers.
enum class Gateway
{
	PmpOnly,  //!< "unsupported version" to PCP, then NAT-PMP
	Pcp,      //!< a PCP MAP success
	PcpShortError,  //!< a PCP MAP refusal carrying only the common header, then NAT-PMP
	WrongPort, //!< NAT-PMP answers from another UDP port on the same host
	Silent,   //!< never answers
};

//! Replies held back by the fake gateway, with the mapper port they were aimed at.
struct HeldReply
{
	QByteArray reply;
	QHostAddress target;
	quint16 port = 0;
};

const char* const RecordedDescription = R"(<?xml version="1.0"?>
<root xmlns="urn:schemas-upnp-org:device-1-0"><specVersion><major>1</major><minor>0</minor></specVersion>
<device><deviceType>urn:schemas-upnp-org:device:InternetGatewayDevice:1</deviceType>
<serviceList><service><serviceType>urn:schemas-upnp-org:service:Layer3Forwarding:1</serviceType>
<controlURL>/ctl/L3F</controlURL></service></serviceList>
<deviceList><device><deviceType>urn:schemas-upnp-org:device:WANDevice:1</deviceType>
<deviceList><device><deviceType>urn:schemas-upnp-org:device:WANConnectionDevice:1</deviceType>
<serviceList><service><serviceType>urn:schemas-upnp-org:service:WANPPPConnection:1</serviceType>
<controlURL>/ctl/PPPConn</controlURL></service>
<service><serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType>
<serviceId>urn:upnp-org:serviceId:WANIPConn1</serviceId><controlURL>/ctl/IPConn</controlURL>
<eventSubURL>/evt/IPConn</eventSubURL><SCPDURL>/WANIPCn.xml</SCPDURL></service></serviceList>
</device></deviceList></device></deviceList></device></root>)";

} // namespace

class PortMappingCodecTest : public QObject
{
	Q_OBJECT
private:
	QUdpSocket m_gateway;
	QUdpSocket m_wrongPortGateway;  //!< the same host on another port: answers only in WrongPort mode
	Gateway m_mode = Gateway::PmpOnly;
	bool m_hold = false;  //!< when set, the gateway stores replies instead of sending them
	QList<HeldReply> m_held;
	QList<QByteArray> m_requests;
	quint32 m_grantedLifetime = 7200;
	int m_grantedExternalPort = -1;  //!< when set, the external port the gateway grants in a success answer (0 = none)

	void answer()
	{
		while (m_gateway.hasPendingDatagrams())
		{
			const QNetworkDatagram datagram = m_gateway.receiveDatagram();
			m_requests.append(datagram.data());
			const QByteArray reply = replyTo(datagram.data());
			if (reply.isEmpty()) { continue; }
			// WrongPort: NAT-PMP answers leave from another port; the PCP refusal stays on the server port.
			QUdpSocket& source = m_mode == Gateway::WrongPort && !datagram.data().startsWith(char(2)) ? m_wrongPortGateway : m_gateway;
			if (m_hold) { m_held.append({reply, datagram.senderAddress(), static_cast<quint16>(datagram.senderPort())}); }
			else { source.writeDatagram(reply, datagram.senderAddress(), datagram.senderPort()); }
		}
	}

	//! Sends one held reply (by index) toward the mapper port it was aimed at.
	void releaseReply(int index)
	{
		if (index < 0 || index >= m_held.size()) { return; }
		const HeldReply held = m_held.takeAt(index);
		m_gateway.writeDatagram(held.reply, held.target, held.port);
	}

	QByteArray replyTo(const QByteArray& request) const;
	quint16 grantedPort(quint16 recorded) const;
	QByteArray pcpSuccess(const QByteArray& request) const;
	PortMapping::TestEndpoints loopbackEndpoints();
	void discardQueuedGatewayDatagrams();

	MappingResult runMapper(quint16 externalPort = 41740, quint32 lifetime = 7200)
	{
		PmpMapper mapper;
		mapper.setServer(QHostAddress(QHostAddress::LocalHost), m_gateway.localPort());
		mapper.setClientAddress(QHostAddress(QStringLiteral("192.168.1.20")));
		mapper.setRetrySchedule({100, 100});
		QSignalSpy finished(&mapper, &PmpMapper::finished);
		mapper.map(41740, externalPort, lifetime);
		if (!finished.wait(5000)) { return MappingResult(); }
		return finished.first().first().value<MappingResult>();
	}

private slots:
	void initTestCase()
	{
		qRegisterMetaType<lmms::portmap::MappingResult>("lmms::portmap::MappingResult");
		QVERIFY(m_gateway.bind(QHostAddress(QHostAddress::LocalHost), 0));
		QVERIFY(m_wrongPortGateway.bind(QHostAddress(QHostAddress::LocalHost), 0));
		QVERIFY(m_wrongPortGateway.localPort() != m_gateway.localPort());
		connect(&m_gateway, &QUdpSocket::readyRead, this, &PortMappingCodecTest::answer);
	}

	void init() { m_requests.clear(); m_held.clear(); m_hold = false; m_grantedLifetime = 7200; m_grantedExternalPort = -1; }

	//! Byte-exact NAT-PMP requests (RFC 6886 3.2 / 3.3) and a decoded mapping response.
	void natPmpEncodeDecode()
	{
		QCOMPARE(encodePmpAddressRequest(), hex("0000"));
		QCOMPARE(encodePmpMapRequest(41740, 41741, 7200), hex("00020000a30ca30d00001c20"));
		QCOMPARE(encodePmpMapRequest(41740, 0, 0), hex("00020000a30c000000000000"));
		const PmpReply map = decodePmpReply(hex("0082000000000064a30c9c4000001c20"));
		QVERIFY(map.valid);
		QCOMPARE(map.opcode, quint8(130));
		QCOMPARE(map.internalPort, quint16(41740));
		QCOMPARE(map.externalPort, quint16(40000));
		QCOMPARE(map.lifetime, quint32(7200));
		const PmpReply address = decodePmpReply(hex("0080000000000064cb007107"));
		QCOMPARE(address.externalAddress, QHostAddress(QStringLiteral("203.0.113.7")));
		QVERIFY(!decodePmpReply(hex("008200")).valid);       // truncated
		QVERIFY(!decodePmpReply(hex("0082000000000064")).valid); // truncated mapping success
		QVERIFY(!decodePmpReply(hex("0080000000000064")).valid); // truncated address success
		QVERIFY(!decodePmpReply(hex("0002000000000000")).valid);  // a request, not a response
		QCOMPARE(decodePmpReply(hex("0082000200000064")).result, quint16(2));
	}

	//! A PCP MAP request is 60 bytes with the client address IPv4-mapped; a reply is only accepted with our nonce.
	void pcpEncodeDecode()
	{
		const QByteArray nonce = hex("0102030405060708090a0b0c");
		const QByteArray request = encodePcpMapRequest(nonce, QHostAddress(QStringLiteral("192.168.1.20")), 41740, 41740, 7200);
		QCOMPARE(request.size(), 60);
		QCOMPARE(request.left(8), hex("0201000000001c20"));
		QCOMPARE(request.mid(8, 16), hex("00000000000000000000ffffc0a80114"));
		QCOMPARE(request.mid(24, 12), nonce);
		QCOMPARE(static_cast<quint8>(request.at(36)), quint8(6));
		const PcpReply reply = decodePcpReply(pcpSuccess(request), nonce);
		QVERIFY(reply.valid);
		QCOMPARE(reply.externalPort, quint16(40001));
		QCOMPARE(reply.externalAddress, QHostAddress(QStringLiteral("203.0.113.8")));
		QVERIFY(!decodePcpReply(pcpSuccess(request), hex("ffffffffffffffffffffffff")).valid);
		QVERIFY(decodePcpReply(hex("00810001000003e8"), nonce).pmpOnly);
	}

	void pcpShortErrorDecode();

	//! The fake gateway speaks NAT-PMP only: PCP is refused, the address and the mapping come from NAT-PMP.
	void natPmpAgainstFakeGateway()
	{
		m_mode = Gateway::PmpOnly;
		const MappingResult result = runMapper();
		QVERIFY2(result.ok, qPrintable(result.message));
		QCOMPARE(result.method, QStringLiteral("nat-pmp"));
		QCOMPARE(result.externalAddress, QHostAddress(QStringLiteral("203.0.113.7")));
		QCOMPARE(result.externalPort, quint16(40000));
		QCOMPARE(result.lifetime, quint32(7200));
		QCOMPARE(m_requests.size(), 3);
		QCOMPARE(m_requests.at(1), encodePmpAddressRequest());
		QCOMPARE(m_requests.at(2), encodePmpMapRequest(41740, 41740, 7200));
	}

	void pcpAgainstFakeGateway()
	{
		m_mode = Gateway::Pcp;
		const MappingResult result = runMapper();
		QVERIFY2(result.ok, qPrintable(result.message));
		QCOMPARE(result.method, QStringLiteral("pcp"));
		QCOMPARE(result.externalPort, quint16(40001));
		QCOMPARE(result.externalAddress, QHostAddress(QStringLiteral("203.0.113.8")));
	}

	void pcpShortErrorFallsBackToNatPmp();

	//! A success answer that grants a zero lifetime grants the mapping's deletion, not a mapping (RFC 6886 3.3 lets
	//! the gateway shorten the lease to nothing), and PortMapping never renews a zero lease, so reporting it as open
	//! would name a port the router shut. A deletion request (lifetime 0) expects exactly that answer and stays ok.
	void pcpZeroLeaseIsNotAMapping();
	//! The same zero lease over NAT-PMP: the attempt fails there and then instead of being retried or reported open.
	void natPmpZeroLeaseIsNotAMapping();
	//! A success answer without an external port opens nothing either, on both protocols.
	void grantedPortZeroIsNotAMapping();
	//! A malformed version-zero packet must not be read as a NAT-PMP-only gateway and end the PCP attempt.
	void malformedVersionZeroPacketDoesNotTriggerPmpFallback();

	//! Replies from the right IP but a different UDP port are not the gateway's answers: the mapper must not take them.
	void wrongPortGatewayRepliesAreIgnored()
	{
		m_mode = Gateway::WrongPort;
		const MappingResult result = runMapper();
		QVERIFY(!result.ok);
		QVERIFY2(result.message.contains(QStringLiteral("did not answer")), qPrintable(result.message));
		QCOMPARE(m_requests.size(), 3);  // one PCP try refused on the server port, then two unanswered NAT-PMP address tries
	}

	void oneSecondLeaseUsesPositiveRenewalInterval()
	{
		PortMapping mapping;
		MappingResult result;
		result.ok = true;
		result.method = QStringLiteral("nat-pmp");
		result.externalAddress = QHostAddress(QStringLiteral("8.8.8.8"));
		result.externalPort = 41740;
		result.lifetime = 1;

		mapping.succeed(result);

		QVERIFY(mapping.m_renew->isActive());
		QCOMPARE(mapping.m_renew->interval(), 1000);
	}

	//! A gateway that never answers: retried on the schedule, then a plain failure that says what was tried.
	void silentGatewayFailsPlainly()
	{
		m_mode = Gateway::Silent;
		const MappingResult result = runMapper();
		QVERIFY(!result.ok);
		QVERIFY2(result.message.contains(QStringLiteral("did not answer")), qPrintable(result.message));
		QCOMPARE(m_requests.size(), 4);  // two PCP tries, two NAT-PMP address tries
	}

	//! Restarting a map while the first is pending must not consume the first attempt's delayed replies:
	//! NAT-PMP replies carry no transaction id, so the restarted attempt must only see its own.
	void restartMapIgnoresStaleReply()
	{
		m_mode = Gateway::PmpOnly;
		m_hold = true;
		PmpMapper mapper;
		mapper.setServer(QHostAddress(QHostAddress::LocalHost), m_gateway.localPort());
		mapper.setClientAddress(QHostAddress(QStringLiteral("192.168.1.20")));
		mapper.setRetrySchedule({60000});
		QSignalSpy finished(&mapper, &PmpMapper::finished);
		auto* originalSocket = mapper.findChild<QUdpSocket*>();
		QVERIFY(originalSocket);
		bool originalSocketDestroyed = false;
		connect(originalSocket, &QObject::destroyed, this, [&originalSocketDestroyed] { originalSocketDestroyed = true; });
		mapper.map(41740, 41740, 7200);  // attempt 1: PCP request, its reply held back
		QTRY_COMPARE_WITH_TIMEOUT(m_held.size(), 1, 5000);
		QCOMPARE(m_held.size(), 1);
		releaseReply(0);  // "unsupported version" -> PmpAddress; the address request is held
		QTRY_COMPARE_WITH_TIMEOUT(m_held.size(), 1, 5000);
		releaseReply(0);  // the address reply -> PmpMap; the map reply for 41740 is held
		QTRY_COMPARE_WITH_TIMEOUT(m_held.size(), 1, 5000);
		mapper.map(41740, 41740, 7200);  // restart with identical parameters while attempt 1 waits for its map reply
		QTRY_COMPARE_WITH_TIMEOUT(m_held.size(), 2, 5000);
		QVERIFY(originalSocketDestroyed);  // restart replaces the bound endpoint instead of reusing its socket
		QCOMPARE(m_held.size(), 2);  // the stale map reply plus attempt 2's pmpOnly
		const HeldReply staleMap = m_held.at(0);
		const HeldReply freshPcp = m_held.at(1);
		QVERIFY(staleMap.target != freshPcp.target || staleMap.port != freshPcp.port);
		releaseReply(1);  // attempt 2's "unsupported version" -> PmpAddress
		QTRY_COMPARE_WITH_TIMEOUT(m_held.size(), 2, 5000);
		releaseReply(1);  // attempt 2's address reply -> PmpMap
		QTRY_COMPARE_WITH_TIMEOUT(m_held.size(), 2, 5000);
		QUdpSocket staleEndpoint;
		QVERIFY(staleEndpoint.bind(staleMap.target, staleMap.port));
		QSignalSpy staleReplyDelivered(&staleEndpoint, &QUdpSocket::readyRead);
		releaseReply(0);  // the stale map reply arrives first
		QTRY_COMPARE_WITH_TIMEOUT(staleReplyDelivered.count(), 1, 5000);
		QCOMPARE(finished.count(), 0);  // stale reply must not finish the identical new mapping
		releaseReply(0);  // attempt 2's own map reply
		QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 5000);
		m_hold = false;
		const MappingResult result = finished.first().first().value<MappingResult>();
		QVERIFY(result.ok);
		QCOMPARE(result.method, QStringLiteral("nat-pmp"));
		QCOMPARE(result.externalPort, quint16(40000));
	}

	//! stop() then start() again: attempt 1's "unsupported version" answer, released late, must not move attempt 2 to
	//! NAT-PMP. Its replies carry no transaction id, so attempt 2 needs an endpoint that attempt 1's answers cannot reach.
	void staleAnswerAfterStopAndRestartCannotPoisonTheNewAttempt()
	{
		m_mode = Gateway::Pcp;
		m_hold = true;
		PmpMapper mapper;
		mapper.setServer(QHostAddress(QHostAddress::LocalHost), m_gateway.localPort());
		mapper.setClientAddress(QHostAddress(QStringLiteral("192.168.1.20")));
		mapper.setRetrySchedule({60000});
		QSignalSpy finished(&mapper, &PmpMapper::finished);
		mapper.map(41740, 41740, 7200);  // attempt 1: its PCP request is out, and the gateway holds the answer
		QTRY_COMPARE_WITH_TIMEOUT(m_held.size(), 1, 5000);
		const quint16 canceledEndpoint = mapper.findChild<QUdpSocket*>()->localPort();
		mapper.unmap();  // stop() with nothing mapped: the pending PCP attempt is expired best-effort
		QTRY_COMPARE_WITH_TIMEOUT(m_held.size(), 2, 5000);
		m_held.clear();
		mapper.map(41740, 41740, 7200);  // restart with unmap() already done: attempt 2's PCP request, answer held
		QTRY_COMPARE_WITH_TIMEOUT(m_held.size(), 1, 5000);
		QVERIFY(mapper.findChild<QUdpSocket*>()->localPort() != canceledEndpoint);
		QUdpSocket staleEndpoint;
		QVERIFY(staleEndpoint.bind(QHostAddress(QHostAddress::LocalHost), canceledEndpoint));
		QSignalSpy staleReplyDelivered(&staleEndpoint, &QUdpSocket::readyRead);
		// The "unsupported version" answer that attempt 1 was waiting for arrives now, aimed at its endpoint.
		m_gateway.writeDatagram(hex("00810001000003e8"), QHostAddress(QHostAddress::LocalHost), canceledEndpoint);
		QTRY_COMPARE_WITH_TIMEOUT(staleReplyDelivered.count(), 1, 5000);
		int addressRequests = 0;
		for (const QByteArray& request : m_requests) { addressRequests += request.size() == 2 ? 1 : 0; }
		QCOMPARE(addressRequests, 0);  // no NAT-PMP address request: attempt 2 is still waiting for its PCP answer
		QCOMPARE(finished.count(), 0);
		m_hold = false;
		releaseReply(0);  // attempt 2's own PCP answer
		QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 5000);
		const MappingResult result = finished.first().first().value<MappingResult>();
		QVERIFY2(result.ok, qPrintable(result.message));
		QCOMPARE(result.method, QStringLiteral("pcp"));
	}

	//! A PCP answer that arrives after unmap() belongs to the canceled attempt: it must not complete the mapper.
	void pmpIgnoresLatePcpReplyAfterUnmap()
	{
		m_mode = Gateway::Pcp;
		m_hold = true;
		PmpMapper mapper;
		mapper.setServer(QHostAddress(QHostAddress::LocalHost), m_gateway.localPort());
		mapper.setClientAddress(QHostAddress(QStringLiteral("192.168.1.20")));
		mapper.setRetrySchedule({60000});
		QSignalSpy finished(&mapper, &PmpMapper::finished);
		mapper.map(41740, 41740, 7200);
		QTRY_COMPARE_WITH_TIMEOUT(m_held.size(), 1, 5000);  // the PCP request reached the gateway; its success is held back
		mapper.unmap();
		// Wait for the fake gateway's readyRead handler to consume the cleanup packet before inspecting it.
		QTRY_COMPARE_WITH_TIMEOUT(m_requests.size(), 2, 5000);
		// PCP was pending, so the cleanup is PCP MAP with lifetime zero; no NAT-PMP deletion was sent.
		const QByteArray cleanup = m_requests.at(1);
		QCOMPARE(cleanup.size(), 60);
		QCOMPARE(cleanup.left(2), hex("0201"));
		QCOMPARE(cleanup.mid(4, 4), be32(0));
		for (const QByteArray& request : m_requests)
		{
			QVERIFY(request.at(0) == 2);
			QVERIFY(request.size() < 2 || request.at(1) != 2);  // no NAT-PMP TCP MAP deletion was sent
		}
		auto* socket = mapper.findChild<QUdpSocket*>();
		QVERIFY(socket);
		QSignalSpy replyConsumed(socket, &QUdpSocket::readyRead);
		releaseReply(0);  // the router's answer to the request that unmap() canceled
		QTRY_COMPARE_WITH_TIMEOUT(replyConsumed.count(), 1, 5000);
		m_hold = false;
		QCOMPARE(finished.count(), 0);
	}

	//! stop() while the PCP request is out: the router's late answer must neither report a success nor plan a renewal.
	void stopCancelsAPendingPortMapping()
	{
		m_mode = Gateway::Pcp;
		m_hold = true;
		PortMapping::TestEndpoints endpoints;
		endpoints.gateway = QHostAddress(QHostAddress::LocalHost);
		endpoints.gatewayPort = m_gateway.localPort();
		endpoints.local = QHostAddress(QStringLiteral("192.168.1.20"));
		endpoints.upnpSearch = QHostAddress(QHostAddress::LocalHost);
		endpoints.upnpSearchPort = m_gateway.localPort();
		PortMapping mapping;
		mapping.setTestEndpoints(endpoints);
		mapping.findChild<PmpMapper*>()->setRetrySchedule({60000});
		QSignalSpy finished(&mapping, &PortMapping::finished);
		mapping.start(41740);
		QTRY_COMPARE_WITH_TIMEOUT(m_held.size(), 1, 5000);  // the PCP request reached the gateway; its success is held back
		QVERIFY(mapping.busy());
		mapping.stop();
		QTRY_COMPARE_WITH_TIMEOUT(m_requests.size(), 2, 5000);
		auto* socket = mapping.findChild<PmpMapper*>()->findChild<QUdpSocket*>();
		QVERIFY(socket);
		QSignalSpy replyConsumed(socket, &QUdpSocket::readyRead);
		releaseReply(0);  // the router answers after stop()
		QTRY_COMPARE_WITH_TIMEOUT(replyConsumed.count(), 1, 5000);
		m_hold = false;
		QCOMPARE(finished.count(), 0);
		QVERIFY(!mapping.busy());
		QVERIFY(!mapping.result().ok);
		QVERIFY(!mapping.m_renew->isActive());
	}

	//! unmap() cancels a UPnP search: its timeout must not report a failure after the mapping was stopped.
	void upnpUnmapCancelsSearchTimeout()
	{
		QUdpSocket silentRouter;  // hears the M-SEARCH and never answers it
		QVERIFY(silentRouter.bind(QHostAddress(QHostAddress::LocalHost), 0));
		UpnpMapper mapper;
		mapper.setSearchEndpoint(QHostAddress(QHostAddress::LocalHost), silentRouter.localPort(), true);
		QSignalSpy finished(&mapper, &UpnpMapper::finished);
		mapper.map(41740, 41740, 3600, QHostAddress(QStringLiteral("192.168.1.20")));
		QVERIFY(UpnpMapperTestAccess::searching(mapper));
		mapper.unmap();
		QVERIFY(!mapper.findChild<QTimer*>()->isActive());
		QCOMPARE(finished.count(), 0);
	}

	//! A success renews at half the granted lifetime, and the renewal's completion must be processed
	//! too: the renew timer re-arms and the lease keeps extending instead of expiring after one hop.
	void renewalKeepsLeaseRenewing()
	{
		m_mode = Gateway::PmpOnly;
		m_grantedLifetime = 7200;
		PortMapping::TestEndpoints endpoints;
		endpoints.gateway = QHostAddress(QHostAddress::LocalHost);
		endpoints.gatewayPort = m_gateway.localPort();
		endpoints.local = QHostAddress(QStringLiteral("192.168.1.20"));
		endpoints.upnpSearch = QHostAddress(QHostAddress::LocalHost);
		endpoints.upnpSearchPort = m_gateway.localPort();
		PortMapping mapping;
		mapping.setTestEndpoints(endpoints);
		QSignalSpy finished(&mapping, &PortMapping::finished);
		mapping.start(41740);
		QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 5000);
		auto* renew = mapping.m_renew;
		QVERIFY(renew && renew->isActive());  // renew timer armed, but the test never waits for its real-time timeout
		QCOMPARE(renew->interval(), 3600 * 1000);
		renew->stop();
		mapping.renew();
		QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 2, 5000);
		renew->stop();
		mapping.renew();
		QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 3, 5000);
		for (int i = 0; i < finished.size(); ++i)
		{
			const MappingResult renewed = finished[i].first().value<MappingResult>();
			QVERIFY(renewed.ok);
			QCOMPARE(renewed.method, QStringLiteral("nat-pmp"));
			QCOMPARE(renewed.externalPort, quint16(40000));
		}
	}

	//! A PCP renewal must extend the same mapping (its nonce is part of its identity), and a renewal that
	//! falls back to NAT-PMP must expire the PCP mapping first. Defined in PortMappingGrantTest.h with the
	//! other cases split from this file to stay under the per-file length ratchet.
	void pcpRenewalKeepsTheMappingNonce();
	void pcpRenewalFallingBackExpiresTheOldMapping();

	void gatewayFromRecordedRouteTable()
	{
		const QByteArray table = "Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\t\tMTU\tWindow\tIRTT\n"
			"wlp2s0\t00000000\t0101A8C0\t0003\t0\t0\t600\t00000000\t0\t0\t0\n"
			"eth0\t00000000\t0100000A\t0003\t0\t0\t100\t00000000\t0\t0\t0\n"
			"eth0\t0000000A\t00000000\t0001\t0\t0\t100\t00FFFFFF\t0\t0\t0\n";
		QCOMPARE(gatewayFromProcRoute(table), QHostAddress(QStringLiteral("10.0.0.1")));  // the lower metric wins
		QVERIFY(gatewayFromProcRoute("Iface\tDestination\tGateway\n").isNull());
	}

	void ssdpAndDescription()
	{
		const QByteArray ssdp = "HTTP/1.1 200 OK\r\nCACHE-CONTROL: max-age=120\r\nST: urn:schemas-upnp-org:device:"
			"InternetGatewayDevice:1\r\nUSN: uuid:x::urn\r\nLocation: http://192.168.1.1:5000/rootDesc.xml\r\n\r\n";
		QCOMPARE(ssdpLocation(ssdp), QUrl(QStringLiteral("http://192.168.1.1:5000/rootDesc.xml")));
		QVERIFY(!ssdpLocation("HTTP/1.1 200 OK\r\n\r\n").isValid());
		QVERIFY(ssdpSearch(QStringLiteral("ssdp:all")).startsWith("M-SEARCH * HTTP/1.1\r\n"));
		const IgdService service = parseIgdDescription(RecordedDescription, QUrl(QStringLiteral("http://192.168.1.1:5000/rootDesc.xml")));
		QVERIFY(service.isValid());
		QCOMPARE(service.serviceType, QStringLiteral("urn:schemas-upnp-org:service:WANIPConnection:1"));
		QCOMPARE(service.controlUrl, QUrl(QStringLiteral("http://192.168.1.1:5000/ctl/IPConn")));
		const QUrl routerLocation(QStringLiteral("http://192.168.1.1:5000/rootDesc.xml"));
		const QByteArray hostileBase = R"(<root><URLBase>http://127.0.0.1:8123/</URLBase><service><serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType><controlURL>/control</controlURL></service></root>)";
		const QByteArray hostileControl = R"(<root><service><serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType><controlURL>http://127.0.0.1:8123/control</controlURL></service></root>)";
		QVERIFY(!parseIgdDescription(hostileBase, routerLocation).isValid());
		QVERIFY(!parseIgdDescription(hostileControl, routerLocation).isValid());
		QVERIFY(!parseIgdDescription("<root><device/></root>", QUrl(QStringLiteral("http://192.168.1.1/"))).isValid());
	}

	void soapShapes()
	{
		const QByteArray envelope = soapEnvelope(QStringLiteral("AddPortMapping"), QStringLiteral("urn:schemas-upnp-org:service:WANIPConnection:1"),
			{{QStringLiteral("NewExternalPort"), QStringLiteral("41740")}, {QStringLiteral("NewPortMappingDescription"), QStringLiteral("a<b")}});
		QVERIFY(envelope.contains("<u:AddPortMapping xmlns:u=\"urn:schemas-upnp-org:service:WANIPConnection:1\">"));
		QVERIFY(envelope.contains("<NewExternalPort>41740</NewExternalPort>"));
		QVERIFY(envelope.contains("<NewPortMappingDescription>a&lt;b</NewPortMappingDescription>"));
		const QByteArray address = "<?xml version=\"1.0\"?><s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\"><s:Body>"
			"<u:GetExternalIPAddressResponse xmlns:u=\"urn:schemas-upnp-org:service:WANIPConnection:1\"><NewExternalIPAddress>"
			"198.51.100.20</NewExternalIPAddress></u:GetExternalIPAddressResponse></s:Body></s:Envelope>";
		QCOMPARE(soapValue(address, QStringLiteral("NewExternalIPAddress")), QStringLiteral("198.51.100.20"));
		QCOMPARE(soapErrorCode(address), 0);
		const QByteArray fault = "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\"><s:Body><s:Fault><faultcode>"
			"s:Client</faultcode><detail><UPnPError xmlns=\"urn:schemas-upnp-org:control-1-0\"><errorCode>718</errorCode>"
			"<errorDescription>ConflictInMappingEntry</errorDescription></UPnPError></detail></s:Fault></s:Body></s:Envelope>";
		QCOMPARE(soapErrorCode(fault), 718);
		QCOMPARE(soapValue(fault, QStringLiteral("errorDescription")), QStringLiteral("ConflictInMappingEntry"));
	}

	void failedCachedEndpointTriggersDiscovery()
	{
		QTcpServer router;
		QVERIFY(router.listen(QHostAddress::LocalHost, 0));
		connect(&router, &QTcpServer::newConnection, &router, [&router]
		{
			while (QTcpSocket* socket = router.nextPendingConnection())
			{
				connect(socket, &QTcpSocket::readyRead, socket, [socket]
				{
					socket->readAll();
					socket->write("HTTP/1.1 500 Internal Server Error\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
					socket->disconnectFromHost();
				});
			}
		});

		UpnpMapper mapper;
		IgdService service;
		service.serviceType = QStringLiteral("urn:schemas-upnp-org:service:WANIPConnection:1");
		service.controlUrl = QUrl(QStringLiteral("http://127.0.0.1:%1/control").arg(router.serverPort()));
		UpnpMapperTestAccess::setService(mapper, service);
		QSignalSpy finished(&mapper, &UpnpMapper::finished);
		mapper.map(41740, 41740, 3600, QHostAddress(QStringLiteral("192.168.1.20")));
		QVERIFY(finished.wait(3000));
		QVERIFY(!finished.first().first().value<MappingResult>().ok);

		mapper.map(41740, 41740, 3600, QHostAddress(QStringLiteral("192.168.1.20")));
		QVERIFY(UpnpMapperTestAccess::searching(mapper));
	}

	void publicAddressClassification()
	{
		for (const char* address : {"198.18.0.1", "198.19.255.254", "198.51.100.20", "203.0.113.7", "10.1.2.3", "172.16.0.1",
				 "172.31.255.255", "192.0.0.8", "192.0.0.170", "192.0.2.1", "192.88.99.1", "192.168.0.1", "100.64.0.1", "100.127.255.254",
				 "127.0.0.1", "169.254.1.1", "0.0.0.0", "224.0.0.1"})
		{
			QVERIFY2(!isPublicIPv4(QHostAddress(QString::fromLatin1(address))), address);
		}
		for (const char* address : {"8.8.8.8", "172.32.0.1", "100.128.0.1", "192.0.0.9", "192.0.0.10", "192.31.196.1",
				 "192.52.193.1", "192.175.48.1", "198.17.255.255", "198.20.0.1"})
		{
			QVERIFY2(isPublicIPv4(QHostAddress(QString::fromLatin1(address))), address);
		}
	}
};

#include "PortMappingGrantTest.h"
#include "PortMappingPmpOnlyTest.h"

QTEST_GUILESS_MAIN(PortMappingCodecTest)
#include "PortMappingCodecTest.moc"

#else // !ZENE_HAVE_COLLAB

class PortMappingCodecTest : public QObject
{
	Q_OBJECT
private slots:
	void compiledOut() { QSKIP("this build has no port mapping (ZENE_HAVE_COLLAB is not defined)"); }
};

QTEST_GUILESS_MAIN(PortMappingCodecTest)
#include "PortMappingCodecTest.moc"

#endif // ZENE_HAVE_COLLAB
