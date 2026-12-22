/*
 * ControlBrowserTagUndoTest.cpp - cluster 997: undoing a browser tag/category
 * edit whose audio file was deleted outside the app.
 *
 * The inverse of a tag/category edit is the PAIRED COMMAND, dispatched by
 * control.undo through the registry (ControlBrowserSupport.cpp's
 * browserTagTransaction / browserCategoryTransaction). That replay re-entered
 * the existence-checked readers (readBrowserFileArgument requires
 * QFileInfo(canonical).isFile()), so `tag a file, delete it, control.undo`
 * refused `not_found` and left the tag-store edit in place - even though the
 * transaction claims unconditional reversibility and BrowserTagStore itself
 * needs no audio file (it keys by canonical path).
 *
 * This is a second binary because the file-length ratchet is not moved for a
 * bug fix: ControlBrowserCommandsTest.cpp already holds the base 500 code
 * lines. The fixture mirrors that file's (own temp dir, own tag store), and
 * the store-file read-backs (tagsOnDisk / categoryOnDisk) are the same
 * evidence standard: the write - or the undo - must reach the STORE FILE.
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

#include <QtTest>

#include <QDir>
#include <QFileInfo>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>

#include "BrowserCatalog.h"
#include "BrowserTestSupport.h"
#include "ControlRegistry.h"
#include "Engine.h"

using namespace lmms;
using namespace browserfixture;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = QJsonObject())
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The tags of \a path as the STORE FILE holds them, read back from disk: the
//! only evidence that a write (or an undo) actually reached the user's library.
QStringList tagsOnDisk(const QString& storePath, const QString& path)
{
	const QString saved = BrowserTagStore::instance().storePath();
	BrowserTagStore::instance().openAt(storePath);
	const QStringList tags = BrowserTagStore::instance().tagsOf(path);
	BrowserTagStore::instance().openAt(saved);
	return tags;
}

//! The category of \a path as the STORE FILE holds it, read back from disk -
//! the same evidence standard as tagsOnDisk, for the category facet.
QString categoryOnDisk(const QString& storePath, const QString& path)
{
	const QString saved = BrowserTagStore::instance().storePath();
	BrowserTagStore::instance().openAt(storePath);
	const QString category = BrowserTagStore::instance().categoryOf(path);
	BrowserTagStore::instance().openAt(saved);
	return category;
}

//! Cluster 997: the deleted-fixture slot's exit guard. Whether the slot passes
//! or aborts on a failed undo, the shared store must not keep the fixture's
//! tag/category: later slots assert an empty library. Runs in the destructor
//! so a QVERIFY abort still cleans up; results are ignored on purpose.
struct DeletedFileCleanup
{
	QString store;
	QString doomed;
	QString doomedCat;

	~DeletedFileCleanup()
	{
		if (!doomed.isEmpty())
		{
			writeWave(doomed, WaveSpec());
			if (!tagsOnDisk(store, doomed).isEmpty())
			{
				run(QStringLiteral("browser.tag.remove"),
					{{QStringLiteral("path"), doomed}, {QStringLiteral("tag"), QStringLiteral("gone")}});
			}
		}
		if (!doomedCat.isEmpty())
		{
			writeWave(doomedCat, WaveSpec());
			if (!categoryOnDisk(store, doomedCat).isEmpty())
			{
				run(QStringLiteral("browser.category.clear"),
					{{QStringLiteral("path"), doomedCat}});
			}
		}
	}
};

} // namespace

class ControlBrowserTagUndoTest : public QObject
{
	Q_OBJECT
private slots:

	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
		QVERIFY2(m_dir.isValid(), "no temporary directory for the browser fixtures");
		m_store = QDir(m_dir.path()).filePath(QStringLiteral("browser-tags.json"));
		// The store is a singleton shared with the engine test's fixtures; point
		// it at this test's own file so nothing outside the temporary tree is
		// read or written.
		QVERIFY(BrowserTagStore::instance().openAt(m_store));
	}

	void cleanupTestCase()
	{
		BrowserTagStore::instance().openAt(QDir(m_dir.path()).filePath(QStringLiteral("done.json")));
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! Cluster 997: undoing a tag/category edit whose file was deleted outside
	//! the app must still restore the recorded tag-store state. The inverse is
	//! store-only (BrowserTagStore keys by canonical path and needs no audio
	//! file), yet it replayed through the existence-checked readers, so
	//! control.undo refused `not_found` and left the edit in place. Direct
	//! edits on an absent path must still refuse `not_found`.
	void tagAndCategoryUndoSurvivesFileDeletion()
	{
		const QString doomed = QDir(m_dir.path()).filePath(QStringLiteral("doomed_997.wav"));
		const QString doomedCat = QDir(m_dir.path()).filePath(QStringLiteral("doomedcat_997.wav"));
		DeletedFileCleanup cleanup{m_store, doomed, doomedCat};
		QVERIFY(writeWave(doomed, WaveSpec()));

		// tag.add -> delete the file -> control.undo removes the tag again.
		QVERIFY2(run(QStringLiteral("browser.tag.add"),
			{{QStringLiteral("path"), doomed}, {QStringLiteral("tag"), QStringLiteral("gone")}}).ok,
			"the setup tag.add refused");
		QCOMPARE(tagsOnDisk(m_store, doomed), QStringList{QStringLiteral("gone")});
		QVERIFY(QFile::remove(doomed));
		QVERIFY(!QFileInfo(doomed).exists());
		// A direct edit on the now-absent path still refuses NotFound (the
		// existence check is only relaxed for the undo replay).
		QCOMPARE(run(QStringLiteral("browser.tag.add"),
			{{QStringLiteral("path"), doomed}, {QStringLiteral("tag"), QStringLiteral("gone")}}).errorKind,
			ControlErrorKind::NotFound);
		QCOMPARE(run(QStringLiteral("browser.tag.remove"),
			{{QStringLiteral("path"), doomed}, {QStringLiteral("tag"), QStringLiteral("gone")}}).errorKind,
			ControlErrorKind::NotFound);
		const ControlResult undone = run(QStringLiteral("control.undo"));
		QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
		QCOMPARE(undone.result.value(QStringLiteral("restored_by")).toString(),
			QStringLiteral("browser.tag.remove"));
		QVERIFY2(tagsOnDisk(m_store, doomed).isEmpty(),
			"undo left the tag in the store for the deleted file");

		// The inverse run records its own transaction, so a second
		// control.undo reverses it too - still without needing the file.
		const ControlResult redone = run(QStringLiteral("control.undo"));
		QVERIFY2(redone.ok, qPrintable(redone.errorMessage));
		QCOMPARE(tagsOnDisk(m_store, doomed), QStringList{QStringLiteral("gone")});

		// The other direction: tag.remove -> delete -> undo re-adds the tag
		// for the missing path.
		QVERIFY(writeWave(doomed, WaveSpec()));
		QVERIFY2(run(QStringLiteral("browser.tag.remove"),
			{{QStringLiteral("path"), doomed}, {QStringLiteral("tag"), QStringLiteral("gone")}}).ok,
			"the setup tag.remove refused");
		QVERIFY(QFile::remove(doomed));
		const ControlResult restored = run(QStringLiteral("control.undo"));
		QVERIFY2(restored.ok, qPrintable(restored.errorMessage));
		QCOMPARE(restored.result.value(QStringLiteral("restored_by")).toString(),
			QStringLiteral("browser.tag.add"));
		QCOMPARE(tagsOnDisk(m_store, doomed), QStringList{QStringLiteral("gone")});
		// And it reverses again (the recorded inverse of the inverse).
		QVERIFY2(run(QStringLiteral("control.undo")).ok, "the second undo refused");
		QVERIFY2(tagsOnDisk(m_store, doomed).isEmpty(),
			"the second undo did not remove the restored tag");

		// The category pair, same shape: set -> delete -> undo clears it,
		// and a second undo sets it again.
		QVERIFY(writeWave(doomedCat, WaveSpec()));
		QVERIFY(run(QStringLiteral("browser.category.set"),
			{{QStringLiteral("path"), doomedCat}, {QStringLiteral("category"), QStringLiteral("Drums")}}).ok);
		QCOMPARE(categoryOnDisk(m_store, doomedCat), QStringLiteral("Drums"));
		QVERIFY(QFile::remove(doomedCat));
		QCOMPARE(run(QStringLiteral("browser.category.set"),
			{{QStringLiteral("path"), doomedCat}, {QStringLiteral("category"), QStringLiteral("Drums")}}).errorKind,
			ControlErrorKind::NotFound);
		QCOMPARE(run(QStringLiteral("browser.category.clear"),
			{{QStringLiteral("path"), doomedCat}}).errorKind, ControlErrorKind::NotFound);
		const ControlResult catUndone = run(QStringLiteral("control.undo"));
		QVERIFY2(catUndone.ok, qPrintable(catUndone.errorMessage));
		QCOMPARE(catUndone.result.value(QStringLiteral("restored_by")).toString(),
			QStringLiteral("browser.category.clear"));
		QCOMPARE(categoryOnDisk(m_store, doomedCat), QString());
		const ControlResult catRedone = run(QStringLiteral("control.undo"));
		QVERIFY2(catRedone.ok, qPrintable(catRedone.errorMessage));
		QCOMPARE(categoryOnDisk(m_store, doomedCat), QStringLiteral("Drums"));

		// category.clear direction: clear -> delete -> undo sets it back.
		QVERIFY(writeWave(doomedCat, WaveSpec()));
		QVERIFY(run(QStringLiteral("browser.category.clear"),
			{{QStringLiteral("path"), doomedCat}}).ok);
		QVERIFY(QFile::remove(doomedCat));
		const ControlResult catRestored = run(QStringLiteral("control.undo"));
		QVERIFY2(catRestored.ok, qPrintable(catRestored.errorMessage));
		QCOMPARE(catRestored.result.value(QStringLiteral("restored_by")).toString(),
			QStringLiteral("browser.category.set"));
		QCOMPARE(categoryOnDisk(m_store, doomedCat), QStringLiteral("Drums"));

		// The DeletedFileCleanup guard leaves the shared store empty.
		QVERIFY2(tagsOnDisk(m_store, doomed).isEmpty(), "a tag was left in the shared store");
		QCOMPARE(categoryOnDisk(m_store, doomedCat), QStringLiteral("Drums"));
	}

private:
	QTemporaryDir m_dir;
	QString m_store;
};

QTEST_GUILESS_MAIN(ControlBrowserTagUndoTest)
#include "ControlBrowserTagUndoTest.moc"
