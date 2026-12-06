/*
 * LinkRevisionRangeTest.cpp - the session revision field's range, and the
 *                              counter it drives, in their own binary.
 *
 * The link.* model lives in include/LinkSync.h; its control surface and most of
 * its arithmetic are held to account by ControlLinkCommandsTest.cpp. This file
 * is the companion that file's file-length ratchet (Gate 7: 500 code lines)
 * requires once the cases below are added. The seam is "the revision field and
 * the counter behind it".
 *
 * What it holds to account:
 *
 *   1. REVISIONS CROSS THE OLD SIGNED BOUNDARY INTACT. The announcement carried
 *      the revision through a signed `int`, so the first revision past 2^31-1
 *      encoded as a negative number and decoding clamped it to zero: the
 *      instance that had just declared believed it held the newest revision in
 *      the session while every peer read the OLDEST. The counter is a quint32
 *      and the field is a JSON number, which holds all of it.
 *   2. THE FIELD CARRIES THE WHOLE quint32 and REFUSES what it cannot represent
 *      (negative, fractional, or past the type) instead of clamping it to zero -
 *      zero is a real revision, and an older one than the sender meant.
 *   3. THE COUNTER DOES NOT WRAP. A peer at the top of the range cannot make the
 *      next local declaration become revision 0, which every peer would read as
 *      the oldest revision there is.
 *
 * Determinism: no wall clock, no sleeps, no sockets. Packets are built and
 * decoded in-process with the stamps these tests inject ("packetFrom" and
 * "observe"), so every assertion is a function of the values written here.
 * docs/LINK-SYNC.md section 3 is the model these cases belong to.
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
 */

#include <QtTest>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include "ControlRegistry.h"
#include "Engine.h"
#include "LinkSync.h"

using namespace lmms;

namespace lmms
{

struct LinkSyncEngineTestAccess
{
	//! The fixture's own revision counter. A test that drives it to the top of
	//! the field's range puts the fixture back when it returns (RevisionRestore).
	static quint32 revision(const LinkSyncEngine& engine) { return engine.m_revision; }
	static void setRevision(LinkSyncEngine& engine, quint32 revision)
	{
		engine.m_revision = revision;
	}
};

} // namespace lmms

namespace
{

//! Invoke a command through the registry, exactly as the socket does.
ControlResult run(const QString& id, const QJsonObject& args = QJsonObject())
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! link.get_state, the surface that reports the session revision.
QJsonObject state()
{
	return run(QStringLiteral("link.get_state")).result;
}

//! link.get_state's session revision AS A NUMBER, not narrowed to `int`: the
//! model's counter is a quint32, so a revision past 2^31 must not come back
//! negative from the surface that reports it.
double revisionNumber(const QJsonObject& report)
{
	return report.value(QStringLiteral("session_revision")).toDouble();
}

//! One peer's revision row in link.get_state, same rule. -1 when absent.
double peerRevisionNumber(const QJsonObject& report, const QString& id)
{
	for (const QJsonValue& value : report.value(QStringLiteral("peers")).toArray())
	{
		const QJsonObject peer = value.toObject();
		if (peer.value(QStringLiteral("id")).toString() == id)
		{
			return peer.value(QStringLiteral("revision")).toDouble();
		}
	}
	return -1.0;
}

//! An announcement from a peer, as it would arrive on the wire.
link::LinkPeerPacket packetFrom(const QString& id, quint32 revision, double tempo)
{
	link::LinkPeerPacket packet;
	packet.model = QString::fromLatin1(link::SyncModelName);
	packet.id = id;
	packet.name = id + QStringLiteral("-name");
	packet.revision = revision;
	packet.revisionOwner = id;
	packet.tempo = tempo;
	packet.beat = 0.0;
	packet.sentUs = LinkSyncEngine::monotonicMicros();
	return packet;
}

//! Encode and decode one revision exactly as a peer reads it off the wire.
bool revisionRoundTrips(quint32 revision, quint32* decodedRevision)
{
	const link::LinkPeerPacket packet = packetFrom(QStringLiteral("peer-range"), revision, 128.0);
	link::LinkPeerPacket decoded;
	if (!LinkSyncEngine::decodePacket(LinkSyncEngine::encodePacket(packet), &decoded))
	{
		return false;
	}
	*decodedRevision = decoded.revision;
	return true;
}

/*! Put the fixture's revision counter back when the test returns - including
 *  when a QVERIFY fails early, so a revision range this test drives cannot leak
 *  into the next one (the fixture shares one engine). */
struct RevisionRestore
{
	explicit RevisionRestore(quint32 saved) : m_saved(saved) {}
	~RevisionRestore() { LinkSyncEngineTestAccess::setRevision(*LinkSyncEngine::instance(), m_saved); }
	RevisionRestore(const RevisionRestore&) = delete;
	RevisionRestore& operator=(const RevisionRestore&) = delete;

private:
	quint32 m_saved;
};

} // namespace

