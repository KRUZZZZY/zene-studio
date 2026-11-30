/*
 * BrowserIndexLoadTest.cpp - a damaged index store is reported, not read as an empty index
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
/*! cluster new-p8-288: loadLocked() read the store with QJsonDocument::fromJson() and dropped
 *  the parse error, so a truncated or hand-edited browser-index.json became an empty index that
 *  reported no error at all - a whole-library search returned nothing while the index looked
 *  loaded. A store that does not parse, or does not hold an index document, now sets
 *  Status::error (what browser.index_status carries, src/core/ControlCommandsBrowserIndex.cpp),
 *  and a rescan rebuilds it. Every case writes the store file itself and reads it back through
 *  the index: no clock, no sleep, no race. */

#include <QtTest>

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QTemporaryDir>

#include "BrowserIndex.h"

using namespace lmms;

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

//! One index row, as save() writes it.
QJsonObject storeRow(const QString& path)
{
	return {{QStringLiteral("p"), path}, {QStringLiteral("k"), QStringLiteral("other")},
		{QStringLiteral("s"), 1.0}, {QStringLiteral("m"), 2.0}};
}

//! A store document holding @a rows, laid out as save() lays it out.
QByteArray storeDocument(const QJsonArray& rows)
{
	const QJsonObject all{{QStringLiteral("version"), 1}, {QStringLiteral("built_ms"), 3.0},
		{QStringLiteral("truncated"), false}, {QStringLiteral("dirs"), QJsonArray()},
		{QStringLiteral("entries"), rows}};
	return QJsonDocument(all).toJson(QJsonDocument::Compact);
}

//! A store document holding @a count rows of files under @a dir.
QByteArray numberedStore(const QString& dir, int count)
{
	QJsonArray rows;
	for (int i = 0; i < count; ++i)
	{
		rows.append(storeRow(QDir(dir).filePath(QStringLiteral("row-%1.wav").arg(i, 6, 10, QLatin1Char('0')))));
	}
	return storeDocument(rows);
}

} // namespace

