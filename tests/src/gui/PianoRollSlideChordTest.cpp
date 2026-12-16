/*
 * PianoRollSlideChordTest.cpp - the slide tool's chord is regular notes, an arpeggio is a slide chain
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
 * License along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 */

/*! cluster new-p12-172: with the slide tool on, drawing a chord marked EVERY tone a slide.
 *
 *  A slide note is defined by what it glides FROM: "the nearest preceding note in the same
 *  clip" (include/Note.h:152-158), and the engine picks that note as the one before it in
 *  playback order (src/tracks/InstrumentTrackNotes.cpp:96-101, `*( note - 1 )`). The chord
 *  loop in PianoRoll::mousePressEvent (src/gui/editors/PianoRoll.cpp) put the same flag on
 *  the drawn tone and on every tone the chord adds, but in chord mode those tones start at
 *  the SAME tick as the drawn one - and the clip keeps the HIGHEST key first among the notes
 *  on one tick (Note::lessThan, include/Note.h:304-316), so the note before a chord tone in
 *  playback order is a simultaneous sibling: the drawn tone, the lowest, always follows the
 *  tone above it. Each tone glided from a note that starts with it, and the roll drew a
 *  connector between simultaneous notes. The defined behaviour is therefore: a chord draw is
 *  regular notes (a chord has no note before it), while a single draw and an arpeggio - whose
 *  tones each start after the tone before it - are slides.
 *
 *  These cases drive the person's own way in - the note-tools menu's "Slide notes" item, the
 *  toolbar's chord box and a press in the roll's note area - and check the flags the draw
 *  leaves, plus the contract every slide is played by. The single-note, arpeggio (Shift) and
 *  tool-off cases pin what must not change.
 *
 *  ZENE_PROOF_SCREENSHOT=<absolute .png> captures the roll after the chord case, and
 *  ZENE_PROOF_SCREENSHOT_OCTAVE=<absolute .png> after the one-tone octave case, through the
 *  product's own window.screenshot (the window is the active one); nothing is written when the
 *  variable is unset.
 */

#include <QtTest>

#include <algorithm>
#include <cstddef>
#include <memory>
#include <vector>

#include <QAction>
#include <QApplication>
#include <QPoint>
#include <QTemporaryDir>

#include "ComboBox.h"
#include "ComboBoxModel.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "InstrumentFunctions.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "Note.h"
#include "NotePlayHandle.h"
#include "PianoRoll.h"
#include "Song.h"
#include "TimePos.h"
#include "Track.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! The chord the cases draw: "Major" in InstrumentFunctionNoteStacking::ChordTable is
//! {0, 4, 7} (src/core/InstrumentFunctions.cpp:46) - a root and two tones above it.
const QString Major = QStringLiteral("Major");
//! The one-tone chord the round-2 correction is about (src/core/InstrumentFunctions.cpp:45).
const QString OctaveChord = QStringLiteral("octave");
constexpr int MajorTones = 3;
constexpr int MajorThird = 4;
constexpr int MajorFifth = 7;

//! Two presses inside the roll's key area. The first draws the note the chord may be tempted
//! to glide from, the second the chord. getKey() clamps any y, and the x values put the two
//! draws a bar apart.
const QPoint FollowAt(140, 470);
const QPoint ChordAt(520, 420);
//! Where the artifact's arpeggio is drawn: the same tool and chord, two bars past the chord.
const QPoint ArpeggioAt(900, 380);

//! The chord box the piano roll's toolbar carries, named by its tooltip ("Chord").
ComboBoxModel* chordModelOf(PianoRollWindow& window)
{
	for (ComboBox* box : window.findChildren<ComboBox*>())
	{
		if (box->toolTip() == PianoRollWindow::tr("Chord")) { return box->model(); }
	}
	return nullptr;
}

//! The "Slide notes" item of the note-tools menu: the control the person toggles.
QAction* slideNotesItemOf(PianoRollWindow& window)
{
	for (QAction* action : window.findChildren<QAction*>())
	{
		if (action->isCheckable() && action->text() == PianoRollWindow::tr("Slide notes")) { return action; }
	}
	return nullptr;
}

bool chooseChord(PianoRollWindow& window, const QString& name)
{
	ComboBoxModel* chords = chordModelOf(window);
	if (chords == nullptr) { return false; }
	const int index = chords->findText(name);
	if (index < 0) { return false; }
	chords->setValue(index);
	return chords->currentText() == name;
}

//! One press and release of the roll's note area: what a person does with the draw tool.
bool drawAt(PianoRollWindow& window, const QPoint& at, Qt::KeyboardModifiers modifiers)
{
	PianoRoll* roll = window.findChild<PianoRoll*>();
	if (roll == nullptr) { return false; }
	QTest::mousePress(roll, Qt::LeftButton, modifiers, at);
	QTest::mouseRelease(roll, Qt::LeftButton, modifiers, at);
	QCoreApplication::processEvents();
	return true;
}

