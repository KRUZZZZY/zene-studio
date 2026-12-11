/*
 * SlicerTPlayheadSnapshotTest.cpp - the SlicerT playhead is one coherent snapshot (cluster new-p12-252)
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * (at your option) any later version.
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

// Cluster new-p12-252: publishPlayhead() stored the playhead's current position and its slice
// start/end as three separate relaxed atomics, and pollPlayhead() loaded them separately. A GUI
// poll landing between the stores emitted a tuple mixed across two publications - a new current
// drawn against the previous slice's bounds, or the stop sentinel (-1, 0, 0) carrying the old
// slice's start/end. The fix packs the three fractions into ONE atomic word (21-22 bits each,
// the stop sentinel its own code) published with a single store and read with a single load, so
// every load returns exactly one publication whole - with no spin, lock or retry on either
// thread, however many note jobs publish at once. The packed fractions are the GUI's drawing
// coordinates: quantization is under 1e-6 of the sample, far below a pixel.
//
// The plug-in is a module, so its sources are compiled into this test binary (the
// SlicerTSliceDetectionTest shape) and the test drives the shipping publish/poll path and a real
// rendered slice note. Interleavings are made deterministic with the LMMS_TESTING hook, which
// runs inside publishPlayhead() at the publication boundary and polls - or publishes a second,
// interleaved tuple - synchronously there. No thread, sleep or clock is involved: the hook runs
// on the publishing stack, so "the timer fired mid-publish" is a plain re-entrant call. Tuple
// comparisons use a 1e-6 tolerance for the packed fractions (the stop tuple is exact).

#include <QtTest>

#include <QSignalSpy>
#include <QVariant>

#include <cmath>
#include <vector>

#include "Engine.h"
#include "InstrumentTrack.h"
#include "Note.h"
#include "NotePlayHandle.h"
#include "SampleBuffer.h"
#include "SampleFrame.h"
#include "SlicerT.h"
#include "Song.h"

using namespace lmms;

namespace
{

constexpr int FrameCount = 16384;

//! The SlicerT with the playhead seams the regression drives (LMMS_TESTING only; absent from a
//! shipping build, where the plug-in module is compiled without the define).
class TestSlicerT : public SlicerT
{
public:
	using SlicerT::SlicerT;

	using SlicerT::m_playheadPublishHook;
	using SlicerT::testPollPlayhead;
	using SlicerT::testPublishPlayhead;
};

//! One emitted playhead tuple.
struct Tuple
{
	float current = 0.f;
	float start = 0.f;
	float end = 0.f;
};

Tuple emittedAt(const QSignalSpy& spy, int index)
{
	const QVariantList arguments = spy.at(index);
	return Tuple{arguments.at(0).toFloat(), arguments.at(1).toFloat(), arguments.at(2).toFloat()};
}

//! Whether \a tuple is the publication (current, start, end), within the packed fractions' step.
bool matches(const Tuple& tuple, float current, float start, float end)
{
	const float tolerance = 1e-6f;
	if (current == -1.f) { return tuple.current == -1.f && std::fabs(tuple.start - start) <= tolerance
		&& std::fabs(tuple.end - end) <= tolerance; }
	return std::fabs(tuple.current - current) <= tolerance && std::fabs(tuple.start - start) <= tolerance
		&& std::fabs(tuple.end - end) <= tolerance;
}

//! A tuple one publication produced: the stop sentinel with no bounds, or a position inside its slice.
bool coherent(const Tuple& tuple)
{
	if (tuple.current == -1.f) { return tuple.start == 0.f && tuple.end == 0.f; }
	return tuple.start >= 0.f && tuple.end > tuple.start && tuple.current >= tuple.start
		&& tuple.current <= tuple.end;
}

//! A constant-level sample, so every rendered frame is a real slice frame.
std::vector<SampleFrame> constantFrames()
{
	std::vector<SampleFrame> frames(static_cast<std::size_t>(FrameCount));
	for (int i = 0; i < FrameCount; ++i) { frames[static_cast<std::size_t>(i)] = SampleFrame(0.5f, 0.5f); }
	return frames;
}

//! A SlicerT holding the constant sample with slice points 0, 1/4, 1/2, 1, loaded the way a
//! project loads its embedded sample (the SlicerTSliceDetectionTest fixture shape).
struct Fixture
{
	Fixture()
		: track(Engine::getSong())
		, slicer(new TestSlicerT(&track))
	{
		// The track takes ownership (and deletes it with the track), so a rendered note routes
		// through this instrument exactly as a loaded plug-in module's would.
		track.setInstrumentForTest(slicer);
		QDomDocument document;
		QDomElement settings = document.createElement(QStringLiteral("slicert"));
		const SampleBuffer buffer(constantFrames(),
			static_cast<int>(Engine::audioEngine()->outputSampleRate()));
		settings.setAttribute(QStringLiteral("sampledata"), buffer.toBase64());
		settings.setAttribute(QStringLiteral("totalSlices"), 4);
		settings.setAttribute(QStringLiteral("slice_0"), 0.0);
		settings.setAttribute(QStringLiteral("slice_1"), 0.25);
		settings.setAttribute(QStringLiteral("slice_2"), 0.5);
		settings.setAttribute(QStringLiteral("slice_3"), 1.0);
		slicer->loadSettings(settings);
	}

	InstrumentTrack track;
	TestSlicerT* slicer;
};

} // namespace

class SlicerTPlayheadSnapshotTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		lmms::Engine::init(true);
		QVERIFY(Engine::audioEngine() != nullptr);
		NotePlayHandleManager::init();
	}

	void cleanupTestCase()
	{
		Engine::getSong()->clearProject();
		lmms::Engine::destroy();
	}

	//! The GUI poll landing mid-publish - after the new current is stored, before the new
	//! start/end - emits nothing, for an active-to-active change and for the stop publication.
	//! The poll after the publication completes emits exactly that publication.
	void pollInTheMiddleOfAPublishEmitsNothing()
	{
		Fixture fixture;
		QSignalSpy playheads(fixture.slicer, SIGNAL(isPlaying(float, float, float)));
		QVERIFY(playheads.isValid());

		// Seed slice A (1/4..1/2) and poll it through: the shown tuple is A.
		fixture.slicer->testPublishPlayhead(0.375f, 0.25f, 0.5f);
		fixture.slicer->testPollPlayhead();
		QCOMPARE(playheads.count(), 1);
		QVERIFY2(matches(emittedAt(playheads, 0), 0.375f, 0.25f, 0.5f), "the seed poll did not emit slice A whole");
		playheads.clear();

		int hookRuns = 0;
		int emittedDuringPublish = -1;
		fixture.slicer->m_playheadPublishHook = [&]
		{
			++hookRuns;
			fixture.slicer->testPollPlayhead();
			emittedDuringPublish = playheads.count();
		};

		// Publish slice B (1/2..1) with the poll landing between the stores. Before the fix the
		// poll read (0.75, 0.25, 0.5) - B's current against A's bounds - and emitted it.
		fixture.slicer->testPublishPlayhead(0.75f, 0.5f, 1.0f);
		fixture.slicer->m_playheadPublishHook = nullptr;
		QCOMPARE(hookRuns, 1);
		QCOMPARE(emittedDuringPublish, 0);
		QCOMPARE(playheads.count(), 0);

		// The next poll emits B whole.
		fixture.slicer->testPollPlayhead();
		QCOMPARE(playheads.count(), 1);
		const Tuple active = emittedAt(playheads, 0);
		QVERIFY2(coherent(active), "the emitted tuple is not one publication");
		QVERIFY2(matches(active, 0.75f, 0.5f, 1.0f), "the emitted tuple is not slice B whole");
		playheads.clear();

		// The stop publication, polled mid-publish: before the fix the poll read
		// (-1, 0.5, 1.0) - the sentinel carrying slice B's bounds - and emitted that.
		hookRuns = 0;
		emittedDuringPublish = -1;
		fixture.slicer->m_playheadPublishHook = [&]
		{
			++hookRuns;
			fixture.slicer->testPollPlayhead();
			emittedDuringPublish = playheads.count();
		};
		fixture.slicer->testPublishPlayhead(-1.f, 0.f, 0.f);
		fixture.slicer->m_playheadPublishHook = nullptr;
		QCOMPARE(hookRuns, 1);
		QCOMPARE(emittedDuringPublish, 0);
		QCOMPARE(playheads.count(), 0);

		fixture.slicer->testPollPlayhead();
		QCOMPARE(playheads.count(), 1);
		const Tuple stopped = emittedAt(playheads, 0);
		QVERIFY2(coherent(stopped), "the emitted stop tuple is not one publication");
		QCOMPARE(stopped.current, -1.f);
		QCOMPARE(stopped.start, 0.f);
		QCOMPARE(stopped.end, 0.f);
	}

	//! A real rendered slice note (slice 1/4..1/2): a poll landing inside its per-period publish
	//! emits nothing, and the poll after the period emits that period's whole tuple.
	void soundingSliceNotePublishesOneCoherentTuple()
	{
		Fixture fixture;
		QSignalSpy playheads(fixture.slicer, SIGNAL(isPlaying(float, float, float)));
		QVERIFY(playheads.isValid());

		int hookRuns = 0;
		int emittedDuringPublish = -1;
		fixture.slicer->m_playheadPublishHook = [&]
		{
			++hookRuns;
			fixture.slicer->testPollPlayhead();
			emittedDuringPublish = playheads.count();
		};

		const int key = fixture.track.baseNote() + 2; // slice index 1: 1/4..1/2 of the sample
		const Note note(TimePos(1), TimePos(0), key);
		const f_cnt_t frames = Engine::audioEngine()->framesPerPeriod();
		auto* const handle = NotePlayHandleManager::acquire(&fixture.track, 0, frames * 4000, note);
		QVERIFY(handle != nullptr);
		std::vector<SampleFrame> buffer(static_cast<std::size_t>(frames));
		handle->play(std::span<SampleFrame>{buffer});
		fixture.slicer->m_playheadPublishHook = nullptr;

		QCOMPARE(hookRuns, 1); // one period rendered, one publication
		QCOMPARE(emittedDuringPublish, 0);
		QCOMPARE(playheads.count(), 0);

		fixture.slicer->testPollPlayhead();
		QCOMPARE(playheads.count(), 1);
		const Tuple tuple = emittedAt(playheads, 0);
		QVERIFY2(coherent(tuple), "the rendered note's tuple is not one publication");
		QVERIFY2(std::fabs(tuple.start - 0.25f) <= 1e-6f && std::fabs(tuple.end - 0.5f) <= 1e-6f,
			"the rendered note's tuple does not carry its slice's bounds");
		QVERIFY(tuple.current >= 0.24f && tuple.current <= 0.51f);

		NotePlayHandleManager::release(handle);
	}

	//! A second publisher interleaved at the first publisher's publication boundary (two note
	//! jobs of this instrument publishing at once, made deterministic on one stack): the nested
	//! publication is emitted whole, the outer publication then lands whole, and no emission is
	//! ever a mix of the two. Against the round-1 compare-exchange design the nested publish
	//! spun forever waiting for the outer publisher that was waiting on the hook - the realtime
	//! defect this case exists to exclude.
	void interleavedSecondPublisherCannotMixTheTuple()
	{
		Fixture fixture;
		QSignalSpy playheads(fixture.slicer, SIGNAL(isPlaying(float, float, float)));
		QVERIFY(playheads.isValid());

		fixture.slicer->testPublishPlayhead(0.375f, 0.25f, 0.5f);
		fixture.slicer->testPollPlayhead();
		QCOMPARE(playheads.count(), 1);
		playheads.clear();

		int hookRuns = 0;
		bool insideHook = false;
		int emittedByNestedPoll = -1;
		fixture.slicer->m_playheadPublishHook = [&]
		{
			++hookRuns;
			if (insideHook) { return; }
			insideHook = true;
			fixture.slicer->testPublishPlayhead(0.625f, 0.5f, 0.75f);
			fixture.slicer->testPollPlayhead();
			emittedByNestedPoll = playheads.count();
			insideHook = false;
		};

		fixture.slicer->testPublishPlayhead(0.75f, 0.5f, 1.0f);
		fixture.slicer->m_playheadPublishHook = nullptr;

		QVERIFY2(hookRuns >= 1, "the publication hook never ran, so the interleaving was not exercised");
		QCOMPARE(emittedByNestedPoll, 1);
		QCOMPARE(playheads.count(), 1);
		const Tuple nested = emittedAt(playheads, 0);
		QVERIFY2(coherent(nested), "the nested publication was not emitted whole");
		QVERIFY2(matches(nested, 0.625f, 0.5f, 0.75f), "the nested emission is not its own tuple");

		fixture.slicer->testPollPlayhead();
		QCOMPARE(playheads.count(), 2);
		const Tuple outer = emittedAt(playheads, 1);
		QVERIFY2(coherent(outer), "the outer publication was not emitted whole");
		QVERIFY2(matches(outer, 0.75f, 0.5f, 1.0f), "the outer emission mixes the two publications");
	}
};

QTEST_MAIN(SlicerTPlayheadSnapshotTest)
#include "SlicerTPlayheadSnapshotTest.moc"
