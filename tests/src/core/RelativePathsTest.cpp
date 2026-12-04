/*
 * RelativePathsTest.cpp
 *
 * Copyright (c) 2017 Tres Finocchiaro <tres/dot/finocchiaro/at/gmail.com>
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

#include <QDir>
#include <QObject>
#include <QtTest>

#include "ConfigManager.h"
#include "Engine.h"
#include "PathUtil.h"

class RelativePathsTest : public QObject
{
	Q_OBJECT
private slots:
	void PathUtilComparisonTests()
	{
		using namespace lmms;

		QFileInfo fi(ConfigManager::inst()->factorySamplesDir() + "/drums/kick01.ogg");
		QVERIFY(fi.exists());

		QString absPath = fi.absoluteFilePath();
		QString oldRelPath = "drums/kick01.ogg";
		QString relPath = PathUtil::basePrefix(PathUtil::Base::FactorySample) + "drums/kick01.ogg";
		QString fuzPath = absPath;
		fuzPath.replace(relPath, "drums/.///kick01.ogg");

		//Test nicely formatted paths
		QCOMPARE(PathUtil::toShortestRelative(absPath), relPath);
		QCOMPARE(PathUtil::toAbsolute(relPath), absPath);

		//Test upgrading old paths
		QCOMPARE(PathUtil::toShortestRelative(oldRelPath), relPath);
		QCOMPARE(PathUtil::toAbsolute(oldRelPath), absPath);

		//Test weird but valid paths
		QCOMPARE(PathUtil::toShortestRelative(fuzPath), relPath);
		QCOMPARE(PathUtil::toAbsolute(fuzPath), absPath);

		//Empty paths should stay empty
		QString empty = QString("");
		QCOMPARE(PathUtil::stripPrefix(""), empty);
		QCOMPARE(PathUtil::cleanName(""), empty);
		QCOMPARE(PathUtil::toAbsolute(""), empty);
		QCOMPARE(PathUtil::toShortestRelative(""), empty);
	}

	//! toAbsolute() reports the outcome of the call through its optional error
	//! pointer, so every return has to write it. The empty-input early return did
	//! not, which left the caller's value in place: a stale `true` survived a
	//! call that returned normally. An empty path has nothing to resolve and
	//! stays empty by contract (see PathUtilComparisonTests), so it is not a
	//! resolution failure.
	void EmptyPathClearsTheErrorFlag()
	{
		using namespace lmms::PathUtil;

		bool error = true;
		QCOMPARE(toAbsolute(QString(), &error), QString());
		QVERIFY(!error);

		error = false;
		QCOMPARE(toAbsolute(QStringLiteral(""), &error), QString());
		QVERIFY(!error);

		// The defaulted pointer stays usable.
		QCOMPARE(toAbsolute(QString()), QString());
	}

	//! Clearing the flag for an empty input must not stop a base that really
	//! cannot be resolved from setting it: a local: path with no project open.
	void UnresolvableLocalBaseStillSetsTheErrorFlag()
	{
		using namespace lmms::PathUtil;

		QVERIFY2(lmms::Engine::getSong() == nullptr, "this case needs a run with no project open");

		bool error = false;
		const QString resolved = toAbsolute(QStringLiteral("local:__zene_relativepaths_local_287.wav"), &error);
		QVERIFY(error);
		QVERIFY(!resolved.isEmpty());
	}

	//! A relative path that names no file in any of the special bases still has
	//! to come back absolute: that is toAbsolute()'s contract. It used to hand
	//! the relative path back unchanged, so the file was opened against the
	//! process working directory - which is not where the reference pointed.
	void UnmatchedRelativePathsBecomeAbsolute()
	{
		using namespace lmms::PathUtil;

		const QString relativePath = QStringLiteral("__zene_relativepaths_unmatched_recording_347.wav");
		for (const Base base : { Base::UserSample, Base::FactorySample, Base::UserVST })
		{
			QVERIFY(!QFileInfo(baseLocation(base) + relativePath).exists());
		}

		bool error = true;
		const QString absolute = toAbsolute(relativePath, &error);
		QVERIFY(QFileInfo(absolute).isAbsolute());
		QCOMPARE(absolute, QFileInfo(relativePath).absoluteFilePath());
		QVERIFY(!error);
	}

	void pathsStartingWithTwoDotsStayRelative()
	{
		using namespace lmms;

		const QString filename = QStringLiteral("..ambience.wav");
		const QString absolutePath = QDir(ConfigManager::inst()->factorySamplesDir()).filePath(filename);

		QCOMPARE(PathUtil::relativeOrAbsolute(absolutePath, PathUtil::Base::FactorySample), filename);
		QCOMPARE(PathUtil::toShortestRelative(absolutePath),
			PathUtil::basePrefix(PathUtil::Base::FactorySample) + filename);
	}
};

QTEST_GUILESS_MAIN(RelativePathsTest)
#include "RelativePathsTest.moc"
