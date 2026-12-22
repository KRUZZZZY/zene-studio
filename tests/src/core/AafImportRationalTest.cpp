/*
 * AafImportRationalTest.cpp - cluster new-p10-479: what the AAF reader makes of a malformed
 *                             rational (include/AafImport.h, src/core/AafImportRead.cpp).
 *
 * Kept out of AafImportTest.cpp on purpose, the same way that file explains for other splits
 * (tests/CMakeLists.txt: "A separate executable so the file stays inside the new-file cap").
 *
 * The finding said a zero-denominator automation-time rational is turned into NaN by LibAAF,
 * that `std::clamp` keeps the NaN, and that the NaN then becomes an invalid tick in the
 * builder's `std::lround`. This test drives the real readEnvelope() with that input and pins
 * what actually happens: LibAAF's own aafRationalToDouble maps a zero denominator to 0
 * (libaaf/AAFCore.h:681-682) and aafRational_t holds two int32_t (libaaf/AAFTypes.h:128-133),
 * so the model point is finite and inside its contract - a 0..1 fraction and a -60..+24 dB
 * gain - which is exactly what the builder needs to produce a valid tick.
 *
 * It is a characterization test, not the proof of a fix: it passes on the unmodified product.
 * It does fail when the conversion returns NaN instead, which is how the cluster's session
 * checked that it bites ("Actual (ratio(aafRational_t{7, 0})): nan", EXIT=1, with the NaN
 * premise injected into ratio() and reverted afterwards).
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

#include <cmath>

#include "AafImport.h"

// The reader's conversion and envelope walk live in an anonymous namespace, so the one copy of
// AafImportRead.cpp is included here - as AafImportTest.cpp does - with its three exported names
// renamed, so this executable does not define what lmmsobjs already exports.
#if __has_include(<libaaf.h>)
#define ZENE_HAVE_LIBAAF
#define aafImportAvailable aafImportAvailableForRationalTest
#define aafLibraryVersion aafLibraryVersionForRationalTest
#define readAaf readAafForRationalTest
#include "../../../src/core/AafImportRead.cpp"
#undef readAaf
#undef aafLibraryVersion
#undef aafImportAvailable
#undef ZENE_HAVE_LIBAAF
#endif

using namespace lmms;
using namespace lmms::interchange;

#if __has_include(<libaaf.h>)

namespace
{

//! The clip the real reader builds from one automation curve: @a times and @a values hold @a count points.
AafClip envelopeOf(aafRational_t* times, aafRational_t* values, unsigned count)
{
	AafLossReport loss;
	Walk walk{nullptr, nullptr, &loss, {}};
	aafiAudioGain automation{};
	automation.flags = static_cast<unsigned>(AAFI_AUDIO_GAIN_VARIABLE);
	automation.pts_cnt = count;
	automation.time = times;
	automation.value = values;
	AafClip clip;
	readEnvelope(walk, &automation, &clip);
	return clip;
}

} // namespace

#endif

class AafImportRationalTest : public QObject
{
	Q_OBJECT
private slots:
	void aZeroDenominatorRationalReachesTheModelAsZeroNotNaN()
	{
#if __has_include(<libaaf.h>)
		// LibAAF's macro: a zero denominator is 0, not NaN, and two int32 operands cannot overflow a double.
		QCOMPARE(ratio(aafRational_t{7, 0}), 0.0);
		QCOMPARE(ratio(aafRational_t{0, 0}), 0.0);
		QVERIFY(std::isfinite(ratio(aafRational_t{2147483647, 1})));
		QVERIFY(std::isfinite(ratio(aafRational_t{-2147483647, 1})));

		aafRational_t times[2] = {{7, 0}, {1, 1}};   // the finding's input: a zero-denominator automation time
		aafRational_t values[2] = {{1, 0}, {1, 1}};  // and a zero-denominator gain
		const AafClip clip = envelopeOf(times, values, 2);
		QCOMPARE(clip.envelope.size(), 2);
		for (const AafGainPoint& point : clip.envelope)
		{
			QVERIFY(std::isfinite(point.at));             // what std::clamp cannot do for a NaN
			QVERIFY(point.at >= 0.0 && point.at <= 1.0);  // the model's 0..1 fraction contract holds
			QVERIFY(std::isfinite(point.gainDb));
			QVERIFY(point.gainDb >= MinGainPointDb && point.gainDb <= MaxGainPointDb);
		}
		QCOMPARE(clip.envelope[0].at, 0.0);                 // 7/0 reads as 0: the point sits at the clip start
		QCOMPARE(clip.envelope[0].gainDb, MinGainPointDb);  // a 0/0 gain is the -60 dB floor, not a NaN
		QCOMPARE(clip.envelope[1].at, 1.0);                 // and a sound point is untouched
		QCOMPARE(clip.envelope[1].gainDb, 0.0f);            // unity gain
#else
		// A build without LibAAF compiles no reader, so the conversion above does not exist there.
		QVERIFY(!aafImportAvailable());
#endif
	}
};

QTEST_GUILESS_MAIN(AafImportRationalTest)
#include "AafImportRationalTest.moc"
