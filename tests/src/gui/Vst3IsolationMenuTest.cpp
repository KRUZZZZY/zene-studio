/*
 * Vst3IsolationMenuTest.cpp - a VST3 instance's Hosting submenu really moves it
 *                              into a process of its own (Q050-265.1)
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
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

/*! WHAT THIS PROVES. The GUI entry point for per-instance isolation is an
 *  effect's Hosting submenu (src/gui/EffectHostingMenu.cpp): "Run in a separate
 *  process" and "Restart its process", both of which dispatch the registered
 *  commands `oop.set_mode` / `oop.restart` - never the plugin's methods.
 *
 *  The test builds that menu for a VST3 instance on a real mixer channel and
 *  TRIGGERS the actions, as a user does. It then checks the effect the command
 *  had - the instance is isolated, in a process of its own - and re-reads
 *  `oop.get_state`, which is the same command an agent would call. Before this
 *  change the action was disabled for every VST3 instance ("cannot run in a
 *  separate process in this build"), so the first assertion is the feature.
 *
 *  `oop.*` is an IRREVERSIBLE command group (no checkpoint exists to put back;
 *  the inverse is calling it with the recorded mode), so the menu action must
 *  add NO undo step - the test asserts that too rather than leaving it implied.
 */

#include <QtTest>

#include <QAction>
#include <QApplication>
#include <QJsonObject>
#include <QMenu>

#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "EffectChain.h"
#include "EffectHostingMenu.h"
#include "Engine.h"
#include "Mixer.h"
#include "Vst3Effect.h"
#include "plugin_export.h" // PLUGIN_EXPORT of the vst3effect plug-in

#ifndef VST3_ISOLATION_PROBE_PATH
#define VST3_ISOLATION_PROBE_PATH ""
#endif
#ifndef ZENE_VST3_CLIENT_EXECUTABLE
#define ZENE_VST3_CLIENT_EXECUTABLE ""
#endif

using namespace lmms;
using namespace lmms::gui;

namespace
{

auto invoke(const QString& id, const QJsonObject& args = QJsonObject{}) -> ControlResult
{
	return ControlRegistry::instance()->invoke(id, args);
}

auto item(QMenu* menu, const QString& text) -> QAction*
{
	for (QAction* action : menu->actions())
	{
		if (action->text() == text) { return action; }
	}
	return nullptr;
}

auto oopEntry(const QString& target, const QString& device) -> QJsonObject
{
	for (const QJsonValue& chain : invoke(QStringLiteral("oop.get_state")).result
			.value(QStringLiteral("chains")).toArray())
	{
		for (const QJsonValue& entry : chain.toObject().value(QStringLiteral("devices")).toArray())
		{
			const QJsonObject object = entry.toObject();
			if (object.value(QStringLiteral("target")).toString() == target
				&& object.value(QStringLiteral("device")).toString() == device)
			{
				return object;
			}
		}
	}
	return QJsonObject{};
}

} // namespace

extern "C" Plugin::Descriptor PLUGIN_EXPORT vst3effect_plugin_descriptor;

class Vst3IsolationMenuTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase();
	void cleanupTestCase();
	void theHostingMenuIsolatesTheInstanceAndBringsItBack();
};

void Vst3IsolationMenuTest::initTestCase()
{
	Engine::init(true);
	Engine::audioEngine()->audioDev()->stopProcessing();
	QVERIFY2(QFileInfo::exists(QStringLiteral(VST3_ISOLATION_PROBE_PATH)),
		"no VST3 isolation fixture was built (tests/data/vst3-isolation-probe)");
	if (*ZENE_VST3_CLIENT_EXECUTABLE != '\0')
	{
		qputenv("ZENE_VST3_CLIENT", QByteArray(ZENE_VST3_CLIENT_EXECUTABLE));
	}
	QVERIFY2(!vst3::ClientHost::executablePath().isEmpty(),
		"this build has no zene-vst3-client executable");
	ControlRegistry::setReady(true);
}

void Vst3IsolationMenuTest::cleanupTestCase()
{
	ControlRegistry::setReady(false);
	Engine::destroy();
}

