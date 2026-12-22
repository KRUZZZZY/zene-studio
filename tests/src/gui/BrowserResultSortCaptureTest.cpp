/*
 * BrowserResultSortCaptureTest.cpp - the GUI capture harness for cluster new-p8-289: the Search
 *                                      view's results sorted by clicking the Size and Modified
 *                                      header sections, ordered by exact metadata, not rounding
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

/*! Cluster new-p8-289. The regression is LibraryMenusTest::
 *  resultRowsSortByExactSizeAndModifiedTimeNotDisplayValues; this harness produces the report's
 *  GUI artifact, because the change is in src/gui and the review asks to see the entry point really
 *  used. It runs the REAL GuiApplication, opens the shell's Browser panel, picks its "Search"
 *  source, puts two results of the same displayed size ("1") and modified second into that view's
 *  own results tree, then CLICKS the tree's Size header section and its Modified header section.
 *  Each state is rendered by the product's `window.screenshot` command (src/gui/ControlCommandsShell.cpp).
 *  The PNGs go to $QWEN_CAPTURE_DIR, or to the throwaway home when unset:
 *  result-sort-before.png, result-sort-by-size.png, result-sort-by-modified.png. */

#include <QtTest>

#include <QApplication>
#include <QDir>
#include <QHeaderView>
#include <QJsonObject>
#include <QSplitter>
#include <QTemporaryDir>
#include <QTreeWidget>

#include "BrowserPanel.h"
#include "BrowserResults.h"
#include "BrowserSearchView.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = QJsonObject{})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! A result row with exact @a sizeBytes / @a modifiedMs metadata, built by the production rowOf.
QTreeWidgetItem* exactRow(const QString& name, qint64 sizeBytes, qint64 modifiedMs)
{
	return browserresults::rowOf({{QStringLiteral("name"), name}, {QStringLiteral("kind"), QStringLiteral("audio")},
		{QStringLiteral("path"), name}, {QStringLiteral("size_bytes"), sizeBytes}, {QStringLiteral("modified_ms"), modifiedMs}});
}

//! Click @a column's section in @a tree's own header: the gesture a user sorts the column by.
void clickHeaderSection(QTreeWidget* tree, int column)
{
	QHeaderView* header = tree->header();
	const int x = header->sectionViewportPosition(column) + header->sectionSize(column) / 2;
	const int y = header->viewport()->height() / 2;
	qInfo() << "click header column" << column << "at" << x << y << "viewport width" << header->viewport()->width();
	QTest::mouseClick(header->viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(x, y));
	QCoreApplication::processEvents();
}

//! Widen the shell column holding @a panel so the Size and Modified sections are on screen.
void widenPanelColumn(QWidget* panel)
{
	for (QWidget* ancestor = panel->parentWidget(); ancestor != nullptr; ancestor = ancestor->parentWidget())
	{
		if (auto* splitter = qobject_cast<QSplitter*>(ancestor); splitter != nullptr && splitter->count() == 3)
		{
			splitter->setSizes({280, 760, 560});
			QCoreApplication::processEvents();
			qInfo() << "browser column splitter sizes" << splitter->sizes();
			return;
		}
	}
}

} // namespace

class BrowserResultSortCaptureTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr && getGUI()->mainWindow() != nullptr);
		getGUI()->mainWindow()->show();
		ControlRegistry::setReady(true);
		m_dir = qEnvironmentVariable("QWEN_CAPTURE_DIR");
		if (m_dir.isEmpty()) { m_dir = m_home.filePath(QStringLiteral("capture")); }
		QVERIFY2(QDir().mkpath(m_dir), qPrintable(m_dir));
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		if (Engine::getSong() != nullptr) { Engine::destroy(); }
	}

	/*! The reported interaction, in the real interface: the Browser panel's Search source lists two
	 *  results that DISPLAY the same "1" KB and the same modified second; clicking the Size header
	 *  puts the 1025-byte row first, and clicking the Modified header puts the row modified 500 ms
	 *  earlier first - the exact metadata, in the order the header clicks leave the list. */
	void headerClicksSortByExactSizeAndModifiedTime()
	{
		MainWindow* window = getGUI()->mainWindow();
		auto* panel = window->findChild<BrowserPanel*>();
		QVERIFY2(panel != nullptr, "the shell has no Browser panel");
		QVERIFY2(panel->selectSource(QStringLiteral("Search")), "the Browser panel lists no Search source");
		auto* view = panel->findChild<BrowserSearchView*>();
		QVERIFY(view != nullptr);
		widenPanelColumn(panel);

		constexpr qint64 secondMs = 1700000000000LL;  // an exact second boundary
		QTreeWidgetItem* smallLate = exactRow(QStringLiteral("a.wav"), 1025, secondMs + 500);
		QTreeWidgetItem* largeEarly = exactRow(QStringLiteral("z.wav"), 2047, secondMs);
		QCOMPARE(smallLate->text(browserresults::Size), largeEarly->text(browserresults::Size));           // both "1"
		QCOMPARE(smallLate->text(browserresults::Modified), largeEarly->text(browserresults::Modified));  // same second

		QTreeWidget* results = view->results();
		results->header()->resizeSection(browserresults::Modified, 200);  // the full displayed second, not truncated
		results->setSortingEnabled(false);  // as showItems populates the list
		results->addTopLevelItems({smallLate, largeEarly});
		results->setSortingEnabled(true);
		QCoreApplication::processEvents();
		QVERIFY2(screenshot(QStringLiteral("result-sort-before")).ok, "no capture before sorting");

		clickHeaderSection(results, browserresults::Size);  // the Size header: 1025 bytes before 2047
		QCOMPARE(results->topLevelItem(0), smallLate);
		QCOMPARE(results->topLevelItem(1), largeEarly);
		QVERIFY2(screenshot(QStringLiteral("result-sort-by-size")).ok, "no capture after the Size click");

		clickHeaderSection(results, browserresults::Modified);  // the Modified header: 500 ms earlier first
		QCOMPARE(results->topLevelItem(0), largeEarly);
		QCOMPARE(results->topLevelItem(1), smallLate);
		QVERIFY2(screenshot(QStringLiteral("result-sort-by-modified")).ok, "no capture after the Modified click");
	}

private:
	//! The product's window.screenshot command: the main window to @a name.png under the capture directory.
	ControlResult screenshot(const QString& name)
	{
		const QString path = m_dir + QLatin1Char('/') + name + QStringLiteral(".png");
		const ControlResult taken = run(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("main")}});
		qInfo() << name << path << taken.ok << taken.result.value(QStringLiteral("width")).toInt()
			<< taken.result.value(QStringLiteral("height")).toInt();
		return taken;
	}

	QTemporaryDir m_home;
	QString m_dir;
};

QTEST_MAIN(BrowserResultSortCaptureTest)
#include "BrowserResultSortCaptureTest.moc"
