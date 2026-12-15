// Copyright (c) 2026 Zene Studio contributors
// SPDX-License-Identifier: GPL-2.0-or-later

//! Cluster new-p21-169: a sustained sfizz FlexEG stage of zero duration must jump straight to
//! its target level, as a zero-duration timed stage does, rather than dividing by its zero time.
//! Cluster new-p21-170: cancelRelease(delay) must take effect at the requested intra-block
//! frame, not at registration time, for both the Flex and the ADSR envelope.

#include <QtTest>

#include <absl/types/span.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include "ADSREnvelope.h"
#include "Curve.h"
#include "EGDescription.h"
#include "FlexEGDescription.h"
#include "FlexEnvelope.h"
#include "MidiState.h"
#include "Region.h"
#include "Resources.h"

class SfzFlexEnvelopeZeroStageTest : public QObject
{
	Q_OBJECT

private:
	static constexpr unsigned numFrames = 64;
	static constexpr double sampleRate = 48000.0;

	// Stage 0 is a zero-length point at startLevel, which the envelope passes at once. Stage 1 is
	// the sustain point, reached at startLevel and ramping to sustainLevel over sustainTime.
	static sfz::FlexEGDescription makeDescription(float startLevel, float sustainLevel, float sustainTime)
	{
		sfz::FlexEGPoint start;
		start.time = 0.0f;
		start.level = startLevel;

		sfz::FlexEGPoint sustain;
		sustain.time = sustainTime;
		sustain.level = sustainLevel;

		sfz::FlexEGDescription desc;
		desc.sustain = 1;
		desc.points = { start, sustain };
		return desc;
	}

	// Starts an envelope with no trigger delay and returns its first numFrames output frames.
	static std::vector<float> runEnvelope(const sfz::FlexEGDescription& desc)
	{
		sfz::Resources resources;
		sfz::FlexEnvelope envelope { resources };
		envelope.setSampleRate(sampleRate);
		envelope.configure(&desc);
		envelope.start(0);

		std::vector<float> out(numFrames, -1.0f);
		envelope.process(absl::MakeSpan(out));
		return out;
	}

	// Stage 0 passes at once, stage 1 is a zero-time sustain at sustainLevel, stage 2 is a
	// 10 ms linear release ramp to zero, so a releasing envelope visibly falls within a block.
	static sfz::FlexEGDescription makeReleaseDescription(float sustainLevel)
	{
		sfz::FlexEGPoint start;
		start.time = 0.0f;
		start.level = 1.0f;

		sfz::FlexEGPoint sustain;
		sustain.time = 0.0f;
		sustain.level = sustainLevel;

		sfz::FlexEGPoint release;
		release.time = 0.01f;
		release.level = 0.0f;

		sfz::FlexEGDescription desc;
		desc.sustain = 1;
		desc.points = { start, sustain, release };
		return desc;
	}

	struct FlexRig {
		sfz::Resources resources;
		sfz::FlexEnvelope envelope;
		explicit FlexRig(const sfz::FlexEGDescription& desc)
			: envelope(resources)
		{
			envelope.setSampleRate(sampleRate);
			envelope.configure(&desc);
			envelope.start(0);
		}
		std::vector<float> block()
		{
			std::vector<float> out(numFrames, -1.0f);
			envelope.process(absl::MakeSpan(out));
			return out;
		}
	};

	struct AdsrRig {
		sfz::MidiState midiState;
		sfz::CurveSet curveSet;
		sfz::Region region;
		sfz::EGDescription desc;
		sfz::ADSREnvelope envelope;
		AdsrRig()
			: curveSet(sfz::CurveSet::createPredefined())
			, region(0)
			, envelope(midiState, curveSet)
		{
			desc.attack = 0.0f;
			desc.decay = 0.001f;
			desc.delay = 0.0f;
			desc.hold = 0.0f;
			desc.release = 0.1f;
			desc.sustain = 0.5f;
			desc.start = 0.0f;
			envelope.reset(desc, region, 0, 0.0f, static_cast<float>(sampleRate));
		}
		std::vector<float> block()
		{
			std::vector<float> out(numFrames, -1.0f);
			envelope.getBlock(absl::MakeSpan(out));
			return out;
		}
	};

