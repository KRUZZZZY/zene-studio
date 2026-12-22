/*! SampleAccurateAutomationTest.cpp - feature-list row 9 / board task #646:
 *  sample-accurate automation, measured rather than asserted.
 *
 *  THE MEASUREMENT. `AutomatableModel::valueBuffer()` is the per-sample buffer the
 *  audio path multiplies with (MixerChannel::updatePostFaderBuffer, the fx chains).
 *  Before this feature it was an interpolation from the value the previous block
 *  ended on to the value this block's first tick applied: a whole-block smear, and
 *  a block LATE. This file renders real blocks through `Song::processNextBuffer()`
 *  - the entry AudioEngine::renderStageNoteSetup() calls on the render thread, with
 *  the dummy device stopped so one thread walks the song - and compares that buffer
 *  with the curve the clip holds, at every frame of every block:
 *
 *   * in `sample` mode the deviation is inside tolerance and the value MOVES
 *     inside the block, on the frame the curve moves on;
 *   * the SAME run in `block` mode reports the smear, which is what makes the
 *     first claim non-vacuous - a regression to the block-quantised behaviour
 *     fails this file;
 *   * the ramp builder is checked directly, for both progression types;
 *   * the ramp path allocates nothing over 64 blocks (AllocationProbe.h), and a
 *     full ramp REFUSES a knot rather than growing.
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

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

#include <QDomDocument>
#include <QJsonObject>
#include <QString>

#include "AllocationProbe.h"
#include "AutomatableModel.h"
#include "AutomationClip.h"
#include "AutomationRamp.h"
#include "ControlAutomationSupport.h"
#include "ControlDeviceSupport.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "PatternStore.h"
#include "ProjectJournal.h"
#include "RackTestSupport.h"
#include "Song.h"
#include "Track.h"
#include "TrackContainer.h"

using namespace lmms;
using namespace racktest;

namespace
{

//! One evidence line, flushed: the tests print what they measured.
void evidence(const char* label, const QString& detail)
{
	std::fprintf(stdout, "AUTOMATION_EVIDENCE %s %s\n", label, detail.toUtf8().constData());
	std::fflush(stdout);
}

//! The curve every rig here is driven with, in the MODEL's own unit (the rack
//! fixture's fx-0 Gain parameter, range 0..100).
struct CurveNode
{
	double ticks;
	double value;
};

/*! A node on EVERY tick of the measured window, and that density is the whole
 *  point: a block here is 256 frames (one audio period) and a tick is
 *  55125 / BPM frames (Engine::framesPerTick), so a block is SHORTER than a
 *  tick. The first version of this curve (nodes on ticks 0 / 24 / 48 / 72) is
 *  therefore FLAT inside every block it is measured against, and a flat block
 *  cannot tell a sample-accurate ramp from a block-quantised one - the
 *  measurement would pass while proving nothing, and its own control half
 *  (block mode must measure far worse) could not fail it. */
const std::vector<CurveNode> kCurve{{0.0, 20.0}, {1.0, 80.0}, {2.0, 35.0}, {3.0, 95.0},
	{4.0, 50.0}, {5.0, 10.0}, {6.0, 70.0}, {7.0, 25.0}, {8.0, 60.0}, {9.0, 40.0},
	{10.0, 85.0}, {11.0, 30.0}, {12.0, 55.0}};

//! @a discrete picks the shape: Discrete HOLDS a node's value until the next node
//! (the engine's default, and what `automation.add_point` writes), Linear moves
//! along the straight line between two of them.
double curveModelValue(const std::vector<CurveNode>& nodes, double relTicks, bool discrete)
{
	if (nodes.empty()) { return 0.0; }
	if (relTicks <= nodes.front().ticks) { return nodes.front().value; }
	for (std::size_t i = 1; i < nodes.size(); ++i)
	{
		if (relTicks <= nodes[i].ticks)
		{
			const CurveNode& a = nodes[i - 1];
			const CurveNode& b = nodes[i];
			if (discrete) { return a.value; }
			const double span = b.ticks - a.ticks;
			return span <= 0.0 ? b.value
				: a.value + (relTicks - a.ticks) / span * (b.value - a.value);
		}
	}
	return nodes.back().value;
}

//! The fixture's channel as the SURFACE spells it: "ch-<n>", where n is the
//! channel OBJECT's id (MixerChannel::id(), SPEC-stable-ids.md slice 2), not its
//! INDEX in the mixer.
//!
//! kChannel is the index the shared rack fixture builds with
//! (RackTestSupport.h: `mixer->mixerChannel(kChannel)`), and the two numbers are
//! different things: an index is a position in the mixer, an id is
//! `ProjectIds::allocate()`d at construction and shared with the track, clip, note
//! and effect ids (src/core/Mixer.cpp, MixerChannel's m_id). They happen to
//! coincide on some trees and not on others, so the test ASKS THE ENGINE for the
//! channel it built - the same object the fixture appended the effect to - instead
//! of assuming the two are equal.
QString channelIdOf()
{
	Mixer* mixer = Engine::mixer();
	MixerChannel* channel = mixer == nullptr ? nullptr : mixer->mixerChannel(kChannel);
	return QStringLiteral("ch-")
		+ QString::number(channel == nullptr ? kChannel : channel->id());
}

//! The channel's own fx-chain device under test: the ONE effect the shared rack
//! fixture put on the channel's effect chain (RackTestSupport.h,
//! initRackFixture). nullptr rather than a guess when it is not what the fixture
//! built.
Effect* channelDevice()
{
	ControlTarget target;
	ControlResult error;
	if (!resolveControlTarget(channelIdOf(), &target, &error)) { return nullptr; }
	if (target.chain == nullptr || target.chain->effects().empty()) { return nullptr; }
	return target.chain->effects().front();
}

/*! One of the channel's own fx-chain parameters, by display name: the model the
 *  audio path reads and the id the surface addresses, resolved through the same
 *  resolver the commands use.
 *
 *  THE DEVICE ID IS ASKED OF THE ENGINE, never spelled "fx-0". An Effect's id is
 *  `ProjectIds::allocate()`d in its constructor (SPEC-stable-ids.md slice 2,
 *  src/core/Effect.cpp:56; the counter is shared with the channel, track, clip
 *  and note ids), so the literal "fx-0" is a property of ONE process's
 *  allocation order - every channel, track and clip built before this effect
 *  takes a number - and not a property of the surface. The parameter is pinned
 *  to that same device's own children as well, so a "Gain" some other device
 *  exposes could not be mistaken for the fixture's.
 */
bool channelParameterNamed(const QString& displayName, control::AutomationParameter* out, QString* why)
{
	ControlTarget target;
	ControlResult error;
	if (!resolveControlTarget(channelIdOf(), &target, &error))
	{
		*why = error.errorMessage;
		return false;
	}
	Effect* const device = channelDevice();
	if (device == nullptr)
	{
		*why = QStringLiteral("the channel carries no device: the fixture's effect is not there");
		return false;
	}
	const QString deviceId = control::effectIdOf(device);
	const QList<AutomatableModel*> own =
		device->findChildren<AutomatableModel*>(QString(), Qt::FindChildrenRecursively);
	for (const control::AutomationParameter& candidate : control::automationParameters(target))
	{
		if (candidate.pluginId == deviceId && candidate.model != nullptr
			&& candidate.model->displayName() == displayName
			&& own.contains(candidate.model))
		{
			*out = candidate;
			return true;
		}
	}
	*why = QStringLiteral("the channel's %1 effect exposes no parameter named %2")
		.arg(deviceId, displayName);
	return false;
}

//! The channel's fx-chain Gain parameter, the model most of these tests drive.
bool channelGainParameter(control::AutomationParameter* out, QString* why)
{
	return channelParameterNamed(QStringLiteral("Gain"), out, why);
}

//! Invoke a command through the registry, exactly as the socket does.
ControlResult run(const QString& id, const QJsonObject& args = QJsonObject())
{
	return ControlRegistry::instance()->invoke(id, args);
}
//! The arguments automation.ramp_set takes, for one parameter and mode.
QJsonObject rampArgs(const QString& parameterId, const QString& mode)
{
	return QJsonObject{{QStringLiteral("track"), channelIdOf()},
		{QStringLiteral("parameter"), parameterId},
		{QStringLiteral("mode"), mode}};
}

