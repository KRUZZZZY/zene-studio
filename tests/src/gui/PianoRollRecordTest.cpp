/*
 * PianoRollRecordTest.cpp - a live MIDI record pass in the real piano roll, offscreen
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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (if not, see COPYING); if not,
 * write to the Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

/*! The piano roll's live-record pass, in the real application offscreen.
 *
 *  A record pass is the one piano-roll path a test could not reach before: PianoRoll::record()
 *  arms the pass and Song::playMidiClip() starts the transport, and the pass's pending starts
 *  are fed by the instrument track's midiNoteOn / midiNoteOff signals - which a test emits
 *  directly, the way the MIDI input does.
 *
 *  The case here is the stale pending start: hold a key, stop the transport before its key-up,
 *  then record again and play the same pitch.  A start left over from the previous pass sits in
 *  front of the new one, so the release pairs with the OLD start and the note is recorded from
 *  where the abandoned pass began.
 *
 *  The other two suites here are the note-property edits that must be journal steps of their
 *  own: a wheel change and an accepted Enter Value dialog.  Both reach the clip through the
 *  real PianoRoll, and both are undone through the same ProjectJournal the Edit menu uses.
 */

#include <QtTest>

#include <algorithm>
#include <memory>
#include <unordered_set>
#include <vector>

#include <QApplication>
#include <QInputDialog>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTimer>
#include <QWheelEvent>

#include "ControlRegistry.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "Note.h"
#include "PianoRoll.h"
#include "ProjectJournal.h"
#include "RecordOptions.h"
#include "Song.h"
#include "Track.h"
#include "Timeline.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

constexpr int Pitch = 60;
constexpr tick_t FirstPassStart = 0;
constexpr tick_t SecondPassStart = 480;
constexpr tick_t PunchOut = 960;

//! Puts the record options back whatever way a case ends.
struct RecordOptionsGuard
{
	recordoptions::Options saved = recordoptions::options();
	~RecordOptionsGuard() { recordoptions::setOptions(saved); }
};

} // namespace

