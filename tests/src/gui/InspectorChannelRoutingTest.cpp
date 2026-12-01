/*
 * InspectorChannelRoutingTest.cpp - the Inspector's "Add Insert..." picks a device instead of opening a command form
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

/*! gui-1129 (GUI sweep 050/m0-train-55, heuristic T03): the Inspector's "Add Insert..." button built a
 *  plugin.load CommandCall with `ask` set and only `target` fixed, so one click opened the generic command
 *  form - "Command ID: plugin.load", 'fx-<n>', 'plugin.param_get / plugin.param_set' - instead of an effect
 *  picker. It opens the searchable DevicePicker the Device panel and the effect rack use (DevicePicker.h)
 *  and runs the same plugin.load the socket takes, with the chosen dev-<n>, on the chain its button stands
 *  under (the channel's own, or its post-fader one at ch-<n>/post). The picker is answered through its own
 *  test seam (DevicePicker::setChooser), so no modal dialog, timer, sleep or event-loop wait is involved. */

#include <QtTest>

#include <QJsonArray>
#include <QJsonObject>
#include <QPushButton>

#include "CommandForm.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "DevicePicker.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Engine.h"
#include "InspectorChannelRouting.h"
#include "Mixer.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = QJsonObject{})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The dev-<n> of one effect this build loads: one of the build's own module plug-ins first (no external
//! host library is needed for it), then any loadable effect. Empty only when the build carries no plug-in
//! module at all - this target depends on the amplifier module for exactly that reason.
QString loadableEffect()
{
	const QJsonArray devices = run(QStringLiteral("plugin.list"),
		{{QStringLiteral("kind"), QStringLiteral("effect")},
			{QStringLiteral("loadable_only"), true}}).result.value(QStringLiteral("devices")).toArray();
	QString any;
	for (const QJsonValue& value : devices)
	{
		const QJsonObject device = value.toObject();
		const QString id = device.value(QStringLiteral("id")).toString();
		if (device.value(QStringLiteral("format")).toString() == QLatin1String("builtin")) { return id; }
		if (any.isEmpty()) { any = id; }
	}
	return any;
}

//! A fresh mixer channel and the routing section the Inspector builds for it (InspectorPanel.cpp:447), with
//! the "Add Insert..." buttons it draws: the inserts' first, then the post-fader inserts'.
struct Section
{
	Section()
	{
		channel = Engine::mixer()->mixerChannel(Engine::mixer()->createChannel());
		id = control::channelIdOf(channel);
		section = inspectorrouting::routingSection(channel, id, nullptr, [this] { ++rebuilds; });
		for (QPushButton* button : section->findChildren<QPushButton*>())
		{
			if (button->text() == QObject::tr("Add Insert...")) { buttons.append(button); }
		}
	}
	~Section() { delete section; }

	int beforeTheFader() const { return static_cast<int>(channel->m_fxChain.effects().size()); }
	int afterTheFader() const { return static_cast<int>(channel->m_postInserts.chain().effects().size()); }
	//! The command forms the section opened: the API surface this bug was about.
	int forms() const { return static_cast<int>(section->findChildren<CommandForm*>().size()); }

	MixerChannel* channel = nullptr;
	QString id;
	QWidget* section = nullptr;
	QList<QPushButton*> buttons;
	int rebuilds = 0;
};

} // namespace

class InspectorChannelRoutingTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		DevicePicker::setChooser({});
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! The reported defect. One click on the inserts' button reaches DevicePicker::pick with the effect
	//! catalogue and the title the form used to carry - and builds no command form; a cancelled picker adds
	//! nothing to either chain and asks the owner for no redraw.
	void addInsertOpensTheDevicePicker()
	{
		Section s;
		QCOMPARE(s.buttons.size(), 2);
		int calls = 0;
		DevicePicker::Kind kind = DevicePicker::Kind::Instrument;
		QString title;
		DevicePicker::setChooser([&](DevicePicker::Kind asked, const QString& shown) {
			++calls;
			kind = asked;
			title = shown;
			return QString();
		});
		s.buttons.first()->click();
		DevicePicker::setChooser({});

		QCOMPARE(s.forms(), 0);  // not the generic plugin.load form
		QCOMPARE(calls, 1);
		QVERIFY(kind == DevicePicker::Kind::Effect);
		QCOMPARE(title, QObject::tr("Add an insert"));
		QCOMPARE(s.beforeTheFader(), 0);
		QCOMPARE(s.afterTheFader(), 0);
		QCOMPARE(s.rebuilds, 0);
	}

	//! The chosen device lands on the chain whose button asked for it: the inserts' button on the channel's
	//! insert chain, the post-fader one on ch-<n>/post - one plugin.load each, one undo step each.
	void thePickedDeviceLandsOnTheButtonChainsChain()
	{
		const QString device = loadableEffect();
		QVERIFY2(!device.isEmpty(), "this build catalogues no loadable effect (its plug-in modules are not built)");
		Section s;
		DevicePicker::setChooser([d = device](DevicePicker::Kind, const QString&) { return d; });
		s.buttons.at(0)->click();
		DevicePicker::setChooser({});

		QCOMPARE(s.beforeTheFader(), 1);
		QCOMPARE(s.afterTheFader(), 0);
		QVERIFY(s.rebuilds >= 1);  // the owner redraws the section, as it does after a send's change

		DevicePicker::setChooser([d = device](DevicePicker::Kind, const QString&) { return d; });
		s.buttons.at(1)->click();
		DevicePicker::setChooser({});
		QCOMPARE(s.beforeTheFader(), 1);
		QCOMPARE(s.afterTheFader(), 1);

		QVERIFY(run(QStringLiteral("control.undo")).ok);  // one step per click, not one for both
		QCOMPARE(s.afterTheFader(), 0);
		QCOMPARE(s.beforeTheFader(), 1);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(s.beforeTheFader(), 0);
	}

	//! Failure path: the picker answered with a dev-<n> this build can no longer load. The refusal is shown by
	//! runCommand (no form), neither chain changes and the section asks its owner for no redraw.
	void aRefusedDeviceIsShownAndAddsNothing()
	{
		Section s;
		DevicePicker::setChooser([](DevicePicker::Kind, const QString&) { return QStringLiteral("dev-999999"); });
		s.buttons.first()->click();
		DevicePicker::setChooser({});

		QCOMPARE(s.forms(), 0);
		QCOMPARE(s.beforeTheFader(), 0);
		QCOMPARE(s.afterTheFader(), 0);
		QCOMPARE(s.rebuilds, 0);
	}
};

QTEST_MAIN(InspectorChannelRoutingTest)
#include "InspectorChannelRoutingTest.moc"
