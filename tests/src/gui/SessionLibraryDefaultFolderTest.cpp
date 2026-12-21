/*
 * SessionLibraryDefaultFolderTest.cpp - browser.save_clip's default folder sits inside the samples directory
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

/*! Cluster new-p23-7-port. The default folder is <user samples>/Clips, not <user samples>Clips: a save
 *  that leaves 'dir' out puts its entry where the Samples browser and the command's own description say it
 *  goes. The default is built as ConfigManager::userSamplesDir() + "Clips", which is only correct because
 *  that accessor always ends in a separator - SAMPLES_PATH is "samples/" (ConfigManager.h:46) and
 *  setWorkingDir() normalises the working directory with ensureTrailingSlash() (ConfigManager.cpp:248).
 *  This pins that contract from the outside: the entry lands inside the samples directory, and nothing
 *  appears beside it. Its own executable because SessionLibrarySaveTest.cpp is at the 500-code-line cap.
 */

#include <QtTest>

#include <QDir>
#include <QFileInfo>
#include <QJsonObject>
#include <QTemporaryDir>

#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "Song.h"
#include "../core/TakeLaneTestSupport.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = QJsonObject())
{
	return ControlRegistry::instance()->invoke(id, args);
}

} // namespace

class SessionLibraryDefaultFolderTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		Engine::init(true);
		// A private working directory: the default library folder (<user samples>/Clips) is this test's own.
		ConfigManager::inst()->setWorkingDir(m_home.path());
		ControlRegistry::setReady(true);
		QVERIFY(QDir().mkpath(m_home.filePath(QStringLiteral("source"))));
		m_tone = taketest::writeToneWav(m_home.filePath(QStringLiteral("source/tone.wav")), 440.0);
		QVERIFY2(!m_tone.isEmpty(), "the audio-cell fixture was not written");
		QVERIFY(run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("sample")}}).ok);
		QVERIFY(run(QStringLiteral("session.set_grid"), {{QStringLiteral("tracks"), 1}, {QStringLiteral("scenes"), 1}}).ok);
		QVERIFY(run(QStringLiteral("session.set_slot"), {{QStringLiteral("track"), 0}, {QStringLiteral("scene"), 0},
			{QStringLiteral("type"), QStringLiteral("audio")}, {QStringLiteral("source"), m_tone},
			{QStringLiteral("name"), QStringLiteral("kick")}}).ok);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void theDefaultFolderSitsInsideTheSamplesDirectory()
	{
		const QString samples = ConfigManager::inst()->userSamplesDir();
		QVERIFY2(samples.endsWith(QLatin1Char('/')), qPrintable(samples));  // the separator the default leans on
		const QString name = QStringLiteral("default-folder");
		const QString path = QDir(QDir(samples).filePath(QStringLiteral("Clips"))).filePath(name + QStringLiteral(".wav"));
		// What a missing separator would produce: the clips written beside the samples folder, not inside it.
		const QString beside = samples.chopped(1) + QStringLiteral("Clips/") + name + QStringLiteral(".wav");
		QVERIFY2(!QFileInfo::exists(beside), qPrintable(beside));

		const ControlResult saved = run(QStringLiteral("browser.save_clip"), {{QStringLiteral("track"), 0},
			{QStringLiteral("scene"), 0}, {QStringLiteral("name"), name}});
		QVERIFY2(saved.ok, qPrintable(saved.errorMessage));
		QCOMPARE(saved.result.value(QStringLiteral("path")).toString(), path);
		QVERIFY2(QFileInfo::exists(path), qPrintable(path));
		QVERIFY2(!QFileInfo::exists(beside), "the default folder was built beside the samples directory, not inside it");
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY2(!QFileInfo::exists(path), "undo left the default-folder entry behind");
	}

private:
	QTemporaryDir m_home;
	QString m_tone;
};

QTEST_MAIN(SessionLibraryDefaultFolderTest)
#include "SessionLibraryDefaultFolderTest.moc"
