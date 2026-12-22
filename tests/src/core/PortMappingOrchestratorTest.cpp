/*
 * PortMappingOrchestratorTest.cpp - the host's port mapping: what it does with the router's answers, and renewals
 *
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

/*! PortMappingCodecTest covers the byte formats and a PmpMapper against a fake gateway. This covers PortMapping,
 *  the object the host starts: it takes the answer of its PCP/NAT-PMP mapper or of its UPnP mapper, reports success
 *  (warning when the router's own external address is not a public one - another NAT in front of it), plans a renewal
 *  at half the lease, renews through the same mapper, reports busy while that renewal is out, and reports a failure
 *  in words a person can act on. The
 *  mappers' own answers are injected by emitting their `finished` signal, and the PCP mapper is pointed at a fake
 *  gateway on 127.0.0.1, so no packet leaves this machine. start() runs only with setTestEndpoints pointing it at
 *  loopback sockets, so it never asks the real default gateway for a real port, and a start() of port 0 - which
 *  names no endpoint - asks neither mapper. Also the two static discoveries (the default gateway, this machine's
 *  address toward it), checked against their own definitions. */

#include "lmmsconfig.h"

#include <QtTest>

#ifdef ZENE_HAVE_COLLAB

#include <QFile>
#include <QNetworkDatagram>
#include <QTimer>
#include <QUdpSocket>

#include "PortMapping.h"
#include "PortMappingCodec.h"

using namespace lmms::portmap;

namespace
{

MappingResult success(const QString& method, const QString& externalAddress, quint16 port, quint32 lifetime)
{
	MappingResult result;
	result.ok = true;
	result.method = method;
	result.externalAddress = QHostAddress(externalAddress);
	result.externalPort = port;
	result.lifetime = lifetime;
	result.message = QStringLiteral("the router opened TCP port %1").arg(port);
	return result;
}

} // namespace

class PortMappingOrchestratorTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase() { qRegisterMetaType<lmms::portmap::MappingResult>("lmms::portmap::MappingResult"); }

	//! Whatever this machine's network is, discovery obeys its own contract: a gateway that was not guessed is the
	//! route table's; a guessed one is the .1 of a LAN /24 and says so; no gateway is never reported as guessed.
	void theDefaultGatewayIsTheRouteTablesOrAGuessReportedAsOne()
	{
		bool guessed = true;
		const QHostAddress gateway = PortMapping::discoverGateway(&guessed);
		QHostAddress fromTable;
#ifdef Q_OS_LINUX
		QFile routes(QStringLiteral("/proc/net/route"));
		if (routes.open(QIODevice::ReadOnly)) { fromTable = gatewayFromProcRoute(routes.read(64 * 1024)); }
#endif
		QVERIFY(guessed || gateway.isNull() || gateway == fromTable);   // not guessed: the table's own answer
		QVERIFY(!guessed || (!gateway.isNull() && (gateway.toIPv4Address() & 0xffu) == 1u));  // guessed: x.y.z.1
		QVERIFY(fromTable.isNull() == (guessed || gateway.isNull()));   // a table answer is used whenever there is one
	}

	//! A default route on a link that is down keeps the gateway flag but loses up (RTF_UP): it cannot carry the
	//! requests, so its lower metric must not beat a default route that is up, and with none up there is no answer.
	void aDownDefaultRouteIsNotADiscoveredGateway()
	{
		const QByteArray table = "Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\t\tMTU\tWindow\tIRTT\n"
			"eth0\t00000000\t0100000A\t0002\t0\t0\t100\t00000000\t0\t0\t0\n"
			"wlp2s0\t00000000\t0101A8C0\t0003\t0\t0\t600\t00000000\t0\t0\t0\n";
		QCOMPARE(gatewayFromProcRoute(table), QHostAddress(QStringLiteral("192.168.1.1")));
		QVERIFY(gatewayFromProcRoute("eth0\t00000000\t0100000A\t0002\t0\t0\t100\t00000000\t0\t0\t0\n").isNull());
	}

	//! A UDP "connect" sends nothing; toward the loopback the address the kernel would use is the loopback, and
	//! with no gateway the answer is an up, non-loopback IPv4 interface address or nothing.
	void theLanAddressIsTheOneTheKernelRoutesTowardTheGateway()
	{
		QCOMPARE(PortMapping::lanAddress(QHostAddress(QHostAddress::LocalHost)), QHostAddress(QHostAddress::LocalHost));
		const QHostAddress lan = PortMapping::lanAddress(QHostAddress());
		QVERIFY(lan.isNull() || (lan.protocol() == QAbstractSocket::IPv4Protocol && !lan.isLoopback()));
		QVERIFY(lan.isNull() || isUsableLanIPv4(lan));  // cluster new-p18-78: never a link-local guess
	}

	//! A LAN address a router can be reached at: RFC1918, carrier-grade NAT and ordinary public unicast
	//! are usable; link-local and the other never-routable ranges are not, however they were enumerated.
	void usableLanClassification()
	{
		for (const char* address : {"169.254.1.1", "169.254.255.254", "0.0.0.0", "0.1.2.3", "127.0.0.1",
				 "192.0.0.8", "192.0.2.1", "192.88.99.1", "198.18.0.1", "198.19.255.254", "198.51.100.20",
				 "203.0.113.7", "224.0.0.1", "240.0.0.1", "255.255.255.255"})
		{
			QVERIFY2(!isUsableLanIPv4(QHostAddress(QString::fromLatin1(address))), address);
		}
		for (const char* address : {"10.1.2.3", "172.16.0.1", "172.31.255.255", "192.168.1.20", "100.64.0.1",
				 "100.127.255.254", "8.8.8.8", "192.0.0.9", "192.0.0.10"})
		{
			QVERIFY2(isUsableLanIPv4(QHostAddress(QString::fromLatin1(address))), address);
		}
		QVERIFY(!isUsableLanIPv4(QHostAddress(QStringLiteral("2001:db8::1"))));
		QVERIFY(!isUsableLanIPv4(QHostAddress()));
	}

	//! cluster new-p18-78: an up link-local interface enumerated first must not win over a real LAN
	//! address - the guessed gateway would be 169.254.x.1 and the mapping would name the wrong host.
	void preferredLanSkipsLinkLocal()
	{
		const auto addr = [](const char* text) { return QHostAddress(QString::fromLatin1(text)); };
		QCOMPARE(preferredLanAddress({addr("169.254.1.5"), addr("192.168.1.20")}), addr("192.168.1.20"));
		QCOMPARE(preferredLanAddress({addr("169.254.9.9"), addr("10.0.0.5")}), addr("10.0.0.5"));
		QCOMPARE(preferredLanAddress({addr("0.0.0.0"), addr("224.0.0.1"), addr("172.16.0.2")}), addr("172.16.0.2"));
		QCOMPARE(preferredLanAddress({addr("169.254.1.5"), addr("8.8.8.8")}), addr("8.8.8.8"));
		QVERIFY(preferredLanAddress({addr("169.254.1.5")}).isNull());
		QVERIFY(preferredLanAddress({addr("2001:db8::1"), addr("203.0.113.7")}).isNull());
		QVERIFY(preferredLanAddress({}).isNull());
	}

	//! Preference among usable addresses is unchanged where it was right: a private LAN address beats
	//! an earlier public or carrier-grade one, and a lone usable address is still returned.
	void preferredLanFallbacks()
	{
		const auto addr = [](const char* text) { return QHostAddress(QString::fromLatin1(text)); };
		QCOMPARE(preferredLanAddress({addr("8.8.8.8"), addr("192.168.1.20")}), addr("192.168.1.20"));
		QCOMPARE(preferredLanAddress({addr("100.64.1.2"), addr("192.168.1.20")}), addr("192.168.1.20"));
		QCOMPARE(preferredLanAddress({addr("8.8.8.8"), addr("100.64.1.2")}), addr("100.64.1.2"));
		QCOMPARE(preferredLanAddress({addr("100.64.1.2")}), addr("100.64.1.2"));
		QCOMPARE(preferredLanAddress({addr("8.8.8.8")}), addr("8.8.8.8"));
	}

	void aFreshMappingReportsNothingAndStopIsHarmless()
	{
		PortMapping mapping;
		QVERIFY(!mapping.busy());
		QVERIFY(!mapping.result().ok);
		QVERIFY(mapping.localAddress().isNull());
		const QJsonObject json = mapping.toJson();
		QCOMPARE(json.value(QStringLiteral("busy")).toBool(), false);
		QCOMPARE(json.value(QStringLiteral("gateway")).toString(), QString());
		QCOMPARE(json.value(QStringLiteral("gateway_guessed")).toBool(), false);
		QCOMPARE(json.value(QStringLiteral("lan_address")).toString(), QString());
		QCOMPARE(json.value(QStringLiteral("internal_port")).toInt(), 0);
		QCOMPARE(json.value(QStringLiteral("ok")).toBool(), false);
		QCOMPARE(json.value(QStringLiteral("verified_from_outside")).toBool(), false);
		mapping.stop();
		QVERIFY(!mapping.busy());
	}

	void aPublicAnswerIsReportedAsItIsAndRenewedAtHalfTheLease()
	{
		PortMapping mapping;
		auto* pmp = mapping.findChild<PmpMapper*>();
		auto* renew = mapping.findChild<QTimer*>();
		QVERIFY(pmp != nullptr && renew != nullptr);
		QSignalSpy finished(&mapping, &PortMapping::finished);

		emit pmp->finished(success(QStringLiteral("nat-pmp"), QStringLiteral("8.8.8.8"), 40000, 7200));
		QCOMPARE(finished.size(), 1);
		const MappingResult result = finished.first().first().value<MappingResult>();
		QVERIFY(result.ok);
		QCOMPARE(result.method, QStringLiteral("nat-pmp"));
		QCOMPARE(result.message, QStringLiteral("the router opened TCP port 40000"));  // a public address adds no warning
		QVERIFY(!mapping.busy());
		QCOMPARE(mapping.result().externalPort, quint16(40000));
		// Half the lease, capped at an hour: 7200 s lease -> renew after 3600 s.
		QVERIFY(renew->isActive());
		QCOMPARE(renew->interval(), 3600 * 1000);
		QCOMPARE(mapping.toJson().value(QStringLiteral("external_port")).toInt(), 40000);
		// The address is public, and that is all the router's answer established: no probe ran, so no reachability.
		QVERIFY(mapping.toJson().value(QStringLiteral("public_address")).toBool());
		QVERIFY(!mapping.toJson().value(QStringLiteral("reachable_from_internet")).toBool());

		// A short lease renews at its half.
		emit pmp->finished(success(QStringLiteral("pcp"), QStringLiteral("8.8.8.8"), 40001, 600));
		QCOMPARE(renew->interval(), 300 * 1000);

		// stop(): the plan is cancelled and the result forgotten.
		mapping.stop();
		QVERIFY(!renew->isActive());
		QVERIFY(!mapping.result().ok);
	}

	void aPrivateOrMissingExternalAddressGetsTheDoubleNatWarning()
	{
		PortMapping mapping;
		auto* pmp = mapping.findChild<PmpMapper*>();
		QSignalSpy finished(&mapping, &PortMapping::finished);

		emit pmp->finished(success(QStringLiteral("nat-pmp"), QStringLiteral("192.168.50.2"), 40000, 7200));
		MappingResult result = finished.takeLast().first().value<MappingResult>();
		QVERIFY(result.ok);
		QVERIFY2(result.message.contains(QStringLiteral("not a public one")), qPrintable(result.message));
		QVERIFY(result.message.contains(QStringLiteral("192.168.50.2")));
		QVERIFY(!mapping.toJson().value(QStringLiteral("public_address")).toBool());
		QVERIFY(!mapping.toJson().value(QStringLiteral("reachable_from_internet")).toBool());

		MappingResult unknown = success(QStringLiteral("nat-pmp"), QString(), 40000, 7200);
		emit pmp->finished(unknown);
		result = finished.takeLast().first().value<MappingResult>();
		QVERIFY(result.message.contains(QStringLiteral("unknown")));
	}

	//! A public address is what the router reported, not proof that inbound connections arrive: an ISP firewall or
	//! another filter upstream can still drop them. So the JSON reports the address as public and leaves "reachable"
	//! false, because nothing here probed the port from outside (PortMapping.h: no server, so no probe).
	void aPublicRouterAddressIsReportedAsPublicAndNotAsReachable()
	{
		// A router that accepted the mapping and reports a public address: public, unverified, not reachable.
		const QJsonObject publicAnswer = success(QStringLiteral("nat-pmp"), QStringLiteral("8.8.8.8"), 40000, 7200).toJson();
		QCOMPARE(publicAnswer.value(QStringLiteral("ok")).toBool(), true);
		QCOMPARE(publicAnswer.value(QStringLiteral("reachable_from_internet")).toBool(), false);
		QCOMPARE(publicAnswer.value(QStringLiteral("verified_from_outside")).toBool(), false);
		QCOMPARE(publicAnswer.value(QStringLiteral("public_address")).toBool(), true);

		// No mapping at all (a failed or exhausted attempt): neither claim holds.
		const QJsonObject failed = MappingResult().toJson();
		QCOMPARE(failed.value(QStringLiteral("reachable_from_internet")).toBool(), false);
		QCOMPARE(failed.value(QStringLiteral("public_address")).toBool(), false);

		// The same through UPnP's answer, whose external address comes from the router's own GetExternalIPAddress.
		const QJsonObject upnpAnswer = success(QStringLiteral("upnp"), QStringLiteral("8.8.4.4"), 5000, 0).toJson();
		QCOMPARE(upnpAnswer.value(QStringLiteral("reachable_from_internet")).toBool(), false);
		QCOMPARE(upnpAnswer.value(QStringLiteral("public_address")).toBool(), true);

		// A private address (another NAT in front): not public either.
		const QJsonObject privateAnswer = success(QStringLiteral("nat-pmp"), QStringLiteral("192.168.50.2"), 40000, 7200).toJson();
		QCOMPARE(privateAnswer.value(QStringLiteral("reachable_from_internet")).toBool(), false);
		QCOMPARE(privateAnswer.value(QStringLiteral("public_address")).toBool(), false);
	}

	//! The host's JSON, which collab.state hands out, carries the same honest pair after a real router answer.
	void theHostsMappingJsonDoesNotClaimReachabilityForAPublicAddress()
	{
		PortMapping mapping;
		auto* pmp = mapping.findChild<PmpMapper*>();
		QVERIFY(pmp != nullptr);
		emit pmp->finished(success(QStringLiteral("nat-pmp"), QStringLiteral("8.8.8.8"), 40000, 7200));

		const QJsonObject json = mapping.toJson();
		QCOMPARE(json.value(QStringLiteral("ok")).toBool(), true);
		QCOMPARE(json.value(QStringLiteral("reachable_from_internet")).toBool(), false);
		QCOMPARE(json.value(QStringLiteral("verified_from_outside")).toBool(), false);
		QCOMPARE(json.value(QStringLiteral("public_address")).toBool(), true);
	}

	void aPermanentUpnpLeaseNeverRenews()
	{
		PortMapping mapping;
		auto* upnp = mapping.findChild<UpnpMapper*>();
		auto* renew = mapping.findChild<QTimer*>();
		QVERIFY(upnp != nullptr);
		emit upnp->finished(success(QStringLiteral("upnp"), QStringLiteral("8.8.4.4"), 5000, 0));
		QVERIFY(mapping.result().ok);
		QCOMPARE(mapping.result().method, QStringLiteral("upnp"));
		QVERIFY(!renew->isActive());
	}

	void aUpnpFailureBecomesAnActionableMessage()
	{
		PortMapping mapping;
		auto* upnp = mapping.findChild<UpnpMapper*>();
		QSignalSpy finished(&mapping, &PortMapping::finished);
		MappingResult failure;
		failure.message = QStringLiteral("no UPnP router answered on this network");
		emit upnp->finished(failure);

		QCOMPARE(finished.size(), 1);
		const MappingResult result = finished.first().first().value<MappingResult>();
		QVERIFY(!result.ok);
		QVERIFY(!mapping.busy());
		QVERIFY2(result.message.contains(QStringLiteral("no UPnP router answered")), qPrintable(result.message));
		QVERIFY(result.message.contains(QStringLiteral("didn't open the port")));
		QVERIFY(result.message.contains(QStringLiteral("forward TCP port")));
		QCOMPARE(mapping.toJson().value(QStringLiteral("ok")).toBool(), false);
	}

	//! A completion that arrives after stop() belongs to the attempt the stop canceled: it must not report a success.
	void aLateAnswerAfterStopIsIgnored()
	{
		PortMapping mapping;
		auto* pmp = mapping.findChild<PmpMapper*>();
		auto* upnp = mapping.findChild<UpnpMapper*>();
		QSignalSpy finished(&mapping, &PortMapping::finished);
		mapping.stop();  // the host stopped the mapping while the request was still out

		emit pmp->finished(success(QStringLiteral("nat-pmp"), QStringLiteral("8.8.8.8"), 40000, 7200));

		QCOMPARE(finished.size(), 0);
		QVERIFY(!mapping.busy());
		QVERIFY(!mapping.result().ok);
		QVERIFY(!mapping.findChild<QTimer*>()->isActive());  // and no renewal is planned for a canceled attempt

		emit upnp->finished(success(QStringLiteral("upnp"), QStringLiteral("8.8.4.4"), 5000, 0));

		QCOMPARE(finished.size(), 0);
		QVERIFY(!mapping.busy());
		QVERIFY(!mapping.result().ok);
	}

	//! A late refusal after stop() must not start the UPnP fallback either: that search would open the port the
	//! stop just canceled.
	void aLateRefusalAfterStopDoesNotStartTheUpnpFallback()
	{
		PortMapping mapping;
		auto* pmp = mapping.findChild<PmpMapper*>();
		auto* upnp = mapping.findChild<UpnpMapper*>();
		QUdpSocket searchEndpoint;  // where a UPnP search would go: on the loopback, so nothing leaves this machine
		QVERIFY(searchEndpoint.bind(QHostAddress(QHostAddress::LocalHost), 0));
		upnp->setSearchEndpoint(QHostAddress(QHostAddress::LocalHost), searchEndpoint.localPort(), true);
		QSignalSpy finished(&mapping, &PortMapping::finished);
		mapping.stop();

		MappingResult refusal;
		refusal.message = QStringLiteral("the router did not answer");
		emit pmp->finished(refusal);

		QCOMPARE(finished.size(), 0);
		QVERIFY(!mapping.busy());
		QVERIFY(!upnp->findChild<QTimer*>()->isActive());  // the fallback search never started
		QVERIFY(!searchEndpoint.hasPendingDatagrams());
	}

	//! The renewal asks the SAME mapper for the SAME external port again: here a PCP gateway on 127.0.0.1.
	void aRenewalAsksTheGatewayForTheSameExternalPort()
	{
		QUdpSocket gateway;
		QVERIFY(gateway.bind(QHostAddress(QHostAddress::LocalHost), 0));
		QList<QByteArray> requests;
		connect(&gateway, &QUdpSocket::readyRead, this, [&] {
			while (gateway.hasPendingDatagrams())
			{
				const QNetworkDatagram datagram = gateway.receiveDatagram();
				requests.append(datagram.data());
				// A NAT-PMP TCP mapping success: echo the internal port, grant external 40000 for 7200 s.
				if (datagram.data().at(0) != 2 && datagram.data().size() > 2)
				{
					QByteArray reply = QByteArray::fromHex("00820000000003e8") + datagram.data().mid(4, 2)
						+ QByteArray::fromHex("9c4000001c20");
					gateway.writeDatagram(reply, datagram.senderAddress(), datagram.senderPort());
				}
				else if (datagram.data().at(0) == 2)
				{
					// PCP is answered "unsupported version": the mapper falls back to NAT-PMP.
					gateway.writeDatagram(QByteArray::fromHex("00810001000003e8"), datagram.senderAddress(), datagram.senderPort());
				}
				else
				{
					gateway.writeDatagram(QByteArray::fromHex("00800000000003e8cb007107"), datagram.senderAddress(), datagram.senderPort());
				}
			}
		});

		PortMapping mapping;
		auto* pmp = mapping.findChild<PmpMapper*>();
		auto* renew = mapping.findChild<QTimer*>();
		pmp->setServer(QHostAddress(QHostAddress::LocalHost), gateway.localPort());
		pmp->setClientAddress(QHostAddress(QStringLiteral("192.168.1.20")));
		pmp->setRetrySchedule({100, 100});
		QSignalSpy finished(&mapping, &PortMapping::finished);

		emit pmp->finished(success(QStringLiteral("nat-pmp"), QStringLiteral("8.8.8.8"), 40000, 7200));
		QCOMPARE(finished.size(), 1);
		// The plan fires: the mapper asks again (PCP first, refused, then NAT-PMP's address and mapping).
		renew->start(10);  // the plan's timer, brought forward: its timeout is the renewal
		QTRY_VERIFY_WITH_TIMEOUT(finished.size() == 2, 5000);
		const MappingResult renewed = finished.last().first().value<MappingResult>();
		QVERIFY2(renewed.ok, qPrintable(renewed.message));
		QCOMPARE(renewed.externalPort, quint16(40000));
		QVERIFY(requests.size() >= 3);
		// The last request is the NAT-PMP map for external port 40000 (bytes 6-7 of the request), for the renewal.
		QCOMPARE(requests.last().mid(6, 2), QByteArray::fromHex("9c40"));
		QVERIFY(renew->isActive());  // and the renewed lease is planned again
	}

	//! A renewal is a request to the router like the first attempt: the state says busy from the moment renew()
	//! starts it until the answer arrives, then idle again. The plan's own timer signal runs the real connection
	//! (doubles as a renewal trigger), so nothing here waits on a clock or on a socket.
	void aRenewalReportsBusyUntilTheRouterAnswers()
	{
		QUdpSocket gateway;  // a gateway that never answers: a renewal's request stays in flight here
		QVERIFY(gateway.bind(QHostAddress(QHostAddress::LocalHost), 0));
		QUdpSocket searchEndpoint;  // where a UPnP fallback would search: loopback, so nothing leaves this machine
		QVERIFY(searchEndpoint.bind(QHostAddress(QHostAddress::LocalHost), 0));
		PortMapping mapping;
		auto* pmp = mapping.findChild<PmpMapper*>();
		auto* upnp = mapping.findChild<UpnpMapper*>();
		auto* renew = mapping.findChild<QTimer*>();
		QVERIFY(pmp != nullptr && upnp != nullptr && renew != nullptr);
		upnp->setSearchEndpoint(QHostAddress(QHostAddress::LocalHost), searchEndpoint.localPort(), true);
		pmp->setServer(QHostAddress(QHostAddress::LocalHost), gateway.localPort());
		pmp->setClientAddress(QHostAddress(QStringLiteral("192.168.1.20")));
		pmp->setRetrySchedule({100, 100});
		QSignalSpy finished(&mapping, &PortMapping::finished);

		emit pmp->finished(success(QStringLiteral("nat-pmp"), QStringLiteral("8.8.8.8"), 40000, 7200));
		QCOMPARE(finished.size(), 1);
		QVERIFY(!mapping.busy());

		// The plan fires: the same request goes out again, and the state says a request is out.
		QVERIFY(QMetaObject::invokeMethod(renew, "timeout", Qt::DirectConnection));
		QVERIFY(mapping.busy());
		QCOMPARE(mapping.toJson().value(QStringLiteral("busy")).toBool(), true);

		// The answer arrives: idle again, with the renewed lease reported and planned again.
		emit pmp->finished(success(QStringLiteral("nat-pmp"), QStringLiteral("8.8.8.8"), 40000, 7200));
		QCOMPARE(finished.size(), 2);
		QVERIFY(!mapping.busy());
		QCOMPARE(mapping.toJson().value(QStringLiteral("busy")).toBool(), false);
		QVERIFY(mapping.result().ok);
		QVERIFY(renew->isActive());

		// A stop() during a renewal leaves nothing behind: the canceled attempt does not keep the state busy.
		QVERIFY(QMetaObject::invokeMethod(renew, "timeout", Qt::DirectConnection));
		QVERIFY(mapping.busy());
		mapping.stop();
		QVERIFY(!mapping.busy());
		QCOMPARE(mapping.toJson().value(QStringLiteral("busy")).toBool(), false);
		QVERIFY(!renew->isActive());
	}

	//! A renewal whose PCP/NAT-PMP attempt is refused falls back to UPnP; that fallback is a request to the
	//! router too, so the mapping is busy until it answers, and only then idle.
	void aRenewalStaysBusyThroughTheUpnpFallback()
	{
		QUdpSocket gateway;  // a gateway that never answers
		QVERIFY(gateway.bind(QHostAddress(QHostAddress::LocalHost), 0));
		QUdpSocket searchEndpoint;  // where the fallback's UPnP search goes: loopback, so nothing leaves this machine
		QVERIFY(searchEndpoint.bind(QHostAddress(QHostAddress::LocalHost), 0));
		PortMapping mapping;
		auto* pmp = mapping.findChild<PmpMapper*>();
		auto* upnp = mapping.findChild<UpnpMapper*>();
		auto* renew = mapping.findChild<QTimer*>();
		QVERIFY(pmp != nullptr && upnp != nullptr && renew != nullptr);
		upnp->setSearchEndpoint(QHostAddress(QHostAddress::LocalHost), searchEndpoint.localPort(), true);
		pmp->setServer(QHostAddress(QHostAddress::LocalHost), gateway.localPort());
		pmp->setClientAddress(QHostAddress(QStringLiteral("192.168.1.20")));
		pmp->setRetrySchedule({100, 100});
		QSignalSpy finished(&mapping, &PortMapping::finished);

		emit pmp->finished(success(QStringLiteral("nat-pmp"), QStringLiteral("8.8.8.8"), 40000, 7200));
		QCOMPARE(finished.size(), 1);

		QVERIFY(QMetaObject::invokeMethod(renew, "timeout", Qt::DirectConnection));
		QVERIFY(mapping.busy());
		MappingResult refusal;
		refusal.message = QStringLiteral("the router did not answer");
		emit pmp->finished(refusal);  // the renewal's PCP/NAT-PMP attempt failed: UPnP takes over
		QVERIFY(mapping.busy());  // the fallback is a request too, so the mapping is not idle yet
		QCOMPARE(mapping.toJson().value(QStringLiteral("busy")).toBool(), true);
		emit upnp->finished(refusal);  // and its answer ends the renewal
		QCOMPARE(finished.size(), 2);
		QVERIFY(!mapping.busy());
		QCOMPARE(mapping.toJson().value(QStringLiteral("busy")).toBool(), false);
		QVERIFY(!mapping.result().ok);
	}

	//! Port 0 names no port a peer can connect to, so nothing may be asked of a router for it. Both routers here
	//! are loopback sockets: a request one of them heard would mean its mapper was asked.
	void portZeroIsRefusedInsteadOfBeingMapped()
	{
		QUdpSocket gateway;      // would answer a PCP/NAT-PMP request
		QUdpSocket upnpSearch;   // where an SSDP search would arrive
		QVERIFY(gateway.bind(QHostAddress(QHostAddress::LocalHost), 0));
		QVERIFY(upnpSearch.bind(QHostAddress(QHostAddress::LocalHost), 0));
		PortMapping::TestEndpoints endpoints;
		endpoints.gateway = QHostAddress(QHostAddress::LocalHost);
		endpoints.gatewayPort = gateway.localPort();
		endpoints.local = QHostAddress(QStringLiteral("192.168.1.20"));
		endpoints.upnpSearch = QHostAddress(QHostAddress::LocalHost);
		endpoints.upnpSearchPort = upnpSearch.localPort();
		PortMapping mapping;
		mapping.setTestEndpoints(endpoints);
		auto* pmp = mapping.findChild<PmpMapper*>();
		QVERIFY(pmp != nullptr);
		pmp->setRetrySchedule({60000});
		QSignalSpy finished(&mapping, &PortMapping::finished);

		mapping.start(0);

		QVERIFY(!mapping.busy());
		QCOMPARE(finished.size(), 1);
		const MappingResult result = finished.first().first().value<MappingResult>();
		QVERIFY(!result.ok);
		QVERIFY2(result.message.contains(QStringLiteral("port 0")), qPrintable(result.message));
		QCOMPARE(mapping.toJson().value(QStringLiteral("internal_port")).toInt(), 0);
		QVERIFY(!mapping.findChild<QTimer*>()->isActive());  // a refusal plans no renewal
		QVERIFY(!gateway.hasPendingDatagrams());             // the NAT-PMP/PCP mapper was not asked
		QVERIFY(!upnpSearch.hasPendingDatagrams());          // and neither was the UPnP search
	}

	//! A refused start still replaces the mapping that was live - its renewal is cancelled - and leaves the
	//! orchestrator able to map a real port afterwards: the refusal is one attempt, not a poisoned object.
	void aRefusedStartCancelsThePreviousMappingAndAllowsTheNext()
	{
		QUdpSocket gateway;
		QVERIFY(gateway.bind(QHostAddress(QHostAddress::LocalHost), 0));
		PortMapping::TestEndpoints endpoints;
		endpoints.gateway = QHostAddress(QHostAddress::LocalHost);
		endpoints.gatewayPort = gateway.localPort();
		endpoints.local = QHostAddress(QStringLiteral("192.168.1.20"));
		endpoints.upnpSearch = QHostAddress(QHostAddress::LocalHost);
		endpoints.upnpSearchPort = gateway.localPort();
		PortMapping mapping;
		mapping.setTestEndpoints(endpoints);
		auto* pmp = mapping.findChild<PmpMapper*>();
		auto* renew = mapping.findChild<QTimer*>();
		QVERIFY(pmp != nullptr && renew != nullptr);
		pmp->setRetrySchedule({60000});
		QSignalSpy finished(&mapping, &PortMapping::finished);

		emit pmp->finished(success(QStringLiteral("nat-pmp"), QStringLiteral("8.8.8.8"), 40000, 7200));
		QCOMPARE(finished.size(), 1);
		QVERIFY(renew->isActive());

		mapping.start(0);  // the live mapping is replaced by a port that names nothing

		QCOMPARE(finished.size(), 2);
		QVERIFY(!mapping.result().ok);
		QVERIFY(!renew->isActive());
		QVERIFY(!mapping.busy());

		while (gateway.hasPendingDatagrams()) { gateway.receiveDatagram(); }  // the canceled attempt's delete
		mapping.start(41740);  // a real port still reaches the gateway
		QVERIFY(mapping.busy());
		QTRY_VERIFY_WITH_TIMEOUT(gateway.hasPendingDatagrams(), 5000);
		mapping.stop();
	}
};

QTEST_GUILESS_MAIN(PortMappingOrchestratorTest)
#include "PortMappingOrchestratorTest.moc"

#else // !ZENE_HAVE_COLLAB

class PortMappingOrchestratorTest : public QObject
{
	Q_OBJECT
private slots:
	void compiledOut() { QSKIP("this build has no port mapping (ZENE_HAVE_COLLAB is not defined)"); }
};

QTEST_GUILESS_MAIN(PortMappingOrchestratorTest)
#include "PortMappingOrchestratorTest.moc"

#endif // ZENE_HAVE_COLLAB
