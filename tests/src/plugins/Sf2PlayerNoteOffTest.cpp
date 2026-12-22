/*
 * Sf2PlayerNoteOffTest.cpp - a released SF2 note hands its note-off to the
 *                            render stage once, so an overlapping note of the
 *                            same pitch keeps its voice.
 *
 * Finding new-p10-397 (BUG 17): the player's released-note branch queued the
 * note handle without looking at the note's "note-off sent" state, and every
 * queued note-off lowered the player's running-note count for the pitch once
 * more. Two notes of one pitch overlap: the first release lowered the count
 * from two to one, and a later period lowered it to zero and sent the synth's
 * note-off while the second note was still held.
 *
 * The player hands a note's note-off to the render stage through a bounded note
 * event queue (plugins/Sf2Player/Sf2Player.cpp, the released-note branch of
 * playNoteImpl). This test drives the product's own plugin module through the
 * instrument's own interface and reads the player's own per-pitch counter
 * (runningNotesForTest), so the assertion is about the shipped player, not
 * about a copy of it.
 *
 * The case is deterministic: every call runs in the test thread on the player's
 * own note stage and render stage, the note's release is set directly on the
 * handle, and nothing waits for wall-clock time. The module and the SoundFont
 * are hard prerequisites here, so the case is registered only where the module
 * exists (tests/CMakeLists.txt, TARGET sf2player) and never skips at run time.
 */

#include <cstddef>
#include <span>
#include <vector>

#include <QFile>
#include <QtTest>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "NotePlayHandle.h"
#include "SampleFrame.h"

#include "Sf2PlayerFixture.h"

using sf2test::Sf2Fixture;

class Sf2PlayerNoteOffTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase();
	void aReleasedNoteQueuesOneNoteOff();
};

void Sf2PlayerNoteOffTest::initTestCase()
{
	lmms::Engine::init(true);
	lmms::NotePlayHandleManager::init();
	QVERIFY2(lmms::Engine::audioEngine() != nullptr, "the engine did not initialise");
	// The test drives the instrument itself; the device must not render it too.
	lmms::Engine::audioEngine()->audioDev()->stopProcessing();
}

void Sf2PlayerNoteOffTest::aReleasedNoteQueuesOneNoteOff()
{
	Sf2Fixture fixture;
	QVERIFY2(fixture.create(), "the SF2 player module is a prerequisite of this case");
	QVERIFY2(QFile::exists(QString::fromUtf8(SF2_TEST_SOUNDFONT)),
		"this tree has no SoundFont to play");

	const auto frames = lmms::Engine::audioEngine()->framesPerPeriod();
	std::vector<lmms::SampleFrame> buffer(static_cast<std::size_t>(frames));
	const std::span<lmms::SampleFrame> span{buffer};

	// The player loads the soundfont off the audio thread and publishes the
	// synth it built; the render stage adopts it with this period.
	QVERIFY(QMetaObject::invokeMethod(fixture.instrument.get(), "openFile", Qt::DirectConnection,
		Q_ARG(QString, QString::fromUtf8(SF2_TEST_SOUNDFONT))));
	fixture.instrument->play(span);

	// Two held notes of the same pitch. Neither is released until the test
	// releases one, and neither handle is destroyed while the test runs.
	const lmms::Note note{lmms::TimePos{0}, lmms::TimePos{0}, lmms::DefaultKey};
	const auto length = static_cast<lmms::f_cnt_t>(frames) * 16;
	lmms::NotePlayHandle held{fixture.track.get(), 0, length, note, nullptr, -1,
		lmms::NotePlayHandle::Origin::MidiClip};
	lmms::NotePlayHandle released{fixture.track.get(), 0, length, note, nullptr, -1,
		lmms::NotePlayHandle::Origin::MidiClip};

	// Both notes reach the synth: the player counts two notes on the pitch.
	fixture.instrument->playNote(&held, span);
	fixture.instrument->playNote(&released, span);
	fixture.instrument->play(span);
	QCOMPARE(fixture.runningNotes(), 2);

	// The second note is released. Its note-off reaches the render stage once,
	// so the count drops by exactly one and the first note keeps the pitch.
	released.noteOff();
	fixture.instrument->playNote(&released, span);
	fixture.instrument->play(span);
	QCOMPARE(fixture.runningNotes(), 1);

	// The released note is played by the note stage for the rest of its
	// release. Its note-off was handed over already, so no further note-off
	// may reach the render stage: a second one lowers the count to zero and
	// stops the synth voice of the note that is still held.
	for (int period = 0; period < 4; ++period)
	{
		fixture.instrument->playNote(&released, span);
		fixture.instrument->play(span);
	}
	QCOMPARE(fixture.runningNotes(), 1);
}

QTEST_MAIN(Sf2PlayerNoteOffTest)

#include "Sf2PlayerNoteOffTest.moc"
