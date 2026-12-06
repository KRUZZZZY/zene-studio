/*
 * Sf2PlayerNoteVoiceTest.cpp - every voice a SoundFont preset creates for one
 * note has to follow that note's own pitch and panning.
 *
 * The player used to keep the voices of a note in a fixed list of four entries
 * (Sf2PluginData::fluidVoices). noteOn() filled it until it was full, and the
 * per-period pitch update walked that list, so a layered preset - several
 * instrument zones pointing at one sample, which FluidSynth turns into several
 * voices for a single note - left its extra voices at the preset's own pitch
 * and at the centre of the stereo field while the first four followed the note.
 *
 * This case builds a SoundFont whose preset layers six voices onto every key,
 * plays one note, panned hard right and bent half a semitone up, and asks
 * FluidSynth for the note's voices after the note-on period and one update
 * period: every one of them must carry both. It is deterministic - no timing,
 * no randomness, no sleeps - and it reads the voices through FluidSynth's own
 * public API, so it measures what the player asks the synth to play rather than
 * the way it stores it.
 *
 * The companion file is deliberate: the SF2 player's realtime test is at the
 * 500-code-line limit of tests/file-length-gate.sh, and this case needs its own
 * font builder and voice reader beside it.
 */

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <new>
#include <span>
#include <vector>

#include <fluidsynth.h>
#include <QStringList>
#include <QTemporaryDir>
#include <QtTest>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "DetuningHelper.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "NotePlayHandle.h"
#include "SampleFrame.h"
#include "Song.h"

#include "Sf2PlayerFixture.h"

namespace
{

//! Allocations counted while `counting` is true.
std::atomic_bool counting{false};
std::atomic<std::uint64_t> allocationCount{0};

//! How many voices one note of the layered font starts.
constexpr int LayerCount = 6;

//! The voices FluidSynth is playing for `key`, read through its own API.
auto noteVoices(fluid_synth_t* synth, int key) -> std::vector<fluid_voice_t*>
{
	std::vector<fluid_voice_t*> found;
	if (synth == nullptr) { return found; }
	const int poly = fluid_synth_get_polyphony(synth);
	std::vector<fluid_voice_t*> voices(static_cast<std::size_t>(poly) + 1, nullptr);
	fluid_synth_get_voicelist(synth, voices.data(), poly, -1);
	for (int i = 0; i < poly && voices[i] != nullptr; ++i)
	{
		if (fluid_voice_get_key(voices[i]) == key && fluid_voice_is_playing(voices[i]))
		{
			found.push_back(voices[i]);
		}
	}
	return found;
}


//! The voices of `key` that do not play `semitones` above their own pitch.
auto voicesWithOwnPitch(fluid_synth_t* synth, int key, float semitones, int& voiceCount) -> int
{
	int off = 0;
	voiceCount = 0;
	for (auto* voice : noteVoices(synth, key))
	{
		++voiceCount;
		if (std::abs(fluid_voice_gen_get(voice, GEN_COARSETUNE) - semitones) >= 0.001f) { ++off; }
	}
	return off;
}


#if FLUIDSYNTH_VERSION_MAJOR >= 2
//! The voices of `key` that are not panned to the right.
auto voicesNotPannedRight(fluid_synth_t* synth, int key) -> int
{
	int off = 0;
	for (auto* voice : noteVoices(synth, key))
	{
		if (fluid_voice_gen_get(voice, GEN_CUSTOM_BALANCE) <= 0.f) { ++off; }
	}
	return off;
}
#endif


//! The note's own pitch offset, half a semitone, as the per-note detuning the
//! player reads back through NotePlayHandle::currentDetuning().
auto halfSemitone() -> std::shared_ptr<lmms::DetuningHelper>
{
	auto detuning = std::make_shared<lmms::DetuningHelper>();
	detuning->automationClip()->recordValue(lmms::TimePos{0}, 0.5f);
	return detuning;
}


//! What the note's voices get wrong, as one message per thing.
auto voiceProblems(fluid_synth_t* synth, int key) -> QStringList
{
	QStringList problems;
	int voiceCount = 0;
	const int ownPitch = voicesWithOwnPitch(synth, key, 0.5f, voiceCount);
	if (voiceCount < LayerCount)
	{
		problems << QStringLiteral("the layered preset started %1 voices for the note, not six")
			.arg(voiceCount);
		return problems;
	}
	if (ownPitch != 0)
	{
		problems << QStringLiteral("%1 of the note's %2 voices keep the preset's own pitch instead of "
			"the note's half semitone").arg(ownPitch).arg(voiceCount);
	}
#if FLUIDSYNTH_VERSION_MAJOR >= 2
	const int notRight = voicesNotPannedRight(synth, key);
	if (notRight != 0)
	{
		problems << QStringLiteral("%1 of the note's %2 voices ignore the note's right panning")
			.arg(notRight).arg(voiceCount);
	}
#endif
	return problems;
}

} // namespace


