/*
 * PluginBrowserRowTest.cpp - a double click on an instrument browser row loads it on a new track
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
/*! Cluster gui-1202-session-c-sfz-player-instrument-b01: double-clicking an instrument in the
 *  browser started a drag instead of loading it. The row widget (PluginDescWidget) covers its
 *  tree item, so the tree's itemActivated never fires for a click on it; the row started its
 *  StringPairDrag on the left press, and that drag takes the mouse for its whole lifetime, so
 *  the second press of a double click never arrived as an activation either.
 *
 *  The regression drives the row the browser really shows: the main window's own
 *  PluginBrowser, filled from the plug-in factory, with a real instrument module (tripleoscillator,
 *  brought up by this test's add_dependencies). The row it double-clicks is the visible row a
 *  person clicks, and what it must do is load THAT instrument on a new track. The events are the
 *  order the platform delivers a double click in: press, release, double-click, release. */

#include <QtTest>

#include <functional>

#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include <QDir>
#include <QJsonObject>
#include <QMenu>
#include <QLineEdit>
#include <QMouseEvent>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>

#include "ControlRegistry.h"
#include "DummyInstrument.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "MainWindow.h"
#include "MenuTestSupport.h"
#include "PluginBrowser.h"
#include "PluginOrganiser.h"
#include "Song.h"
#include "SongEditor.h"
#include "Track.h"
#include "TrackContainerView.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The instrument the browser lists and the drive loads: a real module this test's build brings up.
const QString InstrumentModule = QStringLiteral("tripleoscillator");
const QString InstrumentName = QStringLiteral("TripleOscillator");

//! The instrument browser the main window shows (its Browser panel's Instrument Plugins source).
PluginBrowser* theBrowser()
{
	if (getGUI() == nullptr || getGUI()->mainWindow() == nullptr) { return nullptr; }
	PluginBrowser* browser = getGUI()->mainWindow()->findChild<PluginBrowser*>();
	// The tree is filled on the browser's first show, so a panel that has not been shown yet is shown now.
	if (browser != nullptr) { browser->show(); }
	return browser;
}

//! The tree the browser's rows live in.
QTreeWidget* browserTree()
{
	PluginBrowser* browser = theBrowser();
	return browser != nullptr ? browser->findChild<QTreeWidget*>() : nullptr;
}

//! The tree item whose row widget is \a displayName's instrument, or null.
QTreeWidgetItem* browserItem(const QString& displayName)
{
	QTreeWidget* tree = browserTree();
	if (tree == nullptr) { return nullptr; }
	for (QTreeWidgetItemIterator it(tree); *it != nullptr; ++it)
	{
		auto* row = qobject_cast<PluginDescWidget*>(tree->itemWidget(*it, 0));
		if (row != nullptr && row->name() == displayName) { return *it; }
	}
	return nullptr;
}

//! The visible row a person double-clicks: scrolled into view, so it is on screen like the real one.
PluginDescWidget* browserRow(const QString& displayName)
{
	QTreeWidget* tree = browserTree();
	QTreeWidgetItem* item = browserItem(displayName);
	if (tree == nullptr || item == nullptr) { return nullptr; }
	tree->scrollToItem(item);
	return qobject_cast<PluginDescWidget*>(tree->itemWidget(item, 0));
}

//! How many instrument tracks the song has now.
int instrumentTracks()
{
	int count = 0;
	for (Track* track : Engine::getSong()->tracks())
	{
		if (track != nullptr && track->type() == Track::Type::Instrument) { ++count; }
	}
	return count;
}

//! The one instrument track the song has, or null when it has none or several.
InstrumentTrack* theInstrumentTrack()
{
	InstrumentTrack* found = nullptr;
	for (Track* track : Engine::getSong()->tracks())
	{
		if (track == nullptr || track->type() != Track::Type::Instrument) { continue; }
		if (found != nullptr) { return nullptr; }
		found = dynamic_cast<InstrumentTrack*>(track);
	}
	return found;
}

//! The display name of \a item's row widget (for example "TripleOscillator"), or empty when
//! the item has no plugin row (a root).
QString nameOfItem(QTreeWidgetItem* item)
{
	QTreeWidget* tree = browserTree();
	if (tree == nullptr || item == nullptr) { return {}; }
	auto* row = qobject_cast<PluginDescWidget*>(tree->itemWidget(item, 0));
	return row != nullptr ? row->name() : QString();
}

