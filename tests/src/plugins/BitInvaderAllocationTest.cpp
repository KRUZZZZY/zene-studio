/*
 * BitInvaderAllocationTest.cpp - BitInvader's per-note state on the render path
 *
 * A note takes a snapshot of the wavetable when it first renders. That snapshot
 * must not touch the heap while the engine renders the note, and it must stay
 * fixed for as long as the note sounds.
 */

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <functional>
#include <future>
#include <limits>
#include <memory>
#include <span>
#include <thread>
#include <vector>

#include <QDomDocument>
#include <QDomElement>
#include <QtTest>

#include "../core/AllocationProbe.h"
#include "AudioEngine.h"
#include "BitInvader.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "Note.h"
#include "NotePlayHandle.h"
#include "SessionTuning.h"
#include "Song.h"
#include "base64.h"

namespace lmms
{

namespace
{

//! BitInvader's wavetable length (wavetableSize in plugins/BitInvader/BitInvader.h).
constexpr std::size_t WavetableSamples = 200;
//! Periods a held note is rendered for.
constexpr int HeldPeriods = 3;

using Wavetable = std::array<float, WavetableSamples>;

Wavetable squareWave()
{
	Wavetable shape{};
	for (std::size_t i = 0; i < shape.size(); ++i)
	{
		shape[i] = i < shape.size() / 2 ? 1.0f : -1.0f;
	}
	return shape;
}

//! A wavetable whose every sample is its own index, so a rendered sample names the position
//! the render read.
Wavetable rampWave()
{
	Wavetable shape{};
	for (std::size_t i = 0; i < shape.size(); ++i)
	{
		shape[i] = static_cast<float>(i);
	}
	return shape;
}

//! How long one watched render may take. The bound is a watchdog for a render that never
//! returns, not a measurement: a correct render of these frames takes microseconds.
constexpr std::chrono::milliseconds StuckRenderBudget{2000};

//! Runs \a work on its own thread and reports whether it finished inside \a budget. A worker
//! that does not finish is left detached, so the state it reads has to outlive the test run -
//! the caller leaks it, because the case under test is a render that never returns.
bool finishesWithin(std::chrono::milliseconds budget, std::function<void()> work)
{
	auto task = std::make_shared<std::packaged_task<void()>>(std::move(work));
	auto finished = std::make_shared<std::future<void>>(task->get_future());
	std::thread worker{[task] { (*task)(); }};
	if (finished->wait_for(budget) != std::future_status::ready)
	{
		worker.detach();
		return false;
	}
	worker.join();
	finished->get();
	return true;
}

//! Replaces the wavetable through a settings round trip, the way a project load does.
void setShape(BitInvader& instrument, const Wavetable& shape)
{
	QDomDocument doc;
	QDomElement settings = doc.createElement("bitinvader");
	instrument.saveSettings(doc, settings);

	QString encoded;
	base64::encode(reinterpret_cast<const char*>(shape.data()), static_cast<int>(sizeof(shape)), encoded);
	settings.setAttribute("sampleShape", encoded);
	instrument.loadSettings(settings);
}

bool sameFrames(const std::vector<SampleFrame>& a, const std::vector<SampleFrame>& b)
{
	if (a.size() != b.size()) { return false; }
	for (std::size_t i = 0; i < a.size(); ++i)
	{
		if (a[i].left() != b[i].left() || a[i].right() != b[i].right()) { return false; }
	}
	return true;
}

//! One BitInvader on its own track, with one note held across periods.
class HeldNote
{
public:
	explicit HeldNote(f_cnt_t frames)
		: m_track{std::make_unique<InstrumentTrack>(Engine::getSong())}
		, m_instrument{std::make_unique<BitInvader>(m_track.get())}
		, m_handle{m_track.get(), 0, frames * HeldPeriods,
			Note{TimePos{static_cast<tick_t>(frames * HeldPeriods)}, TimePos{0}, DefaultKey},
			nullptr, -1, NotePlayHandle::Origin::MidiClip}
		, m_buffer(static_cast<std::size_t>(frames))
	{
	}

