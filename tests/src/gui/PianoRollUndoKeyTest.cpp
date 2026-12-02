/*
 * PianoRollUndoKeyTest.cpp - Ctrl+Z with the piano roll active undoes a Note Tools transform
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

/*! The piano roll's Note Tools > Randomize velocities is one journal step, and Ctrl+Z pressed
 *  with the piano roll showing in the shell takes it back: the key is delivered to the shell's
 *  real window (QTest::keyClick on its QWindow, so it passes Qt's shortcut map like a typed key)
 *  and Edit > Undo's application-wide shortcut (MainWindow.cpp) restores the clip's velocities.
 *  The piano roll's own key handlers only repaint after Ctrl+Z (PianoRoll::keyReleaseEvent), by
 *  design. The value prompt is replaced by a fixed answer (setNoteTransformPrompt). */

#include <QtTest>

#include <QAction>
#include <QApplication>
#include <QTemporaryDir>
#include <QWindow>

#include <memory>
#include <vector>

#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "InstrumentTrack.h"
#include "MainWindow.h"
#include "MidiClip.h"
#include "Note.h"
#include "NoteEditor.h"
#include "NoteTransformActions.h"
#include "PianoRoll.h"
#include "Song.h"
#include "SubWindow.h"
#include "Track.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

constexpr int NoteCount = 2;
constexpr int StartVelocity = 100;

QAction* actionTitled(QWidget* window, const QString& text)
{
	for (QAction* action : window->findChildren<QAction*>())
	{
		if (action->text() == text) { return action; }
	}
	return nullptr;
}

std::vector<int> velocities(const MidiClip* clip)
{
	std::vector<int> out;
	for (const Note* note : clip->notes()) { out.push_back(static_cast<int>(note->getVolume())); }
	return out;
}

bool allAtStart(const MidiClip* clip)
{
	for (const int velocity : velocities(clip))
	{
		if (velocity != StartVelocity) { return false; }
	}
	return true;
}

void selectEveryNote(MidiClip* clip)
{
	for (Note* note : clip->notes()) { note->setSelected(true); }
}

} // namespace

class PianoRollUndoKeyTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		setNoteTransformPrompt({});
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init()
	{
		Engine::getSong()->clearProject();
		m_track = Track::create(Track::Type::Instrument, Engine::getSong());
		QVERIFY(m_track != nullptr);
		m_clip = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(0)));
		QVERIFY(m_clip != nullptr);
		for (int i = 0; i < NoteCount; ++i) { m_clip->addNote(Note(TimePos(24), TimePos(i * 48), 60 + i, StartVelocity), false); }

		getGUI()->mainWindow()->show();
		QVERIFY(QTest::qWaitForWindowExposed(getGUI()->mainWindow()));
		m_window = getGUI()->pianoRoll();
		m_window->setCurrentMidiClip(m_clip);
		m_window->parentWidget()->show();
		m_window->show();
		QVERIFY(QTest::qWaitForWindowExposed(getGUI()->mainWindow()));
	}

	void cleanup()
	{
		setNoteTransformPrompt({});
		m_window->setCurrentMidiClip(nullptr);
		m_window = nullptr;
		Engine::getSong()->clearProject();
		m_track = nullptr;
		m_clip = nullptr;
	}

	void ctrlZWithThePianoRollActiveRestoresRandomizedVelocities()
	{
		QVERIFY(allAtStart(m_clip));
		setNoteTransformPrompt([](const QString&, const QString&, double, double, double, int) { return 0.5; });
		selectEveryNote(m_clip);
		QAction* randomize = actionTitled(m_window, QObject::tr("Randomize velocities..."));
		QVERIFY(randomize != nullptr);
		randomize->trigger();
		QVERIFY2(!allAtStart(m_clip), "Randomize velocities changed no velocity");

		QVERIFY(pressCtrlZIn(m_window));

		QTRY_VERIFY2(allAtStart(m_clip), "Ctrl+Z left the randomized velocities applied");
	}

	//! The sweep's setup: the classic roll popped out into its own top-level window, the Ctrl+Z typed there.
	void ctrlZInADetachedPianoRollWindowRestoresRandomizedVelocities()
	{
		auto* frame = qobject_cast<SubWindow*>(m_window->parentWidget());
		QVERIFY(frame != nullptr);
		getGUI()->noteEditor()->setClip(m_clip);  // the docked Note Editor shows the same clip, as in the sweep
		frame->setDetached(true);
		m_window->show();
		QVERIFY(QTest::qWaitForWindowExposed(m_window));
		QVERIFY(m_window->isWindow());
		setNoteTransformPrompt([](const QString&, const QString&, double, double, double, int) { return 0.5; });
		selectEveryNote(m_clip);
		QAction* randomize = actionTitled(m_window, QObject::tr("Randomize velocities..."));
		QVERIFY(randomize != nullptr);
		randomize->trigger();
		QVERIFY2(!allAtStart(m_clip), "Randomize velocities changed no velocity");

		QVERIFY(pressCtrlZIn(m_window));

		QTRY_VERIFY2(allAtStart(m_clip), "Ctrl+Z in the detached piano roll left the randomized velocities applied");
	}

private:
	//! Delivers Ctrl+Z to @a target's own window, as a typed key does. False if the window cannot be driven.
	bool pressCtrlZIn(QWidget* target)
	{
		QWidget* window = target->window();
		window->raise();
		window->activateWindow();
		if (!QTest::qWaitForWindowActive(window)) { return false; }
		QApplication::setActiveWindow(window);
		target->setFocus();
		QWindow* keyWindow = window->windowHandle();
		if (keyWindow == nullptr) { return false; }
		QTest::keyClick(keyWindow, Qt::Key_Z, Qt::ControlModifier);
		return true;
	}

	QTemporaryDir m_home;
	Track* m_track = nullptr;
	MidiClip* m_clip = nullptr;
	PianoRollWindow* m_window = nullptr;
};

QTEST_MAIN(PianoRollUndoKeyTest)
#include "PianoRollUndoKeyTest.moc"
