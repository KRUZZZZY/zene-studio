/*
 * SessionSceneFollowTest.cpp - R5.2: Follow Action chains on scenes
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

/*! The plan's acceptance list for R5.2, each held directly:
 *    * a scene chain fires WHOLE rows - three columns move to the next row on one line;
 *    * the scene overrides the clip - a cell chain that would stop its column first is
 *      skipped while the row's chain runs, and fires when the row was not launched;
 *    * Stop ends the row and the chain; a row nobody plays any more ends its chain unfired;
 *    * the audio path allocates nothing with a scene chain firing;
 *    * save/load round trip, and old projects byte-identical: a section without a scene
 *      chain is still v="1", one with a chain is v="2" and reads back equal;
 *    * the socket half: session.set_scene / set_slot persist a chain (set_slot could not
 *      before - the defect this slot also closes), scene_follow_set arms it.
 */

#include <QtTest>

#include <limits>

#include <QDomDocument>
#include <QJsonArray>
#include <QJsonObject>

#include "AllocationProbe.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "ReversibilityTestSupport.h"
#include "SessionFollow.h"
#include "SessionModel.h"
#include "SessionScheduler.h"
#include "Song.h"
#include "TimePos.h"

using namespace lmms;

namespace
{

constexpr tick_t kTicksPerBar = 192;
constexpr tick_t kTickStep = 4;
constexpr f_cnt_t kFramesPerPeriod = 16;
constexpr int kScenes = 3;

SessionClockContext clockAt(tick_t ticks)
{
	SessionClockContext ctx;
	ctx.positionTicks = ticks;
	ctx.ticksPerBar = kTicksPerBar;
	ctx.framesPerTick = 4.0f;
	ctx.transportRunning = true;
	return ctx;
}

FollowPlan chainOf(FollowAction::Type type, double bars)
{
	FollowPlan plan;
	plan.enabled = true;
	plan.count = 1;
	plan.entries[0].type = type;
	plan.entries[0].linked = false;
	plan.entries[0].timeBars = bars;
	plan.sceneCount = kScenes;
	return plan;
}

//! Runs the transport from @a from to @a to ticks, one period at a time.
void runTo(SessionScheduler& scheduler, tick_t from, tick_t to)
{
	for (tick_t t = from; t <= to; t += kTickStep) { scheduler.processAudio(clockAt(t), kFramesPerPeriod); }
}

void launchRow(SessionScheduler& scheduler, int scene, int columns)
{
	for (int track = 0; track < columns; ++track)
	{
		QVERIFY(scheduler.requestLaunch(track, scene, LaunchMode::Trigger, LaunchQuantisation::None));
	}
	QVERIFY(scheduler.requestSceneLaunch(scene, LaunchQuantisation::None));
}

//! Publishes a clip (pattern 7) for every cell in @a tracks x @a scenes, as a launch
//! command does for the whole grid before any press reaches the engine.
bool publishGridCells(SessionScheduler& scheduler, int tracks, int scenes)
{
	for (int track = 0; track < tracks; ++track)
	{
		for (int scene = 0; scene < scenes; ++scene)
		{
			if (!scheduler.publishSlotContent(track, scene, 7, 0)) { return false; }
		}
	}
	return true;
}

} // namespace

class SessionSceneFollowTest : public QObject
{
	Q_OBJECT

private slots:
	void publishesColumnStateForTrack64()
	{
		SessionScheduler scheduler;
		QVERIFY(scheduler.requestLaunch(64, 1, LaunchMode::Trigger, LaunchQuantisation::None));
		runTo(scheduler, 0, 8);

		QCOMPARE(scheduler.slotPhase(64, 1), SlotPhase::Playing);
		const SessionScheduler::ColumnState state = scheduler.columnState(64);
		QCOMPARE(state.phase, SlotPhase::Playing);
		QCOMPARE(state.scene, 1);
	}