bool setMode(const QString& parameterId, const QString& mode, ControlResult* result)
{
	*result = run(QStringLiteral("automation.ramp_set"), rampArgs(parameterId, mode));
	return result->ok;
}

//! The mode automation.ramp_get reports for @a parameterId, or "<absent>".
QString reportedMode(const QString& parameterId)
{
	const ControlResult listed = run(QStringLiteral("automation.ramp_get"), QJsonObject());
	if (!listed.ok) { return QStringLiteral("<get failed>"); }
	for (const QJsonValue& value : listed.result.value(QStringLiteral("parameters")).toArray())
	{
		const QJsonObject entry = value.toObject();
		if (entry.value(QStringLiteral("parameter")).toString() == parameterId)
		{
			return entry.value(QStringLiteral("mode")).toString();
		}
	}
	return QStringLiteral("<absent>");
}

//! Whether automation.ramp_get lists @a parameterId in @a mode.
bool reportedInMode(const QString& parameterId, const QString& mode)
{
	const ControlResult listed = run(QStringLiteral("automation.ramp_get"), QJsonObject());
	if (!listed.ok) { return false; }
	for (const QJsonValue& value : listed.result.value(QStringLiteral("parameters")).toArray())
	{
		const QJsonObject entry = value.toObject();
		if (entry.value(QStringLiteral("parameter")).toString() == parameterId
			&& entry.value(QStringLiteral("mode")).toString() == mode)
		{
			return true;
		}
	}
	return false;
}

//! Write kCurve into the parameter's clip through the commands a client uses.
bool writeCurveThroughTheSurface(const QString& parameterId, QString* why)
{
	for (const CurveNode& node : kCurve)
	{
		const ControlResult added = run(QStringLiteral("automation.add_point"),
			QJsonObject{{QStringLiteral("track"), channelIdOf()},
				{QStringLiteral("parameter"), parameterId},
				{QStringLiteral("ticks"), node.ticks},
				{QStringLiteral("value"), node.value}});
		if (!added.ok)
		{
			*why = QStringLiteral("automation.add_point refused tick %1: %2")
				.arg(node.ticks).arg(added.errorMessage);
			return false;
		}
	}
	return true;
}

/*! An automation clip on a track of the PATTERN store - the state a project gives a
 *  pattern-internal automation, and the state the loader builds (`automationTracks()`
 *  walks the song's tracks AND the pattern store's, ControlAutomationSupport.cpp:218).
 *  It carries, as the stored values the model reads, the same curve the surface writes.
 *
 *  The clip is addressed by the parameter it drives, so `automation.ramp_get` and
 *  `automation.ramp_set` find it through the SAME `existingAutomationClip()` lookup
 *  (no song-track clip may hold @a model, or that one wins).
 */
AutomationClip* patternAutomationClip(AutomatableModel* model, QString* why)
{
	Track* track = Track::create(Track::Type::Automation, Engine::patternStore());
	if (track == nullptr)
	{
		*why = QStringLiteral("the engine could not create an automation track in the pattern store");
		return nullptr;
	}
	AutomationClip* clip = dynamic_cast<AutomationClip*>(track->createClip(TimePos(0)));
	if (clip == nullptr)
	{
		*why = QStringLiteral("the pattern automation track created no AutomationClip");
		return nullptr;
	}
	clip->addObject(model);
	for (const CurveNode& node : kCurve)
	{
		clip->putValue(TimePos(node.ticks), model->inverseScaledValue(node.value), false, true);
	}
	return clip;
}

//! What a run measured: the largest distance between the audio path's own value
//! and the curve, the frames outside tolerance, and the first frame that moved.
struct Measurement
{
	double maxDeviation = 0.0;
	int framesOffCurve = 0;
	int frames = 0;
	int firstMoveFrame = -1;
	double atTick = 0.0;
};

/*! Render @a periods blocks from the song's start and measure EVERY one of them
 *  against the curve, so the run need not guess which block holds a node.
 */
Measurement measureRender(Song* song, AutomationClip* clip, AutomatableModel* model,
	int periods, bool discrete, double tolerance)
{
	song->stop();
	song->playSong();
	song->getTimeline().setTicks(0);

	const double framesPerTick = static_cast<double>(Engine::framesPerTick());
	const double clipStart = static_cast<double>(clip->startPosition().getTicks());

	Measurement total;
	for (int period = 0; period < periods; ++period)
	{
		const double startTicks = static_cast<double>(song->getPlayPos().getTicks());
		const int frameOffset = static_cast<int>(song->getTimeline().frameOffset());
		// ONE rendered block is ONE period, and the engine says so itself: this
		// is the call AudioEngine makes per render stage (AudioEngine.cpp:467).
		// The device thread is stopped in this fixture, so nothing else makes it,
		// and AutomatableModel::automationRamp() - "was a ramp published TO THIS
		// PERIOD" - would answer about a STALE period without it.
		AutomatableModel::incrementPeriodCounter();
		song->processNextBuffer();

		// The per-sample source the audio path reads. nullptr means the engine
		// has no sample-exact data and a consumer uses the static value(), which
		// is what this measures instead - the real path either way.
		ValueBuffer* buffer = model->valueBuffer();
		const float staticValue = model->value<float>();
		const int blockFrames = buffer != nullptr ? buffer->length()
			: static_cast<int>(Engine::audioEngine()->framesPerPeriod());
		const double first = buffer != nullptr ? static_cast<double>(buffer->value(0))
			: static_cast<double>(staticValue);

		int moveFrame = -1;
		int offCurve = 0;
		double worst = 0.0;
		for (int f = 0; f < blockFrames; ++f)
		{
			const double relTicks = startTicks - clipStart
				+ (static_cast<double>(frameOffset) + f) / framesPerTick;
			const double got = buffer != nullptr ? static_cast<double>(buffer->value(f))
				: static_cast<double>(staticValue);
			const double deviation =
				std::fabs(got - curveModelValue(kCurve, relTicks, discrete));
			if (f > 0 && moveFrame < 0 && std::fabs(got - first) > tolerance) { moveFrame = f; }
			if (deviation > worst) { worst = deviation; }
			if (deviation > tolerance) { ++offCurve; }
		}

		total.frames += blockFrames;
		total.framesOffCurve += offCurve;
		if (worst > total.maxDeviation) { total.maxDeviation = worst; total.atTick = startTicks; }
		if (total.firstMoveFrame < 0
			|| (moveFrame >= 0 && moveFrame < total.firstMoveFrame))
		{
			total.firstMoveFrame = moveFrame;
		}
	}
	return total;
}

QString describe(const char* label, const Measurement& m)
{
	return QStringLiteral("%1 frames=%2 max_deviation=%3 (tick %4) off_curve=%5 move_frame=%6")
		.arg(QString::fromLatin1(label)).arg(m.frames).arg(m.maxDeviation, 0, 'g', 6)
		.arg(m.atTick, 0, 'f', 0).arg(m.framesOffCurve).arg(m.firstMoveFrame);
}

//! Invoke automation.mode_set - the AutomatableModel::AutomationMode half
//! (off/read/touch/latch/write). NOT the clip's sample-accuracy flag, which is
//! what `setMode` above sets through automation.ramp_set.
bool setAutomationMode(const QString& parameterId, const QString& mode, ControlResult* result)
{
	*result = run(QStringLiteral("automation.mode_set"),
		QJsonObject{{QStringLiteral("track"), channelIdOf()},
			{QStringLiteral("parameter"), parameterId},
			{QStringLiteral("mode"), mode}});
	return result->ok;
}

/*! What a run measured about the SAMPLE-ACCURATE RAMP itself: how many of the
 *  rendered periods had a ramp published to the model, and the largest move the
 *  per-sample buffer made inside one block.
 *
 *  `automatableModel->automationRamp()` is the engine's own answer to "was this
 *  parameter sample-accurately automated for the period being rendered" - the
 *  same predicate valueBuffer() uses to decide the per-sample path, so reading
 *  it is reading the engine, not a test-side mirror of it.
 */
struct RampObservation
{
	int periods = 0;
	int periodsWithRamp = 0;
	double maxMoveInsideBlock = 0.0;
};

