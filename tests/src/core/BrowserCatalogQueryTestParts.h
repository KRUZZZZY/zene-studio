/*
 * BrowserCatalogQueryTestParts.h - included by BrowserCatalogQueryTest.cpp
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
 */

//! Every tag and category this file writes belongs to the temporary tree.
//! A case that tags before the store is redirected files the tag in the
//! user's own browser-tags.json, where an entry for a dead temporary path
//! outlives the run - so the redirect is asserted before any case tags.
void BrowserCatalogQueryTest::theStoreFileIsInsideTheTemporaryTree()
{
	const QString storePath = BrowserTagStore::instance().storePath();
	QVERIFY2(storePath != browserTagStorePath(),
		"the fixture points the tag store at the user's own file");
	QCOMPARE(QFileInfo(storePath).absolutePath(), m_dir.path());
	// The redirect is live: a tag written now reaches that file, so the cases
	// that follow have somewhere inside the temporary tree to persist to.
	QString why;
	QVERIFY2(BrowserTagStore::instance().add(m_wave, QStringLiteral("guard"), &why), qPrintable(why));
	QVERIFY2(QFileInfo::exists(storePath), "the tag was not written to the fixture's store");
}

//! A query matches on the name, on a tag and - with 'probe' - on the embedded
//! metadata. The probe counter is asserted, so "it matched on metadata" is
//! not a claim the test can make without opening the file.
void BrowserCatalogQueryTest::theQueryMatchesNameTagAndMetadata()
{
	BrowserQuery byName;
	byName.path = m_dir.path();
	byName.text = QStringLiteral("kick");
	const BrowserQueryResult named = runBrowserQuery(byName);
	QCOMPARE(named.matched, 1);
	QCOMPARE(named.items.size(), 1);
	QCOMPARE(named.items.first().path, QFileInfo(m_wave).absoluteFilePath());
	QCOMPARE(named.items.first().kind, BrowserKind::Audio);
	QCOMPARE(named.probed, 0);
	QCOMPARE(named.roots.size(), 1);
	QVERIFY(!named.truncated);

	// The same query as a kind filter: the text file is excluded, and so is
	// an audio-only query that names a kind the file does not have.
	BrowserQuery byKind;
	byKind.path = m_dir.path();
	byKind.kind = QStringLiteral("audio");
	QCOMPARE(runBrowserQuery(byKind).matched, 1);
	BrowserQuery wrongKind;
	wrongKind.path = m_dir.path();
	wrongKind.kind = QStringLiteral("preset");
	QCOMPARE(runBrowserQuery(wrongKind).matched, 0);

	// "drum" appears in the file's embedded title and in no file name, so a
	// match here can only come from the metadata probe.
	// 'kind' keeps the probe to the one audio file in the directory, so the
	// probe counter measures the metadata match rather than the file count.
	BrowserQuery byMetadata;
	byMetadata.path = m_dir.path();
	byMetadata.kind = QStringLiteral("audio");
	byMetadata.text = QStringLiteral("drum");
	QCOMPARE(runBrowserQuery(byMetadata).matched, 0);
	byMetadata.probe = true;
	const BrowserQueryResult probed = runBrowserQuery(byMetadata);
	QCOMPARE(probed.matched, 1);
	QCOMPARE(probed.probed, 1);
	QVERIFY(probed.items.first().hasMetadata);
	QCOMPARE(probed.items.first().metadata.title, QStringLiteral("Kick Drum"));

	// A tag filter needs the tag to be there, and matches nothing on its own
	// without one.
	BrowserTagStore::instance().add(m_wave, QStringLiteral("favourite"));
	BrowserQuery byTag;
	byTag.path = m_dir.path();
	byTag.tags = QStringList{QStringLiteral("favourite")};
	QCOMPARE(runBrowserQuery(byTag).matched, 1);
	BrowserQuery missingTag;
	missingTag.path = m_dir.path();
	missingTag.tags = QStringList{QStringLiteral("nope")};
	QCOMPARE(runBrowserQuery(missingTag).matched, 0);
	// Every listed tag must be present: two tags with one absent is no match.
	missingTag.tags.append(QStringLiteral("favourite"));
	QCOMPARE(runBrowserQuery(missingTag).matched, 0);

	// The limit and offset page the same list.
	BrowserQuery paged;
	paged.path = m_dir.path();
	paged.limit = 1;
	const BrowserQueryResult first = runBrowserQuery(paged);
	QCOMPARE(first.items.size(), 1);
	QVERIFY(first.matched >= 2);
	paged.offset = 1;
	const BrowserQueryResult second = runBrowserQuery(paged);
	QCOMPARE(second.items.size(), 1);
	QVERIFY(second.items.first().path != first.items.first().path);
}

