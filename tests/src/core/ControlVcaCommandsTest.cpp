/*
 * ControlVcaCommandsTest.cpp - the `vca.*` command group's SURFACE half (SPEC
 *                              A11-A16; the 0.3.0 ladder's OWNER-31 item 11,
 *                              "phase-locked multitrack edit groups").
 *
 * The group is proved by two registered suites, split because Gate 7 refuses a
 * NEW file over 500 lines (this one and its sibling were one file at 613): THIS
 * file holds the surface claims - the fourteen ids and their schemas, the A16
 * contract rows and their classes, the typed refusals every junk argument must
 * produce (the property the agent-surface sweep depends on), the fader's
 * measured effect (members scaled, no member's own fader written) and
 * membership's single-valuedness, each with the one-undo inverse. The EDIT half -
 * the phase-locked move across several tracks, the unlocked/skipped reporting,
 * the lock's refusals and the entity's own edit set in the mixer element - is
 * ControlVcaEditGroupsTest.cpp. The helpers both halves use, and the reason they
 * are shared rather than duplicated, are in ControlVcaTestSupport.h.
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

#include <QDomDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <cmath>
#include <limits>

#include "Clip.h"
#include "ControlRegistry.h"
#include "ControlReversibility.h"
#include "ControlVcaTestSupport.h"
#include "Engine.h"
#include "Mixer.h"
#include "ProjectJournal.h"
#include "Track.h"

using namespace lmms;
using namespace revtest;
using namespace vcatest;

class ControlVcaCommandsTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
		Engine::init(true);
		ControlRegistry::setReady(true);
		// The group commands need channels to assign; the default mix owns
		// master plus whatever the engine made, which is not a contract this
		// test should depend on.
		while (Engine::mixer() != nullptr && Engine::mixer()->numChannels() < 4)
		{
			Engine::mixer()->createChannel();
		}
		QVERIFY2(Engine::mixer() != nullptr && Engine::mixer()->numChannels() >= 4,
			"the test mix could not be given four channels");
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}
	// -- 1. the ids, the schemas, the contract rows -------------------------

	//! Every id of the group is registered, declares its group/verb, and
	//! declares BOTH schemas (an agent that cannot read the argument schema
	//! cannot call the command; one that cannot read the result schema cannot
	//! check it).
	void theGroupRegistersItsFourteenIds()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		QCOMPARE(vcaIds().size(), 14);
		for (const QString& id : vcaIds())
		{
			const ControlCommand* cmd = registry->command(id);
			QVERIFY2(cmd != nullptr, qPrintable(id + " is not registered"));
			QCOMPARE(cmd->group, QStringLiteral("vca"));
			QCOMPARE(cmd->id, id);
			QVERIFY2(!cmd->verb.isEmpty(), qPrintable(id + " declares no verb"));
			QVERIFY2(!cmd->description.isEmpty(), qPrintable(id + " declares no description"));
			QVERIFY2(!cmd->argsSchema.isEmpty(), qPrintable(id + " declares no argument schema"));
			QVERIFY2(!cmd->resultSchema.isEmpty(), qPrintable(id + " declares no result schema"));
		}
		// `vca.list` and `vca.get_state` are the only reads; the other twelve
		// write.
		for (const QString& id : vcaIds())
		{
			const ControlCommand* cmd = registry->command(id);
			QCOMPARE(cmd->mutating, !vcaReads().contains(id));
		}
		evidence(QStringLiteral("ids=%1 registered=1 reads=%2 mutating=%3")
			.arg(vcaIds().size()).arg(vcaReads().size()).arg(vcaIds().size() - vcaReads().size()));
	}

	//! The A16 contract table has a row for every id, the class agrees with the
	//! behaviour (a read writes nothing; every writer here has an inverse), and
	//! every row states a non-empty reason and mechanism.
	void everyIdHasAContractRow()
	{
		const control::ReversibilityTable& table = control::ReversibilityTable::instance();
		int trueInverse = 0;
		int notMutating = 0;
		for (const QString& id : vcaIds())
		{
			const control::ReversibilityEntry* row = table.lookup(id);
			QVERIFY2(row != nullptr, qPrintable(QStringLiteral("no contract row for %1").arg(id)));
			QVERIFY2(!row->reason.isEmpty(), qPrintable(id + " has an empty reason"));
			QVERIFY2(!row->mechanism.isEmpty(), qPrintable(id + " has an empty mechanism"));
			if (vcaReads().contains(id))
			{
				QCOMPARE(row->cls, control::ReversibilityClass::NotMutating);
				++notMutating;
				continue;
			}
			QCOMPARE(row->cls, control::ReversibilityClass::TrueInverse);
			QVERIFY2(row->reversible, qPrintable(id + " claims an inverse but is not reversible"));
			++trueInverse;
		}
		QCOMPARE(trueInverse, 12);
		QCOMPARE(notMutating, 2);
		evidence(QStringLiteral("contract_rows=%1 true_inverse=%2 not_mutating=%3")
			.arg(vcaIds().size()).arg(trueInverse).arg(notMutating));
	}

	// -- 2. junk arguments are TYPED refusals ------------------------------

	//! The property the agent-surface sweep depends on: every handler survives
	//! an empty, malformed or absent argument with a typed error and touches
	//! nothing. `vca.get_state` on a malformed id is invalid_args, on a
	//! well-formed unknown id not_found - never a silent success.
	void junkArgumentsAreTypedRefusals()
	{
		const QVector<QPair<QString, QJsonObject>> junk = {
			{QStringLiteral("vca.get_state"), QJsonObject{}},
			{QStringLiteral("vca.get_state"), {{QStringLiteral("group"), QString()}}},
			{QStringLiteral("vca.get_state"), {{QStringLiteral("group"), 0}}},
			{QStringLiteral("vca.get_state"), {{QStringLiteral("group"), QStringLiteral("vca-9999")}}},
			{QStringLiteral("vca.get_state"), {{QStringLiteral("group"), QStringLiteral("ch-0")}}},
			{QStringLiteral("vca.remove"), {{QStringLiteral("group"), QStringLiteral("nonsense")}}},
			{QStringLiteral("vca.rename"), {{QStringLiteral("group"), QStringLiteral("vca-9999")},
				{QStringLiteral("name"), QStringLiteral("x")}}},
			{QStringLiteral("vca.set_gain"), {{QStringLiteral("group"), QStringLiteral("vca-9999")},
				{QStringLiteral("gain"), 1.0}}},
			{QStringLiteral("vca.assign"), {{QStringLiteral("group"), QStringLiteral("vca-9999")},
				{QStringLiteral("channel"), QStringLiteral("ch-1")}}},
			{QStringLiteral("vca.track_add"), {{QStringLiteral("group"), QStringLiteral("vca-9999")},
				{QStringLiteral("track"), QStringLiteral("trk-0")}}},
			{QStringLiteral("vca.edit_move"), {{QStringLiteral("group"), QStringLiteral("vca-9999")},
				{QStringLiteral("clip"), QStringLiteral("clip-0")},
				{QStringLiteral("position"), 0}}},
		};
		for (const auto& pair : junk)
		{
			const ControlResult result = run(pair.first, pair.second);
			QVERIFY2(!result.ok,
				qPrintable(QStringLiteral("%1 accepted junk %2")
					.arg(pair.first, QString::fromUtf8(QJsonDocument(pair.second)
						.toJson(QJsonDocument::Compact)))));
			QVERIFY2(result.errorKind == ControlErrorKind::InvalidArgs
					|| result.errorKind == ControlErrorKind::NotFound,
				qPrintable(QStringLiteral("%1 refused junk with %2, not invalid_args/not_found: %3")
					.arg(pair.first, controlErrorKindName(result.errorKind), result.errorMessage)));
			QVERIFY2(!result.errorMessage.isEmpty(),
				qPrintable(pair.first + " refused junk with no message"));
		}
		// Nothing above created anything.
		QCOMPARE(Engine::mixer()->vcaGroups().size(), static_cast<std::size_t>(0));
		evidence(QStringLiteral("junk_cases=%1 all_typed=1 groups_created=0").arg(junk.size()));
	}

	//! A stale channel position cannot crash either read that serializes group state.
	void staleMembersAreSkippedFromStateReads()
	{
		clearGroups();
		Mixer* mixer = Engine::mixer();
		VcaGroup* group = mixer->createVcaGroup(QStringLiteral("Stale"));
		QVERIFY(group != nullptr);
		QVERIFY(group->addMember(1));
		QVERIFY(group->addMember(static_cast<mix_ch_t>(mixer->numChannels())));
		const QString groupId = QStringLiteral("vca-%1").arg(group->id());

		const ControlResult state = run(QStringLiteral("vca.get_state"), {{QStringLiteral("group"), groupId}});
		QVERIFY2(state.ok, qPrintable(state.errorMessage));
		QCOMPARE(state.result.value(QStringLiteral("member_count")).toInt(), 1);
		QCOMPARE(state.result.value(QStringLiteral("members")).toArray().size(), 1);
		QCOMPARE(state.result.value(QStringLiteral("members")).toArray().first().toObject()
			.value(QStringLiteral("channel")).toString(), channelId(1));

		const ControlResult listed = run(QStringLiteral("vca.list"));
		QVERIFY2(listed.ok, qPrintable(listed.errorMessage));
		const QJsonArray groups = listed.result.value(QStringLiteral("groups")).toArray();
		QCOMPARE(groups.size(), 1);
		QCOMPARE(groups.first().toObject().value(QStringLiteral("member_count")).toInt(), 1);
		QVERIFY(mixer->deleteVcaGroup(group->id()));
	}

	//! BUG 12 (cluster new-p18-12): `vca-<n>` names a group's STABLE id, not its
	//! vector position. Create three groups, remove the lowest-numbered one,
	//! then address the survivors by the ids returned in their state: each must
	//! still resolve to ITSELF (same id, name and fader), and re-addressing a
	//! positional slot must not silently pick a different group. A resolver
	//! that index-addressed `vcaGroups()[n]` would, after the removal of
	//! vca-0, return the vca-2 group for `vca-1` and find nothing for `vca-2`.
	//! Also pins the direct `Mixer::vcaGroup(id)` contract the resolver and
	//! every undo closure rely on, with a hole at id 0 and the surviving ids
	//! deliberately larger than the surviving count.
	void aSurvivingGroupResolvesByItsStableIdAfterALowerGroupIsRemoved()
	{
		clearGroups();
		Mixer* mixer = Engine::mixer();
		QVERIFY(mixer != nullptr);

		const QString first = createGroup(QStringLiteral("Stable first"));
		const QString second = createGroup(QStringLiteral("Stable second"));
		const QString third = createGroup(QStringLiteral("Stable third"));
		QVERIFY2(!first.isEmpty() && !second.isEmpty() && !third.isEmpty(),
			"vca.create failed for a fixture group");
		QVERIFY(first != second && second != third && first != third);
		QVERIFY(run(QStringLiteral("vca.set_gain"),
			{{QStringLiteral("group"), second}, {QStringLiteral("gain"), 0.25}}).ok);
		QVERIFY(run(QStringLiteral("vca.set_gain"),
			{{QStringLiteral("group"), third}, {QStringLiteral("gain"), 0.75}}).ok);

		const int firstId = first.mid(QStringLiteral("vca-").size()).toInt();
		const int secondId = second.mid(QStringLiteral("vca-").size()).toInt();
		const int thirdId = third.mid(QStringLiteral("vca-").size()).toInt();
		QVERIFY2(firstId >= 0 && secondId > firstId && thirdId > secondId,
			"fixture ids are not increasing");
		QCOMPARE(mixer->vcaGroup(secondId)->id(), secondId);
		QCOMPARE(mixer->vcaGroup(secondId)->name(), QStringLiteral("Stable second"));
		QCOMPARE(mixer->vcaGroup(thirdId)->id(), thirdId);
		QCOMPARE(mixer->vcaGroup(firstId)->id(), firstId);

		QVERIFY(run(QStringLiteral("vca.remove"), {{QStringLiteral("group"), first}}).ok);
		QCOMPARE(static_cast<int>(mixer->vcaGroups().size()), 2);

		// The direct lookup by stable id survives the hole at firstId: both
		// survivors are still found, by id, and no survivor answers for the
		// removed id.
		QVERIFY2(mixer->vcaGroup(firstId) == nullptr,
			"the removed group still resolves by its old id");
		QVERIFY(mixer->vcaGroup(secondId) != nullptr);
		QCOMPARE(mixer->vcaGroup(secondId)->id(), secondId);
		QCOMPARE(mixer->vcaGroup(secondId)->name(), QStringLiteral("Stable second"));
		QVERIFY(mixer->vcaGroup(thirdId) != nullptr);
		QCOMPARE(mixer->vcaGroup(thirdId)->id(), thirdId);
		QCOMPARE(mixer->vcaGroup(thirdId)->name(), QStringLiteral("Stable third"));
		// With only 2 groups surviving, a positional read `vcaGroups()[secondId]`
		// names the NEXT group (or runs off the end for thirdId): guard that
		// this case really exercises the hole rather than a coincidental
		// alignment of id and position.
		QVERIFY2(thirdId >= static_cast<int>(mixer->vcaGroups().size()),
			"fixture does not put a surviving id at/past the surviving count");
		QVERIFY2(mixer->vcaGroups()[static_cast<std::size_t>(secondId)]->id() != secondId,
			"fixture: positional slot secondId already holds its own group");

		// The wire resolver `vca-<n>` through `vca.get_state` and a mutating
		// command must reach the SAME group the id names, never a positional
		// neighbour: after removing the lowest group, `vca-1` is the second
		// group (gain 0.25) and `vca-2` is the third (gain 0.75).
		const ControlResult secondState = run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), second}});
		QVERIFY2(secondState.ok, qPrintable(secondState.errorMessage));
		QCOMPARE(secondState.result.value(QStringLiteral("id")).toString(), second);
		QCOMPARE(secondState.result.value(QStringLiteral("name")).toString(),
			QStringLiteral("Stable second"));
		QCOMPARE(secondState.result.value(QStringLiteral("volume")).toDouble(), 0.25);

		const ControlResult thirdState = run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), third}});
		QVERIFY2(thirdState.ok, qPrintable(thirdState.errorMessage));
		QCOMPARE(thirdState.result.value(QStringLiteral("id")).toString(), third);
		QCOMPARE(thirdState.result.value(QStringLiteral("name")).toString(),
			QStringLiteral("Stable third"));
		QCOMPARE(thirdState.result.value(QStringLiteral("volume")).toDouble(), 0.75);

		const ControlResult gone = run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), first}});
		QVERIFY2(!gone.ok, "the removed group's vca-<n> still resolved");
		QCOMPARE(gone.errorKind, ControlErrorKind::NotFound);

		// A mutating command addressed by stable id writes only that group.
		QVERIFY(run(QStringLiteral("vca.set_gain"),
			{{QStringLiteral("group"), third}, {QStringLiteral("gain"), 0.5}}).ok);
		QCOMPARE(run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), second}}).result.value(QStringLiteral("volume")).toDouble(), 0.25);
		QCOMPARE(run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), third}}).result.value(QStringLiteral("volume")).toDouble(), 0.5);

		// A never-created id past the end is a typed NotFound, not a
		// positional read past the vector.
		const QString never = QStringLiteral("vca-%1").arg(thirdId + 100);
		const ControlResult absent = run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), never}});
		QVERIFY2(!absent.ok, "a never-created vca-<n> resolved to some group");
		QCOMPARE(absent.errorKind, ControlErrorKind::NotFound);

		evidence(QStringLiteral("removed=%1 surviving=%2,%3 removed_resolves=0 positional_slot2_would_miss=1")
			.arg(first, second, third));
		(void)firstId;
	}

	// -- 3. the measured effect --------------------------------------------

	//! The fader SCALES: the members' published gain follows the group, and not
	//! one member's own fader model is written - which is the whole reason the
	//! move is exactly reversible (the register's "easy to get wrong").
	void theFaderScalesMembersWithoutWritingTheirOwnFaders()
	{
		clearGroups();
		Mixer* mixer = Engine::mixer();
		const int channels = static_cast<int>(mixer->numChannels());
		QVERIFY2(channels >= 3, "the test mix has fewer than three channels");

		const QString group = createGroup();
		QVERIFY2(!group.isEmpty(), "vca.create failed");
		QVERIFY(run(QStringLiteral("vca.assign"), {{QStringLiteral("group"), group},
			{QStringLiteral("channel"), channelId(1)}}).ok);
		QVERIFY(run(QStringLiteral("vca.assign"), {{QStringLiteral("group"), group},
			{QStringLiteral("channel"), channelId(2)}}).ok);

		const float memberBefore = mixer->mixerChannel(1)->m_volumeModel.value();
		const ControlResult moved = run(QStringLiteral("vca.set_gain"),
			{{QStringLiteral("group"), group}, {QStringLiteral("gain"), 0.5}});
		QVERIFY2(moved.ok, qPrintable(moved.errorMessage));
		QCOMPARE(moved.result.value(QStringLiteral("gain")).toDouble(), 0.5);

		QCOMPARE(memberGain(group, channelId(1)), 0.5);
		QCOMPARE(memberGain(group, channelId(2)), 0.5);
		QVERIFY2(mixer->mixerChannel(1)->m_volumeModel.value() == memberBefore,
			"the group wrote a member's own fader model");
		// A channel that is not in the group publishes unity.
		QCOMPARE(static_cast<double>(mixer->mixerChannel(3)->vcaGain()), 1.0);

		// SPEC A16: the group fader's own checkpoint is the inverse.
		REV_UNDO_OR_FAIL();
		QCOMPARE(run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), group}}).result.value(QStringLiteral("volume")).toDouble(),
			1.0);
		QCOMPARE(static_cast<double>(mixer->mixerChannel(1)->vcaGain()), 1.0);
		QVERIFY(mixer->mixerChannel(1)->m_volumeModel.value() == memberBefore);
		evidence(QStringLiteral("fader=0.5 member_gain=0.5 member_fader_written=0 undo=1"));
	}

	//! A channel is in at most one group, master is in none, and a channel that
	//! is not a member cannot be unassigned - each as its own typed refusal,
	//! because a silent success would hide a wrong id.
	void membershipIsSingleValuedAndTyped()
	{
		clearGroups();
		Mixer* mixer = Engine::mixer();
		const QString first = createGroup(QStringLiteral("First"));
		const QString second = createGroup(QStringLiteral("Second"));
		QVERIFY(!first.isEmpty());
		QVERIFY(!second.isEmpty());
		QVERIFY(first != second);

		QVERIFY(run(QStringLiteral("vca.assign"), {{QStringLiteral("group"), first},
			{QStringLiteral("channel"), channelId(1)}}).ok);
		const ControlResult twice = run(QStringLiteral("vca.assign"),
			{{QStringLiteral("group"), first}, {QStringLiteral("channel"), channelId(1)}});
		QVERIFY2(!twice.ok, "assigning a channel to the group it is already in succeeded");
		QCOMPARE(twice.errorKind, ControlErrorKind::Refused);

		const ControlResult elsewhere = run(QStringLiteral("vca.assign"),
			{{QStringLiteral("group"), second}, {QStringLiteral("channel"), channelId(1)}});
		QVERIFY2(!elsewhere.ok, "a channel was allowed into two groups at once");
		QCOMPARE(elsewhere.errorKind, ControlErrorKind::Refused);
		QVERIFY2(elsewhere.errorMessage.contains(first),
			qPrintable("the refusal does not name the holding group: " + elsewhere.errorMessage));

		const ControlResult master = run(QStringLiteral("vca.assign"),
			{{QStringLiteral("group"), first}, {QStringLiteral("channel"), channelId(0)}});
		QVERIFY2(!master.ok, "ch-0 (master) was accepted as a group member");
		QCOMPARE(master.errorKind, ControlErrorKind::Refused);

		const ControlResult ghost = run(QStringLiteral("vca.unassign"),
			{{QStringLiteral("group"), second}, {QStringLiteral("channel"), channelId(2)}});
		QVERIFY2(!ghost.ok, "unassigning a channel that is not a member succeeded");
		QCOMPARE(ghost.errorKind, ControlErrorKind::Refused);

		// The membership round trip is ONE undo step each way.
		REV_UNDO_OR_FAIL();
		QCOMPARE(run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), first}}).result.value(QStringLiteral("member_count")).toInt(),
			0);
		QCOMPARE(static_cast<double>(mixer->mixerChannel(1)->vcaGain()), 1.0);
		evidence(QStringLiteral("double_assign_refused=1 cross_group_refused=1 master_refused=1 "
			"ghost_unassign_refused=1 undo_membership=1"));
	}

	//! The command must trust the engine mutation result before claiming a
	//! successful transaction. A detached live group makes addMember refuse
	//! after the argument resolver has accepted an `also:true` request.
	void failedAssignmentMutationLeavesNoUndoOrTransaction()
	{
		clearGroups();
		Mixer* mixer = Engine::mixer();
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(mixer != nullptr);
		QVERIFY(journal != nullptr);

		const QString first = createGroup(QStringLiteral("First member"));
		const QString second = createGroup(QStringLiteral("Shared member"));
		QVERIFY(!first.isEmpty());
		QVERIFY(!second.isEmpty());
		QVERIFY(run(QStringLiteral("vca.assign"), {{QStringLiteral("group"), first},
			{QStringLiteral("channel"), channelId(1)}}).ok);
		QVERIFY(run(QStringLiteral("vca.set_gain"), {{QStringLiteral("group"), first},
			{QStringLiteral("gain"), 0.5}}).ok);
		QVERIFY(run(QStringLiteral("vca.set_gain"), {{QStringLiteral("group"), second},
			{QStringLiteral("gain"), 0.25}}).ok);

		const int depthBeforeCrossGroup = journal->undoDepth();
		const int transactionsBeforeCrossGroup = run(QStringLiteral("control.transactions"))
			.result.value(QStringLiteral("transactions")).toArray().size();
		const ControlResult crossGroup = run(QStringLiteral("vca.assign"),
			{{QStringLiteral("group"), second}, {QStringLiteral("channel"), channelId(1)}});
		QVERIFY2(!crossGroup.ok, "default cross-group assign reported success");
		QCOMPARE(crossGroup.errorKind, ControlErrorKind::Refused);
		QVERIFY(crossGroup.errorMessage.contains(first));
		QCOMPARE(journal->undoDepth(), depthBeforeCrossGroup);
		QCOMPARE(run(QStringLiteral("control.transactions"))
			.result.value(QStringLiteral("transactions")).toArray().size(), transactionsBeforeCrossGroup);
		QCOMPARE(memberGain(second, channelId(1)), -1.0);
		QCOMPARE(static_cast<double>(mixer->mixerChannel(1)->vcaGain()), 0.5);

		const ControlResult shared = run(QStringLiteral("vca.assign"),
			{{QStringLiteral("group"), second}, {QStringLiteral("channel"), channelId(1)},
				{QStringLiteral("also"), true}});
		QVERIFY2(shared.ok, qPrintable(shared.errorMessage));
		QCOMPARE(run(QStringLiteral("vca.get_state"), {{QStringLiteral("group"), first}})
			.result.value(QStringLiteral("member_count")).toInt(), 1);
		QCOMPARE(run(QStringLiteral("vca.get_state"), {{QStringLiteral("group"), second}})
			.result.value(QStringLiteral("member_count")).toInt(), 1);
		QCOMPARE(run(QStringLiteral("vca.get_state"), {{QStringLiteral("group"), first}})
			.result.value(QStringLiteral("volume")).toDouble(), 0.5);
		QCOMPARE(run(QStringLiteral("vca.get_state"), {{QStringLiteral("group"), second}})
			.result.value(QStringLiteral("volume")).toDouble(), 0.25);
		QCOMPARE(static_cast<double>(mixer->mixerChannel(1)->vcaGain()), 0.125);
		REV_UNDO_OR_FAIL();
		QCOMPARE(memberGain(second, channelId(1)), -1.0);
		QCOMPARE(static_cast<double>(mixer->mixerChannel(1)->vcaGain()), 0.5);

		const QString detachedId = createGroup(QStringLiteral("Detached target"));
		QVERIFY(!detachedId.isEmpty());
		const QString detachedWireId = run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), detachedId}}).result.value(QStringLiteral("id")).toString();
		const int detachedGroupId = detachedWireId.mid(QStringLiteral("vca-").size()).toInt();
		VcaGroup* detached = mixer->vcaGroup(detachedGroupId);
		QVERIFY(detached != nullptr);
		detached->detach();
		const int depthBeforeFailure = journal->undoDepth();
		const int transactionsBeforeFailure = run(QStringLiteral("control.transactions"))
			.result.value(QStringLiteral("transactions")).toArray().size();
		const ControlResult failed = run(QStringLiteral("vca.assign"),
			{{QStringLiteral("group"), detachedId}, {QStringLiteral("channel"), channelId(2)},
				{QStringLiteral("also"), true}});
		QVERIFY2(!failed.ok, "a refused VcaGroup::addMember mutation reported success");
		QCOMPARE(failed.errorKind, ControlErrorKind::Refused);
		QCOMPARE(journal->undoDepth(), depthBeforeFailure);
		QCOMPARE(run(QStringLiteral("control.transactions"))
			.result.value(QStringLiteral("transactions")).toArray().size(), transactionsBeforeFailure);
		QCOMPARE(run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), detachedId}}).result.value(QStringLiteral("member_count")).toInt(), 0);
		QCOMPARE(static_cast<double>(mixer->mixerChannel(2)->vcaGain()), 1.0);
		evidence(QStringLiteral("cross_group_refused=1 also_shared_gain=0.125 add_member_refusal=1 "
			"undo_depth_unchanged=1 transaction_unchanged=1"));
	}

	//! A transaction inverse must restore every exclusive solo flag and the
	//! channel mutes it displaced, even after the bounded journal evicts it.
	void replayingSoloInverseRestoresPreviousExclusiveSolo()
	{
		clearGroups();
		Mixer* mixer = Engine::mixer();
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(mixer != nullptr);
		QVERIFY(journal != nullptr);
		const QString first = createGroup(QStringLiteral("Solo A"));
		const QString second = createGroup(QStringLiteral("Solo B"));
		QVERIFY(!first.isEmpty());
		QVERIFY(!second.isEmpty());
		QVERIFY(run(QStringLiteral("vca.assign"), {{QStringLiteral("group"), first},
			{QStringLiteral("channel"), channelId(1)}}).ok);
		QVERIFY(run(QStringLiteral("vca.assign"), {{QStringLiteral("group"), second},
			{QStringLiteral("channel"), channelId(2)}}).ok);
		for (int ch = 1; ch < static_cast<int>(mixer->numChannels()); ++ch)
		{
			mixer->mixerChannel(ch)->m_muteModel.setValue(ch == 3);
		}
		QVector<bool> originalMutes;
		for (int ch = 1; ch < static_cast<int>(mixer->numChannels()); ++ch)
		{
			originalMutes.append(mixer->mixerChannel(ch)->m_muteModel.value());
		}
		QVERIFY(run(QStringLiteral("vca.set_solo"),
			{{QStringLiteral("group"), first}, {QStringLiteral("soloed"), true}}).ok);
		QVector<bool> beforeSecondSoloMutes;
		for (int ch = 1; ch < static_cast<int>(mixer->numChannels()); ++ch)
		{
			beforeSecondSoloMutes.append(mixer->mixerChannel(ch)->m_muteModel.value());
		}

		const int oldCap = journal->maxUndoStates();
		QVERIFY(journal->setMaxUndoStates(1));
		const int evictedBefore = journal->evictedSteps();
		const ControlResult secondSolo = run(QStringLiteral("vca.set_solo"),
			{{QStringLiteral("group"), second}, {QStringLiteral("soloed"), true}});
		QVERIFY2(secondSolo.ok, qPrintable(secondSolo.errorMessage));
		const QJsonObject inverse = stateOf(QStringLiteral("vca.set_solo"))
			.value(QStringLiteral("inverse")).toObject();
		QCOMPARE(journal->undoDepth(), 1);
		QVERIFY(run(QStringLiteral("vca.set_gain"),
			{{QStringLiteral("group"), second}, {QStringLiteral("gain"), 0.75}}).ok);
		QVERIFY(journal->evictedSteps() > evictedBefore);
		const ControlResult restored = run(inverse.value(QStringLiteral("op")).toString(),
			inverse.value(QStringLiteral("args")).toObject());
		QVERIFY2(restored.ok, qPrintable(restored.errorMessage));
		const bool firstRestored = run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), first}}).result.value(QStringLiteral("soloed")).toBool();
		const bool secondCleared = !run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), second}}).result.value(QStringLiteral("soloed")).toBool();
		QVector<bool> restoredMutes;
		for (int ch = 1; ch < static_cast<int>(mixer->numChannels()); ++ch)
		{
			restoredMutes.append(mixer->mixerChannel(ch)->m_muteModel.value());
		}
		const ControlResult unsoloed = run(QStringLiteral("vca.set_solo"),
			{{QStringLiteral("group"), first}, {QStringLiteral("soloed"), false}});
		QVERIFY2(unsoloed.ok, qPrintable(unsoloed.errorMessage));
		QVector<bool> finalMutes;
		for (int ch = 1; ch < static_cast<int>(mixer->numChannels()); ++ch)
		{
			finalMutes.append(mixer->mixerChannel(ch)->m_muteModel.value());
		}
		QVERIFY(journal->setMaxUndoStates(oldCap));

		QVERIFY2(firstRestored, "replaying B's inverse left A unsoloed");
		QVERIFY(secondCleared);
		QCOMPARE(restoredMutes, beforeSecondSoloMutes);
		QCOMPARE(finalMutes, originalMutes);
		evidence(QStringLiteral("solo_inverse_restored_prior_group=1 channel_mutes=1 "
			"unsolo_restored_original_mutes=1 journal_evicted=1"));
	}

	//! The pre-solo cache can be stale while no solo is active: a later manual
	//! mute edit changes the model but does not rewrite that transient cache.
	void soloUndoRestoresPreSoloMuteCache()
	{
		clearGroups();
		Mixer* mixer = Engine::mixer();
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(mixer != nullptr);
		QVERIFY(journal != nullptr);
		const QString group = createGroup(QStringLiteral("Cache restore"));
		QVERIFY(!group.isEmpty());
		QVERIFY(run(QStringLiteral("vca.assign"), {{QStringLiteral("group"), group},
			{QStringLiteral("channel"), channelId(1)}}).ok);

		const bool wasJournalling = journal->isJournalling();
		journal->setJournalling(false);
		for (int ch = 1; ch < static_cast<int>(mixer->numChannels()); ++ch)
		{
			mixer->mixerChannel(ch)->m_muteModel.setValue(ch == 3);
		}
		journal->setJournalling(wasJournalling);
		QVERIFY(run(QStringLiteral("vca.set_solo"),
			{{QStringLiteral("group"), group}, {QStringLiteral("soloed"), true}}).ok);
		QVERIFY(run(QStringLiteral("vca.set_solo"),
			{{QStringLiteral("group"), group}, {QStringLiteral("soloed"), false}}).ok);

		// A user mute edit while solo is inactive changes the models but leaves
		// the previous cache available for the command's undo checkpoint.
		journal->setJournalling(false);
		for (int ch = 1; ch < static_cast<int>(mixer->numChannels()); ++ch)
		{
			mixer->mixerChannel(ch)->m_muteModel.setValue(ch == 2);
		}
		journal->setJournalling(wasJournalling);
		QVector<bool> cacheBefore;
		QVector<bool> changedMutes;
		for (int ch = 1; ch < static_cast<int>(mixer->numChannels()); ++ch)
		{
			cacheBefore.append(mixer->mixerChannel(ch)->m_muteBeforeSolo);
			changedMutes.append(mixer->mixerChannel(ch)->m_muteModel.value());
		}
		QVERIFY(run(QStringLiteral("vca.set_solo"),
			{{QStringLiteral("group"), group}, {QStringLiteral("soloed"), true}}).ok);
		QVector<bool> cacheAfterSolo;
		for (int ch = 1; ch < static_cast<int>(mixer->numChannels()); ++ch)
		{
			cacheAfterSolo.append(mixer->mixerChannel(ch)->m_muteBeforeSolo);
		}
		QVERIFY(cacheAfterSolo != cacheBefore);
		REV_UNDO_OR_FAIL();

		QVector<bool> cacheAfterUndo;
		QVector<bool> mutesAfterUndo;
		for (int ch = 1; ch < static_cast<int>(mixer->numChannels()); ++ch)
		{
			cacheAfterUndo.append(mixer->mixerChannel(ch)->m_muteBeforeSolo);
			mutesAfterUndo.append(mixer->mixerChannel(ch)->m_muteModel.value());
		}
		QCOMPARE(cacheAfterUndo, cacheBefore);
		QCOMPARE(mutesAfterUndo, changedMutes);
		evidence(QStringLiteral("solo_undo_restored_mute_models=1 pre_solo_cache=1"));
	}

	//! Cluster new-p12-58: solo A, then solo B, then undo B through the
	//! journal. The undo must bring A back as the active solo with the
	//! transient pre-solo cache that A soloing captured (the original
	//! mutes), so unsoloing A afterwards restores those original mutes
	//! rather than B's transition state.
	void undoingSecondGroupSoloRestoresFirstGroupPreSoloCache()
	{
		clearGroups();
		Mixer* mixer = Engine::mixer();
		QVERIFY(mixer != nullptr);
		const QString first = createGroup(QStringLiteral("Undo A"));
		const QString second = createGroup(QStringLiteral("Undo B"));
		QVERIFY(!first.isEmpty());
		QVERIFY(!second.isEmpty());
		QVERIFY(run(QStringLiteral("vca.assign"), {{QStringLiteral("group"), first},
			{QStringLiteral("channel"), channelId(1)}}).ok);
		QVERIFY(run(QStringLiteral("vca.assign"), {{QStringLiteral("group"), second},
			{QStringLiteral("channel"), channelId(2)}}).ok);
		for (int ch = 1; ch < static_cast<int>(mixer->numChannels()); ++ch)
		{
			mixer->mixerChannel(ch)->m_muteModel.setValue(ch == 3);
		}
		QVector<bool> originalMutes;
		for (int ch = 1; ch < static_cast<int>(mixer->numChannels()); ++ch)
		{
			originalMutes.append(mixer->mixerChannel(ch)->m_muteModel.value());
		}
		QVERIFY(run(QStringLiteral("vca.set_solo"),
			{{QStringLiteral("group"), first}, {QStringLiteral("soloed"), true}}).ok);
		QVector<bool> mutesBeforeSecondSolo;
		QVector<bool> cacheBeforeSecondSolo;
		for (int ch = 1; ch < static_cast<int>(mixer->numChannels()); ++ch)
		{
			mutesBeforeSecondSolo.append(mixer->mixerChannel(ch)->m_muteModel.value());
			cacheBeforeSecondSolo.append(mixer->mixerChannel(ch)->m_muteBeforeSolo);
		}
		QCOMPARE(cacheBeforeSecondSolo, originalMutes);
		QVERIFY(run(QStringLiteral("vca.set_solo"),
			{{QStringLiteral("group"), second}, {QStringLiteral("soloed"), true}}).ok);

		REV_UNDO_OR_FAIL();

		QVERIFY2(run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), first}}).result.value(QStringLiteral("soloed")).toBool(),
			"undoing B's solo left A unsoloed");
		QVERIFY2(!run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), second}}).result.value(QStringLiteral("soloed")).toBool(),
			"undoing B's solo left B soloed");
		QVector<bool> mutesAfterUndo;
		QVector<bool> cacheAfterUndo;
		for (int ch = 1; ch < static_cast<int>(mixer->numChannels()); ++ch)
		{
			mutesAfterUndo.append(mixer->mixerChannel(ch)->m_muteModel.value());
			cacheAfterUndo.append(mixer->mixerChannel(ch)->m_muteBeforeSolo);
		}
		QCOMPARE(mutesAfterUndo, mutesBeforeSecondSolo);
		QCOMPARE(cacheAfterUndo, cacheBeforeSecondSolo);

		// Redoing B's solo must land on B's active-solo state with the same
		// pre-solo cache, and undoing it again returns to A's.
		const ControlResult redone = run(QStringLiteral("control.redo"));
		QVERIFY2(redone.ok, qPrintable(redone.errorMessage));
		QVERIFY(redone.result.value(QStringLiteral("redone")).toBool());
		QVERIFY2(run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), second}}).result.value(QStringLiteral("soloed")).toBool(),
			"redoing B's solo left B unsoloed");
		QVector<bool> cacheAfterRedo;
		for (int ch = 1; ch < static_cast<int>(mixer->numChannels()); ++ch)
		{
			cacheAfterRedo.append(mixer->mixerChannel(ch)->m_muteBeforeSolo);
		}
		QCOMPARE(cacheAfterRedo, cacheBeforeSecondSolo);
		REV_UNDO_OR_FAIL();
		QVERIFY2(run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), first}}).result.value(QStringLiteral("soloed")).toBool(),
			"undoing B's solo a second time left A unsoloed");

		QVERIFY(run(QStringLiteral("vca.set_solo"),
			{{QStringLiteral("group"), first}, {QStringLiteral("soloed"), false}}).ok);
		QVector<bool> finalMutes;
		for (int ch = 1; ch < static_cast<int>(mixer->numChannels()); ++ch)
		{
			finalMutes.append(mixer->mixerChannel(ch)->m_muteModel.value());
		}
		QCOMPARE(finalMutes, originalMutes);
		evidence(QStringLiteral("undo_second_solo_restored_first=1 pre_solo_cache=1 "
			"unsolo_restored_original_mutes=1"));
	}

	//! Cluster new-p12-58 (sibling path): removing the actively soloed group must
	//! end its solo (pre-solo mutes back), and undoing the removal must
	//! restore the group soloed with the ORIGINAL pre-solo cache, so a
	//! later unsolo restores the original mutes.
	void removingSoloedGroupRestoresPreSoloMutes()
	{
		clearGroups();
		Mixer* mixer = Engine::mixer();
		QVERIFY(mixer != nullptr);
		const QString group = createGroup(QStringLiteral("Soloed removal"));
		QVERIFY(!group.isEmpty());
		QVERIFY(run(QStringLiteral("vca.assign"), {{QStringLiteral("group"), group},
			{QStringLiteral("channel"), channelId(1)}}).ok);
		for (int ch = 1; ch < static_cast<int>(mixer->numChannels()); ++ch)
		{
			mixer->mixerChannel(ch)->m_muteModel.setValue(ch == 3);
		}
		QVector<bool> originalMutes;
		for (int ch = 1; ch < static_cast<int>(mixer->numChannels()); ++ch)
		{
			originalMutes.append(mixer->mixerChannel(ch)->m_muteModel.value());
		}
		QVERIFY(run(QStringLiteral("vca.set_solo"),
			{{QStringLiteral("group"), group}, {QStringLiteral("soloed"), true}}).ok);
		QVector<bool> soloMutes;
		for (int ch = 1; ch < static_cast<int>(mixer->numChannels()); ++ch)
		{
			soloMutes.append(mixer->mixerChannel(ch)->m_muteModel.value());
		}

		QVERIFY(run(QStringLiteral("vca.remove"), {{QStringLiteral("group"), group}}).ok);
		QVector<bool> mutesAfterRemove;
		for (int ch = 1; ch < static_cast<int>(mixer->numChannels()); ++ch)
		{
			mutesAfterRemove.append(mixer->mixerChannel(ch)->m_muteModel.value());
		}
		QCOMPARE(mutesAfterRemove, originalMutes);

		REV_UNDO_OR_FAIL();
		QVERIFY2(run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), group}}).result.value(QStringLiteral("soloed")).toBool(),
			"undoing the removal did not restore the solo flag");
		QVector<bool> mutesAfterUndo;
		QVector<bool> cacheAfterUndo;
		for (int ch = 1; ch < static_cast<int>(mixer->numChannels()); ++ch)
		{
			mutesAfterUndo.append(mixer->mixerChannel(ch)->m_muteModel.value());
			cacheAfterUndo.append(mixer->mixerChannel(ch)->m_muteBeforeSolo);
		}
		QCOMPARE(mutesAfterUndo, soloMutes);
		QCOMPARE(cacheAfterUndo, originalMutes);

		// Redoing the removal deletes the restored group through the same
		// path: its solo ends, the original mutes are back, and undoing the
		// redo restores the soloed group with the original cache again.
		const ControlResult redone = run(QStringLiteral("control.redo"));
		QVERIFY2(redone.ok, qPrintable(redone.errorMessage));
		QVERIFY(redone.result.value(QStringLiteral("redone")).toBool());
		QCOMPARE(run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), group}}).errorKind, ControlErrorKind::NotFound);
		QVector<bool> mutesAfterRedo;
		for (int ch = 1; ch < static_cast<int>(mixer->numChannels()); ++ch)
		{
			mutesAfterRedo.append(mixer->mixerChannel(ch)->m_muteModel.value());
		}
		QCOMPARE(mutesAfterRedo, originalMutes);
		REV_UNDO_OR_FAIL();
		QVERIFY2(run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), group}}).result.value(QStringLiteral("soloed")).toBool(),
			"undoing the redo did not restore the soloed group");

		QVERIFY(run(QStringLiteral("vca.set_solo"),
			{{QStringLiteral("group"), group}, {QStringLiteral("soloed"), false}}).ok);
		QVector<bool> finalMutes;
		for (int ch = 1; ch < static_cast<int>(mixer->numChannels()); ++ch)
		{
			finalMutes.append(mixer->mixerChannel(ch)->m_muteModel.value());
		}
		QCOMPARE(finalMutes, originalMutes);
		evidence(QStringLiteral("remove_soloed_restored_mutes=1 undo_remove_cache=1 "
			"unsolo_restored_original_mutes=1"));
	}

	//! A deleted track keeps its stable id in the group's edit set so callers
	//! can see and repair the missing membership. Removing that id must not need
	//! a live Track object, and its undo restores the same missing membership.
	void staleTrackMembershipCanBeRemoved()
	{
		clearGroups();
		const QString track = addTrack();
		const QString group = createGroup(QStringLiteral("Deleted track"));
		QVERIFY(!track.isEmpty());
		QVERIFY(!group.isEmpty());
		QVERIFY(run(QStringLiteral("vca.track_add"),
			{{QStringLiteral("group"), group}, {QStringLiteral("track"), track}}).ok);

		const ControlResult deleted = run(QStringLiteral("track.remove"),
			{{QStringLiteral("track"), track}});
		QVERIFY2(deleted.ok, qPrintable(deleted.errorMessage));
		const QJsonObject stale = run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), group}}).result;
		QCOMPARE(stale.value(QStringLiteral("tracks")).toArray().size(), 1);
		QCOMPARE(stale.value(QStringLiteral("tracks")).toArray().at(0).toString(), track);
		QCOMPARE(stale.value(QStringLiteral("missing_tracks")).toArray().size(), 1);

		const ControlResult removed = run(QStringLiteral("vca.track_remove"),
			{{QStringLiteral("group"), group}, {QStringLiteral("track"), track}});
		QVERIFY2(removed.ok, qPrintable(removed.errorMessage));
		QCOMPARE(removed.result.value(QStringLiteral("removed")).toString(), track);
		QCOMPARE(removed.result.value(QStringLiteral("tracks")).toArray().size(), 0);
		QCOMPARE(removed.result.value(QStringLiteral("missing_tracks")).toArray().size(), 0);

		REV_UNDO_OR_FAIL();
		const QJsonObject restored = run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), group}}).result;
		QCOMPARE(restored.value(QStringLiteral("tracks")).toArray().size(), 1);
		QCOMPARE(restored.value(QStringLiteral("tracks")).toArray().at(0).toString(), track);
		QCOMPARE(restored.value(QStringLiteral("missing_tracks")).toArray().size(), 1);

		// The inverse published in the transaction stream is also a replay
		// promise. A live-track command cannot restore this dead id; replay the
		// reported operation through the same registry clients use.
		const ControlResult removedAgain = run(QStringLiteral("vca.track_remove"),
			{{QStringLiteral("group"), group}, {QStringLiteral("track"), track}});
		QVERIFY2(removedAgain.ok, qPrintable(removedAgain.errorMessage));
		const QJsonArray transactions = run(QStringLiteral("control.transactions"))
			.result.value(QStringLiteral("transactions")).toArray();
		QVERIFY(!transactions.isEmpty());
		const QJsonObject inverse = transactions.last().toObject()
			.value(QStringLiteral("inverse")).toObject();
		const ControlResult replayed = run(inverse.value(QStringLiteral("op")).toString(),
			inverse.value(QStringLiteral("args")).toObject());
		QVERIFY2(replayed.ok, qPrintable(QStringLiteral("reported inverse failed: %1 -> %2")
			.arg(inverse.value(QStringLiteral("op")).toString(), replayed.errorMessage)));
		const QJsonObject replayRestored = run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), group}}).result;
		QCOMPARE(replayRestored.value(QStringLiteral("tracks")).toArray().size(), 1);
		QCOMPARE(replayRestored.value(QStringLiteral("tracks")).toArray().at(0).toString(), track);
		QCOMPARE(replayRestored.value(QStringLiteral("missing_tracks")).toArray().size(), 1);
		evidence(QStringLiteral("deleted_track_membership_removed=1 undo_restored=1 inverse_replay_restored=1"));
	}

	//! Redoing `vca.create` restores the requested group name, not an empty one.
	void redoingCreateRestoresTheRequestedName()
	{
		clearGroups();
		const QString name = QStringLiteral("Redo preserves this name");
		const QString group = createGroup(name);
		QVERIFY2(!group.isEmpty(), "vca.create failed");

		REV_UNDO_OR_FAIL();
		QCOMPARE(run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), group}}).errorKind, ControlErrorKind::NotFound);

		const ControlResult redone = run(QStringLiteral("control.redo"));
		QVERIFY2(redone.ok, qPrintable(redone.errorMessage));
		QVERIFY(redone.result.value(QStringLiteral("redone")).toBool());
		const ControlResult restored = run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), group}});
		QVERIFY2(restored.ok, qPrintable(restored.errorMessage));
		QCOMPARE(restored.result.value(QStringLiteral("name")).toString(), name);
		clearGroups();
		evidence(QStringLiteral("create_undo=1 redo=1 name_restored=1"));
	}

	//! `vca.remove` is EXACTLY reversible: the id, name, fader, mute, solo,
	//! phase lock, member channels and edit tracks all come back, and the
	//! members publish the group's gain again.
	void removeIsExactlyReversible()
	{
		clearGroups();
		Mixer* mixer = Engine::mixer();
		const QString track = addTrack(QStringLiteral("instrument"));
		QVERIFY2(!track.isEmpty(), "track.add failed");

		const QString group = createGroup(QStringLiteral("Bus"));
		QVERIFY(!group.isEmpty());
		QVERIFY(run(QStringLiteral("vca.assign"), {{QStringLiteral("group"), group},
			{QStringLiteral("channel"), channelId(1)}}).ok);
		QVERIFY(run(QStringLiteral("vca.track_add"), {{QStringLiteral("group"), group},
			{QStringLiteral("track"), track}}).ok);
		QVERIFY(run(QStringLiteral("vca.set_gain"),
			{{QStringLiteral("group"), group}, {QStringLiteral("gain"), 0.75}}).ok);
		QVERIFY(run(QStringLiteral("vca.set_mute"),
			{{QStringLiteral("group"), group}, {QStringLiteral("muted"), true}}).ok);
		QVERIFY(run(QStringLiteral("vca.set_phase_lock"),
			{{QStringLiteral("group"), group}, {QStringLiteral("locked"), false}}).ok);

		const QJsonObject before = run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), group}}).result;
		const ControlResult removed = run(QStringLiteral("vca.remove"),
			{{QStringLiteral("group"), group}});
		QVERIFY2(removed.ok, qPrintable(removed.errorMessage));
		QCOMPARE(run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), group}}).errorKind, ControlErrorKind::NotFound);
		QCOMPARE(static_cast<double>(mixer->mixerChannel(1)->vcaGain()), 1.0);

		REV_UNDO_OR_FAIL();
		const QJsonObject after = run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), group}}).result;
		QCOMPARE(after.value(QStringLiteral("name")).toString(), QStringLiteral("Bus"));
		QCOMPARE(after.value(QStringLiteral("volume")).toDouble(), 0.75);
		QCOMPARE(after.value(QStringLiteral("muted")).toBool(), true);
		QCOMPARE(after.value(QStringLiteral("phase_locked")).toBool(), false);
		QCOMPARE(after.value(QStringLiteral("member_count")).toInt(), 1);
		QCOMPARE(after.value(QStringLiteral("track_count")).toInt(), 1);
		QCOMPARE(after.value(QStringLiteral("tracks")).toArray().at(0).toString(), track);
		// The published gain is re-derived, so the audio path is restored too:
		// the group is muted, which is a published gain of zero.
		QCOMPARE(before.size(), after.size());
		QCOMPARE(static_cast<double>(mixer->mixerChannel(1)->vcaGain()), 0.0);
		evidence(QStringLiteral("removed=1 undo_restored_fields=%1 published_gain=0")
			.arg(after.size()));
	}

	//! BUG 11 (cluster new-p21-82): `vca.remove`'s restore re-creates the group
	//! with its recorded id, and silently does nothing when that id is taken.
	//! Automatic allocation picked the lowest unused id, so a group created
	//! after the remove (here through the Mixer API directly - the unjournalled
	//! seam loadSettings and tests also use, so no undo step sits above the
	//! remove) reused the removed group's id and the undo lost the group.
	//! Allocation must never reuse an id within a group set's lifetime.
	void undoingRemoveAfterInterveningCreateRestoresTheGroup()
	{
		clearGroups();
		Mixer* mixer = Engine::mixer();
		QVERIFY(mixer != nullptr);
		const QString group = createGroup(QStringLiteral("Original"));
		QVERIFY(!group.isEmpty());
		QVERIFY(run(QStringLiteral("vca.assign"), {{QStringLiteral("group"), group},
			{QStringLiteral("channel"), channelId(1)}}).ok);
		QVERIFY(run(QStringLiteral("vca.set_gain"),
			{{QStringLiteral("group"), group}, {QStringLiteral("gain"), 0.5}}).ok);
		const int originalId = group.mid(QStringLiteral("vca-").size()).toInt();
		QVERIFY(run(QStringLiteral("vca.remove"),
			{{QStringLiteral("group"), group}}).ok);

		VcaGroup* intervening = mixer->createVcaGroup(QStringLiteral("Intervening"));
		QVERIFY(intervening != nullptr);
		QVERIFY2(intervening->id() != originalId,
			"automatic allocation reused the removed group's id");
		const int interveningId = intervening->id();

		REV_UNDO_OR_FAIL();
		const ControlResult restored = run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), group}});
		QVERIFY2(restored.ok, qPrintable(restored.errorMessage));
		QCOMPARE(restored.result.value(QStringLiteral("name")).toString(),
			QStringLiteral("Original"));
		QCOMPARE(restored.result.value(QStringLiteral("volume")).toDouble(), 0.5);
		QCOMPARE(restored.result.value(QStringLiteral("member_count")).toInt(), 1);
		QCOMPARE(static_cast<double>(mixer->mixerChannel(1)->vcaGain()), 0.5);
		QVERIFY(mixer->vcaGroup(interveningId) != nullptr);
		QCOMPARE(mixer->vcaGroup(interveningId)->name(), QStringLiteral("Intervening"));

		const ControlResult redone = run(QStringLiteral("control.redo"));
		QVERIFY2(redone.ok, qPrintable(redone.errorMessage));
		QCOMPARE(run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), group}}).errorKind, ControlErrorKind::NotFound);
		QVERIFY(mixer->vcaGroup(interveningId) != nullptr);
		QVERIFY(mixer->deleteVcaGroup(interveningId));
		evidence(QStringLiteral("intervening_create=1 id_not_reused=1 undo_restored=1 "
			"redo_removed_restored_only=1"));
	}

	//! BUG 11, the explicit-id half: when the recorded id is already held (an
	//! explicit create, as a project load makes), the restore must not silently
	//! no-op - it restores the snapshot under a fresh id, leaves the holder
	//! alone, and the redo deletes the restored group, not the holder.
	void undoingRemoveWhenItsIdIsTakenRestoresUnderAFreshId()
	{
		clearGroups();
		Mixer* mixer = Engine::mixer();
		QVERIFY(mixer != nullptr);
		const QString group = createGroup(QStringLiteral("Taken original"));
		QVERIFY(!group.isEmpty());
		QVERIFY(run(QStringLiteral("vca.assign"), {{QStringLiteral("group"), group},
			{QStringLiteral("channel"), channelId(1)}}).ok);
		QVERIFY(run(QStringLiteral("vca.set_gain"),
			{{QStringLiteral("group"), group}, {QStringLiteral("gain"), 0.75}}).ok);
		const int originalId = group.mid(QStringLiteral("vca-").size()).toInt();
		QVERIFY(run(QStringLiteral("vca.remove"),
			{{QStringLiteral("group"), group}}).ok);

		VcaGroup* holder = mixer->createVcaGroup(QStringLiteral("Holder"), originalId);
		QVERIFY(holder != nullptr);

		REV_UNDO_OR_FAIL();
		QCOMPARE(static_cast<int>(mixer->vcaGroups().size()), 2);
		QVERIFY(mixer->vcaGroup(originalId) != nullptr);
		QCOMPARE(mixer->vcaGroup(originalId)->name(), QStringLiteral("Holder"));
		VcaGroup* restoredGroup = nullptr;
		for (VcaGroup* candidate : mixer->vcaGroups())
		{
			if (candidate->name() == QStringLiteral("Taken original"))
			{
				restoredGroup = candidate;
			}
		}
		QVERIFY(restoredGroup != nullptr);
		QVERIFY(restoredGroup->id() != originalId);
		QVERIFY(restoredGroup->vcaModel()->value() == 0.75f);
		QCOMPARE(static_cast<int>(restoredGroup->members().size()), 1);
		const int restoredId = restoredGroup->id();

		const ControlResult redone = run(QStringLiteral("control.redo"));
		QVERIFY2(redone.ok, qPrintable(redone.errorMessage));
		QCOMPARE(mixer->vcaGroup(restoredId), static_cast<VcaGroup*>(nullptr));
		QVERIFY(mixer->vcaGroup(originalId) != nullptr);
		QCOMPARE(mixer->vcaGroup(originalId)->name(), QStringLiteral("Holder"));
		QVERIFY(mixer->deleteVcaGroup(originalId));
		evidence(QStringLiteral("id_taken_explicit=1 undo_restored_fresh_id=1 "
			"redo_deleted_restored_not_holder=1"));
	}

	//! Undoing `vca.unassign` restores a SHARED membership: a channel assigned
	//! with `also:true` lives in two groups, and the undo has to put it back
	//! with that same multiple-membership mode. Re-adding it single-valued asks
	//! VcaGroup::addMember to take a channel another group already holds, which
	//! it refuses - so the undo silently drops a membership that was there
	//! before the undo, and the channel plays at a group's gain in one bus only.
	void undoingUnassignRestoresASharedMembership()
	{
		clearGroups();
		const QString first = createGroup(QStringLiteral("Shared one"));
		const QString second = createGroup(QStringLiteral("Shared two"));
		QVERIFY(!first.isEmpty());
		QVERIFY(!second.isEmpty());

		// `also:true` is the multiple-membership mode (0.5.0 L09): the channel
		// belongs to BOTH groups, and both hold it deliberately.
		QVERIFY(run(QStringLiteral("vca.assign"), {{QStringLiteral("group"), first},
			{QStringLiteral("channel"), channelId(1)}, {QStringLiteral("also"), true}}).ok);
		QVERIFY(run(QStringLiteral("vca.assign"), {{QStringLiteral("group"), second},
			{QStringLiteral("channel"), channelId(1)}, {QStringLiteral("also"), true}}).ok);
		QCOMPARE(run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), second}}).result.value(QStringLiteral("member_count")).toInt(), 1);

		QVERIFY(run(QStringLiteral("vca.unassign"), {{QStringLiteral("group"), second},
			{QStringLiteral("channel"), channelId(1)}}).ok);
		QCOMPARE(run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), second}}).result.value(QStringLiteral("member_count")).toInt(), 0);

		// The undo path: control.undo restores the SHARED membership in both groups.
		REV_UNDO_OR_FAIL();
		QCOMPARE(run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), second}}).result.value(QStringLiteral("member_count")).toInt(), 1);
		QCOMPARE(run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), first}}).result.value(QStringLiteral("member_count")).toInt(), 1);

		// Luna 4911: the ADVERTISED inverse must be replayable as written. It names vca.assign with
		// also:true - without it, the channel is refused by `first`, which still holds it. Unassign
		// again first, so the replay has a membership to put back.
		QVERIFY(run(QStringLiteral("vca.unassign"), {{QStringLiteral("group"), second},
			{QStringLiteral("channel"), channelId(1)}}).ok);
		QCOMPARE(run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), second}}).result.value(QStringLiteral("member_count")).toInt(), 0);
		const QJsonObject inverse = revtest::stateOf(QStringLiteral("vca.unassign"))
			.value(QStringLiteral("inverse")).toObject();
		QCOMPARE(inverse.value(QStringLiteral("op")).toString(), QStringLiteral("vca.assign"));
		const QJsonObject inverseArgs = inverse.value(QStringLiteral("args")).toObject();
		QCOMPARE(inverseArgs.value(QStringLiteral("also")).toBool(), true);
		QVERIFY2(run(inverse.value(QStringLiteral("op")).toString(), inverseArgs).ok,
			"the advertised vca.assign inverse was refused");
		// The replay must restore the same membership: `second` again AND still `first`.
		const ControlResult restored = run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), second}});
		QVERIFY2(restored.ok, qPrintable(restored.errorMessage));
		QCOMPARE(restored.result.value(QStringLiteral("member_count")).toInt(), 1);
		QCOMPARE(run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), first}}).result.value(QStringLiteral("member_count")).toInt(), 1);
		evidence(QStringLiteral("shared_unassign=1 undo_shared_restored=1"));
	}

	//! NaN is a numeric QJsonValue, so the range checks must refuse it explicitly.
	void nonFiniteGainIsRefusedWithoutChangingTheGroupFader()
	{
		clearGroups();
		const QString group = createGroup();
		QVERIFY2(!group.isEmpty(), "vca.create failed");

		const QJsonObject args{{QStringLiteral("group"), group},
			{QStringLiteral("gain"), std::numeric_limits<double>::quiet_NaN()}};
		QVERIFY(args.value(QStringLiteral("gain")).isDouble());
		QVERIFY(std::isnan(args.value(QStringLiteral("gain")).toDouble()));

		const ControlResult attempted = run(QStringLiteral("vca.set_gain"), args);
		const double gainAfter = run(QStringLiteral("vca.get_state"),
			{{QStringLiteral("group"), group}}).result.value(QStringLiteral("volume")).toDouble();
		const bool refused = !attempted.ok && attempted.errorKind == ControlErrorKind::InvalidArgs;
		const bool unchanged = std::isfinite(gainAfter) && gainAfter == 1.0;
		if (!refused)
		{
			// Keep the following cases isolated on the original implementation,
			// where NaN is accepted and stored.
			run(QStringLiteral("vca.set_gain"),
				{{QStringLiteral("group"), group}, {QStringLiteral("gain"), 1.0}});
		}
		clearGroups();

		QVERIFY2(refused, qPrintable(attempted.errorMessage));
		QVERIFY(unchanged);
	}

	//! BUG 10 (cluster new-p10-73): a `<member>` naming an index outside the live
	//! channel range must never reach a channel lookup. `staleMembersAreSkippedFromStateReads`
	//! above proves the read skips a stale position; this slot is the finding's
	//! own reproduction, which that one does not cover: the index arrives from a
	//! PROJECT FILE (through `Mixer::loadSettings`, which refuses it) and from a
	//! group whose channel list shrank under it (`VcaGroup::addMember` takes any
	//! non-zero index), and the reads are then driven through the command surface.
	//! The refusal counter is what makes this an assertion about the GUARD rather
	//! than about a lucky value: `Mixer::mixerChannel()` counts an out-of-range
	//! read and answers nullptr under LMMS_TESTING, so an unguarded read here is
	//! `channel->vcaGain()` on a null pointer, not a silently wrong number.
	void aStaleMemberIndexNeverReachesAChannelQuery()
	{
		Mixer* mixer = Engine::mixer();
		QVERIFY(mixer != nullptr);
		clearGroups();

		// The mix the rest of the suite was using. The malformed load below
		// replaces the channel list, so it is restored at the end: this file's
		// other slots assume the four channels initTestCase() gave them.
		const int channelsBefore = static_cast<int>(mixer->numChannels());
		QDomDocument original;
		QDomElement originalRoot = original.createElement(QStringLiteral("mixer"));
		original.appendChild(originalRoot);
		mixer->saveSettings(original, originalRoot);

		// -- 1. the load path: a file that names -1 and 70000 -----------------
		static const char* kMalformedXml =
			"<mixer>\n"
			"  <mixerchannel num=\"0\" muted=\"0\" volume=\"1\" name=\"Master\">\n"
			"    <fxchain numofeffects=\"0\" enabled=\"0\"/>\n"
			"  </mixerchannel>\n"
			"  <mixerchannel num=\"1\" muted=\"0\" volume=\"1\" name=\"Kick\">\n"
			"    <fxchain numofeffects=\"0\" enabled=\"0\"/>\n"
			"  </mixerchannel>\n"
			"  <vcagroup id=\"0\" name=\"Bad\">\n"
			"    <member channel=\"-1\"/>\n"
			"    <member channel=\"70000\"/>\n"
			"  </vcagroup>\n"
			"</mixer>\n";
		QDomDocument malformed;
		QVERIFY2(malformed.setContent(QString::fromUtf8(kMalformedXml)),
			"the malformed fixture is not valid XML");
		mixer->takeRefusedLookupsForTesting();
		mixer->loadSettings(malformed.documentElement());

		// The file describes two channels. A member index outside that range
		// must not allocate (`70000`) and must not wrap to 65535 (`-1`).
		QCOMPARE(static_cast<int>(mixer->numChannels()), 2);
		QCOMPARE(static_cast<int>(mixer->vcaGroups().size()), 1);
		VcaGroup* group = mixer->vcaGroups().front();
		QVERIFY(group != nullptr);
		QVERIFY2(group->members().empty(),
			qPrintable(QStringLiteral("a malformed member joined the group (%1 members)")
				.arg(group->members().size())));

		const ControlResult listed = run(QStringLiteral("vca.list"));
		QVERIFY2(listed.ok, qPrintable(listed.errorMessage));
		QCOMPARE(listed.result.value(QStringLiteral("count")).toInt(), 1);
		const QJsonObject listedGroup =
			listed.result.value(QStringLiteral("groups")).toArray().at(0).toObject();
		// The file's own id is preserved, so a later save writes it back.
		const QString groupId = listedGroup.value(QStringLiteral("id")).toString();
		QCOMPARE(groupId, QStringLiteral("vca-0"));
		QCOMPARE(listedGroup.value(QStringLiteral("member_count")).toInt(), 0);
		QCOMPARE(listedGroup.value(QStringLiteral("members")).toArray().size(), 0);

		const ControlResult loadedState =
			run(QStringLiteral("vca.get_state"), {{QStringLiteral("group"), groupId}});
		QVERIFY2(loadedState.ok, qPrintable(loadedState.errorMessage));
		QCOMPARE(loadedState.result.value(QStringLiteral("member_count")).toInt(), 0);
		QCOMPARE(loadedState.result.value(QStringLiteral("members")).toArray().size(), 0);
		QCOMPARE(mixer->takeRefusedLookupsForTesting(), 0);

		// -- 2. the query path: a stale position a live group still holds -----
		// addMember() takes any non-zero index, which is exactly the position a
		// mix leaves behind when its channel list shrinks. The read must skip it.
		QVERIFY2(group->addMember(1), "the live member was refused");
		QVERIFY2(group->addMember(static_cast<mix_ch_t>(65535)),
			"the stale member was refused, so this case would pass vacuously");
		QCOMPARE(static_cast<int>(group->members().size()), 2);
		group->vcaModel()->setValue(0.5f);
		const QString liveId = channelId(1);
		QVERIFY2(!liveId.isEmpty(), "the fixture channel has no id");

		mixer->takeRefusedLookupsForTesting();  // zero the counter
		const ControlResult staleState =
			run(QStringLiteral("vca.get_state"), {{QStringLiteral("group"), groupId}});
		QVERIFY2(staleState.ok, qPrintable(staleState.errorMessage));
		// The stale position is skipped, the live member is reported as always.
		QCOMPARE(staleState.result.value(QStringLiteral("member_count")).toInt(), 1);
		const QJsonArray staleMembers = staleState.result.value(QStringLiteral("members")).toArray();
		QCOMPARE(staleMembers.size(), 1);
		const QJsonObject staleMember = staleMembers.at(0).toObject();
		QCOMPARE(staleMember.value(QStringLiteral("channel")).toString(), liveId);
		QCOMPARE(staleMember.value(QStringLiteral("gain_for_member")).toDouble(), 0.5);

		const ControlResult staleList = run(QStringLiteral("vca.list"));
		QVERIFY2(staleList.ok, qPrintable(staleList.errorMessage));
		QCOMPARE(staleList.result.value(QStringLiteral("count")).toInt(), 1);
		const QJsonObject staleListed =
			staleList.result.value(QStringLiteral("groups")).toArray().at(0).toObject();
		QCOMPARE(staleListed.value(QStringLiteral("member_count")).toInt(), 1);
		QCOMPARE(staleListed.value(QStringLiteral("members")).toArray().size(), 1);
		// Neither read looked the stale index up: the guard, not a null answer.
		QCOMPARE(mixer->takeRefusedLookupsForTesting(), 0);

		// -- 3. the valid membership round trip is unchanged -------------------
		// Removing the stale position first, so the saved file is the file a
		// real project writes: same group id, same ch-<n>, same published gain.
		QVERIFY(group->removeMember(static_cast<mix_ch_t>(65535)));
		QDomDocument savedDoc;
		QDomElement savedRoot = savedDoc.createElement(QStringLiteral("mixer"));
		savedDoc.appendChild(savedRoot);
		mixer->saveSettings(savedDoc, savedRoot);
		mixer->loadSettings(savedRoot);

		const ControlResult reopened = run(QStringLiteral("vca.list"));
		QVERIFY2(reopened.ok, qPrintable(reopened.errorMessage));
		QCOMPARE(reopened.result.value(QStringLiteral("count")).toInt(), 1);
		const QJsonObject reopenedGroup =
			reopened.result.value(QStringLiteral("groups")).toArray().at(0).toObject();
		QCOMPARE(reopenedGroup.value(QStringLiteral("id")).toString(), groupId);
		QCOMPARE(reopenedGroup.value(QStringLiteral("volume")).toDouble(), 0.5);
		QCOMPARE(reopenedGroup.value(QStringLiteral("member_count")).toInt(), 1);
		const QJsonObject reopenedMember =
			reopenedGroup.value(QStringLiteral("members")).toArray().at(0).toObject();
		QCOMPARE(reopenedMember.value(QStringLiteral("channel")).toString(), liveId);
		QCOMPARE(reopenedMember.value(QStringLiteral("gain_for_member")).toDouble(), 0.5);

		// Restore the mix the other slots were given.
		mixer->loadSettings(originalRoot);
		QCOMPARE(static_cast<int>(mixer->numChannels()), channelsBefore);
		QCOMPARE(static_cast<int>(mixer->vcaGroups().size()), 0);
		evidence(QStringLiteral("malformed_members=2 allocated_channels=0 member_count=0 "
			"stale_member_skipped=1 refused_lookups=0 roundtrip_member=%1 gain=0.5").arg(liveId));
	}
};

QTEST_GUILESS_MAIN(ControlVcaCommandsTest)
#include "ControlVcaCommandsTest.moc"
