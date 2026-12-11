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
// slice's start/end. The fix publishes the three values under a version counter (even = stable,
// odd = publishing, claimed by compare-exchange so notes rendering on several engine threads
// cannot interleave their stores) and accepts a tuple only when the version is even and unchanged
// across the three loads; a poll that catches a publication in flight emits nothing and the next
// timer tick retries.
//
// The plug-in is a module, so its sources are compiled into this test binary (the
// SlicerTSliceDetectionTest shape) and the test drives the shipping publish/poll path and a real
// rendered slice note. The interleaving is made deterministic with the LMMS_TESTING hook, which
// runs inside publishPlayhead() between the current store and the start store - exactly where the
// GUI timer used to land - and polls synchronously there. No thread, sleep or clock is involved:
// the hook runs on the publishing stack, so "the timer fired mid-publish" is a plain re-entrant
// call. All tuples use exact binary fractions, so a coherent tuple compares bit-for-bit.

#include <QtTest>

#include <QSignalSpy>
#include <QVariant>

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
		QCOMPARE(emittedAt(playheads, 0).current, 0.375f);
		QCOMPARE(emittedAt(playheads, 0).start, 0.25f);
		QCOMPARE(emittedAt(playheads, 0).end, 0.5f);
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
		QCOMPARE(active.current, 0.75f);
		QCOMPARE(active.start, 0.5f);
		QCOMPARE(active.end, 1.0f);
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
		QCOMPARE(tuple.start, 0.25f);
		QCOMPARE(tuple.end, 0.5f);
		QVERIFY(tuple.current >= 0.25f && tuple.current <= 0.5f);

		NotePlayHandleManager::release(handle);
	}
};

QTEST_MAIN(SlicerTPlayheadSnapshotTest)
#include "SlicerTPlayheadSnapshotTest.moc"