	~HeldNote()
	{
		// Hand the plugin's note state back while the instrument is alive. The handle's
		// own destructor would otherwise reach the instrument through the track.
		if (m_handle.m_pluginData != nullptr)
		{
			m_instrument->deleteNotePluginData(&m_handle);
			m_handle.m_pluginData = nullptr;
		}
	}

	HeldNote(const HeldNote&) = delete;
	HeldNote& operator=(const HeldNote&) = delete;

	//! Renders the next period; the frames are then in buffer().
	void playPeriod()
	{
		std::fill(m_buffer.begin(), m_buffer.end(), SampleFrame{0.0f, 0.0f});
		m_instrument->playNote(&m_handle, std::span<SampleFrame>{m_buffer});
	}

	const std::vector<SampleFrame>& buffer() const { return m_buffer; }
	BitInvader& instrument() { return *m_instrument; }
	NotePlayHandle& handle() { return m_handle; }

private:
	std::unique_ptr<InstrumentTrack> m_track;
	std::unique_ptr<BitInvader> m_instrument;
	NotePlayHandle m_handle;
	std::vector<SampleFrame> m_buffer;
};

//! One malformed pitch and what a render has to do with it.
struct BadPitch
{
	const char* name;
	float frequency;
	//! Whether the pitch still gives a step. The others give none, so their read position must
	//! stay where it is instead of being wrapped from a value the step produced.
	bool advances;
};

//! The pitches the regression injects: a step that cannot be wrapped at all, one that is
//! enormous but wrapable, an undefined one, and one that runs backwards.
constexpr std::array<BadPitch, 4> MalformedPitches{{
	{"infinite", std::numeric_limits<float>::infinity(), false},
	{"1e30", 1.0e30f, true},
	{"NaN", std::numeric_limits<float>::quiet_NaN(), false},
	{"negative", -440.0f, false},
}};

//! Samples each pitch is rendered for.
constexpr int BoundedRenderFrames = 64;

//! What one rendered sample showed.
enum class RenderFault
{
	None,
	SampleOutsideTheWavetable,
	PositionMoved,
};

//! The first sample of a watched render that broke the contract.
struct RenderReport
{
	RenderFault fault{RenderFault::None};
	int pitch{-1};
	int frame{-1};
	sample_t sample{0.0f};
};

//! One note and one render state per malformed pitch: the read position lives in the state, so
//! each pitch needs its own.
class PitchProbes
{
public:
	PitchProbes(const std::array<BadPitch, 4>& pitches, Wavetable& shape, f_cnt_t frames,
		sample_rate_t rate)
	{
		for (const auto& pitch : pitches)
		{
			m_notes.push_back(std::make_unique<HeldNote>(frames));
			// frequency() hands out the handle's own state. Writing it injects the values an
			// overflowing detune or MPE bend leaves in NotePlayHandle::updateFrequency().
			const_cast<float&>(m_notes.back()->handle().frequency()) = pitch.frequency;
			m_synths.push_back(std::make_unique<BSynth>(shape.data(), &m_notes.back()->handle(),
				false, 1.0f, rate));
		}
	}

	BSynth& synth(std::size_t index) { return *m_synths[index]; }

