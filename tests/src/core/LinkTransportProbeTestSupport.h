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
 * WHY A HEADER. The regression is a slot of ControlLinkCommandsTest, whose file
 * carries the link.* surface and sits close to its own file-length ratchet; the
 * socket blocker and the report assertions are stateless helpers, so they live
 * here and the slot stays a call. This is the shape ClipLinkTestSupport.h and
 * LinkAudioStreamTestSupport.h already have.
 *
 * WHAT IT DOES NOT DO. It never asserts whether this host can deliver multicast:
 * that is the host's fact, and the probe's own value is what the regression is
 * about.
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

#include <QJsonObject>
#include <QString>

#include "ControlRegistry.h"
#include "LinkSync.h"

#if !defined(Q_OS_WIN)
#include <cerrno>
#include <cstring>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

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
/*! Takes the session's group port the way an application that knows nothing
 *  about Link does: bound WITHOUT SO_REUSEADDR, so the transport's own bind -
 *  which asks for it - is refused with EADDRINUSE. That is a start failure in
 *  socket setup, before anything has been measured. The destructor releases the
 *  port, so a failed assertion cannot leave it taken for the next test. */
class GroupPortBlocker
{
public:
	GroupPortBlocker()
	{
		m_fd = ::socket(AF_INET, SOCK_DGRAM, 0);
		if (m_fd < 0)
		{
			m_reason = QString::fromLocal8Bit(std::strerror(errno));
			return;
		}
		sockaddr_in local{};
		local.sin_family = AF_INET;
		local.sin_addr.s_addr = htonl(INADDR_ANY);
		local.sin_port = htons(link::DefaultPort);
		if (::bind(m_fd, reinterpret_cast<sockaddr*>(&local), sizeof(local)) != 0)
		{
			m_reason = QString::fromLocal8Bit(std::strerror(errno));
			::close(m_fd);
			m_fd = -1;
		}
	}
	~GroupPortBlocker()
	{
		if (m_fd >= 0) { ::close(m_fd); }
	}
	GroupPortBlocker(const GroupPortBlocker&) = delete;
	GroupPortBlocker& operator=(const GroupPortBlocker&) = delete;

	//! Whether the port is this object's, i.e. the transport's next bind fails.
	bool taken() const { return m_fd >= 0; }
	//! Why it could not be taken, when it could not.
	QString reason() const { return m_reason; }

private:
	int m_fd = -1;
	QString m_reason;
};
#endif

//! The blocked-start half: with the port taken, a start fails before measuring.
inline bool startReportsNoProbeWhenSocketSetupFails(const QString& when, QString* problem)
{
#if !defined(Q_OS_WIN)
	GroupPortBlocker blocker;
	if (!blocker.taken())
	{
		*problem = QStringLiteral("the link group port is held by another process already (%1); "
			"this regression needs it free").arg(blocker.reason());
		return false;
	}
#endif
	// On Windows there is no datagram transport at all (src/core/LinkUdpTransport.cpp),
	// so the start below fails for that reason instead; either way nothing is
	// measured and the report must carry no receipt.
	if (!setEnabled(true, problem)) { return false; }
	const QJsonObject report = registryState();
	return transportIsUnavailable(report, when, problem)
		&& probeIs(report, false, false, 0, when, problem);
}

/*! The whole receipt lifetime, in the order the finding describes it: a start
 *  that measured something, a stop that ends the measurement, and a start that
 *  fails in socket setup and must therefore report nothing at all. */
inline bool stoppedAndFailedAttemptsReportNoProbe(QString* problem)
{
	if (!setEnabled(true, problem)) { return false; }
	const QJsonObject measured = registryState();
	if (!probeOf(measured).value(QStringLiteral("attempted")).toBool())
	{
		*problem = QStringLiteral("the first start did not reach the delivery measurement, so a "
			"stale receipt could not be told from a fresh one");
		return false;
	}
	if (!setEnabled(false, problem)) { return false; }
	if (!probeIs(registryState(), false, false, 0, QStringLiteral("after a stop"), problem))
	{
		return false;
	}
	return startReportsNoProbeWhenSocketSetupFails(QStringLiteral("after a failed start"), problem);
}

} // namespace linkprobetest

#endif // LMMS_TEST_LINK_TRANSPORT_PROBE_TEST_SUPPORT_H