class PianoRollRecordTest : public QObject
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
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init()
	{
		Engine::getSong()->clearProject();
		m_track = Track::create(Track::Type::Instrument, Engine::getSong());
		QVERIFY(m_track != nullptr);
		auto* instrument = dynamic_cast<InstrumentTrack*>(m_track);
		QVERIFY(instrument != nullptr);
		m_clip = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(0)));
		QVERIFY(m_clip != nullptr);

		m_window = std::make_unique<PianoRollWindow>();
		m_window->resize(1200, 700);
		m_window->setCurrentMidiClip(m_clip);
		m_window->show();
		QVERIFY(QTest::qWaitForWindowExposed(m_window.get()));
	}

	void cleanup()
	{
		m_window->stop();
		Engine::getSong()->stop();
		m_window->setCurrentMidiClip(nullptr);
		m_window.reset();
		// The song owns the track and the shell owns its view: clearProject() removes both in
		// the order they were made, so the case does not free a track the view still points at.
		Engine::getSong()->clearProject();
		m_track = nullptr;
		m_clip = nullptr;
	}

	void quantizedStartAtPunchOutStaysInsidePunch()
	{
		auto* config = ConfigManager::inst();
		const QString old = config->value("midi", "autoquantize");
		Q_EMIT config->valueChanged("midi", "autoquantize", "1");
		RecordOptionsGuard guard;
		recordoptions::setOptions({0, 0, recordoptions::Mode::Replace});
		m_clip->addNote(Note(TimePos(24), TimePos(PunchOut), Pitch + 1), false);
		auto* instrument = dynamic_cast<InstrumentTrack*>(m_track);
		auto* song = Engine::getSong();
		auto& timeline = song->getTimeline(Song::PlayMode::MidiClip);
		timeline.setPunchRange(SecondPassStart, PunchOut);
		timeline.setPunchEnabled(true);
		m_window->record();
		Note held(TimePos(0), TimePos(0), Pitch);
		song->setPlayPos(PunchOut - 1, Song::PlayMode::MidiClip);
		Q_EMIT instrument->midiNoteOn(held);
		held.setLength(TimePos(48));
		song->setPlayPos(PunchOut + 47, Song::PlayMode::MidiClip);
		Q_EMIT instrument->midiNoteOff(held);
		Q_EMIT config->valueChanged("midi", "autoquantize", old);
		timeline.clearPunch();
		QCOMPARE(static_cast<int>(m_clip->notes().size()), 2);
		for (const Note* note : m_clip->notes())
		{
			if (note->key() == Pitch)
			{
				QVERIFY(note->pos().getTicks() + note->length().getTicks() <= PunchOut);
			}
		}
	}


	//! Cluster 1563: quantization that rounds a start DOWN below punch-in must not widen Replace to before the
	//! region either: the pre-pass note ending just before punch-in survives and the note keeps its start.
	void quantizedStartBelowPunchInKeepsItsStart()
	{
		const QString old = ConfigManager::inst()->value("midi", "autoquantize");
		Q_EMIT ConfigManager::inst()->valueChanged("midi", "autoquantize", "1");
		RecordOptionsGuard guard;
		recordoptions::setOptions({0, 0, recordoptions::Mode::Replace});
		const int beforeId = m_clip->addNote(Note(TimePos(12), TimePos(SecondPassStart - 10), Pitch), false)->id();
		auto* song = Engine::getSong();
		Timeline& timeline = song->getTimeline(Song::PlayMode::MidiClip);
		timeline.setPunchRange(SecondPassStart + 3, PunchOut);
		timeline.setPunchEnabled(true);
		m_window->record();
		Note held(TimePos(0), TimePos(0), Pitch);
		song->setPlayPos(SecondPassStart + 3, Song::PlayMode::MidiClip);
		Q_EMIT dynamic_cast<InstrumentTrack*>(m_track)->midiNoteOn(held);
		held.setLength(TimePos(100));
		song->setPlayPos(SecondPassStart + 103, Song::PlayMode::MidiClip);
		Q_EMIT dynamic_cast<InstrumentTrack*>(m_track)->midiNoteOff(held);
		Q_EMIT ConfigManager::inst()->valueChanged("midi", "autoquantize", old);
		timeline.clearPunch();
		QCOMPARE(static_cast<int>(m_clip->notes().size()), 2);
		for (const Note* note : m_clip->notes())
		{
			if (note->id() != beforeId) { QCOMPARE(static_cast<int>(note->pos()), static_cast<int>(SecondPassStart + 3)); }
		}
	}

	void aStopDuringAHeldNoteLeavesNoStartForTheNextPass()
	{
		auto* instrument = dynamic_cast<InstrumentTrack*>(m_track);

		// Pass one: the key goes down and is never released - the transport stops under it.
		m_window->record();
		QVERIFY(m_window->isRecording());
		QVERIFY(Engine::getSong()->isPlaying());
		Engine::getSong()->setPlayPos(FirstPassStart, Song::PlayMode::MidiClip);
		Note abandoned(TimePos(0), TimePos(0), Pitch);
		Q_EMIT instrument->midiNoteOn(abandoned);
		QCOMPARE(static_cast<int>(m_clip->notes().size()), 0);

		m_window->stop();
		QVERIFY(!m_window->isRecording());
		QVERIFY(!Engine::getSong()->isPlaying());

		// Pass two: the same pitch, a whole bar later, released properly.
		m_window->record();
		QVERIFY(m_window->isRecording());
		Engine::getSong()->setPlayPos(SecondPassStart, Song::PlayMode::MidiClip);
		Note secondPass(TimePos(0), TimePos(0), Pitch);
		Q_EMIT instrument->midiNoteOn(secondPass);
		Engine::getSong()->setPlayPos(SecondPassStart + 96, Song::PlayMode::MidiClip);
		secondPass.setLength(TimePos(96));
		Q_EMIT instrument->midiNoteOff(secondPass);

		QCOMPARE(static_cast<int>(m_clip->notes().size()), 1);
		// Exactly the second pass's note: it starts where that pass's key-down was, and lasts until its
		// key-up. A release that paired with the abandoned pass's start would move the start to tick 0.
		const Note* recorded = m_clip->notes().front();
		QCOMPARE(static_cast<int>(recorded->pos()), static_cast<int>(SecondPassStart));
		QCOMPARE(static_cast<int>(recorded->length()), 96);
	}

	//! new-p14-239: Replace in the piano roll's pass looks each earlier note up once (only when a recorded note
	//! overlaps it), so a dense clip costs work linear in its notes, not in notes * notes.
	void replaceOverADenseClipLooksUpEachEarlierNoteOnce()
	{
		auto* instrument = dynamic_cast<InstrumentTrack*>(m_track);
		constexpr int count = 200;
		std::vector<std::pair<tick_t, tick_t>> earlier;
		std::unordered_set<int> earlierIds;
		for (int i = 0; i < count; ++i)
		{
			const Note* added = m_clip->addNote(Note(TimePos(2), TimePos(i * 2), 40 + i % 40), false);
			earlier.emplace_back(i * 2, i * 2 + 2);
			earlierIds.insert(added->id());
		}
		QCOMPARE(static_cast<int>(m_clip->notes().size()), count);

		RecordOptionsGuard guard;
		recordoptions::setOptions({0, 0, recordoptions::Mode::Replace});

		m_window->record();
		QVERIFY(m_window->isRecording());
		QVERIFY(Engine::getSong()->isPlaying());
		const std::uint64_t examinedBefore = recordoptions::beforePassIdsExamined();
		struct Played { tick_t pos; tick_t length; int key; };
		const Played played[] = {{20, 40, 70}, {120, 40, 72}, {220, 40, 74}};
		for (const Played& p : played)
		{
			Engine::getSong()->setPlayPos(p.pos, Song::PlayMode::MidiClip);
			Note live(TimePos(0), TimePos(0), p.key);
			Q_EMIT instrument->midiNoteOn(live);
			Engine::getSong()->setPlayPos(p.pos + p.length, Song::PlayMode::MidiClip);
			live.setLength(TimePos(p.length));
			Q_EMIT instrument->midiNoteOff(live);
		}
		const std::uint64_t delta = recordoptions::beforePassIdsExamined() - examinedBefore;

		// The pass's own notes are the ones whose id was not there before it.
		int recordedCount = 0;
		int survivors = 0;
		for (const Note* note : m_clip->notes())
		{
			if (earlierIds.count(note->id()) != 0) { ++survivors; } else { ++recordedCount; }
		}
		QCOMPARE(recordedCount, 3);
		int overlapped = 0;
		for (const auto& [begin, end] : earlier)
		{
			const bool hit = std::any_of(std::begin(played), std::end(played), [&](const Played& p) {
				return begin < p.pos + p.length && p.pos < end;
			});
			if (hit) { ++overlapped; }
		}
		QVERIFY2(overlapped > 0 && overlapped < count, qPrintable(QString::number(overlapped)));
		QCOMPARE(survivors, count - overlapped);
		QCOMPARE(static_cast<int>(m_clip->notes().size()), count - overlapped + 3);
		// Proof capture, off by default: ZENE_PROOF_SCREENSHOT=<absolute .png> writes the roll after the pass
		// through the control surface's own window.screenshot (the active window: this piano roll).
		if (const QString shot = qEnvironmentVariable("ZENE_PROOF_SCREENSHOT"); !shot.isEmpty())
		{
			m_window->activateWindow();
			QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
			const ControlResult saved = ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
				{{QStringLiteral("path"), shot}, {QStringLiteral("window"), QStringLiteral("active")}});
			QVERIFY2(saved.ok, qPrintable(saved.errorMessage));
		}
		QVERIFY2(delta <= std::uint64_t(count), qPrintable(QStringLiteral("before-pass ids examined: %1, bound %2")
			.arg(delta).arg(count)));
	}

	//! Q050-039: the live handle an MPE note-off stamps its release velocity on
	//! is the Note the roll's record pass is handed, so the note it saves keeps
	//! that velocity (PianoRoll::finishRecordNote).
	void theRecordedNoteKeepsTheReleaseVelocityOfItsNoteOff()
	{
		auto* instrument = dynamic_cast<InstrumentTrack*>(m_track);

		m_window->record();
		QVERIFY(m_window->isRecording());
		QVERIFY(Engine::getSong()->isPlaying());
		Engine::getSong()->setPlayPos(FirstPassStart, Song::PlayMode::MidiClip);

		Note liveNote(TimePos(0), TimePos(0), Pitch);
		Q_EMIT instrument->midiNoteOn(liveNote);

		// The key-up as the MPE input path hands it to the roll: the note-off
		// velocity rides on the note (InstrumentTrack::trackMpeInputEvent).
		liveNote.setLength(TimePos(96));
		liveNote.setReleaseVelocity(96);
		Engine::getSong()->setPlayPos(FirstPassStart + 96, Song::PlayMode::MidiClip);
		Q_EMIT instrument->midiNoteOff(liveNote);

		QCOMPARE(static_cast<int>(m_clip->notes().size()), 1);
		QCOMPARE(m_clip->notes().front()->releaseVelocity(), 96);
	}

	//! A live start is paired with the release of its OWN note handle, not merely with the
	//! next release of the same pitch.  Two overlapping starts of one pitch - what MPE sends
	//! on two member channels - released in the opposite order must keep their own start
	//! positions and lengths.
	void overlappingStartsOfOnePitchKeepTheirOwnRelease()
	{
		auto* instrument = dynamic_cast<InstrumentTrack*>(m_track);

		m_window->record();
		QVERIFY(m_window->isRecording());
		QVERIFY(Engine::getSong()->isPlaying());

		Note first(TimePos(0), TimePos(0), Pitch);
		Note second(TimePos(0), TimePos(0), Pitch);

		Engine::getSong()->setPlayPos(FirstPassStart, Song::PlayMode::MidiClip);
		Q_EMIT instrument->midiNoteOn(first);
		Engine::getSong()->setPlayPos(FirstPassStart + 96, Song::PlayMode::MidiClip);
		Q_EMIT instrument->midiNoteOn(second);

		// The key-ups arrive in the opposite order; each carries its own handle identity and
		// the length the engine stamped on it before emitting midiNoteOff.
		second.setLength(TimePos(96));
		Engine::getSong()->setPlayPos(FirstPassStart + 192, Song::PlayMode::MidiClip);
		Q_EMIT instrument->midiNoteOff(second);
		first.setLength(TimePos(240));
		Engine::getSong()->setPlayPos(FirstPassStart + 240, Song::PlayMode::MidiClip);
		Q_EMIT instrument->midiNoteOff(first);

		QCOMPARE(static_cast<int>(m_clip->notes().size()), 2);
		const Note* atZero = nullptr;
		const Note* at96 = nullptr;
		for (const Note* note : m_clip->notes())
		{
			if (note->pos() == TimePos(0)) { atZero = note; }
			if (note->pos() == TimePos(96)) { at96 = note; }
		}
		QVERIFY(atZero != nullptr);
		QVERIFY(at96 != nullptr);
		// Key-only pairing gives these the swapped lengths (96 / 240).
		QCOMPARE(static_cast<int>(atZero->length()), 240);
		QCOMPARE(static_cast<int>(at96->length()), 96);
	}

	//! A note-on outside an armed punch window has no pending start. Its later key-up must not
	//! fall back to pitch and consume another same-pitch handle that started inside the window.
	void releaseForPunchRejectedStartDoesNotConsumeSamePitchStart()
	{
		auto* instrument = dynamic_cast<InstrumentTrack*>(m_track);
		auto* song = Engine::getSong();
		Timeline& timeline = song->getTimeline(Song::PlayMode::MidiClip);
		timeline.setPunchRange(SecondPassStart, SecondPassStart + 480);
		timeline.setPunchEnabled(true);

		m_window->record();
		QVERIFY(m_window->isRecording());
		QVERIFY(song->isPlaying());

		Note outside(TimePos(0), TimePos(0), Pitch);
		Note inside(TimePos(0), TimePos(0), Pitch);
		song->setPlayPos(FirstPassStart, Song::PlayMode::MidiClip);
		Q_EMIT instrument->midiNoteOn(outside); // excluded by punch-in
		song->setPlayPos(SecondPassStart, Song::PlayMode::MidiClip);
		Q_EMIT instrument->midiNoteOn(inside); // pending, with the same pitch

		outside.setLength(TimePos(192));
		song->setPlayPos(SecondPassStart + 96, Song::PlayMode::MidiClip);
		Q_EMIT instrument->midiNoteOff(outside);
		QCOMPARE(static_cast<int>(m_clip->notes().size()), 0);

		inside.setLength(TimePos(144));
		song->setPlayPos(SecondPassStart + 144, Song::PlayMode::MidiClip);
		Q_EMIT instrument->midiNoteOff(inside);
		QCOMPARE(static_cast<int>(m_clip->notes().size()), 1);
		QCOMPARE(static_cast<int>(m_clip->notes().front()->pos()), static_cast<int>(SecondPassStart));
		QCOMPARE(static_cast<int>(m_clip->notes().front()->length()), 144);
	}

	//! Cluster 1563: a note started inside the punch region and released after punch-out ends at
	//! punch-out. Gating on the note-on alone recorded the whole held length.
	void aNoteHeldPastPunchOutIsClippedToPunchOut()
	{
		holdPastPunchOut();
		QCOMPARE(static_cast<int>(m_clip->notes().size()), 1);
		QCOMPARE(static_cast<int>(m_clip->notes().front()->pos()), PunchOut - 96);
		QCOMPARE(static_cast<int>(m_clip->notes().front()->length()), 96);
		saveProofScreenshot();
	}

	//! Cluster 1563: in Replace mode the clipped interval is all a recorded note replaces - a
	//! pre-pass note that lies wholly after punch-out survives, one inside the region is erased.
	void replaceOnlyErasesPrePassNotesInsideThePunchRegion()
	{
		RecordOptionsGuard guard;
		recordoptions::setOptions({0, 0, recordoptions::Mode::Replace});
		const Note* inside = m_clip->addNote(Note(TimePos(24), TimePos(PunchOut - 60), Pitch + 1), false);
		const Note* beyond = m_clip->addNote(Note(TimePos(50), TimePos(PunchOut + 100), Pitch + 2), false);
		const int insideId = inside->id();
		const int beyondId = beyond->id();

		holdPastPunchOut();

		bool insideSurvived = false;
		bool beyondSurvived = false;
		for (const Note* note : m_clip->notes())
		{
			insideSurvived = insideSurvived || note->id() == insideId;
			beyondSurvived = beyondSurvived || note->id() == beyondId;
		}
		QVERIFY(!insideSurvived);
		QVERIFY(beyondSurvived);
		QCOMPARE(static_cast<int>(m_clip->notes().size()), 2);
	}


	//! A wheel edit of the note volume is one journal step: Undo puts the volume back instead
	//! of leaving the wheel change (and unwinding an older checkpoint).
	void aWheelEditIsOneJournalStepAndUndoRestoresTheVolume()
	{
		Note* note = m_clip->addNote(Note(TimePos(96), TimePos(0), Pitch, DefaultVolume), false);
		QVERIFY(note != nullptr);
		note->setSelected(true);

		PianoRoll* roll = m_window->findChild<PianoRoll*>();
		QVERIFY(roll != nullptr);

		const int depth = Engine::projectJournal()->undoDepth();
		QWheelEvent up(QPointF(100, roll->height() - 50), QPointF(100, roll->height() - 50),
			QPoint(0, 0), QPoint(0, 120), Qt::MouseButtons(), Qt::KeyboardModifiers(),
			Qt::ScrollPhase(), false);
		QApplication::sendEvent(roll, &up);

		QCOMPARE(static_cast<int>(note->getVolume()), static_cast<int>(DefaultVolume) + 1);
		QCOMPARE(Engine::projectJournal()->undoDepth(), depth + 1);

		Engine::projectJournal()->undo();
		QCOMPARE(static_cast<int>(m_clip->notes().size()), 1);
		QCOMPARE(static_cast<int>(m_clip->notes().front()->getVolume()), static_cast<int>(DefaultVolume));
	}

	//! An accepted Enter Value is one journal step through its real caller.  The mouse press
	//! that precedes the double click checkpoints the edit area already, so the dialog's
	//! change reverses with it; this guard fails if that caller checkpoint is removed.
	void anAcceptedEnterValueIsOneJournalStepThroughTheMousePath()
	{
		Note* note = m_clip->addNote(Note(TimePos(96), TimePos(0), Pitch, DefaultVolume), false);
		QVERIFY(note != nullptr);
		note->setSelected(true);

		PianoRoll* roll = m_window->findChild<PianoRoll*>();
		QVERIFY(roll != nullptr);
		const QPoint point(100, roll->height() - 50);

		const int depth = Engine::projectJournal()->undoDepth();
		// A real double click is a press (which journals the edit area) followed by the
		// double-click event; QTest::mouseDClick sends only the latter in this build.
		QTest::mouseClick(roll, Qt::LeftButton, Qt::NoModifier, point);
		QCOMPARE(Engine::projectJournal()->undoDepth(), depth + 1);

		bool dialogDriven = false;
		QTimer::singleShot(0, [&dialogDriven] {
			auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
			if (dialog == nullptr) { return; }
			auto* spin = dialog->findChild<QSpinBox*>();
			if (spin == nullptr) { dialog->reject(); return; }
			spin->setValue(64);
			dialog->accept();
			dialogDriven = true;
		});
		QTest::mouseDClick(roll, Qt::LeftButton, Qt::NoModifier, point);
		QVERIFY(dialogDriven);

		QCOMPARE(static_cast<int>(note->getVolume()), 64);
		QCOMPARE(Engine::projectJournal()->undoDepth(), depth + 1);

		Engine::projectJournal()->undo();
		QCOMPARE(static_cast<int>(m_clip->notes().size()), 1);
		QCOMPARE(static_cast<int>(m_clip->notes().front()->getVolume()), static_cast<int>(DefaultVolume));
	}

