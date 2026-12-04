/*
 * NoteEditorLaneChooserCaptureTest.cpp - the GUI capture harness for cluster new-p23-196: the note
 *                                         editor's lane chooser taken to a separator's index inside the
 *                                         real main window, and the state its handler keeps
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

/*! Cluster new-p23-196, round 3. The regression itself is
 *  NoteEditorTest::theLaneChooserIgnoresItsSeparators, which needs no interface; this harness produces the
 *  report's GUI artifacts. It runs the REAL GuiApplication and the shell's own note editor, opens a clip with
 *  a CC 1 curve, and takes the lane chooser's own current index onto a separator's item - the index change the
 *  fix guards (src/gui/noteeditor/NoteEditorToolbar.cpp:386-401) - watched by a QSignalSpy, which is the proof
 *  the index moved.
 *
 *  The artifact is the NOTE EDITOR's own rendering, not the whole window: the transport and the CPU meter
 *  beside it change between runs for reasons this bug has nothing to do with, and a crop of the panel is what
 *  the fix is about. Every state is captured twice and the two renders must be the same bytes, so a capture
 *  that drifts fails the test instead of becoming evidence. A whole-window `window.screenshot`
 *  (src/gui/ControlCommandsShell.cpp:393, the command the control socket serves) is written beside it for
 *  context and is never used as an oracle.
 *
 *  Inputs: QWEN_CAPTURE_DIR (the directory; the throwaway home when unset) and QWEN_CAPTURE_VARIANT (the name
 *  every file and the manifest carry, so two builds' captures cannot overwrite one another). It writes
 *  <variant>-before.png, <variant>-after.png, <variant>-window.png and manifest.json (path, bytes, sha256,
 *  variant, separator index, emissions and the state each capture shows). */

#include <QtTest>

#include <QBuffer>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>

#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "InstrumentTrack.h"
#include "MainWindow.h"
#include "MidiClip.h"
#include "Note.h"
#include "NoteEditor.h"
#include "NoteLanes.h"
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

//! The note editor's lane chooser: the box it announces as "Expression lane" (NoteEditorToolbar.cpp:367).
QComboBox* laneChooser(QWidget* root)
{
	for (QComboBox* box : root->findChildren<QComboBox*>())
	{
		if (box->accessibleName() == NoteEditor::tr("Expression lane")) { return box; }
	}
	return nullptr;
}

//! The first separator: the item that carries no data, so it names neither a lane's number nor a
//! controller's id (NoteEditorToolbar.cpp:356, :362).
int firstSeparator(const QComboBox* box)
{
	for (int i = 0; i < box->count(); ++i)
	{
		if (!box->itemData(i).isValid()) { return i; }
	}
	return -1;
}

QString sha256(const QByteArray& bytes)
{
	return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

} // namespace

class NoteEditorLaneChooserCaptureTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		MainWindow* window = getGUI()->mainWindow();
		QVERIFY(window != nullptr);
		window->resize(1600, 1000);  // the working size the control-socket captures use
		window->show();
		QCoreApplication::processEvents();
		ControlRegistry::setReady(true);
		m_variant = qEnvironmentVariable("QWEN_CAPTURE_VARIANT", QStringLiteral("default"));
		m_dir = qEnvironmentVariable("QWEN_CAPTURE_DIR");
		if (m_dir.isEmpty()) { m_dir = m_home.filePath(QStringLiteral("capture")); }
		QVERIFY2(QDir().mkpath(m_dir), qPrintable(m_dir));
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		if (Engine::getSong() != nullptr) { Engine::destroy(); }
	}

	//! The reported behaviour, in the real interface: the note editor shows the clip's CC 1 curve, then the
	//! lane chooser's own current index is taken onto a separator's item - the change the handler guards,
	//! emitted by the widget itself - and the state the handler leaves is captured: the editor still on its
	//! controller lane, the box back on the item that shows it. Each state is rendered twice; a render that
	//! drifts between the two captures fails here rather than becoming an artifact.
	void aSeparatorIndexLeavesTheLaneAndTheChooserAsTheyWere()
	{
		openAClipWithAControllerCurve();
		NoteEditor* editor = getGUI()->mainWindow()->findChild<NoteEditor*>();
		QVERIFY2(editor != nullptr, "the shell has no note editor");
		QComboBox* chooser = laneChooser(editor);
		QVERIFY2(chooser != nullptr, "the editor has no lane chooser");
		QVERIFY2(chooser->isVisible(), "the lane chooser is not on screen");
		const int separator = firstSeparator(chooser);
		QVERIFY2(separator > 0, "the lane chooser has no separator");
		const int controller = chooser->findData(QStringLiteral("cc:1"));
		QVERIFY2(controller > separator, "the chooser offers no CC 1 after its first separator");
		QCOMPARE(chooser->currentIndex(), controller);

		// The state before the guarded interaction, captured twice: the same state must be the same bytes.
		const QByteArray before = cropOf(editor);
		QVERIFY2(!before.isEmpty(), "the note editor renders to no PNG");
		QCOMPARE(cropOf(editor), before);
		QVERIFY2(writeBytes(QStringLiteral("-before.png"), before), "no 'before' capture");

		// The guarded interaction: the widget's own current index onto the separator's item.
		QSignalSpy emitted(chooser, qOverload<int>(&QComboBox::currentIndexChanged));
		QVERIFY2(emitted.isValid(), "the chooser's currentIndexChanged cannot be watched");
		chooser->setCurrentIndex(separator);
		const QByteArray after = cropOf(editor);
		QCOMPARE(cropOf(editor), after);  // and the state it leaves is stable too
		QVERIFY2(writeBytes(QStringLiteral("-after.png"), after), "no 'after' capture");
		windowScreenshot(QStringLiteral("-window.png"));
		QVERIFY2(writeManifest(chooser, editor, separator, emitted), "no manifest");
		qInfo().noquote() << "variant" << m_variant << "- separator index" << separator << "emitted"
			<< emitted.count() << "change(s); the editor reports" << editor->state().controllerLane
			<< "and the box is on" << chooser->currentIndex() << chooser->currentText();

		QCOMPARE(emitted.count(), 1);
		QCOMPARE(emitted.at(0).at(0).toInt(), separator);
		QCOMPARE(editor->state().controllerLane, QStringLiteral("cc:1"));
		QCOMPARE(chooser->currentIndex(), controller);
		QCOMPARE(chooser->currentText(), NoteEditor::tr("Mod wheel (CC 1)"));
		QCOMPARE(controllerLaneReported(), QStringLiteral("cc:1"));
		QCOMPARE(before, after);  // the jump left the note editor's rendering as it was
	}

