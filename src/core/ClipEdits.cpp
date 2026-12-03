/*
 * ClipEdits.cpp - the per-clip fade and clip-gain envelope.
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

#include <QStringList>
#include <QStringView>

#include "ClipEdits.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace lmms
{

namespace
{

//! pi/2, the quarter-turn the equal-power ramp is a sine of.
constexpr double kHalfPi = 1.57079632679489661923;

QString shapeName(FadeShape shape)
{
	switch (shape)
	{
	case FadeShape::Exponential: return QStringLiteral("exponential");
	case FadeShape::EqualPower: return QStringLiteral("equal_power");
	case FadeShape::Logarithmic: return QStringLiteral("logarithmic");
	case FadeShape::SCurve: return QStringLiteral("s_curve");
	case FadeShape::Linear: break;
	}
	return QStringLiteral("linear");
}

} // namespace

QString fadeShapeName(FadeShape shape)
{
	return shapeName(shape);
}

bool fadeShapeFromName(const QString& name, FadeShape* shape)
{
	if (shape == nullptr) { return false; }
	if (name == QLatin1String("linear")) { *shape = FadeShape::Linear; return true; }
	if (name == QLatin1String("exponential")) { *shape = FadeShape::Exponential; return true; }
	if (name == QLatin1String("equal_power")) { *shape = FadeShape::EqualPower; return true; }
	if (name == QLatin1String("logarithmic")) { *shape = FadeShape::Logarithmic; return true; }
	if (name == QLatin1String("s_curve")) { *shape = FadeShape::SCurve; return true; }
	return false;
}

float fadeShapeGain(FadeShape shape, double x)
{
	const double t = std::clamp(x, 0.0, 1.0);
	switch (shape)
	{
	// The DAW convention for a "logarithmic" ramp: the amplitude rises as the
	// square of the progress, which is what a fader move of the same shape does.
	case FadeShape::Exponential: return static_cast<float>(t * t);
	// sin(t * pi/2): at t = 0.5 this is sqrt(2)/2, so two of these meeting over
	// one range are sin^2 + cos^2 = 1 in power. The crossfade contract.
	case FadeShape::EqualPower: return static_cast<float>(std::sin(t * kHalfPi));
	case FadeShape::Logarithmic: return static_cast<float>(1.0 - (1.0 - t) * (1.0 - t));
	case FadeShape::SCurve: return static_cast<float>(t * t * (3.0 - 2.0 * t));
	case FadeShape::Linear: break;
	}
	return static_cast<float>(t);
}

float gainDbToLinear(float db)
{
	return static_cast<float>(std::pow(10.0, static_cast<double>(db) / 20.0));
}

float gainLinearToDb(float linear)
{
	if (!(linear > 0.0f)) { return -1000.0f; } // -inf on the wire is not JSON
	return static_cast<float>(20.0 * std::log10(static_cast<double>(linear)));
}

float envelopeGainAt(const ClipEdits& edits, double tick)
{
	const int count = edits.envelopeCount;
	if (count <= 0) { return 1.0f; }
	const auto& points = edits.envelope;
	if (tick <= points[0].tick) { return gainDbToLinear(points[0].gainDb); }
	for (int i = 1; i < count; ++i)
	{
		if (tick > points[i].tick) { continue; }
		const GainPoint& a = points[i - 1];
		const GainPoint& b = points[i];
		const double span = std::max(1, b.tick - a.tick);
		const double t = (tick - a.tick) / span;
		return gainDbToLinear(static_cast<float>(a.gainDb + (b.gainDb - a.gainDb) * t));
	}
	return gainDbToLinear(points[count - 1].gainDb);
}

QString envelopeToText(const ClipEdits& edits)
{
	QStringList parts;
	for (int i = 0; i < edits.envelopeCount; ++i)
	{
		parts.append(QStringLiteral("%1:%2").arg(edits.envelope[i].tick).arg(static_cast<double>(edits.envelope[i].gainDb), 0, 'f', 3));
	}
	return parts.join(QLatin1Char(';'));
}

void envelopeFromText(const QString& text, ClipEdits* edits)
{
	edits->envelopeCount = 0;
	// Walk the separators in place and stop at the point limit: split() would allocate a string for every
	// point in the attribute before the limit could stop anything.
	const QStringView input{text};
	qsizetype start = 0;
	while (start < input.size() && edits->envelopeCount < MaxGainPoints)
	{
		const qsizetype separator = input.indexOf(QLatin1Char(';'), start);
		const qsizetype end = separator < 0 ? input.size() : separator;
		const QStringView part = input.mid(start, end - start);
		const qsizetype colon = part.indexOf(QLatin1Char(':'));
		bool tickOk = false;
		const int tick = part.left(colon).toInt(&tickOk);
		const float db = part.mid(colon + 1).toFloat();
		// A tick that is not a tick used to convert to 0 and put the point at the clip's start.
		if (colon > 0 && tickOk && std::isfinite(db))  // a damaged file never puts an infinite gain on the audio path
		{
			edits->envelope[edits->envelopeCount++] = {std::max(0, tick), std::clamp(db, MinGainPointDb, MaxGainPointDb)};
		}
		if (separator < 0) { break; }
		start = separator + 1;
	}
	std::sort(edits->envelope.begin(), edits->envelope.begin() + edits->envelopeCount,
		[](const GainPoint& a, const GainPoint& b) { return a.tick < b.tick; });
}

float clipSpeedAt(const ClipEdits& edits, f_cnt_t frame, f_cnt_t clipFrames, f_cnt_t speedInFrames, f_cnt_t speedOutFrames)
{
	const double along = clipFrames > 0 ? std::clamp(static_cast<double>(frame) / static_cast<double>(clipFrames), 0.0, 1.0) : 0.0;
	double speed = (edits.speedFrom + (edits.speedTo - edits.speedFrom) * along) / 100.0;
	if (speedInFrames > 0 && frame < speedInFrames) { speed *= static_cast<double>(std::max<f_cnt_t>(frame, 0)) / static_cast<double>(speedInFrames); }
	const f_cnt_t left = clipFrames - frame;
	if (speedOutFrames > 0 && left < speedOutFrames) { speed *= static_cast<double>(std::max<f_cnt_t>(left, 0)) / static_cast<double>(speedOutFrames); }
	return static_cast<float>(std::max(speed, 1.0 / 32.0));
}

namespace
{

bool isOffsetFadePair(const ClipEdits& edits, tick_t lengthTicks)
{
	return edits.fadeInOffsetTicks > 0 && edits.fadeOutOffsetTicks > 0 && edits.fadeInTicks > 0
		&& edits.fadeOutTicks > 0 && edits.fadeOutOffsetTicks < lengthTicks;
}

bool hasValidGap(const ClipEdits& edits, tick_t lengthTicks)
{
	const std::int64_t length = lengthTicks;
	const std::int64_t fadeOutEnd = length - edits.fadeOutOffsetTicks;
	const std::int64_t fadeOutStart = fadeOutEnd - edits.fadeOutTicks;
	const std::int64_t fadeInStart = edits.fadeInOffsetTicks;
	const std::int64_t fadeInEnd = fadeInStart + edits.fadeInTicks;
	return fadeOutStart >= 0 && fadeInStart >= fadeOutEnd && fadeInEnd <= length;
}

ClipEdits clearOffsetFades(ClipEdits edits)
{
	edits.fadeInOffsetTicks = 0;
	edits.fadeOutOffsetTicks = 0;
	edits.fadeOffsetGap = false;
	return edits;
}

ClipEdits clearGapMarker(ClipEdits edits)
{
	edits.fadeOffsetGap = false;
	return edits;
}

} // namespace

ClipEdits withValidOffsetFades(const ClipEdits& edits, tick_t lengthTicks)
{
	const bool hasOffsets = edits.fadeInOffsetTicks > 0 || edits.fadeOutOffsetTicks > 0;
	if (!hasOffsets) { return edits.fadeOffsetGap ? clearGapMarker(edits) : edits; }
	if (!isOffsetFadePair(edits, lengthTicks)) { return clearOffsetFades(edits); }
	if (edits.fadeOffsetGap && hasValidGap(edits, lengthTicks)) { return edits; }
	ClipEdits out = edits;
	out.fadeInOffsetTicks = static_cast<int>(lengthTicks) - edits.fadeOutOffsetTicks;  // where the fade-out ends
	out.fadeOffsetGap = false;
	return out;
}

float clipGainCurveAt(const ClipEdits& rawEdits, tick_t lengthTicks, double tick)
{
	const ClipEdits edits = withValidOffsetFades(rawEdits, lengthTicks);
	const auto length = static_cast<f_cnt_t>(std::max<tick_t>(1, lengthTicks));
	// A tick before the clip's start is not a frame index: casting the negative value to the unsigned
	// f_cnt_t is undefined, and the huge frame that produced fell PAST the fade-in's region, so a fade-in
	// silent at tick 0 read as FULL gain one tick before it. The curve holds the value at the clip's first
	// tick for anything before it - the rule envelopeGainAt follows before its first point, and the clamp
	// every caller of this function already applies.
	const float fade = clipFadeGainAt(static_cast<f_cnt_t>(std::max(0.0, tick)), length, edits.fadeInTicks, edits.fadeOutTicks,
		edits.fadeInShape, edits.fadeOutShape, edits.fadeInOffsetTicks, edits.fadeOutOffsetTicks, edits.fadeOffsetGap);
	return edits.gain * fade * envelopeGainAt(edits, tick);
}

namespace
{

//! The ramp up: the region is the clip's first `fadeInFrames` output frames (after the offset, if any),
//! so its first frame is exactly silent and the frame after the region is exactly 1.
double fadeInFactor(f_cnt_t frame, f_cnt_t fadeInFrames, FadeShape shape, f_cnt_t offsetFrames)
{
	if (fadeInFrames == 0 || frame < offsetFrames || frame - offsetFrames >= fadeInFrames) { return 1.0; }
	return fadeShapeGain(shape, static_cast<double>(frame - offsetFrames) / static_cast<double>(fadeInFrames));
}

//! The ramp down: measured inward from the clip's last output frame (less the offset), so the region is
//! exactly `fadeOutFrames` long and the ramp is monotonic across it. With an offset the frames after the ramp
//! are the unfaded tail; with none, the frames past the end stay silent.
double fadeOutFactor(f_cnt_t frame, f_cnt_t clipFrames, f_cnt_t fadeOutFrames, FadeShape shape, f_cnt_t offsetFrames)
{
	if (fadeOutFrames == 0) { return 1.0; }
	const f_cnt_t end = clipFrames > offsetFrames ? clipFrames - offsetFrames : 0;
	const f_cnt_t start = end > fadeOutFrames ? end - fadeOutFrames : 0;
	if (frame < start || (offsetFrames != 0 && frame >= end)) { return 1.0; }
	const auto remaining = end > frame ? end - frame : 0;
	return fadeShapeGain(shape, static_cast<double>(remaining) / static_cast<double>(fadeOutFrames));
}

} // namespace

float clipFadeGainAt(f_cnt_t frame, f_cnt_t clipFrames,
	f_cnt_t fadeInFrames, f_cnt_t fadeOutFrames,
	FadeShape fadeInShape, FadeShape fadeOutShape,
	f_cnt_t fadeInOffsetFrames, f_cnt_t fadeOutOffsetFrames, bool fadeOffsetGap)
{
	if (clipFrames == 0) { return 1.0f; }
	if (fadeOffsetGap && fadeInOffsetFrames > 0 && fadeOutOffsetFrames > 0)
	{
		const f_cnt_t fadeOutEnd = clipFrames > fadeOutOffsetFrames ? clipFrames - fadeOutOffsetFrames : 0;
		if (frame >= fadeOutEnd && frame < fadeInOffsetFrames) { return 0.0f; }
	}
	double value = 1.0;
	value *= fadeInFactor(frame, fadeInFrames, fadeInShape, fadeInOffsetFrames);
	value *= fadeOutFactor(frame, clipFrames, fadeOutFrames, fadeOutShape, fadeOutOffsetFrames);
	return static_cast<float>(value);
}

namespace
{

//! The pre-faded fade-in at \p clipPos. With no offset it is ONE ramp from preIn frames before the clip to fadeIn
//! frames into it; with one the lead is a ramp of its own before the clip and the in-clip ramp sits at its offset.
double preFadedIn(const PreFadeSpan& span, std::int64_t clipPos, FadeShape shape)
{
	if (span.fadeInOffsetFrames > 0)
	{
		double value = 1.0;
		if (span.preInFrames > 0 && clipPos < 0)
		{
			const std::int64_t into = clipPos + span.preInFrames;
			value *= into <= 0 ? 0.0 : fadeShapeGain(shape, static_cast<double>(into) / static_cast<double>(span.preInFrames));
		}
		return clipPos < 0 ? value : value * fadeInFactor(static_cast<f_cnt_t>(clipPos), static_cast<f_cnt_t>(span.fadeInFrames), shape,
			static_cast<f_cnt_t>(span.fadeInOffsetFrames));
	}
	const std::int64_t inLength = span.preInFrames + span.fadeInFrames;
	const std::int64_t intoIn = clipPos + span.preInFrames;  // frames since the fade-in began
	if (inLength > 0 && intoIn < inLength)
	{
		return intoIn <= 0 ? 0.0 : fadeShapeGain(shape, static_cast<double>(intoIn) / static_cast<double>(inLength));
	}
	return 1.0;
}

//! The pre-faded fade-out at \p clipPos, the mirror of preFadedIn.
double preFadedOut(const PreFadeSpan& span, std::int64_t clipPos, FadeShape shape)
{
	if (span.fadeOutOffsetFrames > 0)
	{
		if (clipPos < span.clipFrames)
		{
			return clipPos < 0 ? 1.0 : fadeOutFactor(static_cast<f_cnt_t>(clipPos), static_cast<f_cnt_t>(span.clipFrames),
				static_cast<f_cnt_t>(span.fadeOutFrames), shape, static_cast<f_cnt_t>(span.fadeOutOffsetFrames));
		}
		const std::int64_t left = span.clipFrames + span.preOutFrames - clipPos;
		if (span.preOutFrames <= 0 || left >= span.preOutFrames) { return 1.0; }
		return left <= 0 ? 0.0 : fadeShapeGain(shape, static_cast<double>(left) / static_cast<double>(span.preOutFrames));
	}
	const std::int64_t outLength = span.fadeOutFrames + span.preOutFrames;
	const std::int64_t left = span.clipFrames + span.preOutFrames - clipPos;  // frames until the fade-out ends
	if (outLength > 0 && left < outLength)
	{
		return left <= 0 ? 0.0 : fadeShapeGain(shape, static_cast<double>(left) / static_cast<double>(outLength));
	}
	return 1.0;
}

} // namespace

float preFadedGainAt(const PreFadeSpan& span, std::int64_t clipPos, FadeShape fadeInShape, FadeShape fadeOutShape)
{
	if (span.fadeOffsetGap && span.fadeInOffsetFrames > 0 && span.fadeOutOffsetFrames > 0)
	{
		const std::int64_t fadeOutEnd = span.clipFrames > span.fadeOutOffsetFrames
			? span.clipFrames - span.fadeOutOffsetFrames : 0;
		if (clipPos >= fadeOutEnd && clipPos < span.fadeInOffsetFrames) { return 0.0f; }
	}
	double value = 1.0;
	value *= preFadedIn(span, clipPos, fadeInShape);
	value *= preFadedOut(span, clipPos, fadeOutShape);
	return static_cast<float>(value);
}

} // namespace lmms
