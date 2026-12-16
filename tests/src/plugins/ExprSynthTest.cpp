/*
 * ExprSynthTest.cpp - long-note expression time and wave-table copy regressions
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 */

#include <QTest>
#include <QLoggingCategory>

#include <array>
#include <atomic>
#include <chrono>
#include <stdexcept>
#include <string>
#include <thread>

#include "AudioEngine.h"
#include "AutomatableModel.h"
#include "Engine.h"
#include "Graph.h"
#include "InstrumentTrack.h"
#include "Note.h"
#include "NotePlayHandle.h"
#include "SampleFrame.h"
#include "Song.h"
#include "Track.h"

#define private public
#include "ExprSynth.h"
#undef private

// Keep the implementation in this translation unit so only this test's view
// of ExprSynth relaxes access to its frame counter.
#include "../../../plugins/Xpressive/ExprSynth.cpp"

namespace
{

QStringList g_capturedMessages;

void captureMessage(QtMsgType type, const QMessageLogContext& context, const QString& message)
{
	g_capturedMessages.append(message);
}

//! An expression function that throws when the expression is evaluated.
struct ThrowingExpressionFunction : public exprtk::ifunction<float>
{
	using exprtk::ifunction<float>::operator();

	ThrowingExpressionFunction() : exprtk::ifunction<float>(1) {}

	float operator()(const float& value) override
	{
		throw std::runtime_error("boom");
	}
};

//! Reads the render error a synth recorded for a later report. The accessor only
//! exists after the fix, so this helper keeps the test compilable against the
//! unfixed product code as well.
template <typename Synth>
bool readPendingError(Synth& synth, std::string& message)
{
	if constexpr (requires { synth.takePendingError(); synth.pendingError(); })
	{
		if (!synth.takePendingError())
		{
			return false;
		}
		message.assign(synth.pendingError());
		return true;
	}
	else
	{
		return false;
	}
}

//! Reseeds the per-expression rand() generator of front, when it has one. The
//! unfixed code keeps rand() on a shared global generator, so there is nothing
//! per-expression to reseed and this reports false; the interleaving checks in
//! the slot then also fail because every front draws from that one sequence.
template <typename Front>
bool reseedSimpleRand(Front& front, unsigned int seed)
{
	auto* const data = front.getData();
	if (data == nullptr)
	{
		return false;
	}
	if constexpr (requires { data->m_simple_rand.m_generator.seed(seed); })
	{
		data->m_simple_rand.m_generator.seed(seed);
		if constexpr (requires { data->m_simple_rand.m_dist.reset(); })
		{
			data->m_simple_rand.m_dist.reset();
		}
		return true;
	}
	return false;
}

//! Records four successive rand() values of an expression.
std::array<float, 4> recordRandSequence(lmms::ExprFront& front)
{
	std::array<float, 4> values{};
	for (float& value : values)
	{
		value = front.evaluate();
	}
	return values;
}

bool randValuesInRange(const std::array<float, 4>& values)
{
	for (const float value : values)
	{
		if (!(value >= -1.0f && value < 1.0f))
		{
			return false;
		}
	}
	return true;
}

bool keepOk(bool ok, bool condition)
{
	return ok && condition;
}

//! Takes the render error a second time. The error must be reported once, even
//! though the broken expression throws in every period.
template <typename Synth>
bool takePendingErrorAgain(Synth& synth)
{
	if constexpr (requires { synth.takePendingError(); })
	{
		return synth.takePendingError();
	}
	else
	{
		return false;
	}
}

}

