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
#include <QEvent>
#include <QLabel>
#include <QMenu>
#include <QPlainTextEdit>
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

//! gui-1202: what a State entry leaves to read - the report window it opens under its own name ("commandReport"),
//! apart from the audit's own report window.
QList<QWidget*> commandReports()
{
	return getGUI()->mainWindow()->findChildren<QWidget*>(QStringLiteral("commandReport"));
}

//! The one command report window (null when there is none, or more than one).
QWidget* theCommandReport()
{
	const QList<QWidget*> found = commandReports();
	return found.size() == 1 ? found.first() : nullptr;
}

//! Every line a report shows, read the way a person copying it reads it.
QString reportText(QWidget* report)
{
	QString text;
	for (QPlainTextEdit* view : report->findChildren<QPlainTextEdit*>()) { text += view->toPlainText() + QLatin1Char('\n'); }
	return text.trimmed();
}

//! A fresh read: the earlier notices and report windows gone, so only this run's are read.
void clearNoticesAndReports()
{
	for (TextFloat* notice : getGUI()->mainWindow()->findChildren<TextFloat*>()) { delete notice; }
	for (QWidget* report : commandReports()) { delete report; }
}

//! What the notice's own timer does, without waiting for it: close() is its slot and WA_DeleteOnClose deletes it.
void closeNotices()
{
	for (TextFloat* notice : getGUI()->mainWindow()->findChildren<TextFloat*>()) { notice->close(); }
	QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

//! The report as it renders, for the run's evidence: written only when the run names a PNG. Never an assertion.
void saveReportShot(QWidget* report)
{
	const QString path = qEnvironmentVariable("ZENE_EVIDENCE_PNG");
	if (!path.isEmpty()) { report->grab().save(path, "PNG"); }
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

	//! gui-1202: State is an answer to read. The entry floats it as a notice that closes after eight seconds
	//! (src/gui/CommandRun.cpp), so the same answer must stay in a window after the notice has gone - and the answer
	//! a person came for is the *running* server's: the flag and the port it listened on. Start runs through its own
	//! form on port 0 (the kernel picks a free port, so nothing collides), State through its real entry; the notice is
	//! closed through the slot its own timer calls, so nothing here waits for a clock. The capture is taken after that
	//! close, so it shows what a person still has to read once the notice is gone.
	void theStateReportKeepsTheRunningServerAndItsPort()
	{
		QMenu menu(getGUI()->mainWindow());
		ShellCommandMenus::populateCustomise(&menu);
		const QStringList base{QStringLiteral("OSC Control Server")};
		QAction* start = menuAction(&menu, base + QStringList{QStringLiteral("Start...")});
		QAction* state = menuAction(&menu, base + QStringList{QStringLiteral("State")});
		QVERIFY2(start != nullptr && state != nullptr, "Customise > OSC Control Server is incomplete");
		clearNoticesAndReports();
		start->trigger();
		CommandForm* form = nullptr;
		QTRY_VERIFY_WITH_TIMEOUT((form = visibleForm()) != nullptr, 3000);
		QVERIFY(form->setField(QStringLiteral("port"), 0));
		QPushButton* runButton = buttonNamed(form, QStringLiteral("Run"));
		QVERIFY(runButton != nullptr);
		QTest::mouseClick(runButton, Qt::LeftButton);
		QTRY_VERIFY_WITH_TIMEOUT(osc::OscServer::instance() != nullptr, 3000);
		const int port = osc::OscServer::instance()->state().value(QStringLiteral("port")).toInt();
		QVERIFY2(port > 0, "the server did not report the port it bound");
		form->close();
		state->trigger();
		const QString notice = messagesShown(getGUI()->mainWindow());
		QVERIFY2(notice.contains(QStringLiteral("Running: yes")), qPrintable(notice));
		QWidget* report = theCommandReport();
		QVERIFY2(report != nullptr, "the running server's State left no report to read");
		closeNotices();  // what the notice's own eight-second timer does
		QVERIFY2(report->isVisible(), "the report went with the notice that carried the same answer");
		const QString text = reportText(report);
		QVERIFY2(text.contains(QStringLiteral("Running: yes")), qPrintable(text));
		QVERIFY2(text.contains(QStringLiteral("Port: %1").arg(port)), qPrintable(text));
		saveReportShot(report);
		report->close();
	}

	//! The stopped half of the same contract: with nothing listening, the report still says so after the notice is
	//! gone (the notice itself is the gui-1129 slot above).
	void theStoppedServerIsStillInTheReportAfterItsNoticeCloses()
	{
		QMenu menu(getGUI()->mainWindow());
		ShellCommandMenus::populateCustomise(&menu);
		QAction* state = menuAction(&menu, {QStringLiteral("OSC Control Server"), QStringLiteral("State")});
		QVERIFY2(state != nullptr, "Customise > OSC Control Server > State is missing");
		clearNoticesAndReports();
		state->trigger();
		QWidget* report = theCommandReport();
		QVERIFY2(report != nullptr, "State left no report to read while the server is stopped");
		closeNotices();
		QVERIFY2(report->isVisible(), "the stopped report went with the notice that carried the same answer");
		const QString text = reportText(report);
		QVERIFY2(text.contains(QStringLiteral("Running: no")), qPrintable(text));
		report->close();
	}

	//! The report window is the app's one command report: asking again updates it instead of stacking another, and it
	//! says which query it answers.
	void theStateEntryReusesItsOneReport()
	{
		QMenu menu(getGUI()->mainWindow());
		ShellCommandMenus::populateCustomise(&menu);
		QAction* state = menuAction(&menu, {QStringLiteral("OSC Control Server"), QStringLiteral("State")});
		QVERIFY2(state != nullptr, "Customise > OSC Control Server > State is missing");
		clearNoticesAndReports();
		state->trigger();
		QWidget* first = theCommandReport();
		QVERIFY2(first != nullptr, "the State entry showed no report");
		QCOMPARE(first->windowTitle(), QStringLiteral("OSC Control Server State"));
		state->trigger();
		QVERIFY2(commandReports().size() == 1, "a second State click stacked another report window");
		QVERIFY2(theCommandReport() == first, "a second State click replaced its report window");
		first->close();
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(OscServerMenuTest)
#include "OscServerMenuTest.moc"