private:
	//! An instrument track, a MIDI clip with four notes and a CC 1 curve, then that clip opened in the
	//! editor - the command the editor's clip list runs reveals its panel, and the lane chooser is driven
	//! from there on by the widget itself.
	void openAClipWithAControllerCurve()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY2(track != nullptr, "the session takes no instrument track");
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		QVERIFY2(clip != nullptr, "the track takes no MIDI clip");
		for (int i = 0; i < 4; ++i) { clip->addNote(Note(TimePos(48), TimePos(i * 48), 60 + i * 4, 100), false); }
		clip->rearrangeAllNotes();
		const QString id = control::clipIdOf(clip);
		const QJsonArray ramp{QJsonObject{{QStringLiteral("tick"), 0}, {QStringLiteral("value"), 0}},
			QJsonObject{{QStringLiteral("tick"), 96}, {QStringLiteral("value"), 127}}};
		QVERIFY2(run(QStringLiteral("clip.controllers_set"), {{QStringLiteral("clip"), id},
			{QStringLiteral("lane"), QStringLiteral("cc:1")}, {QStringLiteral("points"), ramp}}).ok,
			"the clip takes no CC 1 curve");
		const ControlResult opened = run(QStringLiteral("window.note_editor_set"),
			{{QStringLiteral("clip"), id}, {QStringLiteral("controller_lane"), QStringLiteral("cc:1")},
				{QStringLiteral("fit"), true}});
		QVERIFY2(opened.ok, qPrintable(opened.errorMessage));
		QCoreApplication::processEvents();
	}

	//! What the editor reports over the control surface, as window.get_state answers it.
	QString controllerLaneReported() const
	{
		return run(QStringLiteral("window.get_state")).result.value(QStringLiteral("note_editor"))
			.toObject().value(QStringLiteral("controller_lane")).toString();
	}

	//! The note editor panel's own rendering as PNG bytes: no transport, no CPU meter, nothing that moves on
	//! its own - what the fix is about.
	QByteArray cropOf(QWidget* editor) const
	{
		QByteArray bytes;
		QBuffer buffer(&bytes);
		if (!buffer.open(QIODevice::WriteOnly)) { return QByteArray(); }
		editor->grab().save(&buffer, "PNG");
		buffer.close();
		return bytes;
	}

	//! The product's own window.screenshot of the main window, beside the crop for context only.
	void windowScreenshot(const QString& suffix)
	{
		const QString path = m_dir + QLatin1Char('/') + m_variant + suffix;
		const ControlResult taken = run(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("main")}});
		if (!taken.ok)
		{
			qWarning() << "window.screenshot refused:" << taken.errorMessage;
			return;
		}
		QFile file(path);
		if (!file.open(QIODevice::ReadOnly)) { return; }
		record(QFileInfo(path).fileName(), path, file.readAll());
	}

	//! Write one capture under @a suffix and record it for the manifest; false when the file did not land.
	bool writeBytes(const QString& suffix, const QByteArray& bytes)
	{
		const QString path = m_dir + QLatin1Char('/') + m_variant + suffix;
		QFile file(path);
		if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size()) { return false; }
		file.close();
		record(m_variant + suffix, path, bytes);
		return QFileInfo(path).size() == bytes.size();
	}

	void record(const QString& name, const QString& path, const QByteArray& bytes)
	{
		m_files.append(QJsonObject{{QStringLiteral("name"), name}, {QStringLiteral("path"), path},
			{QStringLiteral("bytes"), bytes.size()}, {QStringLiteral("sha256"), sha256(bytes)}});
	}

	//! The artifact record: what this run wrote, which build wrote it, and the state each picture shows. Read
	//! by the report and the proof manifest; the run never types a hash by hand.
	bool writeManifest(const QComboBox* chooser, const NoteEditor* editor, int separator, const QSignalSpy& emitted)
	{
		QJsonArray emissions;
		for (const QList<QVariant>& call : emitted) { emissions.append(call.value(0).toInt()); }
		const QJsonObject manifest{{QStringLiteral("variant"), m_variant},
			{QStringLiteral("separator_index"), separator},
			{QStringLiteral("emission_count"), emitted.count()},
			{QStringLiteral("emissions"), emissions},
			{QStringLiteral("editor_lane"), notelanes::spec(editor->state().lane).id},
			{QStringLiteral("editor_controller_lane"), editor->state().controllerLane},
			{QStringLiteral("chooser_index"), chooser->currentIndex()},
			{QStringLiteral("chooser_text"), chooser->currentText()},
			{QStringLiteral("files"), m_files}};
		QFile file(m_dir + QStringLiteral("/manifest.json"));
		if (!file.open(QIODevice::WriteOnly)) { return false; }
		file.write(QJsonDocument(manifest).toJson(QJsonDocument::Indented));
		file.close();
		return true;
	}

	QTemporaryDir m_home;
	QString m_dir;
	QString m_variant;
	QJsonArray m_files;
};

QTEST_MAIN(NoteEditorLaneChooserCaptureTest)
#include "NoteEditorLaneChooserCaptureTest.moc"