namespace lmms
{

namespace
{

/*! The hash word the plug-in's table and mixing produce for one index and seed.
 *
 * The mixing is repeated here on purpose: the expectation below must come from
 * the table, not from the normalisation under test. `random_data` and
 * `rotateLeft` are the product's own, because this file compiles
 * ExprSynth.cpp.
 */
unsigned int randvHash(const unsigned int index, const int seed)
{
	const int dataSize = RandomVectorSeedFunction::data_size;
	const unsigned int si = seed % dataSize;
	const unsigned int sa = seed / dataSize;
	unsigned int res = rotateLeft(random_data[(index + 23 * si + 1) % dataSize]
		^ random_data[(index / dataSize + sa) % dataSize], sa % 31 + 1);
	res ^= rotateLeft(random_data[(3 * index + si + 13) % dataSize], (index + 2 * si) % 32)
		^ rotateLeft(random_data[(index / dataSize + 2 * sa) % dataSize], index % 31 + 1);
	return res;
}

/*! The documented value of `randv(index, seed)`: the signed 32-bit hash over
 *  the positive 2^31.
 *
 * The top bit of the hash is its sign, so the signed value is the hash reduced
 * modulo 2^32 into `int` range. The divisor is the positive 2^31: `1 << 31` is
 * `INT_MIN` on a 32-bit `int`, and dividing by that inverts every value.
 */
float randvUnit(const unsigned int index, const int seed)
{
	const unsigned int hash = randvHash(index, seed);
	const double signedHash = hash < 0x80000000u ? static_cast<double>(hash)
		: static_cast<double>(hash) - 4294967296.0;
	return static_cast<float>(signedHash / 2147483648.0);
}

//! Checks one index/seed pair against the documented normalisation.
void verifyRandvUnit(const unsigned int index, const int seed)
{
	const float expected = randvUnit(index, seed);
	const float actual = RandomVectorSeedFunction::randv(static_cast<float>(index), seed);
	QVERIFY2(std::fabs(actual - expected) < 1e-6f,
		qPrintable(QString("randsv(%1,%2) returned %3, but the signed hash over the "
			"positive 2^31 is %4 (a negative divisor returns %5)")
			.arg(index).arg(seed).arg(actual).arg(expected).arg(-expected)));
}

} // namespace

class ExprSynthTimeTest : public QObject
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
		Engine::getSong()->clearProject();
		Engine::destroy();
		NotePlayHandleManager::free();
	}

	void expressionTimeContinuesPast32BitFrameCount()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(
			Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		Note note(TimePos(1), TimePos(0));
		NotePlayHandle noteHandle(track, 0, 64, note);

		WaveSample wave(1);
		wave.setInterpolate(false);
		FloatModel pan1(0.f, -1.f, 1.f, 0.01f);
		FloatModel pan2(0.f, -1.f, 1.f, 0.01f);
		constexpr sample_rate_t sampleRate = 48000;
		ExprSynth synth(&wave, &wave, &wave,
			new ExprFront("t + integrate(1)", 8),
			new ExprFront("t + integrate(1)", 8),
			&noteHandle, sampleRate, &pan1, &pan2, 10.f);

		synth.m_note_sample = (f_cnt_t{1} << 32) - 1;
		SampleFrame output[1];
		synth.renderOutput(1, output);
		synth.renderOutput(1, output);
		QVERIFY2(output[0].left() > 80000.f,
			"the expression's t variable wrapped after the 32-bit frame boundary");
		QVERIFY(synth.m_note_sample == (f_cnt_t{1} << 32) + 1);
	}

	void releaseTimeCountsOnFromTheReleasePosition()
	{
		// A note that is released before its first render period has its release
		// position at the very first sample. The position must not be confused with
		// the "not set yet" marker, or the release time restarts at the next period.
		auto* track = dynamic_cast<InstrumentTrack*>(
			Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		Note note(TimePos(1), TimePos(0));
		NotePlayHandle noteHandle(track, 0, 64, note);
		noteHandle.noteOff(0);

		WaveSample wave(1);
		wave.setInterpolate(false);
		FloatModel pan1(0.f, -1.f, 1.f, 0.01f);
		FloatModel pan2(0.f, -1.f, 1.f, 0.01f);
		constexpr sample_rate_t sampleRate = 48000;
		// "trel" is the time since the release, so the rendered value is the
		// release time of the last rendered frame.
		ExprSynth synth(&wave, &wave, &wave,
			new ExprFront("trel", 8),
			new ExprFront("trel", 8),
			&noteHandle, sampleRate, &pan1, &pan2, 10.f);

		SampleFrame output[64];
		synth.renderOutput(64, output);
		const float trelAfterFirstPeriod = output[63].left();
		synth.renderOutput(64, output);
		const float trelAfterSecondPeriod = output[63].left();

		QVERIFY2(trelAfterFirstPeriod > 0.f,
			"the release time did not start counting after the release");
		QVERIFY2(trelAfterSecondPeriod > trelAfterFirstPeriod,
			"the release time restarted instead of counting on from the release position");
		QVERIFY2(synth.m_note_rel_sample == 0,
			"the release position was moved to the start of the second render period");
	}

	void aliasedExprFrontIsDeletedOnce()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(
			Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		Note note(TimePos(1), TimePos(0));
		NotePlayHandle noteHandle(track, 0, 64, note);

		WaveSample wave(1);
		wave.setInterpolate(false);
		FloatModel pan1(0.f, -1.f, 1.f, 0.01f);
		FloatModel pan2(0.f, -1.f, 1.f, 0.01f);
		constexpr sample_rate_t sampleRate = 48000;
		SampleFrame output[64];
		{
			auto* front = new ExprFront("1", 8);
			ExprSynth synth(&wave, &wave, &wave, front, front,
				&noteHandle, sampleRate, &pan1, &pan2, 10.f);
			synth.renderOutput(64, output);
			QCOMPARE(output[0].left(), 1.f);
			QCOMPARE(output[63].left(), 1.f);
		}
	}

	void expressionRenderErrorIsNotLoggedOnTheAudioThread()
	{
		// The render path runs on the audio thread. Logging there allocates and can
		// lock, so a failing expression must not log; the error is recorded and
		// reported later from the main thread.
		ThrowingExpressionFunction boom;
		auto* front = new ExprFront("boom(0)", 8);
		QVERIFY(front->getData() != nullptr);
		QVERIFY(front->getData()->m_symbol_table.add_function("boom", boom));
		auto* front2 = new ExprFront("boom(0)", 8);
		QVERIFY(front2->getData()->m_symbol_table.add_function("boom", boom));

		auto* track = dynamic_cast<InstrumentTrack*>(
			Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		Note note(TimePos(1), TimePos(0));
		NotePlayHandle noteHandle(track, 0, 64, note);

		WaveSample wave(1);
		wave.setInterpolate(false);
		FloatModel pan1(0.f, -1.f, 1.f, 0.01f);
		FloatModel pan2(0.f, -1.f, 1.f, 0.01f);
		constexpr sample_rate_t sampleRate = 48000;
		ExprSynth synth(&wave, &wave, &wave, front, front2,
			&noteHandle, sampleRate, &pan1, &pan2, 10.f);
		QVERIFY(synth.m_exprO1->isValid());
		QVERIFY(synth.m_exprO2->isValid());

		g_capturedMessages.clear();
		qInstallMessageHandler(captureMessage);
		SampleFrame output[64];
		synth.renderOutput(64, output);
		qInstallMessageHandler(nullptr);

		std::string message;
		const bool hasPendingError = readPendingError(synth, message);
		const QStringList captured = g_capturedMessages;
		g_capturedMessages.clear();

		QVERIFY2(captured.isEmpty(),
			qPrintable("the render path logged on the audio thread: " + captured.join(", ")));
		QVERIFY2(hasPendingError, "the render error was not recorded for a later report");
		QVERIFY2(message.find("boom") != std::string::npos,
			"the recorded render error did not carry the exception message");
		QVERIFY2(!takePendingErrorAgain(synth),
			"the render error was offered for reporting a second time");
	}

	void waveTableCopyWaitsForRenderPeriod()
	{
		// Playing notes read their wave tables every frame, and a render period holds the
		// audio change lock for its whole length. A table overwrite from the GUI or a
		// project load must wait for that lock instead of writing mid-period.
		WaveSample wave(4);
		graphModel graph(-1.f, 1.f, 4, nullptr);
		const float newSamples[4] = {0.5f, 0.5f, 0.5f, 0.5f};
		graph.setSamples(newSamples);

		std::atomic<bool> copied{false};
		bool copiedWhileHeld = false;
		std::thread editor;
		{
			const auto renderPeriod = Engine::audioEngine()->requestChangesGuard();
			editor = std::thread{[&wave, &graph, &copied] {
				wave.copyFrom(&graph);
				copied = true;
			}};
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{1};
			while (!copied && std::chrono::steady_clock::now() < deadline)
			{
				std::this_thread::sleep_for(std::chrono::milliseconds{1});
			}
			copiedWhileHeld = copied;
		}
		editor.join();

		QVERIFY2(!copiedWhileHeld,
			"the wave table was overwritten while a render period held the audio change lock");
		QVERIFY(copied);
		QCOMPARE(wave.m_samples[0], 0.5f);
	}

	void integrateWithoutFrameCounterDoesNotDivideByZero()
	{
		// With no frame counter no integrate call is ever counted, so the callback has no
		// cycle to advance. It must return zero rather than take its cycle position modulo
		// that empty count, which traps as an integer division by zero.
		ExprFront expr("integrate(1)", 8);
		expr.setIntegrate(nullptr, 48000);
		QVERIFY(expr.compile());
		QCOMPARE(expr.evaluate(), 0.f);
		QCOMPARE(expr.evaluate(), 0.f);
	}

	void randSequencesAreIndependentBetweenExpressions()
	{
		// rand() used one mutable global generator: evaluating one expression
		// (audio thread) while another thread constructed an ExprFront (GUI
		// preview, or another note) or evaluated rand() mutated the same state.
		// Each expression must own its generator, so reseeding two fronts to
		// the same seed makes them replay the same sequence, and neither
		// interleaved evaluations of another front nor constructing a third
		// front between evaluations may change a front's sequence. Fresh
		// fronts still differ, because each takes a fresh seed at construction.
		ExprFront first("rand()", 8);
		ExprFront second("rand()", 8);
		QVERIFY(first.compile());
		QVERIFY(second.compile());

		bool ok = first.evaluate() != second.evaluate();

		ok = keepOk(ok, reseedSimpleRand(first, 12345u));
		ok = keepOk(ok, reseedSimpleRand(second, 12345u));
		const std::array<float, 4> firstAlone = recordRandSequence(first);
		ok = keepOk(ok, randValuesInRange(firstAlone));

		ok = keepOk(ok, reseedSimpleRand(first, 12345u));
		std::array<float, 4> firstInterleaved{};
		for (float& value : firstInterleaved)
		{
			value = first.evaluate();
			(void) second.evaluate();
		}
		ok = keepOk(ok, firstInterleaved == firstAlone);

		ok = keepOk(ok, reseedSimpleRand(first, 12345u));
		std::array<float, 4> firstAroundThird{};
		firstAroundThird[0] = first.evaluate();
		firstAroundThird[1] = first.evaluate();
		{
			ExprFront third("rand()", 8);
			ok = keepOk(ok, third.compile());
			(void) third.evaluate();
		}
		firstAroundThird[2] = first.evaluate();
		firstAroundThird[3] = first.evaluate();
		ok = keepOk(ok, firstAroundThird == firstAlone);

		QVERIFY2(ok,
			"rand() sequences are not independent per expression: "
			"a shared generator is perturbed by other evaluations or constructions");
	}

	void waveTableCopyFromShorterGraphStaysInGraphSamples()
	{
		// A graph shorter than its table takes only its own samples. The graph's buffer
		// still holds older samples past its length after setLength() shrinks it, and
		// they must not reach the table. The table keeps its length: playing notes hold
		// its pointer and length.
		graphModel graph(-1.f, 1.f, 8, nullptr);
		const float oldSamples[8] = {0.9f, 0.9f, 0.9f, 0.9f, 0.9f, 0.9f, 0.9f, 0.9f};
		graph.setSamples(oldSamples);
		graph.setLength(2);
		const float newSamples[2] = {0.5f, -0.5f};
		graph.setSamples(newSamples);

		WaveSample wave(8);
		for (int i = 0; i < 8; ++i)
		{
			wave.m_samples[i] = 0.25f;
		}
		wave.copyFrom(&graph);

		QCOMPARE(wave.m_length, 8);
		QCOMPARE(wave.m_samples[0], 0.5f);
		QCOMPARE(wave.m_samples[1], -0.5f);
		for (int i = 2; i < 8; ++i)
		{
			QVERIFY2(wave.m_samples[i] == 0.0f,
				qPrintable(QString("table sample %1 was copied from past the graph's length").arg(i)));
		}
	}

	void waveTableCopyFromLongerGraphKeepsTableLength()
	{
		// A graph longer than its table fills the table and leaves its own length alone.
		graphModel graph(-1.f, 1.f, 8, nullptr);
		const float samples[8] = {0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f};
		graph.setSamples(samples);

		WaveSample wave(4);
		wave.copyFrom(&graph);

		QCOMPARE(wave.m_length, 4);
		for (int i = 0; i < 4; ++i)
		{
			QCOMPARE(wave.m_samples[i], samples[i]);
		}
	}

	void randvNormalizesTheHashAgainstPositiveTwoPow31()
	{
		// randv/randsv turn a 32-bit hash into [-1,1) by dividing the signed hash
		// by 2^31. `1 << 31` is INT_MIN on a 32-bit int, so dividing by it
		// reversed the sign of every value the plug-in generates.
		constexpr unsigned int indexes[] = {0u, 1u, 2u, 65535u, 100000u};
		constexpr int seeds[] = {0, 1, 3, 7};
		for (const unsigned int index : indexes)
		{
			for (const int seed : seeds)
			{
				verifyRandvUnit(index, seed);
			}
		}
	}

	void randomVectorFunctionUsesThePositiveNormalization()
	{
		// randv() is a per-note RandomVectorFunction: the same normalisation
		// reaches it through its own seed.
		RandomVectorFunction vector(12345u);
		const float expected = randvUnit(7u, 12345);
		const float actual = vector(7.0f);
		QVERIFY2(std::fabs(actual - expected) < 1e-6f,
			qPrintable(QString("randv(7) returned %1, but the signed hash over the "
				"positive 2^31 is %2 (a negative divisor returns %3)")
				.arg(actual).arg(expected).arg(-expected)));
	}

	void randsvExpressionUsesThePositiveNormalization()
	{
		// The expression's randsv() must reach the same normalisation as the
		// direct call, so a saved expression renders the documented value.
		ExprFront expression("randsv(100000,3)", 8);
		QVERIFY(expression.compile());
		const float value = expression.evaluate();
		const float expected = randvUnit(100000u, 3);
		QVERIFY2(std::fabs(value - expected) < 1e-6f,
			qPrintable(QString("randsv(100000,3) returned %1, but the signed hash over the "
				"positive 2^31 is %2 (a negative divisor returns %3)")
				.arg(value).arg(expected).arg(-expected)));
	}
};

} // namespace lmms

QTEST_GUILESS_MAIN(lmms::ExprSynthTimeTest)
#include "ExprSynthTest.moc"
