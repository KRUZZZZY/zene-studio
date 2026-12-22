/*
 * NoteEditorShellClearCaptureTest.cpp - the GUI capture harness for cluster new-p17-118: clearing
 *                                         the note editor drops the shell clip it set, shown in the
 *                                         real main window and its Inspector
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

/*! Cluster new-p17-118. The regression itself is
 *  NoteEditorTest::clearingTheEditorClearsTheShellClipItSet, which needs no interface; this harness
 *  produces the report's GUI artifacts. It runs the REAL GuiApplication and the shell's own note
 *  editor and Inspector: a named MIDI clip is opened in the editor (window.note_editor_set, the
 *  command double-clicking the clip runs), the Inspector shows its clip section, then the editor
 *  itself is cleared - NoteEditor::setClip(nullptr), the changed entry point - and the captures
 *  show the editor header and the Inspector after: no clip, the track still selected.
 *
 *  Inputs: QWEN_CAPTURE_DIR (the directory; the throwaway home when unset) and QWEN_CAPTURE_VARIANT
 *  (the name every file and the manifest carry, so two builds' captures cannot overwrite one
 *  another). It writes <variant>-editor-before.png, <variant>-editor-after.png,
 *  <variant>-window-before.png, <variant>-window-after.png and manifest.json (path, bytes, sha256,
 *  variant, and the window.select state each capture shows). */

#include <QtTest>

#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "InspectorPanel.h"
#include "InstrumentTrack.h"
#include "MainWindow.h"
#include "MidiClip.h"
#include "Note.h"
#include "NoteEditor.h"
#include "ShellSelection.h"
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
	for (const QJsonValue& value : run(QStringLiteral("window.get_state")).result.value(QStringLiteral("panels")).toArray())
	{
		const QJsonObject panel = value.toObject();
		if (panel.value(QStringLiteral("id")).toString() == id) { return panel.value(QStringLiteral("visible")).toBool(); }
	}
	return false;
}

QString sha256(const QByteArray& bytes)
{
	return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

} // namespace

class NoteEditorShellClearCaptureTest : public QObject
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

	//! The reported behaviour, in the real interface: opening the named clip makes the shell (and
	//! so the Inspector) follow it; clearing the editor with setClip(nullptr) - the editor's own
	//! entry point, as MidiClipView calls it with a clip - drops that shell clip, leaving the
	//! track selected, and both states are captured.
	void clearingTheEditorDropsTheShellClip()
	{
		openNamedClip();
		MidiClip* clip = m_clip;
		NoteEditor* editor = getGUI()->noteEditor();
		QVERIFY2(editor != nullptr, "the shell has no note editor");
		QCOMPARE(editor->clip(), clip);
		ensureInspectorShown();
		rebuildInspector();

		const QJsonObject before = selectionState();
		QCOMPARE(before.value(QStringLiteral("clip")).toString(), control::clipIdOf(clip));
		QVERIFY2(inspectorSections(before).contains(QJsonValue(QStringLiteral("clip"))),
			"the Inspector shows no clip section for the open clip");
		const QByteArray beforeCrop = cropOf(editor);
		QVERIFY2(!beforeCrop.isEmpty(), "the note editor renders to no PNG");
		QVERIFY2(writeBytes(QStringLiteral("-editor-before.png"), beforeCrop), "no 'before' editor capture");
		windowScreenshot(QStringLiteral("-window-before.png"));

		editor->setClip(nullptr);  // the changed entry point itself, driven on the real editor
		rebuildInspector();
		QCoreApplication::processEvents();
		QVERIFY(editor->clip() == nullptr);
		QCOMPARE(ShellSelection::instance()->clip(), static_cast<Clip*>(nullptr));

		const QJsonObject after = selectionState();
		QCOMPARE(after.value(QStringLiteral("clip")).toString(), QString());
		QCOMPARE(after.value(QStringLiteral("track")).toString(), control::trackIdOf(clip->getTrack()));
		QVERIFY2(!inspectorSections(after).contains(QJsonValue(QStringLiteral("clip"))),
			"the Inspector still shows a clip section after the editor was cleared");
		const QByteArray afterCrop = cropOf(editor);
		QVERIFY2(!afterCrop.isEmpty(), "the cleared note editor renders to no PNG");
		QVERIFY2(afterCrop != beforeCrop, "the editor renders the same before and after the clear");
		QVERIFY2(writeBytes(QStringLiteral("-editor-after.png"), afterCrop), "no 'after' editor capture");
		windowScreenshot(QStringLiteral("-window-after.png"));
		QVERIFY2(writeManifest(before, after), "no manifest");
		qInfo().noquote() << "variant" << m_variant << "- shell clip before clearing:"
			<< before.value(QStringLiteral("clip")).toString() << "after:"
			<< after.value(QStringLiteral("clip")).toString() << "track after:"
			<< after.value(QStringLiteral("track")).toString();
	}