RampObservation observeRamp(Song* song, AutomatableModel* model, int periods)
{
	song->stop();
	song->playSong();
	song->getTimeline().setTicks(0);
	RampObservation out;
	for (int period = 0; period < periods; ++period)
	{
		// The same per-render-stage call as in measureRender above, and it is
		// LOAD-BEARING here: observation is "did the publish happen for THIS
		// period", so without the increment a ramp published in an earlier period
		// still counts as current and the Off half would read 4 of 4 for a ramp
		// that was never published under Off at all.
		AutomatableModel::incrementPeriodCounter();
		song->processNextBuffer();
		++out.periods;
		if (model->automationRamp() != nullptr) { ++out.periodsWithRamp; }
		ValueBuffer* buffer = model->valueBuffer();
		if (buffer == nullptr) { continue; }
		const double first = static_cast<double>(buffer->value(0));
		for (int f = 1; f < buffer->length(); ++f)
		{
			const double move = std::fabs(static_cast<double>(buffer->value(f)) - first);
			if (move > out.maxMoveInsideBlock) { out.maxMoveInsideBlock = move; }
		}
	}
	song->stop();
	return out;
}

QString describeRamp(const RampObservation& o)
{
	return QStringLiteral("periods=%1 with_ramp=%2 max_move_inside_block=%3")
		.arg(o.periods).arg(o.periodsWithRamp).arg(o.maxMoveInsideBlock, 0, 'g', 6);
}

//! The tolerance, in the gain model's own unit (range 0..100). A knot is written
//! on the frame the boundary falls on, so a Discrete step and a Linear slope both
//! reproduce exactly: this is slack for float round-off, while the block-quantised
//! render misses by tens of units because it carries a whole block's lag.
constexpr double kTolerance = 0.25;

} // namespace

class SampleAccurateAutomationTest : public QObject
{
	Q_OBJECT

private slots:

	void initTestCase()
	{
		QString why;
		QVERIFY2(initRackFixture(&why), qPrintable(why));
		/*! THE TEMPO IS PART OF THE FIXTURE. At the shipped 140 BPM a tick is
		 *  55125/140 = 394 frames and a 256-frame block spans 0.65 of one, so a
		 *  block contains NO tick boundary and the sample-accurate ramp has
		 *  nothing inside a block to carry - every measurement in this file
		 *  would then be flat and both the claim and its control would be
		 *  vacuous. 200 BPM puts a boundary inside a block (55125/200 = 276
		 *  frames per tick against a 256-frame block and the 37-frame offset
		 *  the ramp slot uses). */
		Engine::getSong()->setTempo(200);
	}

	void cleanupTestCase() { teardownRackFixture(); }

	//! A creation action must redo the track and point it undid, as its reversible transaction promises.
	void aCreatedAutomationPointSurvivesUndoAndRedo()
	{
		control::AutomationParameter gain;
		QString why;
		QVERIFY2(channelGainParameter(&gain, &why), qPrintable(why));
		QVERIFY(control::existingAutomationClip(gain.model) == nullptr);
		const tick_t ticks = 96;
		const float value = 73.25f;
		const float storedValue = gain.model->inverseScaledValue(value);
		const ControlResult added = run(QStringLiteral("automation.add_point"),
			QJsonObject{{QStringLiteral("track"), channelIdOf()}, {QStringLiteral("parameter"), gain.id()},
				{QStringLiteral("ticks"), static_cast<double>(ticks)}, {QStringLiteral("value"), static_cast<double>(value)}});
		QVERIFY2(added.ok, qPrintable(added.errorMessage));
		QVERIFY(added.result.value(QStringLiteral("created_automation_track")).toBool());

		const ControlResult undone = run(QStringLiteral("control.undo"));
		QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
		QVERIFY(control::existingAutomationClip(gain.model) == nullptr);

		const ControlResult redone = run(QStringLiteral("control.redo"));
		QVERIFY2(redone.ok, qPrintable(redone.errorMessage));
		QVERIFY(redone.result.value(QStringLiteral("redone")).toBool());
		AutomationClip* restored = control::existingAutomationClip(gain.model);
		QVERIFY(restored != nullptr);
		QVERIFY(restored->getTimeMap().contains(static_cast<int>(ticks)));
		QCOMPARE(restored->getTimeMap().value(static_cast<int>(ticks)).getOutValue(), storedValue);

		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(control::existingAutomationClip(gain.model) == nullptr);
	}

	//! THE LOAD-BEARING CASE, with its own negative control in the same run.
	void theAudioPathFollowsTheCurveInsideTheBlock()
	{
		control::AutomationParameter gain;
		QString why;
		QVERIFY2(channelGainParameter(&gain, &why), qPrintable(why));
		QVERIFY2(writeCurveThroughTheSurface(gain.id(), &why), qPrintable(why));

		AutomationClip* clip = control::existingAutomationClip(gain.model);
		QVERIFY(clip != nullptr);
		QVERIFY2(clip->hasAutomation(), "the clip the surface just wrote holds no automation");

		ControlResult result;
		QVERIFY2(setMode(gain.id(), QStringLiteral("sample"), &result),
			qPrintable(result.errorMessage));
		const int periods = 8;
		const Measurement sample = measureRender(Engine::getSong(), clip, gain.model,
			periods, true, kTolerance);
		evidence("sample-mode", describe("sample", sample));

		QVERIFY2(sample.frames == periods * static_cast<int>(Engine::audioEngine()->framesPerPeriod()),
			"the measured blocks are not eight audio periods");
		QVERIFY2(sample.maxDeviation <= kTolerance,
			qPrintable(QStringLiteral("the audio path does not carry the curve at sample ")
				+ QStringLiteral("precision: ") + describe("sample", sample)));
		QVERIFY2(sample.framesOffCurve == 0, qPrintable(describe("sample", sample)));
		QVERIFY2(sample.firstMoveFrame > 0,
			"the per-sample value never moved inside a block, so it is not a ramp");

		// The control: the identical run, block-quantised, must measure far worse
		// than this one - or the claim above is vacuous.
		QVERIFY2(setMode(gain.id(), QStringLiteral("block"), &result),
			qPrintable(result.errorMessage));
		const Measurement block = measureRender(Engine::getSong(), clip, gain.model,
			periods, true, kTolerance);
		evidence("block-mode", describe("block", block));

		QVERIFY2(block.maxDeviation > 10.0 * sample.maxDeviation,
			qPrintable(QStringLiteral("the measurement cannot tell the block-quantised render ")
				+ QStringLiteral("from the sample-accurate one - the claim above would be ")
				+ QStringLiteral("vacuous: ") + describe("block", block)));
	}

	//! The ramp builder itself, against the curve, at every frame of a block
	//! whose start is deliberately inside a tick (37 frames into tick 10).
	void theRampReproducesTheCurveAtEveryFrame()
	{
		control::AutomationParameter gain;
		QString why;
		QVERIFY2(channelGainParameter(&gain, &why), qPrintable(why));
		QVERIFY2(writeCurveThroughTheSurface(gain.id(), &why), qPrintable(why));

		AutomationClip* clip = control::existingAutomationClip(gain.model);
		QVERIFY(clip != nullptr);

		const f_cnt_t frames = Engine::audioEngine()->framesPerPeriod();
		const double framesPerTick = static_cast<double>(Engine::framesPerTick());
		for (const bool discrete : {true, false})
		{
			clip->setProgressionType(discrete ? AutomationClip::ProgressionType::Discrete
				: AutomationClip::ProgressionType::Linear);
			AutomationRamp ramp;
			clip->writeBlockRamp(ramp, TimePos(10), frames, framesPerTick, 37);

			QVERIFY2(ramp.knotCount() > 2, "a multi-tick block produced no knots");
			QCOMPARE(ramp.refusals(), std::uint32_t{0});
			QVERIFY(ramp.sampleAccurate());
			QCOMPARE(ramp.frames(), frames);

			double worst = 0.0;
			for (f_cnt_t f = 0; f < frames; ++f)
			{
				const double relTicks = 10.0 + (37.0 + static_cast<double>(f)) / framesPerTick;
				// The ramp carries the clip's STORED value, so the reference goes
				// through the same inverse scaling the command used.
				const double expected = static_cast<double>(gain.model->inverseScaledValue(
					static_cast<float>(curveModelValue(kCurve, relTicks, discrete))));
				worst = std::max(worst,
					std::fabs(expected - static_cast<double>(ramp.valueAt(f))));
			}
			evidence(discrete ? "ramp-versus-curve-discrete" : "ramp-versus-curve-linear",
				QStringLiteral("knots=%1 frames=%2 max_deviation=%3")
					.arg(ramp.knotCount()).arg(frames).arg(worst, 0, 'g', 6));
			QVERIFY2(worst <= 1.0e-4, qPrintable(QStringLiteral("max deviation %1 stored units")
				.arg(worst, 0, 'g', 6)));
		}
	}

