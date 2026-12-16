/*
 * RevisionTimelineTest.cpp - the registered proof of the `revisions.*` group
 *                          (feature-list row 76, OWNER-31 item 30).
 *
 * The claim under test is not "the ids exist": it is that the timeline LISTS the
 * revision artefacts this engine already writes with their SOURCE and TIME, that
 * `compare` reports a real structural difference, and that `restore` puts a
 * revision's bytes back while a RESTORE OF THE FILE IT REPLACED brings the
 * previous content back - the recorded inverse, exercised through
 * control.undo's own mechanism (project.restore_revision) rather than asserted.
 *
 * Everything here is a real file in a temp directory: a project document, a
 * `.bak`, a `.rev0`, an autosave with its `.info` sidecar, and - when `git` is
 * on the machine - a real repository with two commits of the project. No Engine
 * state is faked and no artefact is written by the test that the engine would
 * not write itself: the fixture is built with the same calls the product uses
 * (control::rotateProjectRevision and plain QFile writes).
 *
 * Headless (QTEST_GUILESS_MAIN) and offscreen-safe; the group's commands are
 * also exercised through the registry, which is what makes `invoke()` - the
 * path a socket client takes - part of the proof.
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

// Complete fixture method definitions; included once after the fixture declaration.

void RevisionTimelineTest::redoOfAProjectRestoreRevisionWhoseRotationBytesAreGoneFailsTyped() {
	buildFixture();
	ControlRegistry* registry = ControlRegistry::instance();
	const ControlResult restored = registry->invoke(QStringLiteral("project.restore_revision"),
		QJsonObject{{QStringLiteral("path"), m_project},
			{QStringLiteral("revision"), 0}});
	QVERIFY2(restored.ok, qPrintable(restored.errorMessage));
	QCOMPARE(readBytes(m_project), documentWith(2));

	const ControlResult undone = registry->invoke(QStringLiteral("control.undo"), QJsonObject());
	QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
	QCOMPARE(readBytes(m_project), documentWith(3));

	// Take away every retained copy of the bytes this restore brought in, so
	// the redo cannot re-resolve them.
	for (int rev = 0; rev < 3; ++rev)
	{
		const QString revPath = projectRevisionPath(m_project, rev);
		if (QFileInfo::exists(revPath) && readBytes(revPath) == documentWith(2))
		{
			QVERIFY(QFile::remove(revPath));
		}
	}

	const ControlResult redo = registry->invoke(QStringLiteral("control.redo"), QJsonObject());
	QVERIFY2(!redo.ok, "control.redo answered 'redone: true' although the project file was NOT "
		"restored - the selected bytes are no longer retained");
	QCOMPARE(redo.errorKind, ControlErrorKind::Refused);
	QCOMPARE(readBytes(m_project), documentWith(3));
}
void RevisionTimelineTest::anUnsavedSessionListsNoArtefactsFromTheWorkingDirectory() {
	const QString unsaved = path(QStringLiteral("unsaved"));
	QVERIFY(QDir().mkpath(unsaved));
	QVERIFY(writeBytes(unsaved + QStringLiteral("/.bak"), documentWith(1)));
	QVERIFY(writeBytes(unsaved + QStringLiteral("/.rev0"), documentWith(2)));
	const QString unsavedAutosave = path(QStringLiteral("unsaved-recover.mmp"));
	QVERIFY(writeBytes(unsavedAutosave, documentWith(4)));
	QVERIFY(writeBytes(unsavedAutosave + QStringLiteral(".bak"), documentWith(5)));

	// Restore the working directory however the test ends, so no later test
	// inherits this one's.
	struct RestoreCurrentDirectory
	{
		QString previous;
		~RestoreCurrentDirectory() { QDir::setCurrent(previous); }
	} restore{QDir::currentPath()};
	QVERIFY(QDir::setCurrent(unsaved));

	QJsonObject gitReport;
	const QVector<RevisionEntry> entries =
		listProjectRevisions(QString(), unsavedAutosave, false, &gitReport);
	QCOMPARE(entries.size(), 2);
	QCOMPARE(revisionTimelineState(QString(), unsavedAutosave, false)
		.value(QStringLiteral("count")).toInt(), 2);
	QVERIFY(findRevision(QString(), recoveryFile(), QStringLiteral("rev0")).id.isEmpty());
	QVERIFY(findRevision(QString(), recoveryFile(), QStringLiteral("backup")).id.isEmpty());
	QCOMPARE(findRevision(QString(), unsavedAutosave, QStringLiteral("autosave")).id,
		QStringLiteral("autosave"));
	QCOMPARE(findRevision(QString(), unsavedAutosave, QStringLiteral("autosave_prev")).id,
		QStringLiteral("autosave_prev"));
}
void RevisionTimelineTest::anOversizedIdentitySidecarIsUnavailableNotRead() {
	const QString dir = path(QStringLiteral("oversized"));
	QVERIFY(QDir().mkpath(dir));
	const QString project = dir + QStringLiteral("/song.mmp");
	const QString recovery = dir + QStringLiteral("/recover.mmp");
	const QString other = dir + QStringLiteral("/other.mmp");
	QVERIFY(writeBytes(project, documentWith(3)));
	QVERIFY(writeBytes(recovery, documentWith(4)));

	const QByteArray sidecar = QByteArray("version=1\nproject=") + other.toUtf8()
		+ QByteArray("\nsavedUTC=2026-09-15T10:00:00Z\n#") + QByteArray(1024 * 1024, 'x')
		+ QByteArray("\n");
	QVERIFY(writeBytes(recovery + QStringLiteral(".info"), sidecar));

	const QJsonObject state = revisionTimelineState(project, recovery, false);
	const QJsonObject autosave = entryById(state, QStringLiteral("autosave"));
	QVERIFY2(!autosave.isEmpty(), "an oversized sidecar must not hide the autosave");
	QVERIFY(!autosave.value(QStringLiteral("detail")).toString()
		.contains(QStringLiteral("other.mmp")));
}
void RevisionTimelineTest::anAutosaveOfThisProjectIsFoundWhateverTheCaseOfItsPath() {
	// BUG new-p16-175, the timeline's half. The identity sidecar records the path
	// the launch that autosaved spelled; on a file system that compares names
	// case-insensitively the next launch may be handed another spelling of the
	// SAME file. Comparing the two as plain strings made the project's own
	// autosave look like another project's revision, so it vanished from the
	// timeline it belongs to. The case rule is injected: this host's file system
	// is case-sensitive, so it cannot show the Windows rule itself.
	const QString dir = path(QStringLiteral("casing"));
	QVERIFY(QDir().mkpath(dir));
	const QString project = dir + QStringLiteral("/Song.mmp");
	const QString recovery = dir + QStringLiteral("/recover.mmp");
	const QString recorded = dir + QStringLiteral("/song.mmp");
	QVERIFY(writeBytes(project, documentWith(3)));
	QVERIFY(writeBytes(recovery, documentWith(4)));
	QVERIFY(writeBytes(recovery + QStringLiteral(".info"),
		QByteArray("version=1\nproject=") + recorded.toUtf8()
			+ QByteArray("\nsavedUTC=2026-09-15T10:00:00Z\n")));

	const ScopedPathCaseRule rule("insensitive");
	const QJsonObject state = revisionTimelineState(project, recovery, false);
	const QJsonObject autosave = entryById(state, QStringLiteral("autosave"));
	QVERIFY2(!autosave.isEmpty(),
		"an autosave of THIS project was hidden because its path was spelled with another case");
	QCOMPARE(autosave.value(QStringLiteral("source")).toString(), QStringLiteral("autosave"));
}
#ifdef Q_OS_UNIX
void RevisionTimelineTest::anAutosaveOfTheSameProjectReachedThroughASymlinkIsListed() {
	// Cluster 5234, the timeline's half. The autosave sidecar records the path the
	// autosaving session spelled; the timeline decides "this project's revision"
	// with the same identity rule the startup prompt applies. The SAME file
	// reached through a symlink is the same project; while the rule compared the
	// two paths as text, a project opened as links/song.mmp called its own
	// autosave - recorded as work/song.mmp - another project's revision and hid
	// it from the list.
	const QString dir = path(QStringLiteral("symlinked"));
	QVERIFY(QDir().mkpath(dir + QStringLiteral("/work")));
	QVERIFY(QDir().mkpath(dir + QStringLiteral("/links")));
	const QString project = dir + QStringLiteral("/work/song.mmp");
	const QString link = dir + QStringLiteral("/links/song.mmp");
	const QString other = dir + QStringLiteral("/work/Other.mmp");
	const QString otherLink = dir + QStringLiteral("/links/Other.mmp");
	const QString recovery = dir + QStringLiteral("/recover.mmp");
	QVERIFY(writeBytes(project, documentWith(3)));
	QVERIFY(writeBytes(other, documentWith(5)));
	QVERIFY(writeBytes(recovery, documentWith(4)));
	QVERIFY(writeBytes(recovery + QStringLiteral(".info"),
		QByteArray("version=1\nproject=") + project.toUtf8()
			+ QByteArray("\nsavedUTC=2026-09-15T10:00:00Z\n")));
	QVERIFY(QFile::link(project, link));
	QVERIFY(QFile::link(other, otherLink));

	// The autosave recorded work/song.mmp; the project is opened as links/song.mmp.
	const QJsonObject autosave = entryById(revisionTimelineState(link, recovery, false),
		QStringLiteral("autosave"));
	QVERIFY2(!autosave.isEmpty(),
		"the autosave of the same file reached through a symlink is this project's revision");
	QCOMPARE(autosave.value(QStringLiteral("source")).toString(), QStringLiteral("autosave"));

	// Negative control: resolving links must not make a DIFFERENT file this
	// project: the sidecar names work/song.mmp, not work/Other.mmp.
	QVERIFY(entryById(revisionTimelineState(otherLink, recovery, false),
		QStringLiteral("autosave")).isEmpty());
}
#endif
void RevisionTimelineTest::anOversizedCommitSubjectIsListedWithABoundedNote() {
	QVERIFY2(gitAvailable(), "this test needs a git executable");
	const QString repo = path(QStringLiteral("bigsubject"));
	QVERIFY(QDir().mkpath(repo));
	const QString project = repo + QStringLiteral("/tracked.mmp");
	QVERIFY(writeBytes(project, documentWith(1)));
	const QString message = repo + QStringLiteral("/message.txt");
	QVERIFY(writeBytes(message, QByteArray(1024 * 1024, 'x') + QByteArray("\n")));
	const QStringList who{QStringLiteral("-c"), QStringLiteral("user.email=t@example.com"),
		QStringLiteral("-c"), QStringLiteral("user.name=timeline")};
	runGitIn(repo, {QStringLiteral("init"), QStringLiteral("--quiet")});
	runGitIn(repo, who + QStringList{QStringLiteral("add"), QStringLiteral("tracked.mmp")});
	runGitIn(repo, who + QStringList{QStringLiteral("commit"), QStringLiteral("--quiet"),
		QStringLiteral("-F"), message});

	QJsonObject report;
	const QVector<RevisionEntry> entries = listProjectRevisions(project, recoveryFile(),
		true, &report);
	QCOMPARE(entries.size(), 1);
	QVERIFY(report.value(QStringLiteral("in_repository")).toBool());
	QVERIFY2(entries.first().note.startsWith(QStringLiteral("xxxx")),
		qPrintable(entries.first().note.left(40)));
	QVERIFY2(entries.first().note.size() <= 512,
		qPrintable(QStringLiteral("note is %1 chars").arg(entries.first().note.size())));
}