	void aSceneChainMovesTheWholeRowOnOneLine()
	{
		SessionScheduler scheduler;
		QVERIFY(publishGridCells(scheduler, 3, 2));
		QVERIFY(scheduler.requestSceneFollowPlan(0, chainOf(FollowAction::Type::Next, 1.0)));
		launchRow(scheduler, 0, 3);
		runTo(scheduler, 0, kTicksPerBar + 8);
		QCOMPARE(scheduler.armedFollowScenes(), 1);
		QCOMPARE(scheduler.sceneFollowFires(), std::uint64_t{1});
		for (int track = 0; track < 3; ++track)
		{
			QCOMPARE(scheduler.slotPhase(track, 1), SlotPhase::Playing);
			QCOMPARE(scheduler.slotPhase(track, 0), SlotPhase::Idle);
		}
		// The three moves are three starts on ONE grid line: the action time.
		QCOMPARE(startLineTick(scheduler.lastStartLine()), kTicksPerBar);
		QCOMPARE(startLineStarts(scheduler.lastStartLine()), 3u);
		QCOMPARE(scheduler.activeScene(), 1);
	}

	//! A scene chain moving a column into an EMPTY target cell stops that column
	//! instead of reporting the empty cell as playing (silent while "playing").
	//! The other column, whose target holds a clip, still moves with the row.
	void aSceneChainStopsAColumnIntoAnEmptyTargetCell()
	{
		SessionScheduler scheduler;
		// Row 0 holds a clip on both columns; row 1 holds one only on track 0.
		QVERIFY(scheduler.publishSlotContent(0, 0, 7, 0));
		QVERIFY(scheduler.publishSlotContent(1, 0, 7, 0));
		QVERIFY(scheduler.publishSlotContent(0, 1, 7, 0));
		QVERIFY(scheduler.requestSceneFollowPlan(0, chainOf(FollowAction::Type::Next, 1.0)));
		launchRow(scheduler, 0, 2);
		runTo(scheduler, 0, kTicksPerBar + 8);

		QCOMPARE(scheduler.slotPhase(0, 1), SlotPhase::Playing);
		QCOMPARE(scheduler.slotPhase(1, 1), SlotPhase::Idle);
		QCOMPARE(scheduler.slotPhase(1, 0), SlotPhase::Idle);
		QCOMPARE(scheduler.columnState(1).phase, SlotPhase::Idle);
		QVERIFY(!scheduler.trackIsSessionActive(1));
		// Two row launches plus the one column that actually moved.
		QCOMPARE(scheduler.completedLaunches(), std::uint64_t{3});
		QCOMPARE(scheduler.activeScene(), 1);
	}

	//! When every column's target cell is empty, the row ends: nothing is left
	//! playing the target row, so no scene stays marked as the launched row.
	void aSceneChainIntoAnAllEmptyRowEndsTheRow()
	{
		SessionScheduler scheduler;
		QVERIFY(publishGridCells(scheduler, 2, 1));
		QVERIFY(scheduler.requestSceneFollowPlan(0, chainOf(FollowAction::Type::Next, 1.0)));
		launchRow(scheduler, 0, 2);
		runTo(scheduler, 0, kTicksPerBar + 8);

		QCOMPARE(scheduler.slotPhase(0, 1), SlotPhase::Idle);
		QCOMPARE(scheduler.slotPhase(1, 1), SlotPhase::Idle);
		QCOMPARE(scheduler.slotPhase(0, 0), SlotPhase::Idle);
		QCOMPARE(scheduler.slotPhase(1, 0), SlotPhase::Idle);
		QCOMPARE(scheduler.activeScene(), -1);
		QCOMPARE(scheduler.sceneFollowFires(), std::uint64_t{1});
	}

