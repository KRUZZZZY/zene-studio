/*
 * SessionLibrarySaveTestParts1.h - the library-save name doubling and default-folder cases
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */
// Complete fixture method definitions; included once after the fixture declaration.
// Split out of SessionLibrarySaveTest.cpp (cluster new-p23-7-port) so that file stays under
// the 500-code-line file-length ratchet: it sat at exactly 500 code lines, and the new
// theDefaultFolderSitsInsideTheSamplesDirectory slot pushed it to 518.

void SessionLibrarySaveTest::aCellNameThatAlreadyEndsInWavIsNotDoubled()
{
	QVERIFY(run(QStringLiteral("session.set_slot"), {{QStringLiteral("track"), 0}, {QStringLiteral("scene"), 0},
		{QStringLiteral("type"), QStringLiteral("audio")}, {QStringLiteral("source"), m_tone},
		{QStringLiteral("name"), QStringLiteral("Seed Intro kick.wav")}}).ok);
	SessionGridView view; view.refresh(); QMenu menu; view.populateMenu(&menu, view.cellButton(0, 0));
	while (CommandForm* stale = visibleForm()) { stale->hide(); }  // an earlier test's refused-save form may still be open
	QAction* save = menuAction(&menu, {QStringLiteral("Save to Library...")});
	QVERIFY2(save != nullptr, "a populated audio cell's menu has no Save to Library... entry");
	save->trigger(); CommandForm* form = visibleForm();
	QVERIFY2(form != nullptr, "Save to Library... opened no form");
	QJsonObject args; QString error; QVERIFY2(form->collect(&args, &error), qPrintable(error));
	QCOMPARE(args.value(QStringLiteral("name")).toString(), QStringLiteral("Seed Intro kick.wav"));
	clickRun(form);
	const QString saved = QDir(ConfigManager::inst()->userSamplesDir()).filePath(QStringLiteral("Clips/Seed Intro kick.wav"));
	QVERIFY2(QFileInfo::exists(saved), qPrintable(saved));
	QVERIFY2(!QFileInfo::exists(saved + QStringLiteral(".wav")), "the .wav extension was doubled");
	QVERIFY(run(QStringLiteral("control.undo")).ok); QVERIFY(!QFileInfo::exists(saved));
	const QString upper = run(QStringLiteral("browser.save_clip"), {{QStringLiteral("track"), 0}, {QStringLiteral("scene"), 0},
		{QStringLiteral("name"), QStringLiteral("Upper.WAV")}}).result.value(QStringLiteral("path")).toString();
	QCOMPARE(QFileInfo(upper).fileName(), QStringLiteral("Upper.WAV")); QVERIFY(run(QStringLiteral("control.undo")).ok);
}

void SessionLibrarySaveTest::theDefaultFolderSitsInsideTheSamplesDirectory()
{
	const QString samples = ConfigManager::inst()->userSamplesDir();
	QVERIFY2(samples.endsWith(QLatin1Char('/')), qPrintable(samples));  // the separator the default leans on
	setSource(0, 0, m_tone);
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
