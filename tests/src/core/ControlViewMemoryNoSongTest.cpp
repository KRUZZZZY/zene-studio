/*
 * ControlViewMemoryNoSongTest.cpp - location.* and selection.* with no song container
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
 * License along with this program (see COPYING);
 * if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 */

/*! The view-memory commands are GUI commands (`guiCommand` sets requiresEngine false,
 *  src/gui/ControlGuiSupport.cpp:34-43), so the registry does not refuse them in the window
 *  every instance has between the control socket opening (src/core/main.cpp:1462) and
 *  Engine::init() (:1479): a client can send location.save or location.remove there. Both
 *  reach storeEntries, which marked the project with Engine::getSong()->setModified() and
 *  no null check (BUG 8). With no song that pointer is null - Engine::destroy() nulls it
 *  (include/Engine.h getSong; src/core/Engine.cpp deleteHelper) - and the handler crashed.
 *  The list does not need a song: ViewMemory is its own project section (src/core/ViewMemory.cpp)
 *  and addUndoStep() already returns when there is no journal (src/core/ControlReversibility.cpp:147-152).
 *
 *  Headless, with no clock, sleep or thread: Engine::destroy() is the only headless way to
 *  reach a song-less engine, so each test that needs it drops the engine itself and the
 *  cleanup tolerates an engine already gone (the pattern of ControlTrackRouteNoSongTest). */

#include <QtTest>

#include <QJsonArray>
#include <QJsonObject>

#include "ControlRegistry.h"
#include "Engine.h"
#include "Song.h"
#include "ViewMemory.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The 'count' a view-memory list reports for the entries it holds now.
int countOf(const QString& listId)
{
	return run(listId).result.value(QStringLiteral("count")).toInt();
}

//! A memory location entry as location.save stores it; seeded directly, as a project load would.
QJsonObject locationEntry(const QString& name)
{
	return {{QStringLiteral("name"), name}, {QStringLiteral("tick"), 960}};
}

} // namespace

class ControlViewMemoryNoSongTest : public QObject
{
	Q_OBJECT

private slots:

	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		dropEngine();
	}

	//! Normal path, live song: a save and a remove still mark the project modified. The guard
	//! must not turn a real edit into a silent one.
	void liveSongSaveAndRemoveStillMarkTheProjectModified()
	{
		QVERIFY(Engine::getSong() != nullptr);
		ViewMemory::instance().setEntries(ViewMemory::Kind::Location, {});
		Engine::getSong()->noteProjectSaved(QString());
		const ControlResult saved = run(QStringLiteral("location.save"),
			{{QStringLiteral("name"), QStringLiteral("verse")}, {QStringLiteral("tick"), 960}});
		QVERIFY2(saved.ok, qPrintable(saved.errorMessage));
		QVERIFY2(Engine::getSong()->isModified(), "a saved memory location left the project marked clean");
		QCOMPARE(countOf(QStringLiteral("location.list")), 1);
		Engine::getSong()->noteProjectSaved(QString());
		const ControlResult removed = run(QStringLiteral("location.remove"), {{QStringLiteral("name"), QStringLiteral("verse")}});
		QVERIFY2(removed.ok, qPrintable(removed.errorMessage));
		QVERIFY2(Engine::getSong()->isModified(), "a removed memory location left the project marked clean");
		QCOMPARE(countOf(QStringLiteral("location.list")), 0);
	}

	//! Failure path, no song: saving a location reaches storeEntries with Engine::getSong() null.
	//! It used to dereference it; it must store the entry and keep the command's contract instead.
	void saveWithNoSongStoresTheLocationWithoutCrashing()
	{
		dropEngine();
		QVERIFY(Engine::getSong() == nullptr);
		ViewMemory::instance().setEntries(ViewMemory::Kind::Location, {});
		const ControlResult saved = run(QStringLiteral("location.save"),
			{{QStringLiteral("name"), QStringLiteral("verse")}, {QStringLiteral("tick"), 960}});
		QVERIFY2(saved.ok, qPrintable(saved.errorMessage));
		QCOMPARE(saved.result.value(QStringLiteral("changed")).toBool(), true);
		QCOMPARE(countOf(QStringLiteral("location.list")), 1);
	}

	//! Failure path, no song, the other exit into storeEntries and the other kind: remove (the
	//! entries are seeded directly, as a project load would). selection.remove shares storeEntries.
	void removeWithNoSongForgetsTheEntryWithoutCrashing()
	{
		dropEngine();
		QVERIFY(Engine::getSong() == nullptr);
		ViewMemory::instance().setEntries(ViewMemory::Kind::Location, {locationEntry(QStringLiteral("verse"))});
		ViewMemory::instance().setEntries(ViewMemory::Kind::Selection,
			{QJsonObject{{QStringLiteral("name"), QStringLiteral("intro")}}});
		const ControlResult removedEntry = run(QStringLiteral("location.remove"), {{QStringLiteral("name"), QStringLiteral("verse")}});
		QVERIFY2(removedEntry.ok, qPrintable(removedEntry.errorMessage));
		QCOMPARE(countOf(QStringLiteral("location.list")), 0);
		const ControlResult removedSelection = run(QStringLiteral("selection.remove"), {{QStringLiteral("name"), QStringLiteral("intro")}});
		QVERIFY2(removedSelection.ok, qPrintable(removedSelection.errorMessage));
		QCOMPARE(countOf(QStringLiteral("selection.list")), 0);
	}

private:
	//! Destroys the engine only while it is still alive: Engine::destroy() twice is not safe.
	static void dropEngine()
	{
		if (Engine::getSong() != nullptr) { Engine::destroy(); }
	}
};

QTEST_GUILESS_MAIN(ControlViewMemoryNoSongTest)

#include "ControlViewMemoryNoSongTest.moc"