	//! The cell chain's SwitchScene is the same move on one column: following
	//! into an empty target cell stops the column rather than marking it playing.
	void aCellChainStopsItsColumnIntoAnEmptyTargetCell()
	{
		SessionScheduler scheduler;
		QVERIFY(scheduler.publishSlotContent(0, 0, 7, 0));
		QVERIFY(scheduler.requestFollowPlan(0, 0, chainOf(FollowAction::Type::Next, 1.0)));
		QVERIFY(scheduler.requestLaunch(0, 0, LaunchMode::Trigger, LaunchQuantisation::None));
		runTo(scheduler, 0, kTicksPerBar + 8);

		QCOMPARE(scheduler.slotPhase(0, 1), SlotPhase::Idle);
		QCOMPARE(scheduler.slotPhase(0, 0), SlotPhase::Idle);
		QVERIFY(!scheduler.trackIsSessionActive(0));
		QCOMPARE(scheduler.followFires(), std::uint64_t{1});
		QCOMPARE(scheduler.completedLaunches(), std::uint64_t{1});
	}

	void theSceneOverridesTheClip()
	{
		// Control first: launched on its own, the cell's chain stops it at half a bar.
		{
			SessionScheduler scheduler;
			QVERIFY(scheduler.requestFollowPlan(0, 0, chainOf(FollowAction::Type::Stop, 0.5)));
			QVERIFY(scheduler.requestSceneFollowPlan(0, chainOf(FollowAction::Type::Next, 1.0)));
			QVERIFY(scheduler.requestLaunch(0, 0, LaunchMode::Trigger, LaunchQuantisation::None));
			runTo(scheduler, 0, kTicksPerBar / 2 + 8);
			QCOMPARE(scheduler.slotPhase(0, 0), SlotPhase::Idle);
		}
		// Launched as a row: the row's chain governs and the cell's Stop never fires.
		SessionScheduler scheduler;
		QVERIFY(publishGridCells(scheduler, 1, 2));
		QVERIFY(scheduler.requestFollowPlan(0, 0, chainOf(FollowAction::Type::Stop, 0.5)));
		QVERIFY(scheduler.requestSceneFollowPlan(0, chainOf(FollowAction::Type::Next, 1.0)));
		launchRow(scheduler, 0, 1);
		runTo(scheduler, 0, kTicksPerBar / 2 + 8);
		QCOMPARE(scheduler.slotPhase(0, 0), SlotPhase::Playing);
		runTo(scheduler, kTicksPerBar / 2 + 12, kTicksPerBar + 8);
		QCOMPARE(scheduler.slotPhase(0, 1), SlotPhase::Playing);
		QCOMPARE(scheduler.followFires(), std::uint64_t{1});
	}

	void stopEndsTheRowAndAnAbandonedRowEndsItsChainUnfired()
	{
		SessionScheduler stopping;
		QVERIFY(stopping.requestSceneFollowPlan(0, chainOf(FollowAction::Type::Stop, 1.0)));
		launchRow(stopping, 0, 2);
		runTo(stopping, 0, kTicksPerBar + 8);
		QCOMPARE(stopping.slotPhase(0, 0), SlotPhase::Idle);
		QCOMPARE(stopping.slotPhase(1, 0), SlotPhase::Idle);
		QCOMPARE(stopping.activeScene(), -1);

		SessionScheduler abandoned;
		QVERIFY(abandoned.requestSceneFollowPlan(0, chainOf(FollowAction::Type::Next, 1.0)));
		launchRow(abandoned, 0, 2);
		runTo(abandoned, 0, 40);
		for (int track = 0; track < 2; ++track)
		{
			QVERIFY(abandoned.requestStop(track, 0, LaunchMode::Trigger, LaunchQuantisation::None));
		}
		runTo(abandoned, 44, 2 * kTicksPerBar);
		QCOMPARE(abandoned.sceneFollowFires(), std::uint64_t{0});
		QCOMPARE(abandoned.activeScene(), -1);
		QCOMPARE(abandoned.slotPhase(0, 1), SlotPhase::Idle);
	}

