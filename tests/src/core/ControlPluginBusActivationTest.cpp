/*
 * ControlPluginBusActivationTest.cpp - plugin.output_bus_route and plugin.output_buses_create_channels
 * put the bus ACTIVATION back, not only the route (cluster new-p8-90)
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

/*! Routing a bus the plug-in keeps off switches it on - and, for a VST3 host, every bus before it. The undo
 *  must hand the plug-in back the activation it had before, bus by bus, and not only remove the route. Driven
 *  through the command path (command, control.undo, control.redo, and the transaction's advertised inverse) on
 *  the in-tree test instrument (tests/src/plugins/BusesTestInstrument.cpp) in its SPARSE layout: Kick, Snare and
 *  Tail off, Aux ON - a hole, so the activation to restore is not "the last buses off". Each case reads the
 *  per-bus `active` and `channel` fields plugin.output_buses reports. */

#include <QtTest>

#include <QDomDocument>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>

#include "ControlInstrumentCommands.h"
#include "ControlMixerSupport.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentOutputBuses.h"
#include "InstrumentTrack.h"
#include "Mixer.h"
#include "PluginFactory.h"
#include "Song.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

QString newChannel()
{
	Mixer* mixer = Engine::mixer();
	return QStringLiteral("ch-%1").arg(mixer->mixerChannel(mixer->createChannel())->id());
}

//! The registry's most recent recorded transaction for @a command; empty when it recorded none.
QJsonObject lastTransaction(const QString& command)
{
	const QJsonArray records = ControlRegistry::instance()->transactions();
	for (int i = records.size() - 1; i >= 0; --i)
	{
		const QJsonObject record = records.at(i).toObject();
		if (record.value(QStringLiteral("command")).toString() == command) { return record; }
	}
	return {};
}

} // namespace

class ControlPluginBusActivationTest : public QObject
{
	Q_OBJECT

	QTemporaryDir m_cache;
	QString m_target;  //!< a track holding the test instrument

	Instrument* instrument()
	{
		ControlResult ignored;
		return control::resolveInstrumentTarget(m_target, &ignored)->instrument();
	}

	//! Puts the test instrument in its default or its sparse layout, with no route.
	void useLayout(bool sparse)
	{
		QDomDocument doc;
		QDomElement element = doc.createElement(QStringLiteral("busestestinstrument"));
		if (sparse) { element.setAttribute(QStringLiteral("layout"), QStringLiteral("sparse")); }
		instrument()->restoreState(element);
	}

	ControlResult listing() { return run(QStringLiteral("plugin.output_buses"), {{QStringLiteral("target"), m_target}}); }

	//! One character per bus as plugin.output_buses reports it: '+' active, '-' inactive. "+--+-" is Main on,
	//! Kick/Snare off, Aux on, Tail off.
	QString activation()
	{
		QString shape;
		for (const QJsonValue& bus : listing().result.value(QStringLiteral("buses")).toArray())
		{
			shape += bus.toObject().value(QStringLiteral("active")).toBool() ? QLatin1Char('+') : QLatin1Char('-');
		}
		return shape;
	}

	//! The bus indexes that have a route, as plugin.output_buses reports them: "" or e.g. "1,3".
	QString routed()
	{
		QStringList buses;
		const QJsonArray list = listing().result.value(QStringLiteral("buses")).toArray();
		for (int bus = 1; bus < list.size(); ++bus)
		{
			if (!list.at(bus).toObject().value(QStringLiteral("channel")).toString().isEmpty()) { buses << QString::number(bus); }
		}
		return buses.join(QLatin1Char(','));
	}

	QString channelOf(int bus)
	{
		return listing().result.value(QStringLiteral("buses")).toArray().at(bus).toObject()
			.value(QStringLiteral("channel")).toString();
	}

	ControlResult routeTo(int bus, const QString& channel)
	{
		return run(QStringLiteral("plugin.output_bus_route"), {{QStringLiteral("target"), m_target},
			{QStringLiteral("bus"), bus}, {QStringLiteral("channel"), channel}});
	}

	ControlResult createChannels()
	{
		return run(QStringLiteral("plugin.output_buses_create_channels"), {{QStringLiteral("target"), m_target}});
	}

