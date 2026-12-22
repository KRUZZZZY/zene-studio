/*
 * PitchTrackGateTest.cpp - cluster new-p10-293: a gate that is not a level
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
/*! Cluster new-p10-293: detectNotes() compared every window's rms against the caller's gate with
 *  `level > gate`. A gate that is not a level - NaN, positive or negative infinity - makes that
 *  comparison false on every window, so the function returned no notes for clearly pitched audio
 *  without saying the gate was unusable. A gate that is not finite now falls back to the documented
 *  default gate (include/PitchTrack.h), while every finite gate - including one below the default -
 *  is still used exactly as the caller gave it. */

#include <QtTest>

#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

#include "PitchTrack.h"

using namespace lmms;

namespace
{
constexpr int rate = 44100;
constexpr float NaN = std::numeric_limits<float>::quiet_NaN();
constexpr float Infinity = std::numeric_limits<float>::infinity();

//! A @a hz sine at @a rate for @a seconds at @a amplitude (0.5 is the tracker's usual test level).
std::vector<float> tone(double hz, double seconds, float amplitude = 0.5f)
{
	std::vector<float> out(static_cast<std::size_t>(rate * seconds));
	for (std::size_t i = 0; i < out.size(); ++i)
	{
		out[i] = amplitude * static_cast<float>(std::sin(2.0 * M_PI * hz * static_cast<double>(i) / rate));
	}
	return out;
}
} // namespace

class PitchTrackGateTest : public QObject
{
	Q_OBJECT

private slots:
	void aNaNGateStillFindsItsNote()
	{
		const std::vector<float> audio = tone(440.0, 1.0);
		QCOMPARE(audio.size(), std::size_t{44100});
		const std::vector<pitchtrack::PitchNote> notes = pitchtrack::detectNotes(audio.data(), audio.size(), rate, NaN);
		QCOMPARE(notes.size(), std::size_t{1});
		QCOMPARE(notes.front().key, 69);
		QCOMPARE(notes.front().end, static_cast<f_cnt_t>(audio.size()));
	}

	void anInfiniteGateFallsBackToTheDefaultGate()
	{
		const std::vector<float> audio = tone(440.0, 1.0);
		const std::vector<pitchtrack::PitchNote> byDefault = pitchtrack::detectNotes(audio.data(), audio.size(), rate);
		QCOMPARE(byDefault.size(), std::size_t{1});
		for (const float gate : {Infinity, -Infinity})
		{
			const std::vector<pitchtrack::PitchNote> notes = pitchtrack::detectNotes(audio.data(), audio.size(), rate, gate);
			QCOMPARE(notes.size(), byDefault.size());
			QCOMPARE(notes.front().key, byDefault.front().key);
			QCOMPARE(notes.front().start, byDefault.front().start);
			QCOMPARE(notes.front().end, byDefault.front().end);
		}
	}

	//! The fallback is the documented default, not "no gate": an rms under that default stays unheard.
	void aNaNGateDoesNotLowerTheLevelBar()
	{
		const std::vector<float> quiet = tone(440.0, 1.0, 0.01f);
		QCOMPARE(quiet.size(), std::size_t{44100});
		QVERIFY(pitchtrack::detectNotes(quiet.data(), quiet.size(), rate).empty());
		QVERIFY(pitchtrack::detectNotes(quiet.data(), quiet.size(), rate, NaN).empty());
	}

	void aNaNGateDoesNotInventNotesInSilence()
	{
		const std::vector<float> silence(44100, 0.f);
		QVERIFY(pitchtrack::detectNotes(silence.data(), silence.size(), rate, NaN).empty());
	}

	//! A finite gate below the default is a level the caller chose: it must not be raised or refused.
	void aFiniteGateBelowTheDefaultIsHonoured()
	{
		const std::vector<float> quiet = tone(440.0, 1.0, 0.01f);
		QVERIFY(pitchtrack::detectNotes(quiet.data(), quiet.size(), rate).empty());
		const std::vector<pitchtrack::PitchNote> notes = pitchtrack::detectNotes(quiet.data(), quiet.size(), rate, 0.005f);
		QCOMPARE(notes.size(), std::size_t{1});
		QCOMPARE(notes.front().key, 69);
	}
};

QTEST_APPLESS_MAIN(PitchTrackGateTest)

#include "PitchTrackGateTest.moc"
