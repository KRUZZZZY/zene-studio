/*
 * NoteEditorAccessibleSchemaTest.cpp - gui-1204: the note editor's accessible state satisfies
 *                                      window.note_editor_set's own result schema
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

/*! Cluster gui-1204-session-b-piano-roll-alt-arrow-navigatio-3121c182d6f2, from the T03 sweep:
 *  in accessible mode the note editor's rows are 52 px, and `window.note_editor_set` declared a
 *  result schema that capped `row_height` at 40. Every reply was therefore refused -
 *  "result.row_height: 52 is above the maximum 40" - whenever ZENE_CONTROL_CHECK_RESULTS was on,
 *  and the interface showed that internal schema error as a toast when the Inspector's "Edit notes"
 *  opened the editor.
 *
 *  This is the same real GuiApplication the product starts, in accessible mode: it selects a MIDI
 *  clip, CLICKS the Inspector's own "Edit notes" button, and holds the reply the click produced to
 *  the resultSchema the command declares - the check ControlSchema.cpp's finishResult runs on every
 *  reply. The row height is the grid's, so the schema must accept every value NoteGrid can report.
 *  The capture is rendered by the product's own `window.screenshot` command into
 *  $QWEN_CAPTURE_DIR/note-editor-accessible-rows.png (the throwaway home when that is unset).
 *
 *  Accessible mode is read once at startup, so this executable configures it before GuiApplication
 *  is made and its slot runs in it (the shape TouchLayoutTest uses for the touch layout). */

#include <QtTest>

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonObject>
#include <QPushButton>
#include <QTemporaryDir>

#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "ControlResultCheck.h"
#include "ControlVocabulary.h"
#include "DesignTokens.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "InspectorPanel.h"
#include "InstrumentTrack.h"
#include "MainWindow.h"
#include "MidiClip.h"
#include "Note.h"
#include "NoteEditor.h"
#include "Song.h"
#include "Track.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = QJsonObject{})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! Whether the shell shows panel @a id now, as window.get_state reports it.
bool panelShown(const QString& id)
{
	for (const QJsonValue& value : run(QStringLiteral("window.get_state"))
		.result.value(QStringLiteral("panels")).toArray())
	{
		const QJsonObject panel = value.toObject();
		if (panel.value(QStringLiteral("id")).toString() == id) { return panel.value(QStringLiteral("visible")).toBool(); }
	}
	return false;
}

//! The Inspector's "Edit notes" button: what the sweep clicked to open the clip in the note editor.
QPushButton* editNotesButton(QWidget* inspector)
{
	for (QPushButton* button : inspector->findChildren<QPushButton*>())
	{
		if (button->text() == QStringLiteral("Edit notes")) { return button; }
	}
	return nullptr;
}

} // namespace

class NoteEditorAccessibleSchemaTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		// Accessible mode is captured by the design tokens the first time they are read, which is
		// while GuiApplication is built: configure it first (TouchLayoutTest's shape).
		ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("density"), QStringLiteral("accessible"));
		#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
		#endif
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr && getGUI()->mainWindow() != nullptr);
		ControlRegistry::setReady(true);
		getGUI()->mainWindow()->resize(2000, 1000);
		getGUI()->mainWindow()->show();
		QVERIFY(QTest::qWaitForWindowExposed(getGUI()->mainWindow()));
		QCoreApplication::processEvents();
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! The reported interaction - Edit notes, in accessible mode - and the reply it produces, held to
	//! the schema the command declares.
	void theAccessibleRowHeightSatisfiesTheResultSchema()
	{
		auto* track = Track::create(Track::Type::Instrument, Engine::getSong());
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		clip->addNote(Note(TimePos(48), TimePos(0), 60, 100), false);
		clip->rearrangeAllNotes();
		const QString clipId = control::clipIdOf(clip);
		QVERIFY2(!clipId.isEmpty(), "the new MIDI clip has no id to open");

		if (!panelShown(QStringLiteral("inspector")))
		{
			QVERIFY2(run(QStringLiteral("window.toggle"),
				{{QStringLiteral("editor"), QStringLiteral("inspector")}}).ok, "the Inspector would not open");
		}
		QVERIFY2(run(QStringLiteral("window.select"), {{QStringLiteral("clip"), clipId}}).ok,
			"the shell would not select the clip");
		auto* inspector = getGUI()->mainWindow()->findChild<InspectorPanel*>();
		QVERIFY2(inspector != nullptr, "the shell has no Inspector panel");
		QPushButton* editNotes = editNotesButton(inspector);
		QVERIFY2(editNotes != nullptr, "the Inspector draws no Edit notes button for the MIDI clip");
		editNotes->click();  // the reported interaction
		QCOMPARE(getGUI()->noteEditor()->clipId(), clipId);

		const ControlResult reply = run(QStringLiteral("window.note_editor_set"));
		QVERIFY2(reply.ok, qPrintable(reply.errorMessage));
		const int rowHeight = reply.result.value(QStringLiteral("row_height")).toInt();
		QVERIFY2(rowHeight >= tokens::targetSize() + tokens::targetSpacing(0),
			qPrintable(QStringLiteral("the editor reports %1 px rows, below the accessible touch row").arg(rowHeight)));
		const ControlCommand* command = ControlRegistry::instance()->command(QStringLiteral("window.note_editor_set"));
		QVERIFY(command != nullptr);
		const QString why = control::resultSchemaViolation(command->resultSchema, reply.result);
		QVERIFY2(why.isEmpty(), qPrintable(why));
		// A bound, not a deleted check: a row taller than NoteGrid can ever report is still refused.
		QJsonObject taller = reply.result;
		taller.insert(QStringLiteral("row_height"), 65);
		QVERIFY2(!control::resultSchemaViolation(command->resultSchema, taller).isEmpty(),
			"the schema accepts a row height the note grid can never produce");

		const QString dir = qEnvironmentVariable("QWEN_CAPTURE_DIR", m_home.filePath(QStringLiteral("capture")));
		QVERIFY2(QDir().mkpath(dir), qPrintable(dir));
		const QString shot = dir + QStringLiteral("/note-editor-accessible-rows.png");
		const ControlResult taken = run(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), shot}, {QStringLiteral("window"), QStringLiteral("main")}});
		QVERIFY2(taken.ok, qPrintable(taken.errorMessage));
		QVERIFY2(QFileInfo::exists(shot), qPrintable(shot));
		qInfo() << "row_height" << rowHeight << "captured" << shot;
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(NoteEditorAccessibleSchemaTest)
#include "NoteEditorAccessibleSchemaTest.moc"
