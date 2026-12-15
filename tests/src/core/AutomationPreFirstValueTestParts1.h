/*
 * AutomationPreFirstValueTestParts1.h - the pre-first-point contract of an
 *                                   automation clip (Q050-037)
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

// Cluster 4483-port: complete fixture method definitions for the global
// automation track and Pattern Store ramp slots, included once after the
// fixture declaration in AutomationPreFirstValueTest.cpp. The split keeps
// that file under the 500-code-line file-length ratchet (Gate 7), as the
// other *TestParts1.h fixtures in this directory do.

//! Cluster 4483 (port): the ramp publish must traverse the same containers the
//! per-tick read resolves (`Song::fillAutomatedValues`: the hidden global
//! automation track FIRST, then the song's tracks, so a song clip
//! overwrites a global one on the same model). A clip on the global track
//! asked for sample precision and the per-tick pass applied it, but
//! `buildAutomationRamps(song->tracks(), ...)` never saw that track - it
//! is not in `tracks()` - so no per-sample ramp was ever published.
void AutomationPreFirstValueTest::aGlobalAutomationClipPublishesASampleAccurateRamp()
{
	Song* song = Engine::getSong();
	song->stop();
	const f_cnt_t frames = Engine::audioEngine()->framesPerPeriod();
	FloatModel model{kParamInit, 0.0f, 1.0f, 0.001f};
	AutomationClip globalClip(song->globalAutomationTrack());
	globalClip.setProgressionType(AutomationClip::ProgressionType::Linear);
	globalClip.movePosition(0);
	globalClip.addObject(&model);
	globalClip.putValue(TimePos(0), 0.25f, false, true);
	globalClip.putValue(TimePos(200), 0.75f, false, true);
	QVERIFY2(globalClip.sampleAccurate(), "the global clip is not sample-accurate, so no ramp is owed");
	QCOMPARE(song->automatedValuesAt(TimePos(0)).value(&model), 0.25f);

	AutomatableModel::incrementPeriodCounter();
	song->buildAutomationRamps(song->tracks(), TimePos(0), frames, 0);
	const AutomationRamp* ramp = model.automationRamp();
	QVERIFY2(ramp != nullptr,
		"no ramp was published for a sample-accurate clip on the global automation "
		"track, although automatedValuesAt resolves it: buildAutomationRamps scanned "
		"only the playback track list, which the global track is not in");
	QCOMPARE(ramp->valueAt(0), 0.25f);

	// Precedence parity with the per-tick read: the song's own clip is
	// gathered after (and overwrites) the global one on the same model.
	AutomationTrack localTrack(song);
	AutomationClip* localClip = new AutomationClip(&localTrack);
	localClip->setProgressionType(AutomationClip::ProgressionType::Linear);
	localClip->movePosition(0);
	localClip->addObject(&model);
	localClip->putValue(TimePos(0), 0.75f, false, true);
	localClip->putValue(TimePos(200), 0.75f, false, true);
	QCOMPARE(song->automatedValuesAt(TimePos(0)).value(&model), 0.75f);

	AutomatableModel::incrementPeriodCounter();
	song->buildAutomationRamps(song->tracks(), TimePos(0), frames, 0);
	ramp = model.automationRamp();
	QVERIFY2(ramp != nullptr, "no ramp after the local clip was added");
	QCOMPARE(ramp->valueAt(0), 0.75f);
}
//! Cluster 4483 (port), jump sibling of the global half: a loop wrap inside a
//! block holds every published ramp target at the wrap frame, and the per-tick
//! read then splices the destination curve in. The global track used to be
//! excluded from that splice because the block build never walked it; now that
//! it does, a global target must follow the loop start from the wrap on, not
//! hold its pre-wrap value for the rest of the block.
void AutomationPreFirstValueTest::aGlobalClipFollowsALoopWrapAtSamplePrecision()
{
	using namespace rampjump;
	Song* song = Engine::getSong();
	TransportGuard guard(song, kFastTempo, true);
	FloatModel model{0.0f, 0.0f, 1.0f, 0.001f};
	AutomationClip globalClip(song->globalAutomationTrack());
	globalClip.setProgressionType(AutomationClip::ProgressionType::Linear);
	globalClip.setRampSetting(AutomationClip::RampSetting::On);
	globalClip.movePosition(0);
	globalClip.addObject(&model);
	globalClip.putValue(TimePos(0), 0.0f, false, true);
	globalClip.putValue(TimePos(kCurveTicks), 1.0f, false, true);

	song->stop();
	song->playSong();
	song->getTimeline().setTicks(kStartTick);
	Period period;
	QVERIFY2(readGeometry(&period).isEmpty(), "the jump-test geometry does not fit this build");
	AutomatableModel::incrementPeriodCounter();
	song->processNextBuffer();
	const AutomationRamp* ramp = model.automationRamp();
	QVERIFY2(ramp != nullptr, "no ramp was published for the global clip");
	QVERIFY2(song->getPlayPos().getTicks() >= kLoopBegin
		&& song->getPlayPos().getTicks() < kLoopBegin + 10,
		qPrintable(QStringLiteral("the play position after the period is tick %1: no wrap happened")
			.arg(song->getPlayPos().getTicks())));

	const QString before = firstMismatch(*ramp, 0, period.wrap, kCurveTolerance,
		QStringLiteral("before the wrap"), [&](f_cnt_t f) {
			return curveAt(kStartTick + f / period.framesPerTick, 0);
		});
	QVERIFY2(before.isEmpty(), qPrintable(before));
	const QString after = firstMismatch(*ramp, period.wrap, period.frames, kCurveTolerance,
		QStringLiteral("after the wrap (loop start curve)"), [&](f_cnt_t f) {
			return curveAt(kLoopBegin + (f - period.wrap) / period.framesPerTick, 0);
		});
	QVERIFY2(after.isEmpty(), qPrintable(after));
}
//! Cluster 4483 (port), pattern half: in Pattern playback the per-tick read
//! resolves automation from the PatternStore's ACTIVE pattern clip
//! (`Song::processAutomations` picks that container and clipNum), so the
//! ramp publish must too - at the pattern-relative block start, which the
//! store addresses as clipNum bars in. A Linear pattern clip resolves to
//! sample-accurate by default, yet the publish scanned only the playback
//! list (the song-side PatternTrack, whose clips are not automation), so
//! no ramp was ever published during pattern playback. Inactive patterns
//! and (per-tick parity) the global track must publish nothing here.
void AutomationPreFirstValueTest::aPatternStoreClipPublishesARampOnlyInPatternMode()
{
	Song* song = Engine::getSong();
	song->stop();
	const f_cnt_t frames = Engine::audioEngine()->framesPerPeriod();
	FloatModel model{kParamInit, 0.0f, 1.0f, 0.001f};
	FloatModel globalModel{kParamInit, 0.0f, 1.0f, 0.001f};
	PatternTrack firstPattern(song);
	PatternTrack patternTrack(song);
	PatternTrack inactiveTrack(song);
	const int patternIndex = patternTrack.patternNumber().value_or(-1);
	const int inactiveIndex = inactiveTrack.patternNumber().value_or(-1);
	QVERIFY2(patternIndex >= 1,
		"the fixture needs a non-zero pattern index so the clipNum-bars store offset is exercised");

	AutomationTrack patternAutomation(Engine::patternStore());
	patternAutomation.createClipsForPattern(inactiveIndex);
	AutomationClip* clip = dynamic_cast<AutomationClip*>(patternAutomation.getClip(patternIndex));
	QVERIFY(clip != nullptr);
	clip->setProgressionType(AutomationClip::ProgressionType::Linear);
	clip->addObject(&model);
	clip->putValue(TimePos(0), 0.25f, false, true);
	clip->putValue(TimePos(10), 0.75f, false, true);
	QVERIFY2(clip->sampleAccurate(), "the pattern clip is not sample-accurate, so no ramp is owed");
	QCOMPARE(Engine::patternStore()->automatedValuesAt(TimePos(0), patternIndex).value(&model), 0.25f);

	AutomationClip globalClip(song->globalAutomationTrack());
	globalClip.setProgressionType(AutomationClip::ProgressionType::Linear);
	globalClip.movePosition(0);
	globalClip.addObject(&globalModel);
	globalClip.putValue(TimePos(0), 0.75f, false, true);
	globalClip.putValue(TimePos(200), 0.75f, false, true);

	// Outside pattern playback the store clip publishes nothing, and the
	// global clip publishes its ramp (the song container, as above).
	AutomatableModel::incrementPeriodCounter();
	song->buildAutomationRamps(song->tracks(), TimePos(0), frames, 0);
	QVERIFY2(model.automationRamp() == nullptr,
		"a ramp was published for a Pattern Store clip outside pattern playback");
	QVERIFY2(globalModel.automationRamp() != nullptr,
		"no ramp for the global clip in song mode (positive control for the halves below)");

	// Pattern playback of the active pattern: the store clip's ramp, at
	// the pattern-relative block start; the global clip is not read here.
	Engine::patternStore()->setCurrentPattern(patternIndex);
	song->playPattern();
	AutomatableModel::incrementPeriodCounter();
	song->buildAutomationRamps(TrackContainer::TrackList{&patternTrack}, TimePos(0), frames, 0);
	const AutomationRamp* ramp = model.automationRamp();
	QVERIFY2(ramp != nullptr,
		"no ramp was published for the active pattern's automation clip during pattern "
		"playback, although the per-tick read resolves it from the PatternStore");
	QCOMPARE(ramp->valueAt(0), 0.25f);
	QVERIFY2(globalModel.automationRamp() == nullptr,
		"a ramp was published for a global clip during pattern playback, which the "
		"per-tick pattern read never resolves");

	// An inactive pattern publishes nothing for this model.
	Engine::patternStore()->setCurrentPattern(inactiveIndex);
	AutomatableModel::incrementPeriodCounter();
	song->buildAutomationRamps(TrackContainer::TrackList{&inactiveTrack}, TimePos(0), frames, 0);
	QVERIFY2(model.automationRamp() == nullptr,
		"a ramp was published for an inactive pattern's clip");

	song->stop();
}
//! Cluster 4483 (port), jump sibling of the pattern half: Pattern playback wraps
//! at the pattern's own length inside a block, the routine jump of that mode.
//! The published pattern ramp is held at the wrap frame (new-p11-66), so the
//! frames from the wrap on must follow the pattern curve from its start - the
//! per-tick PatternStore read carries the splice request for exactly this.
void AutomationPreFirstValueTest::aPatternClipFollowsThePatternWrapAtSamplePrecision()
{
	Song* song = Engine::getSong();
	TempoRestore tempoGuard(song, 900);
	PatternTrack patternTrack(song);
	const int patternIndex = patternTrack.patternNumber().value_or(-1);
	QVERIFY2(patternIndex >= 0, "the fixture's PatternTrack has no pattern number");

	FloatModel model{kParamInit, 0.0f, 1.0f, 0.001f};
	AutomationTrack patternAutomation(Engine::patternStore());
	patternAutomation.createClipsForPattern(patternIndex);
	AutomationClip* clip = dynamic_cast<AutomationClip*>(patternAutomation.getClip(patternIndex));
	QVERIFY(clip != nullptr);
	clip->setProgressionType(AutomationClip::ProgressionType::Linear);
	clip->setRampSetting(AutomationClip::RampSetting::On);
	clip->addObject(&model);
	clip->putValue(TimePos(0), 0.25f, false, true);
	clip->putValue(TimePos(10), 0.75f, false, true);

	const tick_t patternTicks = static_cast<tick_t>(Engine::patternStore()->lengthOfPattern(patternIndex))
		* TimePos::ticksPerBar();
	const double framesPerTick = static_cast<double>(Engine::framesPerTick());
	const f_cnt_t frames = Engine::audioEngine()->framesPerPeriod();
	const f_cnt_t wrap = static_cast<f_cnt_t>(std::ceil(framesPerTick));
	QVERIFY2(framesPerTick > 2.0 && wrap > 0 && wrap < frames,
		"the fixture geometry does not put a pattern wrap inside one period");

	Engine::patternStore()->setCurrentPattern(patternIndex);
	song->playPattern();
	song->getTimeline().setTicks(patternTicks - 1);
	QCOMPARE(song->getTimeline().frameOffset(), 0.0f);
	AutomatableModel::incrementPeriodCounter();
	song->processNextBuffer();
	const AutomationRamp* ramp = model.automationRamp();
	QVERIFY2(ramp != nullptr, "no ramp was published for the pattern clip");
	QVERIFY2(song->getPlayPos().getTicks() >= 0 && song->getPlayPos().getTicks() < 10,
		qPrintable(QStringLiteral("the play position after the period is tick %1: no pattern wrap happened")
			.arg(song->getPlayPos().getTicks())));
	QVERIFY2(std::fabs(static_cast<double>(ramp->valueAt(0)) - 0.75) <= 0.01,
		qPrintable(QStringLiteral("frame 0 reads %1, expected the curve's held 0.75 past its last node")
			.arg(ramp->valueAt(0), 0, 'g', 6)));
	QVERIFY2(std::fabs(static_cast<double>(ramp->valueAt(wrap)) - 0.25) <= 0.01,
		qPrintable(QStringLiteral("the wrap frame %1 reads %2, expected the pattern start 0.25: "
			"the destination curve was not spliced in")
			.arg(wrap).arg(ramp->valueAt(wrap), 0, 'g', 6)));
	const double expectedTail = 0.25 + 0.5
		* ((static_cast<double>(frames - 1 - wrap) + 1.0) / framesPerTick) / 10.0;
	QVERIFY2(std::fabs(static_cast<double>(ramp->valueAt(frames - 1)) - expectedTail) <= 0.01,
		qPrintable(QStringLiteral("the last frame reads %1, expected %2 on the pattern-start slope")
			.arg(ramp->valueAt(frames - 1), 0, 'g', 6).arg(expectedTail, 0, 'g', 6)));
	song->stop();
}
