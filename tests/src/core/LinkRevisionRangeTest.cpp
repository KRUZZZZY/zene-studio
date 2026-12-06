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
 *   3. THE TOP OF THE RANGE IS A FROZEN ORDER, NOT A WRAP. A declaration is
 *      published only if it is strictly newer than the one the session holds.
 *      At the top the revision cannot advance, so only an owner id that sorts
 *      higher can still declare - once. Anything else is refused instead of
 *      being applied here and rejected by every peer, and the engine keeps the
 *      session's tempo (a plain transport.set_tempo is put back). Receivers keep
 *      the declaration they adopted, whether the next one comes from the same
 *      owner or from a lower one.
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

	//! One half of a service tick: the local-tempo poll on its own, so a test can
	//! assert the moment a declaration would have been applied without the
	//! adoption that follows it in the same tick.
	static void pollLocalTempo(LinkSyncEngine& engine, quint64 nowUs)
	{
		engine.pollLocalTempo(nowUs);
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

//! An announcement from a peer, as it would arrive on the wire. `owner` is the
//! declaration's revision owner; a later declaration in the same session keeps
//! its peer id and carries the id of the instance that made it.
link::LinkPeerPacket packetFrom(const QString& id, quint32 revision, double tempo,
	const QString& owner = QString())
{
	link::LinkPeerPacket packet;
	packet.model = QString::fromLatin1(link::SyncModelName);
	packet.id = id;
	packet.name = id + QStringLiteral("-name");
	packet.revision = revision;
	packet.revisionOwner = owner.isEmpty() ? id : owner;
	packet.tempo = tempo;
	packet.beat = 0.0;
	packet.sentUs = LinkSyncEngine::monotonicMicros();
	return packet;
}

//! Enable the session for one test, so the peer table is this test's own business.
void setEnabledForTest(bool enabled)
{
	LinkSyncEngine::instance()->setEnabled(enabled);
}

//! One announcement, stamped the way the transport stamps it.
void observe(const link::LinkPeerPacket& packet)
{
	LinkSyncEngine::instance()->observePacket(packet, LinkSyncEngine::monotonicMicros());
}

//! An announcement that went through the wire codec, as a receiver reads it.
void observeOnWire(const link::LinkPeerPacket& packet)
{
	link::LinkPeerPacket decoded;
	if (!LinkSyncEngine::decodePacket(LinkSyncEngine::encodePacket(packet), &decoded))
	{
		QFAIL("the announcement did not survive the wire codec");
		return;
	}
	observe(decoded);
}

//! The session's own tempo, from the surface that reports it.
double sessionTempoNumber(const QJsonObject& report)
{
	return report.value(QStringLiteral("session_tempo")).toDouble();
}

//! The engine's tempo, read through the transport group's own command.
int engineTempo()
{
	return run(QStringLiteral("transport.get_state")).result
		.value(QStringLiteral("tempo")).toInt();
}

/*! An owner id that sorts ABOVE this instance's under the QString order
 *  adoptionIsNewer() uses: peer ids are "zene-<pid>-<hex>", so appending to one
 *  makes it greater. */
QString ownerAboveOwn()
{
	return LinkSyncEngine::instance()->peerId() + QStringLiteral("-zz");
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

	/*! AT THE TOP of the revision range a declaration is publishable only if it
	 *  is STRICTLY newer than the one the session holds. With the current owner
	 *  sorting above this instance's id, no declaration here can be, so the
	 *  change is refused instead of applied and left unpublishable - the failure
	 *  mode of a counter that saturates without that rule.
	 */
	void aDeclarationBelowTheFrozenOwnerIsNotApplied()
	{
		setEnabledForTest(false);
		setEnabledForTest(true);
		LinkSyncEngine* sync = LinkSyncEngine::instance();
		const RevisionRestore restore(LinkSyncEngineTestAccess::revision(*sync));
		const QString frozenOwner = ownerAboveOwn();
		observe(packetFrom(QStringLiteral("peer-higher"), 4294967295u, 126.0, frozenOwner));
		QCOMPARE(state().value(QStringLiteral("session_revision_owner")).toString(), frozenOwner);
		QCOMPARE(engineTempo(), 126);

		// The explicit command refuses with a reason, before any undo step.
		const ControlResult refused = run(QStringLiteral("link.set_session_tempo"),
			{{QStringLiteral("bpm"), 152}});
		QCOMPARE(refused.ok, false);
		QCOMPARE(refused.errorKind, ControlErrorKind::Refused);
		QVERIFY2(refused.errorMessage.contains(QStringLiteral("revision space is exhausted")),
			qPrintable(refused.errorMessage));

		// The model's own door refuses too, and nothing moves.
		sync->setSessionTempo(152.0);
		QCOMPARE(sessionTempoNumber(state()), 126.0);
		QCOMPARE(revisionNumber(state()), 4294967295.0);
		QCOMPARE(state().value(QStringLiteral("session_revision_owner")).toString(), frozenOwner);
		QCOMPARE(state().value(QStringLiteral("tempo_is_local")).toBool(), false);
		QCOMPARE(engineTempo(), 126);

		// Nothing unpublishable is in flight: the announcement this instance
		// would send is still the frozen declaration.
		const link::LinkPeerPacket published = sync->buildPacket(LinkSyncEngine::monotonicMicros());
		QCOMPARE(published.revision, 4294967295u);
		QCOMPARE(published.revisionOwner, frozenOwner);
		QCOMPARE(published.tempo, 126.0);
		setEnabledForTest(false);
	}

	/*! At the top, an owner that sorts ABOVE the current one still publishes: the
	 *  session order is (revision, owner) and this declaration is newer. The NEXT
	 *  declaration by the same owner is not - same revision, same owner - so it
	 *  is refused rather than a declaration every peer would reject.
	 */
	void aDeclarationAboveTheFrozenOwnerPublishesOnce()
	{
		setEnabledForTest(false);
		setEnabledForTest(true);
		LinkSyncEngine* sync = LinkSyncEngine::instance();
		const RevisionRestore restore(LinkSyncEngineTestAccess::revision(*sync));
		observe(packetFrom(QStringLiteral("peer-lower"), 4294967295u, 126.0,
			QStringLiteral("aaa-owner")));

		sync->setSessionTempo(140.0);
		QCOMPARE(revisionNumber(state()), 4294967295.0);
		QCOMPARE(state().value(QStringLiteral("session_revision_owner")).toString(), sync->peerId());
		QCOMPARE(sessionTempoNumber(state()), 140.0);
		QCOMPARE(engineTempo(), 140);
		const link::LinkPeerPacket takeover = sync->buildPacket(LinkSyncEngine::monotonicMicros());
		QCOMPARE(takeover.revision, 4294967295u);
		QCOMPARE(takeover.revisionOwner, sync->peerId());
		QCOMPARE(takeover.tempo, 140.0);

		// Successive declaration, same owner, same top revision: refused.
		sync->setSessionTempo(155.0);
		QCOMPARE(sessionTempoNumber(state()), 140.0);
		QCOMPARE(state().value(QStringLiteral("session_revision_owner")).toString(), sync->peerId());
		QCOMPARE(engineTempo(), 140);
		setEnabledForTest(false);
	}

	/*! A plain transport.set_tempo at the top is put back by the service tick's
	 *  local-tempo path: the engine keeps playing the session's tempo rather than
	 *  a value no peer can adopt. The poll runs alone here (test seam) so the
	 *  assertion is on the moment the declaration would have been applied.
	 */
	void aLocalTempoChangeAtTheTopIsPutBack()
	{
		setEnabledForTest(false);
		setEnabledForTest(true);
		LinkSyncEngine* sync = LinkSyncEngine::instance();
		const RevisionRestore restore(LinkSyncEngineTestAccess::revision(*sync));
		observe(packetFrom(QStringLiteral("peer-higher"), 4294967295u, 126.0, ownerAboveOwn()));
		QCOMPARE(engineTempo(), 126);

		// The user turns the tempo dial: the Song's tempo moves now.
		QVERIFY(run(QStringLiteral("transport.set_tempo"), {{QStringLiteral("bpm"), 150}}).ok);
		QCOMPARE(engineTempo(), 150);

		LinkSyncEngineTestAccess::pollLocalTempo(*sync, LinkSyncEngine::monotonicMicros());
		QCOMPARE(engineTempo(), 126);
		QCOMPARE(sessionTempoNumber(state()), 126.0);
		QCOMPARE(revisionNumber(state()), 4294967295.0);

		// And the next full service tick changes nothing: no retry loop.
		sync->service();
		QCOMPARE(engineTempo(), 126);
		setEnabledForTest(false);
	}

	/*! Receiver side, through the wire codec: two announcements from the same
	 *  owner at the top carry the same (revision, owner), so the second is not
	 *  newer and the receiver keeps the declaration it adopted.
	 */
	void aSecondDeclarationByTheSameOwnerAtTheTopIsIgnored()
	{
		setEnabledForTest(false);
		setEnabledForTest(true);
		LinkSyncEngine* sync = LinkSyncEngine::instance();
		const RevisionRestore restore(LinkSyncEngineTestAccess::revision(*sync));
		observeOnWire(packetFrom(QStringLiteral("peer-frozen"), 4294967295u, 126.0));
		QCOMPARE(sessionTempoNumber(state()), 126.0);

		observeOnWire(packetFrom(QStringLiteral("peer-frozen"), 4294967295u, 150.0));
		QCOMPARE(sessionTempoNumber(state()), 126.0);
		QCOMPARE(revisionNumber(state()), 4294967295.0);
		QCOMPARE(state().value(QStringLiteral("session_revision_owner")).toString(),
			QStringLiteral("peer-frozen"));
		QCOMPARE(engineTempo(), 126);
		setEnabledForTest(false);
	}

	/*! Receiver side: a later declaration whose owner sorts BELOW the one it has
	 *  adopted is not newer, so the receiver keeps the tempo it holds.
	 */
	void aDeclarationBelowTheAdoptedOwnerAtTheTopIsIgnored()
	{
		setEnabledForTest(false);
		setEnabledForTest(true);
		LinkSyncEngine* sync = LinkSyncEngine::instance();
		const RevisionRestore restore(LinkSyncEngineTestAccess::revision(*sync));
		const QString adoptedOwner = ownerAboveOwn();
		observeOnWire(packetFrom(QStringLiteral("peer-higher"), 4294967295u, 126.0, adoptedOwner));
		QCOMPARE(sessionTempoNumber(state()), 126.0);

		observeOnWire(packetFrom(QStringLiteral("peer-lower"), 4294967295u, 150.0,
			QStringLiteral("aaa-owner")));
		QCOMPARE(sessionTempoNumber(state()), 126.0);
		QCOMPARE(state().value(QStringLiteral("session_revision_owner")).toString(), adoptedOwner);
		QCOMPARE(engineTempo(), 126);
		setEnabledForTest(false);
	}
};

QTEST_GUILESS_MAIN(LinkRevisionRangeTest)
#include "LinkRevisionRangeTest.moc"