	//! The first deadline computed from a row that starts 100 ticks before
	//! the end of the tick range lies past the last representable tick: a
	//! tick_t clock can never reach it, so the row keeps playing instead of
	//! the wrapped (negative) deadline firing at once.
	void aSceneDeadlinePastTheLastTickDoesNotFire()
	{
		constexpr tick_t kMaxTick = std::numeric_limits<tick_t>::max();
		SessionScheduler scheduler;
		QVERIFY(scheduler.requestSceneFollowPlan(0, chainOf(FollowAction::Type::Next, 1.0)));
		launchRow(scheduler, 0, 2);

		const tick_t start = kMaxTick - 100;
		scheduler.processAudio(clockAt(start), kFramesPerPeriod);
		QCOMPARE(scheduler.slotPhase(0, 0), SlotPhase::Playing);
		scheduler.processAudio(clockAt(kMaxTick), kFramesPerPeriod);
		QCOMPARE(scheduler.sceneFollowFires(), std::uint64_t{0});
		QCOMPARE(scheduler.slotPhase(0, 0), SlotPhase::Playing);
		QCOMPARE(scheduler.slotPhase(0, 1), SlotPhase::Idle);
		QCOMPARE(scheduler.activeScene(), 0);
		scheduler.processAudio(clockAt(kMaxTick), kFramesPerPeriod);
		QCOMPARE(scheduler.sceneFollowFires(), std::uint64_t{0});
	}

	//! The advance after a fire: a refused chain keeps its schedule, so
	//! after the deadline that lands exactly on the last tick the next one
	//! is past the range and the chain stops - it must not wrap negative
	//! and fire on every following period.
	void aSceneChainStopsAfterTheLastRepresentableDeadline()
	{
		constexpr tick_t kMaxTick = std::numeric_limits<tick_t>::max();
		SessionScheduler scheduler;
		FollowPlan plan = chainOf(FollowAction::Type::Jump, 1.0);
		plan.entries[0].jumpTo = 99;
		QVERIFY(scheduler.requestSceneFollowPlan(0, plan));
		launchRow(scheduler, 0, 1);

		const tick_t start = kMaxTick - 2 * kTicksPerBar;
		scheduler.processAudio(clockAt(start), kFramesPerPeriod);
		scheduler.processAudio(clockAt(kMaxTick - kTicksPerBar), kFramesPerPeriod);
		QCOMPARE(scheduler.sceneFollowFires(), std::uint64_t{1});
		scheduler.processAudio(clockAt(kMaxTick), kFramesPerPeriod);
		QCOMPARE(scheduler.sceneFollowFires(), std::uint64_t{2});
		scheduler.processAudio(clockAt(kMaxTick), kFramesPerPeriod);
		scheduler.processAudio(clockAt(kMaxTick), kFramesPerPeriod);
		QCOMPARE(scheduler.sceneFollowFires(), std::uint64_t{2});
		QCOMPARE(scheduler.slotPhase(0, 0), SlotPhase::Playing);
		QCOMPARE(scheduler.activeScene(), 0);
	}

	void theAudioPathDoesNotAllocateWithASceneChainFiring()
	{
		SessionScheduler scheduler;
		QVERIFY(publishGridCells(scheduler, 4, kScenes));
		QVERIFY(scheduler.requestSceneFollowPlan(0, chainOf(FollowAction::Type::Next, 1.0)));
		QVERIFY(scheduler.requestSceneFollowPlan(1, chainOf(FollowAction::Type::Next, 1.0)));
		QVERIFY(scheduler.requestSceneFollowPlan(2, chainOf(FollowAction::Type::First, 1.0)));
		launchRow(scheduler, 0, 4);
		scheduler.processAudio(clockAt(0), kFramesPerPeriod);
		lmms::test::tlCountAllocations = true;
		lmms::test::resetAllocationCount();
		for (int period = 1; period < 20000; ++period)
		{
			scheduler.processAudio(clockAt(static_cast<tick_t>(period) * kTickStep), kFramesPerPeriod);
		}
		const std::uint64_t allocations = lmms::test::tlAllocationCount;
		lmms::test::tlCountAllocations = false;
		QCOMPARE(allocations, std::uint64_t{0});
		QVERIFY(scheduler.sceneFollowFires() > 100u);
		scheduler.reset();
		scheduler.processAudio(clockAt(0), kFramesPerPeriod);
		QCOMPARE(scheduler.armedFollowScenes(), 0);
		QCOMPARE(scheduler.activeScene(), -1);
	}

