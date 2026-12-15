/*
 * AutomationRampSeekTest.cpp - a seek inside an audio period and the sample-accurate
 *                              automation ramps (new-p11-66)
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
 * Free Software Foundation, Inc., 51 Franklin Street,
 * Fifth Floor, Boston, MA 02110-1301 USA.
 *
 */

// A SEEK (Timeline::setTicks, which the GUI can call at any moment) while Song::processNextBuffer()
// renders a period, and the AutomationRamps the song published for that period at its start.
// The contract this file pins, rendered through the real processNextBuffer() with the
// LMMS_TESTING tick-stretch probe making the seek at a known frame:
//
//   * a seek made during a stretch takes effect at the NEXT stretch's first frame, a tick start
//     with frame offset 0, AT the seek destination itself (no extra tick is transferred);
//   * from that frame on a target of a clip covering the destination follows the clip's curve
//     from the destination, the frames before it are untouched;
//   * a seek made during the LAST stretch does not touch this block: every frame keeps the
//     block-start curve, the play position after the period is the destination with frame
//     offset 0, and the NEXT block's ramp follows the curve from the destination at frame 0;
//   * a target that had NO ramp at the block start gets a ramp from the jump frame on, and the
//     frames before the jump are exactly what the model's ordinary value-buffer path produces;
//   * the jump path allocates nothing (AllocationProbe.h).
//
// Everything is deterministic: the transport is driven period by period, no timing is used.

#include <QtTest>

#include <cmath>
#include <cstdint>

#include "AllocationProbe.h"
#include "AudioDevice.h"
#include "AudioEngine.h"
#include "AutomationRampJumpSupport.h"

using namespace lmms;
using namespace lmms::rampjump;

