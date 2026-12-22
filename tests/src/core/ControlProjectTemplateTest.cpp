/*
 * ControlProjectTemplateTest.cpp - saving over a template is one undo step.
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
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QTemporaryDir>

#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "ReversibilityTestSupport.h"
#include "Song.h"

using namespace lmms;
using namespace revtest;

class ControlProjectTemplateTest : public QObject
{
	Q_OBJECT

	QTemporaryDir m_dir;

private slots:
	void initTestCase()
	{
		QVERIFY(m_dir.isValid());
		Engine::init(true);
		ConfigManager::inst()->setWorkingDir(m_dir.path());
		ConfigManager::inst()->setValue(QStringLiteral("app"), QStringLiteral("disablebackup"),
			QStringLiteral("0"));
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void replacingTemplateCanBeUndoneAndRedone_data()
	{
		QTest::addColumn<QString>("name");
		QTest::newRow("default") << QString();
		QTest::newRow("named") << QStringLiteral("user-template");
	}

	void replacingTemplateCanBeUndoneAndRedone()
	{
		QFETCH(QString, name);
		const QString fileName = name.isEmpty() ? QStringLiteral("default") : name;
		const QString path = ConfigManager::inst()->userTemplateDir() + fileName + QStringLiteral(".mpt");
		const QString backupPath = path + QStringLiteral(".bak");
		QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));
		const QByteArray previous("previous template bytes");
		const QByteArray staleBackup("previous backup bytes");
		QFile original(path);
		QVERIFY(original.open(QIODevice::WriteOnly | QIODevice::Truncate));
		QCOMPARE(original.write(previous), static_cast<qint64>(previous.size()));
		original.close();
		QFile oldBackup(backupPath);
		QVERIFY(oldBackup.open(QIODevice::WriteOnly | QIODevice::Truncate));
		QCOMPARE(oldBackup.write(staleBackup), static_cast<qint64>(staleBackup.size()));
		oldBackup.close();

		QJsonObject args;
		if (!name.isEmpty()) { args.insert(QStringLiteral("name"), name); }
		const ControlResult saved = run(QStringLiteral("project.save_as_template"), args);
		QVERIFY2(saved.ok, qPrintable(saved.errorMessage));
		QCOMPARE(saved.result.value(QStringLiteral("replaced")).toBool(), true);
		QFile published(path);
		QVERIFY(published.open(QIODevice::ReadOnly));
		const QByteArray current = published.readAll();
		QVERIFY(current != previous);
		QFile publishedBackup(backupPath);
		QVERIFY(publishedBackup.open(QIODevice::ReadOnly));
		QCOMPARE(publishedBackup.readAll(), previous);

		const ControlResult undo = run(QStringLiteral("control.undo"));
		QVERIFY2(undo.ok && undo.result.value(QStringLiteral("undone")).toBool(),
			qPrintable(undo.errorMessage));
		QFile restored(path);
		QVERIFY(restored.open(QIODevice::ReadOnly));
		QCOMPARE(restored.readAll(), previous);
		QFile restoredBackup(backupPath);
		QVERIFY(restoredBackup.open(QIODevice::ReadOnly));
		QCOMPARE(restoredBackup.readAll(), staleBackup);

		const ControlResult redo = run(QStringLiteral("control.redo"));
		QVERIFY2(redo.ok && redo.result.value(QStringLiteral("redone")).toBool(),
			qPrintable(redo.errorMessage));
		QFile redone(path);
		QVERIFY(redone.open(QIODevice::ReadOnly));
		QCOMPARE(redone.readAll(), current);
		QFile redoneBackup(backupPath);
		QVERIFY(redoneBackup.open(QIODevice::ReadOnly));
		QCOMPARE(redoneBackup.readAll(), previous);
	}

	void creatingNamedTemplateCanBeUndoneAndRedone()
	{
		const QString path = ConfigManager::inst()->userTemplateDir() + QStringLiteral("created.mpt");
		QVERIFY(!QFileInfo::exists(path));
		const ControlResult saved = run(QStringLiteral("project.save_as_template"),
			{{QStringLiteral("name"), QStringLiteral("created")}});
		QVERIFY2(saved.ok, qPrintable(saved.errorMessage));
		QFile published(path);
		QVERIFY(published.open(QIODevice::ReadOnly));
		const QByteArray current = published.readAll();

		const ControlResult undo = run(QStringLiteral("control.undo"));
		QVERIFY2(undo.ok && undo.result.value(QStringLiteral("undone")).toBool(),
			qPrintable(undo.errorMessage));
		QVERIFY(!QFileInfo::exists(path));

		const ControlResult redo = run(QStringLiteral("control.redo"));
		QVERIFY2(redo.ok && redo.result.value(QStringLiteral("redone")).toBool(),
			qPrintable(redo.errorMessage));
		QFile redone(path);
		QVERIFY(redone.open(QIODevice::ReadOnly));
		QCOMPARE(redone.readAll(), current);
	}

	//! project.save to \a path, asserted: the tests below need a session that HAS a
	//! project file, because keeping that name is exactly what a template the
	//! command refuses must do.
	void saveSessionTo(const QString& path)
	{
		const ControlResult written = run(QStringLiteral("project.save"),
			{{QStringLiteral("path"), path}});
		QVERIFY2(written.ok, qPrintable(written.errorMessage));
		QCOMPARE(Engine::getSong()->projectFileName(), path);
	}

	//! cluster new-p22-53: a DIRECTORY is not a template. QFileInfo::exists() is
	//! true for one, so project.new handed it to Song::createNewProjectFromTemplate();
	//! loadProject() refuses to read a directory, but that function clears the
	//! session's file name regardless, and the command answered success for a
	//! session it never replaced. Both halves are checked: the typed refusal, and
	//! the session still naming its own file afterwards.
	void projectNewRefusesADirectoryAsTemplate()
	{
		const QString directory = m_dir.path() + QStringLiteral("/a-directory.mpt");
		QVERIFY(QDir().mkpath(directory));
		QVERIFY(QFileInfo(directory).isDir());
		const QString session = m_dir.path() + QStringLiteral("/open-session.mmpz");
		saveSessionTo(session);

		const ControlResult created = run(QStringLiteral("project.new"),
			{{QStringLiteral("template"), directory}});

		// The concrete damage first: the session is still the project it was, so
		// it must still name it. The old code cleared the name here.
		QCOMPARE(Engine::getSong()->projectFileName(), session);
		QVERIFY2(!created.ok, "a directory was accepted as a template");
		QVERIFY2(created.errorKind == ControlErrorKind::NotFound,
			qPrintable(created.errorMessage));
	}

	//! The failure path the command already had: a path that is not there is still
	//! refused, with the same kind and message. isFile() implies exists(), so the
	//! stricter check cannot change this answer - this is the guard that says so.
	void projectNewStillRefusesAMissingTemplate()
	{
		const QString missing = m_dir.path() + QStringLiteral("/not-there.mpt");
		QVERIFY(!QFileInfo::exists(missing));

		const ControlResult created = run(QStringLiteral("project.new"),
			{{QStringLiteral("template"), missing}});

		QVERIFY2(!created.ok, "a missing template was accepted");
		QVERIFY2(created.errorKind == ControlErrorKind::NotFound,
			qPrintable(created.errorMessage));
	}

	//! The other half of the same check: the very same path as a FILE is still a
	//! template. The session is replaced by it - a new project has no file of its
	//! own - so the refusal above is about the directory, not about templates.
	void projectNewStillAcceptsATemplateFile()
	{
		const QString templatePath = m_dir.path() + QStringLiteral("/a-real.mpt");
		saveSessionTo(templatePath);

		const ControlResult created = run(QStringLiteral("project.new"),
			{{QStringLiteral("template"), templatePath}});

		QVERIFY2(created.ok, qPrintable(created.errorMessage));
		QCOMPARE(created.result.value(QStringLiteral("template")).toString(), templatePath);
		QCOMPARE(Engine::getSong()->projectFileName(), QString());
	}
};

QTEST_MAIN(ControlProjectTemplateTest)
#include "ControlProjectTemplateTest.moc"