	static bool allNear(const std::vector<float>& out, size_t begin, size_t end, float expected)
	{
		for (size_t i = begin; i < end; ++i) {
			if (std::abs(out[i] - expected) > 1e-6f)
				return false;
		}
		return true;
	}

	static bool strictlyDecreasing(const std::vector<float>& out, size_t begin, size_t end)
	{
		for (size_t i = begin + 1; i < end; ++i) {
			if (!(out[i] < out[i - 1]))
				return false;
		}
		return true;
	}

private slots:
	// Without the guard, the sustained zero-time stage evaluates 1 / 0 and lands one float
	// rounding step away from its target (0.25 + (0.03 - 0.25) != 0.03 in float).
	void zeroDurationSustainHoldsTargetLevelExactly()
	{
		const float target = 0.03f;
		const std::vector<float> out = runEnvelope(makeDescription(0.25f, target, 0.0f));
		QVERIFY(std::all_of(out.begin(), out.end(), [target](float v) { return v == target; }));
	}

	// Covers the other direction: the zero-time sustain stage must never produce a non-finite
	// sample, and from a 0 start to 1 it reaches 1.
	void zeroDurationSustainStaysFinite()
	{
		const std::vector<float> out = runEnvelope(makeDescription(0.0f, 1.0f, 0.0f));
		for (float v : out) {
			QVERIFY(std::isfinite(v));
			QVERIFY(std::abs(v - 1.0f) < 1e-6f);
		}
	}

	// Guard against over-reach: a sustain stage with real duration still ramps from its start
	// level and has not reached its target after 64 frames of a 2 ms ramp.
	void nonZeroDurationSustainStillRamps()
	{
		const float startLevel = 0.25f;
		const float target = 0.75f;
		const std::vector<float> out = runEnvelope(makeDescription(startLevel, target, 0.002f));
		QVERIFY(out.front() > startLevel);
		QVERIFY(out.back() < target - 0.05f);
		QVERIFY(std::is_sorted(out.begin(), out.end()));
	}

	// Cluster new-p21-170: frames before the cancel point keep releasing; at the cancel
	// point the envelope returns to (and holds) the level reached at that frame.
	void flexDelayedCancelWhileReleased()
	{
		const auto desc = makeReleaseDescription(0.5f);
		FlexRig rig(desc);
		QVERIFY(allNear(rig.block(), 0, numFrames, 0.5f));
		rig.envelope.release(0);
		const std::vector<float> releasing = rig.block();
		QVERIFY(strictlyDecreasing(releasing, 0, numFrames));

		rig.envelope.cancelRelease(32);
		const std::vector<float> out = rig.block();
		QVERIFY(strictlyDecreasing(out, 0, 32));
		QVERIFY(out[31] < out[0] - 0.01f);
		QVERIFY(allNear(out, 32, numFrames, out[31]));
		QVERIFY(!rig.envelope.isReleased());
	}

	// Pending release point before the cancel point: the release fires first, then the
	// cancel freezes the level it had reached at the cancel frame.
	void flexPendingReleaseBeforeCancel()
	{
		const auto desc = makeReleaseDescription(0.5f);
		FlexRig rig(desc);
		QVERIFY(allNear(rig.block(), 0, numFrames, 0.5f));

		rig.envelope.release(16);
		rig.envelope.cancelRelease(48);
		const std::vector<float> out = rig.block();
		QVERIFY(allNear(out, 0, 16, 0.5f));
		QVERIFY(strictlyDecreasing(out, 16, 48));
		QVERIFY(out[47] < 0.5f - 0.01f);
		QVERIFY(allNear(out, 48, numFrames, out[47]));
		QVERIFY(!rig.envelope.isReleased());
	}