void* operator new(std::size_t size)
{
	if (counting.load(std::memory_order_relaxed))
	{
		allocationCount.fetch_add(1, std::memory_order_relaxed);
	}
	if (void* memory = std::malloc(size == 0 ? 1 : size)) { return memory; }
	throw std::bad_alloc{};
}

void* operator new[](std::size_t size)
{
	return ::operator new(size);
}

void operator delete(void* memory) noexcept
{
	std::free(memory);
}

void operator delete(void* memory, std::size_t) noexcept
{
	::operator delete(memory);
}

void operator delete[](void* memory) noexcept
{
	::operator delete(memory);
}

void operator delete[](void* memory, std::size_t) noexcept
{
	::operator delete(memory);
}


class Sf2PlayerNoteVoiceTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase();
	void everyVoiceOfALayeredNoteFollowsTheNote();
};


void Sf2PlayerNoteVoiceTest::initTestCase()
{
	lmms::Engine::init(true);
	lmms::NotePlayHandleManager::init();
	QVERIFY2(lmms::Engine::audioEngine() != nullptr, "the engine did not initialise");
	// The test drives the instrument itself; the device must not render it too.
	lmms::Engine::audioEngine()->audioDev()->stopProcessing();
}


void Sf2PlayerNoteVoiceTest::everyVoiceOfALayeredNoteFollowsTheNote()
{
	sf2test::Sf2Fixture fixture;
	if (!fixture.create())
	{
		// The player module is only built where FluidSynth is available; without
		// it there is no player to drive.
		return;
	}

	QTemporaryDir directory;
	QVERIFY(directory.isValid());
	const QString fontPath = directory.filePath(QStringLiteral("layered.sf2"));
	QVERIFY2(sf2test::writeLayeredSoundFont(fontPath, LayerCount),
		"the layered soundfont could not be written");

	const auto frames = lmms::Engine::audioEngine()->framesPerPeriod();
	std::vector<lmms::SampleFrame> buffer(static_cast<std::size_t>(frames));
	const std::span<lmms::SampleFrame> span{buffer};

	QVERIFY(QMetaObject::invokeMethod(fixture.instrument.get(), "openFile", Qt::DirectConnection,
		Q_ARG(QString, fontPath)));
	// The render stage adopts the synth the player built.
	fixture.instrument->play(span);
	fluid_synth_t* synth = fixture.synth();
	QVERIFY2(synth != nullptr, "the player has no synth to play");

	constexpr int Key = 60;
	const auto noteFrames = static_cast<lmms::f_cnt_t>(frames * 8);
	// The note is panned hard right and bent half a semitone up: both are the
	// note's own, and both have to reach every voice the preset makes for it.
	const lmms::Note note{lmms::TimePos{static_cast<lmms::tick_t>(noteFrames)}, lmms::TimePos{0},
		Key, lmms::volume_t(100), lmms::PanningRight, halfSemitone()};
	lmms::NotePlayHandle handle{fixture.track.get(), 0, noteFrames, note, nullptr, -1,
		lmms::NotePlayHandle::Origin::MidiClip};

	// The first period starts the note in the render stage.
	fixture.instrument->playNote(&handle, span);
	fixture.instrument->play(span);

	// The second one is an update of a sounding note: the note stage writes the
	// note's pitch into its voices, and it must not allocate while doing it.
	allocationCount.store(0, std::memory_order_relaxed);
	counting.store(true, std::memory_order_relaxed);
	fixture.instrument->playNote(&handle, span);
	counting.store(false, std::memory_order_relaxed);
	const auto allocations = allocationCount.load(std::memory_order_relaxed);
	fixture.instrument->play(span);

	const QStringList problems = voiceProblems(synth, Key);
	QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QStringLiteral("; "))));
	QVERIFY2(allocations == 0,
		qPrintable(QStringLiteral("the note's update allocated %1 time(s) on the audio thread")
			.arg(allocations)));
}


QTEST_MAIN(Sf2PlayerNoteVoiceTest)

#include "Sf2PlayerNoteVoiceTest.moc"
