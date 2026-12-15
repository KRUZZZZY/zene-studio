/*
 * AutomationPreFirstValueTestParts2.h - round-3 nested-splice and wrapped
 *                                   pre-first regressions (cluster 4483-port)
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

// Cluster 4483-port round 3: the two review findings on top of the global and
// Pattern Store ramp port. Included after Parts1.h in AutomationPreFirstValueTest.cpp.

#include <algorithm>

//! The nested pattern curve: Linear 0 -> 1 over the first 160 ticks, held after.
namespace nestedramp
{
inline double curveAtPatternTick(double tick)
{
	const double t = std::min(1.0, std::max(0.0, tick / 160.0));
	return t;
}
} // namespace nestedramp

//! Cluster 4483 (port, round 3): during a song loop wrap inside a block, a
//! song-nested PatternClip's target must follow the DESTINATION pattern curve
//! from the wrap frame on. The block build publishes the pre-wrap curve; the
//! per-tick nested PatternStore read used to drop the jump's splice request
//! (`TrackContainer::collectAutomatedValues`), so the ramp held the pre-wrap
//! value for the rest of the block.
void AutomationPreFirstValueTest::aSongNestedPatternClipFollowsALoopWrapAtSamplePrecision()
{
	using namespace rampjump;
	using nestedramp::curveAtPatternTick;
	Song* song = Engine::getSong();
	TransportGuard guard(song, kFastTempo, true);
	FloatModel model{0.0f, 0.0f, 1.0f, 0.001f};
	PatternTrack patternTrack(song);
	const int patternIndex = patternTrack.patternNumber().value_or(-1);
	QVERIFY2(patternIndex >= 0, "the fixture's PatternTrack has no pattern number");
	AutomationTrack patternAutomation(Engine::patternStore());
	patternAutomation.createClipsForPattern(patternIndex);
	AutomationClip* clip = dynamic_cast<AutomationClip*>(patternAutomation.getClip(patternIndex));
	QVERIFY(clip != nullptr);
	clip->setProgressionType(AutomationClip::ProgressionType::Linear);
	clip->setRampSetting(AutomationClip::RampSetting::On);
	clip->addObject(&model);
	clip->putValue(TimePos(0), 0.0f, false, true);
	clip->putValue(TimePos(160), 1.0f, false, true);
	QVERIFY2(clip->sampleAccurate(), "the pattern clip is not sample-accurate, so no ramp is owed");

	const tick_t patternTicks = static_cast<tick_t>(Engine::patternStore()->lengthOfPattern(patternIndex))
		* TimePos::ticksPerBar();
	auto* occurrence = dynamic_cast<PatternClip*>(patternTrack.createClip(TimePos(0)));
	QVERIFY(occurrence != nullptr);
	QVERIFY2(3 * patternTicks > kStartTick, "the occurrence must cover the pre-wrap and destination ticks");
	occurrence->changeLength(TimePos(3 * patternTicks));

	song->stop();
	song->playSong();
	song->getTimeline().setTicks(kStartTick);
	Period period;
	QVERIFY2(readGeometry(&period).isEmpty(), "the jump-test geometry does not fit this build");
	AutomatableModel::incrementPeriodCounter();
	song->processNextBuffer();
	const AutomationRamp* ramp = model.automationRamp();
	QVERIFY2(ramp != nullptr, "no ramp was published for the nested pattern clip");
	QVERIFY2(song->getPlayPos().getTicks() >= kLoopBegin
		&& song->getPlayPos().getTicks() < kLoopBegin + 10,
		qPrintable(QStringLiteral("the play position after the period is tick %1: no loop wrap happened")
			.arg(song->getPlayPos().getTicks())));

	const QString before = firstMismatch(*ramp, 0, period.wrap, kCurveTolerance,
		QStringLiteral("before the wrap (nested pattern curve)"), [&](f_cnt_t f) {
			const double patTick = std::fmod(kStartTick + f / period.framesPerTick,
				static_cast<double>(patternTicks));
			return curveAtPatternTick(patTick);
		});
	QVERIFY2(before.isEmpty(), qPrintable(before));
	const QString after = firstMismatch(*ramp, period.wrap, period.frames, kCurveTolerance,
		QStringLiteral("after the wrap (destination nested pattern curve)"), [&](f_cnt_t f) {
			const double patTick = std::fmod(kLoopBegin + (f - period.wrap) / period.framesPerTick,
				static_cast<double>(patternTicks));
			return curveAtPatternTick(patTick);
		});
	QVERIFY2(after.isEmpty(), qPrintable(after));
}

//! Cluster 4483 (port, round 3): a pattern block that starts late in the
//! pattern and wraps into the pre-first region (first node at tick 50, tick 0
//! has no node) must hold EACH target's own authored initial value after the
//! wrap. The old block-level firstNodeFrame only described the unwrapped
//! prefix, was zero for a block starting past tick 50, and therefore shared the
//! first target's pre-first value across the wrapped knots.
void AutomationPreFirstValueTest::aPatternWrapKeepsEachTargetsOwnPreFirstValue()
{
	Song* song = Engine::getSong();
	TempoRestore tempoGuard(song, 900);
	constexpr float otherInit = 0.35f;
	FloatModel first{kParamInit, 0.0f, 1.0f, 0.001f};
	FloatModel second{otherInit, 0.0f, 1.0f, 0.001f};
	PatternTrack patternTrack(song);
	const int patternIndex = patternTrack.patternNumber().value_or(-1);
	QVERIFY2(patternIndex >= 0, "the fixture's PatternTrack has no pattern number");
	AutomationTrack patternAutomation(Engine::patternStore());
	patternAutomation.createClipsForPattern(patternIndex);
	AutomationClip* clip = dynamic_cast<AutomationClip*>(patternAutomation.getClip(patternIndex));
	QVERIFY(clip != nullptr);
	clip->setProgressionType(AutomationClip::ProgressionType::Linear);
	clip->setRampSetting(AutomationClip::RampSetting::On);
	clip->addObject(&first);
	QVERIFY(clip->addObject(&second));
	clip->removeNode(TimePos(0));
	clip->putValue(TimePos(50), kCurveStart, false, true);
	clip->putValue(TimePos(150), kCurveEnd, false, true);
	QVERIFY2(clip->hasAutomation() && clip->getTimeMap().constBegin().key() == 50,
		"the fixture must have its first node after tick zero");

	const tick_t patternTicks = static_cast<tick_t>(Engine::patternStore()->lengthOfPattern(patternIndex))
		* TimePos::ticksPerBar();
	const f_cnt_t frames = Engine::audioEngine()->framesPerPeriod();
	const double framesPerTick = static_cast<double>(Engine::framesPerTick());
	const tick_t relStart = patternTicks - 2;
	const f_cnt_t wrap = static_cast<f_cnt_t>(std::ceil(2.0 * framesPerTick));
	QVERIFY2(framesPerTick > 2.0 && wrap > 0 && wrap < frames,
		"the fixture geometry does not put the pattern wrap inside one period");
	QVERIFY2(static_cast<double>(frames - wrap) / framesPerTick < 50.0,
		"the wrapped tail must stay in the pre-first region");

	Engine::patternStore()->setCurrentPattern(patternIndex);
	song->playPattern();
	AutomatableModel::incrementPeriodCounter();
	song->buildAutomationRamps(TrackContainer::TrackList{&patternTrack}, TimePos(relStart), frames, 0);
	const AutomationRamp* firstRamp = first.automationRamp();
	const AutomationRamp* secondRamp = second.automationRamp();
	QVERIFY2(firstRamp != nullptr, "no ramp was published to the first target");
	QVERIFY2(secondRamp != nullptr, "no ramp was published to the second target");
	for (f_cnt_t f = 0; f < wrap; ++f)
	{
		QVERIFY2(std::fabs(static_cast<double>(firstRamp->valueAt(f)) - kCurveEnd) <= 1.0e-3,
			qPrintable(QStringLiteral("first target before wrap frame %1 reads %2, expected %3")
				.arg(f).arg(firstRamp->valueAt(f), 0, 'g', 6).arg(kCurveEnd, 0, 'g', 6)));
		QVERIFY2(std::fabs(static_cast<double>(secondRamp->valueAt(f)) - kCurveEnd) <= 1.0e-3,
			qPrintable(QStringLiteral("second target before wrap frame %1 reads %2, expected %3")
				.arg(f).arg(secondRamp->valueAt(f), 0, 'g', 6).arg(kCurveEnd, 0, 'g', 6)));
	}
	for (f_cnt_t f = wrap; f < frames; ++f)
	{
		QVERIFY2(std::fabs(static_cast<double>(firstRamp->valueAt(f)) - kParamInit) <= 1.0e-3,
			qPrintable(QStringLiteral("first target after wrap frame %1 reads %2, expected its own %3")
				.arg(f).arg(firstRamp->valueAt(f), 0, 'g', 6).arg(kParamInit, 0, 'g', 6)));
		QVERIFY2(std::fabs(static_cast<double>(secondRamp->valueAt(f)) - otherInit) <= 1.0e-3,
			qPrintable(QStringLiteral("second target after wrap frame %1 reads %2, expected its own %3")
				.arg(f).arg(secondRamp->valueAt(f), 0, 'g', 6).arg(otherInit, 0, 'g', 6)));
	}
	song->stop();
}