	// Cancel point before the pending release point: the release must never fire.
	void flexCancelBeforePendingRelease()
	{
		const auto desc = makeReleaseDescription(0.5f);
		FlexRig rig(desc);
		QVERIFY(allNear(rig.block(), 0, numFrames, 0.5f));

		rig.envelope.release(48);
		rig.envelope.cancelRelease(16);
		const std::vector<float> out = rig.block();
		QVERIFY(allNear(out, 0, numFrames, 0.5f));
		QVERIFY(!rig.envelope.isReleased());

		rig.envelope.release(0);
		QVERIFY(strictlyDecreasing(rig.block(), 0, numFrames));
	}

	// Cancelling when neither released nor pending is a no-op, and a zero delay still
	// cancels at registration as before.
	void flexCancelNoOpAndZeroDelay()
	{
		const auto desc = makeReleaseDescription(0.5f);
		FlexRig rig(desc);
		QVERIFY(allNear(rig.block(), 0, numFrames, 0.5f));

		rig.envelope.cancelRelease(16);
		QVERIFY(allNear(rig.block(), 0, numFrames, 0.5f));

		rig.envelope.release(0);
		const std::vector<float> releasing = rig.block();
		rig.envelope.cancelRelease(0);
		QVERIFY(allNear(rig.block(), 0, numFrames, releasing.back()));
		QVERIFY(!rig.envelope.isReleased());
	}

	// A release registered after a cancel keeps the pending cancel timer, so the earlier
	// cancel frame still cancels the later release.
	void flexLaterReleaseDoesNotDiscardPendingCancel()
	{
		const auto desc = makeReleaseDescription(0.5f);
		FlexRig rig(desc);
		QVERIFY(allNear(rig.block(), 0, numFrames, 0.5f));

		rig.envelope.release(16);
		rig.envelope.cancelRelease(32);
		rig.envelope.release(48);
		const std::vector<float> out = rig.block();
		QVERIFY(allNear(out, 0, numFrames, 0.5f));
		QVERIFY(!rig.envelope.isReleased());
	}

	// Cancelling while released and then registering a later release: the earlier cancel
	// frame returns the envelope to sustain and discards the later release.
	void flexCancelWhileReleasedThenLaterRelease()
	{
		const auto desc = makeReleaseDescription(0.5f);
		FlexRig rig(desc);
		QVERIFY(allNear(rig.block(), 0, numFrames, 0.5f));
		rig.envelope.release(0);
		QVERIFY(strictlyDecreasing(rig.block(), 0, numFrames));

		rig.envelope.cancelRelease(32);
		rig.envelope.release(48);
		const std::vector<float> out = rig.block();
		QVERIFY(strictlyDecreasing(out, 0, 32));
		QVERIFY(out[31] < out[0] - 0.01f);
		QVERIFY(allNear(out, 32, numFrames, out[31]));
		QVERIFY(!rig.envelope.isReleased());
	}

	// A zero-delay cancel also clears an earlier pending cancel timer.
	void flexZeroDelayCancelClearsPendingCancel()
	{
		const auto desc = makeReleaseDescription(0.5f);
		FlexRig rig(desc);
		QVERIFY(allNear(rig.block(), 0, numFrames, 0.5f));

		rig.envelope.release(48);
		rig.envelope.cancelRelease(32);
		rig.envelope.cancelRelease(0);
		rig.envelope.release(16);
		const std::vector<float> out = rig.block();
		QVERIFY(allNear(out, 0, 16, 0.5f));
		QVERIFY(strictlyDecreasing(out, 16, numFrames));
	}

	// A scheduled cancel must not survive a retrigger: start() begins a fresh note.
	void flexStartClearsScheduledCancel()
	{
		const auto desc = makeReleaseDescription(0.5f);
		FlexRig rig(desc);
		QVERIFY(allNear(rig.block(), 0, numFrames, 0.5f));
		rig.envelope.release(0);
		QVERIFY(strictlyDecreasing(rig.block(), 0, numFrames));

		rig.envelope.cancelRelease(32);
		rig.envelope.start(0);
		QVERIFY(allNear(rig.block(), 0, numFrames, 0.5f));
	}

