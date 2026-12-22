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
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextDocument>
#include <QTimer>
#include <QWidget>

#include <vector>

#include "ControlRegistry.h"
#include "DawProjectInterchange.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "Song.h"
#include "Track.h"
#include "TrackRenderMenu.h"
#include "UnattendedRun.h"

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

//! A document the importer reads as one instrument track (docs/DAWPROJECT-INTERCHANGE.md section 2).
QByteArray oneTrackDocument()
{
	return QByteArray("<Project version=\"1.0\">"
		"<Application name=\"Probe\" version=\"1\"/>"
		"<Transport><Tempo value=\"140\"/><TimeSignature numerator=\"4\" denominator=\"4\"/></Transport>"
		"<Structure>"
		"<Track contentType=\"notes\" id=\"track0\" name=\"Bass\">"
		"<Channel id=\"strip1\" name=\"Bass\"/></Track>"
		"</Structure>"
		"</Project>");
}

//! A document cut short, so the import is refused and the refusal has to be said.
QByteArray damagedDocument() { return oneTrackDocument().left(oneTrackDocument().size() / 2); }

//! The bytes of a stored audio entry: distinct per name, so each one can be damaged on its own.
QByteArray bodyOf(const QString& name) { return QByteArray("RIFF") + name.toUtf8(); }

//! Damages the STORED body of one entry, so its CRC no longer matches its bytes.
bool damageStoredEntry(const QString& path, const QByteArray& body)
{
	QFile file(path);
	if (!file.open(QIODevice::ReadWrite)) { return false; }
	QByteArray bytes = file.readAll();
	const int at = static_cast<int>(bytes.indexOf(body));
	if (at < 0) { return false; }
	bytes[at] = static_cast<char>(bytes.at(at) ^ 0xFF);
	return file.seek(0) && file.write(bytes) == bytes.size();
}

//! A container whose project.xml is @a projectXml, plus one damaged audio entry per name in @a damaged.
bool writeContainer(const QString& path, const QByteArray& projectXml, const QStringList& damaged)
{
	std::vector<interchange::DawProjectEntry> entries{
		{QStringLiteral("project.xml"), projectXml},
		{QStringLiteral("metadata.xml"), QByteArray("<MetaData><Title>Probe</Title></MetaData>")}};
	for (const QString& name : damaged) { entries.push_back({name, bodyOf(name)}); }
	QString error;
	if (!interchange::dawProjectZipWrite(path, entries, &error))
	{
		qWarning("the fixture could not be written: %s", qPrintable(error));
		return false;
	}
	for (const QString& name : damaged)
	{
		if (!damageStoredEntry(path, bodyOf(name))) { return false; }
	}
	return true;
}

//! The visible window named @a name among the application's top-level widgets, or null.
QWidget* topLevelNamed(const QString& name)
{
	for (QWidget* widget : QApplication::topLevelWidgets())
	{
		if (widget->objectName() == name && widget->isVisible()) { return widget; }
	}
	return nullptr;
}

//! The report window's text area, or null when no report is up.
QPlainTextEdit* reportLines()
{
	QWidget* report = topLevelNamed(QStringLiteral("dawProjectReport"));
	return report == nullptr ? nullptr : report->findChild<QPlainTextEdit*>(QStringLiteral("dawProjectDeviations"));
}

//! One line of the report's text area, by index.
QString reportLine(QPlainTextEdit* lines, int index)
{
	return lines->document()->findBlockByNumber(index).text();
}

//! The heading sentence above the report's lines.
QString reportHeading(QWidget* report)
{
	auto* heading = report->findChild<QLabel*>(QStringLiteral("dawProjectReportHeading"));
	return heading == nullptr ? QString() : heading->text();
}