namespace
{

constexpr int kClipStart = 300;               // ticks: the clip of the seek-into-a-clip case
constexpr int kSeekTick = 400;                // inside that clip
constexpr int kLateSeekTick = 800;            // inside the clip that starts at 0
constexpr double kSeekTolerance = 1e-5;       // stored units; 0.01 tick
constexpr int kWarmUpPeriods = 2;
constexpr int kMeasuredPeriods = 16;
constexpr int kAllocationSeekTick = 250;      // where the allocation case's seek lands

//! The first frame of the stretch with index @a index, for a block that starts at frame offset 0.
f_cnt_t stretchStart(int index, double framesPerTick)
{
	return static_cast<f_cnt_t>(std::ceil(static_cast<double>(index) * framesPerTick));
}

//! The first frame of the last stretch: the first one whose start is within a tick of the period's end.
f_cnt_t lastStretchStart(const Period& period)
{
	f_cnt_t start = 0;
	for (int index = 1; static_cast<double>(start) + period.framesPerTick <= static_cast<double>(period.frames); ++index)
	{
		start = stretchStart(index, period.framesPerTick);
	}
	return start;
}

//! The ramp frames in [from, to) follow the clip's curve from @a tailTick on, @a from being its first frame.
QString rampFollows(const AutomationRamp* ramp, const Period& period, f_cnt_t from, f_cnt_t to,
	tick_t tailTick, int clipStart, const QString& what)
{
	if (ramp == nullptr) { return QStringLiteral("%1: the target has no ramp for the block").arg(what); }
	return firstMismatch(*ramp, from, to, kSeekTolerance, what, [&](f_cnt_t f) {
		return curveAt(tailTick + (f - from) / period.framesPerTick, clipStart);
	});
}

//! The value buffer frames in [from, to) follow the clip's curve from @a tailTick on.
QString bufferFollows(const ValueBuffer* buffer, const Period& period, f_cnt_t from, f_cnt_t to,
	tick_t tailTick, int clipStart, const QString& what)
{
	if (buffer == nullptr) { return QStringLiteral("%1: the target has no per-sample buffer").arg(what); }
	return bufferMismatch(*buffer, from, to, kSeekTolerance, what, [&](f_cnt_t f) {
		return curveAt(tailTick + (f - from) / period.framesPerTick, clipStart);
	});
}

//! The frames of @a rig's value buffer before @a jump are the ones the twin @a ordinary (a clip that
//! never publishes a ramp) produces: its own buffer, or its one value when it has no buffer.
QString bufferBeforeIsOrdinary(Rig& rig, Rig& ordinary, f_cnt_t jump)
{
	const ValueBuffer* got = rig.model.valueBuffer();
	if (got == nullptr) { return QStringLiteral("before the jump: the target has no per-sample buffer"); }
	const ValueBuffer* twin = ordinary.model.valueBuffer();
	const double single = static_cast<double>(ordinary.model.value());
	return bufferMismatch(*got, 0, jump, kExactTolerance,
		QStringLiteral("before the jump (the ordinary path, twin buffer %1)").arg(twin != nullptr ? QStringLiteral("present") : QStringLiteral("absent")),
		[&](f_cnt_t f) { return twin != nullptr ? static_cast<double>(twin->value(f)) : single; });
}

//! Case 1's checks, after the block rendered: the seek was made after stretch 0, the twin never
//! got a ramp, and the target follows the destination from the jump frame on.
QString noRampSeekChecks(Rig& rig, Rig& twin, const Period& period, f_cnt_t jump)
{
	if (g_seekProbe.firedAt != 0) { return QStringLiteral("the seek was not made after the block's first stretch"); }
	if (twin.model.automationRamp() != nullptr) { return QStringLiteral("the twin with ramps off was published a ramp"); }
	QString bad = rampFollows(rig.model.automationRamp(), period, jump, period.frames, kSeekTick, kClipStart,
		QStringLiteral("ramp from the jump (destination curve)"));
	if (!bad.isEmpty()) { return bad; }
	bad = bufferFollows(rig.model.valueBuffer(), period, jump, period.frames, kSeekTick, kClipStart,
		QStringLiteral("buffer from the jump (destination curve)"));
	if (!bad.isEmpty()) { return bad; }
	return bufferBeforeIsOrdinary(rig, twin, jump);
}

//! Case 2's checks: the block-start curve before the jump, the destination curve from it.
QString insideBlockChecks(const AutomationRamp* ramp, const Period& period, f_cnt_t jump)
{
	if (g_seekProbe.firedAt != stretchStart(1, period.framesPerTick))
	{
		return QStringLiteral("the seek was made after the stretch at frame %1, not the one at frame %2")
			.arg(g_seekProbe.firedAt).arg(stretchStart(1, period.framesPerTick));
	}
	if (ramp == nullptr) { return QStringLiteral("the target has no ramp for the block"); }
	const QString before = firstMismatch(*ramp, 0, jump, kSeekTolerance,
		QStringLiteral("before the jump (block start curve)"), [&](f_cnt_t f) {
			return curveAt(kStartTick + f / period.framesPerTick, 0);
		});
	if (!before.isEmpty()) { return before; }
	return rampFollows(ramp, period, jump, period.frames, kLateSeekTick, 0,
		QStringLiteral("from the jump (destination curve)"));
}

//! Case 3: the probe made its one seek, in the last stretch.
QString lastStretchSeekMade(const Period& period)
{
	const f_cnt_t expected = lastStretchStart(period);
	if (g_seekProbe.hits == 1 && g_seekProbe.firedAt == expected) { return QString(); }
	return QStringLiteral("the probe hit %1 time(s), first stretch at frame %2: not once at the last stretch (frame %3)")
		.arg(g_seekProbe.hits).arg(g_seekProbe.firedAt).arg(expected);
}

//! Case 3: the seek in the last stretch left this block's ramp exactly as built at its start.
QString blockRampUntouched(const Rig& rig, const Period& period)
{
	const AutomationRamp* ramp = rig.model.automationRamp();
	if (ramp == nullptr) { return QStringLiteral("the target has no ramp for the block"); }
	AutomationRamp expected;
	rig.clip->writeBlockRamp(expected, TimePos(kStartTick), period.frames, period.framesPerTick, 0);
	if (expected.knotCount() <= 1) { return QStringLiteral("the reference ramp has no curve to compare with"); }
	return firstMismatch(*ramp, 0, period.frames, kExactTolerance,
		QStringLiteral("the block with a seek in its last stretch"), [&](f_cnt_t f) {
			return static_cast<double>(expected.valueAt(f));
		});
}

//! Case 3: after the period the transport sits on the destination with no frame offset.
QString transportAtDestination(Song* song)
{
	const tick_t ticks = song->getPlayPos().getTicks();
	const float offset = song->getTimeline().frameOffset();
	if (ticks == kLateSeekTick && offset == 0.0f) { return QString(); }
	return QStringLiteral("after the period the play position is tick %1 with frame offset %2, expected tick %3 and 0")
		.arg(ticks).arg(offset).arg(kLateSeekTick);
}

//! Case 3: ONE more period, rendered without any seek, starts at the destination at frame 0.
QString nextBlockFollowsDestination(Song* song, const Rig& rig, const Period& period)
{
	AutomatableModel::incrementPeriodCounter();
	song->processNextBuffer();
	return rampFollows(rig.model.automationRamp(), period, 0, period.frames, kLateSeekTick, 0,
		QStringLiteral("the next block (destination curve from frame 0)"));
}

//! What the allocation case's probe does, and saw.
struct AllocationProbeState
{
	double startAbove = 0.0;   // the seek is made after the first stretch that starts above this frame
	bool seekMade = false;     // in the period being rendered
	int seeks = 0;             // over all periods
	tick_t tickBeforeSeek = 0; // the play position when the seek was made: the wrap has happened if it is in the loop's start
};

AllocationProbeState g_allocationProbe;

//! The seek of one period, made like the GUI would: that call is not the audio thread's, so its own
//! allocations (a signal, say) are not counted.
void allocationProbe(Song* song, f_cnt_t stretchStartFrame)
{
	AllocationProbeState& state = g_allocationProbe;
	if (static_cast<double>(stretchStartFrame) <= state.startAbove || state.seekMade) { return; }
	state.seekMade = true;
	++state.seeks;
	state.tickBeforeSeek = song->getPlayPos().getTicks();
	const bool counting = lmms::test::tlCountAllocations;
	lmms::test::tlCountAllocations = false;
	song->getTimeline().setTicks(kAllocationSeekTick);
	lmms::test::tlCountAllocations = counting;
}

//! Installs the allocation case's probe, and clears it again on every exit path.
class AllocationProbeGuard
{
public:
	explicit AllocationProbeGuard(double startAbove)
	{
		g_allocationProbe = AllocationProbeState{};
		g_allocationProbe.startAbove = startAbove;
		Song::setTickStretchProbeForTest(&allocationProbe);
	}