class LinkRevisionRangeTest : public QObject
{
	Q_OBJECT
private slots:

	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
		QVERIFY(run(QStringLiteral("transport.set_tempo"), {{QStringLiteral("bpm"), 120}}).ok);
	}

	void cleanupTestCase()
	{
		LinkSyncEngine::instance()->setEnabled(false);
		LinkSyncEngine::destroy();
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	/*! Revisions stay ordered ACROSS the boundary the wire field used to have.
	 *  The announcement carried the revision through a signed `int`, so the
	 *  first revision past 2^31-1 encoded as a negative number and decoding
	 *  clamped it to zero: the instance that had just declared believed it held
	 *  the newest revision in the session while every peer read the OLDEST. The
	 *  counter is a quint32 and the field is a JSON number, which holds all of
	 *  it - 2^31, the value this test drives, is below 2^53 and therefore exact.
	 */
	void revisionsCrossTheSignedBoundaryIntact()
	{
		setEnabledForTest(false);
		setEnabledForTest(true);
		LinkSyncEngine* sync = LinkSyncEngine::instance();
		const RevisionRestore restore(LinkSyncEngineTestAccess::revision(*sync));

		// A peer declares the last revision the signed field could carry...
		observe(packetFrom(QStringLiteral("peer-boundary"), 2147483647u, 130.0));
		QCOMPARE(revisionNumber(state()), 2147483647.0);

		// ...and the next local declaration is the first value it could not.
		sync->setSessionTempo(144.0);
		const quint32 declared = 2147483648u;
		const link::LinkPeerPacket published = sync->buildPacket(LinkSyncEngine::monotonicMicros());
		QCOMPARE(published.revision, declared);

		// What this instance publishes is what a peer reads back, and it is
		// NEWER than the declaration it followed - the order the session
		// converges on.
		link::LinkPeerPacket peerView;
		QVERIFY2(LinkSyncEngine::decodePacket(LinkSyncEngine::encodePacket(published), &peerView),
			"a peer could not read the announcement of revision 2^31");
		QCOMPARE(peerView.revision, declared);

		// A peer past the boundary is listed at its own revision, not negative...
		observe(packetFrom(QStringLiteral("peer-above"), 2147483649u, 138.0));
		QCOMPARE(peerRevisionNumber(state(), QStringLiteral("peer-above")), 2147483649.0);

		// ...and the session revision read from the same surface is not narrowed
		// either.
		QCOMPARE(revisionNumber(state()), 2147483649.0);
		QCOMPARE(peerRevisionNumber(state(), QStringLiteral("peer-boundary")), 2147483647.0);
		setEnabledForTest(false);
	}

	/*! The revision field carries the whole quint32 and REFUSES what it cannot
	 *  represent, instead of clamping it to zero: zero is a real revision and an
	 *  older one than the sender meant, so a clamped packet would look like an
	 *  announcement the session had already passed.
	 */
	void theRevisionFieldCarriesTheWholeRangeAndRefusesTheRest()
	{
		const quint32 revisions[] = {0u, 7u, 2147483647u, 2147483648u, 4294967295u};
		for (const quint32 revision : revisions)
		{
			quint32 decoded = 0;
			QVERIFY2(revisionRoundTrips(revision, &decoded),
				qPrintable(QStringLiteral("revision %1 did not decode").arg(revision)));
			QCOMPARE(decoded, revision);
		}

		// An OLD peer reads the field with QJsonValue::toInt, which is why the
		// encoding stayed a number: below the old boundary it reads what it
		// always read.
		const QJsonObject small = QJsonDocument::fromJson(LinkSyncEngine::encodePacket(
			packetFrom(QStringLiteral("peer-range"), 7, 128.0))).object();
		QCOMPARE(small.value(QStringLiteral("revision")).toInt(-1), 7);

		const double invalid[] = {-1.0, 1.5, 4294967296.0};
		for (const double revision : invalid)
		{
			QJsonObject broken = QJsonDocument::fromJson(LinkSyncEngine::encodePacket(
				packetFrom(QStringLiteral("peer-range"), 3, 128.0))).object();
			broken.insert(QStringLiteral("revision"), revision);
			link::LinkPeerPacket decoded;
			QVERIFY2(!LinkSyncEngine::decodePacket(
				QJsonDocument(broken).toJson(QJsonDocument::Compact), &decoded),
				qPrintable(QStringLiteral("revision %1 was accepted as %2")
					.arg(revision).arg(decoded.revision)));
		}
	}

	/*! A peer at the TOP of the field's range cannot make the next local
	 *  declaration wrap to zero. The counter saturates at the last revision the
	 *  field can carry, and the designed (revision, owner) order - a total order
	 *  by construction - decides between two declarations at the cap.
	 */
	void theRevisionCounterDoesNotWrapAtTheTopOfTheRange()
	{
		setEnabledForTest(false);
		setEnabledForTest(true);
		LinkSyncEngine* sync = LinkSyncEngine::instance();
		const RevisionRestore restore(LinkSyncEngineTestAccess::revision(*sync));

		observe(packetFrom(QStringLiteral("peer-top"), 4294967295u, 126.0));
		QCOMPARE(sync->buildPacket(LinkSyncEngine::monotonicMicros()).revision, 4294967295u);

		// The declaration that follows cannot be ordered above the cap, but it
		// must not become revision 0 - older than everything the session holds.
		sync->setSessionTempo(152.0);
		const link::LinkPeerPacket published = sync->buildPacket(LinkSyncEngine::monotonicMicros());
		QCOMPARE(published.revision, 4294967295u);
		QCOMPARE(revisionNumber(state()), 4294967295.0);
		QCOMPARE(state().value(QStringLiteral("session_tempo")).toDouble(), 152.0);

		link::LinkPeerPacket peerView;
		QVERIFY(LinkSyncEngine::decodePacket(LinkSyncEngine::encodePacket(published), &peerView));
		QCOMPARE(peerView.revision, 4294967295u);
		setEnabledForTest(false);
	}

private:
	//! Enabled for the length of one model test, so the peer table is this
	//! test's own business and not another fixture's.
	void setEnabledForTest(bool enabled)
	{
		LinkSyncEngine::instance()->setEnabled(enabled);
	}

	//! One announcement, stamped the way the transport stamps it.
	void observe(const link::LinkPeerPacket& packet)
	{
		LinkSyncEngine::instance()->observePacket(packet, LinkSyncEngine::monotonicMicros());
	}
};

QTEST_GUILESS_MAIN(LinkRevisionRangeTest)
#include "LinkRevisionRangeTest.moc"
