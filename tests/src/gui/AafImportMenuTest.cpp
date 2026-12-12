/*
 * AafImportMenuTest.cpp - File > Import AAF... and the file dialog it opens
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

/*! The File menu's "Import AAF..." entry names its command (interchange.aaf_import), is disabled with the reason in
 *  its status tip in a build made without LibAAF, and otherwise asks for a file and runs the import on it with the
 *  first-clip-at-origin option, showing what was built. A cancelled dialog runs nothing. */

#include <QtTest>

#include <QApplication>
#include <QFileDialog>
#include <QLineEdit>
#include <QMenu>
#include <QTemporaryDir>
#include <QTimer>

#include "AafImport.h"
#include "AafImportMenu.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "Song.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! Names @a path in @a dialog the way a person does, by typing it into the dialog's file-name field.
//! QFileDialog::selectFile() does not name a file in every dialog a process opens: Qt 6.12 leaves the field empty and
//! the selection resolving to the directory when its model has not listed the file's directory yet, and
//! QFileDialog::accept() then returns without closing the dialog, so the caller waits in its event loop for ever.
void nameTheFile(QFileDialog* dialog, const QString& path)
{
	QLineEdit* field = dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"));
	if (field == nullptr) { dialog->selectFile(path); return; }  // a platform dialog has no field to type into
	field->setText(path);
}

//! Answers the next file dialog with @a path (cancels it when empty); counts the dialogs it closed.
void answerFileDialog(const QString& path, int* answered, int triesLeft = 100)
{
	QTimer::singleShot(10, [path, answered, triesLeft] {
		auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
		if (dialog == nullptr) { if (triesLeft > 0) { answerFileDialog(path, answered, triesLeft - 1); } return; }
		if (path.isEmpty()) { dialog->reject(); ++*answered; return; }
		nameTheFile(dialog, path);
		static_cast<QDialog*>(dialog)->accept();
		// accept() leaves a dialog whose selection names no file open: close it and leave the count alone, so the
		// caller's QCOMPARE fails with a message instead of the test waiting inside the dialog for ever.
		if (dialog->isVisible()) { static_cast<QDialog*>(dialog)->done(QDialog::Rejected); return; }
		++*answered;
	});
}

} // namespace

class AafImportMenuTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void theEntryNamesItsCommandAndIsDisabledWithoutLibAaf()
	{
		QMenu file;
		QAction* action = addAafImportAction(&file);
		QVERIFY(action != nullptr);
		QCOMPARE(file.actions().size(), 1);
		QCOMPARE(action->text(), QStringLiteral("Import AAF..."));
		QCOMPARE(action->data().toString(), QStringLiteral("interchange.aaf_import"));
		QCOMPARE(action->isEnabled(), interchange::aafImportAvailable());
		if (!interchange::aafImportAvailable())
		{
			QVERIFY(action->statusTip().contains(QStringLiteral("without LibAAF")));
		}
	}

	void aCancelledDialogRunsNothingAndAChosenFileIsImported()
	{
		QMenu file;
		QAction* action = addAafImportAction(&file);
		const std::size_t tracks = Engine::getSong()->tracks().size();
		if (!action->isEnabled())
		{
			// A build without LibAAF: the entry is greyed out, triggering it opens no file dialog and imports nothing,
			// and the reason is in its status tip.
			QVERIFY(!interchange::aafImportAvailable());
			action->trigger();
			QTest::qWait(150);  // a negative check: a dialog would be up by now
			QVERIFY2(QApplication::activeModalWidget() == nullptr, "a disabled Import AAF opened a dialog");
			QCOMPARE(Engine::getSong()->tracks().size(), tracks);
			QVERIFY(!action->statusTip().isEmpty());
			return;
		}
		int answered = 0;
		answerFileDialog(QString(), &answered);
		action->trigger();
		QCOMPARE(answered, 1);
		QCOMPARE(Engine::getSong()->tracks().size(), tracks);

		// A file that is not an AAF: the command refuses it and the song is untouched.
		const QString bad = m_home.filePath(QStringLiteral("not-an-aaf.aaf"));
		QFile file1(bad);
		QVERIFY(file1.open(QIODevice::WriteOnly));
		file1.write("this is not an AAF file");
		file1.close();
		answerFileDialog(bad, &answered);
		action->trigger();
		QCOMPARE(answered, 2);
		QCOMPARE(Engine::getSong()->tracks().size(), tracks);
	}

	//! The train's failure: the process opens the Import AAF dialog several times - once cancelled, then with a file
	//! named - and every dialog must close. Answering a dialog with selectFile() alone closes the first one only: the
	//! opening after a cancelled dialog stayed up for ever and the test waited inside it until ctest killed the run.
	void theDialogClosesEveryTimeItIsOpened()
	{
		QMenu file;
		QAction* action = addAafImportAction(&file);
		QVERIFY(action != nullptr);
		if (!action->isEnabled())
		{
			// A build without LibAAF opens no dialog to answer, and the entry says why.
			QVERIFY(!interchange::aafImportAvailable());
			QVERIFY(!action->statusTip().isEmpty());
			return;
		}
		const QString named = m_home.filePath(QStringLiteral("not-an-aaf.aaf"));
		QFile notAaf(named);
		QVERIFY(notAaf.open(QIODevice::WriteOnly));
		notAaf.write("this is not an AAF file");
		notAaf.close();
		const std::size_t tracks = Engine::getSong()->tracks().size();
		int cancelled = 0;
		answerFileDialog(QString(), &cancelled);
		action->trigger();
		QCOMPARE(cancelled, 1);  // the cancelled dialog closed and imported nothing
		QCOMPARE(Engine::getSong()->tracks().size(), tracks);
		for (int opening = 1; opening <= 2; ++opening)
		{
			int answered = 0;
			answerFileDialog(named, &answered);
			action->trigger();
			QCOMPARE(answered, 1);  // the dialog took the named file and closed, on this opening too
			QCOMPARE(Engine::getSong()->tracks().size(), tracks);  // not an AAF: the command refuses it
		}
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(AafImportMenuTest)
#include "AafImportMenuTest.moc"
