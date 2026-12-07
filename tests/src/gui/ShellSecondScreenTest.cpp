/*
 * ShellSecondScreenTest.cpp - a panel dragged onto another monitor opens there, fitted to that monitor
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
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

/*! Review round 2 of cluster gui-1129-session-a-accessibility-knob-keyboard: the pop-out fit (Shell::detachPanel)
 *  first asked the shell which screen it was on, so a panel dragged onto a second monitor was pulled back onto the
 *  shell's monitor instead of opening at the drop. A drop (and a restored layout place) selects the screen under its
 *  own rectangle now; a plain pop-out still fits the shell's screen - the bottom-region mixer case the fit exists
 *  for. Both are driven here over TWO real screens: the offscreen platform's configfile (screens 800x800, "one" at
 *  0,0 and "two" at 900,0, a 100 px gap between), written before QApplication so the platform makes them. No wall clock, no sleeps. */

#include <algorithm>

#include <QApplication>
#include <QFile>
#include <QGuiApplication>
#include <QScreen>
#include <QTemporaryDir>
#include <QToolButton>
#include <QtTest>

#include "ConfigManager.h"
#include "Shell.h"
#include "ShellPanel.h"
#include "ShellTearOff.h"

using namespace lmms::gui;

namespace
{

//! The offscreen platform's screen layout this test runs on: two 800x800 screens side by side, a 100 px gap between.
const char* const kTwoScreens = R"({"screens":[
	{"name":"one","x":0,"y":0,"width":800,"height":800,"logicalDpi":96,"dpr":1},
	{"name":"two","x":900,"y":0,"width":800,"height":800,"logicalDpi":96,"dpr":1}]})";

//! Writes @a json into @a dir and returns the path the platform option names, empty on failure.
QString writeScreens(const QTemporaryDir& dir, const char* json)
{
	const QString path = dir.filePath(QStringLiteral("screens.json"));
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly)) { return QString(); }
	file.write(json);
	return file.isOpen() ? path : QString();
}

//! @a value held between @a low and @a high, where a window wider than the area keeps @a low.
int held(int value, int low, int high) { return std::clamp(value, low, std::max(low, high)); }

//! The top-left a rectangle of @a size takes in @a area under the pop-out's rule: moved in as little as it takes.
QPoint fittedPlace(const QPoint& wanted, const QSize& size, const QRect& area)
{
	return {held(wanted.x(), area.left(), area.right() + 1 - size.width()),
		held(wanted.y(), area.top(), area.bottom() + 1 - size.height())};
}

//! A shell with a plain widget mounted in every panel, shown at @a size.
struct World
{
	Shell shell;

	explicit World(QSize size = QSize(640, 480))
	{
		for (const ShellPanelSpec& spec : ShellLayout::panels())
		{
			auto* w = new QWidget;
			w->setObjectName(QStringLiteral("content_") + spec.id);
			shell.mount(spec.id, w);
		}
		shell.resize(size);
		shell.show();
	}
};

ShellTearOff* tearOffOf(ShellPanel* frame)
{
	return frame->header()->findChild<ShellTearOff*>();
}

//! Where a header is held while it is dragged: the same grip ShellTest uses, and the drop is placed by it.
const QPoint kGrip(60, 10);

} // namespace

class ShellSecondScreenTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QCOMPARE(QGuiApplication::screens().size(), 2);
		for (const QScreen* screen : QGuiApplication::screens())
		{
			if (screen->name() == QLatin1String("one")) { m_one = screen->availableGeometry(); }
			if (screen->name() == QLatin1String("two")) { m_two = screen->availableGeometry(); }
		}
		QVERIFY2(!m_one.isEmpty() && !m_two.isEmpty(), "the two offscreen screens named one and two are not there");
		QVERIFY2(!m_one.intersects(m_two), "the two screens overlap: the test cannot tell them apart");
	}

	void init()
	{
		// A first-run layout: no persisted ui/shell.layout and no personal layout to restore panels from.
		lmms::ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("shell.layout"), QString());
		lmms::ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("shell.personal"), QString());
	}

	//! The reviewer's regression: a panel dragged onto the second monitor opens THERE, fitted to that monitor's
	//! available area - not pulled back onto the shell's monitor.
	void aPanelDroppedOnTheSecondScreenOpensThere()
	{
		World world;
		QVERIFY(QTest::qWaitForWindowExposed(&world.shell));
		const QString id = QStringLiteral("inspector");
		ShellPanel* frame = world.shell.panel(id);
		ShellTearOff* tear = tearOffOf(frame);
		QVERIFY(tear != nullptr);
		const QPoint start = frame->header()->mapToGlobal(kGrip);
		tear->press(start, kGrip);
		tear->move(start + QPoint(20, 0));  // past the drag distance, still on the header
		QCOMPARE(tear->drag(), ShellTearOff::Drag::Tearing);
		const QPoint drop(m_two.left() + 120, m_two.top() + 120);
		tear->move(drop);
		QVERIFY(tear->previewText().contains(QStringLiteral("Release to float")));
		tear->release(drop);
		QVERIFY(world.shell.isDetached(id));
		QWidget* own = world.shell.floatingWindow(id);
		QVERIFY(own != nullptr && own->isVisible());
		const QRect shown = own->geometry();
		QVERIFY2(m_two.contains(shown), qPrintable(QStringLiteral("the pop-out %1,%2 %3x%4 went to the shell's screen, "
			"not the second screen %5,%6 %7x%8 it was dropped on")
			.arg(shown.x()).arg(shown.y()).arg(shown.width()).arg(shown.height())
			.arg(m_two.x()).arg(m_two.y()).arg(m_two.width()).arg(m_two.height())));
		QCOMPARE(shown.topLeft(), fittedPlace(drop - kGrip, shown.size(), m_two));
	}

	void aPanelDroppedAtTheFarEdgeStaysOnTheSecondScreen()
	{
		World world;
		QVERIFY(QTest::qWaitForWindowExposed(&world.shell));
		ShellPanel* frame = world.shell.panel(QStringLiteral("inspector"));
		ShellTearOff* tear = tearOffOf(frame);
		QVERIFY(tear != nullptr);
		const QPoint start = frame->header()->mapToGlobal(kGrip);
		tear->press(start, kGrip);
		tear->move(start + QPoint(20, 0));
		QCOMPARE(tear->drag(), ShellTearOff::Drag::Tearing);
		const QPoint drop(m_two.right() - 10, m_two.top() + 120);
		tear->move(drop);
		QVERIFY(tear->previewText().contains(QStringLiteral("Release to float")));
		tear->release(drop);
		QVERIFY(world.shell.isDetached(QStringLiteral("inspector")));
		QWidget* own = world.shell.floatingWindow(QStringLiteral("inspector"));
		QVERIFY(own != nullptr && own->isVisible());
		QVERIFY2(m_two.contains(own->geometry()), "the panel did not open on the screen containing the drop");
		QCOMPARE(own->geometry().topLeft(), fittedPlace(drop - kGrip, own->size(), m_two));
	}

	//! A drop in the gap between the screens, where no screen is under the pointer (screenAt() is null): the pop-out
	//! still opens wholly on one of the two screens, never half off both.
	void aPanelDroppedInTheGapBetweenScreensStillOpensOnAScreen()
	{
		World world;
		QVERIFY(QTest::qWaitForWindowExposed(&world.shell));
		const QString id = QStringLiteral("inspector");
		ShellPanel* frame = world.shell.panel(id);
		ShellTearOff* tear = tearOffOf(frame);
		QVERIFY(tear != nullptr);
		const QPoint drop((m_one.right() + m_two.left()) / 2, m_one.top() + 120);
		QVERIFY2(QGuiApplication::screenAt(drop) == nullptr, "the drop point is on a screen: the gap case is not driven");
		const QPoint start = frame->header()->mapToGlobal(kGrip);
		tear->press(start, kGrip);
		tear->move(start + QPoint(20, 0));
		QCOMPARE(tear->drag(), ShellTearOff::Drag::Tearing);
		tear->move(drop);
		tear->release(drop);
		QVERIFY(world.shell.isDetached(id));
		QWidget* own = world.shell.floatingWindow(id);
		QVERIFY(own != nullptr && own->isVisible());
		const QRect shown = own->geometry();
		QVERIFY2(m_one.contains(shown) || m_two.contains(shown), qPrintable(QStringLiteral("the pop-out %1,%2 %3x%4 "
			"hangs over the gap: it lies on neither screen").arg(shown.x()).arg(shown.y()).arg(shown.width())
			.arg(shown.height())));
	}

	//! The case the fit was written for, kept: a Mixer popped out of the bottom region - its dock's place leaves no
	//! room below it - opens wholly on the shell's own screen, never dragged to the second one.
	void aBottomPopOutStillFitsTheShellsScreen()
	{
		World world(QSize(640, 1000));  // the shell is taller than its screen, as the sweep's window was
		QVERIFY(QTest::qWaitForWindowExposed(&world.shell));
		QVERIFY(world.shell.screen() != nullptr);
		QCOMPARE(world.shell.screen()->name(), QStringLiteral("one"));  // the shell is on screen "one"
		const QString id = QStringLiteral("mixer");
		QVERIFY(world.shell.togglePanel(id));  // "show the Mixer in the middle, lower panel"
		QCOMPARE(world.shell.panel(id)->parentWidget()->objectName(), QStringLiteral("shellBottom"));
		const QPoint was = world.shell.panel(id)->mapToGlobal(QPoint(0, 0));
		QToolButton* button = world.shell.panel(id)->findChild<QToolButton*>(QStringLiteral("panelFloat"));
		QVERIFY(button != nullptr);
		button->click();
		QVERIFY(world.shell.isDetached(id));
		QWidget* own = world.shell.floatingWindow(id);
		QVERIFY(own != nullptr && own->isVisible());
		const QRect shown = own->geometry();
		QVERIFY2(m_one.contains(shown), qPrintable(QStringLiteral("the pop-out %1,%2 %3x%4 is not wholly on the "
			"shell's screen %5,%6 %7x%8").arg(shown.x()).arg(shown.y()).arg(shown.width()).arg(shown.height())
			.arg(m_one.x()).arg(m_one.y()).arg(m_one.width()).arg(m_one.height())));
		QCOMPARE(shown.topLeft(), fittedPlace(was, shown.size(), m_one));
	}

private:
	QRect m_one;
	QRect m_two;
};

int main(int argc, char** argv)
{
	// Two real screens before the platform is chosen: the offscreen plugin's configfile makes one per entry, so the
	// drop-on-another-monitor case is exercised without a second physical monitor and without a window manager.
	QTemporaryDir screens;
	if (!screens.isValid()) { return 1; }
	const QString config = writeScreens(screens, kTwoScreens);
	if (config.isEmpty()) { return 1; }
	qputenv("QT_QPA_PLATFORM", "offscreen:configfile=" + config.toLocal8Bit());
	QApplication app(argc, argv);
	ShellSecondScreenTest test;
	return QTest::qExec(&test, argc, argv);
}

#include "ShellSecondScreenTest.moc"
