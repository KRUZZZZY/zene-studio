/*
 * EnvelopeAndLfoParametersTest.cpp - loading settings clears a prior user LFO waveform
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

#include <QtTest>

#include <QDataStream>
#include <QDomDocument>
#include <QFile>
#include <QTemporaryDir>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <mutex>
#include <new>
#include <thread>
#include <vector>

#include "Engine.h"
#include "EnvelopeAndLfoParameters.h"
#include "SampleBuffer.h"

using namespace lmms;

namespace
{

bool writeWaveFile(const QString& path, bool rising = true)
{
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly)) { return false; }
	QDataStream out(&file);
	out.setByteOrder(QDataStream::LittleEndian);
	constexpr quint32 sampleCount = 8;
	constexpr quint32 dataBytes = sampleCount * sizeof(qint16);
	out.writeRawData("RIFF", 4);
	out << quint32(36 + dataBytes);
	out.writeRawData("WAVEfmt ", 8);
	out << quint32(16) << quint16(1) << quint16(1) << quint32(44100)
		<< quint32(88200) << quint16(2) << quint16(16);
	out.writeRawData("data", 4);
	out << dataBytes;
	for (quint32 i = 0; i < sampleCount; ++i)
	{
		const qint16 value = static_cast<qint16>(rising ? i * 1000 : (sampleCount - i) * 1000);
		out << value;
	}
	return out.status() == QDataStream::Ok;
}

void loadSettings(EnvelopeAndLfoParameters& parameters, bool hasWaveAttribute, const QString& path = {},
			  int lfoWaveShape = -1, float lfoAmount = -1.0f)
{
	QDomDocument document;
	QDomElement settings = document.createElement(QStringLiteral("elvol"));
	if (hasWaveAttribute) { settings.setAttribute(QStringLiteral("userwavefile"), path); }
	if (lfoWaveShape >= 0) { settings.setAttribute(QStringLiteral("lshp"), QString::number(lfoWaveShape)); }
	if (lfoAmount >= 0.0f) { settings.setAttribute(QStringLiteral("lamt"), QString::number(lfoAmount)); }
	parameters.loadSettings(settings);
}

/*! The audio path's probe handshake: the reader reports that it is inside
 *  fillLfoLevel() and waits for the test to let it continue. Plain atomics and
 *  no clock, so the reader is held at a known point of the render call. */
std::atomic<bool> g_readerInsideFillLfoLevel{false};
std::atomic<bool> g_readerMayContinue{false};

void holdTheReaderInsideFillLfoLevel()
{
	g_readerInsideFillLfoLevel.store(true, std::memory_order_release);
	while (!g_readerMayContinue.load(std::memory_order_acquire))
	{
		std::this_thread::yield();
	}
}

void resetReaderProbeHandshake()
{
	g_readerInsideFillLfoLevel.store(false, std::memory_order_release);
	g_readerMayContinue.store(false, std::memory_order_release);
}

/*! The teardown's recorder: it keeps the stages the destructor reached in the
 *  order it reached them, and for each one whether the test had already
 *  announced the release of the held claim. The announcement is made
 *  immediately before the release, so a free that is recorded without it was
 *  made while the claim was still held. ReaderStillHeld is recorded once. */
class TeardownRecorder
{
public:
	using Stage = EnvelopeAndLfoParameters::TeardownStage;
	struct Entry
	{
		Stage stage;
		bool releasedBefore;
	};

	void install()
	{
		EnvelopeAndLfoParameters::setTeardownHook([this](Stage stage) { record(stage); });
	}
	void uninstall() { EnvelopeAndLfoParameters::setTeardownHook(nullptr); }
	//! set immediately before the held claim is released
	void announceRelease() { m_released.store(true, std::memory_order_seq_cst); }
	bool stillHeldSeen() const { return m_stillHeldSeen.load(std::memory_order_acquire); }

