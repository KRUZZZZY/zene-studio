/*
 * PianoRollBenchmarkTest.cpp - R7.3: the piano roll's frame time at 1k, 5k, 10k and 50k notes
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

/*! The relief plan's R7.3: frame time, offscreen, for the real PianoRollWindow over clips of
 *  1 000, 5 000, 10 000 and 50 000 notes, at the default zoom and at 12.5%, so R8.8 (a successor editor) has a number to beat.
 *
 *  A frame is one grab() of the window at 1600 x 900: a full paint of the roll, its keyboard
 *  and its note-property area, which is what a scroll or a zoom costs. Each size is the MEDIAN
 *  of five frames after one warm-up, printed as a PIANOROLL_BENCH line.
 *
 *  THE GATE, and why it is opt-in. The plan asks for a regression gate at +20%, and a timing
 *  is only comparable on the machine that took it: the hosted runners vary by more than that
 *  between runs. So the test always MEASURES and always asserts a sanity bound (a frame under
 *  five seconds - a hang, not a slowdown), and it compares against a baseline only when
 *  ZENE_BENCH_BASELINE names a file of "notes<TAB>ms" lines taken on the same machine; with
 *  ZENE_BENCH_WRITE it writes that file instead. docs record this box's numbers.
 */

#include <QtTest>

#include <QElapsedTimer>
#include <QImage>
#include <QMap>
#include <QTimer>

#include <algorithm>
#include <cstdlib>
#include <limits>
#include <new>
#include <vector>

#include "../core/BenchmarkBaseline.h"
#include "ComboBox.h"
#include "ControlRegistry.h"
#include "NoteCanvas.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "Note.h"
#include "NoteEditor.h"
#include "Piano.h"
#include "Song.h"
#include "StepRecorderWidget.h"

// StepRecorder's pending notes are private; the lifetime regression below reads them directly.
#define private public
#include "StepRecorder.h"
#include "PianoRoll.h"
#undef private

// ---- pending-step-note lifetime probe -------------------------------------
// The regression needs to know whether one specific heap block (a pending StepNote) is freed,
// so the global operator delete records when the tracked pointer is returned to the heap.
namespace
{

void* s_trackedPendingStepNote = nullptr;
bool s_trackedPendingStepNoteDeleted = false;

void trackedDelete(void* ptr) noexcept
{
	if (ptr != nullptr && ptr == s_trackedPendingStepNote)
	{
		s_trackedPendingStepNoteDeleted = true;
	}
	std::free(ptr);
}

} // namespace

void* operator new(std::size_t size)
{
	if (void* ptr = std::malloc(size != 0 ? size : 1)) { return ptr; }
	throw std::bad_alloc();
}

void* operator new[](std::size_t size)
{
	return ::operator new(size);
}

void* operator new(std::size_t size, const std::nothrow_t&) noexcept
{
	try { return ::operator new(size); }
	catch (...) { return nullptr; }
}

void* operator new[](std::size_t size, const std::nothrow_t& tag) noexcept
{
	return ::operator new(size, tag);
}

