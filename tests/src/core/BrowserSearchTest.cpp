/*
 * BrowserSearchTest.cpp - the browser's search expressions, `ext:` in particular:
 *                        a compound preset name (standard.cs.xml) answers the
 *                        compound extension the browser itself lists (*.cs.xml),
 *                        and every file still answers its final dot-part.
 *
 * The two halves of that ONE rule live apart: browserKindForPath() in
 * BrowserCatalog.cpp classifies the compound name as a preset, and fieldHolds()
 * in BrowserSearch.cpp decides what `ext:` accepts. QFileInfo::suffix() reads
 * "standard.cs.xml" as the plain "xml", so a search for `ext:cs.xml` found
 * nothing while the browser listed the file as a preset. These cases pin both
 * halves together, and pin the behaviour that must not change: `ext:xml` still
 * matches the compound name.
 *
 * Headless: a temporary directory, no Engine and no window.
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
 * License along with this program (see COPYING); if not, write to
 * the Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#include <QtTest>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QString>
#include <QTemporaryDir>

#include "BrowserCatalog.h"
#include "BrowserSearch.h"

using namespace lmms;

namespace
{

//! A browsed item for @a path, carrying what the walk gives it.
BrowserItem itemFor(const QString& path)
{
	BrowserItem item;
	item.path = path;
	item.name = QFileInfo(path).fileName();
	item.kind = browserKindForPath(path);
	return item;
}

//! Whether the expression @a text matches the item at @a path.
bool expressionMatches(const QString& text, const QString& path)
{
	const BrowserSearch search(text);
	return search.matches(itemFor(path));
}

//! Writes @a text to @a directory/@a name; false when the file could not be written.
bool writeFile(const QString& directory, const QString& name, const QString& text)
{
	QFile file(QDir(directory).filePath(name));
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) { return false; }
	const QByteArray bytes = text.toUtf8();
	return file.write(bytes) == bytes.size();
}

} // namespace

class BrowserSearchTest : public QObject
{
	Q_OBJECT
private slots:

	void initTestCase()
	{
		QVERIFY2(m_dir.isValid(), "no temporary directory for the browser search fixtures");
		// The query path reads the tag store: keep it inside the temporary tree, so
		// this process neither reads nor writes the user's own store.
		BrowserTagStore& store = BrowserTagStore::instance();
		QVERIFY2(store.openAt(QDir(m_dir.path()).filePath(QStringLiteral("tags.json"))),
			qPrintable(store.lastError()));
		// A preset the browser lists by its compound name, and the plain XML file
		// that must NOT be swept into a compound-extension match.
		QVERIFY(writeFile(m_dir.path(), QStringLiteral("standard.cs.xml"), QStringLiteral("<?xml version=\"1.0\"?>")));
		QVERIFY(writeFile(m_dir.path(), QStringLiteral("a.xml"), QStringLiteral("<x/>")));
	}

	//! The regression: a file the browser lists as a preset by its compound name
	//! answers `ext:cs.xml` - the extension its own Presets filter writes - and
	//! not only its last dot-part.
	void extMatchesTheCompoundPresetExtension()
	{
		const QString preset = QStringLiteral("/music/standard.cs.xml");
		QVERIFY(expressionMatches(QStringLiteral("ext:cs.xml"), preset));
		// The leading dot is accepted, as it is for a plain extension.
		QVERIFY(expressionMatches(QStringLiteral("ext:.cs.xml"), preset));
		// The term is lowercased before it is compared.
		QVERIFY(expressionMatches(QStringLiteral("ext:CS.XML"), preset));
	}

	//! Behaviour that must NOT change: the final dot-part still answers, for the
	//! compound name and for every other file.
	void extKeepsTheFinalDotPartAnswer()
	{
		QVERIFY(expressionMatches(QStringLiteral("ext:xml"), QStringLiteral("/music/standard.cs.xml")));
		QVERIFY(expressionMatches(QStringLiteral("ext:xpf"), QStringLiteral("/music/lead.xpf")));
	}

	//! The negative control: the compound extension matches the compound NAME
	//! only, so a plain .xml file (or a file that merely ends the same way) is
	//! not swept in.
	void extDoesNotMatchAPlainXmlFile()
	{
		QVERIFY(!expressionMatches(QStringLiteral("ext:cs.xml"), QStringLiteral("/music/a.xml")));
		QVERIFY(!expressionMatches(QStringLiteral("ext:cs.xml"), QStringLiteral("/music/standard.cs.xml.bak")));
	}

	//! The two halves of one rule, asserted together: the browser classifies the
	//! compound name as a preset AND `ext:` accepts the compound extension. If
	//! either half moves, this fails and the pair is fixed together.
	void theCompoundNameIsAPresetToTheBrowser()
	{
		QCOMPARE(browserKindForPath(QStringLiteral("/music/standard.cs.xml")), BrowserKind::Preset);
		QVERIFY(expressionMatches(QStringLiteral("kind:preset"), QStringLiteral("/music/standard.cs.xml")));
	}

	//! The reported symptom, through the real query entry point: searching
	//! `ext:cs.xml` finds standard.cs.xml in a walked directory - and finds only it.
	void theQueryFindsTheCompoundPreset()
	{
		BrowserQuery query;
		query.path = m_dir.path();
		query.text = QStringLiteral("ext:cs.xml");
		const BrowserQueryResult result = runBrowserQuery(query);
		QCOMPARE(result.matched, 1);
		QCOMPARE(result.items.size(), 1);
		QCOMPARE(result.items.first().path,
			QFileInfo(QDir(m_dir.path()).filePath(QStringLiteral("standard.cs.xml"))).absoluteFilePath());
		QCOMPARE(result.items.first().kind, BrowserKind::Preset);
		QCOMPARE(result.probed, 0);
		QVERIFY(!result.truncated);
	}

	//! The same walk keeps finding BOTH fixtures by the final dot-part.
	void theQueryKeepsTheFinalDotPartAnswer()
	{
		BrowserQuery query;
		query.path = m_dir.path();
		query.text = QStringLiteral("ext:xml");
		QCOMPARE(runBrowserQuery(query).matched, 2);
	}

private:
	QTemporaryDir m_dir;
};

QTEST_GUILESS_MAIN(BrowserSearchTest)
#include "BrowserSearchTest.moc"
