/*
 * ProjectRestoreMissingTargetTest.cpp - project.restore_revision into a project
 *                            file that does not exist (cluster new-p15-24).
 *
 * The claim under test: a restore whose live target was ABSENT records an undo
 * that REMOVES the file the restore created, because there were no live bytes to
 * rotate into revision 0. Restoring revision 0 cannot undo the creation of the
 * target, and it writes whatever unrelated bytes revision 0 happens to hold.
 * The redo still re-restores the revision the call chose.
 *
 * Everything here is a real file in a temp directory, driven through the
 * registry - the path a socket client takes - so control.undo and control.redo
 * dispatch the recorded steps exactly as a user would.
 *
 * Headless (QTEST_GUILESS_MAIN) and offscreen-safe.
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

#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QTemporaryDir>

#include "ControlRegistry.h"
#include "Engine.h"
#include "ProjectRevisions.h"
#include "Song.h"
#include "ReversibilityTestSupport.h"

using namespace lmms;
using namespace lmms::control;

namespace
{

//! A minimal, REAL project document: the element counts are the thing the
//! restore puts back, so two documents differ by exactly one <note>.
QByteArray documentWith(const int notes)
{
	QByteArray xml = "<?xml version=\"1.0\"?>\n<song version=\"1.2.0\">\n"
		"\t<track type=\"instrument\" name=\"lead\">\n\t\t<clip>\n";
	for (int i = 0; i < notes; ++i)
	{
		xml += "\t\t\t<note key=\"" + QByteArray::number(60 + i) + "\" pos=\"0\"/>\n";
	}
	xml += "\t\t</clip>\n\t</track>\n</song>\n";
	return xml;
}

bool writeBytes(const QString& path, const QByteArray& bytes)
{
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) { return false; }
	return file.write(bytes) == bytes.size();
}

QByteArray readBytes(const QString& path)
{
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly)) { return QByteArray(); }
	return file.readAll();
}

//! A command dispatched the way a socket client dispatches it.
ControlResult run(const QString& id, const QJsonObject& args = QJsonObject())
{
	return ControlRegistry::instance()->invoke(id, args);
}

} // namespace

class ProjectRestoreMissingTargetTest : public QObject
{
	Q_OBJECT

private:
	QTemporaryDir m_dir;

	QString path(const QString& name) const
	{
		return m_dir.path() + QLatin1Char('/') + name;
	}

private slots:

	void initTestCase()
	{
		QVERIFY(m_dir.isValid());
		// The registry refuses (busy) until the model is up, as in every
		// command-group test.
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! The finding's scenario: the project was deleted but its keep-3 set
	//! survived. Restoring revision 1 creates the file; undo must return the
	//! path to its missing state, and redo must bring revision 1 back.
	void undoOfRestoreIntoMissingPathRemovesTheCreatedFile()
	{
		const QString project = path(QStringLiteral("deleted-song.mmp"));
		QVERIFY(writeBytes(projectRevisionPath(project, 0), documentWith(2)));
		QVERIFY(writeBytes(projectRevisionPath(project, 1), documentWith(1)));
		QVERIFY(!QFileInfo::exists(project));

		const ControlResult restored = run(QStringLiteral("project.restore_revision"),
			QJsonObject{{QStringLiteral("path"), project}, {QStringLiteral("revision"), 1}});
		QVERIFY2(restored.ok, qPrintable(restored.errorMessage));
		QCOMPARE(readBytes(project), documentWith(1));

		const ControlResult undone = run(QStringLiteral("control.undo"));
		QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
		QVERIFY2(!QFileInfo::exists(project),
			"undo of a restore into a missing path left the file behind");

		const ControlResult redone = run(QStringLiteral("control.redo"));
		QVERIFY2(redone.ok, qPrintable(redone.errorMessage));
		QCOMPARE(readBytes(project), documentWith(1));
	}

	//! With no revision 0 at all, the old undo (restore revision 0) could not
	//! run: it failed, and the caller's control.undo reported that failure for a
	//! file that was simply created and should be removed.
	void undoOfRestoreIntoMissingPathWithoutRevisionZeroRemovesTheFile()
	{
		const QString project = path(QStringLiteral("no-rev0-song.mmp"));
		QVERIFY(writeBytes(projectRevisionPath(project, 1), documentWith(1)));
		QVERIFY(!QFileInfo::exists(projectRevisionPath(project, 0)));
		QVERIFY(!QFileInfo::exists(project));

		const ControlResult restored = run(QStringLiteral("project.restore_revision"),
			QJsonObject{{QStringLiteral("path"), project}, {QStringLiteral("revision"), 1}});
		QVERIFY2(restored.ok, qPrintable(restored.errorMessage));

		const ControlResult undone = run(QStringLiteral("control.undo"));
		QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
		QVERIFY2(!QFileInfo::exists(project),
			"undo of a restore into a missing path left the file behind");
	}

	//! The advertised inverse must be the one that really reverses the restore:
	//! for a missing target that is control.undo (which removes the file), not
	//! project.restore_revision revision 0 (which writes revision 0 over nothing).
	void restoreIntoMissingPathAdvertisesUndoAsItsInverse()
	{
		const QString project = path(QStringLiteral("advertised-song.mmp"));
		QVERIFY(writeBytes(projectRevisionPath(project, 1), documentWith(1)));
		QVERIFY(!QFileInfo::exists(project));

		const ControlResult restored = run(QStringLiteral("project.restore_revision"),
			QJsonObject{{QStringLiteral("path"), project}, {QStringLiteral("revision"), 1}});
		QVERIFY2(restored.ok, qPrintable(restored.errorMessage));
		// The advertised inverse as the transaction journal recorded it.
		const QJsonObject inverse = revtest::stateOf(QStringLiteral("project.restore_revision"))
			.value(QStringLiteral("inverse")).toObject();
		QVERIFY2(!inverse.isEmpty(), "project.restore_revision advertised no inverse at all");
		QCOMPARE(inverse.value(QStringLiteral("op")).toString(), QStringLiteral("control.undo"));
	}

	//! Guard: a restore over an EXISTING file keeps the old behaviour - undo puts
	//! the replaced bytes back from revision 0. Passes before and after the fix.
	void undoOfRestoreOverExistingFileRestoresThePreviousBytes()
	{
		const QString project = path(QStringLiteral("live-song.mmp"));
		QVERIFY(writeBytes(project, documentWith(3)));
		QVERIFY(writeBytes(projectRevisionPath(project, 1), documentWith(1)));

		const ControlResult restored = run(QStringLiteral("project.restore_revision"),
			QJsonObject{{QStringLiteral("path"), project}, {QStringLiteral("revision"), 1}});
		QVERIFY2(restored.ok, qPrintable(restored.errorMessage));
		QCOMPARE(readBytes(project), documentWith(1));

		const ControlResult undone = run(QStringLiteral("control.undo"));
		QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
		QVERIFY(QFileInfo::exists(project));
		QCOMPARE(readBytes(project), documentWith(3));
	}

	//! Luna cluster 1175: a save changes the SESSION (its file name and its modified
	//! flag) as well as the file, and its recorded inverse restored only the file. Undo
	//! left the old bytes on disk under a session still marked clean.
	void undoOfASaveOverAnExistingFileRestoresTheSessionState()
	{
		Song* const song = Engine::getSong();
		const QString project = path(QStringLiteral("session-save.mmp"));
		QVERIFY(writeBytes(project, documentWith(2)));
		song->noteProjectSaved(project);
		song->setModified();  // edits since the file was last written
		QVERIFY(song->isModified());

		const ControlResult saved = run(QStringLiteral("project.save"),
			QJsonObject{{QStringLiteral("path"), project}});
		QVERIFY2(saved.ok, qPrintable(saved.errorMessage));
		QVERIFY(!song->isModified());
		QVERIFY(readBytes(project) != documentWith(2));

		const ControlResult undone = run(QStringLiteral("control.undo"));
		QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
		QCOMPARE(readBytes(project), documentWith(2));
		QVERIFY2(song->isModified(),
			"undo put the old file revision back but left the session marked clean");
		QCOMPARE(song->projectFileName(), project);
	}

	//! A save to ANOTHER existing file points the session at it; the undo points it back.
	void undoOfASaveAsOverAnExistingFileRestoresTheSessionFileName()
	{
		Song* const song = Engine::getSong();
		const QString original = path(QStringLiteral("session-original.mmp"));
		const QString target = path(QStringLiteral("session-target.mmp"));
		QVERIFY(writeBytes(target, documentWith(2)));
		song->noteProjectSaved(original);  // a clean session on `original`

		const ControlResult saved = run(QStringLiteral("project.save"),
			QJsonObject{{QStringLiteral("path"), target}});
		QVERIFY2(saved.ok, qPrintable(saved.errorMessage));
		QCOMPARE(song->projectFileName(), target);

		const ControlResult undone = run(QStringLiteral("control.undo"));
		QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
		QCOMPARE(readBytes(target), documentWith(2));
		QCOMPARE(song->projectFileName(), original);
		QVERIFY2(!song->isModified(), "the session was clean before the save and must be clean after its undo");
	}

	//! An undo whose file restore FAILS leaves the session as the save left it.
	void aFailedSaveUndoLeavesTheSessionAlone()
	{
		Song* const song = Engine::getSong();
		const QString project = path(QStringLiteral("session-failed-undo.mmp"));
		QVERIFY(writeBytes(project, documentWith(2)));
		song->noteProjectSaved(project);
		song->setModified();
		QVERIFY(run(QStringLiteral("project.save"), QJsonObject{{QStringLiteral("path"), project}}).ok);
		QVERIFY(QFile::remove(projectRevisionPath(project, 0)));

		const ControlResult undone = run(QStringLiteral("control.undo"));
		QVERIFY(!undone.ok);
		QVERIFY2(!song->isModified(), "a refused undo must not touch the session");
	}

	//! Review of cluster 1175: a clean session is saved, a GUI edit follows (it records no command, so the save stays
	//! the newest transaction), and control.undo then reverses the save. Restoring the "clean" state the save found
	//! must not wipe the flag the later edit set: closing would discard the edit without a prompt.
	void undoOfASaveKeepsALaterGuiEditMarkedModified()
	{
		Song* const song = Engine::getSong();
		const QString project = path(QStringLiteral("session-later-edit.mmp"));
		QVERIFY(writeBytes(project, documentWith(2)));
		song->noteProjectSaved(project);  // clean when the save finds it
		QVERIFY(!song->isModified());
		QVERIFY(run(QStringLiteral("project.save"), QJsonObject{{QStringLiteral("path"), project}}).ok);
		QVERIFY(!song->isModified());

		song->setModified();  // what a GUI edit does (ProjectNotes and friends): no command, no journal step

		const ControlResult undone = run(QStringLiteral("control.undo"));
		QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
		QCOMPARE(readBytes(project), documentWith(2));
		QVERIFY2(song->isModified(), "undoing the save marked the session clean over a surviving GUI edit");
		QCOMPARE(song->projectFileName(), project);
	}

	//! The inverse the save ADVERTISES, applied by hand, restores the session as well as the file - and so does the
	//! undo of that restore, back to the state the save left (its file name and container format).
	void theAdvertisedInverseRestoresTheSessionAndItsOwnUndoRestoresItBack()
	{
		Song* const song = Engine::getSong();
		const QString original = path(QStringLiteral("inverse-original.mmp"));
		const QString target = path(QStringLiteral("inverse-target.mmpz"));
		QVERIFY(writeBytes(target, documentWith(2)));
		song->noteProjectSaved(original);
		song->setContainerV2Project(false);

		const ControlResult saved = run(QStringLiteral("project.save"),
			QJsonObject{{QStringLiteral("path"), target}, {QStringLiteral("format"), QStringLiteral("v2")}});
		QVERIFY2(saved.ok, qPrintable(saved.errorMessage));
		QCOMPARE(song->projectFileName(), target);
		QVERIFY(song->isContainerV2Project());
		const QByteArray savedBytes = readBytes(target);

		const QJsonObject inverse = revtest::stateOf(QStringLiteral("project.save")).value(QStringLiteral("inverse")).toObject();
		QCOMPARE(inverse.value(QStringLiteral("op")).toString(), QStringLiteral("project.restore_revision"));
		const ControlResult applied = run(inverse.value(QStringLiteral("op")).toString(),
			inverse.value(QStringLiteral("args")).toObject());
		QVERIFY2(applied.ok, qPrintable(applied.errorMessage));
		QCOMPARE(readBytes(target), documentWith(2));
		QCOMPARE(song->projectFileName(), original);
		QVERIFY(!song->isContainerV2Project());
		QVERIFY(!song->isModified());

		// Undoing the restore puts the file AND the session back as the save left them.
		const ControlResult redone = run(QStringLiteral("control.undo"));
		QVERIFY2(redone.ok, qPrintable(redone.errorMessage));
		QCOMPARE(readBytes(target), savedBytes);
		QCOMPARE(song->projectFileName(), target);
		QVERIFY(song->isContainerV2Project());
		// The flag is not asserted: ProjectJournal::undo() marks the song modified after any step it unwinds, a
		// conservative rule that is not this fix's to change.
	}

	//! The same chain through control.undo twice: the second undo reverses the first's restore, session included.
	void aSecondUndoRestoresTheSessionTheSaveLeft()
	{
		Song* const song = Engine::getSong();
		const QString original = path(QStringLiteral("chain-original.mmp"));
		const QString target = path(QStringLiteral("chain-target.mmpz"));
		QVERIFY(writeBytes(target, documentWith(2)));
		song->noteProjectSaved(original);
		song->setContainerV2Project(false);
		QVERIFY(run(QStringLiteral("project.save"),
			QJsonObject{{QStringLiteral("path"), target}, {QStringLiteral("format"), QStringLiteral("v2")}}).ok);
		const QByteArray savedBytes = readBytes(target);

		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(song->projectFileName(), original);
		QVERIFY(!song->isContainerV2Project());

		const ControlResult second = run(QStringLiteral("control.undo"));
		QVERIFY2(second.ok, qPrintable(second.errorMessage));
		QCOMPARE(readBytes(target), savedBytes);
		QCOMPARE(song->projectFileName(), target);
		QVERIFY2(song->isContainerV2Project(), "the second undo restored the file but not the saved container format");
	}

	//! A restore over a file somebody wrote after the save is no undo of the save: the session stays as it is.
	void aRestoreOverAFileWrittenSinceTheSaveLeavesTheSessionAlone()
	{
		Song* const song = Engine::getSong();
		const QString project = path(QStringLiteral("session-rewritten.mmp"));
		QVERIFY(writeBytes(project, documentWith(2)));
		song->noteProjectSaved(project);
		song->setModified();
		QVERIFY(run(QStringLiteral("project.save"), QJsonObject{{QStringLiteral("path"), project}}).ok);
		QVERIFY(!song->isModified());
		QVERIFY(writeBytes(project, documentWith(5)));  // another writer replaced the saved bytes

		QVERIFY(run(QStringLiteral("project.restore_revision"),
			QJsonObject{{QStringLiteral("path"), project}, {QStringLiteral("revision"), 0}}).ok);
		QVERIFY2(!song->isModified(), "a restore that undoes no save changed the session");
		QVERIFY(run(QStringLiteral("control.undo")).ok);  // leave the stack as found
	}

	//! Cluster new-p18-3 (port): a revision that is simply not there is NotFound.
	//! Guard case: passes before and after the fix.
	void restoreOfAnAbsentRevisionIsNotFound()
	{
		const QString project = path(QStringLiteral("absent-rev-song.mmp"));
		QVERIFY(writeBytes(project, documentWith(3)));
		QVERIFY(!QFileInfo::exists(projectRevisionPath(project, 2)));

		const ControlResult restored = run(QStringLiteral("project.restore_revision"),
			QJsonObject{{QStringLiteral("path"), project}, {QStringLiteral("revision"), 2}});
		QVERIFY(!restored.ok);
		QCOMPARE(restored.errorKind, ControlErrorKind::NotFound);
		QCOMPARE(readBytes(project), documentWith(3));
	}

	//! The revision EXISTS, but the live file is over the per-revision cap so
	//! its rotation is refused. That is a refusal, not "not found", and the
	//! live file is left exactly as it was.
	void restoreRefusedByTheRotationIsRefusedNotNotFound()
	{
		const QString project = path(QStringLiteral("overcap-live-song.mmp"));
		QVERIFY(writeBytes(projectRevisionPath(project, 1), documentWith(1)));
		QFile live(project);
		QVERIFY(live.open(QIODevice::WriteOnly | QIODevice::Truncate));
		QVERIFY(live.resize(ProjectRevisionPolicy::MaxRevisionBytes + 1));
		live.close();

		const ControlResult restored = run(QStringLiteral("project.restore_revision"),
			QJsonObject{{QStringLiteral("path"), project}, {QStringLiteral("revision"), 1}});
		QVERIFY(!restored.ok);
		QVERIFY2(restored.errorKind != ControlErrorKind::NotFound,
			"an existing revision refused by the rotation was reported as not found");
		QCOMPARE(restored.errorKind, ControlErrorKind::Refused);
		QCOMPARE(QFileInfo(project).size(),
			static_cast<qint64>(ProjectRevisionPolicy::MaxRevisionBytes + 1));
	}

	//! An existing but zero-byte revision is refused before the rotation; it
	//! is not "not found" either.
	void restoreOfAnEmptyRevisionIsRefusedNotNotFound()
	{
		const QString project = path(QStringLiteral("empty-rev-song.mmp"));
		QVERIFY(writeBytes(project, documentWith(3)));
		QVERIFY(writeBytes(projectRevisionPath(project, 1), QByteArray()));

		const ControlResult restored = run(QStringLiteral("project.restore_revision"),
			QJsonObject{{QStringLiteral("path"), project}, {QStringLiteral("revision"), 1}});
		QVERIFY(!restored.ok);
		QCOMPARE(restored.errorKind, ControlErrorKind::Refused);
		QCOMPARE(readBytes(project), documentWith(3));
	}

	//! An existing revision whose install fails at the (seamed) replacement
	//! step - an I/O failure, not a missing revision - is Refused, and the
	//! live file is left exactly as it was.
	void restoreWithFailingReplacementIsRefusedNotNotFound()
	{
		const QString project = path(QStringLiteral("io-fail-song.mmp"));
		QVERIFY(writeBytes(project, documentWith(3)));
		QVERIFY(writeBytes(projectRevisionPath(project, 1), documentWith(1)));

		setRevisionReplacementFailureForTest(true);
		const ControlResult restored = run(QStringLiteral("project.restore_revision"),
			QJsonObject{{QStringLiteral("path"), project}, {QStringLiteral("revision"), 1}});
		setRevisionReplacementFailureForTest(false);
		QVERIFY(!restored.ok);
		QVERIFY2(restored.errorKind != ControlErrorKind::NotFound,
			"an I/O failure installing an existing revision was reported as not found");
		QCOMPARE(restored.errorKind, ControlErrorKind::Refused);
		QCOMPARE(readBytes(project), documentWith(3));
	}
};

QTEST_GUILESS_MAIN(ProjectRestoreMissingTargetTest)

#include "ProjectRestoreMissingTargetTest.moc"