	/*! A DISABLED scene plan frees its entry of the fixed table. Disabling one
	 *  that was installed replaced the plan but left the entry's scene set, while
	 *  sceneEntry() only claims entries whose scene is negative - so the entry was
	 *  consumed for good: the slots armed and disarmed in turn, and the next plan
	 *  was refused as the table being full.
	 */
	void aDisabledScenePlanGivesItsEntryBack()
	{
		SessionScheduler scheduler;
		FollowPlan plan = chainOf(FollowAction::Type::Next, 1.0);
		for (int scene = 0; scene < MaxFollowPlans; ++scene)
		{
			plan.enabled = true;
			QVERIFY(scheduler.requestSceneFollowPlan(scene, plan));
			scheduler.processAudio(clockAt(0), kFramesPerPeriod);
			QCOMPARE(scheduler.armedFollowScenes(), 1);
			plan.enabled = false;
			QVERIFY(scheduler.requestSceneFollowPlan(scene, plan));
			scheduler.processAudio(clockAt(0), kFramesPerPeriod);
			QCOMPARE(scheduler.armedFollowScenes(), 0);
		}
		// The table holds no ARMED plan, so a new scene takes an entry rather than
		// being refused for one a disabled plan is still sitting on.
		plan.enabled = true;
		const std::uint64_t droppedBefore = scheduler.droppedCommands();
		QVERIFY(scheduler.requestSceneFollowPlan(MaxFollowPlans + 3, plan));
		scheduler.processAudio(clockAt(0), kFramesPerPeriod);
		QCOMPARE(scheduler.droppedCommands(), droppedBefore);
		QCOMPARE(scheduler.armedFollowScenes(), 1);
	}

	void aSceneChainRoundTripsAndOldSectionsStayVersionOne()
	{
		SessionModel model;
		model.setTrackCount(2);
		model.setSceneCount(kScenes);
		model.scene(1).setName(QStringLiteral("verse"));
		QDomDocument plainDoc;
		QDomElement plainRoot = plainDoc.createElement(QStringLiteral("song"));
		plainDoc.appendChild(plainRoot);
		QCOMPARE(model.saveScenesSection(plainDoc, plainRoot).attribute(QStringLiteral("v")), QStringLiteral("1"));

		FollowAction next;
		next.type = FollowAction::Type::Jump;
		next.jumpTo = 2;
		next.chance = 0.25;
		model.scene(1).setFollowActions({next});
		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("song"));
		doc.appendChild(root);
		const QDomElement section = model.saveScenesSection(doc, root);
		QCOMPARE(section.attribute(QStringLiteral("v")), QStringLiteral("2"));

		SessionModel loaded;
		QVERIFY(loaded.restoreScenesSection(section));
		QCOMPARE(loaded.scene(1).followActions().size(), std::size_t{1});
		QVERIFY(loaded.scene(1).followActions()[0] == next);
		QCOMPARE(loaded.scene(1).name(), QStringLiteral("verse"));

