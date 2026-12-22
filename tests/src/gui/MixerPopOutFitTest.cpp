/*
 * MixerPopOutFitTest.cpp - the Mixer's pop-out opens wholly on the display, its master strip whole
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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 */

/*! Cluster gui-1202 (review ux05 B09, GUI sweep 050/m0-train-59): on a 1600x1000 display the Mixer, popped
 *  out of the bottom region, opened from about (242, 545) and ran past the bottom of the screen - the bottom
 *  of its master strip below the display. Shell::detachPanel sized the window from the panel's minimum size
 *  hint before it was shown; the Mixer's mode bar wraps onto a second row at the window's width, so the
 *  layout needed more height than the hint said and grew the window after it had been fitted to the screen.
 *  This drives the real application over the sweep's display (one 1600x1000 offscreen screen, made before
 *  QApplication), clicks the Mixer panel's own Pop out button, and holds the window it leaves wholly on the
 *  display - with the height its own layout asks for at the width it was given. No wall clock, no sleeps. */

#include <algorithm>

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QLayout>
#include <QScreen>
#include <QTemporaryDir>
#include <QToolButton>
#include <QtTest>

#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "MixerChannelView.h"
#include "MixerView.h"
#include "Shell.h"
#include "ShellPanel.h"
#include "Song.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! The display this test runs on: the sweep's 1600x1000 screen, made by the offscreen platform's configfile.
const char* const kDisplay = R"({"screens":[
	{"name":"display","x":0,"y":0,"width":1600,"height":1000,"logicalDpi":96,"dpr":1}]})";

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

//! What the pop-out's own layout asks for at @a width, or -1 when it has no answer for a width.
int neededHeight(QWidget* window)
{
	return window->layout() != nullptr && window->layout()->hasHeightForWidth()
		? window->heightForWidth(window->width()) : -1;
}

//! The product's own window.screenshot of @a window, when ZENE_GUI_PROOF_DIR names a folder; a no-op otherwise.
void captureProof(QWidget* window, const QString& name)
{
	const QString dir = QString::fromLocal8Bit(qgetenv("ZENE_GUI_PROOF_DIR"));
	if (dir.isEmpty() || window == nullptr) { return; }
	const QString path = QDir(dir).filePath(name);
	const ControlResult taken = ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
		{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
	qInfo() << "window.screenshot of the pop-out:" << taken.ok << path;
}

} // namespace

class MixerPopOutFitTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		if (Engine::getSong() != nullptr) { Engine::destroy(); }
	}

	//! Review ux05 B09: the Mixer, shown in the lower panel of a full-screen window on a 1600x1000 display and
	//! popped out through its own button, opens wholly on the display - and big enough for the layout it holds, so
	//! nothing is squeezed and nothing grows it off the screen after placement. Every way the sweep's window could
	//! run past the edge is checked against one capture of it as drawn.
	void aPoppedOutMixerStaysOnTheDisplay()
	{
		MainWindow* window = getGUI()->mainWindow();
		QVERIFY(window != nullptr && window->shell() != nullptr);
		window->move(0, 0);
		window->resize(1600, 1000);  // the sweep's desktop: the shell fills the display
		window->show();
		QVERIFY(QTest::qWaitForWindowExposed(window));
		Shell* shell = window->shell();
		const QString id = QStringLiteral("mixer");
		QVERIFY(shell->togglePanel(id));  // "show the Mixer in the lower panel"
		QCOMPARE(shell->panel(id)->parentWidget()->objectName(), QStringLiteral("shellBottom"));
		QToolButton* button = shell->panel(id)->findChild<QToolButton*>(QStringLiteral("panelFloat"));
		QVERIFY2(button != nullptr && button->isVisible(), "the Mixer panel's own Pop out button is not on screen");
		button->click();
		QVERIFY(shell->isDetached(id));
		QWidget* own = shell->floatingWindow(id);
		QVERIFY(own != nullptr && own->isVisible());
		own->activateWindow();
		QCoreApplication::processEvents();
		const QRect area = window->screen() != nullptr ? window->screen()->availableGeometry()
			: QGuiApplication::primaryScreen()->availableGeometry();
		const QRect shown = own->geometry();
		const int need = neededHeight(own);
		MixerChannelView* master = getGUI()->mixerView()->channelView(0);
		QVERIFY2(master != nullptr, "the Mixer's master strip is not there");
		QStringList problems;
		if (!area.contains(shown))
		{
			problems << QStringLiteral("the pop-out %1 is not wholly on the display %2").arg(spelled(shown), spelled(area));
		}
		if (master->height() < master->minimumSizeHint().height())
		{
			problems << QStringLiteral("the master strip is squeezed to %1 px where it asks for %2: its bottom is cut")
				.arg(master->height()).arg(master->minimumSizeHint().height());
		}
		if (need > shown.height())
		{
			problems << QStringLiteral("the pop-out is %1 px tall where its layout asks for %2 px at %3 wide "
				"(its minimum size hint is %4), so it is squeezed now and grown off the display where the platform "
				"applies the size").arg(shown.height()).arg(need).arg(shown.width())
				.arg(QRect(QPoint(0, 0), own->minimumSizeHint()).height());
		}
		QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QStringLiteral("; "))));
		captureProof(own, QStringLiteral("mixer-pop-out.png"));
	}

private:
	QTemporaryDir m_home;
};

int main(int argc, char** argv)
{
	// The sweep's display before the platform is chosen: the offscreen plugin's configfile makes the screen the
	// finding was reported on, so its 1600x1000 geometry is what the pop-out is fitted to.
	QTemporaryDir display;
	if (!display.isValid()) { return 1; }
	const QString config = writeScreens(display, kDisplay);
	if (config.isEmpty()) { return 1; }
	qputenv("QT_QPA_PLATFORM", "offscreen:configfile=" + config.toLocal8Bit());
	QApplication app(argc, argv);
	MixerPopOutFitTest test;
	return QTest::qExec(&test, argc, argv);
}

#include "MixerPopOutFitTest.moc"
