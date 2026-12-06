/*
 * ExportProjectDialogReportTest.cpp - the export dialog's loudness report stays on screen (gui-1129)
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
 * License along with this program (see COPYING);
 * if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 */

/*! gui-1129: a finished render's EBU R128 report used to be shown on a word-wrapped label and
 *  then sized with a bare adjustSize(), so the dialog grew to the label's whole height - on a
 *  1600x1000 screen the report ran past the lower edge and the dialog's own buttons went with
 *  it (its Close button was clipped; Escape was the only way out).
 *
 *  The regression drives the REAL path the sweep used: the export dialog placed at the screen's
 *  lower edge (where the sweep found it), the report checkbox on (its default), Start clicked, the
 *  render runs and finishes, the dialog stays open showing the report. It then asks the four
 *  questions the finding answers "no" to:
 *
 *   1. the dialog is no taller than the screen's available geometry;
 *   2. its frame is still on the screen after it grew from the lower edge (gui-1129 round 2);
 *   3. its buttons are inside the dialog (the Close button, which replaced Cancel);
 *   4. the whole report is reachable - it scrolls in a bounded area, or it fits outright.
 *
 *  No timing seam: the test waits for the dialog's own title, which the production code sets when
 *  the render finished (QTRY_VERIFY is condition polling, not a sleep), and the report's sidecar
 *  file on disk proves a report was really produced rather than an empty dialog being measured.
 *
 *  ZENE_EXPORT_REPORT_PROOF_PNG=<path> also writes a PNG of the dialog as it ended, for evidence.
 */

#include <QtTest>

#include <QCheckBox>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QTemporaryDir>

#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "ExportProjectDialog.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! A destination deep enough and long enough that the report's "file:" and "Written to" lines
//! wrap several times at the dialog's width - the sweep's report was not a short one either.
const QString kSubDir = QStringLiteral("2026-album-mastering/session-eleven/final mix master 24 bit 48 kHz");

QString dialogTitleWhenFinished() { return QStringLiteral("Export finished - EBU R128 loudness report"); }

//! The button the dialog grew for the report (it replaces Cancel's label with Close).
QPushButton* closeButton(QWidget& dialog)
{
	for (QPushButton* candidate : dialog.findChildren<QPushButton*>())
	{
		if (candidate->text() == QStringLiteral("Close")) { return candidate; }
	}
	return nullptr;
}

//! The label the finished report is shown on, found by its text (the dialog had no name for it
//! when the bug was filed, so the test must not need one).
QLabel* reportLabel(QWidget& dialog)
{
	for (QLabel* candidate : dialog.findChildren<QLabel*>())
	{
		if (candidate->text().startsWith(QStringLiteral("Zene Studio loudness report"))) { return candidate; }
	}
	return nullptr;
}

//! The scroll area the report sits in, or nullptr when the label is a direct layout child.
QScrollArea* reportArea(QWidget& dialog, QLabel* report)
{
	for (QScrollArea* candidate : dialog.findChildren<QScrollArea*>())
	{
		if (candidate->widget() == report) { return candidate; }
	}
	return nullptr;
}

QString sizes(const ExportProjectDialog& dialog)
{
	return QStringLiteral("dialog %1x%2, sizeHint %3x%4, minimumSizeHint %5x%6")
		.arg(dialog.width())
		.arg(dialog.height())
		.arg(dialog.sizeHint().width())
		.arg(dialog.sizeHint().height())
		.arg(dialog.minimumSizeHint().width())
		.arg(dialog.minimumSizeHint().height());
}

} // namespace

class ExportProjectDialogReportTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
		QVERIFY(m_world.isValid());
		ConfigManager::inst()->setWorkingDir(m_world.path());

		// Something to render: one instrument track with one clip of one long note, so the
		// render writes audio and the report measures it (the preset test's own project shape).
		const ControlResult track = ControlRegistry::instance()->invoke(QStringLiteral("track.add"),
			{{QStringLiteral("type"), QStringLiteral("instrument")}, {QStringLiteral("name"), QStringLiteral("Report")}});
		QVERIFY2(track.ok, qPrintable(track.errorMessage));
		const QString trackId = track.result.value(QStringLiteral("track")).toString();
		const ControlResult clip = ControlRegistry::instance()->invoke(QStringLiteral("clip.add"),
			{{QStringLiteral("track"), trackId}, {QStringLiteral("position"), 0}, {QStringLiteral("length"), 768}});
		QVERIFY2(clip.ok, qPrintable(clip.errorMessage));
		const ControlResult note = ControlRegistry::instance()->invoke(QStringLiteral("note.add"),
			{{QStringLiteral("clip"), clip.result.value(QStringLiteral("clip")).toString()},
				{QStringLiteral("key"), 60}, {QStringLiteral("position"), 0},
				{QStringLiteral("length"), 384}, {QStringLiteral("velocity"), 100}});
		QVERIFY2(note.ok, qPrintable(note.errorMessage));
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! The regression: after the render the dialog must fit the screen, stay on it even when the
	//! render began with it at the lower edge, keep its buttons inside itself, and keep the whole
	//! report reachable.
	void aFinishedReportKeepsTheDialogOnScreen()
	{
		const QString directory = m_world.path() + QLatin1Char('/') + kSubDir;
		QVERIFY2(QDir().mkpath(directory), qPrintable(directory));
		const QString path = directory + QStringLiteral("/master.wav");

		ExportProjectDialog dialog(path, ExportProjectDialog::Mode::ExportProject);
		QScreen* screen = dialog.screen();
		QVERIFY2(screen != nullptr, "the dialog is on no screen, so its room cannot be measured");
		const QRect room = screen->availableGeometry();
		dialog.show();
		QVERIFY(QTest::qWaitForWindowExposed(&dialog));
		const QSize beforeReport = dialog.size();
		const QSize beforeMinimum = dialog.minimumSizeHint();
		dialog.move(room.left(), room.bottom() - dialog.height());

		QCheckBox* reportBox = dialog.findChild<QCheckBox*>(QStringLiteral("exportLoudnessReport"));
		QVERIFY2(reportBox != nullptr, "the dialog no longer offers the loudness report");
		QVERIFY2(reportBox->isChecked(), "the report is no longer offered on, which is the sweep's case");

		QPushButton* start = nullptr;
		for (QPushButton* candidate : dialog.findChildren<QPushButton*>())
		{
			if (candidate->text() == QStringLiteral("Start")) { start = candidate; }
		}
		QVERIFY2(start != nullptr, "the dialog has no Start button");
		start->click();

		// The production code titles the dialog when the render finished and the report is shown.
		QTRY_VERIFY_WITH_TIMEOUT(dialog.windowTitle() == dialogTitleWhenFinished(), 300000);
		QVERIFY2(dialog.isVisible(), "the dialog closed itself instead of showing the report");
		QLabel* report = reportLabel(dialog);
		QVERIFY2(report != nullptr, "the finished render's report is not shown");
		QVERIFY2(QFile::exists(path + QStringLiteral(".loudness.txt")),
			"no report was written beside the render, so nothing was measured");

		qInfo("screen %dx%d, before report %dx%d (minimum %d), after %s", room.width(), room.height(),
			beforeReport.width(), beforeReport.height(), beforeMinimum.height(), qPrintable(sizes(dialog)));

		// 1. The report does not make the dialog unable to fit. The bound is the room the screen has,
		//    unless the dialog's own content already needed more than that before the report (the
		//    offscreen screen is 800x800 here, a real 1366x768 laptop and hosted CI's 800x600 differ):
		//    a screen that held the dialog before must still hold it after, and no report may raise
		//    the dialog's minimum past that.
		const int fitHeight = qMax(room.height(), beforeMinimum.height());
		const int fitWidth = qMax(room.width(), beforeReport.width());
		QVERIFY2(dialog.minimumSizeHint().height() <= fitHeight,
			qPrintable(QStringLiteral("the report raised the dialog's minimum height to %1 px, past "
						  "the %2 px it may take (%3)")
					.arg(dialog.minimumSizeHint().height())
					.arg(fitHeight)
					.arg(sizes(dialog))));
		QVERIFY2(dialog.height() <= fitHeight,
			qPrintable(QStringLiteral("the report made the dialog %1 px tall, past the %2 px it may "
						  "take (%3)")
					.arg(dialog.height())
					.arg(fitHeight)
					.arg(sizes(dialog))));
		QVERIFY2(dialog.width() <= fitWidth,
			qPrintable(QStringLiteral("the report made the dialog %1 px wide, past the %2 px it may "
						  "take (%3)")
					.arg(dialog.width())
					.arg(fitWidth)
					.arg(sizes(dialog))));

		// 2. A dialog the render began with at the screen's lower edge keeps its FRAME on the screen:
		//    growing it downwards used to leave its new lower part - the buttons - past the edge even
		//    though its size was capped (gui-1129, round 2).
		QVERIFY2(room.contains(dialog.frameGeometry()),
			qPrintable(QStringLiteral("the dialog's frame %1,%2 %3x%4 exceeds the %5x%6 screen")
				.arg(dialog.frameGeometry().x())
				.arg(dialog.frameGeometry().y())
				.arg(dialog.frameGeometry().width())
				.arg(dialog.frameGeometry().height())
				.arg(room.width())
				.arg(room.height())));

		// 3. Its buttons are in reach: the Close button in the dialog, inside the dialog's rect.
		QPushButton* close = closeButton(dialog);
		QVERIFY2(close != nullptr, "the report left no Close button");
		QVERIFY2(close->isVisible(), "the Close button is not shown");
		QVERIFY2(dialog.rect().contains(close->geometry()),
			qPrintable(QStringLiteral("the Close button at %1,%2 %3x%4 is outside the dialog %5x%6")
					.arg(close->geometry().x())
					.arg(close->geometry().y())
					.arg(close->geometry().width())
					.arg(close->geometry().height())
					.arg(dialog.width())
					.arg(dialog.height())));

		// 4. The whole report is reachable: scrolling reaches its last line, or it fits outright.
		const QRect dialogRect = dialog.rect();
		const bool inside = dialogRect.contains(report->geometry());
		QScrollArea* area = reportArea(dialog, report);
		QVERIFY2(area != nullptr || inside,
			"the report is neither scrollable nor inside the dialog, so part of it cannot be read");
		if (area != nullptr)
		{
			QVERIFY2(area->verticalScrollBar()->maximum() + area->viewport()->height()
					>= report->height(),
				qPrintable(QStringLiteral("the report area cannot scroll to the report's last line: "
							  "scroll range %1, viewport %2, report %3")
						.arg(area->verticalScrollBar()->maximum())
						.arg(area->viewport()->height())
						.arg(report->height())));
		}

		if (qEnvironmentVariableIsSet("ZENE_EXPORT_REPORT_PROOF_PNG"))
		{
			const QString shot = qEnvironmentVariable("ZENE_EXPORT_REPORT_PROOF_PNG");
			QVERIFY2(dialog.grab().save(shot, "PNG"), qPrintable(shot));
		}
	}

private:
	QTemporaryDir m_world;
};

QTEST_MAIN(ExportProjectDialogReportTest)
#include "ExportProjectDialogReportTest.moc"