void operator delete(void* ptr) noexcept { trackedDelete(ptr); }
void operator delete[](void* ptr) noexcept { trackedDelete(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { trackedDelete(ptr); }
void operator delete[](void* ptr, std::size_t) noexcept { trackedDelete(ptr); }
void operator delete(void* ptr, const std::nothrow_t&) noexcept { trackedDelete(ptr); }
void operator delete[](void* ptr, const std::nothrow_t&) noexcept { trackedDelete(ptr); }

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! @a count notes: sixteenth notes walking up and down four octaves, bar after bar.
void fill(MidiClip* clip, int count)
{
	for (int i = 0; i < count; ++i)
	{
		const int key = 36 + (i * 7) % 48;
		clip->addNote(Note(TimePos(12), TimePos(i * 12), key), false);
	}
	clip->rearrangeAllNotes();
}

//! The window's horizontal zoom (the toolbar combo box its tooltip names); nullptr if not found.
ComboBoxModel* zoomOf(PianoRollWindow& window)
{
	for (ComboBox* box : window.findChildren<ComboBox*>())
	{
		if (box->toolTip() == PianoRollWindow::tr("Horizontal zooming")) { return box->model(); }
	}
	return nullptr;
}

//! The state a step is in while its note is held: the step length start() would set, then one key
//! down, which advances the step forwards and gives it that length. start() itself shows the step
//! hint through TextFloat, which needs the GUI main window and crashes headless (see the length
//! tests below); set the recording flag and step length directly instead.
void beginHeldStep(StepRecorder& recorder)
{
	recorder.m_isRecording = true;
	recorder.setStepsLength(TimePos(192));
	recorder.notePressed(Note(TimePos(0), TimePos(0), 60));
}

template <typename Window>
double medianFrameMs(Window& window)
{
	window.grab();  // warm-up: caches, first layout
	std::vector<double> frames;
	for (int i = 0; i < 5; ++i)
	{
		QElapsedTimer timer;
		timer.start();
		window.grab();
		frames.push_back(static_cast<double>(timer.nsecsElapsed()) / 1.0e6);
	}
	std::sort(frames.begin(), frames.end());
	return frames[2];
}

//! The off-screen note of the overflow regression: 2^23 + 12 ticks after the viewport.
constexpr int FarNoteTick = (1 << 23) + 12;

//! The first pixel where two frames of the same widget differ, or (-1, -1) when they match.
QPoint differingPixel(const QImage& a, const QImage& b)
{
	if (a.size() != b.size()) { return QPoint(0, 0); }
	for (int y = 0; y < a.height(); ++y)
	{
		for (int x = 0; x < a.width(); ++x)
		{
			if (a.pixel(x, y) != b.pixel(x, y)) { return QPoint(x, y); }
		}
	}
	return QPoint(-1, -1);
}

} // namespace

class PianoRollBenchmarkTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);  // the note editor reads the scale context through scale.get_state
	}
	void cleanupTestCase() { Engine::destroy(); }

	// Closing the piano roll while a step note is still pending must free that note.
	void destructionReleasesPendingStepNotes()
	{
		s_trackedPendingStepNote = nullptr;
		s_trackedPendingStepNoteDeleted = false;
		auto* pianoRoll = new PianoRoll();
		pianoRoll->m_stepRecorder.notePressed(Note(TimePos(0), TimePos(0), 60));
		QCOMPARE(pianoRoll->m_stepRecorder.m_curStepNotes.size(), std::size_t{1});
		s_trackedPendingStepNote = pianoRoll->m_stepRecorder.m_curStepNotes.front();

		delete pianoRoll;

		QVERIFY(s_trackedPendingStepNoteDeleted);
		s_trackedPendingStepNote = nullptr;
	}

	// Stopping while a note is held abandons the step in progress: nothing may stay pending for the
	// piano roll to paint as the current step note (its paint loop reads getCurStepNotes()).
	void stoppingWithAHeldNoteDiscardsTheStep()
	{
		auto* pianoRoll = new PianoRoll();
		StepRecorder& recorder = pianoRoll->m_stepRecorder;
		beginHeldStep(recorder);
		QVERIFY(recorder.isRecording());
		QCOMPARE(recorder.getCurStepNotes().size(), std::size_t{1});

		recorder.stop();

		QVERIFY(!recorder.isRecording());
		QVERIFY(recorder.getCurStepNotes().empty());
		// the step length can still be changed after the stop; it must not revive the abandoned step
		recorder.setStepsLength(TimePos(96));
		QVERIFY(recorder.getCurStepNotes().empty());
		delete pianoRoll;
	}

	// A release that arrives after recording stopped must not apply the abandoned step to the clip.
	void aReleaseAfterStoppingAddsNoNote()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);

		auto* pianoRoll = new PianoRoll();
		StepRecorder& recorder = pianoRoll->m_stepRecorder;
		recorder.setCurrentMidiClip(clip);
		beginHeldStep(recorder);
		QVERIFY(recorder.isRecording());
		QCOMPARE(recorder.getCurStepNotes().size(), std::size_t{1});

		recorder.stop();
		QVERIFY(!recorder.isRecording());
		recorder.noteReleased(Note(TimePos(0), TimePos(0), 60));

		QVERIFY2(clip->notes().empty(), "the step abandoned by stop() was written to the clip");
		QVERIFY(recorder.getCurStepNotes().empty());
		// stopping again with no step in progress must change nothing
		recorder.stop();
		QVERIFY(clip->notes().empty());
		delete pianoRoll;
		delete track;
	}

	// A zero step length gives an in-progress step zero length; changing the length then has no
	// steps to scale from and must not divide by the old zero length.
	// start() is not used: it shows the step hint through TextFloat, which needs the GUI main window
	// and crashes headless. Its first action is setStepsLength(stepLength), which is set directly here.
	void changingLengthOfZeroLengthStepIsSafe()
	{
		auto* pianoRoll = new PianoRoll();
		StepRecorder& recorder = pianoRoll->m_stepRecorder;
		recorder.setStepsLength(TimePos(0));
		recorder.notePressed(Note(TimePos(0), TimePos(0), 60));
		QVERIFY(recorder.m_isStepInProgress);

		recorder.setStepsLength(TimePos(192));
		QCOMPARE(recorder.m_stepsLength.getTicks(), 192);
		QCOMPARE(recorder.m_curStepLength.getTicks(), 0);

		recorder.setStepsLength(TimePos(0));
		QCOMPARE(recorder.m_curStepLength.getTicks(), 0);
		delete pianoRoll;
	}

	// Rescaling an in-progress step keeps its number of steps: two 192-tick steps become two 96-tick steps.
	void rescalingInProgressStepKeepsStepCount()
	{
		auto* pianoRoll = new PianoRoll();
		StepRecorder& recorder = pianoRoll->m_stepRecorder;
		recorder.setStepsLength(TimePos(192));  // the length start() would set; see the test above
		recorder.notePressed(Note(TimePos(0), TimePos(0), 60));
		recorder.stepForwards();
		QCOMPARE(recorder.m_curStepLength.getTicks(), 384);

		recorder.setStepsLength(TimePos(96));
		QCOMPARE(recorder.m_curStepLength.getTicks(), 192);
		delete pianoRoll;
	}

	// Destroying the recorder's clip while a step is in progress must clear the recorder's
	// clip reference and discard the pending step, so completing the step afterwards does not
	// dereference the destroyed clip. The recorder is given the clip directly, not through
	// PianoRoll::setCurrentMidiClip (which clears it via PianoRoll::hideMidiClip), so this
	// isolates StepRecorder's own lifetime handling: deleting the track destroys the clip
	// exactly as deleting/undoing it in the arranger would.
	void completingStepAfterClipDestroyedIsSafe()
	{
		auto* pianoRoll = new PianoRoll();
		StepRecorder& recorder = pianoRoll->m_stepRecorder;
		recorder.setStepsLength(TimePos(192));
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		recorder.setCurrentMidiClip(clip);
		QCOMPARE(recorder.m_midiClip, clip);
		recorder.notePressed(Note(TimePos(0), TimePos(0), 60));
		QVERIFY(recorder.m_isStepInProgress);
		QCOMPARE(recorder.m_curStepLength.getTicks(), 192);

		delete track; // destroys the clip the recorder still points at

		QVERIFY(recorder.m_midiClip == nullptr);
		QVERIFY(!recorder.m_isStepInProgress);
		QVERIFY(recorder.m_curStepNotes.empty());
		recorder.noteReleased(Note(TimePos(0), TimePos(0), 60));
		QVERIFY(!recorder.m_isStepInProgress);

		// Completing a fresh step with no clip at all must be safe too.
		recorder.notePressed(Note(TimePos(0), TimePos(0), 62));
		QVERIFY(recorder.m_isStepInProgress);
		recorder.noteReleased(Note(TimePos(0), TimePos(0), 62));
		QVERIFY(!recorder.m_isStepInProgress);
		QVERIFY(recorder.m_curStepNotes.empty());
		delete pianoRoll;
	}

	// Normal path, unchanged by the lifetime fix: completing a step on a live clip adds its
	// note to that clip, and switching clips mid-step dismisses the pending step.
	void completingStepAddsNoteToLiveClip()
	{
		auto* pianoRoll = new PianoRoll();
		StepRecorder& recorder = pianoRoll->m_stepRecorder;
		recorder.setStepsLength(TimePos(192));
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		auto* otherClip = dynamic_cast<MidiClip*>(track->createClip(TimePos(192)));
		QVERIFY(otherClip != nullptr);
		recorder.setCurrentMidiClip(clip);
		recorder.notePressed(Note(TimePos(0), TimePos(0), 60));
		recorder.noteReleased(Note(TimePos(0), TimePos(0), 60));
		QCOMPARE(static_cast<int>(clip->notes().size()), 1);
		QCOMPARE(clip->notes().front()->key(), 60);
		QCOMPARE(clip->notes().front()->length().getTicks(), 192);
		QVERIFY(!recorder.m_isStepInProgress);

		recorder.notePressed(Note(TimePos(0), TimePos(0), 64));
		QVERIFY(recorder.m_isStepInProgress);
		recorder.setCurrentMidiClip(otherClip);
		QVERIFY(!recorder.m_isStepInProgress);
		QVERIFY(recorder.m_curStepNotes.empty());
		recorder.noteReleased(Note(TimePos(0), TimePos(0), 64));
		QCOMPARE(static_cast<int>(otherClip->notes().size()), 0);

		recorder.notePressed(Note(TimePos(0), TimePos(0), 65));
		recorder.noteReleased(Note(TimePos(0), TimePos(0), 65));
		QCOMPARE(static_cast<int>(otherClip->notes().size()), 1);
		QCOMPARE(otherClip->notes().front()->key(), 65);
		QCOMPARE(static_cast<int>(clip->notes().size()), 1);
		delete track;
		delete pianoRoll;
	}

	void invalidKeysAreSafe()
	{
		Piano piano(nullptr);
		QVERIFY(!Piano::isBlackKey(NumKeys));
		// Negative keys, including ones whose remainder would be negative, must not index KEY_ORDER.
		for (const int key : {-1, -KeysPerOctave - 1, std::numeric_limits<int>::min(), NumKeys})
		{
			QVERIFY(!piano.isKeyPressed(key));
			QVERIFY(!Piano::isBlackKey(key));
			QVERIFY(!Piano::isWhiteKey(key));
		}
	}

	void invalidKeysAreNotPressed()
	{
		struct GuardedPiano
		{
			Piano piano{nullptr};
			bool guard = true;
		};
		GuardedPiano guarded;

		QVERIFY(!guarded.piano.isKeyPressed(-1));
		QVERIFY(!guarded.piano.isKeyPressed(NumKeys));
	}

	/*! A note far outside the viewport must paint nothing.
	 *
	 *  Every note's x is its tick delta times the roll's pixels per bar. At the widest zoom
	 *  (8 * 12 * 16 = 1536 pixels per bar) the note this test adds is 2^23 + 12 ticks away,
	 *  which is 67108960 pixels: outside the frame. The int product 12884920320 wraps to
	 *  18432, and divided by 192 that is x = 96 - inside the note area, between the two notes
	 *  that really are there. The off-screen note must leave the frame unchanged.
	 *
	 *  The note is past MaxSongLength, which Note::loadSettings caps at 1919808 ticks, so this
	 *  is the finding's own scenario driven through the model. The last tick a project can
	 *  hold, 1919807, overflows the same product at this zoom (2948823552), where the wrapped
	 *  value happens to fall outside the frame - which is why the cap did not hide the defect.
	 */
	void aNoteFarOutsideTheViewportPaintsNothing()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		clip->addNote(Note(TimePos(12), TimePos(0), 60), false);
		clip->addNote(Note(TimePos(12), TimePos(24), 60), false);
		// A fixed length keeps the out-of-bounds shade in one place while the notes change.
		clip->setAutoResize(false);
		clip->changeLength(TimePos(400));
		QCOMPARE(clip->length().getTicks(), 400);

		PianoRollWindow window;
		window.resize(1200, 700);
		window.setCurrentMidiClip(clip);
		window.show();
		QVERIFY(QTest::qWaitForWindowExposed(&window));
		ComboBoxModel* zoom = zoomOf(window);
		QVERIFY2(zoom != nullptr, "no horizontal zoom control on the piano-roll window");
		zoom->setValue(zoom->size() - 1);  // the widest zoom: 8 * DEFAULT_PR_PPB pixels per bar
		const QImage nearFrame = window.grab().toImage();

		clip->addNote(Note(TimePos(12), TimePos(FarNoteTick), 60), false);
		QCOMPARE(clip->length().getTicks(), 400);
		const QImage farFrame = window.grab().toImage();
		clip->clearNotes();
		const QImage emptyFrame = window.grab().toImage();
		window.hide();
		delete track;

		QVERIFY2(!nearFrame.isNull(), "the piano roll painted no frame at all");
		QVERIFY2(differingPixel(nearFrame, emptyFrame) != QPoint(-1, -1),
			"the two notes in view painted nothing, so the frame comparison would prove nothing");
		const QPoint firstDiffering = differingPixel(farFrame, nearFrame);
		QVERIFY2(firstDiffering == QPoint(-1, -1), qPrintable(QStringLiteral(
			"the note %1 ticks out of view painted the frame at %2,%3")
			.arg(FarNoteTick).arg(firstDiffering.x()).arg(firstDiffering.y())));
	}

	/*! A note spanning the whole song must stay visible at the widest zoom.
	 *
	 *  A note's width is its length times the roll's pixels per bar. The longest note a
	 *  project can hold is MaxSongLength = 9999 * 192 = 1919808 ticks (Note::loadSettings
	 *  clamps to it), which at the widest zoom (8 * 12 * 16 = 1536 pixels per bar) is
	 *  15360000 pixels. The int product 1919808 * 1536 = 2948825088 wraps to -1346142208,
	 *  so the width came out NEGATIVE and the note failed the "in the visible area" test.
	 */
	void aNoteSpanningTheSongStaysVisibleAtTheWidestZoom()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		clip->setAutoResize(false);
		clip->changeLength(TimePos(MaxSongLength));
		QCOMPARE(clip->length().getTicks(), static_cast<int>(MaxSongLength));
		clip->addNote(Note(TimePos(MaxSongLength), TimePos(0), 60), false);

		PianoRollWindow window;
		window.resize(1200, 700);
		window.setCurrentMidiClip(clip);
		window.show();
		QVERIFY(QTest::qWaitForWindowExposed(&window));
		ComboBoxModel* zoom = zoomOf(window);
		QVERIFY2(zoom != nullptr, "no horizontal zoom control on the piano-roll window");
		zoom->setValue(zoom->size() - 1);  // the widest zoom: 8 * DEFAULT_PR_PPB pixels per bar
		const QImage noteFrame = window.grab().toImage();
		clip->clearNotes();
		const QImage emptyFrame = window.grab().toImage();
		window.hide();
		delete track;

		QVERIFY2(!noteFrame.isNull(), "the piano roll painted no frame at all");
		QVERIFY2(differingPixel(noteFrame, emptyFrame) != QPoint(-1, -1),
			"the note spanning the whole song painted nothing at the widest zoom");
	}

	void frameTimeAtFourSizes()
	{
		QMap<QString, double> measured;
		for (const int notes : {1000, 5000, 10000, 50000})
		{
			auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
			QVERIFY(track != nullptr);
			auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
			QVERIFY(clip != nullptr);
			fill(clip, notes);
			QCOMPARE(static_cast<int>(clip->notes().size()), notes);

			PianoRollWindow window;
			window.resize(1600, 900);
			window.setCurrentMidiClip(clip);
			window.show();
			QVERIFY(QTest::qWaitForWindowExposed(&window));
			const double ms = medianFrameMs(window);
			measured.insert(QString::number(notes), ms);
			// Zoomed all the way out (12.5%) every note of a long clip is on screen at once: the
			// case a successor editor has to survive, and the one the default zoom hides.
			ComboBoxModel* zoom = zoomOf(window);
			QVERIFY2(zoom != nullptr, "no horizontal zoom control on the piano-roll window");
			const int defaultZoom = zoom->value();
			zoom->setValue(0);
			const double outMs = medianFrameMs(window);
			zoom->setValue(defaultZoom);
			measured.insert(QStringLiteral("%1@12.5%").arg(notes), outMs);
			std::printf("PIANOROLL_BENCH notes=%d frame_ms=%.2f zoomed_out_ms=%.2f\n", notes, ms, outMs);
			QVERIFY2(ms < 5000.0 && outMs < 5000.0,
				qPrintable(QStringLiteral("a %1-note frame took %2 ms (%3 zoomed out)").arg(notes).arg(ms).arg(outMs)));
			window.hide();

			// The 0.5.0 note editor (docs/NOTE-EDITOR.md) over the same clip, at its default zoom
			// and at its widest - which is wide enough that a long clip puts thousands of notes on
			// screen at once, the case the classic roll's 12.5% floor could not show.
			NoteEditor editor;
			editor.resize(1600, 900);
			editor.setClip(clip);
			editor.show();
			QVERIFY(QTest::qWaitForWindowExposed(&editor));
			editor.setZoom(0.25);
			const double neMs = medianFrameMs(editor);
			editor.setZoom(NoteGrid::minPixelsPerTick);
			const auto [first, last] = editor.canvas()->visibleRange();
			const double neOutMs = medianFrameMs(editor);
			measured.insert(QStringLiteral("ne:%1").arg(notes), neMs);
			measured.insert(QStringLiteral("ne:%1@widest").arg(notes), neOutMs);
			std::printf("NOTEEDITOR_BENCH notes=%d frame_ms=%.2f widest_ms=%.2f on_screen_widest=%d\n",
				notes, neMs, neOutMs, last - first);
			// The successor's own bar, and the one comparison that holds on any machine: with the
			// same ~1 000 notes on screen (the classic roll's widest view of this fill), the note
			// editor's frame is no slower than the classic roll's. Measured on the development
			// box: 4.0 ms against 13.1 ms (docs/PIANO-ROLL-BENCHMARK.md).
			if (notes == 1000)
			{
				QVERIFY2(neOutMs <= outMs, qPrintable(QStringLiteral("the note editor drew 1000 on-screen notes in "
					"%1 ms, the classic roll in %2 ms").arg(neOutMs).arg(outMs)));
			}
			QVERIFY2(neMs < 5000.0 && neOutMs < 5000.0,
				qPrintable(QStringLiteral("a %1-note note-editor frame took %2 ms (%3 widest)").arg(notes).arg(neMs).arg(neOutMs)));
			editor.hide();
			editor.setClip(nullptr);
			delete track;
		}
		benchtest::compareOrWriteBaseline(measured);
	}

};

QTEST_MAIN(PianoRollBenchmarkTest)
#include "PianoRollBenchmarkTest.moc"
