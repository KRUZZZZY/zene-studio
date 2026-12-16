/*
 * ControllerSurfaceTemplateUndoTest.cpp - cluster new-p20-32: saving over or
 *                     deleting a controller mapping template is ONE undo step.
 *
 * controller.template_save replaces a file in the user preset tree and
 * controller.template_delete removes one. Neither used to record the file's
 * previous state, so control.undo could not bring the old template back. Every
 * case here drives the REAL commands through the registry and then the real
 * control.undo / control.redo, in a QTemporaryDir store of its own, and reads
 * the template FILE back byte for byte. No clock, sleep or thread is involved:
 * the commands run synchronously on the test's thread.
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
 * You should have received a copy of the GNU General Public License along
 * with this program (see COPYING); if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include <QDir>
#include <QFile>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "ControllerSurface.h"
#include "Engine.h"
#include "ProjectJournal.h"

using namespace lmms;

namespace
{

const QString kName = QStringLiteral("zene-template-undo");
const QString kMissing = QStringLiteral("zene-template-undo-missing");

//! A template body that is NOT what controller.template_save writes for this
//! project, so a restore of it cannot be mistaken for the save's own output.
const QByteArray kOldBytes = QByteArrayLiteral("{\"name\":\"zene-template-undo\",\"bindings\":[],\"old\":true}");

ControlResult run(const QString& command, const QJsonObject& args = QJsonObject())
{
	return ControlRegistry::instance()->invoke(command, args);
}

QJsonObject nameArgs() { return {{QStringLiteral("name"), kName}}; }

QString templatePath() { return ControllerSurface::instance().templatePathFor(kName); }

QByteArray fileBytes()
{
	QFile file(templatePath());
	return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool putTemplate(const QByteArray& bytes)
{
	if (!QDir().mkpath(ControllerSurface::templateDirectory())) { return false; }
	QFile file(templatePath());
	return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

int transactionCount()
{
	return run(QStringLiteral("control.transactions")).result.value(QStringLiteral("count")).toInt();
}

const ControlRegistry::Transaction* topTransaction()
{
	return ControlRegistry::instance()->lastTransaction();
}

bool hasSnapshotRecord(bool reversible)
{
	const ControlRegistry::Transaction* tx = topTransaction();
	if (tx == nullptr) { return false; }
	if (tx->cls != QLatin1String("snapshot") || tx->reversible != reversible) { return false; }
	return reversible ? tx->step != 0 : tx->step == 0;
}

} // namespace

class ControllerSurfaceTemplateUndoTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_store.isValid());
		Engine::init(true);
		ControlRegistry::instance()->setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::instance()->setReady(false);
		Engine::destroy();
	}

	void init()
	{
		m_previousDir = ConfigManager::inst()->workingDir();
		ConfigManager::inst()->setWorkingDir(m_store.path());
		QFile::remove(templatePath());
	}

	void cleanup()
	{
		QFile::remove(templatePath());
		ConfigManager::inst()->setWorkingDir(m_previousDir);
	}

	//! Save over an existing template, then undo: the OLD bytes are back, and a
	//! redo puts the saved bytes back again.
	void undoOfASaveOverATemplateRestoresTheOldFile()
	{
		QVERIFY(putTemplate(kOldBytes));
		ProjectJournal* journal = Engine::projectJournal();
		const int depth = journal->undoDepth();

		const ControlResult saved = run(QStringLiteral("controller.template_save"), nameArgs());
		QVERIFY2(saved.ok, qPrintable(saved.errorMessage));
		const QByteArray written = fileBytes();
		QVERIFY2(written != kOldBytes, "the save did not replace the old file");
		QCOMPARE(journal->undoDepth(), depth + 1);
		QCOMPARE(topTransaction() == nullptr ? QString() : topTransaction()->command,
			QStringLiteral("controller.template_save"));
		QVERIFY(hasSnapshotRecord(true));

		const ControlResult undone = run(QStringLiteral("control.undo"));
		QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
		QVERIFY(undone.result.value(QStringLiteral("undone")).toBool());
		QCOMPARE(undone.result.value(QStringLiteral("undone_command")).toString(),
			QStringLiteral("controller.template_save"));
		QCOMPARE(fileBytes(), kOldBytes);

		const ControlResult redone = run(QStringLiteral("control.redo"));
		QVERIFY2(redone.ok, qPrintable(redone.errorMessage));
		QVERIFY(redone.result.value(QStringLiteral("redone")).toBool());
		QCOMPARE(fileBytes(), written);
	}

	//! Delete a template, then undo: the file is back byte for byte; redo
	//! removes it again.
	void undoOfADeleteRestoresTheDeletedFile()
	{
		QVERIFY(putTemplate(kOldBytes));
		ProjectJournal* journal = Engine::projectJournal();
		const int depth = journal->undoDepth();

		const ControlResult removed = run(QStringLiteral("controller.template_delete"), nameArgs());
		QVERIFY2(removed.ok, qPrintable(removed.errorMessage));
		QVERIFY(removed.result.value(QStringLiteral("removed")).toBool());
		QVERIFY(!QFile::exists(templatePath()));
		QCOMPARE(journal->undoDepth(), depth + 1);
		QCOMPARE(topTransaction() == nullptr ? QString() : topTransaction()->command,
			QStringLiteral("controller.template_delete"));
		QVERIFY(hasSnapshotRecord(true));

		const ControlResult undone = run(QStringLiteral("control.undo"));
		QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
		QVERIFY(undone.result.value(QStringLiteral("undone")).toBool());
		QCOMPARE(undone.result.value(QStringLiteral("undone_command")).toString(),
			QStringLiteral("controller.template_delete"));
		QCOMPARE(fileBytes(), kOldBytes);

		const ControlResult redone = run(QStringLiteral("control.redo"));
		QVERIFY2(redone.ok, qPrintable(redone.errorMessage));
		QVERIFY(redone.result.value(QStringLiteral("redone")).toBool());
		QVERIFY(!QFile::exists(templatePath()));
	}

	//! The first save of a name has no previous file: undo removes what the
	//! save created, and redo writes it back.
	void undoOfAFirstSaveRemovesTheNewFile()
	{
		QVERIFY(!QFile::exists(templatePath()));
		ProjectJournal* journal = Engine::projectJournal();
		const int depth = journal->undoDepth();

		const ControlResult saved = run(QStringLiteral("controller.template_save"), nameArgs());
		QVERIFY2(saved.ok, qPrintable(saved.errorMessage));
		const QByteArray written = fileBytes();
		QVERIFY(!written.isEmpty());
		QCOMPARE(journal->undoDepth(), depth + 1);
		QVERIFY(hasSnapshotRecord(true));

		const ControlResult undone = run(QStringLiteral("control.undo"));
		QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
		QVERIFY(undone.result.value(QStringLiteral("undone")).toBool());
		QVERIFY(!QFile::exists(templatePath()));

		const ControlResult redone = run(QStringLiteral("control.redo"));
		QVERIFY2(redone.ok, qPrintable(redone.errorMessage));
		QVERIFY(redone.result.value(QStringLiteral("redone")).toBool());
		QCOMPARE(fileBytes(), written);
	}

	//! A save that writes the SAME bytes changes no file state, so it records
	//! no new step and does not claim a recorded reversible step.
	void savingUnchangedBytesRecordsNoNewStep()
	{
		const ControlResult first = run(QStringLiteral("controller.template_save"), nameArgs());
		QVERIFY2(first.ok, qPrintable(first.errorMessage));
		const QByteArray written = fileBytes();
		ProjectJournal* journal = Engine::projectJournal();
		const int depth = journal->undoDepth();
		const int transactions = transactionCount();

		const ControlResult again = run(QStringLiteral("controller.template_save"), nameArgs());
		QVERIFY2(again.ok, qPrintable(again.errorMessage));
		QCOMPARE(fileBytes(), written);
		QCOMPARE(journal->undoDepth(), depth);
		QCOMPARE(transactionCount(), transactions + 1);
		QCOMPARE(topTransaction() == nullptr ? QString() : topTransaction()->command,
			QStringLiteral("controller.template_save"));
		QVERIFY(hasSnapshotRecord(false));
	}

	//! One command is one step, and a delete that removed no file records no
	//! transaction: the save before it stays the newest undoable step.
	void deletingAMissingTemplateLeavesTheUndoStackAlone()
	{
		const ControlResult saved = run(QStringLiteral("controller.template_save"), nameArgs());
		QVERIFY2(saved.ok, qPrintable(saved.errorMessage));
		ProjectJournal* journal = Engine::projectJournal();
		const int depth = journal->undoDepth();
		const int transactions = transactionCount();

		const ControlResult noop = run(QStringLiteral("controller.template_delete"),
			{{QStringLiteral("name"), kMissing}});
		QVERIFY2(noop.ok, qPrintable(noop.errorMessage));
		QVERIFY(!noop.result.value(QStringLiteral("removed")).toBool());
		QCOMPARE(journal->undoDepth(), depth);
		QCOMPARE(transactionCount(), transactions);
		const ControlRegistry::Transaction* tx = topTransaction();
		QVERIFY(tx != nullptr);
		QCOMPARE(tx->command, QStringLiteral("controller.template_save"));
		QVERIFY(tx->reversible);

		const ControlResult undone = run(QStringLiteral("control.undo"));
		QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
		QVERIFY(undone.result.value(QStringLiteral("undone")).toBool());
		QCOMPARE(undone.result.value(QStringLiteral("undone_command")).toString(),
			QStringLiteral("controller.template_save"));
		QVERIFY(!QFile::exists(templatePath()));
	}

	//! A save and a delete each add exactly one step, and both are recorded as
	//! reversible snapshot steps.
	void eachCommandAddsExactlyOneStep()
	{
		ProjectJournal* journal = Engine::projectJournal();
		const int depth = journal->undoDepth();
		const ControlResult saved = run(QStringLiteral("controller.template_save"), nameArgs());
		QVERIFY2(saved.ok, qPrintable(saved.errorMessage));
		QCOMPARE(journal->undoDepth(), depth + 1);
		QVERIFY(hasSnapshotRecord(true));

		const ControlResult removed = run(QStringLiteral("controller.template_delete"), nameArgs());
		QVERIFY2(removed.ok, qPrintable(removed.errorMessage));
		QVERIFY(removed.result.value(QStringLiteral("removed")).toBool());
		QCOMPARE(journal->undoDepth(), depth + 2);
		QVERIFY(hasSnapshotRecord(true));
	}

private:
	QTemporaryDir m_store;
	QString m_previousDir;
};

QTEST_GUILESS_MAIN(ControllerSurfaceTemplateUndoTest)
#include "ControllerSurfaceTemplateUndoTest.moc"