//! Closes a report window and lets WA_DeleteOnClose destroy it, so the next case starts clean.
void closeReport(QWidget* report)
{
	report->close();
	QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

//! The title of a visible modal message box, or an empty string - an agent run cannot answer one.
QString visibleModalTitle()
{
	for (QWidget* widget : QApplication::topLevelWidgets())
	{
		auto* box = qobject_cast<QMessageBox*>(widget);
		if (box != nullptr && box->isVisible() && box->windowModality() != Qt::NonModal) { return box->windowTitle(); }
	}
	return QString();
}

//! Renders @a widget to ZENE_GUI_SHOT_DIR/@a name when the run names a directory (offscreen has no screen).
void saveShot(const QString& name, QWidget* widget)
{
	const QString directory = qEnvironmentVariable("ZENE_GUI_SHOT_DIR");
	if (directory.isEmpty()) { return; }
	QDir().mkpath(directory);
	QApplication::processEvents();  // lay the widget out before it is rendered
	widget->grab().save(QDir(directory).filePath(name), "PNG");
}

//! Clicks File > Import DAWproject... with the file dialog answered by @a path (the existing hook).
void importThroughTheFileMenu(const QString& path)
{
	DawProjectMenuHooks hooks;
	hooks.chooseFile = [path](const QString&) { return path; };
	setDawProjectMenuHooks(hooks);
	QMenu file;
	addDawProjectActions(&file);
	QAction* import = fileAction(file, QStringLiteral("dawproject.import"));
	QVERIFY(import != nullptr);
	import->trigger();
	setDawProjectMenuHooks({});
}

} // namespace

