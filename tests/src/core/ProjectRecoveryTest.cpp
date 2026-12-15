/*
 * ProjectRecoveryTest.cpp - the recovery-file decision, exercised headless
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

#include "ProjectRecovery.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

using namespace lmms::ProjectRecovery;

namespace
{

//! Readable failure text: the verdict and the reason the production code gave.
QString why(const RecoveryDecision& decision)
{
	return QStringLiteral("%1: %2")
		.arg(QString::fromLatin1(recoveryVerdictName(decision.verdict)), decision.detail);
}

//! A recovery file of `project` written at `autosaved`, with the project file
//! itself last saved at `saved` (invalid = the project file is not there).
RecoveryInfo recoveryOf(const QString& recoveryFile, const QString& project,
					const QDateTime& autosaved, const QDateTime& saved)
{
	RecoveryInfo info;
	info.fileExists = true;
	info.fileSize = 4096;
	info.fileModified = autosaved;
	info.hasIdentity = true;
	info.sourceProject = project;
	info.sourceProjectExists = saved.isValid();
	info.sourceProjectModified = saved;
	return info;
}

QDateTime at(int day, int hour)
{
	// Local time is deliberate: every comparison here is between *instants*
	// (QDateTime's comparators and the production code's file times are both
	// instant-based), so naming a zone adds nothing but a version dependency.
	return QDateTime(QDate(2026, 9, day), QTime(hour, 0, 0));
}

//! Write `bytes` to `path` and give it the mtime `stamp`.
bool writeWithTime(const QString& path, const QByteArray& bytes, const QDateTime& stamp)
{
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly)) { return false; }
	if (file.write(bytes) != bytes.size()) { return false; }
	// flush() first: QFile buffers, and close() would flush AFTER setFileTime(),
	// letting the kernel stamp the mtime to "now" and quietly invalidating every
	// freshness comparison the test is about.
	file.flush();
	// setFileTime() acts on the open descriptor (utimensat(fd)); on a closed
	// QFile it fails, which is what a plain "returns true" assumption misses.
	const bool stamped = file.setFileTime(stamp, QFileDevice::FileModificationTime);
	file.close();
	return stamped;
}

//! Name the file system's case rule for one scope and put the environment back
//! afterwards, so a failing assertion cannot leak the rule into the cases after
//! it. The rule is a property of the file system, and this host's is
//! case-sensitive, so it cannot show the Windows rule without being injected.
struct ScopedPathCaseRule
{
	explicit ScopedPathCaseRule(const char* value)
		: m_hadValue(qEnvironmentVariableIsSet("ZENE_PATH_CASE"))
		, m_previous(qgetenv("ZENE_PATH_CASE"))
	{
		qputenv("ZENE_PATH_CASE", value);
	}
	~ScopedPathCaseRule()
	{
		if (m_hadValue) { qputenv("ZENE_PATH_CASE", m_previous); }
		else { qunsetenv("ZENE_PATH_CASE"); }
	}
	ScopedPathCaseRule(const ScopedPathCaseRule&) = delete;
	ScopedPathCaseRule& operator=(const ScopedPathCaseRule&) = delete;

	bool m_hadValue;
	QByteArray m_previous;
};

} // namespace

class ProjectRecoveryTest : public QObject
{
	Q_OBJECT

private slots:
	// ---------------------------------------------------------------- offer --

	void freshRecoveryOfTheProjectBeingOpenedIsOffered()
	{
		const RecoveryDecision d = decideRecovery(
			recoveryOf("/tmp/rec.mmp", "/home/u/songs/Track.mmp", at(11, 12), at(11, 11)),
			"/home/u/songs/Track.mmp");
		QVERIFY2(d.offered(), qPrintable(why(d)));
		QCOMPARE(d.projectLabel, QString("Track.mmp"));
	}

	void aLaunchThatNamesNoProjectIsOfferedItsRecovery()
	{
		// Plain relaunch: there is no project to disagree with, so the recovery
		// file IS the session to offer -- "recover last session".
		const RecoveryDecision d = decideRecovery(
			recoveryOf("/tmp/rec.mmp", "/home/u/songs/Track.mmp", at(11, 12), at(11, 11)), "");
		QVERIFY2(d.offered(), qPrintable(why(d)));
		QCOMPARE(d.projectLabel, QString("Track.mmp"));
	}

	void aProjectWithNoFilenameYetIsOffered()
	{
		// Identity present but empty: an autosave of an untitled project. It must
		// still be offered, and it must not be labelled as some other project.
		const RecoveryDecision d = decideRecovery(
			recoveryOf("/tmp/rec.mmp", "", at(11, 12), QDateTime()), "/home/u/songs/Track.mmp");
		QVERIFY2(d.offered(), qPrintable(why(d)));
		QVERIFY(d.projectLabel.isEmpty());
	}

	void anUpstreamStyleRecoveryWithoutIdentityIsStillOffered()
	{
		// Back-compat: a recovery file written before this sidecar existed (or by
		// upstream LMMS) carries no identity. Not knowing which project it is must
		// not throw a user's unsaved session away.
		RecoveryInfo info;
		info.fileExists = true;
		info.fileSize = 4096;
		info.fileModified = at(11, 12);
		const RecoveryDecision d = decideRecovery(info, "/home/u/songs/Track.mmp");
		QVERIFY2(d.offered(), qPrintable(why(d)));
	}

	// ------------------------------------------- negative controls (safety) ---

	void aRecoveryOlderThanTheProjectIsNotOffered()
	{
		// NEGATIVE CONTROL 1. The project was saved AFTER the recovery was
		// written, so the file on disk already holds at least as much: offering
		// the recovery would silently take the user backwards.
		const RecoveryDecision d = decideRecovery(
			recoveryOf("/tmp/rec.mmp", "/home/u/songs/Track.mmp",
				at(11, 10), // autosaved at 10:00
				at(11, 11)), // project saved at 11:00
			"/home/u/songs/Track.mmp");
		QCOMPARE(QString::fromLatin1(recoveryVerdictName(d.verdict)), QString("Stale"));
		QVERIFY(!d.offered());
	}

	void aRecoveryAsNewAsTheProjectIsOfferedBecauseEqualStampsCannotOrderTheWrites()
	{
		// Equal stamps are NOT proof that the project is at least as new. A file
		// system with a coarse timestamp resolution (whole seconds, or two) stamps a
		// save and the autosave that followed it with the same instant, so reading
		// equality as "stale" throws the user's newer unsaved work away. Equality
		// cannot say which write came later, so the recovery is offered.
		const RecoveryDecision d = decideRecovery(
			recoveryOf("/tmp/rec.mmp", "/home/u/songs/Track.mmp", at(11, 11), at(11, 11)),
			"/home/u/songs/Track.mmp");
		QVERIFY2(d.offered(), qPrintable(why(d)));
		QCOMPARE(QString::fromLatin1(recoveryVerdictName(d.verdict)), QString("Offer"));
		// The reason says so too, so a log or a bug report can tell "newer" from
		// "cannot tell which is newer".
		QVERIFY2(d.detail.contains(QStringLiteral("equal")), qPrintable(why(d)));
	}

	void readingRealFilesOffersARecoveryWithTheSameTimeAsTheProject()
	{
		// The same case through the real file system: both files are written and
		// stamped with the SAME instant, which is what a save and the autosave after
		// it look like on a file system whose timestamps are coarser than the two
		// writes. The recovery must still be offered - the bytes on disk are the
		// newer unsaved work.
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString recoveryFile = dir.filePath("recover.mmp");
		const QString project = dir.filePath("Track.mmp");

		QVERIFY(writeWithTime(project, "<lmms/>", at(11, 12)));
		QVERIFY(writeWithTime(recoveryFile, "<lmms/>", at(11, 12)));
		QVERIFY(writeRecoveryIdentity(recoveryFile, project, at(11, 12)));

		const RecoveryDecision d = decideRecovery(readRecoveryInfo(recoveryFile), project);
		QVERIFY2(d.offered(), qPrintable(why(d)));
	}

	void aRecoveryOfAnotherProjectIsNotOfferedAsRecoveryOfThisOne()
	{
		// NEGATIVE CONTROL 2. Launching with an explicit project must not be
		// hijacked by a recovery of a different one. The recovery is newer than
		// its own project, so only the identity check can refuse it here.
		const RecoveryDecision d = decideRecovery(
			recoveryOf("/tmp/rec.mmp", "/home/u/songs/Other.mmp", at(11, 12), at(11, 11)),
			"/home/u/songs/Track.mmp");
		QCOMPARE(QString::fromLatin1(recoveryVerdictName(d.verdict)), QString("OtherProject"));
		QVERIFY(!d.offered());
		// it still says whose recovery it is, so a caller can report it honestly
		QCOMPARE(d.projectLabel, QString("Other.mmp"));
	}

#ifdef Q_OS_UNIX
	// Symlinks exist only where QFile::link makes one (Unix). On Windows it makes
	// a .lnk shortcut, which Qt opens as the .lnk file itself (QFileInfo::isShortcut),
	// so a shortcut is NOT another spelling of the same file and is not a case of
	// this rule.

	void aRecoveryRecordedThroughOnePathIsOfferedWhenTheProjectIsOpenedThroughASymlink()
	{
		// BUG cluster 5234. The autosave recorded the real path; the user opens
		// the SAME file through a symlink. The strings differ, the file does not:
		// refusing it as OtherProject hides the crashed session's unsaved work,
		// and the next autosave writes over it.
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QVERIFY(QDir(dir.path()).mkpath(QStringLiteral("work")));
		QVERIFY(QDir(dir.path()).mkpath(QStringLiteral("links")));
		const QString project = dir.filePath(QStringLiteral("work/song.mmp"));
		const QString viaLink = dir.filePath(QStringLiteral("links/song.mmp"));
		QVERIFY(writeWithTime(project, "<lmms/>", at(11, 11)));
		QVERIFY(QFile::link(project, viaLink));

		// both directions: recorded real / opened link, and recorded link / opened real
		const RecoveryDecision opened = decideRecovery(
			recoveryOf("/tmp/rec.mmp", project, at(11, 12), at(11, 11)), viaLink);
		QVERIFY2(opened.offered(), qPrintable(why(opened)));
		const RecoveryDecision recorded = decideRecovery(
			recoveryOf("/tmp/rec.mmp", viaLink, at(11, 12), at(11, 11)), project);
		QVERIFY2(recorded.offered(), qPrintable(why(recorded)));
	}

	void readingRealFilesOffersARecoveryOfTheSameProjectReachedThroughASymlink()
	{
		// The same file through the real sidecar: writeRecoveryIdentity records
		// the path the autosaved session spelled, readRecoveryInfo reads it back,
		// and the launch that opens the link must still be offered the recovery.
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QVERIFY(QDir(dir.path()).mkpath(QStringLiteral("work")));
		QVERIFY(QDir(dir.path()).mkpath(QStringLiteral("links")));
		const QString project = dir.filePath(QStringLiteral("work/song.mmp"));
		const QString viaLink = dir.filePath(QStringLiteral("links/song.mmp"));
		const QString recoveryFile = dir.filePath(QStringLiteral("recover.mmp"));
		QVERIFY(writeWithTime(project, "<lmms/>", at(11, 11)));
		QVERIFY(writeWithTime(recoveryFile, "<lmms/>", at(11, 12)));
		QVERIFY(QFile::link(project, viaLink));
		QVERIFY(writeRecoveryIdentity(recoveryFile, project, at(11, 12)));

		const RecoveryInfo info = readRecoveryInfo(recoveryFile);
		QVERIFY(info.hasIdentity);
		QCOMPARE(info.sourceProject, project);
		const RecoveryDecision d = decideRecovery(info, viaLink);
		QVERIFY2(d.offered(), qPrintable(why(d)));
	}

	void aSymlinkToADifferentProjectIsStillAnotherProject()
	{
		// Negative control for the symlink rule: resolving links must not make two
		// different files the same project. The recovery names the file the link
		// points AT (Other.mmp), which is not the project being opened.
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString other = dir.filePath(QStringLiteral("Other.mmp"));
		const QString track = dir.filePath(QStringLiteral("Track.mmp"));
		const QString linkToOther = dir.filePath(QStringLiteral("link.mmp"));
		QVERIFY(writeWithTime(other, "<lmms/>", at(11, 11)));
		QVERIFY(writeWithTime(track, "<lmms/>", at(11, 11)));
		QVERIFY(QFile::link(other, linkToOther));

		const RecoveryDecision throughTheLink = decideRecovery(
			recoveryOf("/tmp/rec.mmp", linkToOther, at(11, 12), at(11, 11)), track);
		QCOMPARE(QString::fromLatin1(recoveryVerdictName(throughTheLink.verdict)),
			QString("OtherProject"));
		// and the other way round: a recovery of Track.mmp is not the recovery of
		// the file the link names, even though opening the link reaches Other.mmp.
		const RecoveryDecision asTheTarget = decideRecovery(
			recoveryOf("/tmp/rec.mmp", track, at(11, 12), at(11, 11)), other);
		QCOMPARE(QString::fromLatin1(recoveryVerdictName(asTheTarget.verdict)),
			QString("OtherProject"));
	}
#endif // Q_OS_UNIX

	void aStaleRecoveryOfAnotherProjectIsRefusedForBothReasons()
	{
		// Both safety rules point the same way; whichever is evaluated first, the
		// answer must be "not offered".
		const RecoveryDecision d = decideRecovery(
			recoveryOf("/tmp/rec.mmp", "/home/u/songs/Other.mmp", at(11, 10), at(11, 11)),
			"/home/u/songs/Track.mmp");
		QVERIFY(!d.offered());
		QVERIFY(d.verdict == RecoveryVerdict::OtherProject || d.verdict == RecoveryVerdict::Stale);
	}

	void aMissingRecoveryFileIsNotOffered()
	{
		RecoveryInfo info;
		const RecoveryDecision d = decideRecovery(info, "/home/u/songs/Track.mmp");
		QCOMPARE(QString::fromLatin1(recoveryVerdictName(d.verdict)), QString("NotPresent"));
		QVERIFY(!d.offered());
	}

	void anEmptyRecoveryFileIsNotOffered()
	{
		// A zero-byte recover.mmp is a write that never finished: it holds nothing.
		RecoveryInfo info;
		info.fileExists = true;
		info.fileSize = 0;
		info.fileModified = at(11, 12);
		const RecoveryDecision d = decideRecovery(info, "/home/u/songs/Track.mmp");
		QCOMPARE(QString::fromLatin1(recoveryVerdictName(d.verdict)), QString("Empty"));
		QVERIFY(!d.offered());
	}

	void aRecoveryWhoseProjectFileIsGoneIsStillOffered()
	{
		// The project was deleted or moved away, but the crash still lost work:
		// freshness cannot be decided, so the recovery stands on its own.
		const RecoveryDecision d = decideRecovery(
			recoveryOf("/tmp/rec.mmp", "/home/u/songs/Gone.mmp", at(11, 12), QDateTime()),
			"/home/u/songs/Gone.mmp");
		QVERIFY2(d.offered(), qPrintable(why(d)));
	}

	// ------------------------------------------------------------- path case --

	void aRecoveryOfTheSameProjectIsOfferedWhenOnlyThePathCaseDiffers_data()
	{
		QTest::addColumn<QString>("recorded");
		QTest::addColumn<QString>("opened");
		// The sidecar records the path as the launch that wrote it spelled it; the
		// next launch is handed another spelling of the SAME file. Every pair below
		// names one file on a file system that compares names case-insensitively.
		QTest::newRow("file name")
			<< QString("/home/u/songs/Track.mmp") << QString("/home/u/songs/track.mmp");
		QTest::newRow("directory")
			<< QString("/home/u/Songs/Track.mmp") << QString("/home/u/songs/Track.mmp");
		QTest::newRow("windows drive letter and whole path")
			<< QString("C:/Music/Song.mmp") << QString("c:/music/song.mmp");
	}

	void aRecoveryOfTheSameProjectIsOfferedWhenOnlyThePathCaseDiffers()
	{
		// BUG new-p16-175. Project identity compared the two paths as plain
		// strings, so on a file system that compares names case-insensitively the
		// project's OWN recovery was classified as OtherProject: the crashed
		// session's unsaved work was never offered, and the next autosave wrote over
		// it. The identity is the file, and the file system's case rule decides
		// which spellings name it.
		QFETCH(QString, recorded);
		QFETCH(QString, opened);

		const ScopedPathCaseRule rule("insensitive");
		const RecoveryDecision d = decideRecovery(
			recoveryOf("/tmp/rec.mmp", recorded, at(11, 12), at(11, 11)), opened);
		QVERIFY2(d.offered(), qPrintable(why(d)));
	}

	void anotherProjectStaysAnotherProjectWhateverTheCase()
	{
		// The fold is not a wildcard. Under the same rule a genuinely different
		// project is still a different project, so its recovery is refused: offering
		// another project's unsaved work is the one thing the identity check exists
		// to prevent.
		const ScopedPathCaseRule rule("insensitive");
		const RecoveryDecision d = decideRecovery(
			recoveryOf("/tmp/rec.mmp", "/home/u/songs/Other.mmp", at(11, 12), at(11, 11)),
			"/home/u/songs/Track.mmp");
		QCOMPARE(QString::fromLatin1(recoveryVerdictName(d.verdict)), QString("OtherProject"));
		QVERIFY(!d.offered());
	}

	void thePlatformCaseRuleDecidesWhenNoOverrideIsSet()
	{
		// With no override the decision uses the file system's own rule: Windows
		// compares names case-insensitively, so the two spellings are one project,
		// while POSIX compares them case-sensitively, so they are two entries and
		// the recovery of one is not offered as the other's.
		const RecoveryInfo info =
			recoveryOf("/tmp/rec.mmp", "/home/u/songs/Track.mmp", at(11, 12), at(11, 11));
		const RecoveryDecision d = decideRecovery(info, "/home/u/Songs/Track.mmp");
#ifdef Q_OS_WIN
		QVERIFY2(d.offered(), qPrintable(why(d)));
#else
		QCOMPARE(QString::fromLatin1(recoveryVerdictName(d.verdict)), QString("OtherProject"));
		QVERIFY(!d.offered());
#endif
	}

	void readingRealFilesOffersARecoveryWhoseProjectPathCaseChanged()
	{
		// The same case through the real sidecar: the identity records the path as
		// the session that crashed spelled it, and the next launch opens another
		// spelling of the same file.
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString recoveryFile = dir.filePath("recover.mmp");
		const QString project = dir.filePath("Song.mmp");
		QVERIFY(writeWithTime(project, "<lmms/>", at(11, 11)));
		QVERIFY(writeWithTime(recoveryFile, "<lmms/>", at(11, 12)));
		QVERIFY(writeRecoveryIdentity(recoveryFile, project, at(11, 12)));

		QString reopened = project;
		reopened.replace(QStringLiteral("Song.mmp"), QStringLiteral("song.MMP"));
		QVERIFY(reopened != project);

		const ScopedPathCaseRule rule("insensitive");
		const RecoveryDecision d = decideRecovery(readRecoveryInfo(recoveryFile), reopened);
		QVERIFY2(d.offered(), qPrintable(why(d)));
	}

	// ---------------------------------------------------------------- sidecar --

	void theIdentitySidecarRoundTrips()
	{
		const QString text = formatRecoveryIdentity("/home/u/songs/Track.mmp", at(11, 12));
		QString project;
		QDateTime saved;
		QVERIFY(parseRecoveryIdentity(text, project, saved));
		QCOMPARE(project, QString("/home/u/songs/Track.mmp"));
		QCOMPARE(saved, at(11, 12));
	}

	void aValueContainingEqualsSurvivesTheRoundTrip()
	{
		const QString odd = "/home/u/my=songs/Track.mmp";
		QString project;
		QDateTime saved;
		QVERIFY(parseRecoveryIdentity(formatRecoveryIdentity(odd, at(11, 12)), project, saved));
		QCOMPARE(project, odd);
	}

	void aPathWithLineBreaksOrEdgeWhitespaceSurvivesTheRoundTrip_data()
	{
		QTest::addColumn<QString>("path");
		QTest::newRow("newline") << QString("/home/u/songs/Track\nTwo.mmp");
		QTest::newRow("newline then key-like text")
			<< QString("/home/u/a\nsavedUTC=2000-01-01T00:00:00Z\nb.mmp");
		QTest::newRow("carriage return") << QString("/home/u/Track\r\nTwo.mmp");
		QTest::newRow("leading and trailing space") << QString("  /home/u/Track.mmp  ");
		QTest::newRow("percent sign") << QString("/home/u/100%25 done.mmp");
		QTest::newRow("non-ascii") << QString::fromUtf8("/home/u/m\xC3\xBCsik/\xE6\xAD\x8C.mmp");
	}

	void aPathWithLineBreaksOrEdgeWhitespaceSurvivesTheRoundTrip()
	{
		QFETCH(QString, path);
		QString project;
		QDateTime saved;
		QVERIFY(parseRecoveryIdentity(formatRecoveryIdentity(path, at(11, 12)), project, saved));
		QCOMPARE(project, path);
		QCOMPARE(saved, at(11, 12));
	}

	void aSidecarWrittenByAnOlderBuildStillParses()
	{
		// Older builds wrote the path raw under `project=`; that must load as before.
		QString project;
		QDateTime saved;
		QVERIFY(parseRecoveryIdentity(
			QString("version=1\nproject=/home/u/100%25/a=b.mmp\nsavedUTC=2026-09-11T12:00:00Z\n"),
			project, saved));
		QCOMPARE(project, QString("/home/u/100%25/a=b.mmp"));
	}

	void aProjectWhosePathHasANewlineIsNotTakenForAnotherProject()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString recoveryFile = dir.filePath("recover.mmp");
		// The project file is never created: Windows forbids control characters in
		// file names, and the identity only records the path (a recovery whose
		// project is gone is still offered). The sidecar, the file under test, is
		// real on every platform.
		const QString project = dir.filePath("Track\nTwo.mmp");

		QVERIFY(writeWithTime(recoveryFile, "<lmms/>", at(11, 12)));
		QVERIFY(writeRecoveryIdentity(recoveryFile, project, at(11, 12)));

		const RecoveryInfo info = readRecoveryInfo(recoveryFile);
		QVERIFY(info.hasIdentity);
		QCOMPARE(info.sourceProject, project);
		const RecoveryDecision d = decideRecovery(info, project);
		QVERIFY2(d.offered(), qPrintable(why(d)));
	}

	void anAbsentPathStillRoundTrips()
	{
		QString project("unset");
		QDateTime saved;
		QVERIFY(parseRecoveryIdentity(formatRecoveryIdentity("", at(11, 12)), project, saved));
		QVERIFY(project.isEmpty());
		QCOMPARE(saved, at(11, 12));
	}

	void anUnreadableIdentityIsTreatedAsAbsent_data()
	{
		QTest::addColumn<QString>("text");
		QTest::newRow("empty") << QString("");
		QTest::newRow("garbage") << QString("not a sidecar at all\n");
		QTest::newRow("future version")
			<< QString("version=99\nproject=/a.mmp\nsavedUTC=2026-09-11T12:00:00Z\n");
		QTest::newRow("no version") << QString("project=/a.mmp\nsavedUTC=2026-09-11T12:00:00Z\n");
		QTest::newRow("unparseable time") << QString("version=1\nproject=/a.mmp\nsavedUTC=soon\n");
		QTest::newRow("no time") << QString("version=1\nproject=/a.mmp\n");
	}

	void anUnreadableIdentityIsTreatedAsAbsent()
	{
		QFETCH(QString, text);
		QString project;
		QDateTime saved;
		QVERIFY(!parseRecoveryIdentity(text, project, saved));
	}

	// ------------------------------------------------------------ real files --

	void readingRealFilesFindsTheSidecarAndTheProject()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString recoveryFile = dir.filePath("recover.mmp");
		const QString project = dir.filePath("Track.mmp");

		QVERIFY(writeWithTime(project, "<lmms/>", at(11, 11)));
		QVERIFY(writeWithTime(recoveryFile, "<lmms/>", at(11, 12)));
		QVERIFY(writeRecoveryIdentity(recoveryFile, project, at(11, 12)));

		const RecoveryInfo info = readRecoveryInfo(recoveryFile);
		QVERIFY(info.fileExists);
		QVERIFY(info.fileSize > 0);
		QVERIFY(info.hasIdentity);
		QCOMPARE(info.sourceProject, project);
		QVERIFY(info.sourceProjectExists);
		QCOMPARE(info.sourceProjectModified.toSecsSinceEpoch(), at(11, 11).toSecsSinceEpoch());

		const RecoveryDecision d = decideRecovery(info, project);
		QVERIFY2(d.offered(), qPrintable(why(d)));
	}

	void readingRealFilesRefusesAStaleRecovery()
	{
		// The same setup as above with the write order reversed: the project was
		// saved after the autosave, so there is nothing to recover. This is the
		// negative control driven through the real file system rather than
		// through hand-built inputs.
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString recoveryFile = dir.filePath("recover.mmp");
		const QString project = dir.filePath("Track.mmp");

		QVERIFY(writeWithTime(recoveryFile, "<lmms/>", at(11, 10)));
		QVERIFY(writeWithTime(project, "<lmms/>", at(11, 11)));
		QVERIFY(writeRecoveryIdentity(recoveryFile, project, at(11, 10)));

		const RecoveryDecision d = decideRecovery(readRecoveryInfo(recoveryFile), project);
		QCOMPARE(QString::fromLatin1(recoveryVerdictName(d.verdict)), QString("Stale"));
		QVERIFY(!d.offered());
	}

	void readingRealFilesRefusesARecoveryOfAnotherProject()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString recoveryFile = dir.filePath("recover.mmp");
		const QString other = dir.filePath("Other.mmp");
		const QString mine = dir.filePath("Mine.mmp");

		QVERIFY(writeWithTime(other, "<lmms/>", at(11, 11)));
		QVERIFY(writeWithTime(mine, "<lmms/>", at(11, 9)));
		QVERIFY(writeWithTime(recoveryFile, "<lmms/>", at(11, 12)));
		QVERIFY(writeRecoveryIdentity(recoveryFile, other, at(11, 12)));

		const RecoveryDecision d = decideRecovery(readRecoveryInfo(recoveryFile), mine);
		QCOMPARE(QString::fromLatin1(recoveryVerdictName(d.verdict)), QString("OtherProject"));
		QVERIFY(!d.offered());
	}

	void aRecoveryFileWithNoSidecarIsReadAndOffered()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString recoveryFile = dir.filePath("recover.mmp");
		QVERIFY(writeWithTime(recoveryFile, "<lmms/>", at(11, 12)));

		const RecoveryInfo info = readRecoveryInfo(recoveryFile);
		QVERIFY(info.fileExists);
		QVERIFY(!info.hasIdentity);
		QVERIFY2(decideRecovery(info, "/home/u/songs/Track.mmp").offered(), "legacy recovery refused");
	}

	void removingTheRecoveryRemovesItsSidecarToo()
	{
		// A disk write to prove the cleanup path: leaving the sidecar behind would
		// let the NEXT launch decide about a recovery file that no longer exists.
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString recoveryFile = dir.filePath("recover.mmp");
		QVERIFY(writeWithTime(recoveryFile, "<lmms/>", at(11, 12)));
		QVERIFY(writeRecoveryIdentity(recoveryFile, dir.filePath("Track.mmp"), at(11, 12)));
		QVERIFY(QFile::exists(recoveryFile));
		QVERIFY(QFile::exists(recoveryInfoPath(recoveryFile)));

		QVERIFY(removeRecovery(recoveryFile));
		QVERIFY(!QFile::exists(recoveryFile));
		QVERIFY(!QFile::exists(recoveryInfoPath(recoveryFile)));
		QVERIFY(!QFile::exists(recoveryFile + ".info.tmp"));
	}

	void readingAnAbsentRecoveryFileSaysSo()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const RecoveryInfo info = readRecoveryInfo(dir.filePath("recover.mmp"));
		QVERIFY(!info.fileExists);
		QVERIFY(!decideRecovery(info, "").offered());
	}

	void anOversizedIdentitySidecarIsReadAsAbsent()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString recoveryFile = dir.filePath("recover.mmp");
		const QString project = dir.filePath("Track.mmp");
		QVERIFY(writeWithTime(recoveryFile, "<lmms/>", at(11, 12)));
		QVERIFY(writeRecoveryIdentity(recoveryFile, project, at(11, 12)));
		// A valid identity followed by 1 MiB of comment: far past any real sidecar.
		const QByteArray padding = QByteArray("#") + QByteArray(1024 * 1024, 'x') + QByteArray("\n");
		QFile sidecar(recoveryInfoPath(recoveryFile));
		QVERIFY(sidecar.open(QIODevice::Append));
		QVERIFY(sidecar.write(padding) == padding.size());
		sidecar.close();

		const RecoveryInfo info = readRecoveryInfo(recoveryFile);
		QVERIFY(info.fileExists);
		QVERIFY(!info.hasIdentity);
	}

	// ------------------------------------------------------------ dialog text --
	// BUG new-p17-89: the label in the dialog is a file name and the dialog's text
	// is rich text, so markup in a name must reach the user as the name.

	//! The paragraph the dialog shows, with the sentences src/core/main.cpp passes.
	static QString paragraph(const QString& label)
	{
		return recoveryProjectParagraph(label,
				QStringLiteral("Project it belongs to: %1"),
				QStringLiteral("It is a project that has not been saved yet."));
	}

	void aProjectNameIsShownAsItsNameAndNotAsMarkup()
	{
		// `Rock & Roll <live>.mmp` is a legal file name. Unescaped, the `<live>`
		// is a tag to the rich-text engine and the `&` starts an entity, so the
		// dialog shows something other than the project the recovery belongs to.
		const QString shown = paragraph(QStringLiteral("Rock & Roll <live>.mmp"));
		QVERIFY2(shown.contains(QStringLiteral("Rock &amp; Roll &lt;live&gt;.mmp")),
				qPrintable(shown));
		QVERIFY2(!shown.contains(QStringLiteral("<live>")), qPrintable(shown));
	}

	void anOrdinaryProjectNameIsShownUnchanged()
	{
		QCOMPARE(paragraph(QStringLiteral("Track.mmp")),
				QStringLiteral("<p style=\"margin-left:6\">"
						"Project it belongs to: Track.mmp</p>"));
	}

	void anUntitledProjectIsSaidToHaveNoName()
	{
		QCOMPARE(paragraph(QString()),
				QStringLiteral("<p style=\"margin-left:6\">"
						"It is a project that has not been saved yet.</p>"));
	}

	void aProjectNameThatLooksLikeAPlaceholderStaysLiteral()
	{
		// A name is data: `%1.mmp` must reach the dialog as `%1.mmp` and not be
		// taken for a placeholder by the formatting around it.
		const QString shown = paragraph(QStringLiteral("%1.mmp"));
		QVERIFY2(shown.contains(QStringLiteral("%1.mmp")), qPrintable(shown));
	}
};

QTEST_GUILESS_MAIN(ProjectRecoveryTest)
#include "ProjectRecoveryTest.moc"
