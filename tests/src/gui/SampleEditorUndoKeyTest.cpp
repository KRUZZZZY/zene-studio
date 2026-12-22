/*
 * SampleEditorUndoKeyTest.cpp - Ctrl+Z pressed in a Sample Editor range field undoes the edit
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

/*! gui-1202: the Sample Editor keeps a thumbnail of the clip's source, so an undo has to reach the
 *  document while the editor is open. The Edit menu's Undo is an application-wide shortcut, but the
 *  range fields are spin boxes: their line edit claims Ctrl+Z (and Ctrl+Y) for its own text history in
 *  Qt's ShortcutOverride phase, so with the keyboard focus in Start, End or Length the key never reached
 *  Edit > Undo and the waveform kept the edited source.
 *
 *  Each case here drives the real widgets: the Fade In / Delete button of the open editor, then the
 *  editor's own "Range start" field, and the key combination the real Edit > Undo action carries, sent to
 *  QApplication::focusWidget() the way a typed key is - so Qt asks that widget's ShortcutOverride first,
 *  exactly as it does for a person at the keyboard. After the undo the clip's audio, the view's frame
 *  count and the drawn waveform must all be back. */

#include <QtTest>

#include <QAction>
#include <QApplication>
#include <QImage>
#include <QKeySequence>
#include <QMenu>
#include <QDoubleSpinBox>
#include <QPushButton>
#include <QTemporaryDir>

#include <cmath>
#include <vector>

#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "ProjectJournal.h"
#include "Sample.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleEditorDialog.h"
#include "SampleRangeFields.h"
#include "SampleTrack.h"
#include "Song.h"
#include "Track.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

constexpr int Rate = 44100;  //!< frames in the fixture clip: one second at 44.1 kHz

//! A clip of one second of a quiet tone at 44.1 kHz, held in memory (the state an edit leaves).
SampleClip* toneClip(Track* track)
{
	std::vector<SampleFrame> frames;
	for (int i = 0; i < Rate; ++i)
	{
		const auto v = static_cast<float>(0.25 * std::sin(2.0 * M_PI * 220.0 * i / Rate));
		frames.emplace_back(v, v);
	}
	auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
	clip->setSampleBuffer(std::make_shared<SampleBuffer>(frames.data(), frames.size(), Rate));
	return clip;
}

std::vector<SampleFrame> samplesOf(const SampleClip* clip)
{
	const SampleBuffer* buffer = clip->sample().buffer().get();
	return std::vector<SampleFrame>(buffer->data(), buffer->data() + buffer->size());
}

bool sameSamples(const std::vector<SampleFrame>& left, const std::vector<SampleFrame>& right)
{
	if (left.size() != right.size()) { return false; }
	for (size_t i = 0; i < left.size(); ++i)
	{
		if (left[i][0] != right[i][0] || left[i][1] != right[i][1]) { return false; }
	}
	return true;
}

//! SampleFrameField has no Q_OBJECT of its own, so it is found through its base class and the accessible
//! name. The base is a QDoubleSpinBox since frames became 64-bit (cluster new-p8-214-port).
SampleFrameField* field(QWidget* dialog, const QString& name)
{
	for (auto* spinBox : dialog->findChildren<QDoubleSpinBox*>())
	{
		auto* candidate = dynamic_cast<SampleFrameField*>(spinBox);
		if (candidate != nullptr && candidate->accessibleName() == name) { return candidate; }
	}
	return nullptr;
}

QPushButton* button(QWidget* dialog, const QString& text)
{
	for (auto* candidate : dialog->findChildren<QPushButton*>())
	{
		if (candidate->text() == text) { return candidate; }
	}
	return nullptr;
}

//! Edit > Undo: the main window's action that declares the registry command control.undo.
QAction* undoAction(QWidget* window)
{
	for (auto* action : window->findChildren<QAction*>(QString(), Qt::FindChildrenRecursively))
	{
		if (action->data().toString() == QLatin1String("control.undo")) { return action; }
	}
	return nullptr;
}

//! Refresh the enabled state the way opening the menu does (the menu is its parent).
void refresh(QAction* action)
{
	if (auto* menu = qobject_cast<QMenu*>(action->parent())) { QMetaObject::invokeMethod(menu, "aboutToShow"); }
}

//! Presses the combination @a action is bound to on this platform on @a target, as a typed key is sent.
bool pressShortcut(QAction* action, QWidget* target)
{
	if (action == nullptr || target == nullptr || action->shortcut().isEmpty()) { return false; }
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
	const QKeyCombination combination = action->shortcut()[0];
	const Qt::Key key = combination.key();
	const Qt::KeyboardModifiers modifiers = combination.keyboardModifiers();
#else
	const int combined = action->shortcut()[0];
	const Qt::Key key = static_cast<Qt::Key>(combined & ~Qt::KeyboardModifierMask);
	const Qt::KeyboardModifiers modifiers = static_cast<Qt::KeyboardModifiers>(combined & Qt::KeyboardModifierMask);
#endif
	QTest::keyClick(target, key, modifiers);
	return true;
}

} // namespace

class SampleEditorUndoKeyTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr && getGUI()->mainWindow() != nullptr);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init()
	{
		Engine::getSong()->clearProject();
		m_track = Track::create(Track::Type::Sample, Engine::getSong());
		QVERIFY(m_track != nullptr);
		m_clip = toneClip(m_track);
		QVERIFY(m_clip != nullptr);
		QCOMPARE(static_cast<int>(m_clip->sample().sampleSize()), Rate);
		openEditor();
	}

	void cleanup()
	{
		delete m_dialog;
		m_dialog = nullptr;
		Engine::getSong()->clearProject();
		m_track = nullptr;
		m_clip = nullptr;
	}

	//! The reported case: a fade keeps the length, so the audio and the drawn waveform tell whether Ctrl+Z ran.
	void ctrlZFromTheRangeStartFieldUndoesAFade()
	{
		const std::vector<SampleFrame> original = samplesOf(m_clip);
		m_dialog->setRange(0, Rate);
		const QImage before = viewImage();
		QTest::mouseClick(button(m_dialog, QStringLiteral("Fade In")), Qt::LeftButton);
		QVERIFY2(viewImage() != before, "Fade In changed nothing on the drawn waveform");
		QVERIFY2(!sameSamples(samplesOf(m_clip), original), "Fade In changed no frame of the source");
		QCOMPARE(static_cast<int>(m_clip->sample().sampleSize()), Rate);

		QVERIFY2(pressUndoFromRangeStart(), "the Edit > Undo action carries no shortcut to press");

		QCOMPARE(static_cast<int>(m_clip->sample().sampleSize()), Rate);
		QVERIFY2(sameSamples(samplesOf(m_clip), original), "Ctrl+Z in the Range start field left the fade applied");
		QCOMPARE(m_dialog->view()->frames(), Rate);
		const QImage afterUndo = viewImage();
		m_dialog->view()->setClip(m_clip);  // an explicit redraw of the source the undo restored
		QVERIFY2(afterUndo == viewImage(), "the open editor did not draw the restored source after Ctrl+Z");
		captureShot();
	}

	//! The length changes here, so the clip and the view's frame count must come back too.
	void ctrlZFromTheRangeStartFieldRestoresADeletedRange()
	{
		m_dialog->setRange(1000, 5000);
		QTest::mouseClick(button(m_dialog, QStringLiteral("Delete")), Qt::LeftButton);
		QCOMPARE(m_dialog->view()->frames(), Rate - 4000);

		QVERIFY2(pressUndoFromRangeStart(), "the Edit > Undo action carries no shortcut to press");

		QCOMPARE(static_cast<int>(m_clip->sample().sampleSize()), Rate);
		QCOMPARE(m_dialog->view()->frames(), Rate);
		const QImage afterUndo = viewImage();
		m_dialog->view()->setClip(m_clip);
		QVERIFY2(afterUndo == viewImage(), "the open editor did not draw the restored source after Ctrl+Z");
	}

private:
	void openEditor()
	{
		QWidget* shell = getGUI()->mainWindow();
		shell->show();
		QVERIFY(QTest::qWaitForWindowExposed(shell));
		m_dialog = SampleEditorDialog::openFor(m_clip, shell);
		QVERIFY(m_dialog != nullptr);
		m_dialog->setAttribute(Qt::WA_DeleteOnClose, false);
		m_dialog->resize(800, 360);
		m_dialog->show();
		m_dialog->raise();
		m_dialog->activateWindow();
		QVERIFY(QTest::qWaitForWindowExposed(m_dialog));
		m_dialog->setUnit(samplerange::Unit::Samples);  // the fields read in frames, so the range is what we set
	}

	QImage viewImage() { return m_dialog->view()->grab().toImage(); }

	//! Writes the editor as the undo left it when ZENE_SAMPLE_EDITOR_UNDO_SHOT names an image file.
	void captureShot()
	{
		const QString path = qEnvironmentVariable("ZENE_SAMPLE_EDITOR_UNDO_SHOT");
		if (path.isEmpty()) { return; }
		QVERIFY(m_dialog->grab().save(path));
	}

	//! Puts the keyboard focus in the editor's "Range start" field and presses the real Undo shortcut there.
	bool pressUndoFromRangeStart()
	{
		SampleFrameField* start = field(m_dialog, QStringLiteral("Range start"));
		if (start == nullptr) { return false; }
		start->setFocus();
		QWidget* focus = QApplication::focusWidget();
		if (focus == nullptr || (focus != start && !start->isAncestorOf(focus))) { return false; }
		QAction* undo = undoAction(getGUI()->mainWindow());
		if (undo == nullptr) { return false; }
		refresh(undo);
		return undo->isEnabled() && pressShortcut(undo, focus);
	}

	QTemporaryDir m_home;
	Track* m_track = nullptr;
	SampleClip* m_clip = nullptr;
	SampleEditorDialog* m_dialog = nullptr;
};

QTEST_MAIN(SampleEditorUndoKeyTest)
#include "SampleEditorUndoKeyTest.moc"
