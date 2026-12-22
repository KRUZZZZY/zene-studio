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
 *  0,0 and "two" at 900,0, a 100 px gap between), written before QApplication so the platform makes them. No wall clock, no sleeps.
 *
 *  Cluster new-p17-188 (theme 22): a tool window's remembered place names the screen it was left on. When that
 *  screen is gone and no connected screen holds the saved window centre, the window opens on the CONNECTED SCREEN
 *  NEAREST that centre - never on the primary one (ToolWindowMemory.h, MainWindowGeometry.h). Driven here over the
 *  same two screens, through the real View > Project Notes entry (MainWindow::floatingWindowActions) and through
 *  mainwindowgeometry::placement, the main window's place, which calls the same toolwindows::screenFor. */

#include <algorithm>

#include <QAction>
#include <QApplication>
#include <QFile>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QDir>
#include <QPixmap>
#include <QScopeGuard>
#include <QScreen>
#include <QTemporaryDir>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtTest>

#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "ControllerRackView.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "MainWindowGeometry.h"
#include "ProjectNotes.h"
#include "Shell.h"
#include "ShellPanel.h"
#include "ShellTearOff.h"
#include "SubWindow.h"
#include "ToolWindowMemory.h"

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

//! Room the product keeps above a placed window for its title bar (ToolWindowMemory.cpp's kTitleRoom).
constexpr int kTitleRoom = 32;

//! A saved place: the screen it named and the rectangle the window had there.
QJsonObject placeOn(const QString& screen, const QRect& rect)
{
	return {{QStringLiteral("screen"), screen}, {QStringLiteral("x"), rect.x()},
		{QStringLiteral("y"), rect.y()}, {QStringLiteral("width"), rect.width()},
		{QStringLiteral("height"), rect.height()}};
}

//! What the tool-window memory keeps for the project notes: {"project_notes": place} (toolwindows::remembered).
QString notesPlace(const QString& screen, const QRect& rect)
{
	return QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("project_notes"), placeOn(screen, rect)}})
		.toJson(QJsonDocument::Compact));
}

//! The real View menu's Project Notes entry: the QAction MainWindow::floatingWindowActions puts in the menu.
QAction* projectNotesEntry(MainWindow* window)
{
	for (QAction* action : window->findChildren<QAction*>())
	{
		if (action->property("floatingWindow").toString() != QLatin1String("project_notes")) { continue; }
		for (QMenu* menu : window->findChildren<QMenu*>())
		{
			if (menu->actions().contains(action)) { return action; }
		}
	}
	return nullptr;
}

//! The room a window may use on @a screen: the product's rule (toolwindows::fitted, title room kept above it).
QRect roomOn(const QScreen* screen) { return screen->availableGeometry().adjusted(0, kTitleRoom, 0, 0); }

//! The two screens as one desktop: the offscreen platform draws children of a screen in that screen and has no
//! compositor, but one grab of the union of both screens renders a window at its global place on either (probed
//! in this session), which is what a person sees across the two monitors.
QPixmap desktopImage(QScreen* screen, const QRect& desktop)
{
	return screen->grabWindow(0, desktop.x(), desktop.y(), desktop.width(), desktop.height());
}

} // namespace

class ShellSecondScreenTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QCOMPARE(QGuiApplication::screens().size(), 2);
		for (QScreen* screen : QGuiApplication::screens())
		{
			if (screen->name() == QLatin1String("one")) { m_oneScreen = screen; m_one = screen->availableGeometry(); }
			if (screen->name() == QLatin1String("two")) { m_twoScreen = screen; m_two = screen->availableGeometry(); }
		}
		QVERIFY2(!m_one.isEmpty() && !m_two.isEmpty(), "the two offscreen screens named one and two are not there");
		QVERIFY2(!m_one.intersects(m_two), "the two screens overlap: the test cannot tell them apart");
		// The real application for the tool-window slots (new-p17-188): the View menu's entries are its own.
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		QVERIFY(getGUI()->mainWindow() != nullptr);
		lmms::ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		lmms::ControlRegistry::setReady(false);
		lmms::Engine::destroy();
	}

	void init()
	{
		// A first-run layout: no persisted ui/shell.layout and no personal layout to restore panels from.
		lmms::ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("shell.layout"), QString());
		lmms::ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("shell.personal"), QString());
		// No tool window was placed before this case (new-p17-188): its own saved place is written by the case.
		lmms::ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("tools.geometry"), QString());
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

	//! new-p17-188: the notes were left on a monitor that is gone, 200 px right of screen "two", so no connected
	//! screen holds their centre and "two" is the nearest. The real View > Project Notes entry brings them back on
	//! "two", fitted there - not on the primary screen.
	void aToolWindowOnARemovedMonitorOpensOnTheNearestScreen()
	{
		const QRect was(m_twoScreen->geometry().right() + 200, m_twoScreen->geometry().top() + 160, 420, 320);
		QVERIFY2(QGuiApplication::screenAt(was.center()) == nullptr, "the saved centre is on a screen: the fallback is not driven");
		lmms::ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("tools.geometry"),
			notesPlace(QStringLiteral("HDMI-3"), was));
		QAction* entry = projectNotesEntry(getGUI()->mainWindow());
		QVERIFY2(entry != nullptr, "the View menu has no Project Notes entry");
		entry->trigger();
		QWidget* notes = getGUI()->getProjectNotes();
		QVERIFY(notes != nullptr && notes->isVisible() && notes->isWindow());
		QVERIFY(QTest::qWaitForWindowExposed(notes));
		// Evidence, not an assertion: the two screens as one desktop, the window at the place it took.
		shoot();
		QScreen* landed = QGuiApplication::screenAt(notes->geometry().center());
		QVERIFY2(landed != nullptr, "the window opened outside every screen");
		QCOMPARE(landed, m_twoScreen);
		QCOMPARE(notes->geometry(), toolwindows::fitted(was, roomOn(m_twoScreen)));
	}

	//! The rule itself: no connected screen holds the centre, so the nearest one is chosen - never the primary.
	void theNearestConnectedScreenWinsOverThePrimary()
	{
		const QPoint was = m_twoScreen->geometry().topRight() + QPoint(150, 300);
		QVERIFY(QGuiApplication::screenAt(was) == nullptr);
		QCOMPARE(toolwindows::screenFor(QStringLiteral("a monitor that was unplugged"), was), m_twoScreen);
		QCOMPARE(toolwindows::screenFor(QString(), was), m_twoScreen);  // no name at all: the same fallback
	}

	//! A screen that is still connected is used before any neighbour, and a centre under a screen opens there.
	void aConnectedScreenIsUsedBeforeItsNeighbour()
	{
		const QPoint overOne = m_oneScreen->geometry().center();
		QCOMPARE(toolwindows::screenFor(QStringLiteral("two"), overOne), m_twoScreen);  // the remembered screen wins
		QCOMPARE(toolwindows::screenFor(QStringLiteral("HDMI-3"), overOne), m_oneScreen);  // the screen under it
	}

	//! The rule does not always pick the non-primary screen: a centre beside "one" opens on "one".
	void aPlaceNearerThePrimaryStillUsesThePrimary()
	{
		const QPoint beside = m_oneScreen->geometry().topLeft() + QPoint(-240, 120);
		QVERIFY(QGuiApplication::screenAt(beside) == nullptr);
		QCOMPARE(toolwindows::screenFor(QStringLiteral("HDMI-3"), beside), m_oneScreen);
	}

	//! The main window's remembered place is placed by the same function (mainwindowgeometry::placement): a place
	//! left over a monitor that is gone is fitted into the nearest connected screen, not the primary.
	void theMainWindowsPlaceTakesTheSameNearestScreen()
	{
		const QRect was(m_twoScreen->geometry().right() + 300, m_twoScreen->geometry().top() + 200, 360, 260);
		QVERIFY(QGuiApplication::screenAt(was.center()) == nullptr);
		QJsonObject saved = placeOn(QStringLiteral("DP-9"), was);
		saved.insert(QStringLiteral("maximized"), false);
		const QRect placed = mainwindowgeometry::placement(saved);
		QCOMPARE(placed, toolwindows::fitted(was, roomOn(m_twoScreen)));
		QVERIFY2(!m_oneScreen->availableGeometry().contains(placed), "the main window was placed on the primary screen");
	}

	//! new-p10-430: a tool window's geometry must be remembered whichever way it becomes a top-level
	//! window. floatOut() promotes the content itself (Qt::Window) and then remembers it, so the normal
	//! toggle path works; the legacy detach() path also promotes the content to Qt::Window but never
	//! remembered it, so a tool detached that way (window.detach_all / the detach button /
	//! detachbehavior=detached, float-outside off) lost every move. Detach the real rack frame, move
	//! the window, and the remembered place must follow it; hiding must not store.
	void aDetachedToolWindowIsRemembered()
	{
		QWidget* rack = getGUI()->getControllerRackView();
		QVERIFY(rack != nullptr);
		auto* frame = dynamic_cast<SubWindow*>(rack->parentWidget());
		QVERIFY(frame != nullptr);  // the SubWindow the floating editor lives in

		const bool wasFloating = SubWindow::floatsOutsideWorkspace();
		SubWindow::setFloatOutsideWorkspace(false);
		const auto restoreFloat = qScopeGuard([&] { SubWindow::setFloatOutsideWorkspace(wasFloating); });
		Q_UNUSED(restoreFloat);

		rack->hide();
		QCoreApplication::processEvents();
		QVERIFY(!rack->isVisible());
		QVERIFY(toolwindows::remembered().isEmpty());

		frame->detach();  // the legacy path: setWindowFlags(Qt::Window) with no remember() call
		QVERIFY2(rack->isWindow(), "detach() did not promote the rack to its own window");
		rack->show();
		QCoreApplication::processEvents();
		QTRY_VERIFY(rack->isWindow() && rack->isVisible());

		const QPoint wanted(140, 120);
		const QSize wantedSize(360, 260);
		rack->move(wanted);
		rack->resize(wantedSize);
		QCoreApplication::processEvents();
		QCOMPARE(rack->pos(), wanted);
		// The rack's layout may hold it a few pixels wider than asked; what matters is that the
		// remembered place carries the size the window actually took, not the request.
		QVERIFY2(rack->size().width() >= wantedSize.width() - 20 && rack->size().width() <= wantedSize.width() + 20,
			qPrintable(QStringLiteral("the rack took %1x%2, wanted %3x%4")
				.arg(rack->width()).arg(rack->height()).arg(wantedSize.width()).arg(wantedSize.height())));
		QCOMPARE(rack->height(), wantedSize.height());

		// store() records geometry() (what placeRemembered() feeds back to setGeometry), which can
		// sit a frame-width off the move target; compare against the window's own geometry.
		const QRect taken = rack->geometry();
		const QJsonObject place = toolwindows::remembered().value(QStringLiteral("controller_rack")).toObject();
		QVERIFY2(!place.isEmpty(), "the detached rack's move was never remembered");
		QCOMPARE(place.value(QStringLiteral("x")).toInt(), taken.x());
		QCOMPARE(place.value(QStringLiteral("y")).toInt(), taken.y());
		QCOMPARE(place.value(QStringLiteral("width")).toInt(), taken.width());
		QCOMPARE(place.value(QStringLiteral("height")).toInt(), taken.height());
		// Evidence beside the assertions: the whole desktop, so the rack's saved position is visible.
		shootDesktop(QStringLiteral("detached-rack.png"));

		// Hiding must not store: a hidden window's geometry is not a place to come back to.
		rack->hide();
		rack->move(wanted + QPoint(300, 200));
		QCoreApplication::processEvents();
		const QJsonObject afterHide = toolwindows::remembered().value(QStringLiteral("controller_rack")).toObject();
		QCOMPARE(afterHide.value(QStringLiteral("x")).toInt(), taken.x());
		QCOMPARE(afterHide.value(QStringLiteral("y")).toInt(), taken.y());

		// Re-detaching must restore the saved place (new-p10-430 round 2): reattach, move the rack
		// somewhere else inside the frame so the MDI-derived spot differs, detach again, and the
		// window must come back at the saved geometry - fitted, exactly as floatOut restores it.
		frame->attach();
		QCoreApplication::processEvents();
		QVERIFY(!rack->isWindow());
		rack->move(QPoint(30, 30));
		QCoreApplication::processEvents();
		frame->detach();
		QCoreApplication::processEvents();
		QVERIFY2(rack->isWindow(), "the second detach() did not promote the rack again");
		rack->show();
		QCoreApplication::processEvents();
		QTRY_VERIFY(rack->isWindow() && rack->isVisible());
		const QRect savedRect(place.value(QStringLiteral("x")).toInt(), place.value(QStringLiteral("y")).toInt(),
			place.value(QStringLiteral("width")).toInt(), place.value(QStringLiteral("height")).toInt());
		const QScreen* savedScreen = m_oneScreen->name() == place.value(QStringLiteral("screen")).toString()
			? m_oneScreen : m_twoScreen;
		QCOMPARE(rack->geometry(), toolwindows::fitted(savedRect, roomOn(savedScreen)));
		shootDesktop(QStringLiteral("redetached-rack.png"));

		// Leave the rack hidden: the next test starts from a clean frame.
		frame->attach();
		rack->hide();
		frame->hide();
		QCoreApplication::processEvents();
		QVERIFY(!rack->isVisible());
	}

	//! new-p10-430: the watcher must observe the actual top-level window. The finding's case: a listed
	//! tool's content reparented into a window wrapper - the content is no longer a window, so its own
	//! Move/Resize are not the window's, and a filter installed on the content that gates on isWindow()
	//! stores nothing when the wrapper moves. Remember the real rack, reparent it into a fresh
	//! Qt::Window wrapper, move the wrapper, and the remembered place must follow the wrapper.
	void aToolInAWindowWrapperIsRemembered()
	{
		QWidget* rack = getGUI()->getControllerRackView();
		QVERIFY(rack != nullptr);

		toolwindows::remember(rack);
		QVERIFY(rack->findChild<QObject*>(QStringLiteral("zeneToolGeometry"), Qt::FindDirectChildrenOnly) != nullptr);

		// The rack's QMdiSubWindow frame must be out of the picture first: while it still holds the
		// rack as its widget, showing the rack re-runs floatOut() (measured: floatOut's flags
		// reappear). Dropping the link (the ShellFloating pattern, where the content's old parent
		// is gone for good) is what puts it in a wrapper for good.
		auto* frame = dynamic_cast<SubWindow*>(rack->parentWidget());
		QVERIFY(frame != nullptr);
		QPointer<SubWindow> frameGuard = frame;
		rack->hide();
		QCoreApplication::processEvents();
		frame->setWidget(nullptr);
		QCoreApplication::processEvents();
		QVERIFY(frame->widget() == nullptr);
		frame->hide();
		QCoreApplication::processEvents();

		auto* wrapper = new QWidget(nullptr, Qt::Window);
		wrapper->setObjectName(QStringLiteral("toolWrapper"));
		QPointer<QWidget> guard = wrapper;
		// The content becomes a plain child of the wrapper: it is no longer a window itself, and
		// the wrapper is the window whose geometry matters. The flag strip must follow the
		// reparenting: on a parentless widget setWindowFlags re-adds Qt::Window, so stripping
		// first would leave the rack its own window (probed this session).
		rack->setParent(wrapper);
		auto rackFlags = rack->windowFlags();
		rackFlags &= ~Qt::Window;
		rack->setWindowFlags(rackFlags);
		QVERIFY(!rack->isWindow());
		// ShellFloating's pattern: a layout holds the child in a window wrapper. The wrapper
		// shows first, so showing the child inside a visible window does not re-promote it.
		auto* box = new QVBoxLayout(wrapper);
		box->setContentsMargins(0, 0, 0, 0);
		box->addWidget(rack);
		wrapper->resize(480, 340);
		wrapper->show();
		rack->show();
		QCoreApplication::processEvents();
		QTRY_VERIFY(wrapper->isVisible() && rack->isVisible());
		QCOMPARE(rack->window(), wrapper);

		const QPoint wanted(180, 150);
		wrapper->move(wanted);
		QCoreApplication::processEvents();
		QCOMPARE(wrapper->pos(), wanted);

		const QRect taken = wrapper->geometry();
		const QJsonObject place = toolwindows::remembered().value(QStringLiteral("controller_rack")).toObject();
		QVERIFY2(!place.isEmpty(), "the wrapper's move was never remembered for the rack inside it");
		QCOMPARE(place.value(QStringLiteral("x")).toInt(), taken.x());
		QCOMPARE(place.value(QStringLiteral("y")).toInt(), taken.y());
		QCOMPARE(place.value(QStringLiteral("width")).toInt(), taken.width());
		QCOMPARE(place.value(QStringLiteral("height")).toInt(), taken.height());
		shootDesktop(QStringLiteral("wrapped-rack.png"));

		// Clean up: hide and destroy the wrapper, put the rack back in its frame, and hide it.
		wrapper->hide();
		rack->setParent(nullptr);
		delete guard.data();
		QCoreApplication::processEvents();
		QVERIFY(guard.isNull());
		if (!frameGuard.isNull()) { frameGuard.data()->setWidget(rack); }
		rack->hide();
		if (!frameGuard.isNull()) { frameGuard.data()->hide(); }
		QCoreApplication::processEvents();
	}

