/*
 * PortMappingCodec.cpp - the wire formats of automatic port mapping: NAT-PMP
 *                        (RFC 6886), PCP (RFC 6887), SSDP and UPnP IGD SOAP
 *                        (0.5.0 F6, WF-050/052)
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

#include "PortMappingCodec.h"

#include <QXmlStreamReader>

namespace lmms::portmap
{

namespace
{

constexpr quint8 PmpOpAddress = 0;
constexpr quint8 PmpOpMapTcp = 2;
constexpr quint8 PcpVersion = 2;
constexpr quint8 PcpOpMap = 1;
constexpr quint8 PcpResponseBit = 0x80;
constexpr quint8 TcpProtocol = 6;
constexpr int PcpHeaderBytes = 24;
constexpr int PcpMapBytes = 36;
constexpr int RtfUp = 0x1;
constexpr int RtfGateway = 0x2;

struct IPv4Subnet
{
	quint32 network;
	quint32 mask;
};

constexpr IPv4Subnet NonGlobalIPv4Subnets[] = {
	{0x00000000, 0xff000000}, // 0.0.0.0/8
	{0x0a000000, 0xff000000}, // 10.0.0.0/8
	{0x64400000, 0xffc00000}, // 100.64.0.0/10
	{0x7f000000, 0xff000000}, // 127.0.0.0/8
	{0xa9fe0000, 0xffff0000}, // 169.254.0.0/16
	{0xac100000, 0xfff00000}, // 172.16.0.0/12
	{0xc0000000, 0xffffff00}, // 192.0.0.0/24 except the globally reachable .9 and .10 anycasts
	{0xc0000200, 0xffffff00}, // 192.0.2.0/24 (TEST-NET-1)
	{0xc0586300, 0xffffff00}, // 192.88.99.0/24 (deprecated 6to4 relay anycast)
	{0xc0a80000, 0xffff0000}, // 192.168.0.0/16
	{0xc6120000, 0xfffe0000}, // 198.18.0.0/15 (benchmarking)
	{0xc6336400, 0xffffff00}, // 198.51.100.0/24 (TEST-NET-2)
	{0xcb007100, 0xffffff00}, // 203.0.113.0/24 (TEST-NET-3)
	{0xe0000000, 0xe0000000}, // 224.0.0.0/3 (multicast and reserved)
};

bool inSubnet(quint32 address, quint32 network, quint32 mask)
{
	return (address & mask) == network;
}

bool isPrivateLanIPv4Value(quint32 address)
{
	return inSubnet(address, 0x0a000000, 0xff000000) || inSubnet(address, 0xac100000, 0xfff00000)
		|| inSubnet(address, 0xc0a80000, 0xffff0000);
}

bool isCgnatIPv4Value(quint32 address)
{
	return inSubnet(address, 0x64400000, 0xffc00000);
}

void put16(QByteArray& out, quint16 value)
{
	out.append(static_cast<char>(value >> 8));
	out.append(static_cast<char>(value & 0xff));
}

void put32(QByteArray& out, quint32 value)
{
	put16(out, static_cast<quint16>(value >> 16));
	put16(out, static_cast<quint16>(value & 0xffff));
}

quint16 get16(const QByteArray& in, int at)
{
	return static_cast<quint16>((static_cast<quint8>(in.at(at)) << 8) | static_cast<quint8>(in.at(at + 1)));
}

quint32 get32(const QByteArray& in, int at)
{
	return (static_cast<quint32>(get16(in, at)) << 16) | get16(in, at + 2);
}

//! An IPv4 address as the 16-byte IPv4-mapped IPv6 form PCP carries (::ffff:a.b.c.d).
void putMapped(QByteArray& out, const QHostAddress& address)
{
	out.append(QByteArray(10, '\0'));
	out.append(QByteArray(2, '\xff'));
	put32(out, address.toIPv4Address());
}

QHostAddress mappedFrom(const QByteArray& in, int at)
{
	const QHostAddress address(reinterpret_cast<const quint8*>(in.constData() + at));
	bool isV4 = false;
	const quint32 v4 = address.toIPv4Address(&isV4);
	return isV4 ? QHostAddress(v4) : address;
}

bool decodePmpPayload(PmpReply& reply, const QByteArray& bytes)
{
	// A refusal carries only the 8-byte common header (its payload would name values no mapping has);
	// a success needs the address or mapping fields, so a short success is truncated, not granted.
	if (reply.result != 0) { return true; }
	if (reply.opcode == (0x80 | PmpOpAddress))
	{
		if (bytes.size() < 12) { return false; }
		reply.externalAddress = QHostAddress(get32(bytes, 8));
	}
	if (reply.opcode == (0x80 | PmpOpMapTcp))
	{
		if (bytes.size() < 16) { return false; }
		reply.internalPort = get16(bytes, 8);
		reply.externalPort = get16(bytes, 10);
		reply.lifetime = get32(bytes, 12);
	}
	return true;
}

//! The MAP fields of a full PCP reply: a success is only accepted with our nonce, and the granted
//! port and address live past the common header.
bool decodePcpMapFields(PcpReply& reply, const QByteArray& bytes, const QByteArray& nonce)
{
	if (bytes.size() < PcpHeaderBytes + PcpMapBytes) { return reply.result != 0; }
	if (bytes.mid(PcpHeaderBytes, PcpNonceBytes) != nonce.left(PcpNonceBytes)) { return false; }
	reply.externalPort = get16(bytes, PcpHeaderBytes + 18);
	reply.externalAddress = mappedFrom(bytes, PcpHeaderBytes + 20);
	return true;
}

//! One /proc/net/route row's gateway when it is a default route that is up, with its metric.
bool defaultRouteOf(const QList<QByteArray>& fields, quint32* gateway, int* metric)
{
	if (fields.size() < 7 || fields.at(1) != "00000000") { return false; }
	bool flagsOk = false;
	bool gatewayOk = false;
	const int flags = fields.at(3).toInt(&flagsOk, 16);
	const quint32 raw = fields.at(2).toUInt(&gatewayOk, 16);
	// A route on an interface that is down keeps RTF_GATEWAY but loses RTF_UP: it cannot carry the
	// requests, so it must not win on metric over a default route that is up.
	if (!flagsOk || !gatewayOk || (flags & (RtfUp | RtfGateway)) != (RtfUp | RtfGateway) || raw == 0) { return false; }
	// The kernel prints the address in host byte order of a little-endian struct: byte 0 is the first octet.
	*gateway = ((raw & 0xff) << 24) | ((raw & 0xff00) << 8) | ((raw >> 8) & 0xff00) | (raw >> 24);
	*metric = fields.at(6).toInt();
	return true;
}

bool isWanService(const QString& type)
{
	return type.contains(QLatin1String(":service:WANIPConnection:")) || type.contains(QLatin1String(":service:WANPPPConnection:"));
}

bool isRouterHttpUrl(const QUrl& url, const QUrl& location)
{
	return url.isValid() && location.isValid() && !location.host().isEmpty()
		&& url.scheme().compare(QLatin1String("http"), Qt::CaseInsensitive) == 0
		&& url.scheme().compare(location.scheme(), Qt::CaseInsensitive) == 0
		&& url.host().compare(location.host(), Qt::CaseInsensitive) == 0;
}

struct DescriptionScan
{
	QString urlBase;
	QString currentType;
	QString currentControl;
	IgdService best;
	QString bestControl;
};

void finishService(DescriptionScan& scan)
{
	if (!isWanService(scan.currentType)) { return; }
	// A service without a <controlURL> cannot be addressed: resolving the empty relative URL yields the
	// description itself, so the SOAP requests would go to rootDesc.xml instead of the connection service.
	if (scan.currentControl.isEmpty()) { return; }
	// WANIPConnection wins over WANPPPConnection; otherwise the first one found is kept.
	const bool better = !scan.best.serviceType.contains(QLatin1String("WANIPConnection"));
	if (scan.best.serviceType.isEmpty() || (better && scan.currentType.contains(QLatin1String("WANIPConnection"))))
	{
		scan.best.serviceType = scan.currentType;
		scan.bestControl = scan.currentControl;
	}
}

void scanElement(QXmlStreamReader& reader, DescriptionScan& scan)
{
	const auto name = reader.name();  // QStringRef on Qt 5, QStringView on Qt 6
	if (name == QLatin1String("URLBase")) { scan.urlBase = reader.readElementText().trimmed(); }
	else if (name == QLatin1String("service")) { scan.currentType.clear(); scan.currentControl.clear(); }
	else if (name == QLatin1String("serviceType")) { scan.currentType = reader.readElementText().trimmed(); }
	else if (name == QLatin1String("controlURL")) { scan.currentControl = reader.readElementText().trimmed(); }
}

} // namespace

QByteArray encodePmpAddressRequest()
{
	return QByteArray("\x00\x00", 2);
}

QByteArray encodePmpMapRequest(quint16 internalPort, quint16 externalPort, quint32 lifetime)
{
	QByteArray out;
	out.append(static_cast<char>(0));
	out.append(static_cast<char>(PmpOpMapTcp));
	put16(out, 0);
	put16(out, internalPort);
	put16(out, externalPort);
	put32(out, lifetime);
	return out;
}

PmpReply decodePmpReply(const QByteArray& bytes)
{
	PmpReply reply;
	if (bytes.size() < 8 || bytes.at(0) != 0 || (static_cast<quint8>(bytes.at(1)) & 0x80) == 0) { return reply; }
	reply.opcode = static_cast<quint8>(bytes.at(1));
	reply.result = get16(bytes, 2);
	reply.epoch = get32(bytes, 4);
	if (!decodePmpPayload(reply, bytes)) { return reply; }
	reply.valid = true;
	return reply;
}

QString pmpResultText(quint16 result)
{
	static const char* const texts[] = {"success", "unsupported version", "not authorised (port mapping is disabled on "
		"the router)", "network failure (the router has no external address yet)", "out of resources",
		"unsupported opcode"};
	return result < 6 ? QString::fromLatin1(texts[result]) : QStringLiteral("error %1").arg(result);
}

QByteArray encodePcpMapRequest(const QByteArray& nonce, const QHostAddress& client, quint16 internalPort,
	quint16 externalPort, quint32 lifetime)
{
	QByteArray out;
	out.append(static_cast<char>(PcpVersion));
	out.append(static_cast<char>(PcpOpMap));
	put16(out, 0);
	put32(out, lifetime);
	putMapped(out, client);
	out.append(nonce.left(PcpNonceBytes).leftJustified(PcpNonceBytes, '\0'));
	out.append(static_cast<char>(TcpProtocol));
	out.append(QByteArray(3, '\0'));
	put16(out, internalPort);
	put16(out, externalPort);
	putMapped(out, QHostAddress(quint32{0}));
	return out;
}

PcpReply decodePcpReply(const QByteArray& bytes, const QByteArray& nonce)
{
	PcpReply reply;
	if (bytes.size() >= 4 && static_cast<quint8>(bytes.at(0)) == 0)
	{
		// A NAT-PMP gateway answering "unsupported version" (RFC 6886 3.5) sends the full 8-byte
		// response header (version, opcode, result code, epoch). Its opcode byte is 0 in the RFC's
		// diagram, or 128 + the request opcode (0x81 for our PCP MAP) in gateways such as miniupnpd.
		// A shorter packet, or any other opcode byte, is not that answer: ignoring it leaves the
		// PCP attempt to its retries, which fall back to NAT-PMP on timeout anyway.
		const quint8 opcode = static_cast<quint8>(bytes.at(1));
		reply.pmpOnly = bytes.size() >= 8
			&& (opcode == PmpOpAddress || opcode == (PcpResponseBit | PcpOpMap)) && get16(bytes, 2) == 1;
		return reply;
	}
	if (bytes.size() < PcpHeaderBytes || static_cast<quint8>(bytes.at(0)) != PcpVersion
		|| static_cast<quint8>(bytes.at(1)) != (PcpResponseBit | PcpOpMap))
	{
		return reply;
	}
	reply.result = static_cast<quint8>(bytes.at(3));
	reply.lifetime = get32(bytes, 4);
	reply.epoch = get32(bytes, 8);
	// A refusal may carry only the common header (opcode data is optional, RFC 6887 7.2): the result
	// code then is the whole answer, and treating it as silence would spend the retries answering a
	// gateway that already refused. A success needs the MAP fields, so a short success stays invalid.
	if (!decodePcpMapFields(reply, bytes, nonce)) { return PcpReply(); }
	reply.valid = true;
	return reply;
}

QString pcpResultText(quint8 result)
{
	static const char* const texts[] = {"success", "unsupported version", "not authorised", "malformed request",
		"unsupported opcode", "unsupported option", "malformed option", "network failure", "no resources",
		"unsupported protocol", "user exceeded quota", "cannot provide external address", "address mismatch",
		"excessive remote peers"};
	return result < 14 ? QString::fromLatin1(texts[result]) : QStringLiteral("error %1").arg(result);
}

QHostAddress gatewayFromProcRoute(const QByteArray& text)
{
	QHostAddress best;
	int bestMetric = 0;
	for (const QByteArray& line : text.split('\n'))
	{
		quint32 gateway = 0;
		int metric = 0;
		if (!defaultRouteOf(line.simplified().split(' '), &gateway, &metric)) { continue; }
		if (best.isNull() || metric < bestMetric) { best = QHostAddress(gateway); bestMetric = metric; }
	}
	return best;
}

QByteArray ssdpSearch(const QString& searchTarget)
{
	return QByteArrayLiteral("M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 2\r\nST: ")
		+ searchTarget.toLatin1() + QByteArrayLiteral("\r\n\r\n");
}

QUrl ssdpLocation(const QByteArray& datagram)
{
	for (const QByteArray& line : datagram.split('\n'))
	{
		const qsizetype colon = line.indexOf(':');
		if (colon > 0 && line.left(colon).trimmed().toLower() == "location")
		{
			return QUrl(QString::fromLatin1(line.mid(colon + 1).trimmed()));
		}
	}
	return QUrl();
}

IgdService parseIgdDescription(const QByteArray& xml, const QUrl& location)
{
	QXmlStreamReader reader(xml);
	DescriptionScan scan;
	while (!reader.atEnd())
	{
		const QXmlStreamReader::TokenType token = reader.readNext();
		if (token == QXmlStreamReader::StartElement) { scanElement(reader, scan); }
		else if (token == QXmlStreamReader::EndElement && reader.name() == QLatin1String("service")) { finishService(scan); }
	}
	if (scan.best.serviceType.isEmpty() || scan.bestControl.isEmpty()) { return IgdService(); }
	const QUrl base = scan.urlBase.isEmpty() ? location : QUrl(scan.urlBase);
	const QUrl controlUrl = base.resolved(QUrl(scan.bestControl));
	if (!isRouterHttpUrl(controlUrl, location)) { return IgdService(); }
	scan.best.controlUrl = controlUrl;
	return scan.best;
}

QByteArray soapEnvelope(const QString& action, const QString& serviceType, const SoapArgs& args)
{
	QString body;
	for (const auto& [name, value] : args) { body += QStringLiteral("<%1>%2</%1>").arg(name, value.toHtmlEscaped()); }
	return QStringLiteral("<?xml version=\"1.0\"?>\r\n<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
		"s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><u:%1 xmlns:u=\"%2\">%3</u:%1></s:Body>"
		"</s:Envelope>\r\n").arg(action, serviceType.toHtmlEscaped(), body).toUtf8();
}

QString soapValue(const QByteArray& xml, const QString& element)
{
	QXmlStreamReader reader(xml);
	while (!reader.atEnd())
	{
		if (reader.readNext() == QXmlStreamReader::StartElement && reader.name() == element)
		{
			return reader.readElementText().trimmed();
		}
	}
	return QString();
}

int soapErrorCode(const QByteArray& xml)
{
	return soapValue(xml, QStringLiteral("errorCode")).toInt();
}

bool isPublicIPv4(const QHostAddress& address)
{
	bool isV4 = false;
	const quint32 a = address.toIPv4Address(&isV4);
	if (!isV4) { return false; }
	if (a == 0xc0000009 || a == 0xc000000a) { return true; }
	for (const IPv4Subnet& subnet : NonGlobalIPv4Subnets)
	{
		if ((a & subnet.mask) == subnet.network) { return false; }
	}
	return true;
}

bool isUsableLanIPv4(const QHostAddress& address)
{
	bool isV4 = false;
	const quint32 a = address.toIPv4Address(&isV4);
	if (!isV4) { return false; }
	if (a == 0xc0000009 || a == 0xc000000a) { return true; }
	if (isPrivateLanIPv4Value(a) || isCgnatIPv4Value(a)) { return true; }
	for (const IPv4Subnet& subnet : NonGlobalIPv4Subnets)
	{
		if ((a & subnet.mask) == subnet.network) { return false; }
	}
	return true;
}

QHostAddress preferredLanAddress(const QList<QHostAddress>& candidates)
{
	QHostAddress cgnatFallback;
	QHostAddress publicFallback;
	for (const QHostAddress& address : candidates)
	{
		if (!isUsableLanIPv4(address)) { continue; }
		bool isV4 = false;
		const quint32 a = address.toIPv4Address(&isV4);
		if (isPrivateLanIPv4Value(a)) { return address; }
		if (isCgnatIPv4Value(a))
		{
			if (cgnatFallback.isNull()) { cgnatFallback = address; }
			continue;
		}
		if (publicFallback.isNull()) { publicFallback = address; }
	}
	return cgnatFallback.isNull() ? publicFallback : cgnatFallback;
}

} // namespace lmms::portmap