//! Every tree item whose row widget is \a displayName's instrument, in tree order.
QList<QTreeWidgetItem*> browserItems(const QString& displayName)
{
	QList<QTreeWidgetItem*> out;
	QTreeWidget* tree = browserTree();
	if (tree == nullptr) { return out; }
	for (QTreeWidgetItemIterator it(tree); *it != nullptr; ++it)
	{
		auto* row = qobject_cast<PluginDescWidget*>(tree->itemWidget(*it, 0));
		if (row != nullptr && row->name() == displayName) { out.push_back(*it); }
	}
	return out;
}

//! The item whose row is \a displayName and whose parent root text is \a rootText, or null.
QTreeWidgetItem* browserItemUnder(const QString& displayName, const QString& rootText)
{
	for (QTreeWidgetItem* item : browserItems(displayName))
	{
		QTreeWidgetItem* root = item->parent();
		if (root != nullptr && root->text(0) == rootText) { return item; }
	}
	return nullptr;
}

//! Process the queued rebuild (QTimer::singleShot(0)) the organiser change schedules.
void settleRebuild()
{
	for (int pass = 0; pass < 4; ++pass)
	{
		QCoreApplication::sendPostedEvents();
		QCoreApplication::processEvents();
	}
}

//! Point in the row's own coordinates: the middle of the row, where a press lands.
QPointF middleOf(const QWidget& row) { return QPointF(row.width() / 2.0, row.height() / 2.0); }

void sendMouse(QWidget* row, QEvent::Type type, Qt::MouseButton button, Qt::MouseButtons buttons)
{
	const QPointF at = middleOf(*row);
	QMouseEvent event{type, at, row->mapToGlobal(at.toPoint()), button, buttons, Qt::NoModifier};
	QCoreApplication::sendEvent(row, &event);
}

void press(QWidget* row) { sendMouse(row, QEvent::MouseButtonPress, Qt::LeftButton, Qt::LeftButton); }
void release(QWidget* row) { sendMouse(row, QEvent::MouseButtonRelease, Qt::LeftButton, Qt::NoButton); }
//! Qt's second press of a double click: the row is told it was double-clicked, not pressed again.
void secondPress(QWidget* row) { sendMouse(row, QEvent::MouseButtonDblClick, Qt::LeftButton, Qt::LeftButton); }

void click(QWidget* row)
{
	press(row);
	release(row);
}

//! What the pointer does on the same row twice in quick succession.
void doubleClick(QWidget* row)
{
	click(row);
	secondPress(row);
	release(row);
}

/*! The row's instrument loader runs off the GUI thread. Wait for the loaders a row started, so
 *  nothing races the load and no thread outlives the row it belongs to. */
void waitForTheLoaders(QWidget* row)
{
	for (InstrumentLoaderThread* loader : row->findChildren<InstrumentLoaderThread*>()) { loader->wait(); }
}

//! Right-clicks \a row the way a person does and triggers \a entry on the menu the row's own
/// contextMenuEvent opens (PluginDescWidget::contextMenuEvent, src/gui/PluginBrowser.cpp:557).
/// The menu runs modally inside exec(), so the pick is polled for on a timer and the menu is
/// closed after the trigger, exactly as the other context-menu drives in this suite do.
struct MenuPick
{
	QString entry;
	bool offered = false;
	bool done = false;
};

void pollForRowMenu(const std::shared_ptr<MenuPick>& pick, int triesLeft)
{
	QTimer::singleShot(10, [pick, triesLeft] {
		if (pick->done) { return; }
		auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
		if (menu == nullptr)
		{
			if (triesLeft > 0) { pollForRowMenu(pick, triesLeft - 1); }
			return;
		}
		if (QAction* action = lmms::test::menuAction(menu, {pick->entry})) { pick->offered = true; action->trigger(); }
		menu->close();
	});
}

bool pickFromRowMenu(QWidget* row, const QString& entry)
{
	auto pick = std::make_shared<MenuPick>();
	pick->entry = entry;
	pollForRowMenu(pick, 300);
	const QPoint at(row->width() / 2, row->height() / 2);
	QContextMenuEvent event(QContextMenuEvent::Mouse, at, row->mapToGlobal(at));
	QCoreApplication::sendEvent(row, &event);
	pick->done = true;
	return pick->offered;
}