int slideCount(const NoteVector& notes)
{
	return static_cast<int>(std::count_if(notes.begin(), notes.end(),
		[](const Note* note) { return note->slide(); }));
}

//! Every note in playback order, as "tick:key:slide" - what a failing case needs to be read.
QString noteLayout(const NoteVector& notes)
{
	QStringList layout;
	for (const Note* note : notes)
	{
		layout << QStringLiteral("%1:%2:%3").arg(note->pos().getTicks()).arg(note->key())
			.arg(note->slide() ? 1 : 0);
	}
	return layout.join(QLatin1Char(' '));
}

/*! The contract every slide is played by: it glides from the nearest PRECEDING note
 *  (include/Note.h:152-158), which the engine resolves as the note before it in playback order
 *  (src/tracks/InstrumentTrackNotes.cpp:96-101). A "previous" note that starts at the slide's
 *  own tick does not precede it. Empty when the clip obeys the contract. */
QString slideThatFollowsASimultaneousNote(const NoteVector& notes)
{
	const Note* previous = nullptr;
	for (const Note* note : notes)
	{
		if (note->slide() && previous != nullptr && previous->pos().getTicks() >= note->pos().getTicks())
		{
			return QStringLiteral("the slide at tick %1 glides from the note at tick %2, which does not start before it (%3)")
				.arg(note->pos().getTicks()).arg(previous->pos().getTicks()).arg(noteLayout(notes));
		}
		previous = note;
	}
	return QString();
}

//! The chord the draw must leave: its tones on one tick, a root, a third and a fifth above it.
QString chordProblem(const NoteVector& notes)
{
	if (static_cast<int>(notes.size()) != 1 + MajorTones)
	{
		return QStringLiteral("%1 notes are in the clip, not the earlier note and %2 chord tones")
			.arg(notes.size()).arg(MajorTones);
	}
	const Note* const firstTone = notes[1];
	int keys[MajorTones] = {};
	for (int i = 0; i < MajorTones; ++i)
	{
		const Note* const tone = notes[static_cast<std::size_t>(1 + i)];
		if (tone->pos().getTicks() != firstTone->pos().getTicks())
		{
			return QStringLiteral("chord tone %1 starts at tick %2, tone 0 at tick %3 - the chord was arpeggiated")
				.arg(i).arg(tone->pos().getTicks()).arg(firstTone->pos().getTicks());
		}
		keys[i] = tone->key();
	}
	std::sort(std::begin(keys), std::end(keys));
	if (keys[1] - keys[0] != MajorThird || keys[2] - keys[0] != MajorFifth)
	{
		return QStringLiteral("the tones over key %1 are not a Major chord: %2, %3, %4")
			.arg(keys[0]).arg(keys[0]).arg(keys[1]).arg(keys[2]);
	}
	return QString();
}

/*! THE REGRESSION, stated as the contract: no tone of a chord is a slide. Every tone of a chord
 *  starts on the drawn tick, and the clip keeps the highest key first among the notes on one
 *  tick (Note::lessThan), so the note before any chord tone in playback order starts on that
 *  same tick - a slide flag on it glides it from a simultaneous sibling. Before the fix every
 *  tone carried the flag. */
QString chordTonesThatAreSlidesProblem(const NoteVector& notes)
{
	const int slides = slideCount(notes);
	if (slides == 0) { return QString(); }
	return QStringLiteral("%1 of the %2 drawn notes are slides; a chord's tones all start on one tick, "
		"so none of them has a note before it (%3)").arg(slides).arg(notes.size()).arg(noteLayout(notes));
}

//! The arpeggio's tones are sequential: a root, a third and a fifth, each starting after the
//! previous one, so each of them follows a note that really precedes it.
QString arpeggioProblem(const NoteVector& notes)
{
	if (static_cast<int>(notes.size()) != MajorTones) { return QStringLiteral("the arpeggio left %1 notes").arg(notes.size()); }
	int keys[MajorTones] = {};
	for (int i = 0; i < MajorTones; ++i)
	{
		keys[i] = notes[static_cast<std::size_t>(i)]->key();
		if (i > 0 && notes[static_cast<std::size_t>(i)]->pos().getTicks() <= notes[static_cast<std::size_t>(i - 1)]->pos().getTicks())
		{
			return QStringLiteral("arpeggio tone %1 starts at tick %2, tone %3 at tick %4 - not sequential")
				.arg(i).arg(notes[static_cast<std::size_t>(i)]->pos().getTicks())
				.arg(i - 1).arg(notes[static_cast<std::size_t>(i - 1)]->pos().getTicks());
		}
	}
	std::sort(std::begin(keys), std::end(keys));
	if (keys[1] - keys[0] != MajorThird || keys[2] - keys[0] != MajorFifth)
	{
		return QStringLiteral("the tones are not a Major arpeggio: %1, %2, %3").arg(keys[0]).arg(keys[1]).arg(keys[2]);
	}
	return QString();
}

