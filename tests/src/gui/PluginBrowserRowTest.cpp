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

#include <QApplication>
#include <QDir>
#include <QJsonObject>
#include <QMouseEvent>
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
#include "PluginBrowser.h"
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

//! A point in the row's own coordinates: the middle of the row, where a press lands.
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
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init()
	{
		Engine::getSong()->clearProject();
		settle();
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
