/*
 * EffectHostingMenuTest.cpp - an effect's Hosting submenu follows its oop.get_state entry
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

/*! One real effect on a mixer channel (LMMS_TEST_PLUGIN_DIR): the Hosting submenu's line names the
 *  state oop.get_state reports for exactly that device - in words, never as the wire token itself -
 *  Run in a separate process is offered exactly when the device can choose its mode, Restart only
 *  while it runs in a separate process, and an effect in no chain gets no submenu. Skipped when this
 *  host loads no effect module. */

#include <QtTest>

#include <QAction>
#include <QCoreApplication>
#include <QDomDocument>
#include <QApplication>
#include <QComboBox>
#include <QJsonArray>
#include <QJsonObject>
#include <QMenu>
#include <QInputDialog>
#include <QTemporaryDir>
#include <QTimer>

#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Effect.h"
#include "EffectChain.h"
#include "EffectDeviceMenu.h"
#include "EffectHostingMenu.h"
#include "EffectPickerOrganiser.h"
#include "EffectSelectDialog.h"
#include "Engine.h"
#include "Mixer.h"
#include "PluginOrganiser.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = QJsonObject{})
{
	return ControlRegistry::instance()->invoke(id, args);
}

QAction* item(QMenu* menu, const QString& text)
{
	for (QAction* action : menu->actions())
	{
		if (action->text() == text) { return action; }
	}
	return nullptr;
}

//! The `hosting.state` oop.get_state reports for one device, or "" when the state has no such entry.
QString hostingStateOf(const QString& target, const QString& device)
{
	for (const QJsonValue& chain : run(QStringLiteral("oop.get_state")).result.value(QStringLiteral("chains")).toArray())
	{
		for (const QJsonValue& entry : chain.toObject().value(QStringLiteral("devices")).toArray())
		{
			const QJsonObject object = entry.toObject();
			if (object.value(QStringLiteral("target")).toString() != target
				|| object.value(QStringLiteral("device")).toString() != device) { continue; }
			return object.value(QStringLiteral("hosting")).toObject().value(QStringLiteral("state")).toString();
		}
	}
	return QString();
}

/*! The proof screenshot of the shown submenu, when the run asks for one (the BitInvaderViewLengthTest
 *  convention): EFFECT_HOSTING_PROOF_PNG names the PNG. Off by default, so the test itself never
 *  writes a file. */
void dumpSubmenu(QMenu* submenu)
{
	if (!qEnvironmentVariableIsSet("EFFECT_HOSTING_PROOF_PNG")) { return; }
	const QString path = qEnvironmentVariable("EFFECT_HOSTING_PROOF_PNG");
	submenu->popup(QPoint(40, 40));
	QCoreApplication::processEvents();
	QVERIFY2(submenu->grab().save(path, "PNG"), qPrintable(path));
	submenu->close();
}

} // namespace

class EffectHostingMenuTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		ConfigManager::inst()->loadConfigFile(m_home.filePath(QStringLiteral("zene.xml")));
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void theLineNamesTheState()
	{
		QCOMPARE(hostingStatusText({{QStringLiteral("hosting"), QJsonObject{{QStringLiteral("state"), QStringLiteral("in-process")}}}}),
			QStringLiteral("Hosting: runs inside Zene"));
		QCOMPARE(hostingStatusText(QJsonObject{}), QStringLiteral("Hosting: unknown"));
	}

	//! cluster gui-1129: every state oop.get_state can report reads as a sentence. The wire token is an
	//! internal enum name (`refused-no-client` is what an in-tree effect such as the Amplifier gets), and
	//! putting it in the menu asked the person to decode it.
	void theLineExplainsTheHostingState_data()
	{
		QTest::addColumn<QString>("state");
		QTest::addColumn<QString>("expected");
		QTest::newRow("in this process") << QStringLiteral("in-process") << QStringLiteral("Hosting: runs inside Zene");
		QTest::newRow("separate process") << QStringLiteral("separate-process") << QStringLiteral("Hosting: runs in its own process");
		QTest::newRow("client exited") << QStringLiteral("client-exited")
			<< QStringLiteral("Hosting: its process exited, so it runs inside Zene");
		QTest::newRow("no client in this build") << QStringLiteral("refused-no-client")
			<< QStringLiteral("Hosting: stays inside Zene, as this build ships no client for it");
		QTest::newRow("crash loop") << QStringLiteral("refused-crash-loop")
			<< QStringLiteral("Hosting: stays inside Zene after repeated crashes");
		QTest::newRow("nothing reported") << QString() << QStringLiteral("Hosting: unknown");
		QTest::newRow("a state this build does not know") << QStringLiteral("some-future-state") << QStringLiteral("Hosting: unknown");
	}

	void theLineExplainsTheHostingState()
	{
		QFETCH(QString, state);
		QFETCH(QString, expected);
		const QJsonObject device{{QStringLiteral("hosting"), QJsonObject{{QStringLiteral("state"), state}}}};
		const QString line = hostingStatusText(device);
		QCOMPARE(line, expected);
		if (!state.isEmpty()) { QVERIFY2(!line.contains(state), qPrintable(line)); }
		QVERIFY2(!line.contains(QLatin1Char('-')), qPrintable(line));
	}

	//! The same through the widget: an effect whose family ships no client (a missing plug-in is one,
	//! like the in-tree modules the sweep saw) gets the sentence, not its token, as the submenu's line.
	void theSubmenuLineExplainsARefusedHosting()
	{
		const int index = Engine::mixer()->createChannel();
		MixerChannel* channel = Engine::mixer()->mixerChannel(index);
		QDomDocument document;
		QDomElement chain = document.createElement(QStringLiteral("fxchain"));
		chain.setAttribute(QStringLiteral("numofeffects"), 1);
		document.appendChild(chain);
		QDomElement missingEffect = document.createElement(QStringLiteral("effect"));
		missingEffect.setAttribute(QStringLiteral("name"), QStringLiteral("missing-effect-for-hosting-line-test"));
		missingEffect.appendChild(document.createElement(QStringLiteral("key")));
		chain.appendChild(missingEffect);
		channel->m_fxChain.loadSettings(chain);
		QCOMPARE(channel->m_fxChain.effects().size(), size_t{1});
		Effect* effect = channel->m_fxChain.effects().front();
		QVERIFY(effect != nullptr);

		const QString state = hostingStateOf(control::channelIdOf(channel), control::effectIdOf(effect));
		QVERIFY2(!state.isEmpty(), "oop.get_state reports no hosting state for the effect");

		QMenu menu;
		addEffectHostingMenu(&menu, effect);
		QAction* sub = item(&menu, QStringLiteral("Hosting"));
		QVERIFY(sub != nullptr && sub->menu() != nullptr);
		QVERIFY(!sub->menu()->actions().isEmpty());
		const QString line = sub->menu()->actions().first()->text();
		QVERIFY2(!line.contains(state), qPrintable(line));
		QVERIFY2(!line.contains(QLatin1Char('-')), qPrintable(line));
		QVERIFY2(line.startsWith(QStringLiteral("Hosting: ")), qPrintable(line));
		dumpSubmenu(sub->menu());
	}

	void aLoadedDummyEffectHasADeviceAddress()
	{
		const int index = Engine::mixer()->createChannel();
		MixerChannel* channel = Engine::mixer()->mixerChannel(index);

		QDomDocument document;
		QDomElement chain = document.createElement(QStringLiteral("fxchain"));
		chain.setAttribute(QStringLiteral("numofeffects"), 1);
		document.appendChild(chain);
		QDomElement missingEffect = document.createElement(QStringLiteral("effect"));
		missingEffect.setAttribute(QStringLiteral("name"), QStringLiteral("missing-effect-for-device-address-test"));
		missingEffect.appendChild(document.createElement(QStringLiteral("key")));
		chain.appendChild(missingEffect);

		channel->m_fxChain.loadSettings(chain);
		QCOMPARE(channel->m_fxChain.effects().size(), size_t{1});
		Effect* effect = channel->m_fxChain.effects().front();
		QVERIFY(effect != nullptr);
		QCOMPARE(effect->effectChain(), &channel->m_fxChain);
		QVERIFY(!deviceAddress(effect).isEmpty());
	}

	void anchoredSearchIncludesFavouriteRows()
	{
		QStandardItemModel source;
		source.setColumnCount(2);
		source.appendRow({new QStandardItem(QStringLiteral("Foo")), new QStandardItem(QStringLiteral("Zene Studio"))});
		source.appendRow({new QStandardItem(QStringLiteral("★ Foo")), new QStandardItem(QStringLiteral("Zene Studio"))});
		source.item(1, 0)->setData(true, pickerorganiser::FavouriteRole);

		DualColumnFilterProxyModel filter;
		filter.setSourceModel(&source);
		filter.setFilterRegularExpression(QRegularExpression(QStringLiteral("^Foo$"), QRegularExpression::CaseInsensitiveOption));

		QCOMPARE(filter.rowCount(), 2);
	}

	void theSubmenuFollowsTheDevicesEntry()
	{
		const int index = Engine::mixer()->createChannel();
		MixerChannel* channel = Engine::mixer()->mixerChannel(index);
		const QString id = control::channelIdOf(channel);
		bool loaded = false;
		for (const QJsonValue& device : run(QStringLiteral("plugin.list"), {{QStringLiteral("kind"), QStringLiteral("effect")},
			{QStringLiteral("loadable_only"), true}}).result.value(QStringLiteral("devices")).toArray())
		{
			loaded = run(QStringLiteral("plugin.load"), {{QStringLiteral("target"), id},
				{QStringLiteral("device"), device.toObject().value(QStringLiteral("id")).toString()}}).ok;
			if (loaded) { break; }
		}
		if (!loaded) { QSKIP("this host loads no effect module"); }
		Effect* effect = channel->m_fxChain.effects().front();

		QJsonObject entry;
		for (const QJsonValue& chain : run(QStringLiteral("oop.get_state")).result.value(QStringLiteral("chains")).toArray())
		{
			for (const QJsonValue& device : chain.toObject().value(QStringLiteral("devices")).toArray())
			{
				if (device.toObject().value(QStringLiteral("target")).toString() == id) { entry = device.toObject(); }
			}
		}
		QVERIFY(!entry.isEmpty());
		const QJsonObject hosting = entry.value(QStringLiteral("hosting")).toObject();

		QMenu menu;
		addEffectHostingMenu(&menu, effect);
		QAction* sub = item(&menu, QStringLiteral("Hosting"));
		QVERIFY(sub != nullptr && sub->menu() != nullptr);
		QCOMPARE(sub->menu()->actions().first()->text(), hostingStatusText(entry));
		QAction* mode = item(sub->menu(), QStringLiteral("Run in a separate process"));
		QAction* restart = item(sub->menu(), QStringLiteral("Restart its process"));
		QVERIFY(mode != nullptr && restart != nullptr);
		QCOMPARE(mode->isEnabled(), hosting.value(QStringLiteral("can_choose_mode")).toBool());
		const bool separate = hosting.value(QStringLiteral("state")).toString() == QStringLiteral("separate-process");
		QCOMPARE(mode->isChecked(), separate);
		QCOMPARE(restart->isEnabled(), separate && hosting.value(QStringLiteral("can_restart")).toBool());

		QMenu none;
		addEffectHostingMenu(&none, nullptr);
		QVERIFY(none.actions().isEmpty());
	}

	void returnKeepsAnUnfiledEffectUnfiled()
	{
		const QString key = QStringLiteral("test.return.unfiled.effect");
		pluginorganiser::setEntry(key, {});
		pluginorganiser::Entry folderEntry;
		folderEntry.folder = QStringLiteral("Existing folder");
		pluginorganiser::setEntry(QStringLiteral("test.return.folder.source"), folderEntry);
		QVERIFY(pluginorganiser::folders().contains(folderEntry.folder));

		QMenu menu;
		pickerorganiser::fillKeyMenu(&menu, key, nullptr, [] {});
		QAction* move = item(&menu, QStringLiteral("Move to Folder..."));
		QVERIFY(move != nullptr);
		QTimer::singleShot(0, [] {
			auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
			QVERIFY(dialog != nullptr);
			auto* combo = dialog->findChild<QComboBox*>();
			QVERIFY(combo != nullptr);
			QVERIFY(combo->isEditable());
			QTest::keyClick(combo->lineEdit(), Qt::Key_Return);
		});
		move->trigger();

		QVERIFY(pluginorganiser::entry(key).folder.isEmpty());
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(EffectHostingMenuTest)
#include "EffectHostingMenuTest.moc"
