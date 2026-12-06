/*
 * SessionCheckpointRedoTest.cpp - new-p14-297: the redo of project.open puts the
 *                                  opened project's own undo history back with it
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

/*
 * WHY THIS IS ITS OWN FILE
 *
 * The rest of Q050-044's checkpoint tests live in SessionCheckpointTest.cpp,
 * which is at the 500-code-line ratchet (tests/file-length-gate.sh). The bug
 * this file pins is the undo/redo HALF of the same step: undoing a project.open
 * takes the opened project's loaded history off the journal (a saved history
 * must not sit under the displaced session), and the step's REDO is what puts
 * it back. Without that half, a project reopened by a redo has none of the
 * history it was opened with: earlier edits in it can no longer be undone and a
 * save from there writes less history than the file held.
 */

#include <QtTest>

#include <QDir>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>

#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "ProjectJournal.h"
#include "Song.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

QString compact(const QJsonObject& object)
{
	return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
}

//! The depth the interface's Undo action sees, through the command a client reads it with.
int journalDepth()
{
	return run(QStringLiteral("control.undo_depth")).result.value(QStringLiteral("depth")).toInt();
}

QStringList trackNames()
{
	QStringList names;
	for (const QJsonValue& track : run(QStringLiteral("track.list")).result.value(QStringLiteral("tracks")).toArray())
	{
		names.append(track.toObject().value(QStringLiteral("name")).toString());
	}
	return names;
}

//! The compressed size of every retained step's snapshot, NEWEST step first (-1 when a step carries
//! none): exactly the sequence a save's history plan walks. Two readings of the same steps give the
//! same sequence, so this says a redo put THOSE steps back rather than something of the same length.
QVector<int> historySnapshotBytes()
{
	QVector<int> sizes;
	for (const ProjectJournal::StepSnapshot& step : Engine::projectJournal()->stepSnapshots())
	{
		sizes.append(step.bytes);
	}
	return sizes;
}

} // namespace

class SessionCheckpointRedoTest : public QObject
{
	Q_OBJECT

private:
	QTemporaryDir m_dir;

	QString path(const QString& name) const { return m_dir.filePath(name); }

	void freshProject(const QString& trackName)
	{
		Engine::getSong()->clearProject();
		QVERIFY(run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("instrument")},
			{QStringLiteral("name"), trackName}}).ok);
	}

	QString onlyTrackId() const
	{
		return run(QStringLiteral("track.list")).result.value(QStringLiteral("tracks")).toArray()
			.first().toObject().value(QStringLiteral("id")).toString();
	}

	//! A project that saved its undo history (WF-033) at @a file: one track renamed twice, so the
	//! file carries two undo steps. @a savedSteps is how many the save says it wrote.
	void saveProjectWithHistory(const QString& file, int* savedSteps)
	{
		*savedSteps = 0;
		freshProject(QStringLiteral("h1"));
		QVERIFY(run(QStringLiteral("project.set_undo_history"), {{QStringLiteral("setting"), QStringLiteral("on")}}).ok);
		const QString track = onlyTrackId();
		QVERIFY(!track.isEmpty());
		QVERIFY(run(QStringLiteral("track.rename"), {{QStringLiteral("track"), track},
			{QStringLiteral("name"), QStringLiteral("h2")}}).ok);
		QVERIFY(run(QStringLiteral("track.rename"), {{QStringLiteral("track"), track},
			{QStringLiteral("name"), QStringLiteral("h3")}}).ok);
		const ControlResult saved = run(QStringLiteral("project.save"), {{QStringLiteral("path"), file}});
		QVERIFY2(saved.ok, qPrintable(saved.errorMessage));
		const QJsonObject report = saved.result.value(QStringLiteral("undo_history")).toObject();
		QVERIFY2(report.value(QStringLiteral("written")).toBool(), qPrintable(compact(saved.result)));
		*savedSteps = report.value(QStringLiteral("saved_steps")).toInt();
	}

	//! Opens @a file over a session with unsaved work (so the open is one undo step) that persists its
	//! own history too, and undoes the open. Leaves the journal with the opened project's history in the
	//! step's redo state - exactly where the redo has to put it back from.
	void openThenUndo(const QString& file)
	{
		freshProject(QStringLiteral("displaced"));
		QVERIFY(run(QStringLiteral("project.set_undo_history"), {{QStringLiteral("setting"), QStringLiteral("on")}}).ok);
		QVERIFY(run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("instrument")},
			{QStringLiteral("name"), QStringLiteral("unsaved")}}).ok);
		QVERIFY(Engine::getSong()->isModified());
		Engine::projectJournal()->clearJournal();

		const ControlResult opened = run(QStringLiteral("project.open"), {{QStringLiteral("path"), file}});
		QVERIFY2(opened.ok, qPrintable(opened.errorMessage));
		QVERIFY(opened.result.value(QStringLiteral("checkpoint")).toObject()
			.value(QStringLiteral("undoable")).toBool());
		QCOMPARE(trackNames(), QStringList{QStringLiteral("h3")});

		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(trackNames(), (QStringList{QStringLiteral("displaced"), QStringLiteral("unsaved")}));
		QCOMPARE(journalDepth(), 0);
	}

