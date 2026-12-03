/*
 * TrackRenderMenuTest.cpp - the track menu's Freeze / Bounce items and the File menu's DAWproject items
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

/*! What the menus offer, and that each item names its command: an instrument or sample track gets
 *  Freeze track, Freeze several tracks... and Bounce in place (freeze.track / freeze.tracks / bounce.in_place), an automation track gets
 *  neither, and File gets Import / Export DAWproject... Triggering Bounce in place on a track with
 *  nothing to render comes back refused, typed, without a dialog or a crash in an unattended run -
 *  the renders themselves are proved by the freeze and bounce command suites. */

#include <QtTest>

#include <QJsonArray>
#include <QJsonObject>

#include <QApplication>
#include <QFileInfo>
#include <QMenu>
#include <QMessageBox>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTimer>

#include "ControlRegistry.h"
#include "Engine.h"
#include "Song.h"
#include "Track.h"
#include "TrackRenderMenu.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

QStringList commandsIn(QMenu& menu)
{
	QStringList commands;
	for (QAction* action : menu.actions()) { commands << action->data().toString(); }
	return commands;
}

//! The File action whose command id is @a command, or nullptr.
QAction* fileAction(QMenu& menu, const QString& command)
{
	for (QAction* action : menu.actions())
	{
		if (action->data().toString() == command) { return action; }
	}
	return nullptr;
}

//! What a modal dialog showed while the action ran.
struct SeenDialog
{
	bool seen = false;
	QString title;
	QString text;
};

//! Runs inside the dialog's own event loop (queued before the action is triggered, so no wall clock is
//! involved): records the modal QMessageBox, saves its picture when @a pngPath is set, and closes it.
void captureModalDialog(SeenDialog* into, const QString& pngPath)
{
	auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
	if (box == nullptr) { return; }
	into->seen = true;
	into->title = box->windowTitle();
	into->text = box->text();
	if (!pngPath.isEmpty()) { box->grab().save(pngPath); }
	box->accept();
}

//! Triggers @a action and returns the modal dialog it opened (seen == false when it opened none).
SeenDialog triggerAndCapture(QAction* action, const QString& pngPath)
{
	SeenDialog dialog;
	QTimer::singleShot(0, [&dialog, pngPath] { captureModalDialog(&dialog, pngPath); });
	action->trigger();
	QCoreApplication::processEvents();  // an action that opened nothing still drains the queued capture
	return dialog;
}

//! A song with one sample clip, which the DAWproject writer cannot carry.
void addSampleClip()
{
	Track* sample = Track::create(Track::Type::Sample, Engine::getSong());
	sample->createClip(TimePos(0));
}

} // namespace

class TrackRenderMenuTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void theMenusOfferTheRightItems()
	{
		Track* sample = Track::create(Track::Type::Sample, Engine::getSong());
		QMenu forSample;
		addTrackRenderActions(&forSample, sample);
		// Q050-327: an unfrozen track also offers the batch freeze (freeze.tracks, BatchFreezeTest drives it).
		QCOMPARE(commandsIn(forSample), (QStringList{QStringLiteral("freeze.track"), QStringLiteral("freeze.tracks"),
			QStringLiteral("bounce.in_place")}));

		Track* automation = Track::create(Track::Type::Automation, Engine::getSong());
		QMenu forAutomation;
		addTrackRenderActions(&forAutomation, automation);
		QVERIFY(forAutomation.actions().isEmpty());

		QMenu file;
		addDawProjectActions(&file);
		QCOMPARE(commandsIn(file), (QStringList{QStringLiteral("dawproject.import"), QStringLiteral("dawproject.export")}));
		// Q050-001: DEFLATE is read now, so the tooltip no longer discloses a limit; it says what is shown instead.
		const QString tip = file.actions().first()->toolTip();
		QVERIFY(tip.contains(QStringLiteral("DEFLATE")));
		QVERIFY(!tip.contains(QStringLiteral("not supported")));
		QVERIFY(tip.contains(QStringLiteral("report")));

		// The report the action shows after an import that proceeded: nothing for a clean container, one line each otherwise.
		QVERIFY(dawProjectImportNotice(QJsonObject{{QStringLiteral("deviations"), QJsonArray()}}).isEmpty());
		const QString notice = dawProjectImportNotice(QJsonObject{{QStringLiteral("deviations"), QJsonArray{
			QJsonObject{{QStringLiteral("detail"), QStringLiteral("entry 'a.wav' fails its own CRC")}},
			QJsonObject{{QStringLiteral("detail"), QStringLiteral("entry 'b.wav' is ENCRYPTED")}}}}});
		QVERIFY(notice.contains(QStringLiteral("a.wav")));
		QVERIFY(notice.contains(QStringLiteral("b.wav")));
		QCOMPARE(notice.count(QLatin1Char('\n')), 2);

		forSample.actions().at(2)->trigger();  // an empty track: refused, logged, no dialog
	}

	//! gui-1203 B17: the export reply says an audio clip was left out; the menu must turn that into text.
	void exportNoticeNamesTheAudioClipsTheFileOmits()
	{
		QVERIFY(dawProjectExportNotice(QJsonObject{{QStringLiteral("loss"), QJsonObject{
			{QStringLiteral("audio_clips_skipped"), 0}, {QStringLiteral("automation_clips_skipped"), 0}}}}).isEmpty());

		Track* sample = Track::create(Track::Type::Sample, Engine::getSong());
		QVERIFY(sample->createClip(TimePos(0)) != nullptr);
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const ControlResult exported = ControlRegistry::instance()->invoke(QStringLiteral("dawproject.export"),
			{{QStringLiteral("path"), dir.filePath(QStringLiteral("a.dawproject"))}});
		QVERIFY2(exported.ok, qPrintable(exported.errorMessage));
		QVERIFY(exported.result.value(QStringLiteral("loss")).toObject()
			.value(QStringLiteral("audio_clips_skipped")).toInt() >= 1);

		const QString notice = dawProjectExportNotice(exported.result);
		QVERIFY2(notice.contains(QStringLiteral("audio clip")), qPrintable(notice));
	}

	//! gui-1203 B17, the menu path: File > Export DAWproject on a project with an audio clip opens a warning
	//! that names it. Set ZENE_DAWPROJECT_NOTICE_PNG to a file path to keep the dialog's picture.
	void exportMenuShowsTheLossDialog()
	{
		addSampleClip();
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString target = dir.filePath(QStringLiteral("menu.dawproject"));
		DawProjectMenuHooks hooks;
		hooks.chooseFile = [target](const QString&) { return target; };
		hooks.forceDialogs = true;
		setDawProjectMenuHooks(hooks);
		QMenu file;
		addDawProjectActions(&file);

		const SeenDialog dialog = triggerAndCapture(fileAction(file, QStringLiteral("dawproject.export")),
			qEnvironmentVariable("ZENE_DAWPROJECT_NOTICE_PNG"));
		QVERIFY2(QFileInfo::exists(target), "the menu action did not export");
		QVERIFY2(dialog.seen, "the export dropped the file's losses without a warning");
		QCOMPARE(dialog.title, QMenu::tr("Export DAWproject"));
		QVERIFY2(dialog.text.contains(QStringLiteral("audio clip")), qPrintable(dialog.text));
		setDawProjectMenuHooks({});
	}

	//! The same action in an unattended run (no dialog can be answered) logs the notice instead.
	void exportMenuLogsTheLossWhenUnattended()
	{
		addSampleClip();
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString target = dir.filePath(QStringLiteral("logged.dawproject"));
		DawProjectMenuHooks hooks;
		hooks.chooseFile = [target](const QString&) { return target; };
		setDawProjectMenuHooks(hooks);
		QMenu file;
		addDawProjectActions(&file);

		QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("^dawproject\\.export: .*audio clip"),
			QRegularExpression::DotMatchesEverythingOption));
		fileAction(file, QStringLiteral("dawproject.export"))->trigger();
		setDawProjectMenuHooks({});
	}
};

QTEST_MAIN(TrackRenderMenuTest)
#include "TrackRenderMenuTest.moc"