	//! Leaks the states a stuck worker is still reading; the process exits with the test.
	void keepAliveForAStuckWorker()
	{
		for (auto& note : m_notes) { note.release(); }
		for (auto& synth : m_synths) { synth.release(); }
	}

private:
	std::vector<std::unique_ptr<HeldNote>> m_notes;
	std::vector<std::unique_ptr<BSynth>> m_synths;
};

//! The fault \a sample shows, given what its pitch may do.
RenderFault faultOf(sample_t sample, const Wavetable& shape, bool advances)
{
	// A non-interpolated render returns one of the wavetable's own samples, so a read position
	// that left [0, sample_length) shows up as a value the ramp wavetable does not hold.
	if (!std::isfinite(sample)) { return RenderFault::SampleOutsideTheWavetable; }
	if (sample < shape.front() || sample > shape.back())
	{
		return RenderFault::SampleOutsideTheWavetable;
	}
	if (!advances && sample != shape.front()) { return RenderFault::PositionMoved; }
	return RenderFault::None;
}

//! Renders one pitch for ::BoundedRenderFrames and reports the first sample that breaks it.
RenderReport renderOnePitch(BSynth& synth, const Wavetable& shape, bool advances, int pitch)
{
	for (int frame = 0; frame < BoundedRenderFrames; ++frame)
	{
		const sample_t sample = synth.nextStringSample(static_cast<float>(WavetableSamples));
		const RenderFault fault = faultOf(sample, shape, advances);
		if (fault != RenderFault::None)
		{
			return RenderReport{fault, pitch, frame, sample};
		}
	}
	return RenderReport{};
}

//! Renders every malformed pitch under the watchdog; \a firstFault carries the first sample
//! that broke the contract. A render that does not finish is left detached, so the caller has
//! to keep its state alive.
bool watchedRendersFinish(PitchProbes& probes, const Wavetable& shape, RenderReport& firstFault)
{
	return finishesWithin(StuckRenderBudget, [&] {
		for (std::size_t c = 0; c < MalformedPitches.size(); ++c)
		{
			const RenderReport report = renderOnePitch(probes.synth(c), shape,
				MalformedPitches[c].advances, static_cast<int>(c));
			if (report.fault != RenderFault::None)
			{
				firstFault = report;
				return;
			}
		}
	});
}

//! The failure message for \a report, or an empty string when the render broke no contract.
QString renderFaultMessage(const RenderReport& report, const Wavetable& shape)
{
	if (report.fault == RenderFault::None) { return {}; }
	const QString pitch = QString::fromLatin1(
		MalformedPitches[static_cast<std::size_t>(report.pitch)].name);
	if (report.fault == RenderFault::SampleOutsideTheWavetable)
	{
		return QStringLiteral("pitch %1 rendered %2 at frame %3, which the wavetable does not "
			"hold: the read position left [0, %4)")
			.arg(pitch).arg(report.sample).arg(report.frame).arg(WavetableSamples);
	}
	return QStringLiteral("pitch %1 rendered %2 at frame %3: a pitch without a step must keep "
		"the read position at the wavetable's first sample %4")
		.arg(pitch).arg(report.sample).arg(report.frame).arg(shape.front());
}

} // namespace

class BitInvaderAllocationTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		NotePlayHandleManager::init();
	}

	void cleanupTestCase()
	{
		SessionTuning::instance()->reset();
		Engine::getSong()->clearProject();
		Engine::destroy();
		NotePlayHandleManager::free();
	}

	//! The first render of a note and every later one make no heap allocation, and the
	//! note's state lives in the handle rather than on the heap.
	void noteRenderMakesNoHeapAllocation()
	{
		HeldNote held{Engine::audioEngine()->framesPerPeriod()};

		for (int period = 0; period < HeldPeriods; ++period)
		{
			lmms::test::resetAllocationCount();
			lmms::test::tlCountAllocations = true;
			held.playPeriod();
			lmms::test::tlCountAllocations = false;

			QVERIFY2(lmms::test::tlAllocationCount == 0,
				qPrintable(QStringLiteral("period %1 made %2 heap allocations on the render path")
					.arg(period)
					.arg(static_cast<qulonglong>(lmms::test::tlAllocationCount))));
		}

		QVERIFY2(held.handle().m_pluginData == held.handle().pluginDataStorage(),
			"BitInvader's note state must live in the note handle, not on the heap");
	}

	//! A note that is already sounding keeps the wavetable it started with, and a note started
	//! after an edit uses the new one.
	void soundingNoteKeepsItsNoteOnWavetable()
	{
		const auto frames = Engine::audioEngine()->framesPerPeriod();

		// Reference: a note that is never edited.
		HeldNote untouched{frames};
		untouched.playPeriod();
		const auto untouchedFirst = untouched.buffer();
		untouched.playPeriod();
		const auto untouchedSecond = untouched.buffer();

		// The same note, with its instrument's wavetable replaced between the two periods.
		HeldNote edited{frames};
		edited.playPeriod();
		const auto editedFirst = edited.buffer();
		setShape(edited.instrument(), squareWave());
		edited.playPeriod();
		const auto editedSecond = edited.buffer();

		QVERIFY2(sameFrames(editedFirst, untouchedFirst),
			"the first period must match the unedited note");
		QVERIFY2(sameFrames(editedSecond, untouchedSecond),
			"a sounding note must keep the wavetable it started with");

		// Without this, the comparison above would also pass if the edit had no effect at all.
		HeldNote fresh{frames};
		setShape(fresh.instrument(), squareWave());
		fresh.playPeriod();
		QVERIFY2(!sameFrames(fresh.buffer(), untouchedFirst),
			"a note started after the edit must use the new wavetable");
	}

	//! The step scales with the note frequency, and the wrap used to subtract one period per
	//! iteration: an enormous frequency needed millions of subtractions per frame and an
	//! infinite one never left the loop, so the audio thread never returned (cluster
	//! new-p10-542). An unusable pitch must keep the render bounded and the sample finite.
	void extremeNoteFrequencyKeepsTheRenderBounded()
	{
		const auto frames = Engine::audioEngine()->framesPerPeriod();
		const auto rate = Engine::audioEngine()->baseSampleRate();

		// 1e30 Hz is not hypothetical: the session tuning table accepts any finite positive
		// frequency a float holds, and a note takes that frequency into its handle.
		SessionTuning* const tuning = SessionTuning::instance();
		QVERIFY2(tuning->setNoteFrequency(DefaultKey, 1.0e30, QStringLiteral("test"), nullptr),
			"the session table must accept a frequency a float can hold");
		{
			HeldNote tuned{frames};
			QVERIFY2(tuned.handle().frequency() > 1.0e29f,
				qPrintable(QStringLiteral("a 1e30 Hz tuning must reach the note handle, took %1 Hz")
					.arg(tuned.handle().frequency())));
		}
		tuning->reset();

		// One render state per pitch. They are built here and leaked only if a render gets
		// stuck, so a detached worker keeps reading valid memory.
		Wavetable shape = rampWave();
		PitchProbes probes{MalformedPitches, shape, frames, rate};
		RenderReport firstFault;
		const bool finished = watchedRendersFinish(probes, shape, firstFault);
		if (!finished) { probes.keepAliveForAStuckWorker(); }
		QVERIFY2(finished,
			"a malformed note frequency must not stall nextStringSample: the render did not "
			"finish inside the 2 s watchdog");

		const QString fault = renderFaultMessage(firstFault, shape);
		if (!fault.isEmpty()) { QFAIL(qPrintable(fault)); }
	}

	//! The guard must not freeze a healthy note: an ordinary pitch still moves the read
	//! position through the wavetable.
	void normalNoteFrequencyStillAdvancesTheWavetable()
	{
		const auto frames = Engine::audioEngine()->framesPerPeriod();
		const auto rate = Engine::audioEngine()->baseSampleRate();
		Wavetable shape = squareWave();
		HeldNote note{frames};
		QVERIFY2(note.handle().frequency() > 0.0f,
			qPrintable(QStringLiteral("the fixture note must carry a real frequency, took %1 Hz")
				.arg(note.handle().frequency())));

		BSynth synth{shape.data(), &note.handle(), false, 1.0f, rate};
		std::array<sample_t, 64> rendered{};
		for (auto& sample : rendered)
		{
			sample = synth.nextStringSample(static_cast<float>(WavetableSamples));
		}

		const bool moved = std::any_of(rendered.begin(), rendered.end(),
			[first = rendered[0]](sample_t sample) { return sample != first; });
		QVERIFY2(moved, "a note with a real frequency must move through the wavetable");
	}
};

} // namespace lmms

QTEST_GUILESS_MAIN(lmms::BitInvaderAllocationTest)

#include "BitInvaderAllocationTest.moc"
