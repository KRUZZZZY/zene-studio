/*
 * AutomationLatencyRefreshTest.cpp - a clip that arrives is compensated from its first block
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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING);
 * if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 */
/*! Cluster new-p17-228: latency-compensated automation published a clip's upstream latency only from
 *  the 250 ms poll, from setEnabled() and from the project-load hook. A clip created, cloned or given
 *  its target while compensation was on therefore read UNCOMPENSATED until the next poll - the whole
 *  render, when an export starts before it. The clip-edits that change a clip's upstream latency now
 *  publish it themselves; these cases drive the two edits the finding names (a target arriving on a
 *  new clip, and clone()) and hold the off path to its old behaviour. */

#include <QtTest>

#include <cmath>

#include "AutomationClip.h"
#include "AutomationLatency.h"
#include "AutomationTrack.h"
#include "AutomatableModel.h"
#include "EffectChain.h"
#include "Engine.h"
#include "Mixer.h"
#include "PhaseDMixerTestSupport.h"
#include "Song.h"
#include "Track.h"

using namespace lmms;

namespace
{

//! The latency the fixture puts upstream of its target: more than a tick at any supported rate, so the
//! compensated read time is a whole number of ticks away from the drawn one.
constexpr int LatencyFrames = 4000;
//! The drawn ramp: 0 at tick 0, 1 at tick RampTicks. Its value at tick t is t / RampTicks.
constexpr int RampTicks = 192;
//! Where the cases read the curve; well inside the ramp and later than LatencyFrames in ticks.
constexpr int ProbeTick = 96;

MixerChannel* channel(int index) { return Engine::mixer()->mixerChannel(index); }

//! The value the per-tick read gives @a model at song tick @a tick.
float readAt(const AutomatableModel* model, int tick)
{
	return Engine::getSong()->automatedValuesAt(TimePos(tick)).value(const_cast<AutomatableModel*>(model), -1.f);
}

//! A linear 0 -> 1 ramp over [0, RampTicks).
void drawRamp(AutomationClip* clip)
{
	clip->setProgressionType(AutomationClip::ProgressionType::Linear);
	clip->putValue(TimePos(0), 0.f, false);
	clip->putValue(TimePos(RampTicks), 1.f, false);
}

/*! Channel @a strip's insert chain holding a device that reports LatencyFrames, and a target after it:
 *  a parameter on that target sits LatencyFrames deep in the chain, so a clip driving it must read its
 *  curve that far early. */
class LatentTarget
{
public:
	LatentTarget(MixerChannel* strip, int latencyFrames) :
		m_chain(strip->m_fxChain),
		m_latent(new partd::LatentDelayEffect(&m_chain, latencyFrames)),
		m_target(new partd::FixedGainEffect(&m_chain, 1.f, 1.f)),
		m_model(new FloatModel(0.f, 0.f, 1.f, 0.001f, m_target, QStringLiteral("Probe")))
	{
		strip->setInputLatencyFrames(0);  // the device is the only latency upstream of the target
		m_chain.appendEffect(m_latent);
		m_chain.appendEffect(m_target);
	}
	~LatentTarget()
	{
		m_chain.removeEffect(m_target);
		m_chain.removeEffect(m_latent);
		delete m_target;  // and the probe model with it (its QObject child)
		delete m_latent;
	}
	LatentTarget(const LatentTarget&) = delete;
	LatentTarget& operator=(const LatentTarget&) = delete;

	FloatModel* model() const { return m_model; }

private:
	EffectChain& m_chain;
	partd::LatentDelayEffect* m_latent;
	partd::FixedGainEffect* m_target;
	FloatModel* m_model;
};

} // namespace

class AutomationLatencyRefreshTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		partd::initEngine();  // the device stopped: the test sets and reads the PDC values itself
		while (Engine::mixer()->numChannels() <= 3) { Engine::mixer()->createChannel(); }
	}

	void cleanupTestCase()
	{
		AutomationLatency::instance().setEnabled(false);
		partd::destroyEngine();
	}

	//! The target arriving on a new clip publishes that clip's latency: no poll, no explicit refresh.
	void aNewClipsTargetArrivalPublishesItsLatency()
	{
		AutomationLatency& latency = AutomationLatency::instance();
		latency.setEnabled(false);
		LatentTarget target(channel(1), LatencyFrames);
		latency.setEnabled(true);  // on, with no automation clip in the song yet
		auto* track = Track::create(Track::Type::Automation, Engine::getSong());
		auto* clip = dynamic_cast<AutomationClip*>(track->createClip(TimePos(0)));
		drawRamp(clip);
		clip->addObject(target.model());  // the edit that must publish the clip's upstream latency
		const int frames = clip->latencyFrames();
		const float heard = readAt(target.model(), ProbeTick);

		latency.setEnabled(false);
		delete track;

		const float drawn = static_cast<float>(ProbeTick) / static_cast<float>(RampTicks);
		const int lag = AutomationLatency::ticksFor(LatencyFrames, Engine::framesPerTick());
		const float expected = static_cast<float>(ProbeTick - lag) / static_cast<float>(RampTicks);
		QVERIFY2(lag >= 1, "the fixture's latency is shorter than one tick");
		QVERIFY2(static_cast<float>(ProbeTick - lag) > 0.f, "the probe tick is inside the compensation window");
		QVERIFY2(std::abs(drawn - expected) > 0.05f, "the compensated read is distinguishable from the drawn one");
		QCOMPARE(frames, LatencyFrames);
		QVERIFY2(std::abs(heard - expected) < 0.01f,
			qPrintable(QStringLiteral("heard %1 at tick %2, expected the curve at tick %3 (%4)")
				.arg(heard).arg(ProbeTick).arg(ProbeTick - lag).arg(expected)));
	}

	//! A clone starts with its source's latency, not with 0 until the next poll.
	void aClonedClipStartsWithItsSourcesLatency()
	{
		AutomationLatency& latency = AutomationLatency::instance();
		latency.setEnabled(false);
		LatentTarget target(channel(2), LatencyFrames);
		auto* track = Track::create(Track::Type::Automation, Engine::getSong());
		auto* source = dynamic_cast<AutomationClip*>(track->createClip(TimePos(0)));
		drawRamp(source);
		source->addObject(target.model());
		latency.setEnabled(true);  // the source's latency is published here
		const int sourceFrames = source->latencyFrames();
		Clip* copy = source->clone();  // the copy lands on the source's track, carrying its targets
		auto* clone = dynamic_cast<AutomationClip*>(copy);
		const int cloneFrames = clone == nullptr ? -2 : clone->latencyFrames();

		latency.setEnabled(false);
		delete track;  // and the source and the clone on it

		QVERIFY(copy != nullptr);
		QCOMPARE(sourceFrames, LatencyFrames);
		QCOMPARE(cloneFrames, LatencyFrames);
	}

	//! With compensation off a clip edit publishes nothing: the read is where the curve is drawn, as before.
	void compensationOffPublishesNoLatency()
	{
		AutomationLatency& latency = AutomationLatency::instance();
		latency.setEnabled(false);
		LatentTarget target(channel(3), LatencyFrames);
		auto* track = Track::create(Track::Type::Automation, Engine::getSong());
		auto* clip = dynamic_cast<AutomationClip*>(track->createClip(TimePos(0)));
		drawRamp(clip);
		clip->addObject(target.model());
		const int frames = clip->latencyFrames();
		const float heard = readAt(target.model(), ProbeTick);
		const Clip* copy = clip->clone();
		auto* cloned = dynamic_cast<const AutomationClip*>(copy);
		const int cloneFrames = cloned == nullptr ? -2 : cloned->latencyFrames();
		const bool persisted = latency.shouldPersist();

		delete track;

		const float drawn = static_cast<float>(ProbeTick) / static_cast<float>(RampTicks);
		QCOMPARE(frames, 0);
		QCOMPARE(cloneFrames, 0);
		QVERIFY(!persisted);
		QVERIFY2(std::abs(heard - drawn) < 0.01f,
			qPrintable(QStringLiteral("heard %1 at tick %2, expected the drawn curve %3")
				.arg(heard).arg(ProbeTick).arg(drawn)));
	}
};

QTEST_MAIN(AutomationLatencyRefreshTest)
#include "AutomationLatencyRefreshTest.moc"
