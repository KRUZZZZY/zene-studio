/*
 * MainWindowScreenFitTest.cpp - the main window never needs more room than the screen it opens on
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
 * License along with this program (see COPYING);
 * if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 */
/*! GUI sweep 050/m0-train-61 (cluster gui-1203-session-b-accessible-mode-large-targets): with accessible mode on,
 *  the main window opened 1600x1055 on a 1600x1000 display and its bottom controls were cut by the lower edge. The
 *  window is asked for at its working size, but Qt never makes a window smaller than its layout minimum - and in
 *  accessible mode the shell's minimum (its 44 px targets, the region tabs and the docked note editor) came out
 *  taller than the display, so the window grew past the edge instead of staying on it. The window must never need
 *  more room than the screen it opens on: past the screen its panels squeeze, the window does not.
 *
 *  This drives the REAL application in accessible mode and asks the window for exactly the display it is on. No
 *  wall clock, no sleeps: the screen comes from the offscreen platform's own configfile, written before
 *  QApplication - a 1366x768 laptop display, where the same layout minimum does not fit either. Qt 5's offscreen
 *  plugin ignores that option and supplies its own 800x600 screen, so the test READS the display's geometry
 *  instead of assuming a size: the rules it holds are the same on both toolkits and on any screen. */

#include <QApplication>
#include <QCoreApplication>
#include <QFile>
#include <QGuiApplication>
#include <QRect>
#include <QScreen>
#include <QSize>
#include <QStringList>
#include <QTemporaryDir>
#include <QWidget>
#include <QtTest>

#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "Song.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! The display this test runs on: a 1366x768 laptop screen, made by the offscreen platform's configfile.
const char* const kDisplay = R"({"screens":[
	{"name":"laptop","x":0,"y":0,"width":1366,"height":768,"logicalDpi":96,"dpr":1}]})";

//! Writes @a json into @a dir and returns the path the platform option names, empty on failure.
QString writeScreens(const QTemporaryDir& dir, const char* json)
{
	const QString path = dir.filePath(QStringLiteral("screens.json"));
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly)) { return QString(); }
	file.write(json);
	return file.isOpen() ? path : QString();
}

//! @a rect as "x,y wxh" - every geometry failure below is read against the plain numbers.
QString spelled(const QRect& rect)
{
	return QStringLiteral("%1,%2 %3x%4").arg(rect.x()).arg(rect.y()).arg(rect.width()).arg(rect.height());
}

} // namespace

class MainWindowScreenFitTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		// The start after the choice, as a restart makes it: accessible mode in the config before anything reads
		// appearance::startedWith() (ConfigManager's file, then startGui's own load of the same file).
		ConfigManager::inst()->loadConfigFile(m_home.filePath(QStringLiteral("zene.xml")));
		ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("density"), QStringLiteral("accessible"));
		ConfigManager::inst()->saveConfigFile();
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		// The window is shown once here, so the offscreen platform's own working-size growth (Shell::showEvent gives
		// an agent's instance 1600x1000 to look at) is spent before the measurement below, which is a resize.
		getGUI()->mainWindow()->show();
		QVERIFY(QTest::qWaitForWindowExposed(getGUI()->mainWindow()));
		QCoreApplication::processEvents();
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		if (Engine::getSong() != nullptr) { Engine::destroy(); }
	}

	//! The window asked for the whole display must be the whole display and not a pixel more: Qt grows a window
	//! to its minimum, and accessible mode's minimum (the shell's targets, its region tabs and the docked note
	//! editor) is taller than a short screen - the sweep's 1600x1055 window on a 1000 px display, footer cut.
	void theWindowAtTheScreensSizeStaysOnTheScreen()
	{
		MainWindow* window = getGUI()->mainWindow();
		QVERIFY(window != nullptr);
		const QScreen* screen = window->screen() != nullptr ? window->screen() : QGuiApplication::primaryScreen();
		QVERIFY2(screen != nullptr, "the window is on no screen, so the room it has cannot be measured");
		// The display the window is on, whatever it is: the 1366x768 one this test asks the offscreen platform for
		// (Qt 6), or the 800x600 screen Qt 5's offscreen plugin supplies instead. Both are shorter than what
		// accessible mode's layout needs, which is the defect.
		const QRect room = screen->availableGeometry();
		QVERIFY2(!room.isEmpty(), "the window's display has no room");

		window->move(room.topLeft());
		window->resize(room.size());  // what a maximised start, or a person dragging the edge to the screen, asks for
		QCoreApplication::processEvents();

		QStringList problems;
		const QSize needs = window->minimumSizeHint();
		if (!room.contains(QRect(QPoint(0, 0), needs)))
		{
			problems << QStringLiteral("the window needs %1x%2 at least, more than the %3x%4 display has")
				.arg(needs.width()).arg(needs.height()).arg(room.width()).arg(room.height());
		}
		// The window itself - the client the sweep's window listing reported as 1600x1055 on a 1600x1000 display -
		// never past the display it opens on, and its top edge on the display. A platform that draws a frame round
		// the client adds it outside these numbers (the sweep's window manager had none).
		const QRect shown = window->geometry();
		if (shown.width() > room.width() || shown.height() > room.height())
		{
			problems << QStringLiteral("the window is %1 on the %2 display, so the %3 px below the lower edge is cut")
				.arg(spelled(shown), spelled(room)).arg(qMax(0, shown.height() - room.height()));
		}
		if (shown.left() < room.left() || shown.top() < room.top())
		{
			problems << QStringLiteral("the window's top left %1,%2 is above or left of the %3 display")
				.arg(shown.left()).arg(shown.top()).arg(spelled(room));
		}
		QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QStringLiteral("; "))));
	}

private:
	QTemporaryDir m_home;
};

int main(int argc, char** argv)
{
	// The laptop display before the platform is chosen: the offscreen plugin's configfile makes the screen this
	// test fits the window to, so the numbers below are that screen's, whatever the box running the test has.
	QTemporaryDir display;
	if (!display.isValid()) { return 1; }
	const QString config = writeScreens(display, kDisplay);
	if (config.isEmpty()) { return 1; }
	qputenv("QT_QPA_PLATFORM", "offscreen:configfile=" + config.toLocal8Bit());
	QApplication app(argc, argv);
	MainWindowScreenFitTest test;
	return QTest::qExec(&test, argc, argv);
}

#include "MainWindowScreenFitTest.moc"