/*! Only for the artifact, after the case has asserted: an arpeggio drawn with the SAME tool and
 *  chord selection is a chain of slides, so the picture carries the connector lines the tool
 *  draws for slides next to the chord that has none - the state the fix leaves, and the proof
 *  that the tool was on when the chord was drawn. Nothing is drawn unless ZENE_PROOF_SCREENSHOT
 *  names a file. */
void drawASlideChainForThePicture(PianoRollWindow& window)
{
	if (qEnvironmentVariable("ZENE_PROOF_SCREENSHOT").isEmpty()) { return; }
	drawAt(window, ArpeggioAt, Qt::ShiftModifier);
	QCoreApplication::processEvents();
}

//! The GUI artifact: only when @a variable names an absolute file. The product's own
//! window.screenshot takes the active window; the offscreen platform keeps no active-window
//! bookkeeping of its own, so when it names another window the window's own grab renders it.
void captureIfAsked(PianoRollWindow& window, const char* variable = "ZENE_PROOF_SCREENSHOT")
{
	const QString path = qEnvironmentVariable(variable);
	if (path.isEmpty()) { return; }
	window.activateWindow();
	QCoreApplication::processEvents();
	if (QApplication::activeWindow() == &window)
	{
		const ControlResult taken = ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
		if (taken.ok)
		{
			qInfo() << "window.screenshot captured the roll:" << path;
			return;
		}
		qWarning() << "window.screenshot refused:" << taken.errorMessage;
	}
	qInfo() << "no active window under the offscreen platform; the window's own grab renders" << path;
	window.grab().save(path);
}

} // namespace

class PianoRollSlideChordTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		// A test binary has no product main() to build the handle pool, and the draw tool
		// auditions the note it draws (PianoRoll::testPlayNote -> InstrumentTrack::processInEvent).
		NotePlayHandleManager::init();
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
		m_window->setCurrentMidiClip(nullptr);
		m_window.reset();
		// The song owns the track and the shell owns its view: clearProject() removes both in the
		// order they were made, so the case does not free a track the view still points at.
		Engine::getSong()->clearProject();
		m_track = nullptr;
		m_clip = nullptr;
	}

	/*! The finding's repro: the slide tool on, a chord selected, one draw. The tone drawn before
	 *  the chord must not turn the chord into slides either - no tone of a chord has a note
	 *  before it, so the whole draw is regular notes. */
	void aChordDrawnWithTheSlideToolIsRegularNotes()
	{
		// A note before the chord, so the chord has a preceding note to be tempted by.
		QVERIFY2(drawAt(*m_window, FollowAt, Qt::NoModifier), "the roll's note area took no press");
		QCOMPARE(static_cast<int>(m_clip->notes().size()), 1);
		const tick_t followTick = m_clip->notes().front()->pos().getTicks();

		// The person's own controls: the note-tools item and the chord box.
		QAction* const slideNotes = slideNotesItemOf(*m_window);
		QVERIFY2(slideNotes != nullptr, "the note-tools menu has no Slide notes item");
		QVERIFY2(!slideNotes->isChecked(), "the slide tool starts switched on");
		slideNotes->trigger();
		QVERIFY2(slideNotes->isChecked(), "the Slide notes item did not switch the tool on");
		QVERIFY2(chooseChord(*m_window, Major), "the chord box does not offer Major");

		QVERIFY2(drawAt(*m_window, ChordAt, Qt::NoModifier), "the roll's note area took no press");
		const NoteVector& notes = m_clip->notes();
		QVERIFY2(notes.front()->pos().getTicks() == followTick, "the chord moved the note drawn before it");
		QVERIFY2(chordProblem(notes).isEmpty(), qPrintable(chordProblem(notes)));
		QVERIFY2(!notes.front()->slide(), "the note drawn before the chord is a slide");
		QVERIFY2(chordTonesThatAreSlidesProblem(notes).isEmpty(), qPrintable(chordTonesThatAreSlidesProblem(notes)));
		QVERIFY2(slideThatFollowsASimultaneousNote(notes).isEmpty(), qPrintable(slideThatFollowsASimultaneousNote(notes)));
		drawASlideChainForThePicture(*m_window);
		captureIfAsked(*m_window);
	}

	//! The tool's own meaning, kept: a single note drawn with it - no chord selected - is a slide.
	void aNoteDrawnWithTheSlideToolWithoutAChordIsASlide()
	{
		QAction* const slideNotes = slideNotesItemOf(*m_window);
		QVERIFY2(slideNotes != nullptr, "the note-tools menu has no Slide notes item");
		slideNotes->trigger();
		QVERIFY2(slideNotes->isChecked(), "the Slide notes item did not switch the tool on");

		QVERIFY2(drawAt(*m_window, ChordAt, Qt::NoModifier), "the roll's note area took no press");
		QCOMPARE(static_cast<int>(m_clip->notes().size()), 1);
		QCOMPARE(slideCount(m_clip->notes()), 1);
		QVERIFY2(slideThatFollowsASimultaneousNote(m_clip->notes()).isEmpty(), "the first note of the clip glides");
	}

	/*! The round-2 correction: the chord table's octave entry is ONE tone
	 *  (src/core/InstrumentFunctions.cpp:45, `{ 0, -1 }`) and the chord box offers it
	 *  (PianoRoll.cpp:413-420). It generates no simultaneous sibling, so a rule that asks only
	 *  "is a chord selected" loses the slide the tool draws; the drawn tone must stay a slide.
	 *  A note is drawn before it, so the roll also draws the connector the flag earns. */
	void aSingleToneChordDrawnWithTheSlideToolIsASlide()
	{
		QVERIFY2(InstrumentFunctionNoteStacking::ChordTable::getInstance().getChordByName(OctaveChord).size() == 1,
			"the octave entry is not a one-tone chord any more");

		// The note the drawn tone glides from, and the reason the connector is visible.
		QVERIFY2(drawAt(*m_window, FollowAt, Qt::NoModifier), "the roll's note area took no press");
		QCOMPARE(static_cast<int>(m_clip->notes().size()), 1);

		QAction* const slideNotes = slideNotesItemOf(*m_window);
		QVERIFY2(slideNotes != nullptr, "the note-tools menu has no Slide notes item");
		slideNotes->trigger();
		QVERIFY2(slideNotes->isChecked(), "the Slide notes item did not switch the tool on");
		QVERIFY2(chooseChord(*m_window, OctaveChord), "the chord box does not offer octave");

		QVERIFY2(drawAt(*m_window, ChordAt, Qt::NoModifier), "the roll's note area took no press");
		const NoteVector& notes = m_clip->notes();
		// The earlier note and ONE drawn tone: the octave selection adds no tone.
		QCOMPARE(static_cast<int>(notes.size()), 2);
		QVERIFY2(!notes.front()->slide(), "the note drawn before the octave tone is a slide");
		QVERIFY2(notes.back()->slide(),
			qPrintable(QStringLiteral("the tone drawn with the one-tone octave chord is a regular note (%1)")
				.arg(noteLayout(notes))));
		QVERIFY2(slideThatFollowsASimultaneousNote(notes).isEmpty(), qPrintable(slideThatFollowsASimultaneousNote(notes)));
		captureIfAsked(*m_window, "ZENE_PROOF_SCREENSHOT_OCTAVE");
	}

	/*! What must not change: an arpeggio (Shift) puts its tones one after another, so every one
	 *  of them follows a note that precedes it and every one of them is a slide. */
	void anArpeggioDrawnWithTheSlideToolKeepsItsChainOfSlides()
	{
		QAction* const slideNotes = slideNotesItemOf(*m_window);
		QVERIFY2(slideNotes != nullptr, "the note-tools menu has no Slide notes item");
		slideNotes->trigger();
		QVERIFY2(chooseChord(*m_window, Major), "the chord box does not offer Major");

		QVERIFY2(drawAt(*m_window, ChordAt, Qt::ShiftModifier), "the roll's note area took no press");
		const NoteVector& notes = m_clip->notes();
		QVERIFY2(arpeggioProblem(notes).isEmpty(), qPrintable(arpeggioProblem(notes)));
		QCOMPARE(slideCount(notes), MajorTones);
		QVERIFY2(slideThatFollowsASimultaneousNote(notes).isEmpty(), qPrintable(slideThatFollowsASimultaneousNote(notes)));
	}

	//! And with the tool off, a chord is a chord: no tone is a slide.
	void aChordDrawnWithoutTheSlideToolHasNoSlides()
	{
		QVERIFY2(chooseChord(*m_window, Major), "the chord box does not offer Major");
		QVERIFY2(drawAt(*m_window, ChordAt, Qt::NoModifier), "the roll's note area took no press");
		QCOMPARE(static_cast<int>(m_clip->notes().size()), MajorTones);
		QCOMPARE(slideCount(m_clip->notes()), 0);
	}

private:
	QTemporaryDir m_home;
	Track* m_track = nullptr;
	MidiClip* m_clip = nullptr;
	std::unique_ptr<PianoRollWindow> m_window;
};

QTEST_MAIN(PianoRollSlideChordTest)
#include "PianoRollSlideChordTest.moc"
