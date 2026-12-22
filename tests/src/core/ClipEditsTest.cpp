/*
 * ClipEditsTest.cpp - the clip fade / clip-gain MODEL: the envelope arithmetic,
 *                     the dB conversion and the project-file round trip.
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

//! The audio half of this feature is proved by tests/src/core/ClipFadesRenderTest.cpp
//! (renders, hashes, the crossfade sum). This file is the other half: the
//! arithmetic those renders are compared against, and the serialisation rules
//! that decide whether a project changes on load at all.
//!
//! The claims, in the shortest true form:
//!  1. An equal-power pair of ramps sums to unity POWER
//!     (`g_in^2 + g_out^2 == 1`), a linear pair to unity amplitude. That identity
//!     IS the crossfade contract, and it is asserted at 101 points.
//!  2. The envelope is a function of the frame, measured over exactly the region
//!     the fade names - not a proportion of whatever the render happened to be.
//!  3. A neutral `ClipEdits` writes NO attribute at all onto the clip's element
//!     (docs/CLIP-CAPTURE-DESIGN.md invariant I9), a clip with edits round-trips
//!     through that element, and an element that predates the attributes loads
//!     as neutral.

#include <QtTest>

#include <QDomDocument>
#include <QDomElement>

#include <cmath>
#include <cstdint>
#include <fstream>
#include <memory>
#include <new>
#include <vector>

#if defined(Q_OS_LINUX)
#include <sys/resource.h>
#include <unistd.h>
#endif

#include "ClipEdits.h"

#include "Engine.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleFrame.h"
#include "SampleTrack.h"
#include "Song.h"
#include "TimePos.h"

using namespace lmms;

namespace
{

constexpr int kSampleRate = 44100;

std::shared_ptr<const SampleBuffer> constantBuffer(int seconds)
{
	const auto frames = static_cast<std::size_t>(seconds) * kSampleRate;
	return std::make_shared<const SampleBuffer>(
		std::vector<SampleFrame>(frames, SampleFrame(0.5f, 0.5f)).data(), frames, kSampleRate);
}

#if defined(Q_OS_LINUX)
std::uint64_t virtualMemoryBytes()
{
	std::ifstream statm("/proc/self/statm");
	std::uint64_t pages = 0;
	statm >> pages;
	return pages * static_cast<std::uint64_t>(sysconf(_SC_PAGESIZE));
}
#endif

} // namespace


class ClipEditsTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase() { Engine::init(true); }
	void cleanupTestCase() { Engine::destroy(); }

	// ------------------------------------------------------------------ shapes

	//! The crossfade contract as arithmetic: an equal-power pair sums to unity
	//! POWER at every point of the range they share, and a linear pair to unity
	//! amplitude. These two facts are why `clip.crossfade` defaults to
	//! equal_power and why the render test can predict a summed curve at all.
	void anEqualPowerPairSumsToUnityPower()
	{
		for (int i = 0; i <= 100; ++i)
		{
			const double x = i / 100.0;
			const float in = fadeShapeGain(FadeShape::EqualPower, x);
			const float out = fadeShapeGain(FadeShape::EqualPower, 1.0 - x);
			QVERIFY2(std::fabs(double(in) * in + double(out) * out - 1.0) < 1e-6,
				qPrintable(QStringLiteral("equal-power pair at x=%1: %2^2 + %3^2 != 1")
					.arg(x).arg(in).arg(out)));
			QVERIFY2(std::fabs(fadeShapeGain(FadeShape::Linear, x)
				+ fadeShapeGain(FadeShape::Linear, 1.0 - x) - 1.0f) < 1e-6f,
				"a linear pair does not sum to unity amplitude");
		}
	}

	//! The shapes themselves, at the points where a wrong formula shows: the
	//! quiet end is exactly silent, the loud end exactly unity, and the
	//! exponential ramp is the square of the progress (the DAW's convention for
	//! a "logarithmic" fade).
	void theShapeFormulasAreTheOnesTheWireNames()
	{
		for (const auto shape : { FadeShape::Linear, FadeShape::Exponential, FadeShape::EqualPower })
		{
			QCOMPARE(fadeShapeGain(shape, 0.0), 0.0f);
			QCOMPARE(fadeShapeGain(shape, 1.0), 1.0f);
			// Out-of-range input is clamped, never extrapolated: a project file
			// cannot make this function return a negative gain.
			QCOMPARE(fadeShapeGain(shape, -3.0), 0.0f);
			QCOMPARE(fadeShapeGain(shape, 4.0), 1.0f);
		}
		QCOMPARE(fadeShapeGain(FadeShape::Linear, 0.25), 0.25f);
		QCOMPARE(fadeShapeGain(FadeShape::Exponential, 0.5), 0.25f);

		FadeShape parsed = FadeShape::Linear;
		QVERIFY(fadeShapeFromName(QStringLiteral("equal_power"), &parsed));
		QCOMPARE(static_cast<int>(parsed), static_cast<int>(FadeShape::EqualPower));
		QVERIFY(fadeShapeFromName(QStringLiteral("exponential"), &parsed));
		QCOMPARE(static_cast<int>(parsed), static_cast<int>(FadeShape::Exponential));
		// An unknown name is refused and leaves the caller's value alone.
		QVERIFY(!fadeShapeFromName(QStringLiteral("s-curve"), &parsed));
		QCOMPARE(static_cast<int>(parsed), static_cast<int>(FadeShape::Exponential));
		QCOMPARE(fadeShapeName(FadeShape::EqualPower), QStringLiteral("equal_power"));
	}

	// ------------------------------------------------------------------- gain

	//! dB is the file format and the wire format; the model carries the linear
	//! factor. -6 dB is very nearly half, and the round trip is lossless to
	//! within float.
	void theGainConversionsAreInverses()
	{
		QVERIFY(std::fabs(gainDbToLinear(0.0f) - 1.0f) < 1e-6f);
		QVERIFY(std::fabs(gainLinearToDb(0.5f) + 6.0206f) < 1e-3f);
		for (const float db : { -60.0f, -24.0f, -6.0f, -0.5f, 0.0f, 3.0f, 24.0f })
		{
			QVERIFY2(std::fabs(gainLinearToDb(gainDbToLinear(db)) - db) < 1e-3f,
				qPrintable(QStringLiteral("%1 dB did not survive the round trip").arg(db)));
		}
		// Silence has no finite dB reading; the wire reports a floor rather than
		// an infinity JSON cannot carry.
		QVERIFY(gainLinearToDb(0.0f) < -100.0f);
	}

	// ---------------------------------------------------------------- envelope

	//! The envelope is a function of the frame inside the region the fade names.
	//! A fade-in of 100 frames is silent at frame 0, unity from frame 100 on, and
	//! strictly increasing between; a fade-out of 100 frames is its mirror on the
	//! LAST 100 frames of the clip, wherever the clip ends.
	void theEnvelopeRampsOverExactlyTheRegionTheFadeNames()
	{
		constexpr f_cnt_t kClip = 1000;

		// fade-in only
		QCOMPARE(clipFadeGainAt(0, kClip, 100, 0, FadeShape::Linear, FadeShape::Linear), 0.0f);
		QCOMPARE(clipFadeGainAt(100, kClip, 100, 0, FadeShape::Linear, FadeShape::Linear), 1.0f);
		QCOMPARE(clipFadeGainAt(999, kClip, 100, 0, FadeShape::Linear, FadeShape::Linear), 1.0f);
		QCOMPARE(clipFadeGainAt(50, kClip, 100, 0, FadeShape::Linear, FadeShape::Linear), 0.5f);

		// fade-out only: the region is the clip's LAST 100 frames, not its first
		QCOMPARE(clipFadeGainAt(899, kClip, 0, 100, FadeShape::Linear, FadeShape::Linear), 1.0f);
		QCOMPARE(clipFadeGainAt(900, kClip, 0, 100, FadeShape::Linear, FadeShape::Linear), 1.0f);
		QCOMPARE(clipFadeGainAt(950, kClip, 0, 100, FadeShape::Linear, FadeShape::Linear), 0.5f);
		// The region's LAST frame is one step above silence rather than exactly
		// silent: the region is [clipFrames - fadeFrames, clipFrames) and the
		// gain at its last frame is shape(1/fadeFrames). Choosing that over a
		// frame-shifted ramp is what makes this ramp exactly shape(1 - x) at
		// every point, which is what makes the crossfade identity exact.
		QCOMPARE(clipFadeGainAt(999, kClip, 0, 100, FadeShape::Linear, FadeShape::Linear), 0.01f);

		// monotonic across both ramps, which is what "no click" rests on
		float previous = -1.0f;
		for (f_cnt_t f = 0; f < 100; ++f)
		{
			const float value = clipFadeGainAt(f, kClip, 100, 0, FadeShape::Linear, FadeShape::Linear);
			QVERIFY2(value >= previous, "the fade-in is not monotonic");
			previous = value;
		}
		previous = 2.0f;
		for (f_cnt_t f = 900; f < kClip; ++f)
		{
			const float value = clipFadeGainAt(f, kClip, 0, 100, FadeShape::Linear, FadeShape::Linear);
			QVERIFY2(value <= previous, "the fade-out is not monotonic");
			previous = value;
		}

		// no fades at all: the identity the default path relies on
		for (f_cnt_t f = 0; f < kClip; f += 97)
		{
			QCOMPARE(clipFadeGainAt(f, kClip, 0, 0, FadeShape::Linear, FadeShape::Linear), 1.0f);
		}
		// a degenerate clip is unity rather than a division by zero
		QCOMPARE(clipFadeGainAt(0, 0, 10, 10, FadeShape::Linear, FadeShape::Linear), 1.0f);
	}

	//! Luna cluster new-p9-11: a tick BEFORE the clip's start is not a frame index. `clipGainCurveAt`
	//! handed the negative tick to `clipFadeGainAt` as an unsigned `f_cnt_t`: the conversion is
	//! undefined for a negative double, and the huge frame it produced fell PAST the fade-in's region,
	//! so a fade-in that is exactly silent at tick 0 reported FULL gain one tick before the start.
	//! The curve holds its value at the clip's first tick for any tick before it - the rule
	//! `envelopeGainAt` already follows before its first point, and the clamp every caller applies.
	void aTickBeforeTheClipStartReadsTheCurveAtTheStart()
	{
		constexpr tick_t kLength = 192;

		// The reported shape: a fade-in and no fade-out. Tick 0 is exactly silent, so -1 must be too.
		ClipEdits fadeIn;
		fadeIn.fadeInTicks = kLength;
		QCOMPARE(clipGainCurveAt(fadeIn, kLength, 0.0), 0.0f);
		QCOMPARE(clipGainCurveAt(fadeIn, kLength, -1.0), 0.0f);
		QCOMPARE(clipGainCurveAt(fadeIn, kLength, -0.5), 0.0f);
		QCOMPARE(clipGainCurveAt(fadeIn, kLength, -1e6), 0.0f);

		// Any tick before the start reads the start's value whatever the rest of the edits are: a clip
		// gain, a shape, an offset fade pair the load path repairs, and a fade-out that does not reach
		// the start.
		ClipEdits boosted;
		boosted.gain = gainDbToLinear(-6.0f);
		boosted.fadeInTicks = 48;
		boosted.fadeInShape = FadeShape::EqualPower;
		boosted.fadeOutTicks = 32;
		boosted.fadeInOffsetTicks = 48;
		boosted.fadeOutOffsetTicks = 48;
		boosted.fadeOutShape = FadeShape::SCurve;
		for (const double before : { -1.0, -37.5, -1000.0 })
		{
			QVERIFY2(std::abs(clipGainCurveAt(boosted, kLength, before) - clipGainCurveAt(boosted, kLength, 0.0)) < 1e-6f,
				qPrintable(QStringLiteral("the curve at tick %1 (%2) is not its value at tick 0 (%3)")
					.arg(before).arg(clipGainCurveAt(boosted, kLength, before))
					.arg(clipGainCurveAt(boosted, kLength, 0.0))));
		}

		// A clip with only a fade-out is at full gain at its start, so a tick before it is too - silence
		// would be a second, wrong answer here.
		ClipEdits outOnly;
		outOnly.gain = gainDbToLinear(-6.0f);
		outOnly.fadeOutTicks = 64;
		QCOMPARE(clipGainCurveAt(outOnly, kLength, -1.0), clipGainCurveAt(outOnly, kLength, 0.0));
		QVERIFY(std::abs(clipGainCurveAt(outOnly, kLength, -1.0) - outOnly.gain) < 1e-6f);

		// The envelope already held before its first point; the guard must not disturb that.
		ClipEdits enveloped = outOnly;
		enveloped.envelope[0] = { 0, -12.f };
		enveloped.envelope[1] = { kLength, 0.f };
		enveloped.envelopeCount = 2;
		QCOMPARE(clipGainCurveAt(enveloped, kLength, -1.0), clipGainCurveAt(enveloped, kLength, 0.0));
	}

	void parsingAnEnvelopeStopsBeforeAllocatingOverflowPoints()
	{
#if defined(Q_OS_LINUX)
		constexpr int kEncodedPoints = 2'000'000;
		QString text;
		text.reserve(kEncodedPoints * 4);
		for (int i = 0; i < kEncodedPoints; ++i)
		{
			text += QStringLiteral("0:0;");
		}

		rlimit originalLimit{};
		QVERIFY(getrlimit(RLIMIT_AS, &originalLimit) == 0);
		const auto currentMemory = virtualMemoryBytes();
		if (currentMemory == 0) { QSKIP("cannot read the process address-space size from /proc"); }
		const auto memoryLimit = currentMemory + 32 * 1024 * 1024;
		if (originalLimit.rlim_max != RLIM_INFINITY && memoryLimit > originalLimit.rlim_max)
		{
			QSKIP("the process hard address-space limit leaves no room for the regression probe");
		}
		rlimit constrainedLimit = originalLimit;
		constrainedLimit.rlim_cur = static_cast<rlim_t>(memoryLimit);
		QVERIFY(setrlimit(RLIMIT_AS, &constrainedLimit) == 0);

		ClipEdits edits;
		bool parsed = false;
		try
		{
			envelopeFromText(text, &edits);
			parsed = true;
		}
		catch (const std::bad_alloc&)
		{
		}
		const int restoreResult = setrlimit(RLIMIT_AS, &originalLimit);

		QVERIFY(restoreResult == 0);
		QVERIFY2(parsed, "the parser allocated temporary storage for points after MaxGainPoints");
		QCOMPARE(edits.envelopeCount, MaxGainPoints);
#else
		QSKIP("the bounded-memory regression probe uses Linux address-space limits");
#endif
	}

	// ------------------------------------------------------------- neutrality

	//! `isNeutral` is the single predicate the audio path branches on. It has to
	//! be true for every default and false for anything that would change audio.
	void onlyADefaultOrUnityClipIsNeutral()
	{
		QVERIFY(ClipEdits{}.isNeutral());
		ClipEdits unity = ClipEdits{};
		unity.gain = 1.0f;
		QVERIFY(unity.isNeutral());
		QVERIFY(ClipEdits{} == unity);

		ClipEdits soft = ClipEdits{};
		soft.gain = gainDbToLinear(-0.01f);
		QVERIFY(!soft.isNeutral());

		ClipEdits faded = ClipEdits{};
		faded.fadeInTicks = 1;
		QVERIFY(!faded.isNeutral());
		QVERIFY(faded.hasFade());

		ClipEdits outOnly = ClipEdits{};
		outOnly.fadeOutTicks = 1;
		QVERIFY(!outOnly.isNeutral());
	}

	// ------------------------------------------------------------- persistence

	//! I9: a clip with neutral edits writes NO new attribute, a clip with edits
	//! round-trips through its own element, and a file that predates the
	//! attributes loads as neutral.
	void editsRoundTripAndANeutralClipWritesNothing()
	{
		const QStringList attributes = { QStringLiteral("gain"), QStringLiteral("fadein"),
			QStringLiteral("fadeout"), QStringLiteral("fadeinshape"),
			QStringLiteral("fadeoutshape") };
		SampleTrack track(Engine::getSong());
		auto* subject = dynamic_cast<SampleClip*>(track.createClip(TimePos(0)));
		QVERIFY(subject != nullptr);
		subject->setSampleBuffer(constantBuffer(1));

		QDomDocument doc;
		QDomElement neutralElement = doc.createElement(QStringLiteral("sampleclip"));
		doc.appendChild(neutralElement);
		subject->saveSettings(doc, neutralElement);
		for (const QString& attribute : attributes)
		{
			QVERIFY2(!neutralElement.hasAttribute(attribute),
				qPrintable(QStringLiteral("a neutral clip wrote '%1' - I9 is broken")
					.arg(attribute)));
		}

		ClipEdits edits = ClipEdits{};
		edits.gain = gainDbToLinear(-3.0f);
		edits.fadeInTicks = 48;
		edits.fadeOutTicks = 96;
		edits.fadeInShape = FadeShape::Exponential;
		edits.fadeOutShape = FadeShape::EqualPower;
		subject->setClipEdits(edits);

		QDomDocument edited;
		QDomElement editedElement = edited.createElement(QStringLiteral("sampleclip"));
		edited.appendChild(editedElement);
		subject->saveSettings(edited, editedElement);
		for (const QString& attribute : attributes)
		{
			QVERIFY2(editedElement.hasAttribute(attribute),
				qPrintable(QStringLiteral("an edited clip wrote no '%1'").arg(attribute)));
		}

		auto* reloaded = dynamic_cast<SampleClip*>(track.createClip(TimePos(0)));
		QVERIFY(reloaded != nullptr);
		reloaded->loadSettings(editedElement);
		QCOMPARE(reloaded->clipEdits().fadeInTicks, 48);
		QCOMPARE(reloaded->clipEdits().fadeOutTicks, 96);
		QCOMPARE(static_cast<int>(reloaded->clipEdits().fadeInShape),
			static_cast<int>(FadeShape::Exponential));
		QCOMPARE(static_cast<int>(reloaded->clipEdits().fadeOutShape),
			static_cast<int>(FadeShape::EqualPower));
		QVERIFY2(std::fabs(reloaded->clipEdits().gain - edits.gain) < 1e-5f,
			"the clip gain did not survive a save/load round trip");

		// An OLD project: an element with none of the attributes, loaded onto a
		// clip that already carries edits, must come back neutral.
		auto* legacy = dynamic_cast<SampleClip*>(track.createClip(TimePos(0)));
		QVERIFY(legacy != nullptr);
		legacy->setClipEdits(edits);
		legacy->loadSettings(neutralElement);
		QVERIFY2(legacy->clipEdits().isNeutral(),
			"a project file without the fade attributes did not load as neutral");

		// A malformed file - a negative length, an out-of-range shape index - is
		// clamped to the nearest legal value rather than carried into the render.
		QDomDocument malformed;
		QDomElement bad = malformed.createElement(QStringLiteral("sampleclip"));
		malformed.appendChild(bad);
		bad.setAttribute(QStringLiteral("fadein"), -20);
		bad.setAttribute(QStringLiteral("fadeout"), -5);
		bad.setAttribute(QStringLiteral("fadeinshape"), 99);
		auto* repaired = dynamic_cast<SampleClip*>(track.createClip(TimePos(0)));
		QVERIFY(repaired != nullptr);
		repaired->loadSettings(bad);
		QCOMPARE(repaired->clipEdits().fadeInTicks, 0);
		QCOMPARE(repaired->clipEdits().fadeOutTicks, 0);
		QCOMPARE(static_cast<int>(repaired->clipEdits().fadeInShape),
			static_cast<int>(FadeShape::Linear));
	}

	/*! Luna cluster 5576: the gain attribute is attacker- and typo-reachable
	 *  project data, and a NaN or an unbounded dB value must not reach the
	 *  render path, where one NaN sample contaminates the whole buffer. An
	 *  unreadable or non-finite gain loads neutral; a finite out-of-range one
	 *  clamps to the same range the `clip.set_gain` command accepts. */
	void malformedGainLoadsNeutralOrClampedInsteadOfNan()
	{
		const auto loadGain = [](const QString& text) {
			QDomDocument doc;
			QDomElement element = doc.createElement(QStringLiteral("sampleclip"));
			doc.appendChild(element);
			element.setAttribute(QStringLiteral("gain"), text);

			SampleTrack track(Engine::getSong());
			auto* subject = dynamic_cast<SampleClip*>(track.createClip(TimePos(0)));
			subject->setSampleBuffer(constantBuffer(1));
			subject->loadSettings(element);
			return subject->clipEdits().gain;
		};

		for (const QString& text : { QStringLiteral("nan"), QStringLiteral("-nan"),
				 QStringLiteral("inf"), QStringLiteral("-inf"), QStringLiteral("1e999") })
		{
			const float gain = loadGain(text);
			QVERIFY2(std::isfinite(gain),
				qPrintable(QStringLiteral("gain=\"%1\" loaded a non-finite %2").arg(text).arg(gain)));
		}
		QVERIFY2(std::fabs(loadGain(QStringLiteral("nan")) - 1.0f) < 1e-6f,
			"an unreadable gain must load neutral, not as some other value");

		// A finite but absurd dB value clamps into the documented range.
		const float huge = loadGain(QStringLiteral("100000"));
		const float veryLow = loadGain(QStringLiteral("-100000"));
		QVERIFY2(huge <= gainDbToLinear(MaxGainPointDb) + 1e-6f,
			qPrintable(QStringLiteral("gain=\"100000\" loaded as %1, above the supported +24 dB").arg(huge)));
		QVERIFY2(veryLow >= gainDbToLinear(MinGainPointDb) - 1e-6f,
			qPrintable(QStringLiteral("gain=\"-100000\" loaded as %1, below the supported -60 dB").arg(veryLow)));

		// A legal value is still loaded exactly as written.
		QVERIFY2(std::fabs(loadGain(QStringLiteral("-6")) - gainDbToLinear(-6.0f)) < 1e-5f,
			"a legal gain attribute no longer round-trips");
	}
};

QTEST_GUILESS_MAIN(ClipEditsTest)
#include "ClipEditsTest.moc"