	/*! A block that sits entirely BEFORE the clip's first point must read the
	 *  clip's value there, not step off the node map: `rampValueAt` used to take
	 *  `std::prev(upperBound(ticks))` without asking whether that iterator was
	 *  `begin()`. The tick-0 node is removed through the surface, so the first
	 *  node really is at tick 10 and every tick of this block precedes it -
	 *  which is the shape a user builds by deleting the first point. Q050-037:
	 *  that pre-first value is the parameter's authored initial value, not 0. */
	void aBlockBeforeTheFirstPointReadsThePreFirstValue()
	{
		control::AutomationParameter gain;
		QString why;
		QVERIFY2(channelGainParameter(&gain, &why), qPrintable(why));
		QVERIFY2(writeCurveThroughTheSurface(gain.id(), &why), qPrintable(why));

		const ControlResult removed = run(QStringLiteral("automation.remove_point"),
			QJsonObject{{QStringLiteral("track"), channelIdOf()},
				{QStringLiteral("parameter"), gain.id()},
				{QStringLiteral("ticks"), 0}});
		QVERIFY2(removed.ok, qPrintable(removed.errorMessage));

		AutomationClip* clip = control::existingAutomationClip(gain.model);
		QVERIFY(clip != nullptr);
		clip->setProgressionType(AutomationClip::ProgressionType::Discrete);

		// The authored initial value, inverse-scaled into the domain the map stores.
		const float expected = gain.model->inverseScaledValue(gain.model->initValue<float>());
		QVERIFY2(expected != 0.0f,
			"the fixture's parameter has no non-zero initial value, so this would pass vacuously");

		const f_cnt_t frames = Engine::audioEngine()->framesPerPeriod();
		const double framesPerTick = static_cast<double>(Engine::framesPerTick());
		AutomationRamp ramp;
		// The clip's own start: a block is SHORTER than one tick at this tempo,
		// so every frame of it lies before the first node at tick 10.
		clip->writeBlockRamp(ramp, clip->startPosition(), frames, framesPerTick, 0);
		evidence("ramp-before-first-point",
			QStringLiteral("knots=%1 refusals=%2 value@0=%3 expected=%4")
				.arg(ramp.knotCount()).arg(ramp.refusals()).arg(ramp.valueAt(0), 0, 'g', 6)
				.arg(expected, 0, 'g', 6));
		QCOMPARE(ramp.refusals(), std::uint32_t{0});

		// Before the first node no segment has started: the clip's value there is
		// the one valueAt(TimePos) returns, so the whole block must hold it.
		for (f_cnt_t f = 0; f < frames; ++f)
		{
			QVERIFY2(ramp.valueAt(f) == expected,
				qPrintable(QStringLiteral("frame %1 of a block entirely before the first point "
					"reads %2, not the parameter's initial value %3")
					.arg(f).arg(ramp.valueAt(f), 0, 'g', 6).arg(expected, 0, 'g', 6)));
		}
		QCOMPARE(clip->valueAt(TimePos(0)), expected);
	}

	/*! A Discrete step that lands EXACTLY on a sample must be HELD until that
	 *  sample. floor(knotFrame) and ceil(knotFrame) are the same frame then, so
	 *  both knots used to carry the value going OUT and the ramp interpolated
	 *  into the step over the frames before it. */
	void aDiscreteStepOnAnExactSampleIsHeldUntilThatSample()
	{
		control::AutomationParameter gain;
		QString why;
		QVERIFY2(channelGainParameter(&gain, &why), qPrintable(why));
		QVERIFY2(writeCurveThroughTheSurface(gain.id(), &why), qPrintable(why));

		AutomationClip* clip = control::existingAutomationClip(gain.model);
		QVERIFY(clip != nullptr);
		clip->setProgressionType(AutomationClip::ProgressionType::Discrete);

		// An integer frames-per-tick puts every tick boundary exactly ON a
		// sample - the case floor == ceil.
		constexpr double kFramesPerTick = 4.0;
		constexpr f_cnt_t kFrames = 16;
		AutomationRamp ramp;
		clip->writeBlockRamp(ramp, clip->startPosition(), kFrames, kFramesPerTick, 0);
		evidence("discrete-step-exact-frame",
			QStringLiteral("knots=%1 refusals=%2 value@3=%3 value@4=%4")
				.arg(ramp.knotCount()).arg(ramp.refusals())
				.arg(ramp.valueAt(3), 0, 'g', 6).arg(ramp.valueAt(4), 0, 'g', 6));
		QCOMPARE(ramp.refusals(), std::uint32_t{0});

		// kCurve carries a node on EVERY tick, so the value a Discrete clip holds
		// over tick i is node i's stored value, and the step must appear exactly
		// at the frame the boundary falls on.
		for (std::size_t tick = 0; tick * kFramesPerTick < kFrames; ++tick)
		{
			const double stored = static_cast<double>(gain.model->inverseScaledValue(
				static_cast<float>(kCurve[tick].value)));
			const f_cnt_t first = static_cast<f_cnt_t>(tick * kFramesPerTick);
			const f_cnt_t last = std::min<f_cnt_t>(first + static_cast<f_cnt_t>(kFramesPerTick) - 1,
				kFrames - 1);
			for (f_cnt_t f = first; f <= last; ++f)
			{
				QVERIFY2(std::fabs(static_cast<double>(ramp.valueAt(f)) - stored) <= 1.0e-4,
					qPrintable(QStringLiteral("frame %1 of tick %2 reads %3, the clip holds %4: "
						"the step was smeared instead of held")
						.arg(f).arg(tick).arg(ramp.valueAt(f), 0, 'g', 6).arg(stored, 0, 'g', 6)));
			}
		}
	}

	/*! A step that lands BETWEEN two samples must hold the old value on the
	 *  sample before it. The frame before a boundary is written only when it is
	 *  past frame 1, so for a boundary at frame 1.3 that knot was missing: the
	 *  ramp ran from frame 0 straight to frame 2 and read a value halfway up the
	 *  step at frame 1, on a clip that HOLDS until the boundary. */
	void aDiscreteStepBetweenSamplesIsHeldOnTheSampleBeforeIt()
	{
		control::AutomationParameter gain;
		QString why;
		QVERIFY2(channelGainParameter(&gain, &why), qPrintable(why));
		QVERIFY2(writeCurveThroughTheSurface(gain.id(), &why), qPrintable(why));

		AutomationClip* clip = control::existingAutomationClip(gain.model);
		QVERIFY(clip != nullptr);
		clip->setProgressionType(AutomationClip::ProgressionType::Discrete);

		// The first tick boundary lands at frame 1.3: between two samples, and
		// between frame 1 (the sample before it) and frame 2.
		constexpr double kFramesPerTick = 3.3;
		constexpr int kFrameOffsetInTick = 2;
		constexpr f_cnt_t kFrames = 8;
		AutomationRamp ramp;
		clip->writeBlockRamp(ramp, clip->startPosition(), kFrames, kFramesPerTick, kFrameOffsetInTick);
		evidence("discrete-step-between-samples",
			QStringLiteral("knots=%1 refusals=%2 value@1=%3 value@2=%4")
				.arg(ramp.knotCount()).arg(ramp.refusals())
				.arg(ramp.valueAt(1), 0, 'g', 6).arg(ramp.valueAt(2), 0, 'g', 6));
		QCOMPARE(ramp.refusals(), std::uint32_t{0});

		// kCurve puts a node on every tick, so the value a Discrete clip holds over
		// tick i is node i's stored value.
		const double held = static_cast<double>(gain.model->inverseScaledValue(
			static_cast<float>(kCurve[0].value)));
		const double stepped = static_cast<double>(gain.model->inverseScaledValue(
			static_cast<float>(kCurve[1].value)));
		QVERIFY2(held != stepped, "the curve does not step, so this proves nothing");

		// Frame 1 is the LAST sample before the boundary, so it holds the old value;
		// frame 2 is the first one past it.
		QVERIFY2(std::fabs(static_cast<double>(ramp.valueAt(1)) - held) <= 1.0e-4,
			qPrintable(QStringLiteral("frame 1 reads %1, the clip holds %2 until the boundary "
				"at frame 1.3: the step was smeared onto the sample before it")
				.arg(ramp.valueAt(1), 0, 'g', 6).arg(held, 0, 'g', 6)));
		QVERIFY2(std::fabs(static_cast<double>(ramp.valueAt(2)) - stepped) <= 1.0e-4,
			qPrintable(QStringLiteral("frame 2 reads %1, the step lands there and the clip holds %2")
				.arg(ramp.valueAt(2), 0, 'g', 6).arg(stepped, 0, 'g', 6)));
	}

