/*
 * OscServerMenuTest.cpp - Customise > OSC Control Server drives osc.* (Q050-205)
 *                                       reversibility contract (0.5.0 F6)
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

/*! The GUI entry point of the OSC server (Q050-205): Customise > OSC Control Server > Start... opens the
 *  command's own form (address, port, scope), Run starts the server through osc.start; State and Stop run
 *  osc.get_state and osc.stop. The test clicks the real actions and the form's Run button. State's notice
 *  must say whether the server runs and on which port (gui-1129): the menu floats a command's reply as the
 *  first eight "Label: value" lines of resultSummary, and osc.get_state's reply is eleven fields. */

#include <QtTest>

#include <QAction>
#include <QApplication>
#include <QDialogButtonBox>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QTemporaryDir>

#include "CommandForm.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "MenuTestSupport.h"
#include "OscServer.h"
#include "ShellCommandMenus.h"
#include "TextFloat.h"

using namespace lmms;
using namespace lmms::gui;
using lmms::test::menuAction;

namespace
{

//! The command form on screen (the one Start... opens), or nullptr.
CommandForm* visibleForm()
{
	for (QWidget* widget : QApplication::topLevelWidgets())
	{
		if (auto* form = qobject_cast<CommandForm*>(widget); form != nullptr && form->isVisible()) { return form; }
	}
	return nullptr;
}

//! The labels of the floating messages over @a window, one text per line: how the interface tells a person
//! what a command answered (announce floats a reply's summary over the window the entry was asked from).
QString messagesShown(QWidget* window)
{
	QString text;
	for (TextFloat* message : window->findChildren<TextFloat*>())
	{
		for (QLabel* label : message->findChildren<QLabel*>()) { text += label->text() + QLatin1Char('\n'); }
	}
	return text;
}

//! The notice @a action floats over @a window - the earlier ones cleared first, so only its own is read.
QString noticeOf(QWidget* window, QAction* action)
{
	qDeleteAll(window->findChildren<TextFloat*>());
	action->trigger();
	return messagesShown(window);
}

//! The button of @a parent whose text reads @a text, mnemonics aside, or nullptr.
QPushButton* buttonNamed(QWidget* parent, const QString& text)
{
	for (QPushButton* button : parent->findChildren<QPushButton*>())
	{
		if (button->text().remove(QLatin1Char('&')) == text) { return button; }
	}
	return nullptr;
}

} // namespace

class OscServerMenuTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		ControlRegistry::setReady(true);
		// The offscreen platform IS a display here (GrooveMenuTest's reading): the platform plugin answers
		// "offscreen", which nobody can click on, but a message can be shown over it, so the registry is told
		// there is somebody to show State's notice to.
		ControlRegistry::instance()->setHeadless(false);
	}

	void cleanupTestCase()
	{
		osc::OscServer::stop();
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! Every test starts with no listener, so State's stopped notice is read from a fresh instance.
	void cleanup() { osc::OscServer::stop(); }

	void theMenuStartsReadsAndStopsTheServerThroughItsCommands()
	{
		QMenu menu;
		ShellCommandMenus::populateCustomise(&menu);
		const QStringList base{QStringLiteral("OSC Control Server")};
		QAction* start = menuAction(&menu, base + QStringList{QStringLiteral("Start...")});
		QAction* state = menuAction(&menu, base + QStringList{QStringLiteral("State")});
		QAction* stop = menuAction(&menu, base + QStringList{QStringLiteral("Stop")});
		QVERIFY2(start != nullptr && state != nullptr && stop != nullptr, "Customise > OSC Control Server is incomplete");
		QCOMPARE(start->property("controlCommand").toString(), QStringLiteral("osc.start"));
		QCOMPARE(state->property("controlCommand").toString(), QStringLiteral("osc.get_state"));
		QCOMPARE(stop->property("controlCommand").toString(), QStringLiteral("osc.stop"));
		QVERIFY(start->isEnabled());
		QVERIFY(osc::OscServer::instance() == nullptr);

		start->trigger();
		CommandForm* form = nullptr;
		QTRY_VERIFY_WITH_TIMEOUT((form = [] {
			for (QWidget* widget : QApplication::topLevelWidgets())
			{
				if (auto* candidate = qobject_cast<CommandForm*>(widget); candidate != nullptr && candidate->isVisible())
				{
					return candidate;
				}
			}
			return static_cast<CommandForm*>(nullptr);
		}()) != nullptr, 3000);
		QVERIFY(form->fields().contains(QStringLiteral("port")));
		QVERIFY(form->fields().contains(QStringLiteral("address")));
		QVERIFY(form->setField(QStringLiteral("port"), 0));  // any free port: the test must not collide
		QVERIFY(osc::OscServer::instance() == nullptr);  // the form alone opens nothing
		QPushButton* runButton = nullptr;
		for (QPushButton* button : form->findChildren<QPushButton*>())
		{
			if (button->text().remove(QLatin1Char('&')) == QStringLiteral("Run")) { runButton = button; }
		}
		QVERIFY(runButton != nullptr);
		QTest::mouseClick(runButton, Qt::LeftButton);
		QTRY_VERIFY_WITH_TIMEOUT(osc::OscServer::instance() != nullptr, 3000);
		const QJsonObject running = osc::OscServer::instance()->state();
		QCOMPARE(running.value(QStringLiteral("address")).toString(), QStringLiteral("127.0.0.1"));
		QCOMPARE(running.value(QStringLiteral("scope")).toString(), QStringLiteral("remote"));
		QVERIFY(running.value(QStringLiteral("port")).toInt() > 0);
		form->close();

		state->trigger();  // a read: answered, nothing changes
		QVERIFY(osc::OscServer::instance() != nullptr);
		stop->trigger();
		QVERIFY(osc::OscServer::instance() == nullptr);
		const ControlResult after = ControlRegistry::instance()->invoke(QStringLiteral("osc.get_state"));
		QCOMPARE(after.result.value(QStringLiteral("running")).toBool(), false);
	}

	//! gui-1129: the notice State floats must report the server as running and on which port. The menu shows a
	//! reply as the first eight "Label: value" lines of resultSummary (announce), read from the reply in key
	//! order; osc.get_state answers eleven fields and "running" sorts after eight of them, so the flag the entry
	//! exists for was the line that fell off the end.
	void theStateEntryReportsTheRunningServerOnItsPort()
	{
		QMenu menu(getGUI()->mainWindow());
		ShellCommandMenus::populateCustomise(&menu);
		const QStringList base{QStringLiteral("OSC Control Server")};
		QAction* start = menuAction(&menu, base + QStringList{QStringLiteral("Start...")});
		QAction* state = menuAction(&menu, base + QStringList{QStringLiteral("State")});
		QVERIFY2(start != nullptr && state != nullptr, "Customise > OSC Control Server is incomplete");
		start->trigger();
		CommandForm* form = nullptr;
		QTRY_VERIFY_WITH_TIMEOUT((form = visibleForm()) != nullptr, 3000);
		QVERIFY(form->setField(QStringLiteral("port"), 0));  // any free port: the test must not collide
		QPushButton* runButton = buttonNamed(form, QStringLiteral("Run"));
		QVERIFY(runButton != nullptr);
		QTest::mouseClick(runButton, Qt::LeftButton);
		QTRY_VERIFY_WITH_TIMEOUT(osc::OscServer::instance() != nullptr, 3000);
		const int port = osc::OscServer::instance()->state().value(QStringLiteral("port")).toInt();
		form->close();
		const QString notice = noticeOf(getGUI()->mainWindow(), state);
		QVERIFY2(notice.contains(QStringLiteral("\nRunning: yes\n")), qPrintable(notice));
		QVERIFY2(port > 0 && notice.contains(QStringLiteral("Port: %1").arg(port)), qPrintable(notice));
	}

	//! The other half of the contract: with nothing listening, State's notice must say so.
	void theStateEntryReportsAStoppedServer()
	{
		QMenu menu(getGUI()->mainWindow());
		ShellCommandMenus::populateCustomise(&menu);
		QAction* state = menuAction(&menu, {QStringLiteral("OSC Control Server"), QStringLiteral("State")});
		QVERIFY2(state != nullptr, "Customise > OSC Control Server > State is missing");
		const QString notice = noticeOf(getGUI()->mainWindow(), state);
		QVERIFY2(notice.contains(QStringLiteral("Running: no")), qPrintable(notice));
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(OscServerMenuTest)
#include "OscServerMenuTest.moc"