	std::vector<Entry> entries() const
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		return m_entries;
	}

	/*! Empty when the teardown ran in the order wait, still held, snapshots
	 *  freed, cache freed, and both frees came after the release. */
	QString verdict() const
	{
		const std::vector<Entry> log = entries();
		const Stage expected[] = {Stage::WaitingForReaders, Stage::ReaderStillHeld,
			Stage::SnapshotsFreed, Stage::CacheFreed};
		if (log.size() != 4) { return QStringLiteral("the teardown recorded %1 stages, expected 4").arg(log.size()); }
		for (std::size_t i = 0; i < log.size(); ++i)
		{
			if (log[i].stage != expected[i])
			{
				return QStringLiteral("stage %1 is out of order").arg(i);
			}
		}
		if (!log[2].releasedBefore) { return QStringLiteral("the snapshots were freed while the claim was held"); }
		if (!log[3].releasedBefore) { return QStringLiteral("the LFO cache was freed while the claim was held"); }
		return {};
	}

private:
	void record(Stage stage)
	{
		const bool released = m_released.load(std::memory_order_seq_cst);
		std::lock_guard<std::mutex> lock(m_mutex);
		if (stage == Stage::ReaderStillHeld)
		{
			if (m_stillHeldSeen.load(std::memory_order_relaxed)) { return; }
			m_stillHeldSeen.store(true, std::memory_order_release);
		}
		m_entries.push_back({stage, released});
	}

	mutable std::mutex m_mutex;
	std::vector<Entry> m_entries;
	std::atomic<bool> m_released{false};
	std::atomic<bool> m_stillHeldSeen{false};
};

/*! The storage a test destroys in place: the destructor runs on another thread
 *  and the memory outlives it, so a reader that a broken teardown failed to
 *  wait for reads a destroyed object and not freed memory, and the test fails
 *  on its assertions instead of on a crash. */
struct ParametersSlot
{
	alignas(EnvelopeAndLfoParameters) unsigned char bytes[sizeof(EnvelopeAndLfoParameters)];
	EnvelopeAndLfoParameters* make() { return new (bytes) EnvelopeAndLfoParameters(0.0f, nullptr); }
};

//! The test is told by the teardown itself that it waits (no clock): it
//! leaves this loop when a claim was seen still out, or - for a destructor
//! that does not wait - when the destruction completed.
void waitForStillHeldOrDestroyed(const TeardownRecorder& recorder, const std::atomic<bool>& destroyed)
{
	while (!recorder.stillHeldSeen() && !destroyed.load(std::memory_order_acquire))
	{
		std::this_thread::yield();
	}
}

//! The claim probe pins only the thread that asked for it.
thread_local bool t_pinnedAtClaim = false;
std::atomic<bool> g_readerHasClaim{false};
std::atomic<bool> g_claimMayContinue{false};

void holdTheReaderBetweenClaimAndLoad()
{
	if (!t_pinnedAtClaim) { return; }
	g_readerHasClaim.store(true, std::memory_order_release);
	while (!g_claimMayContinue.load(std::memory_order_acquire))
	{
		std::this_thread::yield();
	}
}

} // namespace

class EnvelopeAndLfoParametersTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		QVERIFY(m_tempDir.isValid());
		m_wavePath = m_tempDir.filePath(QStringLiteral("custom-lfo.wav"));
		QVERIFY(writeWaveFile(m_wavePath));
		m_otherWavePath = m_tempDir.filePath(QStringLiteral("custom-lfo-2.wav"));
		QVERIFY(writeWaveFile(m_otherWavePath, false));
	}

	void cleanupTestCase() { Engine::destroy(); }

	void missingWaveAttributeClearsPreviousWave()
	{
		EnvelopeAndLfoParameters parameters(0.0f, nullptr);
		loadSettings(parameters, true, m_wavePath);
		QVERIFY(parameters.getLfoUserWave()->size() > 0);

		loadSettings(parameters, false);
		QVERIFY(parameters.getLfoUserWave() == SampleBuffer::emptyBuffer());
	}

	void emptyWaveAttributeClearsPreviousWave()
	{
		EnvelopeAndLfoParameters parameters(0.0f, nullptr);
		loadSettings(parameters, true, m_wavePath);
		QVERIFY(parameters.getLfoUserWave()->size() > 0);

		loadSettings(parameters, true);
		QVERIFY(parameters.getLfoUserWave() == SampleBuffer::emptyBuffer());
	}

	/*! Cluster new-p9-117: the shapes are numbered 0..Count-1, so the number of
	 *  shapes is one past the last shape. The model's maximum was that number,
	 *  and the maximum of a range is an accepted value: the sentinel Count
	 *  itself could be held by the model. The renderer has no shape for it - its
	 *  switch falls back to a sine wave - so a saved or automated Count selected
	 *  a wave nobody chose. The range must end at the last real shape. */
	void theLfoWaveModelRangeEndsAtTheLastShape()
	{
		EnvelopeAndLfoParameters parameters(0.0f, nullptr);
		const IntModel& wave = parameters.getLfoWaveModel();
		const int lastShape = static_cast<int>(EnvelopeAndLfoParameters::LfoShape::RandomWave);

		QCOMPARE(wave.minValue(), 0);
		QVERIFY2(wave.maxValue() == lastShape,
			"the LFO wave model accepts a value past the last shape: the maximum "
			"is the Count sentinel, not the last waveform");
	}

	/*! Every real shape must still load exactly as it is, and the sentinel must
	 *  not be kept in the model: a value no button shows and the renderer renders
	 *  as a sine wave is not a selected waveform. */
	void theSentinelShapeIsNotKeptInTheModel()
	{
		EnvelopeAndLfoParameters parameters(0.0f, nullptr);
		const int lastShape = static_cast<int>(EnvelopeAndLfoParameters::LfoShape::RandomWave);
		const int sentinel = static_cast<int>(EnvelopeAndLfoParameters::LfoShape::Count);

		for (int shape = 0; shape <= lastShape; ++shape)
		{
			loadSettings(parameters, false, {}, shape);
			QCOMPARE(parameters.getLfoWaveModel().value(), shape);
		}

		loadSettings(parameters, false, {}, sentinel);
		QVERIFY2(parameters.getLfoWaveModel().value() != sentinel,
			"the model kept the Count sentinel, which is not a waveform");
		QCOMPARE(parameters.getLfoWaveModel().value(), lastShape);
	}

	/*! The audio path must not wait for the publisher. The publisher is held
	 *  at the publication point (the test seam setPublicationHook()) while the
	 *  audio path claims the published snapshot: the claim must go through
	 *  without the publisher's help. */
	void theAudioPathDoesNotWaitForAPublisher()
	{
		EnvelopeAndLfoParameters parameters(0.0f, nullptr);
		std::atomic<bool> publisherHeld{false};
		std::atomic<bool> readerEntered{false};
		std::atomic<bool> readerDone{false};
		std::atomic<bool> claimedWhileHeld{false};

		EnvelopeAndLfoParameters::setPublicationHook([&]() {
			publisherHeld.store(true, std::memory_order_release);
			// wait for the audio path to reach the claim
			while (!readerEntered.load(std::memory_order_acquire)) { std::this_thread::yield(); }
			// the claim must happen while the publisher is held
			for (int i = 0; i < 1000000; ++i)
			{
				if (parameters.audioStateReaders() > 0)
				{
					claimedWhileHeld.store(true, std::memory_order_release);
					break;
				}
				if ((i % 64) == 0) { std::this_thread::yield(); }
			}
		});

		// the publisher: a publication that is held at the publication point
		std::thread publisher([&]() { parameters.updateSampleVars(); });
		// the audio path: it claims the published snapshot and holds it
		std::thread reader([&]() {
			while (!publisherHeld.load(std::memory_order_acquire)) { std::this_thread::yield(); }
			readerEntered.store(true, std::memory_order_release);
			parameters.holdAudioState();
			readerDone.store(true, std::memory_order_release);
		});

		publisher.join();
		reader.join();
		EnvelopeAndLfoParameters::setPublicationHook(nullptr);
		parameters.releaseHeldAudioState();

		QVERIFY(readerDone.load(std::memory_order_acquire));
		QVERIFY2(claimedWhileHeld.load(std::memory_order_acquire),
			"the audio path did not claim the published snapshot while the "
			"publisher was held: it waited for the publisher");
	}

	/*! The LFO shape cache must not be answered with data that was built from
	 *  an older snapshot: a publication that happens while a reader holds the
	 *  previous snapshot must not be lost by that reader's rebuild. */
	void theLfoShapeCacheIsNotStaleAfterAPublication()
	{
		EnvelopeAndLfoParameters parameters(0.0f, nullptr);
		const int userWave =
			static_cast<int>(EnvelopeAndLfoParameters::LfoShape::UserDefinedWave);
		const auto frames = Engine::audioEngine()->framesPerPeriod();

		// the amount is loaded, not set afterwards: setting it would publish
		// again and hide the publication this test is about
		loadSettings(parameters, true, m_wavePath, userWave, 1.0f);

		// the audio path renders the first wave
		std::vector<float> first(frames);
		parameters.fillLevel(first.data(), 0, std::numeric_limits<f_cnt_t>::max(), frames);

		// The writer publishes another wave. While the publication starts, the
		// audio path fills a level: it holds the previous snapshot, and the
		// publication must not be lost by what that reader does with the shape
		// cache.
		std::vector<float> during(frames);
		EnvelopeAndLfoParameters::setPublicationStartHook([&]() {
			std::thread reader([&]() {
				parameters.fillLevel(during.data(), 0, std::numeric_limits<f_cnt_t>::max(), frames);
			});
			reader.join();
		});
		loadSettings(parameters, true, m_otherWavePath, userWave, 1.0f);
		EnvelopeAndLfoParameters::setPublicationStartHook(nullptr);

		// the audio path must render the new wave now, not a shape cache that
		// was built from the previous snapshot
		std::vector<float> after(frames);
		parameters.fillLevel(after.data(), 0, std::numeric_limits<f_cnt_t>::max(), frames);

		QVERIFY(after != first);
	}

	/*! The wave the audio path samples must not be freed by a wave that
	 *  replaces it: the audio thread may be sampling it right now. The test
	 *  stands in for the audio thread by holding the published snapshot (the
	 *  test seam holdAudioState()), which is what the audio path holds while
	 *  it fills a level. */
	void replacedUserWaveIsNotFreedWhileTheAudioPathHoldsIt()
	{
		EnvelopeAndLfoParameters parameters(0.0f, nullptr);
		loadSettings(parameters, true, m_wavePath);
		const std::weak_ptr<const SampleBuffer> weakWave = parameters.getLfoUserWave();
		QVERIFY(!weakWave.expired());

		// the audio path holds the published snapshot
		QVERIFY(parameters.holdAudioState());

		// a wave that replaces it must not free the wave that is in use
		loadSettings(parameters, true, m_otherWavePath);

		QVERIFY(!weakWave.expired());
		QVERIFY(parameters.getLfoUserWave() != weakWave.lock());
		parameters.releaseHeldAudioState();
	}

	/*! The audio path samples the wave that was published with the
	 *  parameters, so replacing the wave changes what it renders. */
	void theAudioPathSamplesThePublishedUserWave()
	{
		EnvelopeAndLfoParameters parameters(0.0f, nullptr);
		const int userWave =
			static_cast<int>(EnvelopeAndLfoParameters::LfoShape::UserDefinedWave);
		const auto frames = Engine::audioEngine()->framesPerPeriod();

		loadSettings(parameters, true, m_wavePath, userWave);
		parameters.getLfoAmountModel().setValue(1.0f);
		std::vector<float> first(frames);
		parameters.fillLevel(first.data(), 0, std::numeric_limits<f_cnt_t>::max(), frames);

		loadSettings(parameters, true, m_otherWavePath, userWave);
		parameters.getLfoAmountModel().setValue(1.0f);
		std::vector<float> second(frames);
		parameters.fillLevel(second.data(), 0, std::numeric_limits<f_cnt_t>::max(), frames);

		QVERIFY(first != second);
	}

	/*! Cluster new-p10-118: the audio thread advances the LFOs once per period
	 *  (AudioEngine STAGE 3 -> LfoInstances::trigger()). The advance must not
	 *  lock and must not walk the registry of LFO instances: the phase is a
	 *  property of the LFO and of the frames that were rendered, so it advances
	 *  the same way whether or not the registry holds the instance. The
	 *  registry's own list is the control thread's to mutate; the audio thread
	 *  reads a period counter that no list edit can block.
	 *
	 *  The instance is taken out of the registry before the trigger, so this
	 *  test states the contract rather than the walk: before the fix the phase
	 *  moved only for the instances the walk met, and this LFO stayed frozen. */
	void theLfoPhaseAdvancesWithoutARegistryWalk()
	{
		EnvelopeAndLfoParameters parameters(0.0f, nullptr);
		parameters.getLfoAmountModel().setValue(1.0f);
		const auto frames = Engine::audioEngine()->framesPerPeriod();
		QVERIFY(frames > 0);

		const auto render = [&]() {
			std::vector<float> level(frames, 0.0f);
			parameters.fillLevel(level.data(), 0, std::numeric_limits<f_cnt_t>::max(), frames);
			return level;
		};

		EnvelopeAndLfoParameters::instances()->remove(&parameters);
		const std::vector<float> before = render();
		EnvelopeAndLfoParameters::instances()->trigger();
		const std::vector<float> after = render();

		float step = 0.0f;
		for (std::size_t i = 0; i < before.size(); ++i)
		{
			step = std::max(step, std::fabs(after[i] - before[i]));
		}
		QVERIFY2(step > 1.0e-6f,
			"the LFO phase did not advance by one period: the advance is a walk "
			"over the LFO registry, not a period counter the audio thread reads");
	}

	/*! The reset of the LFOs runs on the audio thread as well (Song's per-period
	 *  scheduling at the start of the song), so it must not lock or walk either.
	 *  It puts every LFO back to the same phase: two LFOs that were at different
	 *  phases render the same level after it. */
	void theLfoResetPutsEveryLfoBackToTheSamePhase()
	{
		EnvelopeAndLfoParameters first(0.0f, nullptr);
		first.getLfoAmountModel().setValue(1.0f);
		const auto frames = Engine::audioEngine()->framesPerPeriod();
		// the phase step of a few periods is a fraction of one oscillation, so
		// "the two levels differ" is a phase difference and not a wrap
		QVERIFY(first.getLfoOscillationFrames() > 16 * frames);

		const auto render = [&](EnvelopeAndLfoParameters& parameters) {
			std::vector<float> level(frames, 0.0f);
			parameters.fillLevel(level.data(), 0, std::numeric_limits<f_cnt_t>::max(), frames);
			return level;
		};

		// one LFO runs for a few periods; the other starts later, at its own
		// phase origin
		for (int i = 0; i < 4; ++i) { EnvelopeAndLfoParameters::instances()->trigger(); }
		EnvelopeAndLfoParameters second(0.0f, nullptr);
		second.getLfoAmountModel().setValue(1.0f);
		QVERIFY(render(first) != render(second));

		EnvelopeAndLfoParameters::instances()->reset();
		const std::vector<float> firstAfter = render(first);
		const std::vector<float> secondAfter = render(second);
		QVERIFY(firstAfter == secondAfter);
	}

	/*! A late audio-path call may find no published snapshot: the destructor
	 *  takes the snapshot away before the object is gone. fillLevel() must not
	 *  dereference the missing snapshot; it fills the period with a defined
	 *  level, gives the claim back, and works again once a snapshot is
	 *  published. */
	void fillLevelWithoutAPublishedSnapshotFillsSilence()
	{
		EnvelopeAndLfoParameters parameters(0.0f, nullptr);
		const auto frames = Engine::audioEngine()->framesPerPeriod();
		std::vector<float> level(frames, 123.0f);

		parameters.detachAudioState();
		parameters.fillLevel(level.data(), 0, std::numeric_limits<f_cnt_t>::max(), frames);

		for (const float value : level) { QCOMPARE(value, 0.0f); }
		QCOMPARE(parameters.audioStateReaders(), 0);

		// the empty period: nothing to fill, and still no leaked claim
		parameters.fillLevel(level.data(), 0, std::numeric_limits<f_cnt_t>::max(), 0);
		QCOMPARE(parameters.audioStateReaders(), 0);

		// a publication brings the snapshot back and the audio path follows it
		parameters.updateSampleVars();
		QVERIFY(parameters.holdAudioState());
		parameters.releaseHeldAudioState();
		QCOMPARE(parameters.audioStateReaders(), 0);
	}

	/*! The teardown must not free what a reader uses - the published snapshot,
	 *  the retired ones, the LFO shape cache - while a reader still holds a
	 *  snapshot. The test holds a claim exactly as the audio path does while it
	 *  fills a level and destroys the parameters on another thread. The
	 *  teardown reports every turn of its wait (ReaderStillHeld); the test
	 *  announces the release immediately before it gives the claim back and
	 *  asserts the recorded order: the wait was seen, and both frees came after
	 *  the announcement. No clock, no instant check of "not finished yet". */
	void theDestructorWaitsForTheReaderThatHoldsASnapshot()
	{
		ParametersSlot slot;
		EnvelopeAndLfoParameters* const parameters = slot.make();
		QVERIFY(parameters->holdAudioState());
		QCOMPARE(parameters->audioStateReaders(), 1);

		// the held snapshot becomes a retired one: the destructor has to free
		// those as well
		parameters->updateSampleVars();
		QCOMPARE(parameters->audioStateReaders(), 1);

		TeardownRecorder recorder;
		recorder.install();
		std::atomic<bool> destroyed{false};
		std::thread destroyer([parameters, &destroyed]() {
			parameters->~EnvelopeAndLfoParameters();
			destroyed.store(true, std::memory_order_release);
		});

		waitForStillHeldOrDestroyed(recorder, destroyed);
		// the holder gives its last claim back: the announcement comes first
		// and nothing of the holder is touched after the release
		recorder.announceRelease();
		parameters->releaseHeldAudioState();
		destroyer.join();
		recorder.uninstall();

		QVERIFY2(recorder.stillHeldSeen(),
			"the destructor never found the claim still held: it did not wait for the reader");
		const QString verdict = recorder.verdict();
		QVERIFY2(verdict.isEmpty(), qPrintable(verdict));
		QVERIFY(destroyed.load(std::memory_order_acquire));
	}

	/*! A reader that finds no published snapshot must not leave a claim behind:
	 *  the destructor waits for every claim, so a leaked one would hang the
	 *  teardown. Every accessor of the snapshot is driven with the snapshot
	 *  taken away (the seam detachAudioState()), and each one has to answer and
	 *  leave the count at zero. */
	void aReaderThatFindsNoSnapshotLeavesNoClaimBehind()
	{
		EnvelopeAndLfoParameters* const parameters =
			new EnvelopeAndLfoParameters(0.0f, nullptr);
		const auto frames = Engine::audioEngine()->framesPerPeriod();
		std::vector<float> level(frames, 7.0f);

		parameters->detachAudioState();

		parameters->fillLevel(level.data(), 0, std::numeric_limits<f_cnt_t>::max(), frames);
		QCOMPARE(parameters->audioStateReaders(), 0);
		QVERIFY(!parameters->holdAudioState());
		QCOMPARE(parameters->audioStateReaders(), 0);
		QCOMPARE(parameters->PAHD_Frames(), 0);
		QCOMPARE(parameters->audioStateReaders(), 0);
		QCOMPARE(parameters->releaseFrames(), 0);
		QCOMPARE(parameters->audioStateReaders(), 0);
		QCOMPARE(parameters->getLfoPredelayFrames(), 0);
		QCOMPARE(parameters->audioStateReaders(), 0);
		QCOMPARE(parameters->getLfoAttackFrames(), 0);
		QCOMPARE(parameters->audioStateReaders(), 0);
		QCOMPARE(parameters->getLfoOscillationFrames(), 1);
		QCOMPARE(parameters->audioStateReaders(), 0);
		parameters->getLfoUserWave();
		QCOMPARE(parameters->audioStateReaders(), 0);

		// the claims are balanced, so the teardown completes
		std::atomic<bool> destroyed{false};
		std::thread destroyer([parameters, &destroyed]() {
			delete parameters;
			destroyed.store(true, std::memory_order_release);
		});
		destroyer.join();
		QVERIFY(destroyed.load(std::memory_order_acquire));
	}

	/*! The teardown must not free the LFO shape cache while the audio path is
	 *  inside fillLfoLevel() and about to use it. The probe seam pins the reader
	 *  there (a valid cache, so the reader reads it and does not rebuild it),
	 *  the teardown starts while the reader holds its claim, and the recorded
	 *  order says that the wait was seen and that neither the snapshots nor the
	 *  cache were freed before the release was announced. */
	void theDestructorKeepsTheLfoCacheForAReaderThatIsInsideFillLevel()
	{
		ParametersSlot slot;
		EnvelopeAndLfoParameters* const parameters = slot.make();
		const auto frames = Engine::audioEngine()->framesPerPeriod();
		parameters->getLfoAmountModel().setValue(1.0f);

		// build the cache for the published snapshot and the current phase, so
		// the held reader only reads it
		std::vector<float> warm(frames, 0.0f);
		parameters->fillLevel(warm.data(), 0, std::numeric_limits<f_cnt_t>::max(), frames);

		resetReaderProbeHandshake();
		std::atomic<bool> readerReturned{false};
		std::atomic<bool> destroyed{false};
		TeardownRecorder recorder;
		recorder.install();
		EnvelopeAndLfoParameters::setLfoCacheProbe(&holdTheReaderInsideFillLfoLevel);

		std::thread reader([parameters, &readerReturned]() {
			const auto period = Engine::audioEngine()->framesPerPeriod();
			std::vector<float> level(period, 0.0f);
			parameters->fillLevel(level.data(), 0, std::numeric_limits<f_cnt_t>::max(), period);
			readerReturned.store(true, std::memory_order_release);
		});

		// the reader is inside fillLfoLevel() with a claim out before the
		// teardown starts
		while (!g_readerInsideFillLfoLevel.load(std::memory_order_acquire))
		{
			std::this_thread::yield();
		}

		std::thread destroyer([parameters, &destroyed]() {
			parameters->~EnvelopeAndLfoParameters();
			destroyed.store(true, std::memory_order_release);
		});

		waitForStillHeldOrDestroyed(recorder, destroyed);
		// the reader may use the cache now: the announcement precedes the
		// release, which comes when the reader returns from fillLevel()
		recorder.announceRelease();
		g_readerMayContinue.store(true, std::memory_order_release);
		reader.join();
		destroyer.join();
		EnvelopeAndLfoParameters::setLfoCacheProbe(nullptr);
		recorder.uninstall();
		resetReaderProbeHandshake();

		QVERIFY2(recorder.stillHeldSeen(),
			"the destructor never found the audio path still inside fillLfoLevel()");
		const QString verdict = recorder.verdict();
		QVERIFY2(verdict.isEmpty(), qPrintable(verdict));
		QVERIFY(readerReturned.load(std::memory_order_acquire));
		QVERIFY(destroyed.load(std::memory_order_acquire));
	}

	/*! The null-snapshot overlap: a reader has raised the count with its claim
	 *  and has not yet loaded the published snapshot when the teardown runs.
	 *  The claim probe pins the reader exactly there. The teardown has taken
	 *  the snapshot away (it fires ReaderStillHeld after the exchange to null,
	 *  from inside the wait), so the reader loads null; it must give the claim
	 *  back itself and report no snapshot, or the teardown waits forever. */
	void aReaderBetweenItsClaimAndItsLoadGivesTheClaimBackWhenTheSnapshotIsGone()
	{
		ParametersSlot slot;
		EnvelopeAndLfoParameters* const parameters = slot.make();

		g_readerHasClaim.store(false, std::memory_order_release);
		g_claimMayContinue.store(false, std::memory_order_release);
		std::atomic<bool> readerGotSnapshot{true};
		std::atomic<bool> destroyed{false};
		TeardownRecorder recorder;
		recorder.install();
		EnvelopeAndLfoParameters::setClaimProbe(&holdTheReaderBetweenClaimAndLoad);

		std::thread reader([parameters, &readerGotSnapshot]() {
			t_pinnedAtClaim = true;
			readerGotSnapshot.store(parameters->holdAudioState(), std::memory_order_release);
		});
		while (!g_readerHasClaim.load(std::memory_order_acquire))
		{
			std::this_thread::yield();
		}
		QCOMPARE(parameters->audioStateReaders(), 1);

		std::thread destroyer([parameters, &destroyed]() {
			parameters->~EnvelopeAndLfoParameters();
			destroyed.store(true, std::memory_order_release);
		});

		// the teardown has closed the snapshot, taken it away and found the
		// reader's claim out: now the reader runs on to its load
		waitForStillHeldOrDestroyed(recorder, destroyed);
		recorder.announceRelease();
		g_claimMayContinue.store(true, std::memory_order_release);
		reader.join();
		destroyer.join();
		EnvelopeAndLfoParameters::setClaimProbe(nullptr);
		recorder.uninstall();

		QVERIFY2(recorder.stillHeldSeen(),
			"the destructor never found the reader's claim still out: it did not wait for it");
		QVERIFY2(!readerGotSnapshot.load(std::memory_order_acquire),
			"the reader got a snapshot that the teardown had already taken away");
		const QString verdict = recorder.verdict();
		QVERIFY2(verdict.isEmpty(), qPrintable(verdict));
		QVERIFY(destroyed.load(std::memory_order_acquire));
	}

private:
	QTemporaryDir m_tempDir;
	QString m_wavePath;
	QString m_otherWavePath;
};

QTEST_GUILESS_MAIN(EnvelopeAndLfoParametersTest)
#include "EnvelopeAndLfoParametersTest.moc"
