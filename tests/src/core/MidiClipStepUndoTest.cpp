/*
 * MidiClipStepUndoTest.cpp - cluster new-p14-175: a beat clip's Add steps / Clone Steps /
 *                            Remove steps context-menu slots are one undo step each.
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
 */

// MidiClipView connects the three menu entries straight to MidiClip::addSteps / cloneSteps /
// removeSteps (src/gui/clips/MidiClipView.cpp, "Add steps"), so the slots are the whole gesture and
// must take their own pre-edit checkpoint. The tests call the slots exactly as the menu does and
// undo through the engine's journal, the way Ctrl+Z does.

#include <QtTest>

#include <QDomDocument>
#include <QDomElement>
#include <QJsonArray>

#include "ClipLinks.h"
#include "ControlClipLinkSupport.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "Note.h"
#include "ProjectJournal.h"
#include "Song.h"
#include "TimePos.h"
#include "Track.h"

using namespace lmms;

namespace
{

//! The serialised step count: what a save writes and what undo restores.
int savedSteps(MidiClip* clip)
{
	QDomDocument doc;
	QDomElement parent = doc.createElement(QStringLiteral("track"));
	return clip->saveState(doc, parent).attribute(QStringLiteral("steps")).toInt();
}

int stepNoteCount(MidiClip* clip) { return static_cast<int>(clip->notes().size()); }

int undoDepth() { return Engine::projectJournal()->undoDepth(); }

//! A beat clip on its own instrument track.
MidiClip* newBeatClip()
{
	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	return track != nullptr ? dynamic_cast<MidiClip*>(track->createClip(TimePos(0))) : nullptr;
}

bool linkPair(MidiClip* a, MidiClip* b)
{
	return ControlRegistry::instance()->invoke(QStringLiteral("clip.link_create"),
		{{QStringLiteral("clip"), control::cliplink::clipIdOf(a)},
		 {QStringLiteral("clips"), QJsonArray{control::cliplink::clipIdOf(b)}}}).ok;
}

//! Gives the journal \a count older steps, so the bounds are full before the gesture starts.
void fillHistory(MidiClip* spare, int count)
{
	for (int i = 0; i < count; ++i) { spare->addJournalCheckPoint(); }
}

//! Puts both bounds back when a test that lowered them ends, pass or fail.
struct LimitGuard
{
	int states = Engine::projectJournal()->maxUndoStates();
	qint64 bytes = Engine::projectJournal()->maxUndoBytes();
	~LimitGuard()
	{
		Engine::projectJournal()->setMaxUndoStates(states);
		Engine::projectJournal()->setMaxUndoBytes(bytes);
	}
};

} // namespace