	//! Workspace rule 4, measured on the path the audio thread takes: the ramp
	//! build AND the per-sample fill, 64 blocks, zero allocations.
	void theSampleAccuratePathAllocatesNothing()
	{
		control::AutomationParameter gain;
		QString why;
		QVERIFY2(channelGainParameter(&gain, &why), qPrintable(why));
		QVERIFY2(writeCurveThroughTheSurface(gain.id(), &why), qPrintable(why));

		ControlResult result;
		QVERIFY2(setMode(gain.id(), QStringLiteral("sample"), &result),
			qPrintable(result.errorMessage));

		Song* song = Engine::getSong();
		const TrackContainer::TrackList& tracks = song->tracks();
		const f_cnt_t frames = Engine::audioEngine()->framesPerPeriod();

		lmms::test::resetAllocationCount();
		for (int block = 0; block < 64; ++block)
		{
			// Moving the play head is NOT part of the measurement: only the two
			// calls an audio block would make are inside the counted window.
			song->getTimeline().setTicks(block * 2);
			lmms::test::tlCountAllocations = true;
			AutomatableModel::incrementPeriodCounter();
			song->buildAutomationRamps(tracks, song->getPlayPos(), frames,
				static_cast<int>(song->getTimeline().frameOffset()));
			(void)gain.model->valueBuffer();
			lmms::test::tlCountAllocations = false;
		}
		const std::uint64_t allocations = lmms::test::tlAllocationCount;

		evidence("ramp-allocations",
			QStringLiteral("allocations=%1 over 64 blocks of ramp build + per-sample fill")
				.arg(static_cast<qulonglong>(allocations)));
		QCOMPARE(allocations, std::uint64_t{0});
	}

	//! The capacity bound: a ramp with no room REFUSES the knot and counts it, so
	//! nothing grows with tempo or block size.
	void theRampRefusesRatherThanGrows()
	{
		AutomationRamp ramp;
	ramp.reset(512);
		// The bound IS the contract (include/AutomationRamp.h: "a knot that does not
		// fit is refused and COUNTED"): the first MaxKnots knots are accepted, the
		// rest are refused, so the assertion is on WHICH of the two happened for each
		// attempt - asserting "all 40 are accepted" would contradict the capacity the
		// same run then counts.
		for (int i = 0; i < AutomationRamp::MaxKnots + 8; ++i)
		{
			QCOMPARE(ramp.addKnot(static_cast<f_cnt_t>(i * 4), static_cast<float>(i)),
				i < AutomationRamp::MaxKnots);
		}
		QCOMPARE(ramp.knotCount(), AutomationRamp::MaxKnots);
		QCOMPARE(ramp.refusals(), std::uint32_t{8});
		// A knot that goes BACKWARDS is refused too - the ramp is built forwards.
		QVERIFY(!ramp.addKnot(0, 1.0f));
		QCOMPARE(ramp.refusals(), std::uint32_t{9});
		QVERIFY(ramp.sampleAccurate());
		QCOMPARE(ramp.valueAt(0), 0.0f);
		QCOMPARE(ramp.valueAt(4), 1.0f);
		// Past the last knot the value holds rather than reading past the array.
		QCOMPARE(ramp.valueAt(4000), static_cast<float>(AutomationRamp::MaxKnots - 1));
		QCOMPARE(ramp.knot(AutomationRamp::MaxKnots + 5).value, 0.0f);
		evidence("ramp-bounds",
			QStringLiteral("capacity=%1 knots=%2 refusals=%3")
				.arg(AutomationRamp::MaxKnots).arg(ramp.knotCount()).arg(ramp.refusals()));
	}

	/*! BUG 15 (cluster new-p10-535): a ramp is only as long as the block `reset()`
	 *  gave it, so a knot PAST that end is refused and counted exactly as a knot past
	 *  the capacity is - and no frame INSIDE the block bends toward a knot outside it.
	 *
	 *  THE MEASUREMENT. `reset(4)` is a four-frame block, so `valueAt(2)` must be the
	 *  value the block holds at its own frame 2. With the frame at 100 stored, the
	 *  ramp interpolated the block's frames along a line to a knot 96 frames past the
	 *  block's end (0.02 where the block's own knots say 0.0): a read inside the
	 *  block moved toward a point outside it.
	 *
	 *  THE OTHER HALF is the control that stops the check being one frame too strict:
	 *  the permitted endpoint is the block's own end frame (`frames()`, the frame one
	 *  past the last sample), because AutomationClip::writeBlockRamp() writes the
	 *  block's end knot there and the last samples interpolate to it. Refusing that
	 *  knot would flatten the tail of every rendered block.
	 */
	void theRampRefusesAKnotPastTheBlockEnd()
	{
		AutomationRamp ramp;
		ramp.reset(4);
		QCOMPARE(ramp.frames(), f_cnt_t{4});
		QVERIFY(ramp.addKnot(0, 0.0f));

		// 96 frames past a four-frame block. The block's own frames are read FIRST:
		// the refusal is the fix, but what the frames are worth is the bug, and the
		// assertion that reports it should be the one that fires when it is back.
		const bool farKnotAccepted = ramp.addKnot(100, 1.0f);
		// THE REGRESSION: the frames inside the block did not move at all. With the
		// knot at 100 stored they interpolate toward it - 0.02 at frame 2, 0.03 at
		// frame 3 - so a read inside the block carried a value the block never reaches.
		QCOMPARE(ramp.valueAt(2), 0.0f);
		QCOMPARE(ramp.valueAt(3), 0.0f);
		QVERIFY(!farKnotAccepted);
		QCOMPARE(ramp.knotCount(), 1);
		QCOMPARE(ramp.refusals(), std::uint32_t{1});
		QVERIFY(!ramp.sampleAccurate());

		// The block's END frame is the permitted endpoint, not a refusal.
		QVERIFY(ramp.addKnot(4, 1.0f));
		QCOMPARE(ramp.knotCount(), 2);
		QCOMPARE(ramp.refusals(), std::uint32_t{1});
		QCOMPARE(ramp.valueAt(2), 0.5f);
		QCOMPARE(ramp.valueAt(3), 0.75f);
		evidence("ramp-block-end",
			QStringLiteral("frames=%1 knots=%2 refusals=%3 value_at_2=%4")
				.arg(ramp.frames()).arg(ramp.knotCount()).arg(ramp.refusals())
				.arg(ramp.valueAt(2), 0, 'g', 6));
	}

	/*! The endpoint belongs to the RESET, not to the ramp: the frame a four-frame
	 *  block accepted is outside a two-frame one, the refusals counter starts again
	 *  with the new block, and the block-quantised sibling `setBlockValue()` - the
	 *  one-knot ramp - still writes its knot at frame 0 afterwards.
	 */
	void aResetMovesTheRampBlockEndpoint()
	{
		AutomationRamp ramp;
		ramp.reset(4);
		QVERIFY(ramp.addKnot(4, 1.0f));

		ramp.reset(2);
		QCOMPARE(ramp.frames(), f_cnt_t{2});
		QCOMPARE(ramp.knotCount(), 0);
		QCOMPARE(ramp.refusals(), std::uint32_t{0});
		QVERIFY(ramp.addKnot(2, 0.5f));
		QVERIFY(!ramp.addKnot(4, 1.0f));
		QCOMPARE(ramp.refusals(), std::uint32_t{1});

		ramp.setBlockValue(0.25f);
		QCOMPARE(ramp.frames(), f_cnt_t{2});
		QCOMPARE(ramp.knotCount(), 1);
		QCOMPARE(ramp.refusals(), std::uint32_t{0});
		QCOMPARE(ramp.knot(0).frame, f_cnt_t{0});
		QCOMPARE(ramp.valueAt(1), 0.25f);
	}

