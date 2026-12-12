/* RackZonesTest method definition, split to keep the fixture within the file-length ratchet.
 * Copyright (c) 2026 Zene Studio contributors; GPL-2.0-or-later.
 */

//! Luna new-p9-54: 'chain' was the one rack.* argument with no numeric
//! bound in its schema, and QJsonValue::toInt() answers its DEFAULT - 0 -
//! for a number outside the int range. Chain 0 is a real chain of every
//! rack, so an index of 2^31 used to be narrowed in silence and the zone was
//! stored on chain 0 with "ok": the caller heard success for a chain it
//! never named. rack.remove_chain and rack.set_selected - the two siblings
//! that take a numeric chain - bound it to the int range in the schema AND
//! read it exactly; this pins the same contract for rack.zone_add.
void RackZonesTest::anOversizedChainIndexIsRefusedNotNarrowed()
{
	const QString channel = underTestChannel();
	RackZones& zones = rackUnderTest().zones();
	const int before = zones.zoneCount();

	// Above the int range: narrowed, this is 0 - and this rack HAS chain 0,
	// so the narrowing alone made the add succeed on the wrong chain.
	const ControlResult above = revtest::run(QStringLiteral("rack.zone_add"),
		{{QStringLiteral("channel"), channel},
			{QStringLiteral("chain"), QJsonValue(2147483648.0)}});
	QVERIFY2(!above.ok, "chain 2147483648 was accepted instead of refused");
	QCOMPARE(above.errorKind, ControlErrorKind::InvalidArgs);
	QCOMPARE(zones.zoneCount(), before);

	// Below it, for the same reason: toInt() answers 0 on this end too.
	const ControlResult below = revtest::run(QStringLiteral("rack.zone_add"),
		{{QStringLiteral("channel"), channel},
			{QStringLiteral("chain"), QJsonValue(-2147483649.0)}});
	QVERIFY2(!below.ok, "chain -2147483649 was accepted instead of refused");
	QCOMPARE(below.errorKind, ControlErrorKind::InvalidArgs);
	QCOMPARE(zones.zoneCount(), before);

	// The largest index that IS an int is representable, so it is refused
	// for the honest reason - it is not a chain of this rack - rather than
	// narrowed into one that is.
	const ControlResult largest = revtest::run(QStringLiteral("rack.zone_add"),
		{{QStringLiteral("channel"), channel},
			{QStringLiteral("chain"), QJsonValue(2147483647.0)}});
	QVERIFY2(!largest.ok, "chain 2147483647 was accepted");
	QCOMPARE(largest.errorKind, ControlErrorKind::InvalidArgs);
	QCOMPARE(zones.zoneCount(), before);

	// The normal path is untouched: a real chain still takes the zone, on
	// the chain the caller named.
	const ControlResult added = revtest::run(QStringLiteral("rack.zone_add"),
		{{QStringLiteral("channel"), channel}, {QStringLiteral("low_key"), 24},
			{QStringLiteral("high_key"), 35}, {QStringLiteral("chain"), kDrivenChain}});
	QVERIFY2(added.ok, qPrintable(added.errorMessage));
	QCOMPARE(zones.zoneCount(), before + 1);
	QCOMPARE(added.result.value(QStringLiteral("zone_state"))
		.toObject().value(QStringLiteral("chain")).toInt(), kDrivenChain);
	// None of the three refusals recorded a step: this ONE undo takes back
	// the zone the valid add created, and nothing else.
	REV_UNDO_OR_FAIL();
	QCOMPARE(zones.zoneCount(), before);
	printEvidence("zone-oversized-chain",
		QStringLiteral("chain 2147483648, -2147483649 and 2147483647 -> invalid_args, no zone, "
			"no undo step; chain 1 still stores the zone it names"));
}