private:
	//! Evidence, behind an env var so it never decides the result: $ZENE_TOOL_WINDOW_SHOT is the two screens as one
	//! desktop PNG, screen "one" on the left and "two" on the right - where the window opened is visible in it.
	void shoot()
	{
		const QString path = qEnvironmentVariable("ZENE_TOOL_WINDOW_SHOT");
		if (path.isEmpty()) { return; }
		const QRect desktop = m_oneScreen->geometry().united(m_twoScreen->geometry());
		QVERIFY2(desktopImage(m_twoScreen, desktop).save(path, "PNG"), qPrintable(path));
	}

	//! The whole desktop (both screens as one picture, the same grab `desktopImage` makes), only when
	//! $ZENE_GUI_PROOF_DIR names a folder; a no-op otherwise. A window-only crop cannot show where on
	//! the desktop the tool window sits, which is the behaviour under test (new-p10-430 round 2), so the
	//! capture keeps the desktop coordinates: taken right after the geometry assertions, it shows the
	//! window at the saved place. The product's window.screenshot renders the main window only, so the
	//! harness keeps the desktop grab the float-out evidence already uses.
	void shootDesktop(const QString& name)
	{
		const QString dir = qEnvironmentVariable("ZENE_GUI_PROOF_DIR");
		if (dir.isEmpty()) { return; }
		QDir().mkpath(dir);
		const QString path = QDir(dir).filePath(name);
		const QRect desktop = m_oneScreen->geometry().united(m_twoScreen->geometry());
		QVERIFY2(desktopImage(m_twoScreen, desktop).save(path, "PNG"), qPrintable(path));
		// Pair the picture with the product's own screenshot of the same driven window.
		const lmms::ControlResult shot = lmms::ControlRegistry::instance()->invoke(
			QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), QDir(dir).filePath(name.section(QLatin1Char('.'), 0, -2) + QStringLiteral("-window.png"))},
			 {QStringLiteral("window"), QStringLiteral("active")}});
		QVERIFY2(shot.ok, qPrintable(shot.errorMessage));
	}

	QTemporaryDir m_home;
	QRect m_one;
	QRect m_two;
	QScreen* m_oneScreen = nullptr;
	QScreen* m_twoScreen = nullptr;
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
