/*
 * LinkTransportProbeTestSupport.h - the receipt a session-sync transport reports
 *                                    for one start attempt (cluster new-p17-86).
 *
 * The transport measures whether a datagram sent to the session's group is
 * RECEIVED by a second socket on this host, and link.get_state publishes that
 * measurement as transport.loopback_probe because `transport.available` is a
 * measurement and a reader has to be able to check it (docs/LINK-SYNC.md
 * section 3). The measurement belongs to ONE attempt: a stop ends it, and a
 * start that fails in socket setup - before anything is measured - must not
 * carry the previous attempt's verdict.
 *
 * HOW THE REGRESSION IS DETERMINISTIC. It does not race anyone for UDP port
 * 20808 and does not depend on this host delivering multicast: the engine's one
 * transport is replaced (through the friend LinkTransportProbeTestAccess) by a
 * real LinkUdpTransport built with a LinkUdpTransportTestSeam, whose two fields
 * stand in for the socket setup and the delivery verdict. A measured attempt, a
 * stop and an early failed start are therefore three seam settings, not three
 * guesses about the machine. The receiving path, the recording of the four
 * fields and the report are the production ones; only the verdict's source is
 * controlled. The seam path binds no port and sends nothing.
 *
 * On Windows the transport is the stub, which never measures: there the test
 * asserts what that stub must keep true - the report never carries a receipt -
 * and the seam is accepted and ignored by the stub (src/core/LinkUdpTransport.cpp).
 *
 * WHY A HEADER. The regression is a slot of ControlLinkCommandsTest, whose file
 * carries the link.* surface and sits close to its own file-length ratchet; the
 * fixtures and report assertions are stateless helpers, so they live here and the
 * slot stays a call. This is the shape ClipLinkTestSupport.h and
 * LinkAudioStreamTestSupport.h already have.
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
 * You should have received a copy of the GNU General Public License
 * along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 */

#ifndef LMMS_TEST_LINK_TRANSPORT_PROBE_TEST_SUPPORT_H
#define LMMS_TEST_LINK_TRANSPORT_PROBE_TEST_SUPPORT_H

#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include "ControlRegistry.h"
#include "LinkPeerTransport.h"
#include "LinkSync.h"

namespace lmms
{

/*! Reaches the engine's ONE transport, so a test can drive the receipt lifecycle
 *  with controlled socket outcomes instead of the machine's port ownership
 *  (include/LinkSync.h, friend declaration). The engine keeps ownership of
 *  whatever is installed when the fixture ends. */
struct LinkTransportProbeTestAccess
{
	static LinkPeerTransport* replaceTransport(LinkPeerTransport* transport)
	{
		LinkPeerTransport* previous = LinkSyncEngine::instance()->m_transport;
		LinkSyncEngine::instance()->m_transport = transport;
		return previous;
	}
};

} // namespace lmms