class BrowserIndexLoadTest : public QObject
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

	//! The normal path: a store written as save() writes it is read back, with no load error.
	void aWrittenStoreLoadsWithoutAnError()
	{
		QJsonArray rows;
		for (const QString& path : {QStringLiteral("/library/kick.wav"), QStringLiteral("/library/snare.wav"),
			QStringLiteral("/library/hat.wav")})
		{
			rows.append(storeRow(path));
		}
		QVERIFY2(writeStore(storeFile(), storeDocument(rows)), qPrintable(storeFile()));
		BrowserIndex& index = BrowserIndex::instance();
		index.reload();
		QVERIFY2(index.status().error.isEmpty(), qPrintable(index.status().error));
		const std::vector<BrowserIndexEntry> loaded = index.entries();
		QCOMPARE(loaded.size(), std::size_t{3});
		QCOMPARE(loaded.front().name, QStringLiteral("kick.wav"));
		QCOMPARE(index.status().entries, 3);
	}

	//! The defect: a store cut mid-document is reported as unreadable, not read as an empty index.
	void aTruncatedStoreIsReportedNotReadAsEmpty()
	{
		const QByteArray whole = numberedStore(QStringLiteral("/library"), 3);
		QVERIFY2(writeStore(storeFile(), whole), qPrintable(storeFile()));
		BrowserIndex& index = BrowserIndex::instance();
		index.reload();
		QVERIFY2(index.status().error.isEmpty(), qPrintable(index.status().error));
		QCOMPARE(index.entries().size(), std::size_t{3});

		// An interrupted save or a hand edit leaves the document cut short, as this cut does.
		const QByteArray cut = whole.left(whole.size() / 2);
		QJsonParseError problem{};
		QJsonDocument::fromJson(cut, &problem);
		QVERIFY2(!cut.isEmpty() && problem.error != QJsonParseError::NoError,
			"the cut bytes still parse, so this case would not prove the load path reports a damaged store");
		QVERIFY2(writeStore(storeFile(), cut), qPrintable(storeFile()));
		index.reload();
		QVERIFY2(!index.status().error.isEmpty(),
			"a truncated store was read as an empty index that reported no error");
		QVERIFY2(index.status().error.contains(storeFile()), qPrintable(index.status().error));
		QVERIFY2(index.status().error.contains(QStringLiteral("could not be read")), qPrintable(index.status().error));
		QVERIFY2(index.entries().empty(), "a truncated store contributed entries");
		QCOMPARE(index.status().entries, 0);
	}

	//! A store that parses but holds no index document is the same defect one file over.
	void aStoreThatIsNotAnIndexDocumentIsReported()
	{
		QVERIFY2(writeStore(storeFile(), QByteArrayLiteral("[1,2,3]")), qPrintable(storeFile()));
		BrowserIndex& index = BrowserIndex::instance();
		index.reload();
		QVERIFY2(!index.status().error.isEmpty(), "an array was read as an empty index that reported no error");
		QVERIFY(index.entries().empty());
	}

	//! An empty file (created, never written) is damaged too, not an index that loaded with nothing.
	void anEmptyStoreIsReported()
	{
		QVERIFY2(writeStore(storeFile(), QByteArray()), qPrintable(storeFile()));
		BrowserIndex& index = BrowserIndex::instance();
		index.reload();
		QVERIFY2(!index.status().error.isEmpty(), "an empty store was read as an empty index that reported no error");
		QVERIFY(index.entries().empty());
	}

	//! The other side of the check: a valid store past the index's own bound still loads, to that
	//! bound and no error. The load refuses damaged files, not large ones.
	void aLargeValidStoreLoadsToTheBound()
	{
		QVERIFY2(writeStore(storeFile(), numberedStore(QStringLiteral("/library"), BrowserIndex::MaxEntries + 1)),
			qPrintable(storeFile()));
		BrowserIndex& index = BrowserIndex::instance();
		index.reload();
		QVERIFY2(index.status().error.isEmpty(), qPrintable(index.status().error));
		QCOMPARE(index.entries().size(), static_cast<std::size_t>(BrowserIndex::MaxEntries));
		QVERIFY2(index.status().truncated, "a store past MaxEntries was not reported as truncated");
	}

	//! The way out the error names: a rescan rebuilds a damaged store, and the error clears.
	void aRescanRebuildsADamagedStore()
	{
		QVERIFY2(writeStore(storeFile(), QByteArrayLiteral("{\"version\":1,\"entries\":[")), qPrintable(storeFile()));
		BrowserIndex& index = BrowserIndex::instance();
		index.reload();
		QVERIFY2(!index.status().error.isEmpty(), "a store cut off mid-document was read as an empty index");

		const QString tree = m_tree.filePath(QStringLiteral("library"));
		QVERIFY(QDir().mkpath(tree));
		QFile tone(QDir(tree).filePath(QStringLiteral("kick.wav")));
		QVERIFY(tone.open(QIODevice::WriteOnly));
		QCOMPARE(tone.write("x"), qint64(1));
		tone.close();

		QVERIFY(index.scanNow(QStringList{tree}, false, 0));
		QVERIFY2(index.status().error.isEmpty(), qPrintable(index.status().error));
		QCOMPARE(index.entries().size(), std::size_t{1});
		// The store the rescan wrote is an index document again: the next start reads it, not the damage.
		index.reload();
		QVERIFY2(index.status().error.isEmpty(), qPrintable(index.status().error));
		QCOMPARE(index.entries().size(), std::size_t{1});
	}

private:
	//! The store file ZENE_BROWSER_INDEX points this suite at.
	static QString storeFile() { return BrowserIndex::instance().storePath(); }

	QTemporaryDir m_store;
	QTemporaryDir m_tree;
};

QTEST_GUILESS_MAIN(BrowserIndexLoadTest)
#include "BrowserIndexLoadTest.moc"
