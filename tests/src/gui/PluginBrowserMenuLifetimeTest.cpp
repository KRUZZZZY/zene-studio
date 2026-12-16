/*
 * PluginBrowserMenuLifetimeTest.cpp - cluster new-p15-146: an organiser update must not
 * delete a browser row (and its stack menu) while that row's context menu is active
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 */

/*! The row's context menu runs QMenu::exec(), a nested event loop. An organiser change made
 *  elsewhere (plugin.organise over the socket, a script, the picker) reaches the browser as a
 *  zero-delay timer, and that timer runs inside the menu's loop. Rebuilding then clears the
 *  tree, deleting the row widget that owns the stack-allocated menu while
 *  PluginDescWidget::contextMenuEvent() is still active - a use-after-free. The fix defers
 *  the rebuild until the menu handler has returned; this test drives the real menu, makes
 *  the change from inside its loop with a synchronisation point (no sleeps), and checks the
 *  row and the menu survive it, and that the deferred rebuild still runs once the menu closes. */

#include <QtTest>

#include <QAbstractItemModel>
#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QMenu>
#include <QPointer>
#include <QTemporaryDir>
#include <QTimer>
#include <QTreeWidget>

#include <memory>

#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiTestApplication.h"
#include "PluginBrowser.h"
#include "PluginOrganiser.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

constexpr auto TestKey = "zz-pluginbrowser-menu-lifetime-test";

struct MenuOutcome
{
	bool menuOpened = false;
	bool rowAliveAfterChange = false;
	bool menuOpenAfterChange = false;
	bool rebuildWhileMenuOpen = false;
	QString mechanism;
};

//! The menu a right-click opened: the visible QMenu among the application's widgets.
QMenu* visibleMenu()
{
	for (QWidget* widget : QApplication::allWidgets())
	{
		if (auto* menu = qobject_cast<QMenu*>(widget); menu != nullptr && menu->isVisible()) { return menu; }
	}
	return nullptr;
}

//! One organiser change on a throwaway key, as a socket/script change would make it: the real notifier fires.
void toggleTestEntry()
{
	pluginorganiser::Entry entry = pluginorganiser::entry(QLatin1String(TestKey));
	entry.favourite = !entry.favourite;
	pluginorganiser::setEntry(QLatin1String(TestKey), entry);
}

void resetTestEntry()
{
	pluginorganiser::setEntry(QLatin1String(TestKey), pluginorganiser::Entry{});
}

//! Deliver every timer/event that is already due, without waiting on a clock.
void flushEvents()
{
	for (int turn = 0; turn < 4; ++turn) { QCoreApplication::processEvents(); }
}

ControlResult runScreenshot(const QString& path)
{
	return ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
		{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
}

//! Render @a widget to @a path with the product's window.screenshot command, falling back to
//! the widget's own grab() where the offscreen platform reports no active window (the fallback
//! the Inspector capture harness records, tests/src/gui/InspectorAddInsertCaptureTest.cpp).
bool captureWidget(QWidget* widget, const QString& path, QString& mechanism)
{
	widget->activateWindow();
	QCoreApplication::processEvents();
	const ControlResult taken = runScreenshot(path);
	if (taken.ok && taken.result.value(QStringLiteral("width")).toInt() == widget->width()
		&& taken.result.value(QStringLiteral("height")).toInt() == widget->height())
	{
		mechanism = QStringLiteral("window.screenshot window=active");
		return true;
	}
	mechanism = QStringLiteral("QWidget::grab() fallback");
	return widget->grab().save(path, "PNG");
}

PluginDescWidget* firstRow(PluginBrowser& browser)
{
	const QList<PluginDescWidget*> rows = browser.findChildren<PluginDescWidget*>();
	return rows.isEmpty() ? nullptr : rows.first();
}

//! The sentinel at the end of the chain below: record whether the row and the menu survived
//! the organiser change, capture the still-open menu when asked, then close it so exec() returns.
void finishMenuCheck(const std::shared_ptr<MenuOutcome>& outcome, const QPointer<PluginDescWidget>& row,
	const QString& capturePath)
{
	outcome->rowAliveAfterChange = !row.isNull();
	QMenu* stillOpen = visibleMenu();
	outcome->menuOpenAfterChange = stillOpen != nullptr;
	if (!capturePath.isEmpty() && stillOpen != nullptr)
	{
		captureWidget(stillOpen, capturePath, outcome->mechanism);
	}
	if (stillOpen != nullptr) { stillOpen->close(); }
}

//! A chain of zero-delay timers, each scheduled after the previous one fired. The browser's
//! rebuild timer is scheduled by toggleTestEntry() before this chain starts, so every chain
//! link expires after it: by the last link the menu's loop has had its turns to run the
//! rebuild (and any deferred deletion it posts) while the menu is still open.
void scheduleMenuCheck(PluginBrowser* browser, const std::shared_ptr<MenuOutcome>& outcome,
	const QPointer<PluginDescWidget>& row, const QString& capturePath, int turnsLeft)
{
	QTimer::singleShot(0, browser, [browser, outcome, row, capturePath, turnsLeft] {
		if (turnsLeft > 0)
		{
			scheduleMenuCheck(browser, outcome, row, capturePath, turnsLeft - 1);
			return;
		}
		finishMenuCheck(outcome, row, capturePath);
	});
}

//! What the timer inside the menu's nested loop does: the outside organiser change (twice, so
//! the pending state is exercised twice), then the sentinel chain above records the outcome.
void changeOrganiserInsideTheMenu(PluginBrowser* browser, const std::shared_ptr<MenuOutcome>& outcome,
	const QPointer<PluginDescWidget>& row, const QString& capturePath)
{
	QMenu* menu = visibleMenu();
	outcome->menuOpened = menu != nullptr;
	if (menu == nullptr) { return; }
	toggleTestEntry();
	toggleTestEntry();
	scheduleMenuCheck(browser, outcome, row, capturePath, 4);
}

} // namespace

class PluginBrowserMenuLifetimeTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		resetTestEntry();
		qunsetenv("LMMS_PLUGIN_DIR");
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! The reported failure path: a row's menu is open, an organiser change arrives from
	//! outside, and the deferred rebuild must wait for the menu handler to return. After the
	//! menu closes the pending rebuild runs and the tree is rebuilt (the old row is gone).
	void anOrganiserChangeDuringARowMenuWaitsForTheMenuToClose()
	{
		PluginBrowser browser(nullptr);
		browser.resize(620, 460);
		browser.show();
		flushEvents();
		PluginDescWidget* row = firstRow(browser);
		QVERIFY2(row != nullptr, "the browser built no instrument rows");
		const QPointer<PluginDescWidget> aliveRow = row;

		auto outcome = std::make_shared<MenuOutcome>();
		// The tree's model announces its reset before any item (or item widget) is deleted.
		// On the unfixed code that announcement arrives while the menu is open: record it, and
		// reparent the stack menu to the top level so the row's deletion cannot also delete a
		// stack object - the failure then reads as this assertion instead of a double free.
		auto* tree = browser.findChild<QTreeWidget*>();
		QVERIFY2(tree != nullptr, "the browser has no plugin tree");
		connect(tree->model(), &QAbstractItemModel::modelAboutToBeReset, &browser, [outcome] {
			if (QMenu* menu = visibleMenu())
			{
				outcome->rebuildWhileMenuOpen = true;
				menu->setParent(nullptr);
			}
		});
		const QString captureDir = qEnvironmentVariable("QWEN_CAPTURE_DIR");
		const QString capturePath = captureDir.isEmpty() ? QString()
			: QDir(captureDir).filePath(QStringLiteral("pluginbrowser-menu-open.png"));
		QTimer::singleShot(0, &browser, [&browser, outcome, aliveRow, capturePath] {
			changeOrganiserInsideTheMenu(&browser, outcome, aliveRow, capturePath);
		});
		const QPoint at = row->rect().center();
		QContextMenuEvent event(QContextMenuEvent::Mouse, at, row->mapToGlobal(at));
		QCoreApplication::sendEvent(row, &event);
		flushEvents();

		QVERIFY2(outcome->menuOpened, "the row's right-click did not open its context menu");
		QVERIFY2(!outcome->rebuildWhileMenuOpen,
			"the organiser change rebuilt the tree while the row's context menu was open: the rebuild deletes the row and its stack menu under contextMenuEvent()");
		QVERIFY2(outcome->rowAliveAfterChange,
			"the organiser change rebuilt the tree inside the menu: the row (and its stack menu) was deleted while contextMenuEvent() was still active");
		QVERIFY2(outcome->menuOpenAfterChange, "the context menu disappeared when the organiser change landed");
		QVERIFY2(aliveRow.isNull(), "the deferred rebuild never ran after the menu closed");
		QVERIFY2(firstRow(browser) != nullptr, "the rebuilt browser has no rows");
		if (!capturePath.isEmpty())
		{
			QString mechanism;
			const QString afterPath = QDir(captureDir).filePath(QStringLiteral("pluginbrowser-after-menu.png"));
			QVERIFY2(captureWidget(&browser, afterPath, mechanism), qPrintable(afterPath));
			qInfo() << "menu capture mechanism:" << outcome->mechanism << "; after capture:" << mechanism;
		}
		resetTestEntry();
		flushEvents();
	}

	//! The ordinary path the deferral must not disturb: with no menu open, an organiser change
	//! still rebuilds the tree on the next event-loop turn.
	void anOrganiserChangeWithoutAMenuStillRebuildsTheTree()
	{
		PluginBrowser browser(nullptr);
		browser.resize(620, 460);
		browser.show();
		flushEvents();
		PluginDescWidget* row = firstRow(browser);
		QVERIFY2(row != nullptr, "the browser built no instrument rows");
		const QPointer<PluginDescWidget> aliveRow = row;

		toggleTestEntry();
		flushEvents();
		QVERIFY2(aliveRow.isNull(), "an organiser change with no menu open did not rebuild the tree");
		QVERIFY2(firstRow(browser) != nullptr, "the rebuilt browser has no rows");
		resetTestEntry();
		flushEvents();
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(PluginBrowserMenuLifetimeTest)
#include "PluginBrowserMenuLifetimeTest.moc"