class TrackRenderMenuTest : public QObject
{
	Q_OBJECT

private:
	QTemporaryDir m_home;
	bool m_wasAgentInstance = false;

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr && getGUI()->mainWindow() != nullptr);
		ControlRegistry::setReady(true);
		// The sweep's instance: --control-socket makes it unattended, which is what the import tests are about.
		m_wasAgentInstance = isAgentInstance();
		setAgentInstance(true);
	}

	void cleanupTestCase()
	{
		setAgentInstance(m_wasAgentInstance);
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

	//! gui-1201: a clean container reports nothing - no report window and no modal box to miss.
	void aCleanImportOpensNoReport()
	{
		getGUI()->mainWindow()->show();
		const QString path = m_home.filePath(QStringLiteral("clean.dawproject"));
		QVERIFY(writeContainer(path, oneTrackDocument(), QStringList()));

		importThroughTheFileMenu(path);

		QVERIFY2(topLevelNamed(QStringLiteral("dawProjectReport")) == nullptr, "a clean import opened a report");
		QVERIFY2(visibleModalTitle().isEmpty(), qPrintable(visibleModalTitle()));
	}

	//! gui-1201: in an agent instance the deviation list is not left to the log - every deviation is said
	//! on its own line in a NON-MODAL report window (a modal box there is a click that never comes).
	void anUnattendedImportListsEveryDeviationInAReport()
	{
		getGUI()->mainWindow()->show();
		const QString longName = QStringLiteral("audio/") + QString(160, QLatin1Char('k')) + QStringLiteral(".wav");
		const QString path = m_home.filePath(QStringLiteral("report.dawproject"));
		QVERIFY(writeContainer(path, oneTrackDocument(),
			{QStringLiteral("audio/kick.wav"), QStringLiteral("audio/snare.wav"), longName}));

		importThroughTheFileMenu(path);

		QWidget* report = topLevelNamed(QStringLiteral("dawProjectReport"));
		QVERIFY2(report != nullptr, "three deviations were said in no window");
		QCOMPARE(report->windowModality(), Qt::NonModal);
		QVERIFY2(visibleModalTitle().isEmpty(), qPrintable(visibleModalTitle()));
		QPlainTextEdit* lines = reportLines();
		QVERIFY(lines != nullptr);
		QCOMPARE(lines->blockCount(), 3);  // one deviation per line, not one flattened row
		QVERIFY2(reportLine(lines, 0).contains(QStringLiteral("audio/kick.wav")), qPrintable(lines->toPlainText()));
		QVERIFY2(reportLine(lines, 1).contains(QStringLiteral("audio/snare.wav")), qPrintable(lines->toPlainText()));
		QVERIFY2(reportLine(lines, 2).contains(longName), qPrintable(lines->toPlainText()));
		QCOMPARE(lines->lineWrapMode(), QPlainTextEdit::WidgetWidth);  // wrapped, never cut
		QCOMPARE(lines->horizontalScrollBar()->maximum(), 0);
		saveShot(QStringLiteral("gui-1201-deviation-report.png"), report);
		closeReport(report);
	}

	//! gui-1201: a file with a damaged project.xml is refused, and the refusal is said in the report window.
	void aRefusedImportSaysWhyOnScreen()
	{
		getGUI()->mainWindow()->show();
		const QString path = m_home.filePath(QStringLiteral("refused.dawproject"));
		QVERIFY(writeContainer(path, damagedDocument(), QStringList()));
		const int tracksBefore = Engine::getSong()->tracks().size();

		importThroughTheFileMenu(path);

		QWidget* report = topLevelNamed(QStringLiteral("dawProjectReport"));
		QVERIFY2(report != nullptr, "a refusal was said in no window");
		QCOMPARE(report->windowModality(), Qt::NonModal);
		QVERIFY2(visibleModalTitle().isEmpty(), qPrintable(visibleModalTitle()));
		QCOMPARE(reportHeading(report), QStringLiteral("The file could not be imported:"));
		QPlainTextEdit* lines = reportLines();
		QVERIFY(lines != nullptr);
		QVERIFY2(lines->toPlainText().contains(QStringLiteral("could not be parsed")), qPrintable(lines->toPlainText()));
		QCOMPARE(Engine::getSong()->tracks().size(), tracksBefore);  // a refusal writes nothing
		saveShot(QStringLiteral("gui-1201-refusal-report.png"), report);
		closeReport(report);
	}

	//! gui-1201: a refusal with several problems lists each on its own line, the long one wrapped.
	void aRefusalWithManyProblemsListsEachOnItsOwnLine()
	{
		getGUI()->mainWindow()->show();
		const QString longName = QStringLiteral("audio/") + QString(160, QLatin1Char('m')) + QStringLiteral(".wav");
		const QString path = m_home.filePath(QStringLiteral("refused-many.dawproject"));
		QVERIFY(writeContainer(path, damagedDocument(),
			{QStringLiteral("audio/kick.wav"), QStringLiteral("audio/snare.wav"), longName}));

		importThroughTheFileMenu(path);

		QWidget* report = topLevelNamed(QStringLiteral("dawProjectReport"));
		QVERIFY2(report != nullptr, "a refusal with three problems was said in no window");
		QPlainTextEdit* lines = reportLines();
		QVERIFY(lines != nullptr);
		const QString text = lines->toPlainText();
		QCOMPARE(lines->blockCount(), 4);  // the reader's sentence, then one block per deviation
		QVERIFY2(reportLine(lines, 0).contains(QStringLiteral("could not be parsed")), qPrintable(text));
		QVERIFY2(reportLine(lines, 1).contains(QStringLiteral("audio/kick.wav")), qPrintable(text));
		QVERIFY2(reportLine(lines, 2).contains(QStringLiteral("audio/snare.wav")), qPrintable(text));
		QVERIFY2(reportLine(lines, 3).contains(longName), qPrintable(text));
		closeReport(report);
	}

	//! The attended path is unchanged: with dialogs forced (a person at the screen) the deviation list is
	//! the existing modal warning and no report window opens.
	void anAttendedImportKeepsItsModalWarning()
	{
		getGUI()->mainWindow()->show();
		const QString path = m_home.filePath(QStringLiteral("attended.dawproject"));
		QVERIFY(writeContainer(path, oneTrackDocument(), {QStringLiteral("audio/tom.wav")}));
		DawProjectMenuHooks hooks;
		hooks.chooseFile = [path](const QString&) { return path; };
		hooks.forceDialogs = true;
		setDawProjectMenuHooks(hooks);
		QMenu file;
		addDawProjectActions(&file);

		const SeenDialog dialog = triggerAndCapture(fileAction(file, QStringLiteral("dawproject.import")), QString());
		setDawProjectMenuHooks({});

		QVERIFY2(dialog.seen, "the attended import dropped its deviation warning");
		QVERIFY2(dialog.text.contains(QStringLiteral("audio/tom.wav")), qPrintable(dialog.text));
		QVERIFY(topLevelNamed(QStringLiteral("dawProjectReport")) == nullptr);
	}
};

QTEST_MAIN(TrackRenderMenuTest)
#include "TrackRenderMenuTest.moc"
