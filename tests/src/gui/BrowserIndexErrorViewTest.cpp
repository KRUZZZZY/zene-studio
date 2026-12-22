/*
 * BrowserIndexErrorViewTest.cpp - a damaged index is shown on the Search view's own line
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
 * License along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 */
/*! cluster new-p8-288 (round 2): the Search view's scan line, which is where the library index
 *  reports its state, used to show only the entry count or "No library index yet - Rescan Library
 *  builds it". After the core fix (BrowserIndex::loadLocked reports a damaged store through
 *  Status::error) the view still hid that error, so a truncated browser-index.json was presented as
 *  an index that was never built. This drives the REAL view over a damaged store and reads the
 *  label the user sees; the Rescan Library button beside it is the way out, and a repaired store
 *  clears the message on the same poll. No clock, no sleep, no scan: the store bytes are written by
 *  the test through the existing ZENE_BROWSER_INDEX seam. */

#include <QtTest>

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QTemporaryDir>

#include "BrowserCatalog.h"
#include "BrowserIndex.h"
#include "BrowserSearchView.h"
#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiTestApplication.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! Replaces the store at @a path with @a bytes; false when it cannot be written.
bool writeStore(const QString& path, const QByteArray& bytes)
{
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) { return false; }
	const bool written = file.write(bytes) == bytes.size();
	file.close();
	return written;
}

//! A store document holding @a count rows, laid out as the index writes it.
QByteArray storeDocument(int count)
{
	QJsonArray rows;
	for (int i = 0; i < count; ++i)
	{
		rows.append(QJsonObject{{QStringLiteral("p"), QStringLiteral("/library/row-%1.wav").arg(i)},
			{QStringLiteral("k"), QStringLiteral("audio")}, {QStringLiteral("s"), 1.0}, {QStringLiteral("m"), 2.0}});
	}
	const QJsonObject all{{QStringLiteral("version"), 1}, {QStringLiteral("built_ms"), 3.0},
		{QStringLiteral("truncated"), false}, {QStringLiteral("dirs"), QJsonArray()},
		{QStringLiteral("entries"), rows}};
	return QJsonDocument(all).toJson(QJsonDocument::Compact);
}

//! The Rescan Library button the view builds (the rescan path the message names).
QPushButton* rescanButton(BrowserSearchView& view)
{
	for (QPushButton* button : view.findChildren<QPushButton*>())
	{
		if (button->text() == QLatin1String("Rescan Library")) { return button; }
	}
	return nullptr;
}

//! The label the index's state is shown on (accessible name "Library scan").
QLabel* scanLine(BrowserSearchView& view)
{
	for (QLabel* label : view.findChildren<QLabel*>())
	{
		if (label->accessibleName() == QLatin1String("Library scan")) { return label; }
	}
	return nullptr;
}

} // namespace

class BrowserIndexErrorViewTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY2(m_dir.isValid(), "no temporary directory for the GUI browser fixtures");
		qputenv("ZENE_BROWSER_INDEX", m_dir.filePath(QStringLiteral("index.json")).toLocal8Bit());
		qputenv("ZENE_BROWSER_COLLECTIONS", m_dir.filePath(QStringLiteral("collections.json")).toLocal8Bit());
		guitest::startGui(m_dir);
		ConfigManager::inst()->setWorkingDir(m_dir.filePath(QStringLiteral("work")));
		QVERIFY(QDir().mkpath(ConfigManager::inst()->workingDir()));
		QVERIFY(BrowserTagStore::instance().openAt(m_dir.filePath(QStringLiteral("browser-tags.json"))));
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		qunsetenv("ZENE_BROWSER_INDEX");
		qunsetenv("ZENE_BROWSER_COLLECTIONS");
		BrowserTagStore::instance().openAt(m_dir.filePath(QStringLiteral("done.json")));
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! The defect: with a damaged store the view used to say an index had never been built. It now
	//! shows the index's own error on its line, naming what is wrong and the rescan that repairs it,
	//! and Rescan Library is right beside it.
	void aDamagedIndexIsShownOnTheViewLine()
	{
		QVERIFY2(writeStore(storePath(), QByteArrayLiteral("{\"version\":1,\"entries\":[")), qPrintable(storePath()));
		BrowserIndex::instance().reload();
		BrowserSearchView view(nullptr);
		const QString shown = view.scanStatusText();
		QVERIFY2(!shown.isEmpty(), "the view said nothing about the index");
		QVERIFY2(shown.contains(QStringLiteral("could not be read")),
			qPrintable(QStringLiteral("the index load error was hidden: '%1'").arg(shown)));
		QVERIFY2(shown.contains(storePath()), qPrintable(shown));
		QVERIFY2(!shown.contains(QStringLiteral("No library index yet")),
			qPrintable(QStringLiteral("a damaged index was presented as one never built: '%1'").arg(shown)));
		QLabel* line = scanLine(view);
		QVERIFY2(line != nullptr, "the view has no library-scan line");
		QVERIFY2(line->wordWrap(), "the index's sentence is not wrapped, so a narrow panel cuts it off");
		QPushButton* rescan = rescanButton(view);
		QVERIFY2(rescan != nullptr, "the view offers no Rescan Library button");
		QVERIFY(rescan->isEnabled());
		QCOMPARE(rescan->property("controlCommand").toString(), QStringLiteral("browser.reindex"));
	}

	//! The normal path is unchanged: a store with rows shows its count and date, not an error.
	void aBuiltIndexStillShowsItsCount()
	{
		QVERIFY2(writeStore(storePath(), storeDocument(3)), qPrintable(storePath()));
		BrowserIndex::instance().reload();
		BrowserSearchView view(nullptr);
		const QString shown = view.scanStatusText();
		QVERIFY2(shown.contains(QStringLiteral("3 files")), qPrintable(shown));
		QVERIFY2(!shown.contains(QStringLiteral("could not be read")), qPrintable(shown));
		QVERIFY2(view.statusText().isEmpty() || !view.statusText().contains(QStringLiteral("could not be read")),
			qPrintable(view.statusText()));  // the search's own line is not where the index reports
	}

	//! The way out works: once the store is readable again the same poll shows the index, so the
	//! message is not sticky and a repaired (or rescanned) store clears it.
	void aRepairedIndexClearsTheMessage()
	{
		QVERIFY2(writeStore(storePath(), QByteArrayLiteral("[1,2,3]")), qPrintable(storePath()));
		BrowserIndex::instance().reload();
		BrowserSearchView view(nullptr);
		QVERIFY2(view.scanStatusText().contains(QStringLiteral("could not be read")),
			qPrintable(view.scanStatusText()));
		QVERIFY2(writeStore(storePath(), storeDocument(2)), qPrintable(storePath()));
		BrowserIndex::instance().reload();
		view.refreshIndexStatus();
		const QString shown = view.scanStatusText();
		QVERIFY2(shown.contains(QStringLiteral("2 files")), qPrintable(shown));
		QVERIFY2(!shown.contains(QStringLiteral("could not be read")), qPrintable(shown));
	}

private:
	//! The store file ZENE_BROWSER_INDEX points this suite at.
	static QString storePath() { return BrowserIndex::instance().storePath(); }

	QTemporaryDir m_dir;
};

QTEST_MAIN(BrowserIndexErrorViewTest)
#include "BrowserIndexErrorViewTest.moc"