void Vst3IsolationMenuTest::theHostingMenuIsolatesTheInstanceAndBringsItBack()
{
	const int index = Engine::mixer()->createChannel();
	MixerChannel* channel = Engine::mixer()->mixerChannel(index);
	Plugin::Descriptor::SubPluginFeatures::Key key;
	key.desc = &vst3effect_plugin_descriptor;
	key.name = QStringLiteral("Zene VST3 Isolation Probe");
	key.attributes["file"] = QStringLiteral(VST3_ISOLATION_PROBE_PATH);
	key.attributes["class"] = QStringLiteral("Zene VST3 Isolation Probe");
	auto* effect = new Vst3Effect{&channel->m_fxChain, &key};
	channel->m_fxChain.appendEffect(effect);
	QVERIFY2(!effect->isCorrupted(), "the isolation fixture did not load");

	const QString target = control::channelIdOf(channel);
	const QString device = control::effectIdOf(effect);
	QVERIFY(!target.isEmpty() && !device.isEmpty());

	// The menu the mixer strip builds for this device.
	QMenu menu;
	addEffectHostingMenu(&menu, effect);
	QAction* hosting = item(&menu, QStringLiteral("Hosting"));
	QVERIFY(hosting != nullptr && hosting->menu() != nullptr);
	QCOMPARE(hosting->menu()->actions().first()->text(), QStringLiteral("Hosting: in-process"));

	QAction* mode = item(hosting->menu(), QStringLiteral("Run in a separate process"));
	QVERIFY(mode != nullptr);
	QVERIFY2(mode->isEnabled(),
		"the Hosting menu still refuses VST3 instances: the family reports no client");
	QCOMPARE(mode->data().toString(), QStringLiteral("oop.set_mode"));
	QVERIFY(!mode->isChecked());

	const int undoDepthBefore = invoke(QStringLiteral("control.undo_depth"))
		.result.value(QStringLiteral("depth")).toInt();

	// --- drive the GUI control, not the handler ---------------------------
	mode->trigger();

	QVERIFY2(effect->isolated(), "the menu's action did not isolate the instance");
	QCOMPARE(effect->hostingState(), QStringLiteral("separate-process"));
	const qint64 firstPid = effect->hostingProcessId();
	QVERIFY2(firstPid > 0, "no client process was started");
	QVERIFY2(firstPid != QCoreApplication::applicationPid(),
		"the plug-in is still hosted in the process that owns the project");

	// The same registered command, read back by an agent.
	QJsonObject entry = oopEntry(target, device);
	QVERIFY(!entry.isEmpty());
	QCOMPARE(entry.value(QStringLiteral("hosting")).toObject()
		.value(QStringLiteral("state")).toString(), QStringLiteral("separate-process"));
	// An irreversible command: the menu action added no undo step.
	QCOMPARE(invoke(QStringLiteral("control.undo_depth")).result.value(QStringLiteral("depth")).toInt(),
		undoDepthBefore);

	// The menu's own status line follows the state it just changed.
	QMenu afterIsolation;
	addEffectHostingMenu(&afterIsolation, effect);
	QAction* hostingAfter = item(&afterIsolation, QStringLiteral("Hosting"));
	QVERIFY(hostingAfter != nullptr);
	QCOMPARE(hostingAfter->menu()->actions().first()->text(),
		QStringLiteral("Hosting: separate-process"));
	QAction* restart = item(hostingAfter->menu(), QStringLiteral("Restart its process"));
	QVERIFY(restart != nullptr);
	QVERIFY2(restart->isEnabled(), "a restarted-capable instance offers no restart");

	// --- and the restart entry, which dispatches oop.restart ---------------
	restart->trigger();
	QCOMPARE(effect->hostingState(), QStringLiteral("separate-process"));
	const qint64 secondPid = effect->hostingProcessId();
	QVERIFY2(secondPid > 0, "the menu's restart left no client running");
	QVERIFY2(secondPid != firstPid, "the menu's restart kept the dead client's pid");

	// --- back in process, through the same action -------------------------
	QMenu beforeReturn;
	addEffectHostingMenu(&beforeReturn, effect);
	QAction* checkedMode = item(item(&beforeReturn, QStringLiteral("Hosting"))->menu(),
		QStringLiteral("Run in a separate process"));
	QVERIFY(checkedMode != nullptr);
	QVERIFY2(checkedMode->isChecked(), "the menu does not show the mode the instance is in");
	checkedMode->trigger();
	QVERIFY2(!effect->isolated(), "the menu could not bring the instance back in process");
	QCOMPARE(effect->hostingState(), QStringLiteral("in-process"));
	QCOMPARE(effect->hostingProcessId(), qint64(0));
	QCOMPARE(oopEntry(target, device).value(QStringLiteral("hosting")).toObject()
		.value(QStringLiteral("state")).toString(), QStringLiteral("in-process"));
}

QTEST_MAIN(Vst3IsolationMenuTest)
#include "Vst3IsolationMenuTest.moc"
