/*
 * BrowserCollectionStoreWriteTest.cpp - a collection store write the kernel cuts short is refused, not published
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
/*! cluster new-p17-271: browser.collection_save and browser.collection_remove write the whole collections store
 *  (browser-collections.json) or nothing. A write the kernel cuts short (RLIMIT_FSIZE, so it is deterministic) is
 *  refused, and the store on disk keeps what it had.
 *  cluster new-p17-270: a collection name is trimmed by save, run and remove alike, so the name a
 *  collection was saved with always runs and removes it.
 *  cluster new-p17-263: this command-level browser suite also holds the query-argument regression, because
 *  ControlBrowserCommandsTest sits exactly at the file-length gate's 500-code-line ceiling and the blank-'root'
 *  rule is shared with browser.collection_save, which lives here. */

#include <QtTest>

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QScopeGuard>
#include <QTemporaryDir>

#if defined(Q_OS_UNIX)
#include <csignal>
#include <sys/resource.h>
#endif

#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

void touch(const QString& path)
{
	QFile file(path);
	QVERIFY(file.open(QIODevice::WriteOnly));
	file.write("x");
}

#if defined(Q_OS_UNIX)
//! Caps the size any file may grow to for the scope, so a write past it is cut short by the kernel
//! (write returns fewer bytes than asked). The old limit and SIGXFSZ come back when it leaves scope.
class ScopedFileSizeLimit
{
	struct rlimit m_original{};
	void (*m_originalHandler)(int) = SIG_DFL;
	bool m_active = false;

public:
	explicit ScopedFileSizeLimit(rlim_t bytes)
	{
		if (getrlimit(RLIMIT_FSIZE, &m_original) != 0) { return; }
		m_originalHandler = std::signal(SIGXFSZ, SIG_IGN);
		if (m_originalHandler == SIG_ERR) { return; }
		rlimit limited = m_original;
		limited.rlim_cur = bytes;
		m_active = setrlimit(RLIMIT_FSIZE, &limited) == 0;
		if (!m_active) { std::signal(SIGXFSZ, m_originalHandler); }
	}

	~ScopedFileSizeLimit()
	{
		if (m_active)
		{
			setrlimit(RLIMIT_FSIZE, &m_original);
			std::signal(SIGXFSZ, m_originalHandler);
		}
	}

	bool active() const { return m_active; }
};

//! The bytes of the store file, or empty when it cannot be read.
QByteArray readStore(const QString& path)
{
	QFile file(path);
	return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}
#endif

} // namespace

class BrowserCollectionStoreWriteTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		qputenv("ZENE_BROWSER_COLLECTIONS", m_dir.filePath(QStringLiteral("collections.json")).toLocal8Bit());
		Engine::init(true);
		ConfigManager::inst()->setWorkingDir(m_dir.filePath(QStringLiteral("work")));
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! cluster new-p17-270: save() trims a collection's name before it stores it, so run and
	//! remove must trim the same input. Before this, a collection saved from "  Trim Probe  "
	//! was stored as "Trim Probe" but running or removing it with that same input answered
	//! "no collection '  Trim Probe  '".
	void aCollectionNameIsTrimmedWhenRunAndRemoved()
	{
		const auto listed = [](const QString& name) {
			const QJsonArray collections = run(QStringLiteral("browser.collections")).result
				.value(QStringLiteral("collections")).toArray();
			for (const QJsonValue& value : collections)
			{
				if (value.toObject().value(QStringLiteral("name")).toString() == name) { return true; }
			}
			return false;
		};
		const QString samples = ConfigManager::inst()->userSamplesDir();
		QVERIFY(QDir().mkpath(samples));
		touch(samples + QStringLiteral("/trim-probe.wav"));

		const QString unpadded = QStringLiteral("Trim Probe");
		// A failed assertion returns from the slot early: remove the collection even then, so the
		// store the other slots count is not left holding this one.
		const auto cleanup = qScopeGuard([&] {
			run(QStringLiteral("browser.collection_remove"), {{QStringLiteral("name"), unpadded}});
		});
		const ControlResult saved = run(QStringLiteral("browser.collection_save"),
			{{QStringLiteral("name"), QStringLiteral("  Trim Probe  ")},
				{QStringLiteral("text"), QStringLiteral("name:trim-probe")},
				{QStringLiteral("root"), QStringLiteral("samples")}});
		QVERIFY2(saved.ok, qPrintable(saved.errorMessage));
		QCOMPARE(saved.result.value(QStringLiteral("name")).toString(), unpadded);
		QVERIFY(listed(unpadded));
		QVERIFY(!listed(QStringLiteral("  Trim Probe  ")));

		// The name the store holds is the one run accepts, whichever spelling of it is supplied.
		const ControlResult ran = run(QStringLiteral("browser.collection_run"),
			{{QStringLiteral("name"), QStringLiteral("  Trim Probe  ")}});
		QVERIFY2(ran.ok, qPrintable(ran.errorMessage));
		QCOMPARE(ran.result.value(QStringLiteral("collection")).toString(), unpadded);
		QCOMPARE(ran.result.value(QStringLiteral("matched")).toInt(), 1);
		QVERIFY(run(QStringLiteral("browser.collection_run"), {{QStringLiteral("name"), unpadded}}).ok);

		// A name that is not stored after trimming is still not found.
		QCOMPARE(run(QStringLiteral("browser.collection_run"), {{QStringLiteral("name"), QStringLiteral("  Missing  ")}}).errorKind,
			ControlErrorKind::NotFound);

		// Removal takes the same spelling and is still one undo step.
		const ControlResult removed = run(QStringLiteral("browser.collection_remove"),
			{{QStringLiteral("name"), QStringLiteral("  Trim Probe  ")}});
		QVERIFY2(removed.ok, qPrintable(removed.errorMessage));
		QCOMPARE(removed.result.value(QStringLiteral("removed")).toString(), unpadded);
		QVERIFY(!listed(unpadded));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(listed(unpadded));
		QVERIFY(run(QStringLiteral("browser.collection_remove"), {{QStringLiteral("name"), unpadded}}).ok);
		QVERIFY(!listed(unpadded));
	}

	//! A store write the kernel cuts short is a failed save or removal, and the store keeps what it had.
	//! Before this, writeAll() ignored QSaveFile::write's result and committed the partial JSON, so the
	//! command answered success and the store on disk was 8 bytes of JSON.
	void aShortCollectionStoreWriteIsRefusedNotPublished()
	{
#if defined(Q_OS_UNIX)
		const QString store = m_dir.filePath(QStringLiteral("collections.json"));
		QVERIFY(run(QStringLiteral("browser.collection_save"), {{QStringLiteral("name"), QStringLiteral("Snares")},
			{QStringLiteral("text"), QStringLiteral("name:snare")}}).ok);
		// Large enough that every store written below is bigger than Qt's write buffer: such a write goes
		// straight to the file, and the kernel cuts it short after 8 bytes without an error the write reports.
		const QString bigText = QString(20000, QLatin1Char('h'));
		QVERIFY(run(QStringLiteral("browser.collection_save"), {{QStringLiteral("name"), QStringLiteral("Hats")},
			{QStringLiteral("text"), bigText}}).ok);
		QFile before(store);
		QVERIFY(before.open(QIODevice::ReadOnly));
		const QByteArray original = before.readAll();
		before.close();
		QVERIFY(original.size() > 20000);

		// The save below writes the whole store, and the removal leaves Hats in it: both are cut short.
		{
			ScopedFileSizeLimit limit(8);
			QVERIFY2(limit.active(), "RLIMIT_FSIZE could not be lowered, so no write can be cut short");
			const ControlResult saved = run(QStringLiteral("browser.collection_save"), {{QStringLiteral("name"), QStringLiteral("Drums")},
				{QStringLiteral("text"), QStringLiteral("name:kick")}});
			QVERIFY2(!saved.ok, "a save whose store write was cut short was reported as success");
			QCOMPARE(saved.errorKind, ControlErrorKind::Refused);
			const ControlResult removed = run(QStringLiteral("browser.collection_remove"), {{QStringLiteral("name"), QStringLiteral("Snares")}});
			QVERIFY2(!removed.ok, "a removal whose store write was cut short was reported as success");
			QCOMPARE(removed.errorKind, ControlErrorKind::Refused);
		}

		QFile after(store);
		QVERIFY(after.open(QIODevice::ReadOnly));
		QCOMPARE(after.readAll(), original);
		after.close();
		const ControlResult listed = run(QStringLiteral("browser.collections"));
		QVERIFY2(listed.ok, qPrintable(listed.errorMessage));
		QCOMPARE(listed.result.value(QStringLiteral("collections")).toArray().size(), 2);
#else
		QSKIP("RLIMIT_FSIZE is POSIX-only, so a store write cannot be cut short here");
#endif
	}

	//! An undo or redo whose store write the kernel cuts short is refused, and the store keeps the bytes it
	//! had. Before this, the undo and redo callbacks dropped writeAll's result, so control.undo and
	//! control.redo answered success over a store that did not change.
	void aShortUndoOrRedoOfTheStoreIsRefused()
	{
#if defined(Q_OS_UNIX)
		const QString store = m_dir.filePath(QStringLiteral("collections.json"));
		const QString bigText = QString(20000, QLatin1Char('h'));
		QVERIFY(run(QStringLiteral("browser.collection_save"), {{QStringLiteral("name"), QStringLiteral("Snares")},
			{QStringLiteral("text"), QStringLiteral("name:snare")}}).ok);
		QVERIFY(run(QStringLiteral("browser.collection_save"), {{QStringLiteral("name"), QStringLiteral("Hats")},
			{QStringLiteral("text"), bigText}}).ok);

		// Undo: removing Snares leaves the big Hats store. Undoing the removal rewrites the bigger store, cut short.
		QVERIFY(run(QStringLiteral("browser.collection_remove"), {{QStringLiteral("name"), QStringLiteral("Snares")}}).ok);
		const QByteArray withoutSnares = readStore(store);
		QVERIFY(!withoutSnares.isEmpty());
		{
			ScopedFileSizeLimit limit(8);
			QVERIFY2(limit.active(), "RLIMIT_FSIZE could not be lowered, so no write can be cut short");
			const ControlResult undone = run(QStringLiteral("control.undo"));
			QVERIFY2(!undone.ok, "an undo whose store write was cut short was reported as success");
			QCOMPARE(undone.errorKind, ControlErrorKind::Refused);
			QVERIFY2(undone.errorMessage.contains(QStringLiteral("NOT restored")), qPrintable(undone.errorMessage));
		}
		QCOMPARE(readStore(store), withoutSnares);

		// Redo: saving Snares and undoing that save (no limit) leaves the store as it was; the redo writes the bigger store back, cut short.
		QVERIFY(run(QStringLiteral("browser.collection_save"), {{QStringLiteral("name"), QStringLiteral("Snares")},
			{QStringLiteral("text"), QStringLiteral("name:snare")}}).ok);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		const QByteArray beforeRedo = readStore(store);
		QCOMPARE(beforeRedo, withoutSnares);
		{
			ScopedFileSizeLimit limit(8);
			QVERIFY2(limit.active(), "RLIMIT_FSIZE could not be lowered, so no write can be cut short");
			const ControlResult redone = run(QStringLiteral("control.redo"));
			QVERIFY2(!redone.ok, "a redo whose store write was cut short was reported as success");
			QCOMPARE(redone.errorKind, ControlErrorKind::Refused);
			QVERIFY2(redone.errorMessage.contains(QStringLiteral("NOT re-applied")), qPrintable(redone.errorMessage));
		}
		QCOMPARE(readStore(store), beforeRedo);
		const ControlResult listed = run(QStringLiteral("browser.collections"));
		QVERIFY2(listed.ok, qPrintable(listed.errorMessage));
		QCOMPARE(listed.result.value(QStringLiteral("collections")).toArray().size(), 1);
#else
		QSKIP("RLIMIT_FSIZE is POSIX-only, so a store write cannot be cut short here");
#endif
	}

	//! cluster new-p17-263: a PRESENT but empty 'root' is a REFUSAL, not "no root given" -
	//! in browser.query and in every other path through the same argument reader. The
	//! caller named a root and named nothing, so a roots-wide answer would search every
	//! root instead of the one asked for, silently. An ABSENT key still walks every root,
	//! and a real root id still narrows. Before this, 'root' was trimmed and an empty
	//! result meant "no filter", so the invalid explicit filter broadened the query.
	void aBlankRootFilterIsRefusedNotBroadened()
	{
		QVERIFY2(run(QStringLiteral("browser.query")).ok, "an omitted root no longer walks every root");
		const ControlResult blank = run(QStringLiteral("browser.query"), {{QStringLiteral("root"), QString()}});
		QCOMPARE(blank.ok, false);
		QCOMPARE(blank.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY(blank.errorMessage.contains(QStringLiteral("root")));
		QCOMPARE(run(QStringLiteral("browser.query"), {{QStringLiteral("root"), QStringLiteral("   ")}}).errorKind,
			ControlErrorKind::InvalidArgs);
		QVERIFY2(run(QStringLiteral("browser.query"), {{QStringLiteral("root"), QStringLiteral("samples")}}).ok,
			"a real root id was refused");

		// A saved search runs through the same reader: a collection whose root is blank
		// could only ever run as a roots-wide search, so it is refused at save and the
		// store gains nothing.
		const QString probe = QStringLiteral("Blank Root Probe");
		const ControlResult saved = run(QStringLiteral("browser.collection_save"),
			{{QStringLiteral("name"), probe}, {QStringLiteral("root"), QString()}});
		QCOMPARE(saved.errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(run(QStringLiteral("browser.collection_run"), {{QStringLiteral("name"), probe}}).errorKind,
			ControlErrorKind::NotFound);
	}

private:
	QTemporaryDir m_dir;
};

QTEST_MAIN(BrowserCollectionStoreWriteTest)
#include "BrowserCollectionStoreWriteTest.moc"