	// The ADSR sibling reached by the same Voice/ModMatrix call honours the delay the same way.
	void adsrDelayedCancelWhileReleased()
	{
		AdsrRig rig;
		(void)rig.block(); // attack/decay transient; the next block sits at sustain
		QVERIFY(allNear(rig.block(), 0, numFrames, 0.5f));
		rig.envelope.startRelease(0);
		QVERIFY(strictlyDecreasing(rig.block(), 0, numFrames));

		rig.envelope.cancelRelease(32);
		const std::vector<float> out = rig.block();
		QVERIFY(strictlyDecreasing(out, 0, 32));
		QVERIFY(out[31] < out[0] - 0.005f);
		QVERIFY(allNear(out, 32, numFrames, out[31]));
		QVERIFY(!rig.envelope.isReleased());
	}

	void adsrPendingReleaseBeforeCancel()
	{
		AdsrRig rig;
		(void)rig.block(); // attack/decay transient; the next block sits at sustain
		QVERIFY(allNear(rig.block(), 0, numFrames, 0.5f));

		rig.envelope.startRelease(16);
		rig.envelope.cancelRelease(48);
		const std::vector<float> out = rig.block();
		QVERIFY(allNear(out, 0, 16, 0.5f));
		QVERIFY(strictlyDecreasing(out, 16, 48));
		QVERIFY(out[47] < 0.5f - 0.005f);
		QVERIFY(allNear(out, 48, numFrames, out[47]));
		QVERIFY(!rig.envelope.isReleased());
	}

	void adsrCancelBeforePendingRelease()
	{
		AdsrRig rig;
		(void)rig.block(); // attack/decay transient; the next block sits at sustain
		QVERIFY(allNear(rig.block(), 0, numFrames, 0.5f));

		rig.envelope.startRelease(48);
		rig.envelope.cancelRelease(16);
		const std::vector<float> out = rig.block();
		QVERIFY(allNear(out, 0, numFrames, 0.5f));
		QVERIFY(!rig.envelope.isReleased());

		rig.envelope.startRelease(0);
		QVERIFY(strictlyDecreasing(rig.block(), 0, numFrames));
	}

	void adsrZeroDelayCancel()
	{
		AdsrRig rig;
		(void)rig.block(); // attack/decay transient; the next block sits at sustain
		QVERIFY(allNear(rig.block(), 0, numFrames, 0.5f));
		rig.envelope.startRelease(0);
		const std::vector<float> releasing = rig.block();

		rig.envelope.cancelRelease(0);
		QVERIFY(allNear(rig.block(), 0, numFrames, releasing.back()));
		QVERIFY(!rig.envelope.isReleased());
	}

	// A release registered after a cancel keeps the pending cancel timer.
	void adsrLaterReleaseDoesNotDiscardPendingCancel()
	{
		AdsrRig rig;
		(void)rig.block(); // attack/decay transient; the next block sits at sustain
		QVERIFY(allNear(rig.block(), 0, numFrames, 0.5f));

		rig.envelope.startRelease(16);
		rig.envelope.cancelRelease(32);
		rig.envelope.startRelease(48);
		const std::vector<float> out = rig.block();
		QVERIFY(allNear(out, 0, numFrames, 0.5f));
		QVERIFY(!rig.envelope.isReleased());
	}

	// Cancelling while released and then registering a later release: the earlier cancel
	// frame returns the envelope to sustain and discards the later release.
	void adsrCancelWhileReleasedThenLaterRelease()
	{
		AdsrRig rig;
		(void)rig.block(); // attack/decay transient; the next block sits at sustain
		QVERIFY(allNear(rig.block(), 0, numFrames, 0.5f));
		rig.envelope.startRelease(0);
		QVERIFY(strictlyDecreasing(rig.block(), 0, numFrames));

		rig.envelope.cancelRelease(32);
		rig.envelope.startRelease(48);
		const std::vector<float> out = rig.block();
		QVERIFY(strictlyDecreasing(out, 0, 32));
		QVERIFY(out[31] < out[0] - 0.005f);
		QVERIFY(allNear(out, 32, numFrames, out[31]));
		QVERIFY(!rig.envelope.isReleased());
	}
};

QTEST_APPLESS_MAIN(SfzFlexEnvelopeZeroStageTest)

#include "SfzFlexEnvelopeZeroStageTest.moc"