private slots:
	void initTestCase()
	{
		QVERIFY(m_dir.isValid());
		// A throwaway config: project.open records recent files.
		qputenv("HOME", m_dir.path().toLocal8Bit());
		ConfigManager::inst()->loadConfigFile(m_dir.filePath(QStringLiteral("zene.xml")));
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init()
	{
		Engine::projectJournal()->setMaxUndoBytes(ProjectJournal::DefaultMaxUndoBytes);
		Engine::projectJournal()->setMaxUndoStates(ProjectJournal::MAX_UNDO_STATES);
		Engine::projectJournal()->clearJournal();
	}

	void redoingAnOpenPutsTheOpenedProjectsHistoryBack()
	{
		const QString file = path(QStringLiteral("redo-history.mmp"));
		int savedSteps = 0;
		saveProjectWithHistory(file, &savedSteps);
		if (QTest::currentTestFailed()) { return; }
		QVERIFY(savedSteps >= 2);

		freshProject(QStringLiteral("displaced"));
		QVERIFY(run(QStringLiteral("project.set_undo_history"), {{QStringLiteral("setting"), QStringLiteral("on")}}).ok);
		QVERIFY(run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("instrument")},
			{QStringLiteral("name"), QStringLiteral("unsaved")}}).ok);
		QVERIFY(Engine::getSong()->isModified());
		Engine::projectJournal()->clearJournal();

		const ControlResult opened = run(QStringLiteral("project.open"), {{QStringLiteral("path"), file}});
		QVERIFY2(opened.ok, qPrintable(opened.errorMessage));
		QVERIFY(opened.result.value(QStringLiteral("checkpoint")).toObject()
			.value(QStringLiteral("undoable")).toBool());
		QCOMPARE(trackNames(), QStringList{QStringLiteral("h3")});
		const QString openedFile = Engine::getSong()->projectFileName();
		// The file's own steps, with the open's step above them.
		QCOMPARE(journalDepth(), savedSteps + 1);
		const QVector<int> history = historySnapshotBytes();
		QCOMPARE(history.size(), savedSteps + 1);
		// The open's own step has no snapshot (project.open is not an edit bracket: a known limitation,
		// docs/KNOWN-LIMITATIONS.md), the loaded steps do - so the loaded history is what comes back.
		QCOMPARE(history.first(), -1);
		QVERIFY(history.last() >= 0);
		const quint64 oldest = Engine::projectJournal()->oldestStepSerial();

		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(trackNames(), (QStringList{QStringLiteral("displaced"), QStringLiteral("unsaved")}));
		QCOMPARE(journalDepth(), 0);

		// Redo reopens the project AND the history it was opened with: the undo took that history off the
		// stack, and nothing else was going to put it back.
		const ControlResult redone = run(QStringLiteral("control.redo"));
		QVERIFY2(redone.ok, qPrintable(redone.errorMessage + compact(redone.result)));
		QCOMPARE(trackNames(), QStringList{QStringLiteral("h3")});
		QCOMPARE(Engine::getSong()->projectFileName(), openedFile);
		QCOMPARE(journalDepth(), savedSteps + 1);
		QCOMPARE(historySnapshotBytes(), history);
		QCOMPARE(Engine::projectJournal()->oldestStepSerial(), oldest);

		// The steps that came back are the project's own, not placeholders: with the open's step out of
		// the way (the one action above them), the next undo renames the track back to its middle name.
		QCOMPARE(Engine::projectJournal()->discardTopSteps(1), 1);
		Engine::projectJournal()->undo();
		QCOMPARE(trackNames(), QStringList{QStringLiteral("h2")});
	}

	void aLoweredStepCapStillBoundsTheHistoryARedoPutsBack()
	{
		const QString file = path(QStringLiteral("redo-capped.mmp"));
		int savedSteps = 0;
		saveProjectWithHistory(file, &savedSteps);
		if (QTest::currentTestFailed()) { return; }
		QVERIFY(savedSteps >= 2);
		openThenUndo(file);
		if (QTest::currentTestFailed()) { return; }

		// A client lowers the count cap while those steps sit on the redo stack: the same bound the rest
		// of the stack obeys applies the moment they come back, and the newest step (the open's own) is
		// the one it keeps.
		QVERIFY(Engine::projectJournal()->setMaxUndoStates(1));
		const ControlResult redone = run(QStringLiteral("control.redo"));
		QVERIFY2(redone.ok, qPrintable(redone.errorMessage + compact(redone.result)));
		QCOMPARE(trackNames(), QStringList{QStringLiteral("h3")});
		QCOMPARE(journalDepth(), 1);
		// The interface's own Undo (no transaction record: a redo issues the step a fresh serial).
		Engine::projectJournal()->undo();
		QCOMPARE(trackNames(), (QStringList{QStringLiteral("displaced"), QStringLiteral("unsaved")}));
	}
};

QTEST_GUILESS_MAIN(SessionCheckpointRedoTest)
#include "SessionCheckpointRedoTest.moc"