namespace linkprobetest
{

// The fixtures drive lmms's own control surface, so they name it directly.
using namespace lmms;

//! The report link.get_state builds, exactly as a client reads it.
inline QJsonObject registryState()
{
	return ControlRegistry::instance()->invoke(QStringLiteral("link.get_state")).result;
}

//! The delivery receipt inside a report.
inline QJsonObject probeOf(const QJsonObject& report)
{
	return report.value(QStringLiteral("transport")).toObject()
		.value(QStringLiteral("loopback_probe")).toObject();
}

//! link.set_enabled through the registry; false and *problem when it refuses.
inline bool setEnabled(bool enabled, QString* problem)
{
	const ControlResult result = ControlRegistry::instance()->invoke(
		QStringLiteral("link.set_enabled"), {{QStringLiteral("enabled"), enabled}});
	if (!result.ok)
	{
		*problem = QStringLiteral("link.set_enabled(%1) failed: %2")
			.arg(enabled).arg(result.errorMessage);
		return false;
	}
	return true;
}

/*! The receipt must be exactly these values, or *problem says which one was not.
 *  `attempted` is the field that separates "we measured and it failed" from
 *  "nobody measured", which is the distinction the field exists for. */
inline bool probeIs(const QJsonObject& report, bool attempted, bool delivered, int boundMs,
	const QString& when, QString* problem)
{
	const QJsonObject probe = probeOf(report);
	const bool attemptedIs = probe.value(QStringLiteral("attempted")).toBool();
	const bool deliveredIs = probe.value(QStringLiteral("delivered")).toBool();
	const int boundIs = probe.value(QStringLiteral("bound_ms")).toInt();
	if (attemptedIs == attempted && deliveredIs == delivered && boundIs == boundMs)
	{
		return true;
	}
	*problem = QStringLiteral("%1: loopback_probe is {attempted: %2, delivered: %3, bound_ms: %4}, "
		"expected {attempted: %5, delivered: %6, bound_ms: %7}")
		.arg(when).arg(attemptedIs).arg(deliveredIs).arg(boundIs)
		.arg(attempted).arg(delivered).arg(boundMs);
	return false;
}

/*! A receipt that says "this attempt measured": attempted, the verdict it reached,
 *  and a positive bound it waited on. */
inline bool probeIsMeasured(const QJsonObject& report, bool delivered, const QString& when,
	QString* problem)
{
	const QJsonObject probe = probeOf(report);
	if (!probe.value(QStringLiteral("attempted")).toBool())
	{
		*problem = QStringLiteral("%1: the report carries no receipt from this attempt (%2)")
			.arg(when, QString::fromUtf8(QJsonDocument(probe).toJson(QJsonDocument::Compact)));
		return false;
	}
	if (probe.value(QStringLiteral("delivered")).toBool() != delivered)
	{
		*problem = QStringLiteral("%1: delivered is %2, expected %3")
			.arg(when).arg(probe.value(QStringLiteral("delivered")).toBool()).arg(delivered);
		return false;
	}
	if (probe.value(QStringLiteral("bound_ms")).toInt() <= 0)
	{
		*problem = QStringLiteral("%1: a measurement reports bound_ms %2, expected a positive bound")
			.arg(when).arg(probe.value(QStringLiteral("bound_ms")).toInt());
		return false;
	}
	return true;
}

//! The transport must report itself available with no reason, or *problem says so.
inline bool transportIsAvailable(const QJsonObject& report, const QString& when, QString* problem)
{
	const QJsonObject transport = report.value(QStringLiteral("transport")).toObject();
	if (transport.value(QStringLiteral("available")).toBool()) { return true; }
	*problem = QStringLiteral("%1: the transport reports itself unavailable: %2")
		.arg(when, transport.value(QStringLiteral("reason")).toString());
	return false;
}

//! The transport must report itself unavailable, with a reason, or *problem says so.
inline bool transportIsUnavailable(const QJsonObject& report, const QString& when, QString* problem)
{
	const QJsonObject transport = report.value(QStringLiteral("transport")).toObject();
	if (transport.value(QStringLiteral("available")).toBool())
	{
		*problem = QStringLiteral("%1: the transport reports itself available, so a failed start "
			"is not the state this regression needs").arg(when);
		return false;
	}
	if (transport.value(QStringLiteral("reason")).toString().isEmpty())
	{
		*problem = QStringLiteral("%1: the transport reports itself unavailable with no reason")
			.arg(when);
		return false;
	}
	return true;
}

#if !defined(Q_OS_WIN)
/*! Installs a transport whose socket outcomes the seam controls for as long as
 *  this object lives, and puts the engine's own transport back after. The seam
 *  object must outlive the fixture; the transport is deleted here. */
class SeamTransportFixture
{
public:
	explicit SeamTransportFixture(LinkUdpTransportTestSeam& seam)
		: m_transport(createLinkUdpTransport(nullptr, &seam))
		, m_previous(LinkTransportProbeTestAccess::replaceTransport(m_transport))
	{
	}
	~SeamTransportFixture()
	{
		LinkTransportProbeTestAccess::replaceTransport(m_previous);
		delete m_transport;
	}
	SeamTransportFixture(const SeamTransportFixture&) = delete;
	SeamTransportFixture& operator=(const SeamTransportFixture&) = delete;

private:
	LinkPeerTransport* m_transport = nullptr;
	LinkPeerTransport* m_previous = nullptr;
};

//! A start whose seam says the socket setup worked and the probe was DELIVERED.
inline bool startMeasured(QString* problem)
{
	if (!setEnabled(true, problem)) { return false; }
	if (!transportIsAvailable(registryState(), QStringLiteral("after a measured start"), problem))
	{
		return false;
	}
	return probeIsMeasured(registryState(), true, QStringLiteral("after a measured start"), problem);
}

//! The stop half: the measurement ends with the socket.
inline bool stopEndsTheReceipt(QString* problem)
{
	// A slot above may have left the session enabled (its own skip returns before
	// it disables), and setEnabled(true) is a no-op then: normalise first.
	if (!setEnabled(false, problem)) { return false; }
	LinkUdpTransportTestSeam seam;
	SeamTransportFixture fixture(seam);
	if (!startMeasured(problem)) { return false; }
	if (!setEnabled(false, problem)) { return false; }
	return probeIs(registryState(), false, false, 0, QStringLiteral("after a stop"), problem);
}

//! The finding's `when`: the receipt of the measured attempt must not be shown
//! for a LATER start that fails in socket setup (no assertion on the stop here,
//! so this half is red on its own).
inline bool failedStartReportsNothing(QString* problem)
{
	if (!setEnabled(false, problem)) { return false; }
	LinkUdpTransportTestSeam seam;
	SeamTransportFixture fixture(seam);
	if (!startMeasured(problem)) { return false; }
	if (!setEnabled(false, problem)) { return false; }
	seam.socketSetupSucceeds = false;
	seam.probeDelivered = false;
	if (!setEnabled(true, problem)) { return false; }
	if (!transportIsUnavailable(registryState(), QStringLiteral("after a failed start"), problem))
	{
		return false;
	}
	if (!probeIs(registryState(), false, false, 0, QStringLiteral("after a failed start"), problem))
	{
		return false;
	}
	return setEnabled(false, problem);
}
#else
/*! This platform's contract: the stub never measures, so it must never report a
 *  receipt - before or after a stop, and whatever a seam asks for. */
inline bool stubNeverReportsAReceipt(QString* problem)
{
	if (!setEnabled(true, problem)) { return false; }
	if (!transportIsUnavailable(registryState(), QStringLiteral("the Windows stub"), problem))
	{
		return false;
	}
	if (!probeIs(registryState(), false, false, 0, QStringLiteral("the Windows stub"), problem))
	{
		return false;
	}
	if (!setEnabled(false, problem)) { return false; }
	return probeIs(registryState(), false, false, 0,
		QStringLiteral("the Windows stub after a stop"), problem);
}
#endif

//! Slot 1: a stop ends the measurement, so the report carries no receipt.
inline bool aStopEndsTheReceipt(QString* problem)
{
#if defined(Q_OS_WIN)
	return stubNeverReportsAReceipt(problem);
#else
	return stopEndsTheReceipt(problem);
#endif
}

//! Slot 2: a later start that fails in socket setup reports no receipt either,
//! instead of the previous attempt's delivered one (the finding's `when`).
inline bool aFailedStartDoesNotReportThePreviousProbe(QString* problem)
{
#if defined(Q_OS_WIN)
	return stubNeverReportsAReceipt(problem);
#else
	return failedStartReportsNothing(problem);
#endif
}

} // namespace linkprobetest

#endif // LMMS_TEST_LINK_TRANSPORT_PROBE_TEST_SUPPORT_H
