/*
 * BrowserIndexCancelTest.cpp - a cancelled scan reports how far it got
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
 * License along with this program; if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */
/*! cluster new-p17-242: BrowserIndex::scan copied the walk's progress into Status only every
 *  64 files (reportProgress), and the cancelled branch dropped the final counts, so
 *  browser.index_status reported scanned: 0 after a scan cancelled at file 37. The cancelled
 *  (and failed-save) branches now publish the walk's final scanned/analysed. Cancellation is
 *  injected through the scan-progress probe at an exact file count: no sleep, no race, no
 *  worker thread (scanNow is synchronous). The previous index is kept in both failure cases. */

#include <QtTest>

#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include "BrowserIndex.h"

using namespace lmms;

namespace
{

//! The scanned count at which the probe cancels the running scan; -1 disables it.
int s_cancelAtScanned = -1;

//! The scan-progress probe: cancel as soon as the walk has counted s_cancelAtScanned files.
void cancelAtScanned(int scanned, int)
{
	if (s_cancelAtScanned >= 0 && scanned >= s_cancelAtScanned) { BrowserIndex::instance().cancel(); }
}

//! Installs the cancellation probe for the enclosing scope and removes it on exit.
struct ScanProbeScope
{
	explicit ScanProbeScope(int cancelAt)
	{
		s_cancelAtScanned = cancelAt;
		BrowserIndex::setScanProgressProbeForTesting(&cancelAtScanned);
	}
	~ScanProbeScope()
	{
		BrowserIndex::setScanProgressProbeForTesting(nullptr);
		s_cancelAtScanned = -1;
	}
	ScanProbeScope(const ScanProbeScope&) = delete;
	ScanProbeScope& operator=(const ScanProbeScope&) = delete;
};

//! One tiny silent PCM wav at @a path: a real audio file the scan measures when features are on.
bool writeTone(const QString& path)
{
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) { return false; }
	QDataStream out(&file);
	out.setByteOrder(QDataStream::LittleEndian);
	constexpr qint32 rate = 22050;
	constexpr qint32 frames = 512;
	constexpr qint32 dataBytes = frames * 2;
	out << quint32(0x46464952) << quint32(36 + dataBytes) << quint32(0x45564157) << quint32(0x20746d66)
		<< quint32(16) << quint16(1) << quint16(1) << quint32(rate) << quint32(rate * 2) << quint16(2) << quint16(16)
		<< quint32(0x61746164) << quint32(dataBytes);
	for (qint32 i = 0; i < frames; ++i) { out << qint16(0); }
	const bool ok = out.status() == QDataStream::Ok;
	file.close();
	return ok;
}

//! @a count tone files named prefixNNNN.wav under @a dir (created).
bool writeTree(const QString& dir, int count, const QString& prefix)
{
	if (!QDir().mkpath(dir)) { return false; }
	for (int i = 0; i < count; ++i)
	{
		const QString name = QStringLiteral("%1%2.wav").arg(prefix).arg(i, 4, 10, QLatin1Char('0'));
		if (!writeTone(QDir(dir).filePath(name))) { return false; }
	}
	return true;
}

} // namespace

class BrowserIndexCancelTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY2(m_store.isValid(), "no temporary directory for the index store");
		QVERIFY2(m_tree.isValid(), "no temporary directory for the scanned tree");
		QFile blocker(QDir(m_store.path()).filePath(QStringLiteral("blocker")));
		QVERIFY2(blocker.open(QIODevice::WriteOnly), "the unwritable-store blocker could not be created");
		QCOMPARE(blocker.write("not a folder"), qint64(12));
		blocker.close();
		useGoodStore();
	}

	void cleanupTestCase()
	{
		BrowserIndex::setScanProgressProbeForTesting(nullptr);
		qunsetenv("ZENE_BROWSER_INDEX");
	}

	//! The defect: a scan cancelled after 37 of 100 files reports scanned/analysed 37, not the
	//! 64-file checkpoint (0), and the previously published index is kept.
	void cancelledScanReportsFinalCounts()
	{
		BrowserIndex& index = BrowserIndex::instance();
		useGoodStore();
		const QString base = m_tree.filePath(QStringLiteral("base-cancel"));
		QVERIFY(writeTree(base, 2, QStringLiteral("base")));
		QVERIFY(index.scanNow(QStringList{base}, false, 0));
		QCOMPARE(index.entries().size(), std::size_t{2});

		const QString big = m_tree.filePath(QStringLiteral("big"));
		QVERIFY(writeTree(big, 100, QStringLiteral("probe")));
		{
			ScanProbeScope probe(37);
			QVERIFY(index.scanNow(QStringList{big}, true, BrowserIndex::MaxAnalysed));
		}
		const BrowserIndex::Status status = index.status();
		QVERIFY(!status.running);
		QVERIFY2(status.error.contains(QStringLiteral("cancelled")), qPrintable(status.error));
		QCOMPARE(status.scanned, 37);
		QCOMPARE(status.analysed, 37);
		QCOMPARE(index.entries().size(), std::size_t{2});
	}

	//! The sibling branch: a scan whose store cannot be written reports its full final counts.
	void failedSaveReportsFinalCounts()
	{
		BrowserIndex& index = BrowserIndex::instance();
		useGoodStore();
		const QString base = m_tree.filePath(QStringLiteral("base-save"));
		QVERIFY(writeTree(base, 2, QStringLiteral("base")));
		QVERIFY(index.scanNow(QStringList{base}, false, 0));
		QCOMPARE(index.entries().size(), std::size_t{2});

		useUnwritableStore();
		const QString five = m_tree.filePath(QStringLiteral("five"));
		QVERIFY(writeTree(five, 5, QStringLiteral("five")));
		QVERIFY(index.scanNow(QStringList{five}, true, BrowserIndex::MaxAnalysed));
		const BrowserIndex::Status status = index.status();
		QVERIFY(!status.running);
		QVERIFY2(status.error.contains(QStringLiteral("could not be written")), qPrintable(status.error));
		QCOMPARE(status.scanned, 5);
		QCOMPARE(status.analysed, 5);
		QCOMPARE(index.entries().size(), std::size_t{2});
	}

	//! The normal path: a completed scan publishes its counts and its index, with no error.
	void completedScanReportsFullCounts()
	{
		BrowserIndex& index = BrowserIndex::instance();
		useGoodStore();
		const QString done = m_tree.filePath(QStringLiteral("done"));
		QVERIFY(writeTree(done, 5, QStringLiteral("done")));
		QVERIFY(index.scanNow(QStringList{done}, true, BrowserIndex::MaxAnalysed));
		const BrowserIndex::Status status = index.status();
		QVERIFY(!status.running);
		QVERIFY2(status.error.isEmpty(), qPrintable(status.error));
		QCOMPARE(status.scanned, 5);
		QCOMPARE(status.analysed, 5);
		QCOMPARE(index.entries().size(), std::size_t{5});
	}

private:
	QString goodStore() const { return QDir(m_store.path()).filePath(QStringLiteral("index.json")); }
	QString unwritableStore() const
	{
		return QDir(QDir(m_store.path()).filePath(QStringLiteral("blocker"))).filePath(QStringLiteral("index.json"));
	}
	//! Points the store at the good path and reads it afresh.
	void useGoodStore()
	{
		qputenv("ZENE_BROWSER_INDEX", goodStore().toLocal8Bit());
		BrowserIndex::instance().reload();
	}
	//! Points the store at the unwritable path without reloading: the published index stays in memory.
	void useUnwritableStore() { qputenv("ZENE_BROWSER_INDEX", unwritableStore().toLocal8Bit()); }

	QTemporaryDir m_store;
	QTemporaryDir m_tree;
};

QTEST_GUILESS_MAIN(BrowserIndexCancelTest)
#include "BrowserIndexCancelTest.moc"