	~AllocationProbeGuard()
	{
		Song::setTickStretchProbeForTest(nullptr);
		lmms::test::tlCountAllocations = false;
	}

	AllocationProbeGuard(const AllocationProbeGuard&) = delete;
	AllocationProbeGuard& operator=(const AllocationProbeGuard&) = delete;
};

//! One period that wraps (the loop end is a tick after the start) and is seeked inside; only the
//! calls an audio block makes are inside the counted window, and only when @a count is set.
void renderJumpPeriod(Song* song, Rig& rig, bool count)
{
	song->stop();
	song->playSong();
	song->getTimeline().setTicks(kStartTick);
	g_allocationProbe.seekMade = false;
	lmms::test::tlCountAllocations = count;
	AutomatableModel::incrementPeriodCounter();
	song->processNextBuffer();
	(void)rig.model.valueBuffer();
	lmms::test::tlCountAllocations = false;
}

//! What the period just rendered must show for the measurement to mean something: a ramp was
//! published, the wrap happened before the seek, and the seek happened and moved the play head.
QString jumpPeriodProblems(Song* song, const Rig& rig, int periodIndex)
{
	const tick_t endTick = song->getPlayPos().getTicks();
	QString problem;
	if (rig.model.automationRamp() == nullptr) { problem = QStringLiteral("published no ramp"); }
	else if (!g_allocationProbe.seekMade) { problem = QStringLiteral("saw no seek"); }
	else if (g_allocationProbe.tickBeforeSeek < kLoopBegin || g_allocationProbe.tickBeforeSeek > kLoopBegin + 3)
	{
		problem = QStringLiteral("did not wrap before the seek (tick %1)").arg(g_allocationProbe.tickBeforeSeek);
	}
	else if (endTick < kAllocationSeekTick || endTick > kAllocationSeekTick + 3)
	{
		problem = QStringLiteral("ended on tick %1, not just after the seek destination %2").arg(endTick).arg(kAllocationSeekTick);
	}
	return problem.isEmpty() ? problem : QStringLiteral("measured period %1 %2").arg(periodIndex).arg(problem);
}

//! Warm-up periods, then the measured ones. Returns the first problem with a period (an empty
//! string when every one wrapped, seeked and published a ramp); the counts go to @a allocations and @a frees.
QString measureJumpPeriods(Song* song, Rig& rig, double startAbove, std::uint64_t* allocations, std::uint64_t* frees)
{
	const AllocationProbeGuard probe(startAbove);
	for (int warmUp = 0; warmUp < kWarmUpPeriods; ++warmUp) { renderJumpPeriod(song, rig, false); }
	lmms::test::resetAllocationCount();
	QString first;
	for (int index = 0; index < kMeasuredPeriods; ++index)
	{
		renderJumpPeriod(song, rig, true);
		const QString problem = jumpPeriodProblems(song, rig, index);
		if (first.isEmpty()) { first = problem; }
	}
	*allocations = lmms::test::tlAllocationCount;
	*frees = lmms::test::tlFreeCount;
	return first;
}

} // namespace


class AutomationRampSeekTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		// The tests drive the periods themselves; a real device would advance on its own.
		Engine::audioEngine()->audioDev()->stopProcessing();
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	//! The clip starts at tick 300, so its target has NO ramp when the block starts at tick 10. A
	//! seek to tick 400 after the first stretch lands at the second stretch's first frame C: from
	//! there the target follows the clip from tick 400; the frames before C are what the ordinary
	//! path (the twin whose clip never publishes a ramp) produces.
	void aSeekIntoAClipWithoutARampFollowsItFromTheNextStretch()
	{
		Song* song = Engine::getSong();
		TransportGuard guard(song, kFastTempo, false);
		Rig rig(song, kClipStart, AutomationClip::RampSetting::On);
		Rig twin(song, kClipStart, AutomationClip::RampSetting::Off);
		rig.model.setValue(0.9f);
		twin.model.setValue(0.9f);
		Period period;
		const QString geometry = readGeometry(&period);
		QVERIFY2(geometry.isEmpty(), qPrintable(geometry));
		const QString why = renderWithSeek(song, rig, 10, -1.0, kSeekTick);
		QVERIFY2(why.isEmpty(), qPrintable(why));

		const QString bad = noRampSeekChecks(rig, twin, period, stretchStart(1, period.framesPerTick));
		QVERIFY2(bad.isEmpty(), qPrintable(bad));
	}

	//! The block starts on tick 499 inside the clip (a ramp is published at its start). The seek to
	//! tick 800 is made after the stretch that starts at frame 62 and takes effect at the next
	//! stretch's first frame (123), at tick 800 itself.
	void aSeekInsideABlockFollowsTheDestinationFromTheNextStretch()
	{
		Song* song = Engine::getSong();
		TransportGuard guard(song, kFastTempo, false);
		Rig rig(song, 0);
		Period period;
		const QString geometry = readGeometry(&period);
		QVERIFY2(geometry.isEmpty(), qPrintable(geometry));
		const f_cnt_t seekStretch = stretchStart(1, period.framesPerTick);
		const QString why = renderWithSeek(song, rig, kStartTick, static_cast<double>(seekStretch) - 1.0, kLateSeekTick);
		QVERIFY2(why.isEmpty(), qPrintable(why));

		const QString bad = insideBlockChecks(rig.model.automationRamp(), period, stretchStart(2, period.framesPerTick));
		QVERIFY2(bad.isEmpty(), qPrintable(bad));
	}

	//! A seek made during the LAST stretch has no stretch left to land on: this block keeps the
	//! curve it was built with, the transport sits on the destination at frame offset 0 after the
	//! period, and the next block starts on the destination's curve at its frame 0.
	void aSeekDuringTheLastStretchStartsTheNextBlockAtTheDestination()
	{
		Song* song = Engine::getSong();
		TransportGuard guard(song, kFastTempo, false);
		Rig rig(song, 0);
		Period period;
		const QString geometry = readGeometry(&period);
		QVERIFY2(geometry.isEmpty(), qPrintable(geometry));
		const double startAbove = static_cast<double>(period.frames) - period.framesPerTick;
		const QString why = renderWithSeek(song, rig, kStartTick, startAbove, kLateSeekTick);
		QVERIFY2(why.isEmpty(), qPrintable(why));

		const QString made = lastStretchSeekMade(period);
		QVERIFY2(made.isEmpty(), qPrintable(made));
		const QString untouched = blockRampUntouched(rig, period);
		QVERIFY2(untouched.isEmpty(), qPrintable(untouched));
		const QString transport = transportAtDestination(song);
		QVERIFY2(transport.isEmpty(), qPrintable(transport));
		const QString next = nextBlockFollowsDestination(song, rig, period);
		QVERIFY2(next.isEmpty(), qPrintable(next));
	}

	//! Workspace rule 4 on the jump path: every measured period wraps at the loop end and is
	//! seeked inside, and the ramp publication, the rebuilds and the per-sample fill allocate nothing.
	void theJumpPathAllocatesNothing()
	{
		Song* song = Engine::getSong();
		TransportGuard guard(song, kFastTempo, true);
		Rig rig(song, 0);
		Period period;
		const QString geometry = readGeometry(&period);
		QVERIFY2(geometry.isEmpty(), qPrintable(geometry));
		// The seek is made after the third stretch, the one that starts after the wrap.
		const double startAbove = static_cast<double>(stretchStart(2, period.framesPerTick)) - 1.0;

		std::uint64_t allocations = 0;
		std::uint64_t frees = 0;
		const QString problem = measureJumpPeriods(song, rig, startAbove, &allocations, &frees);
		QVERIFY2(problem.isEmpty(), qPrintable(problem));
		QVERIFY2(g_allocationProbe.seeks == kWarmUpPeriods + kMeasuredPeriods,
			qPrintable(QStringLiteral("%1 seeks over %2 periods").arg(g_allocationProbe.seeks).arg(kWarmUpPeriods + kMeasuredPeriods)));
		qInfo().noquote() << QStringLiteral("jump-path allocations=%1 frees=%2 over %3 periods, each with a wrap and a seek")
			.arg(allocations).arg(frees).arg(kMeasuredPeriods);
		QVERIFY2(allocations == 0,
			qPrintable(QStringLiteral("%1 allocation(s) and %2 free(s) over %3 periods with a wrap and a seek")
				.arg(allocations).arg(frees).arg(kMeasuredPeriods)));
	}
};

QTEST_GUILESS_MAIN(AutomationRampSeekTest)
#include "AutomationRampSeekTest.moc"