	/*! A ramp that never got a block length has NO endpoint to check, and that is
	 *  deliberate: `frames() == 0` is "no block yet" - the state a plain
	 *  `AutomationRamp` starts in - and the model-level callers build their ramps
	 *  that way (AutomatableModelTest, PhaseDSidechainTest, AutomationPrepassProofTest
	 *  publish knots up to `framesPerPeriod() - 1` without a reset()). Refusing there
	 *  would have rejected callers that are not outside any block; it would only have
	 *  broken them.
	 */
	void aRampWithoutABlockLengthStillTakesItsKnots()
	{
		AutomationRamp ramp;
		QCOMPARE(ramp.frames(), f_cnt_t{0});
		QVERIFY(ramp.addKnot(0, 0.0f));
		QVERIFY(ramp.addKnot(255, 1.0f));
		QCOMPARE(ramp.knotCount(), 2);
		QCOMPARE(ramp.refusals(), std::uint32_t{0});
	}

	/*! THE BUILDER THE RENDER THREAD RUNS stays inside the block it was given. The
	 *  check above refuses a knot past the end, so the one caller that writes the
	 *  block's END knot - AutomationClip::writeBlockRamp() - must land exactly on the
	 *  endpoint and be accepted; one frame too strict and every block loses its tail
	 *  silently, counted but never applied. Driven through Song::buildAutomationRamps()
	 *  (the entry the engine calls, src/core/Song.cpp:1621) over six blocks of a real
	 *  curve: no knot past the block, and no refusal at all.
	 */
	void theRampBuilderStaysInsideTheBlock()
	{
		control::AutomationParameter gain;
		QString why;
		QVERIFY2(channelGainParameter(&gain, &why), qPrintable(why));
		QVERIFY2(writeCurveThroughTheSurface(gain.id(), &why), qPrintable(why));

		ControlResult result;
		QVERIFY2(setMode(gain.id(), QStringLiteral("sample"), &result),
			qPrintable(result.errorMessage));

		Song* song = Engine::getSong();
		const TrackContainer::TrackList& tracks = song->tracks();
		const f_cnt_t frames = Engine::audioEngine()->framesPerPeriod();
		int blocks = 0;
		int knots = 0;
		for (int block = 0; block < 6; ++block)
		{
			song->getTimeline().setTicks(block * 2);
			AutomatableModel::incrementPeriodCounter();
			song->buildAutomationRamps(tracks, song->getPlayPos(), frames,
				static_cast<int>(song->getTimeline().frameOffset()));
			const AutomationRamp* ramp = gain.model->automationRamp();
			QVERIFY2(ramp != nullptr,
				qPrintable(QStringLiteral("no ramp published for block %1").arg(block)));
			QCOMPARE(ramp->frames(), frames);
			QCOMPARE(ramp->refusals(), std::uint32_t{0});
			for (int k = 0; k < ramp->knotCount(); ++k)
			{
				QVERIFY2(ramp->knot(k).frame <= frames,
					qPrintable(QStringLiteral("block %1 knot %2 at frame %3, past the block's %4")
						.arg(block).arg(k).arg(ramp->knot(k).frame).arg(frames)));
			}
			knots += ramp->knotCount();
			++blocks;
		}
		song->getTimeline().setTicks(0);
		evidence("ramp-builder-block",
			QStringLiteral("blocks=%1 knots=%2 frames=%3").arg(blocks).arg(knots).arg(frames));
		QCOMPARE(blocks, 6);
		QVERIFY(knots > 0);
	}

	/*! SECTION 5a OF THE MERGED-TIP FIX-UP LIST - the intersection of two lanes that
	 *  each verified against their own tree: `030/automation-modes` added
	 *  AutomationMode::Off and made the per-tick apply pass skip an Off model
	 *  (Song::processAutomations), while `030/sample-accurate-automation` published
	 *  a ramp for every object of a sample-accurate clip WITHOUT consulting the
	 *  mode. On the merged tip both were live, and the ramp reached an Off
	 *  parameter before the apply pass could skip it: the manual value stood in the
	 *  block-quantised path and was silently overridden by the curve in the
	 *  sample-accurate one. The gate is on the publish (Song::buildAutomationRamps).
	 *
	 *  THIS TEST FAILS IF THE RAMP STILL APPLIES IN OFF: the first half reads the
	 *  engine's own answer (automatableModel->automationRamp(), the predicate
	 *  valueBuffer() itself uses) and requires it to be nullptr for every rendered
	 *  period. The second half is the control that stops it passing for the wrong
	 *  reason - the SAME tree, the same curve, the same clip, mode Read - so a ramp
	 *  path switched off entirely fails here too.
	 */
	void anOffControlDoesNotFollowItsSampleAccurateRamp()
	{
		control::AutomationParameter gain;
		QString why;
		QVERIFY2(channelGainParameter(&gain, &why), qPrintable(why));
		QVERIFY2(writeCurveThroughTheSurface(gain.id(), &why), qPrintable(why));

		AutomationClip* clip = control::existingAutomationClip(gain.model);
		QVERIFY(clip != nullptr);
		QVERIFY2(clip->hasAutomation(), "the clip the surface wrote holds no automation");

		ControlResult result;
		QVERIFY2(setMode(gain.id(), QStringLiteral("sample"), &result),
			qPrintable(result.errorMessage));
		QVERIFY2(clip->sampleAccurate(),
			"the clip is not sample-accurate, so the ramp path is not exercised at all");

		// ---- half 1: Off. The ramp publish is a WRITE and must not happen.
		QVERIFY2(setAutomationMode(gain.id(), QStringLiteral("off"), &result),
			qPrintable(result.errorMessage));
		QCOMPARE(result.result.value(QStringLiteral("mode")).toString(), QStringLiteral("off"));
		const RampObservation off = observeRamp(Engine::getSong(), gain.model, 4);
		evidence("off-mode-ramp", describeRamp(off));
		QCOMPARE(off.periods, 4);
		QVERIFY2(off.periodsWithRamp == 0,
			qPrintable(QStringLiteral("a ramp was published to a control whose automation mode ")
				+ QStringLiteral("is Off - the Off gate the per-tick apply pass honours is not ")
				+ QStringLiteral("on the sample-accurate publish path (Song.cpp): ")
				+ describeRamp(off)));
		QVERIFY2(off.maxMoveInsideBlock <= kTolerance,
			qPrintable(QStringLiteral("the per-sample value moved inside a block under Off, so ")
				+ QStringLiteral("an Off control followed its curve at sample precision: ")
				+ describeRamp(off)));

		// ---- half 2: Read. The same measurement, the ramp live again.
		QVERIFY2(setAutomationMode(gain.id(), QStringLiteral("read"), &result),
			qPrintable(result.errorMessage));
		QCOMPARE(result.result.value(QStringLiteral("mode")).toString(), QStringLiteral("read"));
		const RampObservation read = observeRamp(Engine::getSong(), gain.model, 4);
		evidence("read-mode-ramp", describeRamp(read));
		QVERIFY2(read.periodsWithRamp == read.periods,
			qPrintable(QStringLiteral("no ramp was published in Read, so the Off half above ")
				+ QStringLiteral("would pass vacuously (this is the control half): ")
				+ describeRamp(read)));
	}