private:
	//! An instrument track and its named MIDI clip with four notes, opened in the editor by the
	//! same command double-clicking a clip runs (kept in m_clip for the slot that follows).
	void openNamedClip()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY2(track != nullptr, "the session takes no instrument track");
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		QVERIFY2(clip != nullptr, "the track takes no MIDI clip");
		clip->setName(QStringLiteral("ShellClearClip"));
		for (int i = 0; i < 4; ++i) { clip->addNote(Note(TimePos(48), TimePos(i * 48), 60 + i * 4, 100), false); }
		clip->rearrangeAllNotes();
		const ControlResult opened = run(QStringLiteral("window.note_editor_set"),
			{{QStringLiteral("clip"), control::clipIdOf(clip)}, {QStringLiteral("fit"), true}});
		QVERIFY2(opened.ok, qPrintable(opened.errorMessage));
		QCoreApplication::processEvents();
		QCOMPARE(ShellSelection::instance()->clip(), static_cast<Clip*>(clip));
		m_clip = clip;
	}

	void ensureInspectorShown()
	{
		if (!panelShown(QStringLiteral("inspector")))
		{
			QVERIFY2(run(QStringLiteral("window.toggle"), {{QStringLiteral("editor"), QStringLiteral("inspector")}}).ok,
				"the Inspector panel cannot be shown");
		}
		QCoreApplication::processEvents();
	}

	//! The Inspector rebuilt now, not on its own timer beat (the pattern InspectorAddInsertCaptureTest uses).
	void rebuildInspector()
	{
		auto* inspector = getGUI()->mainWindow()->findChild<InspectorPanel*>();
		QVERIFY2(inspector != nullptr, "the shell has no Inspector panel");
		inspector->rebuild();
		QCoreApplication::processEvents();
	}

	//! What the shell selection reports over the control surface, as window.select answers it.
	QJsonObject selectionState() const
	{
		const ControlResult answered = run(QStringLiteral("window.select"));
		return answered.result;
	}

	QJsonArray inspectorSections(const QJsonObject& state) const
	{
		return state.value(QStringLiteral("inspector")).toObject().value(QStringLiteral("sections")).toArray();
	}

	//! The note editor's own rendering as PNG bytes: the header shows the clip's name, then "No clip".
	QByteArray cropOf(QWidget* editor) const
	{
		QByteArray bytes;
		QBuffer buffer(&bytes);
		if (!buffer.open(QIODevice::WriteOnly)) { return QByteArray(); }
		editor->grab().save(&buffer, "PNG");
		buffer.close();
		return bytes;
	}

	//! The product's own window.screenshot of the main window (the command the control socket serves).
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

	//! The artifact record: what this run wrote, which build wrote it, and the state each picture shows.
	bool writeManifest(const QJsonObject& before, const QJsonObject& after)
	{
		const QJsonObject manifest{{QStringLiteral("variant"), m_variant},
			{QStringLiteral("before"), before}, {QStringLiteral("after"), after},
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
	MidiClip* m_clip = nullptr;
};

QTEST_MAIN(NoteEditorShellClearCaptureTest)
#include "NoteEditorShellClearCaptureTest.moc"