private:
	//! Proof capture, off by default: ZENE_PROOF_SCREENSHOT=<absolute .png> writes the active window (this roll).
	void saveProofScreenshot()
	{
		const QString shot = qEnvironmentVariable("ZENE_PROOF_SCREENSHOT");
		if (shot.isEmpty()) { return; }
		m_window->activateWindow();
		QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
		const ControlResult saved = ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), shot}, {QStringLiteral("window"), QStringLiteral("active")}});
		QVERIFY2(saved.ok, qPrintable(saved.errorMessage));
	}

	//! Arms [SecondPassStart, PunchOut), starts a note 96 ticks before punch-out and releases it 192 ticks after.
	void holdPastPunchOut()
	{
		auto* instrument = dynamic_cast<InstrumentTrack*>(m_track);
		auto* song = Engine::getSong();
		Timeline& timeline = song->getTimeline(Song::PlayMode::MidiClip);
		timeline.setPunchRange(SecondPassStart, PunchOut);
		timeline.setPunchEnabled(true);

		m_window->record();
		QVERIFY(m_window->isRecording());
		QVERIFY(song->isPlaying());

		Note held(TimePos(0), TimePos(0), Pitch);
		song->setPlayPos(PunchOut - 96, Song::PlayMode::MidiClip);
		Q_EMIT instrument->midiNoteOn(held);
		held.setLength(TimePos(288));
		song->setPlayPos(PunchOut + 192, Song::PlayMode::MidiClip);
		Q_EMIT instrument->midiNoteOff(held);
	}

	QTemporaryDir m_home;
	Track* m_track = nullptr;
	MidiClip* m_clip = nullptr;
	std::unique_ptr<PianoRollWindow> m_window;
};

QTEST_MAIN(PianoRollRecordTest)
#include "PianoRollRecordTest.moc"
