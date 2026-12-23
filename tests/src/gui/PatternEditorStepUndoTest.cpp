/*
 * PatternEditorStepUndoTest.cpp - cluster new-p14-175: a Pattern Editor Add / Clone / Remove steps
 * click is ONE undo step across every instrument track it touches
 *
 * Copyright (c) 2026 Zene Studio contributors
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
 */

// The toolbar buttons call PatternEditor::addSteps / cloneSteps / removeSteps, which run the beat clip's
// slot once per instrument track of the pattern. Each slot checkpoints its clip, so without a gesture-wide
// scope one click costs one Ctrl+Z per track and the first Ctrl+Z restores only the last track.

#include <QtTest>

#include <QDomDocument>
#include <QDomElement>

#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "InstrumentTrack.h"
#include "MainWindow.h"
#include "MidiClip.h"
#include "Note.h"
#include "PatternEditor.h"
#include "PatternStore.h"
#include "ProjectJournal.h"
#include "Song.h"
#include "TimePos.h"
#include "Track.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

int savedSteps(MidiClip* clip)
{
	QDomDocument doc;
	QDomElement parent = doc.createElement(QStringLiteral("track"));
	return clip->saveState(doc, parent).attribute(QStringLiteral("steps")).toInt();
}

int noteCount(MidiClip* clip) { return static_cast<int>(clip->notes().size()); }

ProjectJournal* journal() { return Engine::projectJournal(); }

//! The pattern's beat clip on \a track, the one the toolbar buttons edit.
MidiClip* patternClip(Track* track)
{
	return dynamic_cast<MidiClip*>(track->getClip(Engine::patternStore()->currentPattern()));
}

//! Puts the count cap back when a test that lowered it ends, pass or fail.
struct CapGuard
{
	int saved = journal()->maxUndoStates();
	~CapGuard() { journal()->setMaxUndoStates(saved); }
};

//! When ZENE_STEP_UNDO_SHOTS names a folder, the Pattern Editor window is written there as <name>.png (the
//! review capture); otherwise nothing is written and the test is unchanged.
void captureShot(const QString& name)
{
	const QString folder = qEnvironmentVariable("ZENE_STEP_UNDO_SHOTS");
	if (folder.isEmpty()) { return; }
	QCoreApplication::processEvents();
	QVERIFY(getGUI()->patternEditor()->grab().save(folder + QLatin1Char('/') + name + QStringLiteral(".png")));
}

} // namespace

class PatternEditorStepUndoTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		ControlRegistry::setReady(true);
		m_editor = getGUI()->patternEditor()->m_editor;
		getGUI()->mainWindow()->show();
		getGUI()->patternEditor()->parentWidget()->show();
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init()
	{
		Engine::getSong()->clearProject();
		m_patternTrack = Track::create(Track::Type::Pattern, Engine::getSong());
		for (Track*& track : m_tracks)
		{
			track = Track::create(Track::Type::Instrument, Engine::patternStore());
		}
		QVERIFY(m_patternTrack != nullptr);
		QVERIFY(patternClip(m_tracks[0]) != nullptr && patternClip(m_tracks[1]) != nullptr);
		QVERIFY(patternClip(m_tracks[0]) != patternClip(m_tracks[1]));
		journal()->clearJournal();
	}

	void addStepsIsOneUndoStepForEveryTrack()
	{
		const int before = savedSteps(patternClip(m_tracks[0]));
		m_editor->addSteps();
		for (Track* track : m_tracks) { QCOMPARE(savedSteps(patternClip(track)), before + TimePos::stepsPerBar()); }
		QCOMPARE(journal()->undoDepth(), 1);
		captureShot(QStringLiteral("pattern-editor-after-add-steps"));

		journal()->undo();
		for (Track* track : m_tracks) { QCOMPARE(savedSteps(patternClip(track)), before); }
		captureShot(QStringLiteral("pattern-editor-after-one-undo"));
	}

	void cloneStepsIsOneUndoStepForEveryTrack()
	{
		for (Track* track : m_tracks) { patternClip(track)->setStep(1, true); }
		const int before = savedSteps(patternClip(m_tracks[0]));
		journal()->clearJournal();

		m_editor->cloneSteps();
		for (Track* track : m_tracks)
		{
			QCOMPARE(savedSteps(patternClip(track)), before * 2);
			QCOMPARE(noteCount(patternClip(track)), 2);
		}
		QCOMPARE(journal()->undoDepth(), 1);

		journal()->undo();
		for (Track* track : m_tracks)
		{
			QCOMPARE(savedSteps(patternClip(track)), before);
			QCOMPARE(noteCount(patternClip(track)), 1);
		}
	}

	void removeStepsIsOneUndoStepForEveryTrack()
	{
		for (Track* track : m_tracks)
		{
			patternClip(track)->addSteps();
			patternClip(track)->setStep(TimePos::stepsPerBar() + 1, true);
		}
		const int before = savedSteps(patternClip(m_tracks[0]));
		journal()->clearJournal();

		m_editor->removeSteps();
		for (Track* track : m_tracks)
		{
			QCOMPARE(savedSteps(patternClip(track)), before - TimePos::stepsPerBar());
			QCOMPARE(noteCount(patternClip(track)), 0);
		}
		QCOMPARE(journal()->undoDepth(), 1);

		journal()->undo();
		for (Track* track : m_tracks)
		{
			QCOMPARE(savedSteps(patternClip(track)), before);
			QCOMPARE(noteCount(patternClip(track)), 1);
		}
	}

	//! One bar is the floor: a click that changes nothing leaves no empty undo step.
	void removeStepsWithNothingToRemoveLeavesNoStep()
	{
		m_editor->removeSteps();
		QCOMPARE(journal()->undoDepth(), 0);
	}

	//! A count cap of 1 evicts at every push; the gesture's checkpoints must still all survive to be merged.
	void aCapOfOneStillGivesOneStepThatRestoresEveryTrack()
	{
		const CapGuard guard;
		QVERIFY(journal()->setMaxUndoStates(1));
		const int before = savedSteps(patternClip(m_tracks[0]));

		m_editor->addSteps();
		QCOMPARE(journal()->undoDepth(), 1);

		journal()->undo();
		for (Track* track : m_tracks) { QCOMPARE(savedSteps(patternClip(track)), before); }
	}

private:
	QTemporaryDir m_home;
	PatternEditor* m_editor = nullptr;
	Track* m_patternTrack = nullptr;
	Track* m_tracks[2] = {nullptr, nullptr};
};

QTEST_MAIN(PatternEditorStepUndoTest)
#include "PatternEditorStepUndoTest.moc"
