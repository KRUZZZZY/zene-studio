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
 *  the second press of a double click never arrived as an activation either. A double click on
 *  a row must load its instrument on a new track, as Enter on the tree's current row does.
 *
 *  The row is driven with real mouse events, in the order the platform delivers them for a
 *  double click: press, release, double-click, release. The plug-in is one no module provides,
 *  so the loader takes the product's missing-plug-in path (a placeholder and a warning; no
 *  dialog in an unattended run) and the regression depends on no plug-in build. */

#include <QtTest>

#include <QApplication>
#include <QDir>
#include <QJsonObject>
#include <QMouseEvent>
#include <QTemporaryDir>

#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "InstrumentTrack.h"
#include "MainWindow.h"
#include "PluginBrowser.h"
#include "Song.h"
#include "SongEditor.h"
#include "Track.h"
#include "TrackContainerView.h"
#include "embed.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The plug-in the row under test belongs to. No module provides this name.
Plugin::Descriptor& rowDescriptor()
{
	static const PixmapLoader loader{"plugins"};
	static Plugin::Descriptor descriptor{
		.name = "pluginbrowserrowtest",
		.displayName = "PluginBrowser row test instrument",
		.description = "the instrument browser row the regression drives",
		.author = "Zene Studio contributors",
		.version = 1,
		.type = Plugin::Type::Instrument,
		.logo = &loader,
		.supportedFileTypes = nullptr};
	return descriptor;
}

PluginDescWidget::PluginKey rowKey() { return PluginDescWidget::PluginKey(&rowDescriptor(), QStringLiteral("pluginbrowserrowtest")); }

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
 *  none outlives the row it belongs to (its parent) and no assertion races the load. */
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
		guitest::startGui(m_home);
		ControlRegistry::setReady(true);
		getGUI()->mainWindow()->show();
		getGUI()->songEditor()->parentWidget()->show();
		QCoreApplication::processEvents();
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init()
	{
		Engine::getSong()->clearProject();
		QCoreApplication::processEvents();
	}

	/*! The reported defect: double-clicking an instrument in the browser loaded nothing, because
	 *  the row's left press started a drag. It must put the instrument on a new track. */
	void aDoubleClickLoadsTheInstrumentOnANewTrack()
	{
		QCOMPARE(instrumentTracks(), 0);
		PluginDescWidget row(rowKey(), nullptr);
		row.resize(240, 24);
		settle();
		captureWindow(QStringLiteral("proof-1-before-double-click"));
		captureRow(row, QStringLiteral("proof-3-the-driven-row"));
		doubleClick(&row);
		waitForTheLoaders(&row);
		QCOMPARE(instrumentTracks(), 1);
		settle();
		captureWindow(QStringLiteral("proof-2-after-double-click"));
	}

	//! A single click is not an activation: it must not add a track either.
	void aSingleClickLoadsNothing()
	{
		PluginDescWidget row(rowKey(), nullptr);
		row.resize(240, 24);
		click(&row);
		waitForTheLoaders(&row);
		QCOMPARE(instrumentTracks(), 0);
	}

	//! A press that moves past the drag distance is a drag, never a load.
	void aPressAndMovePastTheDragDistanceLoadsNothing()
	{
		PluginDescWidget row(rowKey(), nullptr);
		row.resize(240, 24);
		press(&row);
		const QPointF at(4.0, 4.0 + QApplication::startDragDistance() + 24.0);
		QMouseEvent move{QEvent::MouseMove, at, row.mapToGlobal(at.toPoint()), Qt::NoButton, Qt::LeftButton, Qt::NoModifier};
		QCoreApplication::sendEvent(&row, &move);
		release(&row);
		waitForTheLoaders(&row);
		QCOMPARE(instrumentTracks(), 0);
	}

	//! A row keeps working: the second double click loads the second track.
	void aSecondDoubleClickLoadsASecondTrack()
	{
		PluginDescWidget row(rowKey(), nullptr);
		row.resize(240, 24);
		doubleClick(&row);
		waitForTheLoaders(&row);
		QCOMPARE(instrumentTracks(), 1);
		doubleClick(&row);
		waitForTheLoaders(&row);
		QCOMPARE(instrumentTracks(), 2);
	}

	//! Enter on the tree's current row is the other path into the same load (PluginBrowser's
	//! itemActivated handler calls this); it keeps working unchanged.
	void theTreesActivationOfTheRowStillLoadsOnANewTrack()
	{
		PluginDescWidget row(rowKey(), nullptr);
		row.resize(240, 24);
		row.openInNewTrack();
		waitForTheLoaders(&row);
		QCOMPARE(instrumentTracks(), 1);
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

	//! The row under test as it is drawn (the widget the drive pressed), for the same review record.
	void captureRow(QWidget& row, const QString& stage)
	{
		const QString dir = QString::fromLocal8Bit(qgetenv("ZENE_GUI_PROOF_DIR"));
		if (dir.isEmpty()) { return; }
		QDir().mkpath(dir);
		QVERIFY2(row.grab().save(QDir(dir).filePath(stage + QStringLiteral(".png")), "PNG"),
			"the row could not be rendered to the proof folder");
	}
};

QTEST_MAIN(PluginBrowserRowTest)
#include "PluginBrowserRowTest.moc"
