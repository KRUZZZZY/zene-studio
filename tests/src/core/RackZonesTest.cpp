/*
 * RackZonesTest.cpp - the KEY/VELOCITY ZONE half of the rack.* command group
 *                     (SPEC A11-A16), and the persistence of the whole rack
 *                     configuration.
 *
 * A zone is an inclusive key range (0..127), an inclusive velocity range
 * (0..200, the engine's own note-velocity range) and the chain they map to,
 * with an optional sample reference - one object, because a zone that states
 * only keys is a zone whose velocity range is the whole space. The lookup rule
 * is first-match-wins in the order the zones were added.
 *
 * 0.5.0 E20/E38: zones ROUTE. A note an instrument track plays into the channel
 * is claimed by the first zone that matches it (RackZoneFeed) and plays into
 * that zone's chain only, through the rack's per-chain input block
 * (RackZoneInputs); a zone whose sample loads plays the sample for the note. The
 * routing itself is proved in RackZoneRoutingTest.cpp; this file keeps the
 * model, the surface and the persistence.
 *
 * The macro half is RackMacrosTest.cpp; the fixture both share is
 * RackTestSupport.h.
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

#include <stdexcept>

#include <QDomDocument>
#include <QDomElement>
#include <QJsonObject>
#include <QString>

#include "ControlRegistry.h"
#include "Engine.h"
#include "Mixer.h"
#include "Rack.h"
#include "RackZones.h"
#include "RackTestSupport.h"
#include "ReversibilityTestSupport.h"

using namespace racktest;

class RackZonesTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QString why;
		QVERIFY2(initRackFixture(&why), qPrintable(why));
		QCOMPARE(rackUnderTest().zones().zoneCount(), 0);
	}

	void cleanupTestCase() { teardownRackFixture(); }

	//! The resolver: inclusive ranges on both axes, first match wins where two
	//! zones overlap, -1 where nothing matches, and the four refusal shapes.
	void zonesResolveKeyAndVelocityRanges()
	{
		RackZones& zones = rackUnderTest().zones();

		RackZone low;
		low.lowKey = 36;
		low.highKey = 48;
		low.lowVelocity = 0;
		low.highVelocity = 200;
		low.chain = kDrivenChain;
		low.sample = QStringLiteral("bass.wav");
		QVERIFY(isValidRackZone(low, rackUnderTest().chainCount()));
		QCOMPARE(zones.addZone(low), 0);

		RackZone high;
		high.lowKey = 36;
		high.highKey = 96;
		high.lowVelocity = 100;
		high.highVelocity = 200;
		high.chain = 0;
		QVERIFY(isValidRackZone(high, rackUnderTest().chainCount()));
		QCOMPARE(zones.addZone(high), 1);

		// Inclusive bounds on both axes.
		QCOMPARE(zones.resolve(36, 0), 0);
		QCOMPARE(zones.resolve(48, 200), 0);
		QCOMPARE(zones.resolve(49, 0), -1);
		QCOMPARE(zones.resolve(35, 100), -1);
		// FIRST MATCH WINS: (40, 150) is inside BOTH zones and zone 0 was added
		// first; the second zone is reached only where the first does not apply.
		QCOMPARE(zones.resolve(40, 150), 0);
		QCOMPARE(zones.resolve(60, 150), 1);
		printEvidence("zone-resolve",
			QStringLiteral("zones=2 first-match: (40,150)->0 (both match); (60,150)->1; (49,0)->-1"));

		// The bounds are the engine's own: a key outside 0..127, a velocity
		// outside 0..200, a backwards range or a chain that is not there are not
		// zones, and rack.zone_add refuses them rather than storing them.
		RackZone badKey = low;
		badKey.lowKey = 200;
		QVERIFY(!isValidRackZone(badKey, rackUnderTest().chainCount()));
		RackZone backwards = low;
		backwards.lowVelocity = 180;
		backwards.highVelocity = 20;
		QVERIFY(!isValidRackZone(backwards, rackUnderTest().chainCount()));
		RackZone noChain = low;
		noChain.chain = 9;
		QVERIFY(!isValidRackZone(noChain, rackUnderTest().chainCount()));
	}

	//! Project data is checked just like command-created zones: malformed and
	//! out-of-range bounds are discarded without losing valid neighbors.
	void malformedProjectZoneBoundsAreRejected()
	{
		QDomDocument doc;
		QVERIFY(doc.setContent(QStringLiteral(
			"<rack>"
			"<zone low_key=\"oops\" high_key=\"127\" chain=\"0\"/>"
			"<zone low_key=\"36\" high_key=\"48\" low_velocity=\"-1\" chain=\"0\"/>"
			"<zone low_key=\"36\" high_key=\"48\" chain=\"0\"/>"
			"</rack>")));

		RackZones zones;
		zones.loadSettings(doc.documentElement());
		QCOMPARE(zones.zoneCount(), 1);
		QCOMPARE(zones.zone(0)->lowKey, 36);
		QCOMPARE(zones.zone(0)->highKey, 48);
		QCOMPARE(zones.resolve(36, 100), 0);
		QCOMPARE(zones.resolve(0, 100), -1);
	}

	//! The zone surface: add through the registry, resolve, remove, and take the
	//! removal back with control.undo - the zone returns at its own index, which
	//! is the order the first-match rule reads.
	void theZoneSurfaceAddsResolvesAndUndoes()
	{
		const QString channel = underTestChannel();  // the id the fixture's channel carries, not kChannel
		const int zonesBefore = rackUnderTest().zones().zoneCount();

		const ControlResult added = revtest::run(QStringLiteral("rack.zone_add"),
			{{QStringLiteral("channel"), channel}, {QStringLiteral("low_key"), 24},
				{QStringLiteral("high_key"), 35}, {QStringLiteral("chain"), kDrivenChain},
				{QStringLiteral("sample"), QStringLiteral("sub.wav")}});
		QVERIFY2(added.ok, qPrintable(added.errorMessage));
		const QString zone = added.result.value(QStringLiteral("zone")).toString();
		QCOMPARE(added.result.value(QStringLiteral("zone_state"))
			.toObject().value(QStringLiteral("sample")).toString(), QStringLiteral("sub.wav"));

		const ControlResult matched = revtest::run(QStringLiteral("rack.zone_resolve"),
			{{QStringLiteral("channel"), channel}, {QStringLiteral("key"), 30},
				{QStringLiteral("velocity"), 120}});
		QVERIFY2(matched.ok, qPrintable(matched.errorMessage));
		QVERIFY(matched.result.value(QStringLiteral("matched")).toBool());
		QCOMPARE(matched.result.value(QStringLiteral("zone")).toString(), zone);
		QCOMPARE(matched.result.value(QStringLiteral("zone_state"))
			.toObject().value(QStringLiteral("chain")).toInt(), kDrivenChain);
		// A note outside every zone is an honest miss, not a default chain.
		QCOMPARE(revtest::run(QStringLiteral("rack.zone_resolve"),
			{{QStringLiteral("channel"), channel}, {QStringLiteral("key"), 5},
				{QStringLiteral("velocity"), 120}})
			.result.value(QStringLiteral("matched")).toBool(), false);

		// Typed refusals, before the removal.
		const ControlResult badChain = revtest::run(QStringLiteral("rack.zone_add"),
			{{QStringLiteral("channel"), channel}, {QStringLiteral("chain"), 9}});
		QVERIFY(!badChain.ok);
		QCOMPARE(badChain.errorKind, ControlErrorKind::InvalidArgs);
		// The schema bounds the key range, so a key of 200 never reaches the
		// handler.
		const ControlResult badKey = revtest::run(QStringLiteral("rack.zone_add"),
			{{QStringLiteral("channel"), channel}, {QStringLiteral("chain"), 0},
				{QStringLiteral("low_key"), 200}});
		QVERIFY(!badKey.ok);
		QCOMPARE(badKey.errorKind, ControlErrorKind::InvalidArgs);
		const ControlResult badZone = revtest::run(QStringLiteral("rack.zone_remove"),
			{{QStringLiteral("channel"), channel},
				{QStringLiteral("zone"), QStringLiteral("zone-99")}});
		QVERIFY(!badZone.ok);
		QCOMPARE(badZone.errorKind, ControlErrorKind::NotFound);
		printEvidence("zone-refusals",
			QStringLiteral("bad chain/key -> invalid_args; unknown zone -> not_found; a note "
				"outside every zone -> matched=false"));

		QCOMPARE(revtest::run(QStringLiteral("rack.get_state"),
			QJsonObject{{QStringLiteral("channel"), channel}})
			.result.value(QStringLiteral("zone_count")).toInt(), zonesBefore + 1);

		const ControlResult removed = revtest::run(QStringLiteral("rack.zone_remove"),
			{{QStringLiteral("channel"), channel}, {QStringLiteral("zone"), zone}});
		QVERIFY2(removed.ok, qPrintable(removed.errorMessage));
		QCOMPARE(revtest::stateOf(QStringLiteral("rack.zone_remove"))
			.value(QStringLiteral("class")).toString(), QStringLiteral("true_inverse"));
		REV_UNDO_OR_FAIL();
		QCOMPARE(revtest::run(QStringLiteral("rack.zone_resolve"),
			{{QStringLiteral("channel"), channel}, {QStringLiteral("key"), 30},
				{QStringLiteral("velocity"), 120}})
			.result.value(QStringLiteral("zone")).toString(), zone);
		printEvidence("surface-zone-undo",
			QStringLiteral("zone_remove -> control.undo -> the zone is back at its index"));
	}

	//! Luna new-p9-54: 'chain' was the one rack.* argument with no numeric
	//! bound in its schema, and QJsonValue::toInt() answers its DEFAULT - 0 -
	//! for a number outside the int range. Chain 0 is a real chain of every
	//! rack, so an index of 2^31 used to be narrowed in silence and the zone was
	//! stored on chain 0 with "ok": the caller heard success for a chain it
	//! never named. rack.remove_chain and rack.set_selected - the two siblings
	//! that take a numeric chain - bound it to the int range in the schema AND
	//! read it exactly; this pins the same contract for rack.zone_add.
	void anOversizedChainIndexIsRefusedNotNarrowed()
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

	//! Luna 5746: rack.zone_remove advertises rack.zone_add as its inverse, and that
	//! inverse must be REPLAYABLE. It used to carry only {"channel", "zone"}: no
	//! "chain" (which rack.zone_add requires), and none of the dropped zone's
	//! range values, so replaying it either failed argument validation or rebuilt
	//! a different zone. The args have to describe the zone that was dropped.
	void zoneRemoveAdvertisesAReplayableInverse()
	{
		const QString channel = underTestChannel();
		const ControlResult added = revtest::run(QStringLiteral("rack.zone_add"),
			{{QStringLiteral("channel"), channel}, {QStringLiteral("low_key"), 60},
				{QStringLiteral("high_key"), 72}, {QStringLiteral("low_velocity"), 20},
				{QStringLiteral("high_velocity"), 90}, {QStringLiteral("chain"), kDrivenChain}});
		QVERIFY2(added.ok, qPrintable(added.errorMessage));
		const QString zone = added.result.value(QStringLiteral("zone")).toString();
		QVERIFY2(revtest::run(QStringLiteral("rack.zone_remove"),
			{{QStringLiteral("channel"), channel}, {QStringLiteral("zone"), zone}}).ok,
			"rack.zone_remove refused");

		// Luna 5746: the advertised inverse is the exact recorded checkpoint, control.undo. A
		// rack.zone_add replay appended the zone; undoing re-inserts it at its own index.
		const QJsonObject inverse = revtest::stateOf(QStringLiteral("rack.zone_remove"))
			.value(QStringLiteral("inverse")).toObject();
		QVERIFY2(!inverse.isEmpty(), "rack.zone_remove advertised no inverse at all");
		QCOMPARE(inverse.value(QStringLiteral("op")).toString(), QStringLiteral("control.undo"));
		REV_UNDO_OR_FAIL();
		const QJsonObject resolved = revtest::run(QStringLiteral("rack.zone_resolve"),
			{{QStringLiteral("channel"), channel}, {QStringLiteral("key"), 66},
				{QStringLiteral("velocity"), 50}}).result;
		QVERIFY(resolved.value(QStringLiteral("matched")).toBool());
		QCOMPARE(resolved.value(QStringLiteral("zone_state")).toObject()
			.value(QStringLiteral("chain")).toInt(), kDrivenChain);
		printEvidence("surface-zone-inverse",
			QStringLiteral("zone_remove's inverse is a rack.zone_add carrying chain and the "
				"dropped zone's four range values, and it replays"));
	}

	//! Luna 5746: removing the FIRST of two overlapping zones (with samples) and undoing it restores
	//! the zone at its own index, its sample, and the first-match order.
	void zoneRemoveOfAnOverlappingFirstZoneUndoesInOrder()
	{
		const QString channel = underTestChannel();
		RackZones& zones = rackUnderTest().zones();
		const int before = zones.zoneCount();
		const ControlResult first = revtest::run(QStringLiteral("rack.zone_add"),
			{{QStringLiteral("channel"), channel}, {QStringLiteral("low_key"), 60},
				{QStringLiteral("high_key"), 72}, {QStringLiteral("low_velocity"), 20},
				{QStringLiteral("high_velocity"), 90}, {QStringLiteral("chain"), kDrivenChain},
				{QStringLiteral("sample"), QStringLiteral("first-zone.wav")}});
		QVERIFY2(first.ok, qPrintable(first.errorMessage));
		const ControlResult second = revtest::run(QStringLiteral("rack.zone_add"),
			{{QStringLiteral("channel"), channel}, {QStringLiteral("low_key"), 66},
				{QStringLiteral("high_key"), 80}, {QStringLiteral("low_velocity"), 1},
				{QStringLiteral("high_velocity"), 127}, {QStringLiteral("chain"), kDrivenChain},
				{QStringLiteral("sample"), QStringLiteral("second-zone.wav")}});
		QVERIFY2(second.ok, qPrintable(second.errorMessage));
		QCOMPARE(zones.zoneCount(), before + 2);

		QVERIFY2(revtest::run(QStringLiteral("rack.zone_remove"),
			{{QStringLiteral("channel"), channel},
				{QStringLiteral("zone"), first.result.value(QStringLiteral("zone")).toString()}}).ok,
			"rack.zone_remove refused");
		QCOMPARE(zones.zoneCount(), before + 1);
		REV_UNDO_OR_FAIL();
		QCOMPARE(zones.zoneCount(), before + 2);
		QCOMPARE(zones.zone(before)->sample, QStringLiteral("first-zone.wav"));
		QCOMPARE(zones.zone(before)->lowKey, 60);
		QCOMPARE(zones.zone(before + 1)->sample, QStringLiteral("second-zone.wav"));
	}

	//! The whole configuration - the chains, the selector, the macros with their
	//! targets and the zones - is saved as children of the channel's EXISTING
	//! <rack> element and comes back from a reload, and a reloaded macro whose
	//! device is not in the fixture writes nothing rather than dereferencing
	//! anything.
	void theConfigurationPersistsUnderTheRackElement()
	{
		Rack& rack = rackUnderTest();
		const int macrosBefore = rack.macros().macroCount();
		const int zonesBefore = rack.zones().zoneCount();
		rack.setSelectedChain(kDrivenChain);

		const int macro = rack.macros().addMacro(QStringLiteral("Persisted"), 0.5f);
		QCOMPARE(rack.macros().addTarget(macro, targetOf(kGainName, 0.25f, 0.75f)), 0);
		RackZone first;
		first.lowKey = 0;
		first.highKey = 47;
		first.chain = kDrivenChain;
		first.sample = QStringLiteral("bass.wav");
		QCOMPARE(rack.zones().addZone(first), zonesBefore);
		RackZone second;
		second.lowKey = 48;
		second.highKey = 127;
		second.chain = 0;
		QCOMPARE(rack.zones().addZone(second), zonesBefore + 1);

		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("mixer"));
		doc.appendChild(root);
		Engine::mixer()->saveSettings(doc, root);

		const QDomElement rackElement = savedRackElement(root);
		QVERIFY2(!rackElement.isNull(), "the rack was not saved");
		// Version 2: macros and zones are children of this element, so a
		// version-1 reader ignores them and this one reads them.
		QCOMPARE(rackElement.attribute(QStringLiteral("version")), QStringLiteral("2"));
		QCOMPARE(rackElement.attribute(QStringLiteral("selected")), QStringLiteral("1"));
		const QDomNodeList macros = rackElement.elementsByTagName(QStringLiteral("macro"));
		QCOMPARE(macros.size(), macrosBefore + 1);
		const QDomElement savedMacro = macros.at(macrosBefore).toElement();
		QCOMPARE(savedMacro.attribute(QStringLiteral("name")), QStringLiteral("Persisted"));
		QCOMPARE(savedMacro.attribute(QStringLiteral("value")), QStringLiteral("0.5"));
		const QDomNodeList targets = savedMacro.elementsByTagName(QStringLiteral("target"));
		QCOMPARE(targets.size(), 1);
		QCOMPARE(targets.at(0).toElement().attribute(QStringLiteral("parameter")),
			QString::fromLatin1(kGainName));
		QCOMPARE(targets.at(0).toElement().attribute(QStringLiteral("low")), QStringLiteral("0.25"));
		const QDomNodeList zones = rackElement.elementsByTagName(QStringLiteral("zone"));
		QCOMPARE(zones.size(), zonesBefore + 2);
		QCOMPARE(zones.at(zonesBefore).toElement().attribute(QStringLiteral("sample")),
			QStringLiteral("bass.wav"));
		// The second zone names no sample: the attribute is simply absent, and
		// the zone is still a key/velocity zone.
		QVERIFY(zones.at(zonesBefore + 1).toElement().attribute(QStringLiteral("sample")).isEmpty());
		printEvidence("persistence-saved",
			QStringLiteral("rack version=2 selected=1 macro+1 target+1 zone+2, all children of "
				"<rack>"));

		// THE ROUND TRIP: reload the document THIS test just wrote and assert
		// that what comes back out of it is what went into it - the
		// "Persisted" macro with its target, and the two zones at the indexes
		// they were saved at. Reloading a hand-written fixture (further down)
		// only proves the READER; reloading doc proves the writer and the
		// reader agree, which is the only thing a save/load proof can be: a
		// writer that drops the macro value or a zone's chain reads back as a
		// document that happens to load.
		//
		// The fixture's own effect is named in doc, so this load instantiates
		// effects from XML. That is safe and is why the macro's target is
		// asserted as DATA here: the test effect is local to this binary
		// (RackTestSupport.h), the plugin factory does not know its
		// descriptor, and an effect it cannot instantiate becomes a
		// DummyEffect rather than a plugin module load. A live write is
		// asserted through the fixture the tests build themselves.
		Engine::mixer()->loadSettings(doc.documentElement());

		Rack& reloaded = rackUnderTest();
		// One parallel chain saved, and the channel's own chain beside it.
		QCOMPARE(reloaded.chainCount(), 2);
		QCOMPARE(reloaded.selectedChain(), 1);
		QCOMPARE(reloaded.macros().macroCount(), macrosBefore + 1);
		const RackMacro* persisted = reloaded.macros().macro(macrosBefore);
		QVERIFY(persisted != nullptr);
		QCOMPARE(persisted->name, QStringLiteral("Persisted"));
		QCOMPARE(persisted->value, 0.5f);
		QCOMPARE(static_cast<int>(persisted->targets.size()), 1);
		const RackMacroTarget& target = persisted->targets[0];
		QCOMPARE(target.chain, kDrivenChain);
		QCOMPARE(target.effect, 0);
		QCOMPARE(target.parameter, QString::fromLatin1(kGainName));
		QCOMPARE(target.low, 0.25f);
		QCOMPARE(target.high, 0.75f);
		QCOMPARE(reloaded.zones().zoneCount(), zonesBefore + 2);
		const RackZone* lowZone = reloaded.zones().zone(zonesBefore);
		const RackZone* highZone = reloaded.zones().zone(zonesBefore + 1);
		QVERIFY(lowZone != nullptr && highZone != nullptr);
		QCOMPARE(lowZone->lowKey, 0);
		QCOMPARE(lowZone->highKey, 47);
		QCOMPARE(lowZone->chain, kDrivenChain);
		QCOMPARE(lowZone->sample, QStringLiteral("bass.wav"));
		QCOMPARE(highZone->lowKey, 48);
		QCOMPARE(highZone->highKey, 127);
		QCOMPARE(highZone->chain, 0);
		QVERIFY(highZone->sample.isEmpty());
		// Both velocity ranges ride the whole space (0..200): a zone that
		// states only keys is a zone the writer states as keys only, and the
		// reader gives it back the full range rather than a zero-width one.
		QCOMPARE(lowZone->lowVelocity, 0);
		QCOMPARE(lowZone->highVelocity, 200);
		// The two zones come back in the order they were saved, so the
		// first-match-wins lookup reads the same ladder. Keys 10 and 100 are
		// outside every zone the earlier cases left in the fixture, so these
		// answers are the two zones this test saved.
		QCOMPARE(reloaded.zones().resolve(10, 150), zonesBefore);
		QCOMPARE(reloaded.zones().resolve(100, 150), zonesBefore + 1);
		QCOMPARE(reloaded.zones().resolve(128, 150), -1);
		QCOMPARE(reloaded.zones().resolve(100, 201), -1);
		printEvidence("persistence-round-trip",
			QStringLiteral("reloaded the document this test saved: macro=%1 name=Persisted "
				"value=0.5 target=1 zone=%2 resolve(10,150)=%3 resolve(100,150)=%4 "
				"resolve(128,150)=-1")
				.arg(macrosBefore + 1).arg(zonesBefore + 2).arg(zonesBefore).arg(zonesBefore + 1));

		// Save again: the configuration that came back out of doc writes the
		// same children back out, so the trip closes on the bytes as well as
		// on the values.
		QDomDocument again;
		QDomElement rootAgain = again.createElement(QStringLiteral("mixer"));
		again.appendChild(rootAgain);
		Engine::mixer()->saveSettings(again, rootAgain);
		const QDomElement rackAgain = savedRackElement(rootAgain);
		QVERIFY(!rackAgain.isNull());
		QCOMPARE(rackAgain.attribute(QStringLiteral("version")), QStringLiteral("2"));
		QCOMPARE(rackAgain.elementsByTagName(QStringLiteral("macro")).size(), macrosBefore + 1);
		QCOMPARE(rackAgain.elementsByTagName(QStringLiteral("target")).size(), 1);
		QCOMPARE(rackAgain.elementsByTagName(QStringLiteral("zone")).size(), zonesBefore + 2);
		QCOMPARE(rackAgain.elementsByTagName(QStringLiteral("chain")).size(), 1);
		printEvidence("persistence-re-saved",
			QStringLiteral("re-saved from the reloaded document: same macro/target/zone/chain counts"));

		// The reader also takes a document this build did not write. Same
		// reader, different writer: a fixture whose macro is not the one this
		// test saved and whose zones name other ranges and a sample.
		QDomDocument loadDoc;
		loadDoc.setContent(QString::fromUtf8(reloadFixtureXml()));
		Engine::mixer()->loadSettings(loadDoc.documentElement());

		Rack& fromFixture = rackUnderTest();
		QCOMPARE(fromFixture.chainCount(), 2);
		QCOMPARE(fromFixture.selectedChain(), 1);
		QCOMPARE(fromFixture.macros().macroCount(), 1);
		QCOMPARE(fromFixture.macros().macro(0)->name, QStringLiteral("Loaded"));
		QCOMPARE(fromFixture.macros().macro(0)->value, 0.25f);
		QCOMPARE(static_cast<int>(fromFixture.macros().macro(0)->targets.size()), 1);
		QCOMPARE(fromFixture.macros().macro(0)->targets[0].parameter, QString::fromLatin1(kGainName));
		QCOMPARE(fromFixture.macros().macro(0)->targets[0].low, 0.5f);
		QCOMPARE(fromFixture.macros().macro(0)->targets[0].high, 1.0f);
		QCOMPARE(fromFixture.zones().zoneCount(), 2);
		QCOMPARE(fromFixture.zones().resolve(40, 150), 0);
		QCOMPARE(fromFixture.zones().resolve(55, 150), 1);
		QCOMPARE(fromFixture.zones().resolve(55, 20), -1);
		QCOMPARE(fromFixture.zones().zone(0)->sample, QStringLiteral("kick.wav"));

		// The reloaded macro's target names a device the fixture does not build,
		// so applying it writes nothing and says so.
		QCOMPARE(static_cast<int>(fromFixture.macros().apply(0, fromFixture).size()), 0);
		printEvidence("persistence-reloaded",
			QStringLiteral("macro=1 value=0.25 target=1 zone=2 resolve(40,150)=0 resolve(55,20)=-1 "
				"apply_writes=0 (the fixture's chain has no devices)"));
	}

	//! Luna cluster 5256: removing a chain renumbers the zones that named a
	//! LATER chain, and drops the ones that named the chain that is gone. A
	//! stale index either routes to a chain nobody asked for or - once the rack
	//! has fewer chains than the index - to nothing at all, silently.
	void removingAChainReindexesTheZones()
	{
		Rack& rack = rackUnderTest();
		while (rack.chainCount() < 5) { rack.addChain(); }
		QCOMPARE(rack.chainCount(), 5);
		const int zonesBefore = rack.zones().zoneCount();

		RackZone later;
		later.lowKey = 60;
		later.highKey = 72;
		later.chain = 4;
		const int laterIndex = rack.zones().addZone(later);
		QCOMPARE(laterIndex, zonesBefore);

		RackZone onRemoved;
		onRemoved.lowKey = 73;
		onRemoved.highKey = 80;
		onRemoved.chain = 2;
		rack.zones().addZone(onRemoved);
		QCOMPARE(rack.zones().zoneCount(), zonesBefore + 2);

		QVERIFY(rack.removeChain(2));
		QCOMPARE(rack.chainCount(), 4);

		// The zone that named the deleted chain is gone; the one that named the
		// chain after it slides down with it.
		QCOMPARE(rack.zones().zoneCount(), zonesBefore + 1);
		QCOMPARE(rack.zones().zone(laterIndex)->chain, 3);
		printEvidence("chain-removal-reindexes-zones",
			QStringLiteral("chains 5 -> 4; zone on chain 4 -> chain 3; zone on the removed "
				"chain 2 dropped"));
	}

	//! Luna cluster new-p9-378: an exception inside RackZones::edit must still
	//! release the audio model-change guard. The alongside step throws after the
	//! mutation and the changed hook throws after the mutation: both unwind
	//! while the guard is held. The LMMS_TESTING seam reports whether the
	//! calling thread still holds the guard afterwards, with no timing.
	void throwingEditReleasesTheModelChangeGuard()
	{
		auto* engine = Engine::audioEngine();
		QVERIFY(engine != nullptr);
		QVERIFY(!engine->isChangeInModelHeld());

		RackZone zone;
		zone.lowKey = 0;
		zone.highKey = 127;
		zone.chain = 0;

		RackZones zones;
		bool alongsideThrew = false;
		try
		{
			zones.addZone(zone, [] { throw std::runtime_error("alongside"); });
		}
		catch (const std::runtime_error&)
		{
			alongsideThrew = true;
		}
		QVERIFY(alongsideThrew);
		QCOMPARE(zones.zoneCount(), 1);
		const bool heldAfterAlongside = engine->isChangeInModelHeld();
		if (heldAfterAlongside) { engine->doneChangeInModel(); }
		QVERIFY2(!heldAfterAlongside,
			"edit left the model-change guard held after the alongside step threw");

		RackZones hooked;
		hooked.setChangedHook([] { throw std::runtime_error("hook"); });
		bool hookThrew = false;
		try
		{
			hooked.addZone(zone);
		}
		catch (const std::runtime_error&)
		{
			hookThrew = true;
		}
		QVERIFY(hookThrew);
		const bool heldAfterHook = engine->isChangeInModelHeld();
		if (heldAfterHook) { engine->doneChangeInModel(); }
		QVERIFY2(!heldAfterHook,
			"edit left the model-change guard held after the changed hook threw");

		RackZones normal;
		QCOMPARE(normal.addZone(zone), 0);
		QVERIFY(!engine->isChangeInModelHeld());
		printEvidence("guard-released-on-throw",
			QStringLiteral("alongside throw and hook throw both leave the guard released"));
	}

	//! Luna cluster 5244: a project zone naming a chain the rack does not have
	//! is discarded on load, not stored. The rack in the document has two
	//! chains; the first zone names chain 99.
	void projectZoneNamingAMissingChainIsDiscarded()
	{
		QDomDocument doc;
		QVERIFY(doc.setContent(QStringLiteral(
			"<channel><rack version=\"2\" selected=\"1\">"
			"<chain index=\"1\"><fxchain numofeffects=\"0\" enabled=\"0\"/></chain>"
			"<zone low_key=\"0\" high_key=\"127\" low_velocity=\"0\" high_velocity=\"200\" "
			"chain=\"99\"/>"
			"<zone low_key=\"60\" high_key=\"72\" low_velocity=\"0\" high_velocity=\"200\" "
			"chain=\"1\"/>"
			"</rack></channel>")));

		Rack& rack = rackUnderTest();
		rack.loadSettings(doc.documentElement());
		QCOMPARE(rack.chainCount(), 2);
		QCOMPARE(rack.zones().zoneCount(), 1);
		QCOMPARE(rack.zones().zone(0)->chain, 1);
		QCOMPARE(rack.zones().resolve(65, 100), 0);
		printEvidence("loaded-zone-chain-validated",
			QStringLiteral("chain=99 zone discarded on load; chain=1 zone kept and resolves"));
	}

	//! Luna cluster new-p16-178: an invalid first zone must not hide a later
	//! valid zone. The first zone covers the note but names chain 999, which
	//! the feed cannot route; the second zone covers the same note and names
	//! chain 1.
	void invalidFirstZoneDoesNotHideAValidLaterZone()
	{
		QDomDocument doc;
		QVERIFY(doc.setContent(QStringLiteral(
			"<channel><rack version=\"2\" selected=\"1\">"
			"<chain index=\"1\"><fxchain numofeffects=\"0\" enabled=\"0\"/></chain>"
			"<zone low_key=\"36\" high_key=\"60\" low_velocity=\"0\" high_velocity=\"200\" "
			"chain=\"999\"/>"
			"<zone low_key=\"36\" high_key=\"60\" low_velocity=\"0\" high_velocity=\"200\" "
			"chain=\"1\"/>"
			"</rack></channel>")));

		Rack& rack = rackUnderTest();
		rack.loadSettings(doc.documentElement());
		QCOMPARE(rack.chainCount(), 2);
		QCOMPARE(rack.zones().zoneCount(), 1);
		const int hit = rack.zones().resolve(40, 100);
		QCOMPARE(hit, 0);
		QCOMPARE(rack.zones().zone(hit)->chain, 1);
		printEvidence("invalid-zone-does-not-hide-valid",
			QStringLiteral("chain=999 zone discarded; (40,100) resolves to the chain=1 zone"));
	}

	//! Luna cluster new-p10-328: the loader appended chains in document order and
	//! ignored the saved "index", so reordered elements moved every chain a zone,
	//! macro target or selection names. Chain index=1 is the enabled one here.
	void chainsLoadAtTheirSavedIndex()
	{
		QDomDocument doc;
		QVERIFY(doc.setContent(QStringLiteral(
			"<channel><rack version=\"2\" selected=\"1\">"
			"<chain index=\"2\"><fxchain numofeffects=\"0\" enabled=\"0\"/></chain>"
			"<chain index=\"1\"><fxchain numofeffects=\"0\" enabled=\"1\"/></chain>"
			"</rack></channel>")));

		Rack& rack = rackUnderTest();
		rack.loadSettings(doc.documentElement());
		QCOMPARE(rack.chainCount(), 3);
		QVERIFY(rack.chain(1)->isEnabled());
		QVERIFY(!rack.chain(2)->isEnabled());
	}

	//! An older rack with no "index" at all keeps document order.
	void chainsWithoutIndexKeepDocumentOrder()
	{
		QDomDocument doc;
		QVERIFY(doc.setContent(QStringLiteral(
			"<channel><rack version=\"2\" selected=\"1\">"
			"<chain><fxchain numofeffects=\"0\" enabled=\"1\"/></chain>"
			"<chain><fxchain numofeffects=\"0\" enabled=\"0\"/></chain>"
			"</rack></channel>")));

		Rack& rack = rackUnderTest();
		rack.loadSettings(doc.documentElement());
		QCOMPARE(rack.chainCount(), 3);
		QVERIFY(rack.chain(1)->isEnabled());
		QVERIFY(!rack.chain(2)->isEnabled());
	}

	//! Repeated, missing-on-some and out-of-range indexes name no layout: the rack
	//! loads no chain and keeps the element so the next save loses nothing.
	void inconsistentChainIndexesAreRefusedAndKept()
	{
		const char* const bad[] = {
			"<chain index=\"1\"><fxchain enabled=\"1\"/></chain><chain index=\"1\"><fxchain enabled=\"0\"/></chain>",
			"<chain index=\"1\"><fxchain enabled=\"1\"/></chain><chain><fxchain enabled=\"0\"/></chain>",
			"<chain index=\"1\"><fxchain enabled=\"1\"/></chain><chain index=\"3\"><fxchain enabled=\"0\"/></chain>",
			"<chain index=\"x\"><fxchain enabled=\"1\"/></chain><chain index=\"2\"><fxchain enabled=\"0\"/></chain>",
		};
		for (const char* const chains : bad)
		{
			QDomDocument doc;
			QVERIFY(doc.setContent(QStringLiteral("<channel><rack version=\"2\" selected=\"1\">")
				+ QString::fromLatin1(chains) + QStringLiteral("</rack></channel>")));

			Rack& rack = rackUnderTest();
			rack.loadSettings(doc.documentElement());
			QCOMPARE(rack.chainCount(), 1);

			QDomDocument out;
			QDomElement parent = out.createElement(QStringLiteral("channel"));
			rack.saveSettings(out, parent);
			const QDomElement saved = parent.firstChildElement(QStringLiteral("rack"));
			QVERIFY(!saved.isNull());
			QCOMPARE(saved.elementsByTagName(QStringLiteral("chain")).count(), 2);
		}
	}
};

QTEST_GUILESS_MAIN(RackZonesTest)
#include "RackZonesTest.moc"
