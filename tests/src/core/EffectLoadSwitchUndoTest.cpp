/*
 * EffectLoadSwitchUndoTest.cpp - undoing an effect load puts the chain's own on/off switch back (new-p14-80)
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.
 */

/*! new-p14-80: the recorded inverse of an effect load took the device off the chain but did not put the chain's own
 *  switch back. `EffectChain::appendEffect` switches a chain ON and `EffectChain::removeEffect` switches it OFF when
 *  the last device leaves (src/core/EffectChain.cpp:293 and :339-341), so undoing `plugin.load` on an EMPTY chain the
 *  user had switched ON left that chain OFF, and undoing a load onto a chain that was OFF left it ON. `plugin.replace`
 *  is the other caller of the same recorder and lost the same value. Each case drives the registered command, reads
 *  the chain the engine holds, and checks the journal's undo depth, so a spurious checkpoint fails it too.
 *
 *  The three cases live in their own file because UndoHonestyTest.cpp is at the file-length ratchet (500 code lines).
 */

#include <QtTest>

#include <cstddef>

#include <QJsonArray>
#include <QJsonObject>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Engine.h"
#include "Mixer.h"
#include "ProjectJournal.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

QString ch(int index) { return control::channelIdOf(Engine::mixer()->mixerChannel(index)); }

EffectChain& chainOf(int index) { return Engine::mixer()->mixerChannel(index)->m_fxChain; }

//! The dev-<n> of the first loadable EFFECT of this build, or empty - a chain takes an effect, not an instrument.
QString loadableEffect()
{
	const QJsonArray devices = run(QStringLiteral("plugin.list"), {{QStringLiteral("kind"), QStringLiteral("effect")},
		{QStringLiteral("loadable_only"), true}}).result.value(QStringLiteral("devices")).toArray();
	return devices.isEmpty() ? QString() : devices.at(0).toObject().value(QStringLiteral("id")).toString();
}

//! The dev-<n> of the effect plugin.list names \a name, or empty.
QString effectDevice(const QString& name)
{
	for (const QJsonValue& device : run(QStringLiteral("plugin.list"), {{QStringLiteral("kind"), QStringLiteral("effect")}})
		.result.value(QStringLiteral("devices")).toArray())
	{
		if (device.toObject().value(QStringLiteral("name")).toString() == name)
		{
			return device.toObject().value(QStringLiteral("id")).toString();
		}
	}
	return QString();
}

bool undone() { return run(QStringLiteral("control.undo")).result.value(QStringLiteral("undone")).toBool(); }
bool redone() { return run(QStringLiteral("control.redo")).result.value(QStringLiteral("redone")).toBool(); }

} // namespace

class EffectLoadSwitchUndoTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		while (Engine::mixer()->numChannels() <= 4) { Engine::mixer()->createChannel(); }
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! An empty chain switched ON, an effect loaded, the load undone: the chain is empty again and STILL ON, and the
	//! undo pushed no switch checkpoint of its own. Redoing the load leaves it on, as the append it replays does.
	void anEffectLoadUndoRestoresAnEnabledChainsSwitch()
	{
		EffectChain& chain = chainOf(2);
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		chain.clear();
		chain.setEnabledUnjournalled(true);
		journal->clearJournal();

		const QString device = loadableEffect();
		QVERIFY2(!device.isEmpty(), "this build lists no loadable effect, so plugin.load cannot be driven");
		const ControlResult loaded = run(QStringLiteral("plugin.load"), {{QStringLiteral("target"), ch(2)},
			{QStringLiteral("device"), device}});
		QVERIFY2(loaded.ok, qPrintable(loaded.errorMessage));
		QCOMPARE(chain.effects().size(), std::size_t{1});
		QVERIFY2(chain.isEnabled(), "appending a device did not switch the chain on");
		QCOMPARE(journal->undoDepth(), 1);

		QVERIFY(undone());
		QVERIFY(chain.effects().empty());
		QVERIFY2(chain.isEnabled(), "undoing plugin.load left the chain switched off, although it was on before the load");
		QCOMPARE(journal->undoDepth(), 0);  // ONE step: the undo's own unload and switch restore pushed no checkpoint

		QVERIFY(redone());
		QCOMPARE(chain.effects().size(), std::size_t{1});
		QVERIFY2(chain.isEnabled(), "redoing plugin.load must leave the chain on, as the append it replays does");
		QCOMPARE(journal->undoDepth(), 1);
	}

	//! The other direction: a chain switched OFF with a device on it. The load switches it on; its undo must leave it
	//! OFF again - the value the switch had before the load, not "on".
	void anEffectLoadUndoLeavesASwitchedOffChainOff()
	{
		EffectChain& chain = chainOf(3);
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		const QString device = loadableEffect();
		QVERIFY2(!device.isEmpty(), "this build lists no loadable effect, so plugin.load cannot be driven");
		chain.clear();
		QVERIFY2(run(QStringLiteral("plugin.load"), {{QStringLiteral("target"), ch(3)}, {QStringLiteral("device"), device}}).ok,
			"the first plugin.load was refused");
		QCOMPARE(chain.effects().size(), std::size_t{1});
		chain.setEnabledUnjournalled(false);
		journal->clearJournal();

		QVERIFY2(run(QStringLiteral("plugin.load"), {{QStringLiteral("target"), ch(3)}, {QStringLiteral("device"), device}}).ok,
			"the second plugin.load was refused");
		QCOMPARE(chain.effects().size(), std::size_t{2});
		QVERIFY2(chain.isEnabled(), "appending a device did not switch the chain on");

		QVERIFY(undone());
		QCOMPARE(chain.effects().size(), std::size_t{1});
		QVERIFY2(!chain.isEnabled(), "undoing plugin.load left the chain on, although it was off before the load");
		QCOMPARE(journal->undoDepth(), 0);
	}

	//! plugin.replace records the new device's load and the old device's removal as one step: its undo puts the old
	//! device back AND puts the switch back to the value it had before the replace.
	void anEffectReplaceUndoRestoresASwitchedOffChain()
	{
		const QString amplifier = effectDevice(QStringLiteral("amplifier"));
		const QString booster = effectDevice(QStringLiteral("bassbooster"));
		QVERIFY2(!amplifier.isEmpty() && !booster.isEmpty(), "this build has no amplifier or bass booster module");
		EffectChain& chain = chainOf(4);
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		chain.clear();
		QVERIFY(run(QStringLiteral("plugin.load"), {{QStringLiteral("target"), ch(4)}, {QStringLiteral("device"), amplifier}}).ok);
		QCOMPARE(chain.effects().size(), std::size_t{1});
		const QString fx = QStringLiteral("fx-%1").arg(chain.effects().front()->id());
		chain.setEnabledUnjournalled(false);
		journal->clearJournal();

		const ControlResult replaced = run(QStringLiteral("plugin.replace"), {{QStringLiteral("target"), ch(4)},
			{QStringLiteral("plugin"), fx}, {QStringLiteral("device"), booster}});
		QVERIFY2(replaced.ok, qPrintable(replaced.errorMessage));
		QCOMPARE(chain.effects().size(), std::size_t{1});
		QCOMPARE(QString::fromUtf8(chain.effects().front()->descriptor()->name), QStringLiteral("bassbooster"));
		QVERIFY2(chain.isEnabled(), "replacing the device did not switch the chain on");

		QVERIFY2(undone(), "control.undo did not take the replace back");
		QCOMPARE(chain.effects().size(), std::size_t{1});
		QCOMPARE(QString::fromUtf8(chain.effects().front()->descriptor()->name), QStringLiteral("amplifier"));
		QVERIFY2(!chain.isEnabled(), "undoing plugin.replace left the chain on, although it was off before the replace");
		QCOMPARE(journal->undoDepth(), 0);
	}
};

QTEST_MAIN(EffectLoadSwitchUndoTest)
#include "EffectLoadSwitchUndoTest.moc"
