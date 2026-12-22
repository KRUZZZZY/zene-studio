/*
 * BrowserIndexScanProgressTest.cpp - overlapping roots count each unique file once in scan progress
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
/*! cluster new-p16-310: admit() counted a file in Status::scanned before the duplicate check, so
 *  overlapping or repeated scan roots inflated the progress count beyond the unique files found.
 *  One scan, a small tree, no clock, no sleep, no race: scanNow is synchronous. */

#include <QtTest>

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include "BrowserIndex.h"

using namespace lmms;

namespace
{

//! A one-byte file under @a directory named @a name: features are off, so it is never opened.
void writeFile(const QString& directory, const QString& name)
{
	QFile file(QDir(directory).filePath(name));
	QVERIFY2(file.open(QIODevice::WriteOnly), qPrintable(file.fileName()));
	QCOMPARE(file.write("x"), qint64(1));
	file.close();
}

} // namespace

class BrowserIndexScanProgressTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY2(m_store.isValid(), "no temporary directory for the index store");
		QVERIFY2(m_tree.isValid(), "no temporary directory for the scanned tree");
		// The store of its own, outside the scanned tree, as the sibling browser tests do.
		qputenv("ZENE_BROWSER_INDEX", m_store.filePath(QStringLiteral("index.json")).toLocal8Bit());
	}

	void cleanupTestCase()
	{
		qunsetenv("ZENE_BROWSER_INDEX");
	}

	//! The defect: overlapping roots list a file once (Walk::seen), so the progress
	//! count must not count the duplicate visits either.
	void overlappingRootsCountEachFileOnce()
	{
		const QString root = m_tree.filePath(QStringLiteral("library"));
		const QString sub = QDir(root).filePath(QStringLiteral("sub"));
		QVERIFY(QDir().mkpath(sub));
		writeFile(root, QStringLiteral("a.wav"));
		writeFile(sub, QStringLiteral("b.wav"));
		writeFile(sub, QStringLiteral("c.wav"));

		BrowserIndex& index = BrowserIndex::instance();
		index.reload();
		// Root, its own subdirectory, and the root again: 8 visits, 3 unique files.
		QVERIFY(index.scanNow(QStringList{root, sub, root}, false, 0));
		QVERIFY2(index.status().error.isEmpty(), qPrintable(index.status().error));
		QCOMPARE(index.status().entries, 3);
		QCOMPARE(index.entries().size(), std::size_t{3});
		QCOMPARE(index.status().scanned, 3);
		QCOMPARE(index.status().analysed, 0);
		QVERIFY(!index.status().truncated);
	}

	//! The normal path: one root counts every file it holds, exactly once each.
	void aSingleRootCountsEveryFileOnce()
	{
		const QString root = m_tree.filePath(QStringLiteral("library"));
		BrowserIndex& index = BrowserIndex::instance();
		index.reload();
		QVERIFY(index.scanNow(QStringList{root}, false, 0));
		QVERIFY2(index.status().error.isEmpty(), qPrintable(index.status().error));
		QCOMPARE(index.status().entries, 3);
		QCOMPARE(index.status().scanned, 3);
	}

private:
	QTemporaryDir m_store;
	QTemporaryDir m_tree;
};

QTEST_GUILESS_MAIN(BrowserIndexScanProgressTest)
#include "BrowserIndexScanProgressTest.moc"
