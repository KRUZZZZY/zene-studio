/*
 * ControlSampleGenerateArgsTest.cpp - the arguments sample.generate IGNORES
 *
 * Copyright (2026) Zene Studio contributors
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

// cluster new-p17-25: sample.generate's own description says "frequency (Hz)
// and amplitude (0..1) reach the tone and noise kinds - silence ignores them",
// and SampleOperators.h says the same of generate() ("silence ignores it").
// parseLevel() enforced the 0..1 amplitude range for EVERY kind, so
// `kind: "silence", amplitude: 2` came back InvalidArgs for a value the wave
// never reads. These two slots pin both halves of the contract: silence takes
// the ignored values and produces silence in one undo step, and the three
// kinds that DO scale by amplitude keep the typed refusal without an undo step.
// A second binary because the file-length ratchet is not moved for a fix.

#include <QtTest>

#include <algorithm>
#include <cmath>

#include <QJsonObject>
#include <QString>

#include "Clip.h"
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "ReversibilityTestSupport.h"
#include "SampleClip.h"
#include "SampleFrame.h"
#include "Song.h"

using namespace lmms;
using namespace revtest;

namespace
{

//! The peak magnitude of the clip's SOURCE frames, read from the model: a
//! negative answer means the clip did not resolve, which no caller accepts.
float peakOfClip(const QString& id)
{
	control::ClipRef ref;
	ControlResult error;
	if (!control::resolveClip(id, &ref, &error)) { return -1.0f; }
	auto* clip = dynamic_cast<SampleClip*>(ref.clip);
	if (clip == nullptr) { return -1.0f; }
	const Sample& source = clip->sample();
	float peak = 0.0f;
	for (f_cnt_t i = 0; i < source.sampleSize(); ++i)
	{
		peak = std::max(peak, std::abs(source.data()[i].left()));
		peak = std::max(peak, std::abs(source.data()[i].right()));
	}
	return peak;
}

} // namespace

class ControlSampleGenerateArgsTest : public QObject
{
	Q_OBJECT
private slots:

	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! Silence ignores amplitude and frequency, so an out-of-range pair is a
	//! LEGAL ask: it makes a silent clip in ONE undo step (the undo removes the
	//! clip, and the source it carried is all zeroes).
	void silenceIgnoresTheValuesItDoesNotUse()
	{
		const QString track = addTrack(QStringLiteral("sample"));
		QVERIFY(!track.isEmpty());
		const ControlResult generated = run(QStringLiteral("sample.generate"),
			QJsonObject{{QStringLiteral("track"), track}, {QStringLiteral("position"), 0},
				{QStringLiteral("length"), 192}, {QStringLiteral("kind"), QStringLiteral("silence")},
				{QStringLiteral("frequency"), -5.0},
				{QStringLiteral("amplitude"), 2.0}});
		QVERIFY2(generated.ok, qPrintable(
			QStringLiteral("silence refused values it ignores: ") + generated.errorMessage));
		QCOMPARE(generated.result.value(QStringLiteral("kind")).toString(), QStringLiteral("silence"));
		const QString clip = generated.result.value(QStringLiteral("clip")).toString();
		QCOMPARE(peakOfClip(clip), 0.0f);
		REV_UNDO_OR_FAIL();
		ControlResult error;
		control::ClipRef ref;
		QVERIFY2(!control::resolveClip(clip, &ref, &error), "one undo did not remove the clip");
	}

	//! The three kinds that DO scale by amplitude keep the 0..1 refusal, typed
	//! InvalidArgs naming amplitude, and none of the refusals pushes a step: the
	//! next undo is the track.add, so the track disappearing is the control.
	void theKindsThatScaleByAmplitudeStillRefuseAnOutOfRangeOne()
	{
		const QString track = addTrack(QStringLiteral("sample"));
		QVERIFY(!track.isEmpty());
		for (const QString& kind : {QStringLiteral("tone"), QStringLiteral("white"),
			QStringLiteral("pink")})
		{
			const ControlResult refused = run(QStringLiteral("sample.generate"),
				QJsonObject{{QStringLiteral("track"), track}, {QStringLiteral("position"), 0},
					{QStringLiteral("length"), 192}, {QStringLiteral("kind"), kind},
					{QStringLiteral("amplitude"), 2.0}});
			QCOMPARE(refused.ok, false);
			QCOMPARE(refused.errorKind, ControlErrorKind::InvalidArgs);
			QVERIFY2(refused.errorMessage.contains(QStringLiteral("amplitude")),
				qPrintable(kind + ": " + refused.errorMessage));
		}
		REV_UNDO_OR_FAIL();
		QVERIFY(!hasTrack(track));
	}
};

QTEST_GUILESS_MAIN(ControlSampleGenerateArgsTest)
#include "ControlSampleGenerateArgsTest.moc"