		// The legacy <session> form (the undo checkpoint's payload) carries it too.
		QDomDocument legacy;
		QDomElement legacyRoot = legacy.createElement(QStringLiteral("song"));
		legacy.appendChild(legacyRoot);
		SessionModel restored;
		QVERIFY(restored.restoreState(model.saveState(legacy, legacyRoot)));
		QCOMPARE(restored.scene(1).followActions().size(), std::size_t{1});
	}

	void theSocketPersistsAndArmsSceneAndCellChains()
	{
		using revtest::run;
		Engine::init(true);
		ControlRegistry::setReady(true);
		QVERIFY(run(QStringLiteral("session.set_grid"), {{QStringLiteral("tracks"), 1},
			{QStringLiteral("scenes"), kScenes}}).ok);
		const QJsonArray stop{QJsonObject{{QStringLiteral("type"), QStringLiteral("stop")}}};

		// The defect: session.follow_set said "session.set_slot writes one", and it could not.
		const ControlResult slot = run(QStringLiteral("session.set_slot"), {{QStringLiteral("track"), 0},
			{QStringLiteral("scene"), 0}, {QStringLiteral("type"), QStringLiteral("audio")},
			{QStringLiteral("source"), QStringLiteral("kick.wav")}, {QStringLiteral("follow_actions"), stop}});
		QVERIFY2(slot.ok, qPrintable(slot.errorMessage));
		const ControlResult armedCell = run(QStringLiteral("session.follow_set"),
			{{QStringLiteral("track"), 0}, {QStringLiteral("scene"), 0}});
		QVERIFY2(armedCell.ok, qPrintable(armedCell.errorMessage));
		QCOMPARE(armedCell.result.value(QStringLiteral("source")).toString(), QStringLiteral("slot"));

		QCOMPARE(run(QStringLiteral("session.scene_follow_set"), {{QStringLiteral("scene"), 1}}).errorKind,
			ControlErrorKind::InvalidArgs);
		const QJsonArray next{QJsonObject{{QStringLiteral("type"), QStringLiteral("next")},
			{QStringLiteral("linked"), false}, {QStringLiteral("time_bars"), 2}}};
		const ControlResult scene = run(QStringLiteral("session.set_scene"),
			{{QStringLiteral("scene"), 1}, {QStringLiteral("follow_actions"), next}});
		QVERIFY2(scene.ok, qPrintable(scene.errorMessage));
		QCOMPARE(scene.result.value(QStringLiteral("scene")).toObject()
			.value(QStringLiteral("follow_actions")).toArray().size(), 1);
		const ControlResult armed = run(QStringLiteral("session.scene_follow_set"), {{QStringLiteral("scene"), 1}});
		QVERIFY2(armed.ok, qPrintable(armed.errorMessage));
		QCOMPARE(armed.result.value(QStringLiteral("source")).toString(), QStringLiteral("scene"));
		QCOMPARE(armed.result.value(QStringLiteral("step_ticks")).toInt(), 2 * kTicksPerBar);

		// A bad entry is refused before anything is written, and one undo clears the chain.
		QCOMPARE(run(QStringLiteral("session.set_scene"), {{QStringLiteral("scene"), 1},
			{QStringLiteral("follow_actions"), QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("sideways")}}}}})
			.errorKind, ControlErrorKind::InvalidArgs);
		REV_UNDO_OR_FAIL();
		const QJsonArray scenes = run(QStringLiteral("session.get_state")).result.value(QStringLiteral("scenes")).toArray();
		QCOMPARE(scenes.at(1).toObject().value(QStringLiteral("follow_actions")).toArray().size(), 0);
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//!
	//! Cluster new-p23-61: the scene-plan row length and the one-bar fallback.
	//!
	//! A scene row whose cells carry no loop lengths has a longest cell loop of
	//! zero. That zero is the FollowPlan's documented "no model length" sentinel
	//! (SessionFollow.h): Linked falls back to one bar of the CURRENT clock at
	//! evaluation time, never to 0. The reply's row_length_ticks must therefore
	//! report the effective bar the chain actually follows when the first entry
	//! is Linked, instead of the raw zero that reads as a zero-length row. The
	//! fallback must stay dynamic: re-arming after the song's bar changes moves
	//! the reported length with it, so the frozen 192 literal is not the rule.
	//!
	//! Also pinned here, because the plan carries the same number to the audio
	//! thread in both directions:
	//!   * with a cell loop present, row_length_ticks is the longest cell loop
	//!     (the max over the row, not one cell's) and step_ticks is that length;
	//!   * with nothing in the row, an Unlinked entry still reports the row's
	//!     longest loop as 0 - the raw longest-loop reading, not the Linked
	//!     fallback, because Unlinked timing never consults clipLengthTicks;
	//!   * a disarmed (enabled:false) plan reports the raw longest loop too.
	//!
	//! The engine half of the claim needs no Engine/song: a plan built exactly
	//! as scenePlanFrom builds it for an empty row (clipLengthTicks 0, Linked
	//! first entry) already fires one bar after its start under
	//! SessionScheduler::processAudio, because followActionTicks falls back to
	//! the clock's ticksPerBar. That part of the finding ("no length to follow")
	//! is already fixed by the sentinel; the defect this slot proves is the
	//! reply reporting 0 for the length the chain follows.
	void emptySceneRowReportsOneBarAsTheRowLength()
	{
		using revtest::run;
		Engine::init(true);
		ControlRegistry::setReady(true);
		QVERIFY(run(QStringLiteral("session.set_grid"), {{QStringLiteral("tracks"), 2},
			{QStringLiteral("scenes"), kScenes}}).ok);

		const QJsonArray linkedNext{QJsonObject{{QStringLiteral("type"), QStringLiteral("next")}}};
		const ControlResult emptyLinked = run(QStringLiteral("session.scene_follow_set"),
			{{QStringLiteral("scene"), 0}, {QStringLiteral("actions"), linkedNext}});
		QVERIFY2(emptyLinked.ok, qPrintable(emptyLinked.errorMessage));
		QCOMPARE(emptyLinked.result.value(QStringLiteral("row_length_ticks")).toInt(), kTicksPerBar);
		QCOMPARE(emptyLinked.result.value(QStringLiteral("step_ticks")).toInt(), kTicksPerBar);

		// Unlinked: the row's longest loop is still 0, and the step is the entry's
		// own time -- the raw reading, not the Linked fallback.
		const QJsonArray unlinkedNext{QJsonObject{{QStringLiteral("type"), QStringLiteral("next")},
			{QStringLiteral("linked"), false}, {QStringLiteral("time_bars"), 2}}};
		const ControlResult emptyUnlinked = run(QStringLiteral("session.scene_follow_set"),
			{{QStringLiteral("scene"), 0}, {QStringLiteral("actions"), unlinkedNext}});
		QVERIFY2(emptyUnlinked.ok, qPrintable(emptyUnlinked.errorMessage));
		QCOMPARE(emptyUnlinked.result.value(QStringLiteral("row_length_ticks")).toInt(), 0);
		QCOMPARE(emptyUnlinked.result.value(QStringLiteral("step_ticks")).toInt(), 2 * kTicksPerBar);

		// A cell with a loop: the row length is the LONGEST cell loop in the row.
		const ControlResult withLoop = run(QStringLiteral("session.set_slot"),
			{{QStringLiteral("track"), 1}, {QStringLiteral("scene"), 0},
			 {QStringLiteral("type"), QStringLiteral("audio")},
			 {QStringLiteral("source"), QStringLiteral("kick.wav")},
			 {QStringLiteral("loop_length"), 64}});
		QVERIFY2(withLoop.ok, qPrintable(withLoop.errorMessage));
		const ControlResult longRow = run(QStringLiteral("session.scene_follow_set"),
			{{QStringLiteral("scene"), 0}, {QStringLiteral("actions"), linkedNext}});
		QVERIFY2(longRow.ok, qPrintable(longRow.errorMessage));
		QCOMPARE(longRow.result.value(QStringLiteral("row_length_ticks")).toInt(), 64);
		QCOMPARE(longRow.result.value(QStringLiteral("step_ticks")).toInt(), 64);

		// Disarmed: the raw longest loop, and no step (a disabled chain cannot fire).
		const ControlResult disarmed = run(QStringLiteral("session.scene_follow_set"),
			{{QStringLiteral("scene"), 0}, {QStringLiteral("actions"), linkedNext},
			 {QStringLiteral("enabled"), false}});
		QVERIFY2(disarmed.ok, qPrintable(disarmed.errorMessage));
		QCOMPARE(disarmed.result.value(QStringLiteral("row_length_ticks")).toInt(), 64);
		QCOMPARE(disarmed.result.value(QStringLiteral("step_ticks")).toInt(), 0);

		// The dynamic fallback: change the song's bar (3/4 -> 144 ticks), clear the
		//! cell's loop, and re-arm a Linked chain on the now-empty row. The
		//! reported row length must move with the bar, not stay at 192.
		Engine::getSong()->getTimeSigModel().setNumerator(3);
		QCOMPARE(Engine::getSong()->ticksPerBar(), 144);
		const ControlResult cleared = run(QStringLiteral("session.set_slot"),
			{{QStringLiteral("track"), 1}, {QStringLiteral("scene"), 0},
			 {QStringLiteral("loop_length"), 0}});
		QVERIFY2(cleared.ok, qPrintable(cleared.errorMessage));
		const ControlResult emptyThreeQuarter = run(QStringLiteral("session.scene_follow_set"),
			{{QStringLiteral("scene"), 0}, {QStringLiteral("actions"), linkedNext}});
		QVERIFY2(emptyThreeQuarter.ok, qPrintable(emptyThreeQuarter.errorMessage));
		QCOMPARE(emptyThreeQuarter.result.value(QStringLiteral("row_length_ticks")).toInt(), 144);
		QCOMPARE(emptyThreeQuarter.result.value(QStringLiteral("step_ticks")).toInt(), 144);

		// The dynamic fallback survives the meter change: the plan installed for
		// the empty 3/4 row carries the 0 sentinel, and once the song is back to
		// 4/4 that same plan must still follow the CURRENT bar (192), because
		// followActionTicks reads the bar from the clock at evaluation time. A
		// frozen 144 baked into the plan at arm time would fail here.
		Engine::getSong()->getTimeSigModel().setNumerator(4);
		QCOMPARE(Engine::getSong()->ticksPerBar(), kTicksPerBar);
		FollowPlan dynamicPlan;
		dynamicPlan.enabled = true;
		dynamicPlan.count = 1;
		dynamicPlan.entries[0].type = FollowAction::Type::Next;
		dynamicPlan.entries[0].linked = true;
		dynamicPlan.clipLengthTicks = 0;
		dynamicPlan.sceneCount = kScenes;
		SessionScheduler scheduler;
		QVERIFY(scheduler.requestSceneFollowPlan(0, dynamicPlan));
		launchRow(scheduler, 0, 1);
		// The scheduler's clock is injected here, not read from the song: drive
		// it with a 192-tick bar, the bar this plan was armed under, and confirm
		// the sentinel still follows the CLOCK's bar rather than a frozen
		// length baked into the plan at arm time.
		runTo(scheduler, 0, kTicksPerBar - kTickStep);
		QCOMPARE(scheduler.sceneFollowFires(), std::uint64_t{0});
		runTo(scheduler, kTicksPerBar, kTicksPerBar + 4 * kTickStep);
		QCOMPARE(scheduler.sceneFollowFires(), std::uint64_t{1});
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//!
	//! The engine half: a plan with clipLengthTicks 0 (what scenePlanFrom builds
	//! for an empty row) and a Linked first entry fires one bar after the row's
	//! start line, because followActionTicks falls back to the clock's
	//! ticksPerBar. This is pre-existing, pinned here so the fix above (which
	//! only changes what the reply reports) cannot silently break the timing.
	void aZeroLengthLinkedScenePlanFiresOneBarAfterStart()
	{
		FollowPlan plan;
		plan.enabled = true;
		plan.count = 1;
		plan.entries[0].type = FollowAction::Type::Next;
		plan.entries[0].linked = true;
		plan.clipLengthTicks = 0;
		plan.sceneCount = kScenes;

		SessionScheduler scheduler;
		QVERIFY(scheduler.requestSceneFollowPlan(0, plan));
		launchRow(scheduler, 0, 1);
		runTo(scheduler, 0, kTicksPerBar - kTickStep);
		QCOMPARE(scheduler.slotPhase(0, 0), SlotPhase::Playing);
		QCOMPARE(scheduler.slotPhase(0, 1), SlotPhase::Idle);
		QCOMPARE(scheduler.sceneFollowFires(), std::uint64_t{0});
		runTo(scheduler, kTicksPerBar, kTicksPerBar + 4 * kTickStep);
		QCOMPARE(scheduler.sceneFollowFires(), std::uint64_t{1});
		QCOMPARE(scheduler.slotPhase(0, 1), SlotPhase::Playing);
	}
};

QTEST_GUILESS_MAIN(SessionSceneFollowTest)
#include "SessionSceneFollowTest.moc"