	//! The surface half: the ids exist with their schemas, the mode round-trips
	//! through the registry, and SPEC A16's inverse is tested FOR REAL - set,
	//! control.undo, read the state back.
	/*! R1.2: the ramp is the DEFAULT for a clip carrying a curve. With no setting on it, a
	 *  Linear clip resolves to sample-accurate and the audio path follows the curve inside
	 *  the block; a Discrete one (a step has no curve) stays stepped. Only an explicit
	 *  setting is saved - "1" exactly as before, "0" for off - and absence loads as the
	 *  default, so every existing file keeps its bytes. */
	void theRampIsTheDefaultForACurveClip()
	{
		control::AutomationParameter gain;
		QString why;
		QVERIFY2(channelGainParameter(&gain, &why), qPrintable(why));
		QVERIFY2(writeCurveThroughTheSurface(gain.id(), &why), qPrintable(why));
		AutomationClip* clip = control::existingAutomationClip(gain.model);
		QVERIFY(clip != nullptr);
		clip->setRampSetting(AutomationClip::RampSetting::Default);
		clip->setProgressionType(AutomationClip::ProgressionType::Discrete);
		QVERIFY2(!clip->sampleAccurate(), "a step clip resolved to the ramp by default");
		clip->setProgressionType(AutomationClip::ProgressionType::Linear);
		QVERIFY2(clip->sampleAccurate(), "a curve clip did not resolve to the ramp by default");

		const Measurement linear = measureRender(Engine::getSong(), clip, gain.model, 8, false, kTolerance);
		evidence("default-linear", describe("default", linear));
		QVERIFY2(linear.maxDeviation <= kTolerance && linear.firstMoveFrame > 0,
			qPrintable(QStringLiteral("the default did not ramp: ") + describe("default", linear)));

		QDomDocument doc;
		QDomElement unset = doc.createElement(QStringLiteral("clip"));
		clip->saveSettings(doc, unset);
		QVERIFY2(!unset.hasAttribute(QStringLiteral("sample_accurate")), "the default was written");
		clip->setSampleAccurate(false);
		QDomElement off = doc.createElement(QStringLiteral("clip"));
		clip->saveSettings(doc, off);
		QCOMPARE(off.attribute(QStringLiteral("sample_accurate")), QStringLiteral("0"));
		clip->loadSettings(unset);
		QCOMPARE(clip->rampSetting(), AutomationClip::RampSetting::Default);
		clip->loadSettings(off);
		QCOMPARE(clip->rampSetting(), AutomationClip::RampSetting::Off);
		QVERIFY(!clip->sampleAccurate());
		clip->setRampSetting(AutomationClip::RampSetting::Default);
		clip->setProgressionType(AutomationClip::ProgressionType::Discrete);
	}

	void theSurfaceDrivesAndReversesTheMode()
	{
		control::AutomationParameter gain;
		QString why;
		QVERIFY2(channelGainParameter(&gain, &why), qPrintable(why));
		QVERIFY2(writeCurveThroughTheSurface(gain.id(), &why), qPrintable(why));

		const ControlCommand* set = ControlRegistry::instance()->command(
			QStringLiteral("automation.ramp_set"));
		const ControlCommand* get = ControlRegistry::instance()->command(
			QStringLiteral("automation.ramp_get"));
		QVERIFY2(set != nullptr, "automation.ramp_set is not registered");
		QVERIFY2(get != nullptr, "automation.ramp_get is not registered");
		QVERIFY(set->mutating);
		QVERIFY(!set->argsSchema.isEmpty());
		QVERIFY(!set->resultSchema.isEmpty());
		QVERIFY2(!get->mutating, "the read half claims to write");

		const QString before = reportedMode(gain.id());
		QVERIFY2(before == QStringLiteral("sample") || before == QStringLiteral("block"),
			qPrintable(QStringLiteral("automation.ramp_get reported '%1'").arg(before)));
		const QString flipped = before == QStringLiteral("sample")
			? QStringLiteral("block") : QStringLiteral("sample");

		ControlResult result;
		QVERIFY2(setMode(gain.id(), flipped, &result), qPrintable(result.errorMessage));
		QCOMPARE(result.result.value(QStringLiteral("changed")).toBool(), true);
		QCOMPARE(result.result.value(QStringLiteral("mode")).toString(), flipped);
		QCOMPARE(reportedMode(gain.id()), flipped);

		// SPEC A16: the inverse is the engine's own undo, not a second history.
		const ControlResult undone = run(QStringLiteral("control.undo"));
		QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
		QCOMPARE(reportedMode(gain.id()), before);
		evidence("a16-inverse",
			QStringLiteral("%1 -> %2 -> control.undo -> %3").arg(before, flipped, before));

		// Typed refusals, not crashes and not silent no-ops: a mode that is not
		// a mode, a device id that is not there, and a parameter that exists but
		// has NO curve - feature row 9 is a property of a curve, so the last one
		// is a typed not_found rather than a write that would change nothing.
		QCOMPARE(run(QStringLiteral("automation.ramp_set"),
			rampArgs(gain.id(), QStringLiteral("sideways"))).errorKind,
			ControlErrorKind::InvalidArgs);
		QCOMPARE(run(QStringLiteral("automation.ramp_set"),
			rampArgs(QStringLiteral("fx-9/0"), QStringLiteral("sample"))).errorKind,
			ControlErrorKind::NotFound);
		QCOMPARE(run(QStringLiteral("automation.ramp_set"),
			rampArgs(QStringLiteral("fx-0/1"), QStringLiteral("sample"))).errorKind,
			ControlErrorKind::NotFound);
	}

	/*! A ramp_set that finds the clip ALREADY in the requested mode records nothing: no journal
	 *  checkpoint, no undo step (the checkpoint is only taken inside `if (changed)` at
	 *  src/core/ControlCommandsAutomationRamp.cpp:165). It nevertheless answered with a
	 *  `__transaction` marked reversible, so a client was told an inverse existed for a call that
	 *  had none - and control.undo would then consume the PREVIOUS command's step.
	 *
	 *  Checked as sound: the repeat call reports changed:false and carries no inverse at all,
	 *  and an undo straight afterwards still reverses the real change it did make. */
	void aNoOpRampSetAdvertisesNoInverseAndConsumesNoUndoStep()
	{
		control::AutomationParameter gain;
		QString why;
		QVERIFY2(channelGainParameter(&gain, &why), qPrintable(why));
		QVERIFY2(writeCurveThroughTheSurface(gain.id(), &why), qPrintable(why));

		const QString before = reportedMode(gain.id());
		const QString flipped = before == QStringLiteral("sample")
			? QStringLiteral("block") : QStringLiteral("sample");
		ControlResult result;
		QVERIFY2(setMode(gain.id(), flipped, &result), qPrintable(result.errorMessage));
		QCOMPARE(result.result.value(QStringLiteral("changed")).toBool(), true);
		// The registry consumes the handler's private "__transaction" key, so the recorded
		// transaction is what a client is told about.
		const ControlRegistry::Transaction* real = ControlRegistry::instance()->lastTransaction();
		QVERIFY(real != nullptr);
		QCOMPARE(real->command, QStringLiteral("automation.ramp_set"));
		QVERIFY(real->reversible);

		// Same mode again: nothing to do, so nothing to record either.
		const int beforeCount = ControlRegistry::instance()->transactions().size();
		ControlResult again;
		QVERIFY2(setMode(gain.id(), flipped, &again), qPrintable(again.errorMessage));
		QCOMPARE(again.result.value(QStringLiteral("changed")).toBool(), false);
		QCOMPARE(ControlRegistry::instance()->transactions().size(), beforeCount);
		const ControlRegistry::Transaction* top = ControlRegistry::instance()->lastTransaction();
		QVERIFY(top != nullptr);
		QCOMPARE(top->command, QStringLiteral("automation.ramp_set"));  // still the change it really made

		// The no-op consumed no undo step: undo still reverses the change that WAS made.
		QVERIFY2(run(QStringLiteral("control.undo")).ok, qPrintable(QStringLiteral("undo failed")));
		QCOMPARE(reportedMode(gain.id()), before);
	}