class MidiClipStepUndoTest : public QObject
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

	void init()
	{
		Engine::getSong()->clearProject();
		Engine::projectJournal()->clearJournal();
	}

	void addStepsIsOneUndoStep()
	{
		MidiClip* clip = newBeatClip();
		QVERIFY(clip != nullptr);
		const int before = savedSteps(clip);
		Engine::projectJournal()->clearJournal();

		clip->addSteps();
		QCOMPARE(savedSteps(clip), before + TimePos::stepsPerBar());
		QCOMPARE(undoDepth(), 1);

		Engine::projectJournal()->undo();
		QCOMPARE(savedSteps(clip), before);
		Engine::projectJournal()->redo();
		QCOMPARE(savedSteps(clip), before + TimePos::stepsPerBar());
	}

	void cloneStepsIsOneUndoStepAndTheClonedNotesGoWithIt()
	{
		MidiClip* clip = newBeatClip();
		QVERIFY(clip != nullptr);
		clip->setStep(0, true);
		clip->setStep(5, true);
		const int before = savedSteps(clip);
		QCOMPARE(stepNoteCount(clip), 2);
		Engine::projectJournal()->clearJournal();

		clip->cloneSteps();
		QCOMPARE(savedSteps(clip), before * 2);
		QCOMPARE(stepNoteCount(clip), 4);
		QCOMPARE(undoDepth(), 1);

		Engine::projectJournal()->undo();
		QCOMPARE(savedSteps(clip), before);
		QCOMPARE(stepNoteCount(clip), 2);
	}

	void removeStepsIsOneUndoStepAndTheDroppedNotesComeBack()
	{
		MidiClip* clip = newBeatClip();
		QVERIFY(clip != nullptr);
		clip->addSteps();
		clip->setStep(TimePos::stepsPerBar() + 2, true);
		const int before = savedSteps(clip);
		QCOMPARE(stepNoteCount(clip), 1);
		Engine::projectJournal()->clearJournal();

		clip->removeSteps();
		QCOMPARE(savedSteps(clip), before - TimePos::stepsPerBar());
		QCOMPARE(stepNoteCount(clip), 0);
		QCOMPARE(undoDepth(), 1);

		Engine::projectJournal()->undo();
		QCOMPARE(savedSteps(clip), before);
		QCOMPARE(stepNoteCount(clip), 1);
	}

	//! A one-bar clip cannot shrink: removeSteps changes nothing, so it must not leave an empty step.
	void removeStepsAtOneBarLeavesNoUndoStep()
	{
		MidiClip* clip = newBeatClip();
		QVERIFY(clip != nullptr);
		Engine::projectJournal()->clearJournal();

		clip->removeSteps();
		QCOMPARE(savedSteps(clip), TimePos::stepsPerBar());
		QCOMPARE(undoDepth(), 0);
	}

	//! A linked clip mirrors its notes onto the peer with a checkpoint of its own; the gesture is
	//! still one step, and it restores the peer too.
	void aLinkedCloneIsOneUndoStepForTheWholeGroup()
	{
		MidiClip* a = newBeatClip();
		MidiClip* b = newBeatClip();
		QVERIFY(a != nullptr && b != nullptr);
		a->setStep(0, true);
		QVERIFY(linkPair(a, b));
		QCOMPARE(stepNoteCount(b), 1);
		Engine::projectJournal()->clearJournal();

		a->cloneSteps();
		QCOMPARE(stepNoteCount(a), 2);
		QCOMPARE(stepNoteCount(b), 2);
		QCOMPARE(undoDepth(), 1);

		Engine::projectJournal()->undo();
		QCOMPARE(stepNoteCount(a), 1);
		QCOMPARE(stepNoteCount(b), 1);
	}

	//! The journal evicts from the bottom at every push, so a depth taken before the gesture goes stale on
	//! a FULL history: the source clip's checkpoint and the peer's mirror checkpoint must still merge.
	void aLinkedCloneOnAFullHistoryIsOneUndoStep()
	{
		const LimitGuard guard;
		MidiClip* a = newBeatClip();
		MidiClip* b = newBeatClip();
		MidiClip* spare = newBeatClip();
		QVERIFY(a != nullptr && b != nullptr && spare != nullptr);
		a->setStep(0, true);
		QVERIFY(linkPair(a, b));
		Engine::projectJournal()->clearJournal();
		QVERIFY(Engine::projectJournal()->setMaxUndoStates(3));
		fillHistory(spare, 3);
		QCOMPARE(undoDepth(), 3);

		a->cloneSteps();
		QCOMPARE(stepNoteCount(b), 2);
		// The cap of 3 still holds, and the gesture is ONE step on top: the two pushes each evict the oldest step
		// from the bottom (as ControlRegistry's bracket does), so one older step is gone and one remains.
		QCOMPARE(undoDepth(), 2);

		Engine::projectJournal()->undo();
		QCOMPARE(stepNoteCount(a), 1);
		QCOMPARE(stepNoteCount(b), 1);
	}

	//! A count cap of 1 is the smallest history: the gesture's two checkpoints must not evict each other.
	void aLinkedCloneUnderACapOfOneIsOneUndoStep()
	{
		const LimitGuard guard;
		MidiClip* a = newBeatClip();
		MidiClip* b = newBeatClip();
		QVERIFY(a != nullptr && b != nullptr);
		a->setStep(0, true);
		QVERIFY(linkPair(a, b));
		QVERIFY(Engine::projectJournal()->setMaxUndoStates(1));

		a->cloneSteps();
		QCOMPARE(stepNoteCount(b), 2);
		QCOMPARE(undoDepth(), 1);

		Engine::projectJournal()->undo();
		QCOMPARE(stepNoteCount(a), 1);
		QCOMPARE(stepNoteCount(b), 1);
	}

	//! The byte budget evicts too: with the smallest budget (1 byte) the newest step is kept alone.
	void aLinkedCloneUnderTheSmallestByteBudgetIsOneUndoStep()
	{
		const LimitGuard guard;
		MidiClip* a = newBeatClip();
		MidiClip* b = newBeatClip();
		MidiClip* spare = newBeatClip();
		QVERIFY(a != nullptr && b != nullptr && spare != nullptr);
		a->setStep(0, true);
		QVERIFY(linkPair(a, b));
		Engine::projectJournal()->clearJournal();
		fillHistory(spare, 2);
		QVERIFY(Engine::projectJournal()->setMaxUndoBytes(1));
		QCOMPARE(undoDepth(), 1);

		a->cloneSteps();
		QCOMPARE(stepNoteCount(b), 2);
		QCOMPARE(undoDepth(), 1);

		Engine::projectJournal()->undo();
		QCOMPARE(stepNoteCount(a), 1);
		QCOMPARE(stepNoteCount(b), 1);
	}
};

QTEST_GUILESS_MAIN(MidiClipStepUndoTest)
#include "MidiClipStepUndoTest.moc"
