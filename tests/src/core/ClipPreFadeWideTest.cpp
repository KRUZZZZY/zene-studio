/*
 * ClipPreFadeWideTest.cpp - pre-fade lead/tail tick counts stay wide past INT_MAX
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
 * You should have received a copy of the GNU General Public License
 * along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#include <QtTest>

#include <limits>
#include <memory>
#include <vector>

#include "ClipEdits.h"
#include "ClipPreFades.h"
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

// A 3,000,000-frame buffer at a 1 Hz sample rate. At the maximum project tempo
// one tick spans ~0.00125 source frames, so the frames before/after a trimmed
// window span more than INT_MAX ticks while the buffer itself stays small
// enough to allocate in a test. This reaches the wide tick counts the finding
// names (a >INT_MAX-frame window at a normal rate would need >17 GiB).
std::shared_ptr<const SampleBuffer> wideBuffer()
{
	const std::vector<SampleFrame> data(3000000, SampleFrame(0.5f, 0.5f));
	return std::make_shared<const SampleBuffer>(data.data(), data.size(), 1);
}

} // namespace

class ClipPreFadeWideTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
	}

	void cleanup()
	{
		if (Engine::getSong() != nullptr) { Engine::getSong()->setTempo(DefaultTempo); }
	}

	void cleanupTestCase() { Engine::destroy(); }

	//! The hidden audio before the in-point spans >INT_MAX ticks: the authored
	//! pre-fade (100 ticks) is what plays, not a narrowed/garbage count.
	void leadTicksPastIntMaxDoNotNarrow()
	{
		SampleClip* clip = buildWideClip(2900000, 3000000);
		QVERIFY(clip != nullptr);
		ClipEdits edits;
		edits.preFadeInTicks = 100;
		clip->setClipEdits(edits);
		QVERIFY(prefades::engaged(*clip));
		QVERIFY2(static_cast<double>(clip->sampleWindow().sourceIn) / clip->clipFramesPerTick()
				> static_cast<double>(std::numeric_limits<int>::max()),
			"precondition: the lead spans more than INT_MAX ticks");
		QCOMPARE(prefades::leadTicks(*clip), 100);
		QCOMPARE(prefades::spanStart(*clip).getTicks(), clip->startPosition().getTicks() - 100);
	}

	//! The hidden audio after the clip's end spans >INT_MAX ticks: the authored
	//! pre-fade-out (100 ticks) extends the span, instead of narrowing to 0.
	void tailTicksPastIntMaxDoNotNarrow()
	{
		SampleClip* clip = buildWideClip(0, 1000);
		QVERIFY(clip != nullptr);
		ClipEdits edits;
		edits.preFadeOutTicks = 100;
		clip->setClipEdits(edits);
		QVERIFY(prefades::engaged(*clip));
		QVERIFY2(static_cast<double>(clip->sample().sampleSize()) / clip->clipFramesPerTick()
				> static_cast<double>(std::numeric_limits<int>::max()),
			"precondition: the hidden tail spans more than INT_MAX ticks");
		QCOMPARE(prefades::spanEnd(*clip).getTicks(), clip->endPosition().getTicks() + 100);
	}

	//! The ordinary path, below INT_MAX ticks, is unchanged by the wide clamp.
	void ordinaryLeadTicksAreUnchanged()
	{
		SampleClip* clip = buildWideClip(100000, 200000);
		QVERIFY(clip != nullptr);
		ClipEdits edits;
		edits.preFadeInTicks = 100;
		clip->setClipEdits(edits);
		QVERIFY2(static_cast<double>(clip->sampleWindow().sourceIn) / clip->clipFramesPerTick()
				< static_cast<double>(std::numeric_limits<int>::max()),
			"precondition: the lead is below INT_MAX ticks");
		QCOMPARE(prefades::leadTicks(*clip), 100);
	}

private:
	//! One clip at tick 0, 1000 ticks long, over a 1 Hz / 3,000,000-frame buffer
	//! whose authored window is [sourceIn, sourceOut), at the maximum tempo.
	SampleClip* buildWideClip(f_cnt_t sourceIn, f_cnt_t sourceOut)
	{
		Engine::getSong()->clearProject();
		Engine::getSong()->setTempo(MaxTempo);
		auto* track = new SampleTrack(Engine::getSong());
		auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
		if (clip == nullptr) { return nullptr; }
		clip->setAutoResize(false);
		clip->replaceSample(wideBuffer(), SampleWindow(sourceIn, sourceOut));
		clip->changeLength(TimePos(1000));
		clip->setAutoResize(false);
		return clip;
	}
};

QTEST_MAIN(ClipPreFadeWideTest)
#include "ClipPreFadeWideTest.moc"