	/*! Cluster 4483 (round 2): a clip in a PATTERN can be sample-accurate, and the surface
	 *  reports and accepts exactly that - the same contract as any other clip.
	 *
	 *  Since cluster 4483 the ramp publish reaches every container the per-tick read
	 *  resolves: the song's hidden global automation track, the active pattern's
	 *  PatternStore clips in Pattern playback, and a song-nested PatternClip occurrence's
	 *  pattern clips at their nested addressing (`Song::buildAutomationRamps`), with
	 *  `writeBlockRamp` reducing knots modulo the pattern length across a wrap. A pattern
	 *  clip therefore renders at sample precision when its flag says so, `rampCanServe`
	 *  is `sampleAccurate()` alone, and `automation.ramp_set` takes BOTH modes for a
	 *  pattern clip through the same changed/journal path as any clip: `block` from a
	 *  sample-accurate pattern clip is a real change (`changed:true`, one checkpoint)
	 *  that `control.undo` takes back. (This slot was new-p12-8's pin of the old
	 *  block-only pattern contract; cluster 4483 round 2 flips it.) Nothing here is
	 *  timed: both flag states are set directly on the clip, which is what the loader
	 *  does with the file attribute. */
	void aPatternClipReportsAndAcceptsBlockMode()
	{
		control::AutomationParameter pan;
		QString why;
		// Panning, not Gain: no other test in this file automates it, so the pattern clip
		// below is the one existingAutomationClip() answers for this parameter.
		QVERIFY2(channelParameterNamed(QStringLiteral("Panning"), &pan, &why), qPrintable(why));
		QVERIFY2(control::existingAutomationClip(pan.model) == nullptr,
			"the fixture's panning parameter already carries an automation clip");

		AutomationClip* clip = patternAutomationClip(pan.model, &why);
		QVERIFY2(clip != nullptr, qPrintable(why));
		QVERIFY2(clip->isInPattern(), "the fixture's clip is not in a pattern");
		QVERIFY2(clip->hasAutomation(), "the fixture's clip holds no curve");
		QCOMPARE(control::existingAutomationClip(pan.model), clip);

		// State 1: the resolution that reads "sample" - no explicit setting, Linear curve.
		clip->setProgressionType(AutomationClip::ProgressionType::Linear);
		clip->setRampSetting(AutomationClip::RampSetting::Default);
		QVERIFY2(clip->sampleAccurate(), "the fixture did not reach the resolved-sample state");
		QCOMPARE(reportedMode(pan.id()), QStringLiteral("sample"));

		// State 2: the explicit On that a project file's sample_accurate="1" loads as.
		clip->setSampleAccurate(true);
		QCOMPARE(clip->rampSetting(), AutomationClip::RampSetting::On);
		QCOMPARE(reportedMode(pan.id()), QStringLiteral("sample"));

		// `block` on a pattern clip goes through the changed/journal path like any other
		// clip (no pattern refusal): a real change, one checkpoint, one undo step.
		const int stepsBefore = ControlRegistry::instance()->transactions().size();
		const quint64 journalBefore = Engine::projectJournal()->topStepSerial();
		ControlResult result;
		QVERIFY2(setMode(pan.id(), QStringLiteral("block"), &result), qPrintable(result.errorMessage));
		QCOMPARE(result.result.value(QStringLiteral("mode")).toString(), QStringLiteral("block"));
		QCOMPARE(result.result.value(QStringLiteral("mode_before")).toString(), QStringLiteral("sample"));
		QCOMPARE(result.result.value(QStringLiteral("changed")).toBool(), true);
		QCOMPARE(ControlRegistry::instance()->transactions().size(), stepsBefore + 1);
		QVERIFY2(Engine::projectJournal()->topStepSerial() != journalBefore,
			"the block request took no journal checkpoint");
		QVERIFY2(!clip->sampleAccurate(), "the clip is still sample-accurate after ramp_set block");
		QCOMPARE(reportedMode(pan.id()), QStringLiteral("block"));

		// Undo restores the pattern clip's sample mode - the checkpoint is its inverse.
		QVERIFY2(run(QStringLiteral("control.undo")).ok, qPrintable(QStringLiteral("undo failed")));
		QVERIFY2(clip->sampleAccurate(), "undo did not restore the pattern clip's sample accuracy");
		QCOMPARE(reportedMode(pan.id()), QStringLiteral("sample"));

		// `sample` on a pattern clip already in sample mode is the ordinary no-op: no
		// checkpoint, no transaction - the request is accepted, not refused.
		const int stepsAtSample = ControlRegistry::instance()->transactions().size();
		ControlResult again;
		QVERIFY2(setMode(pan.id(), QStringLiteral("sample"), &again), qPrintable(again.errorMessage));
		QCOMPARE(again.result.value(QStringLiteral("changed")).toBool(), false);
		QCOMPARE(ControlRegistry::instance()->transactions().size(), stepsAtSample);
		QCOMPARE(reportedMode(pan.id()), QStringLiteral("sample"));

		evidence("pattern-sample",
			QStringLiteral("pattern clip mode=%1; ramp_set block -> changed:%2, undo -> mode:%3, sample -> changed:%4")
				.arg(reportedMode(pan.id()))
				.arg(result.result.value(QStringLiteral("changed")).toBool())
				.arg(reportedMode(pan.id()))
				.arg(again.result.value(QStringLiteral("changed")).toBool()));
	}

	/*! BUG (new-p17-264): `automation.ramp_get` counted CLEARED automation as active.
	 *
	 *  `automation.clear` empties the clip's time map but leaves the clip BOUND to
	 *  the model (src/core/ControlCommandsAutomationEdit.cpp:156-158), so the clip
	 *  still appears in `clip->objects()`. `automation.ramp_get` enumerated those
	 *  objects without checking `hasAutomation()`, so a cleared parameter still
	 *  appeared in `parameters` and still bumped `count`/`sample_accurate_count` -
	 *  while every sibling reader disagrees: `ramp_set` refuses an empty clip
	 *  (ControlCommandsAutomationRamp.cpp:183-189), `automationParameterJson`
	 *  reports `automated:false` for one (ControlAutomationSupport.cpp:434), and
	 *  `Song::buildAutomationRamps` publishes no ramp for one (Song.cpp:1715-1717).
	 *
	 *  Pinned here through the surface a client uses: write a curve, put it in
	 *  sample mode, clear it, and that clip's sample entry must vanish from
	 *  `ramp_get` while `count`/`sample_accurate_count` each drop by exactly one
	 *  - then `control.undo` of the clear brings the curve (and the entry) back,
	 *  proving the clip stayed bound and only its reporting changed. (By the time
	 *  this runs the shared fixture also holds a second, block-mode clip with
	 *  points bound to the same parameter, which ramp_get rightly still reports.)
	 *  Nothing is timed. */
	void clearedAutomationIsNotReportedByRampGet()
	{
		control::AutomationParameter gain;
		QString why;
		QVERIFY2(channelGainParameter(&gain, &why), qPrintable(why));
		QVERIFY2(writeCurveThroughTheSurface(gain.id(), &why), qPrintable(why));

		ControlResult modeResult;
		QVERIFY2(setMode(gain.id(), QStringLiteral("sample"), &modeResult),
			qPrintable(modeResult.errorMessage));
		QCOMPARE(reportedMode(gain.id()), QStringLiteral("sample"));

		const ControlResult beforeGet = run(QStringLiteral("automation.ramp_get"), QJsonObject());
		QVERIFY2(beforeGet.ok, qPrintable(beforeGet.errorMessage));
		const int countBefore = beforeGet.result.value(QStringLiteral("count")).toInt();
		const int sampleBefore =
			beforeGet.result.value(QStringLiteral("sample_accurate_count")).toInt();

		const ControlResult cleared = run(QStringLiteral("automation.clear"),
			QJsonObject{{QStringLiteral("track"), channelIdOf()},
				{QStringLiteral("parameter"), gain.id()}});
		QVERIFY2(cleared.ok, qPrintable(cleared.errorMessage));

		// The state the bug is about: bound, but empty.
		AutomationClip* clip = control::existingAutomationClip(gain.model);
		QVERIFY(clip != nullptr);
		QVERIFY2(!clip->hasAutomation(), "the cleared clip still holds points");

		// The cleared clip's own entry was the sample one (above); it must be gone.
		// (The shared fixture also leaves a second, block-mode clip bound to this
		// parameter by the time this runs - 13 points, a different track - so the
		// assertions pin that sample entry and the count deltas, not total absence.
		// That second clip still HAS points, so reporting it is correct.)
		QVERIFY2(!reportedInMode(gain.id(), QStringLiteral("sample")),
			"the cleared clip is still reported by automation.ramp_get");
		const ControlResult afterGet = run(QStringLiteral("automation.ramp_get"), QJsonObject());
		QVERIFY2(afterGet.ok, qPrintable(afterGet.errorMessage));
		QCOMPARE(afterGet.result.value(QStringLiteral("count")).toInt(), countBefore - 1);
		QCOMPARE(afterGet.result.value(QStringLiteral("sample_accurate_count")).toInt(),
			sampleBefore - 1);

		// Undoing the clear restores the points, so the entry comes back.
		QVERIFY2(run(QStringLiteral("control.undo")).ok, "undo of automation.clear failed");
		QVERIFY2(clip->hasAutomation(), "undo of the clear did not restore the points");
		QVERIFY2(reportedInMode(gain.id(), QStringLiteral("sample")),
			"undo did not bring the cleared clip's entry back");

		evidence("cleared-ramp-get",
			QStringLiteral("count %1 -> %2 on clear, entry back after undo")
				.arg(countBefore).arg(afterGet.result.value(QStringLiteral("count")).toInt()));
	}
};

QTEST_MAIN(SampleAccurateAutomationTest)
#include "SampleAccurateAutomationTest.moc"
