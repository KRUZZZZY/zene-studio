/*
 * ControlLinkCommandsTestParts.h - Link command fixture method definitions
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation; either version 2 or any later version.
 */

void ControlLinkCommandsTest::aPacketWithoutAUsableBeatIsIgnored()
{
	const QByteArray ours = LinkSyncEngine::encodePacket(
		packetFrom(QStringLiteral("peer-beatless"), 9, 128.0));
	link::LinkPeerPacket decoded;
	QVERIFY2(!LinkSyncEngine::decodePacket(
		packetWith(ours, QStringLiteral("beat"), QJsonValue(QJsonValue::Undefined)), &decoded),
		"an announcement with no beat was read as beat zero");
	QVERIFY2(!LinkSyncEngine::decodePacket(
		packetWith(ours, QStringLiteral("beat"), QJsonValue(QJsonValue::Null)), &decoded),
		"an announcement with a null beat was read as beat zero");
	QVERIFY2(!LinkSyncEngine::decodePacket(
		packetWith(ours, QStringLiteral("beat"), QStringLiteral("7.5")), &decoded),
		"an announcement whose beat is a string was read as beat zero");
	QVERIFY2(!LinkSyncEngine::decodePacket(
		packetWith(ours, QStringLiteral("beat"), true), &decoded),
		"an announcement whose beat is a boolean was read as beat zero");
	// The same packet with a number in that field is read, so the refusal
	// is about the missing value and not about a codec that refuses all.
	QVERIFY(LinkSyncEngine::decodePacket(
		packetWith(ours, QStringLiteral("beat"), 7.5), &decoded));
	QCOMPARE(decoded.beat, 7.5);
}

void ControlLinkCommandsTest::longInstanceNameStillAnnouncesReadablePacket()
{
	LinkSyncEngine* engine = LinkSyncEngine::instance();
	const QString before = engine->instanceName();
	engine->setSessionTempo(120.0);   // a tempo every reader accepts
	const QString runaway(PeerReceiveBytes * 2, QLatin1Char('x'));
	engine->setInstanceName(runaway);
	const QByteArray payload = announcementFrom(engine);
	QVERIFY2(payload.size() <= PeerReceiveBytes,
		qPrintable(QStringLiteral("the announcement is %1 bytes, so a peer's %2-byte "
			"receive buffer truncates it into unparseable JSON")
			.arg(payload.size()).arg(PeerReceiveBytes)));
	QVERIFY2(!engine->instanceName().isEmpty(), "the label was dropped, not bounded");
	QCOMPARE(announcedName(engine), engine->instanceName());

	// The normal path, and reconfiguration: a name a person would write is
	// carried verbatim by the announcement and by link.get_state, and a
	// second one replaces it.
	engine->setInstanceName(QStringLiteral("Studio Mac#7"));
	QCOMPARE(announcedName(engine), QStringLiteral("Studio Mac#7"));
	QCOMPARE(state().value(QStringLiteral("instance")).toString(),
		QStringLiteral("Studio Mac#7"));
	engine->setInstanceName(QStringLiteral("Studio Mac#8"));
	QCOMPARE(announcedName(engine), QStringLiteral("Studio Mac#8"));
	engine->setInstanceName(before);
}