//! Let the window act on what the drive changed: the new track's view is added, laid out and painted.
void settle()
{
	for (int pass = 0; pass < 2; ++pass)
	{
		QCoreApplication::sendPostedEvents();
		QCoreApplication::processEvents();
	}
}

} // namespace

class PluginBrowserRowTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		// The browser lists what the plug-in factory scans: this build's modules, beside the test
		// binary (LMMS_TEST_PLUGIN_DIR, tests/CMakeLists.txt), found before the GUI scans them.
#ifdef LMMS_TEST_PLUGIN_DIR
		QDir::addSearchPath(QStringLiteral("plugins"), QString::fromLatin1(LMMS_TEST_PLUGIN_DIR));
#endif
		guitest::startGui(m_home);
		ControlRegistry::setReady(true);
		getGUI()->mainWindow()->show();
		getGUI()->songEditor()->parentWidget()->show();
		settle();
		QVERIFY2(browserRow(InstrumentName) != nullptr,
			"the instrument browser lists no TripleOscillator row: the tripleoscillator module is missing");
	}

	void cleanupTestCase()
	{
		pluginorganiser::setEntry(organiserKey(), pluginorganiser::Entry());
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init()
	{
		pluginorganiser::setEntry(organiserKey(), pluginorganiser::Entry());
		settleRebuild();
		Engine::getSong()->clearProject();
		settle();
	}

	//! The organiser key of the test instrument (module name, no sub-plugin attributes for a builtin).
	static QString organiserKey()
	{
		return pluginorganiser::keyOf(InstrumentModule, {});
	}

	//! The browser search field (for the filter case): the PluginBrowser's field. The panel
	//! reparents each source's field into its search slot (BrowserPanel::takeSearchField), so it
	//! is no longer a child of the browser; it is the slot page that lines up with the browser's
	//! page in the panel's stack. Several sources name a field "browserSearch", so the main
	//! window's first match is not necessarily this browser's.
	QLineEdit* browserSearch()
	{
		PluginBrowser* browser = theBrowser();
		if (browser == nullptr) { return nullptr; }
		QWidget* top = browser;
		while (top->parentWidget() != nullptr) { top = top->parentWidget(); }
		QStackedWidget* slot = top->findChild<QStackedWidget*>(QStringLiteral("browserSearchSlot"));
		if (slot == nullptr) { return nullptr; }
		QStackedWidget* stack = nullptr;
		for (QStackedWidget* candidate : top->findChildren<QStackedWidget*>())
		{
			if (candidate != slot && candidate->indexOf(browser) >= 0) { stack = candidate; break; }
		}
		if (stack == nullptr) { return nullptr; }
		const int index = stack->indexOf(browser);
		if (index < 0 || index >= slot->count()) { return nullptr; }
		return qobject_cast<QLineEdit*>(slot->widget(index));
	}

	//! The plugin.organise command on \a key (the same command the row context menu runs).
	ControlResult organise(const pluginorganiser::Entry& value)
	{
		return run(QStringLiteral("plugin.organise"),
			{{QStringLiteral("key"), organiserKey()},
			 {QStringLiteral("favourite"), value.favourite},
			 {QStringLiteral("hidden"), value.hidden},
			 {QStringLiteral("folder"), value.folder}});
	}

	//! Type into the search field as a user does (the browser filters on textEdited, which
	//! QLineEdit::setText does not emit).
	void typeSearch(const QString& text)
	{
		QLineEdit* search = browserSearch();
		if (search == nullptr) { QTest::qFail("the browser panel has no search field", __FILE__, __LINE__); return; }
		if (!search->text().isEmpty()) { search->clear(); }
		search->setFocus();
		search->selectAll();
		QTest::keyClicks(search, text);
		QVERIFY2(search->text() == text, "the search field did not take the typed filter");
	}

	//! Clear everything the search field holds, so items filtered out become visible again.
	void clearSearch()
	{
		if (QLineEdit* search = browserSearch())
		{
			search->setFocus();
			search->selectAll();
			QTest::keyClick(search, Qt::Key_Backspace);
		}
		settleRebuild();
	}

	/*! The reported defect: double-clicking an instrument in the browser loaded nothing, because
	 *  the row's left press started a drag. It must load that instrument on a new track. */
	void aDoubleClickLoadsTheInstrumentOnANewTrack()
	{
		QCOMPARE(instrumentTracks(), 0);
		PluginDescWidget* row = browserRow(InstrumentName);
		QVERIFY2(row != nullptr, "the instrument browser lists no TripleOscillator row");
		QVERIFY2(row->isVisible(), "the browser's TripleOscillator row is not on screen");
		captureWindow(QStringLiteral("proof-1-browser-before-double-click"));
		doubleClick(row);
		waitForTheLoaders(row);
		QCOMPARE(instrumentTracks(), 1);
		InstrumentTrack* track = theInstrumentTrack();
		QVERIFY(track != nullptr);
		QVERIFY2(track->instrument() != nullptr, "the track the browser row made has no instrument");
		QVERIFY2(dynamic_cast<DummyInstrument*>(track->instrument()) == nullptr,
			"the browser row loaded a placeholder, not the instrument");
		QCOMPARE(QString::fromUtf8(track->instrument()->descriptor()->name), InstrumentModule);
		QCOMPARE(track->instrument()->displayName(), InstrumentName);
		QCOMPARE(track->name(), InstrumentName);
		settle();
		captureWindow(QStringLiteral("proof-2-browser-after-double-click"));
	}

	//! A single click is not an activation: it must not add a track either.
	void aSingleClickLoadsNothing()
	{
		PluginDescWidget* row = browserRow(InstrumentName);
		QVERIFY(row != nullptr);
		click(row);
		waitForTheLoaders(row);
		QCOMPARE(instrumentTracks(), 0);
	}

	//! A press that moves past the drag distance is a drag, never a load.
	void aPressAndMovePastTheDragDistanceLoadsNothing()
	{
		PluginDescWidget* row = browserRow(InstrumentName);
		QVERIFY(row != nullptr);
		press(row);
		const QPointF at(4.0, 4.0 + QApplication::startDragDistance() + 24.0);
		QMouseEvent move{QEvent::MouseMove, at, row->mapToGlobal(at.toPoint()), Qt::NoButton, Qt::LeftButton,
			Qt::NoModifier};
		QCoreApplication::sendEvent(row, &move);
		release(row);
		waitForTheLoaders(row);
		QCOMPARE(instrumentTracks(), 0);
	}

	//! A row keeps working: the second double click loads the second track.
	void aSecondDoubleClickLoadsASecondTrack()
	{
		PluginDescWidget* row = browserRow(InstrumentName);
		QVERIFY(row != nullptr);
		doubleClick(row);
		waitForTheLoaders(row);
		QCOMPARE(instrumentTracks(), 1);
		doubleClick(row);
		waitForTheLoaders(row);
		QCOMPARE(instrumentTracks(), 2);
	}

	/*! Right-clicking a row and choosing "Add to Favourites" on its own context menu (the user
	 *  workflow) queues the rebuild; the rebuild must keep the row the user was on current, so
	 *  keyboard navigation and Enter still act on it (new-p8-187). */
	void aFavouriteChangeKeepsTheCurrentRowCurrent()
	{
		QTreeWidget* tree = browserTree();
		QTreeWidgetItem* item = browserItemUnder(InstrumentName, QStringLiteral("Zene Studio"));
		QVERIFY2(tree != nullptr && item != nullptr, "the browser lists no TripleOscillator under Zene Studio");
		tree->setCurrentItem(item);
		QCOMPARE(tree->currentItem(), item);
		PluginDescWidget* row = browserRow(InstrumentName);
		QVERIFY2(row != nullptr && row->isVisible(), "the browser's TripleOscillator row is not on screen");

		// The row's own context menu, as a right-click opens it: "Add to Favourites" runs
		// plugin.organise and emits organised(), which queues the rebuild being fixed.
		QVERIFY2(pickFromRowMenu(row, QStringLiteral("Add to Favourites")),
			"the row's context menu offers no Add to Favourites entry");
		QVERIFY2(pluginorganiser::entry(organiserKey()).favourite, "the menu entry did not favourite the plugin");
		settleRebuild();

		QTreeWidgetItem* current = tree->currentItem();
		QVERIFY2(current != nullptr, "the rebuild dropped the current row");
		QCOMPARE(current->parent()->text(0), QStringLiteral("Zene Studio"));
		QCOMPARE(nameOfItem(current), InstrumentName);

		captureWindow(QStringLiteral("proof-browser-row-restored"));
		// Keyboard navigation from the restored row still works: Entry loads it on a new track.
		QTest::keyClick(tree, Qt::Key_Return);
		PluginDescWidget* restored = qobject_cast<PluginDescWidget*>(tree->itemWidget(current, 0));
		QVERIFY(restored != nullptr);
		waitForTheLoaders(restored);
		QCOMPARE(theInstrumentTrack() != nullptr ? theInstrumentTrack()->name() : QString(), InstrumentName);
	}

	//! A favourite copy coming into existence must not steal the current row: the row under its
	//! original root stays current.
	void aNewFavouriteCopyDoesNotStealTheCurrentRow()
	{
		QTreeWidget* tree = browserTree();
		QTreeWidgetItem* item = browserItemUnder(InstrumentName, QStringLiteral("Zene Studio"));
		QVERIFY(tree != nullptr && item != nullptr);
		tree->setCurrentItem(item);

		const ControlResult result = organise(pluginorganiser::Entry{true, false, {}, InstrumentName});
		QVERIFY2(result.ok, qPrintable(result.errorMessage));
		settleRebuild();

		QVERIFY(browserItemUnder(InstrumentName, QStringLiteral("Favourites")) != nullptr);
		QTreeWidgetItem* current = tree->currentItem();
		QVERIFY(current != nullptr);
		QCOMPARE(current->parent()->text(0), QStringLiteral("Zene Studio"));
		QCOMPARE(nameOfItem(current), InstrumentName);
	}

	//! Moving a plugin to a folder lists it under the folder too; the current row stays on its
	//! original copy (same plugin), so Enter still loads that plugin.
	void aFolderChangeKeepsTheCurrentRowCurrent()
	{
		QTreeWidget* tree = browserTree();
		QTreeWidgetItem* item = browserItemUnder(InstrumentName, QStringLiteral("Zene Studio"));
		QVERIFY(tree != nullptr && item != nullptr);
		tree->setCurrentItem(item);

		const ControlResult result = organise(pluginorganiser::Entry{false, false, QStringLiteral("Drums"), InstrumentName});
		QVERIFY2(result.ok, qPrintable(result.errorMessage));
		settleRebuild();

		QVERIFY(browserItemUnder(InstrumentName, QStringLiteral("Drums")) != nullptr);
		QTreeWidgetItem* current = tree->currentItem();
		QVERIFY2(current != nullptr, "the rebuild dropped the current row");
		QCOMPARE(nameOfItem(current), InstrumentName);
		QCOMPARE(current->parent()->text(0), QStringLiteral("Zene Studio"));
	}

	//! Hiding the current plugin removes it from the list; the rebuild must not leave a stale
	//! current row behind (no row is current, and Enter loads nothing).
	void hidingTheCurrentPluginLeavesNoCurrentRow()
	{
		QTreeWidget* tree = browserTree();
		QTreeWidgetItem* item = browserItemUnder(InstrumentName, QStringLiteral("Zene Studio"));
		QVERIFY(tree != nullptr && item != nullptr);
		tree->setCurrentItem(item);

		const ControlResult result = organise(pluginorganiser::Entry{false, true, {}, InstrumentName});
		QVERIFY2(result.ok, qPrintable(result.errorMessage));
		settleRebuild();

		QVERIFY(browserItems(InstrumentName).isEmpty());
		QCOMPARE(tree->currentItem(), nullptr);
		QTest::keyClick(tree, Qt::Key_Return);
		QCOMPARE(instrumentTracks(), 0);
	}

	//! A rebuild with no current row stays with no current row (nothing is invented).
	void aRebuildWithNoCurrentRowStaysWithNone()
	{
		QTreeWidget* tree = browserTree();
		QVERIFY(tree != nullptr);
		tree->setCurrentItem(nullptr);
		QCOMPARE(tree->currentItem(), nullptr);

		pluginorganiser::setEntry(organiserKey(), pluginorganiser::Entry{true, false, {}, InstrumentName});
		settleRebuild();

		QCOMPARE(tree->currentItem(), nullptr);
	}

	//! A plugin that no longer matches the search filter is hidden by the rebuild; the current row
	//! must not point at a hidden row (Enter loads nothing), and clearing the filter brings the
	//! plugin back without inventing a current row.
	void aFilteredOutCurrentRowIsNotRestoredAsCurrent()
	{
		QTreeWidget* tree = browserTree();
		QTreeWidgetItem* item = browserItemUnder(InstrumentName, QStringLiteral("Zene Studio"));
		QVERIFY(tree != nullptr && item != nullptr);
		tree->setCurrentItem(item);

		// Type a filter that matches nothing: onFilterChanged hides the current row at once,
		// but the rebuild triggered by the next organiser change must not bring it back as
		// current. The organiser change is what queues the rebuild the fix restores in.
		typeSearch(QStringLiteral("zzz-no-such-plugin"));
		settleRebuild();
		QTreeWidgetItem* before = tree->currentItem();
		QVERIFY2(before == nullptr || before->isHidden() || nameOfItem(before) != InstrumentName,
			"the filter did not hide the current row before the rebuild");
		pluginorganiser::setEntry(organiserKey(), pluginorganiser::Entry{true, false, {}, InstrumentName});
		settleRebuild();

		// The filter must be in force when the rebuild runs, or the case proves nothing.
		QVERIFY2(browserSearch() != nullptr && browserSearch()->text() == QStringLiteral("zzz-no-such-plugin"),
			"the search filter was not applied");
		// The row the filter hid must not be current after the rebuild (hidden rows are skipped
		// by the tree's own navigation, so a hidden current row would strand Enter on nothing).
		QTreeWidgetItem* current = tree->currentItem();
		QVERIFY2(current == nullptr || !current->isHidden(), "the rebuild left a hidden row current");
		QVERIFY2(current == nullptr || nameOfItem(current) != InstrumentName,
			"the rebuild restored the filtered-out row as current");
		// Enter after the filter must not load the filtered-out instrument.
		QTest::keyClick(tree, Qt::Key_Return);
		QCOMPARE(instrumentTracks(), 0);

		clearSearch();
		QVERIFY(browserItemUnder(InstrumentName, QStringLiteral("Zene Studio")) != nullptr);
		QCOMPARE(instrumentTracks(), 0);
	}

	//! A current ROOT row (no plugin row) is restored by its root text, not dropped.
	void aCurrentRootRowIsKeptAcrossARebuild()
	{
		QTreeWidget* tree = browserTree();
		QVERIFY(tree != nullptr);
		QTreeWidgetItem* root = nullptr;
		for (int i = 0; i < tree->topLevelItemCount(); ++i)
		{
			if (tree->topLevelItem(i)->text(0) == QStringLiteral("Zene Studio")) { root = tree->topLevelItem(i); }
		}
		QVERIFY2(root != nullptr, "the browser has no Zene Studio root");
		tree->setCurrentItem(root);

		pluginorganiser::setEntry(organiserKey(), pluginorganiser::Entry{true, false, {}, InstrumentName});
		settleRebuild();

		QTreeWidgetItem* current = tree->currentItem();
		QVERIFY2(current != nullptr, "the rebuild dropped the current root row");
		QCOMPARE(current->text(0), QStringLiteral("Zene Studio"));
		QVERIFY(current->parent() == nullptr);
	}

	//! Enter on the tree's current row is the other path into the same load (PluginBrowser's
	//! itemActivated handler); it keeps working unchanged.
	void theTreesActivationOfTheRowStillLoadsOnANewTrack()
	{
		QTreeWidget* tree = browserTree();
		QTreeWidgetItem* item = browserItem(InstrumentName);
		QVERIFY2(tree != nullptr && item != nullptr, "the instrument browser lists no TripleOscillator item");
		tree->setCurrentItem(item);
		QTest::keyClick(tree, Qt::Key_Return);
		PluginDescWidget* row = qobject_cast<PluginDescWidget*>(tree->itemWidget(item, 0));
		QVERIFY(row != nullptr);
		waitForTheLoaders(row);
		QCOMPARE(instrumentTracks(), 1);
		QCOMPARE(theInstrumentTrack() != nullptr ? theInstrumentTrack()->name() : QString(), InstrumentName);
	}

private:
	//! The main window as drawn, for the review record: only when ZENE_GUI_PROOF_DIR names a
	//! folder. The screenshot is the product's own window.screenshot.
	void captureWindow(const QString& stage)
	{
		const QString dir = QString::fromLocal8Bit(qgetenv("ZENE_GUI_PROOF_DIR"));
		if (dir.isEmpty()) { return; }
		QDir().mkpath(dir);
		const ControlResult shot = run(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), QDir(dir).filePath(stage + QStringLiteral(".png"))}});
		QVERIFY2(shot.ok, qPrintable(shot.errorMessage));
	}

	QTemporaryDir m_home;
};

QTEST_MAIN(PluginBrowserRowTest)
#include "PluginBrowserRowTest.moc"