//! The category facet (0.5.0 L11, WF-007): ONE category per file, a query's
//! `category` narrows to the files carrying it (case-insensitively, like a
//! tag), and an empty `category` is "any" - it matches every file the other
//! filters let through. The matched item reports the category it carries, so
//! a caller can tell which facet value a row came from.
void BrowserCatalogQueryTest::categoryNarrowsTheQueryAndEmptyMeansAny()
{
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QString kick = writeFixture(dir.path(), QStringLiteral("kick_48k.wav"), WaveSpec());
	const QString snare = writeFixture(dir.path(), QStringLiteral("snare_48k.wav"), WaveSpec());
	writeText(QDir(dir.path()).filePath(QStringLiteral("notes.txt")), QStringLiteral("x"));
	BrowserTagStore& store = BrowserTagStore::instance();
	QVERIFY(store.setCategory(kick, QStringLiteral("Drums")));
	QVERIFY(store.setCategory(snare, QStringLiteral("Loops")));

	BrowserQuery byCategory;
	byCategory.path = dir.path();
	byCategory.category = QStringLiteral("Drums");
	const BrowserQueryResult drums = runBrowserQuery(byCategory);
	QCOMPARE(drums.matched, 1);
	QCOMPARE(drums.items.first().path, QFileInfo(kick).absoluteFilePath());
	QCOMPARE(drums.items.first().category, QStringLiteral("Drums"));

	// Case-insensitive, as the tag comparison is.
	byCategory.category = QStringLiteral("drums");
	QCOMPARE(runBrowserQuery(byCategory).matched, 1);
	// A category no file carries matches nothing.
	byCategory.category = QStringLiteral("Hats");
	QCOMPARE(runBrowserQuery(byCategory).matched, 0);

	// Empty is "any category": the other filters alone answer, and the
	// files that carry none are in the result set too.
	byCategory.category.clear();
	const BrowserQueryResult any = runBrowserQuery(byCategory);
	QCOMPARE(any.matched, 3);  // two waves + the text file
	QVERIFY(store.clearCategory(snare));
 QCOMPARE(runBrowserQuery(byCategory).matched, 3);  // a file with no category is still in "any"
	byCategory.category = QStringLiteral("Loops");
	QCOMPARE(runBrowserQuery(byCategory).matched, 0);  // ... and out of a named one

	// Category and tag filter together (AND), like every other pair. Kick
	// still carries "Drums" from the first set above (only snare was
	// cleared), so re-setting it is refused - an edit that changes nothing.
	QString why;
	QVERIFY2(!store.setCategory(kick, QStringLiteral("Drums"), &why), qPrintable(why));
	QVERIFY2(why.contains(QStringLiteral("already carries")), qPrintable(why));
	QCOMPARE(store.categoryOf(kick), QStringLiteral("Drums"));
	QVERIFY(store.add(kick, QStringLiteral("favourite")));
	byCategory.category = QStringLiteral("Drums");
	byCategory.tags = QStringList{QStringLiteral("favourite")};
	QCOMPARE(runBrowserQuery(byCategory).matched, 1);
	byCategory.tags.append(QStringLiteral("missing"));
	QCOMPARE(runBrowserQuery(byCategory).matched, 0);

	// Leave the store without categories for the tests that follow.
	QVERIFY(store.clearCategory(kick));
}

//! The store's category table round-trips through its file: what setCategory
//! wrote is what a load reads back, and a store this facet predates (a file
//! with no "categories" key) loads as one with no categories rather than as
//! an error - an old library reads exactly as it did.
void BrowserCatalogQueryTest::theCategoryTableRoundTripsAndAnOldStoreLoadsEmpty()
{
	const QString path = QDir(m_dir.path()).filePath(QStringLiteral("category-round-trip.json"));
	{
		QFile old(QDir(m_dir.path()).filePath(QStringLiteral("category-old.json")));
		QVERIFY(old.open(QIODevice::WriteOnly));
		old.write(R"({"version":1,"tags":{"/tmp/x.wav":["a"]}})");  // no categories key
		old.close();
	}
	BrowserTagStore& store = BrowserTagStore::instance();
	QVERIFY2(store.openAt(path), qPrintable(store.lastError()));
	QCOMPARE(store.allCategories(), QStringList());

	const QString wave = writeFixture(m_dir.path(), QStringLiteral("roundtrip_48k.wav"), WaveSpec());
	QVERIFY2(store.setCategory(wave, QStringLiteral("Ambient")), qPrintable(store.lastError()));
	QCOMPARE(store.categoryOf(wave), QStringLiteral("Ambient"));
	QCOMPARE(store.allCategories(), QStringList{QStringLiteral("Ambient")});
	QCOMPARE(store.filesWithCategory(QStringLiteral("Ambient")), 1);

	// Re-read from the file: the write reached the disk.
	store.clear();  // the in-memory half is gone; only the file remains
	QVERIFY2(store.load(), qPrintable(store.lastError()));
	QCOMPARE(store.categoryOf(wave), QStringLiteral("Ambient"));

	// An older store file - tags only, no categories table - is not an error.
	QVERIFY2(store.openAt(QDir(m_dir.path()).filePath(QStringLiteral("category-old.json"))),
		qPrintable(store.lastError()));
	QCOMPARE(store.allCategories(), QStringList());

	// setCategory over the category a file already carries is not an edit.
	QVERIFY2(store.openAt(path), qPrintable(store.lastError()));
	QString why;
	QVERIFY(!store.setCategory(wave, QStringLiteral("ambient"), &why));  // case-insensitive match
	QVERIFY2(why.contains(QStringLiteral("already carries")), qPrintable(why));
	// And clearing a file that carries none is refused, not a silent no-op.
	QVERIFY(!store.clearCategory(QStringLiteral("/never/seen.wav"), &why));
	QVERIFY(why.contains(QStringLiteral("carries no category")));
}
