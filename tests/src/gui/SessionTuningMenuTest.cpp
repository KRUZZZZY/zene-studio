/*
 * SessionTuningMenuTest.cpp - Edit > Session Tuning loads a Scala scale and resets to 12-TET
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

/*! A 3-degree just scale written to a throwaway file: Load Scala Scale... (a cancelled pick loads
 *  nothing) activates the session table with that scale and the line names it; Reset to 12-TET turns
 *  it off again; Publish as MTS-ESP Master is offered exactly when the library is present.
 *
 *  cluster gui-1129: a load that is REFUSED used to leave nothing. The picker closed, the previous
 *  scale stayed (correctly), and the menu said its name again - and because this process is
 *  unattended (isUnattendedRun(), offscreen) no message box could say why. The refusal is now said
 *  in the main window's status bar, where it can be read, as ControlCommandsShell says its own
 *  refusals. Held here: the reason the registry gives is the reason the window shows, the scale
 *  that was active stays active, and a load that works still says nothing. */


#include <QtTest>

#include <QAction>
#include <QFile>
#include <QJsonObject>
#include <QMenu>
#include <QMenuBar>
#include <QStatusBar>
#include <QTemporaryDir>

#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "SessionTuningMenu.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

QJsonObject tuning()
{
	return ControlRegistry::instance()->invoke(QStringLiteral("mts.get_state"), QJsonObject{}).result;
}

QAction* item(QMenu* menu, const QString& text)
{
	for (QAction* action : menu->actions())
	{
		if (action->text() == text) { return action; }
	}
	return nullptr;
}

//! A Session Tuning entry, found through the command it declares (not by its label).
QAction* entryFor(QMenu* menu, const QString& command)
{
	for (QAction* action : menu->actions())
	{
		if (action->data().toString() == command) { return action; }
	}
	return nullptr;
}

//! Edit > Session Tuning as the product builds it, or nullptr when the build has no such menu.
QMenu* sessionTuningMenu()
{
	const QList<QAction*> menus = getGUI()->mainWindow()->menuBar()->actions();
	for (QAction* top : menus)
	{
		QMenu* menu = top->menu();
		if (menu == nullptr) { continue; }
		for (QAction* entry : menu->actions())
		{
			QMenu* submenu = entry->menu();
			if (submenu != nullptr && entryFor(submenu, QStringLiteral("mts.load_scale")) != nullptr) { return submenu; }
		}
	}
	return nullptr;
}

//! @a text written to @a name in the throwaway home; empty when the file could not be written.
QString written(const QTemporaryDir& home, const QString& name, const QByteArray& text)
{
	const QString path = home.filePath(name);
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) { return QString(); }
	file.write(text);
	return path;
}

} // namespace

class SessionTuningMenuTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr && getGUI()->mainWindow() != nullptr);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::instance()->invoke(QStringLiteral("mts.reset"), QJsonObject{});
		setSessionTuningPicker({});
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void aScaleIsLoadedAndResetFromTheMenu()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString scl = dir.filePath(QStringLiteral("ji3.scl"));
		{
			QFile file(scl);
			QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
			file.write("! ji3.scl\n3-note just scale\n3\n1/1\n5/4\n3/2\n");
		}
		QMenu parent;
		QMenu* menu = addSessionTuningMenu(&parent);
		QCOMPARE(menu->actions().first()->text(), QStringLiteral("12-TET (no session table)"));

		setSessionTuningPicker([](const QString&) { return QString(); });
		item(menu, QStringLiteral("Load Scala Scale..."))->trigger();
		QVERIFY(!tuning().value(QStringLiteral("active")).toBool());

		setSessionTuningPicker([scl](const QString& filter) { return filter.contains(QStringLiteral("scl")) ? scl : QString(); });
		item(menu, QStringLiteral("Load Scala Scale..."))->trigger();
		QVERIFY(tuning().value(QStringLiteral("active")).toBool());
		// The line carries the scale's own description line, as mts.get_state reports it.
		QCOMPARE(menu->actions().first()->text(), QStringLiteral("Scale: 3-note just scale"));

		item(menu, QStringLiteral("Reset to 12-TET"))->trigger();
		QVERIFY(!tuning().value(QStringLiteral("active")).toBool());
		QCOMPARE(menu->actions().first()->text(), QStringLiteral("12-TET (no session table)"));

		QAction* master = item(menu, QStringLiteral("Publish as MTS-ESP Master"));
		QVERIFY(master != nullptr);
		QCOMPARE(master->isEnabled(), tuning().value(QStringLiteral("mts_library")).toString() == QStringLiteral("present"));
	}

	//! gui-1129: the finding's own fixture - a count of 5 over two interval lines. The load is
	//! refused, the previous scale stays active, and the window says the reason it was refused.
	void aRefusedScaleLoadIsSaidInTheStatusBar()
	{
		QMenu* menu = sessionTuningMenu();
		QVERIFY2(menu != nullptr, "no Edit > Session Tuning menu in this build");
		const QString ji = written(m_home, QStringLiteral("ji3.scl"),
			"! ji3.scl\n3-note just scale\n3\n1/1\n5/4\n3/2\n");
		QVERIFY(!ji.isEmpty());
		QVERIFY(loadThrough(menu, ji));
		QCOMPARE(menu->actions().first()->text(), QStringLiteral("Scale: 3-note just scale"));

		const QString broken = written(m_home, QStringLiteral("broken.scl"),
			"! broken.scl\n!\nan invalid scale: the count says 5 but there are 2 lines\n 5\n!\n 100.0\n not-a-number\n");
		QVERIFY(!broken.isEmpty());
		// What the registry answers for that file, so the window is held to the SAME reason.
		const ControlResult refused = ControlRegistry::instance()->invoke(
			QStringLiteral("mts.load_scale"), {{QStringLiteral("path"), broken}});
		QVERIFY2(!refused.ok, "the fixture loaded, so this test would hold nothing");

		MainWindow* window = getGUI()->mainWindow();
		window->statusBar()->clearMessage();
		setSessionTuningPicker([broken](const QString& filter) { return filter.contains(QStringLiteral("scl")) ? broken : QString(); });
		item(menu, QStringLiteral("Load Scala Scale..."))->trigger();

		const QString message = window->statusBar()->currentMessage();
		QVERIFY2(message.contains(QStringLiteral("mts.load_scale")), qPrintable(message));
		QVERIFY2(message.contains(refused.errorMessage), qPrintable(message));
		// Refused, not half-applied: the scale that was active is still the one the line names.
		QVERIFY(tuning().value(QStringLiteral("active")).toBool());
		QCOMPARE(menu->actions().first()->text(), QStringLiteral("Scale: 3-note just scale"));
		// Evidence on request (the review screenshot): the window as the refusal left it.
		const QByteArray shot = qgetenv("SESSION_TUNING_MENU_SHOT");
		if (!shot.isEmpty()) { QVERIFY(window->grab().save(QString::fromLocal8Bit(shot))); }
	}

	//! The sibling entry: Load Keymap... goes through the same run() and is said the same way.
	void aRefusedKeymapLoadIsSaidTheSameWay()
	{
		QMenu* menu = sessionTuningMenu();
		QVERIFY2(menu != nullptr, "no Edit > Session Tuning menu in this build");
		const QString broken = written(m_home, QStringLiteral("broken.kbm"), "! broken.kbm\n0\n");
		QVERIFY(!broken.isEmpty());
		const ControlResult refused = ControlRegistry::instance()->invoke(
			QStringLiteral("mts.load_keymap"), {{QStringLiteral("path"), broken}});
		QVERIFY2(!refused.ok, "the fixture loaded, so this test would hold nothing");

		MainWindow* window = getGUI()->mainWindow();
		window->statusBar()->clearMessage();
		setSessionTuningPicker([broken](const QString& filter) { return filter.contains(QStringLiteral("kbm")) ? broken : QString(); });
		item(menu, QStringLiteral("Load Keymap..."))->trigger();

		const QString message = window->statusBar()->currentMessage();
		QVERIFY2(message.contains(QStringLiteral("mts.load_keymap")), qPrintable(message));
		QVERIFY2(message.contains(refused.errorMessage), qPrintable(message));
	}

	//! The path that works stays quiet: no failure is claimed over a load that loaded.
	void aLoadThatWorksSaysNothingInTheStatusBar()
	{
		QMenu* menu = sessionTuningMenu();
		QVERIFY2(menu != nullptr, "no Edit > Session Tuning menu in this build");
		const QString just = written(m_home, QStringLiteral("just.scl"),
			"! just.scl\n3-note just scale\n3\n1/1\n5/4\n3/2\n");
		QVERIFY(!just.isEmpty());

		MainWindow* window = getGUI()->mainWindow();
		window->statusBar()->clearMessage();
		QVERIFY(loadThrough(menu, just));

		const QString message = window->statusBar()->currentMessage();
		QVERIFY2(message.isEmpty(), qPrintable(message));
		QCOMPARE(menu->actions().first()->text(), QStringLiteral("Scale: 3-note just scale"));
	}

private:
	//! Load Scala Scale... with @a path picked; true when the session table took the scale.
	bool loadThrough(QMenu* menu, const QString& path)
	{
		setSessionTuningPicker([path](const QString& filter) { return filter.contains(QStringLiteral("scl")) ? path : QString(); });
		item(menu, QStringLiteral("Load Scala Scale..."))->trigger();
		return tuning().value(QStringLiteral("active")).toBool();
	}

	QTemporaryDir m_home;
};

QTEST_MAIN(SessionTuningMenuTest)
#include "SessionTuningMenuTest.moc"