	//! Replays the inverse the command's transaction advertises; the result of that replay.
	ControlResult replayInverse(const QString& command)
	{
		const QJsonObject inverse = lastTransaction(command).value(QStringLiteral("inverse")).toObject();
		const QString op = inverse.value(QStringLiteral("op")).toString();
		if (op.isEmpty()) { return ControlResult::failure(ControlErrorKind::NotFound, QStringLiteral("no inverse advertised")); }
		return run(op, inverse.value(QStringLiteral("args")).toObject());
	}

private slots:
	void initTestCase()
	{
		QVERIFY(m_cache.isValid());
		qputenv("LMMS_PLUGIN_DIR", QByteArrayLiteral(LMMS_BUSES_TEST_INSTRUMENT_DIR));
		qputenv("LMMS_PLUGIN_SCAN_CACHE", QFile::encodeName(m_cache.filePath(QStringLiteral("scan-cache.json"))));
		Engine::init(true);
		ControlRegistry::setReady(true);

		Song* song = Engine::getSong();
		auto* track = qobject_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		Instrument* loaded = track->loadInstrument(QStringLiteral("buses_test_instrument"));
		QVERIFY2(loaded != nullptr && loaded->outputBuses() != nullptr,
			qPrintable(PluginFactory::instance()->scanReport()));
		m_target = control::trackIdOf(track);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void cleanup() { useLayout(false); }

	//! Route bus 2 (Kick and Snare off, Aux on): the host switches 1 and 2 on, Aux stays. ONE undo puts exactly
	//! Kick and Snare back off with Aux still on, and the redo switches them on again.
	void routeUndoRedoRestoresTheSparseActivationBusByBus()
	{
		useLayout(true);
		QCOMPARE(activation(), QStringLiteral("+--+-"));
		const QString channel = newChannel();

		QVERIFY(routeTo(2, channel).ok);
		QCOMPARE(activation(), QStringLiteral("++++-"));
		QCOMPARE(channelOf(2), channel);

		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(activation(), QStringLiteral("+--+-"));
		QCOMPARE(routed(), QString());

		QVERIFY(run(QStringLiteral("control.redo")).ok);
		QCOMPARE(activation(), QStringLiteral("++++-"));
		QCOMPARE(channelOf(2), channel);

		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(activation(), QStringLiteral("+--+-"));
	}

	//! The transaction's advertised inverse is what an external client replays: it must restore the activation
	//! too, which is why it is control.undo (the recorded step) and not a route back to the old channel.
	void theAdvertisedInverseOfARouteRestoresTheActivation()
	{
		useLayout(true);
		QVERIFY(routeTo(4, newChannel()).ok);
		QCOMPARE(activation(), QStringLiteral("+++++"));

		const QJsonObject inverse = lastTransaction(QStringLiteral("plugin.output_bus_route"))
			.value(QStringLiteral("inverse")).toObject();
		QCOMPARE(inverse.value(QStringLiteral("op")).toString(), QStringLiteral("control.undo"));
		const ControlResult replayed = replayInverse(QStringLiteral("plugin.output_bus_route"));
		QVERIFY2(replayed.ok, qPrintable(replayed.errorMessage));
		QCOMPARE(activation(), QStringLiteral("+--+-"));
		QCOMPARE(routed(), QString());
	}

	//! A bus that was routed already keeps the activation the earlier route gave it: the undo of the second
	//! route only moves the route back, the undo of the first one switches the bus off.
	void reroutingAnActiveBusTouchesNoActivationAndTheFirstUndoSwitchesItOff()
	{
		useLayout(true);
		const QString first = newChannel();
		const QString second = newChannel();
		QVERIFY(routeTo(1, first).ok);
		QCOMPARE(activation(), QStringLiteral("++-+-"));
		QVERIFY(routeTo(1, second).ok);
		QCOMPARE(activation(), QStringLiteral("++-+-"));

		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(channelOf(1), first);
		QCOMPARE(activation(), QStringLiteral("++-+-"));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(routed(), QString());
		QCOMPARE(activation(), QStringLiteral("+--+-"));
	}

	//! The sibling path: create_channels routes every unrouted bus (Aux too, which is on already), so it
	//! switches Kick, Snare and Tail on. One undo removes the channels, the routes and exactly that activation.
	void createChannelsUndoRedoRestoresTheSparseActivationBusByBus()
	{
		useLayout(true);
		const auto channelsBefore = Engine::mixer()->numChannels();

		const ControlResult created = createChannels();
		QVERIFY2(created.ok, qPrintable(created.errorMessage));
		QCOMPARE(activation(), QStringLiteral("+++++"));
		QCOMPARE(routed(), QStringLiteral("1,2,3,4"));
		QCOMPARE(Engine::mixer()->numChannels(), channelsBefore + 4);

		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(activation(), QStringLiteral("+--+-"));
		QCOMPARE(routed(), QString());
		QCOMPARE(Engine::mixer()->numChannels(), channelsBefore);

		QVERIFY(run(QStringLiteral("control.redo")).ok);
		QCOMPARE(activation(), QStringLiteral("+++++"));
		QCOMPARE(routed(), QStringLiteral("1,2,3,4"));

		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(activation(), QStringLiteral("+--+-"));
	}

	void theAdvertisedInverseOfCreateChannelsRestoresTheActivation()
	{
		useLayout(true);
		const auto channelsBefore = Engine::mixer()->numChannels();
		QVERIFY(createChannels().ok);

		const ControlResult replayed = replayInverse(QStringLiteral("plugin.output_buses_create_channels"));
		QVERIFY2(replayed.ok, qPrintable(replayed.errorMessage));
		QCOMPARE(activation(), QStringLiteral("+--+-"));
		QCOMPARE(routed(), QString());
		QCOMPARE(Engine::mixer()->numChannels(), channelsBefore);
	}

	//! A bus the plug-in will not activate is refused and leaves the activation, the routes and the undo stack
	//! as they were (default layout: Kick, Snare on; Aux off, switchable; Locked off for good).
	void aRefusedRouteLeavesTheActivationAsItWas()
	{
		useLayout(false);
		const int stepsBefore = ControlRegistry::instance()->transactions().size();
		const ControlResult refused = routeTo(4, newChannel());
		QCOMPARE(refused.errorKind, ControlErrorKind::Refused);
		QCOMPARE(activation(), QStringLiteral("+++--"));
		QCOMPARE(routed(), QString());
		QCOMPARE(ControlRegistry::instance()->transactions().size(), stepsBefore);
	}
};

QTEST_MAIN(ControlPluginBusActivationTest)
#include "ControlPluginBusActivationTest.moc"
