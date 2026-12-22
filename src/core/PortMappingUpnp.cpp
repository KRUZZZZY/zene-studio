/*
 * PortMappingUpnp.cpp - UPnP IGD port mapping: SSDP discovery, the device
 *                       description and SOAP over Qt Network
 *                       (0.5.0 F6, WF-050/052)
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

#include "PortMapping.h"

#include <QNetworkAccessManager>
#include <QNetworkDatagram>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUdpSocket>

namespace lmms::portmap
{

namespace
{

constexpr int SearchMs = 2500;
constexpr int HttpTimeoutMs = 4000;
constexpr qint64 MaxDescriptionBytes = 256 * 1024;
//! UPnP's "OnlyPermanentLeasesSupported": the router wants lease 0.
constexpr int OnlyPermanentLeases = 725;

const char* const SearchTargets[] = {"urn:schemas-upnp-org:device:InternetGatewayDevice:1",
	"urn:schemas-upnp-org:device:InternetGatewayDevice:2", "urn:schemas-upnp-org:service:WANIPConnection:1"};

//! A description is only fetched from a LAN address: an SSDP answer naming an internet host is not a router.
bool isLanHost(const QString& host, bool allowLoopback)
{
	const QHostAddress address(host);
	bool isV4 = false;
	address.toIPv4Address(&isV4);
	if (allowLoopback && isV4 && address.isLoopback()) { return true; }  // the test seam only
	// A LAN router only: a usable private/CGNAT address, never link-local or another unusable range.
	return isV4 && isUsableLanIPv4(address) && !isPublicIPv4(address);
}

QString replyError(QNetworkReply* reply, const QByteArray& body)
{
	const QString upnp = soapValue(body, QStringLiteral("errorDescription"));
	const int code = soapErrorCode(body);
	if (code != 0) { return QStringLiteral("UPnP error %1%2").arg(code).arg(upnp.isEmpty() ? QString() : QStringLiteral(": ") + upnp); }
	return reply->errorString();
}

bool replyOversized(QNetworkReply* reply) { return reply->property("upnpOversized").toBool(); }

//! Appends one arrived chunk to the reply's bounded buffer; false (and the oversized flag set) once past the cap.
bool appendBoundedChunk(QNetworkReply* reply, const QByteArray& chunk)
{
	QByteArray body = reply->property("upnpBoundedBody").toByteArray();
	if (body.size() + chunk.size() > MaxDescriptionBytes)
	{
		reply->setProperty("upnpOversized", true);
		return false;
	}
	body += chunk;
	reply->setProperty("upnpBoundedBody", body);
	return true;
}

//! Drains whatever has arrived so far, in small chunks, and aborts the reply the moment the cap is passed.
void drainBoundedReply(QNetworkReply* reply)
{
	if (replyOversized(reply)) { return; }
	while (reply->isOpen() && reply->bytesAvailable() > 0)
	{
		const QByteArray chunk = reply->read(16 * 1024);
		if (chunk.isEmpty()) { return; }
		if (!appendBoundedChunk(reply, chunk)) { reply->abort(); return; }
	}
}

//! Counts a reply's bytes as they arrive, so an oversized response is aborted instead of buffered whole by Qt.
void attachBoundedReply(QNetworkReply* reply)
{
	reply->setReadBufferSize(16 * 1024);
	reply->setProperty("upnpOversized", false);
	reply->setProperty("upnpBoundedBody", QByteArray());
	QObject::connect(reply, &QNetworkReply::readyRead, reply, [reply] { drainBoundedReply(reply); });
}

//! The body drained while arriving (plus, at finished, any remainder not yet signalled); \a oversized reports an abort.
QByteArray boundedBody(QNetworkReply* reply, bool* oversized)
{
	drainBoundedReply(reply);
	*oversized = replyOversized(reply);
	return reply->property("upnpBoundedBody").toByteArray();
}


void sendDeleteMapping(QNetworkAccessManager* http, const IgdService& service, quint16 externalPort)
{
	QNetworkRequest request(service.controlUrl);
	request.setTransferTimeout(HttpTimeoutMs);
	request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("text/xml; charset=\"utf-8\""));
	request.setRawHeader("SOAPAction", QStringLiteral("\"%1#DeletePortMapping\"").arg(service.serviceType).toLatin1());
	QNetworkReply* reply = http->post(request, soapEnvelope(QStringLiteral("DeletePortMapping"), service.serviceType,
		{{QStringLiteral("NewRemoteHost"), QString()}, {QStringLiteral("NewExternalPort"), QString::number(externalPort)},
			{QStringLiteral("NewProtocol"), QStringLiteral("TCP")}}));
	attachBoundedReply(reply);
	QObject::connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
}

} // namespace

UpnpMapper::UpnpMapper(QObject* parent) :
	QObject(parent),
	m_ssdp(new QUdpSocket(this)),
	m_searchTimer(new QTimer(this)),
	m_http(new QNetworkAccessManager(this))
{
	// A system HTTP proxy cannot reach the router on the LAN.
	m_http->setProxy(QNetworkProxy::NoProxy);
	m_searchTimer->setSingleShot(true);
	connect(m_searchTimer, &QTimer::timeout, this, &UpnpMapper::onSearchTimeout);
	connect(m_ssdp, &QUdpSocket::readyRead, this, &UpnpMapper::onSsdpReadyRead);
}

UpnpMapper::~UpnpMapper() = default;

void UpnpMapper::map(quint16 internalPort, quint16 externalPort, quint32 lease, const QHostAddress& local)
{
	++m_generation;
	m_active = true;
	m_internal = internalPort;
	m_external = externalPort;
	m_requestedLease = lease;
	m_local = local;
	m_result = MappingResult();
	m_triedLocations.clear();
	m_searchFailure.clear();
	m_candidatesInFlight = 0;
	m_decided = false;
	if (m_service.isValid()) { addMapping(lease); return; }  // a renewal: the router is already known
	if (m_ssdp->state() != QAbstractSocket::BoundState)
	{
		// A search sent to a loopback endpoint (the test seam) is answered from, and heard on, loopback only.
		m_ssdp->bind(m_allowLoopbackRouter ? QHostAddress(QHostAddress::LocalHost) : QHostAddress(QHostAddress::AnyIPv4), 0);
	}
	for (const char* target : SearchTargets)
	{
		m_ssdp->writeDatagram(ssdpSearch(QString::fromLatin1(target)), m_searchAddress, m_searchPort);
	}
	m_searching = true;
	m_searchTimer->start(SearchMs);
}

void UpnpMapper::setSearchEndpoint(const QHostAddress& address, quint16 port, bool allowLoopbackRouter)
{
	m_searchAddress = address;
	m_searchPort = port;
	m_allowLoopbackRouter = allowLoopbackRouter;
}

void UpnpMapper::onSsdpReadyRead()
{
	while (m_ssdp->hasPendingDatagrams())
	{
		const QNetworkDatagram datagram = m_ssdp->receiveDatagram(4096);
		const QUrl location = ssdpLocation(datagram.data());
		if (!m_searching || !location.isValid() || !isLanHost(location.host(), m_allowLoopbackRouter)) { continue; }
		// Keep collecting candidates until a valid gateway is found or the search times out: the first
		// SSDP answer may be a broken or irrelevant responder that precedes a working gateway (new-p12-182).
		// A repeat answer for a location already fetched is ignored, so one device cannot flood the search.
		if (m_triedLocations.contains(location)) { continue; }
		m_triedLocations.append(location);
		fetchDescription(location);
	}
}

void UpnpMapper::onSearchTimeout()
{
	if (!m_searching) { return; }
	m_searching = false;
	// A description fetched inside the window may still be validated by its reply; the timeout only
	// finishes the attempt when nothing is in flight (new-p12-182).
	if (m_candidatesInFlight > 0) { return; }
	if (!tryDecide()) { return; }
	// Candidates answered but none was a gateway: name the rejection; silence keeps the plain message.
	finish(false, m_searchFailure.isEmpty() ? QStringLiteral("no UPnP router answered on this network") : m_searchFailure);
}

void UpnpMapper::onCandidateRejected(const QString& message)
{
	m_searchFailure = message;
	if (m_searching || m_candidatesInFlight > 0) { return; }  // more candidates may still arrive or answer
	if (!tryDecide()) { return; }
	finish(false, message);
}

void UpnpMapper::fetchDescription(const QUrl& location)
{
	const quint64 generation = m_generation;
	++m_candidatesInFlight;
	QNetworkRequest request(location);
	request.setTransferTimeout(HttpTimeoutMs);
	request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
	QNetworkReply* reply = m_http->get(request);
	attachBoundedReply(reply);
	connect(reply, &QNetworkReply::finished, this, [this, reply, location, generation] {
		if (generation != m_generation) { reply->deleteLater(); return; }
		onDescription(reply, location);
	});
}

void UpnpMapper::onDescription(QNetworkReply* reply, const QUrl& location)
{
	--m_candidatesInFlight;
	reply->deleteLater();
	bool oversized = false;
	const QByteArray body = boundedBody(reply, &oversized);
	if (oversized)
	{
		finish(false, QStringLiteral("the UPnP router's description is too large (over %1 bytes)").arg(MaxDescriptionBytes));
		return;
	}
	if (reply->error() != QNetworkReply::NoError)
	{
		onCandidateRejected(QStringLiteral("the UPnP router's description could not be read (%1)").arg(reply->errorString()));
		return;
	}
	if (reply->attribute(QNetworkRequest::RedirectionTargetAttribute).isValid())
	{
		onCandidateRejected(QStringLiteral("the UPnP router redirected its description to another URL"));
		return;
	}
	const IgdService service = parseIgdDescription(body, location);
	if (!service.isValid())
	{
		onCandidateRejected(QStringLiteral("the UPnP device that answered is not an internet gateway"));
		return;
	}
	// The first valid gateway wins; once the attempt is decided, later answers change nothing.
	if (!tryDecide()) { return; }
	m_searching = false;
	m_searchTimer->stop();
	m_service = service;
	addMapping(m_requestedLease);
}

QNetworkReply* UpnpMapper::soap(const QString& action, const SoapArgs& args)
{
	QNetworkRequest request(m_service.controlUrl);
	request.setTransferTimeout(HttpTimeoutMs);
	request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("text/xml; charset=\"utf-8\""));
	request.setRawHeader("SOAPAction", QStringLiteral("\"%1#%2\"").arg(m_service.serviceType, action).toLatin1());
	QNetworkReply* reply = m_http->post(request, soapEnvelope(action, m_service.serviceType, args));
	attachBoundedReply(reply);
	return reply;
}

void UpnpMapper::addMapping(quint32 lease)
{
	const quint64 generation = m_generation;
	const IgdService service = m_service;
	const quint16 externalPort = m_external;
	QNetworkReply* reply = soap(QStringLiteral("AddPortMapping"), {{QStringLiteral("NewRemoteHost"), QString()},
		{QStringLiteral("NewExternalPort"), QString::number(m_external)}, {QStringLiteral("NewProtocol"), QStringLiteral("TCP")},
		{QStringLiteral("NewInternalPort"), QString::number(m_internal)},
		{QStringLiteral("NewInternalClient"), m_local.toString()}, {QStringLiteral("NewEnabled"), QStringLiteral("1")},
		{QStringLiteral("NewPortMappingDescription"), QStringLiteral("Zene Studio collaboration")},
		{QStringLiteral("NewLeaseDuration"), QString::number(lease)}});
	connect(reply, &QNetworkReply::finished, this, [this, reply, lease, generation, service, externalPort] {
		if (generation != m_generation)
		{
			if (m_active && externalPort == m_external)
			{
				bool oversized = false;
				boundedBody(reply, &oversized);
				if (reply->error() == QNetworkReply::NoError && !oversized) { m_mapped = true; }
				reply->deleteLater();
				return;
			}
			reply->deleteLater();
			sendDeleteMapping(m_http, service, externalPort);
			return;
		}
		onAdded(reply, lease);
	});
}

void UpnpMapper::onAdded(QNetworkReply* reply, quint32 lease)
{
	reply->deleteLater();
	bool oversized = false;
	const QByteArray body = boundedBody(reply, &oversized);
	if (oversized)
	{
		finish(false, QStringLiteral("the router refused the UPnP mapping (response too large, over %1 bytes)").arg(MaxDescriptionBytes));
		return;
	}
	const int code = soapErrorCode(body);
	if (code == OnlyPermanentLeases && lease != 0) { addMapping(0); return; }
	if (reply->error() != QNetworkReply::NoError || code != 0)
	{
		if (code == 0) { m_service = IgdService(); }
		finish(false, QStringLiteral("the router refused the UPnP mapping (%1)").arg(replyError(reply, body)));
		return;
	}
	m_mapped = true;
	m_result.method = QStringLiteral("upnp");
	m_result.externalPort = m_external;
	m_result.lifetime = lease;
	QNetworkReply* address = soap(QStringLiteral("GetExternalIPAddress"), {});
	const quint64 generation = m_generation;
	connect(address, &QNetworkReply::finished, this, [this, address, generation] {
		if (generation != m_generation) { address->deleteLater(); return; }
		onExternalAddress(address);
	});
}

void UpnpMapper::onExternalAddress(QNetworkReply* reply)
{
	reply->deleteLater();
	bool oversized = false;
	const QByteArray body = boundedBody(reply, &oversized);
	if (oversized)
	{
		// The mapping itself succeeded; only the address lookup is unusable, as with any failed lookup.
		finish(true, QStringLiteral("the router opened TCP port %1 (UPnP)").arg(m_external));
		return;
	}
	if (reply->error() != QNetworkReply::NoError && soapErrorCode(body) == 0) { m_service = IgdService(); }
	m_result.externalAddress = QHostAddress(soapValue(body, QStringLiteral("NewExternalIPAddress")));
	finish(true, QStringLiteral("the router opened TCP port %1 (UPnP)").arg(m_external));
}

void UpnpMapper::unmap()
{
	++m_generation;
	m_active = false;
	m_searching = false;
	m_searchTimer->stop();
	if (!m_mapped) { return; }
	m_mapped = false;
	sendDeleteMapping(m_http, m_service, m_external);
}

bool UpnpMapper::tryDecide()
{
	if (m_decided || !m_active) { return false; }
	m_decided = true;
	return true;
}

void UpnpMapper::finish(bool ok, const QString& message)
{
	m_result.ok = ok;
	m_result.message = message;
	emit finished(m_result);
}

} // namespace lmms::portmap
