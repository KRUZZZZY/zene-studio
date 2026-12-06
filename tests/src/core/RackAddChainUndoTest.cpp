/*
 * RackAddChainUndoTest.cpp - rack.add_chain's undo takes back the chain THAT
 *                            command created, never "whichever chain is last".
 *
 * cluster new-p21-53. The handler's recorded undo step (src/core/ControlCommandsRack.cpp) removed
 * `chainCount() - 1` whenever the rack was longer than it was before the call. That is the
 * rack's NEWEST chain, which is the one the command created only while nothing else touched the
 * rack: a chain added after the call is the newest one, and a chain removed BELOW the created one
 * makes the created chain slide down an index. The command's own transaction text claims it
 * "removes the chain this command created" (ControlReversibilityTableAction.cpp), so the identity
 * - not the count - is what the step has to carry.
 *
 * Every case drives a real Engine, a real Mixer and real racks through the registered
 * rack.add_chain / rack.remove_chain / control.undo commands; the "other chain mutation" a case
 * needs (a chain added or removed outside a command, and one that is not an undo step) goes
 * through the same Rack::addChain / Rack::removeChain the commands call. No plugin module is
 * loaded, so nothing here starts the plugin loader.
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

#include <QJsonObject>
#include <QString>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "EffectChain.h"
#include "Engine.h"
#include "Mixer.h"
#include "Rack.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The mixer channel's own rack (chain 0 is the channel's chain, chains 1..n are the rack's).
Rack& rackOf(int channel) { return Engine::mixer()->mixerChannel(channel)->m_rack; }

//! The ch-<n> id the engine gave mixer channel @a channel.
QString ch(int channel) { return control::channelIdOf(Engine::mixer()->mixerChannel(channel)); }

//! rack.add_chain on mixer channel @a channel: the index it created, or -1 when it refused.
int addedChain(int channel)
{
	const ControlResult added = run(QStringLiteral("rack.add_chain"), {{QStringLiteral("channel"), ch(channel)}});
	return added.ok ? added.result.value(QStringLiteral("chain")).toInt() : -1;
}

//! control.undo's own answer: it unwound a step.
bool undone() { return run(QStringLiteral("control.undo")).result.value(QStringLiteral("undone")).toBool(); }

//! control.redo's own answer: it re-applied a step.
bool redone() { return run(QStringLiteral("control.redo")).result.value(QStringLiteral("redone")).toBool(); }

} // namespace

class RackAddChainUndoTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		while (Engine::mixer()->numChannels() <= 9) { Engine::mixer()->createChannel(); }
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! Normal path: the rack holds only the chain the command made, and undo takes it back.
	void undoRemovesTheChainTheCommandCreated()
	{
		const int channel = 3;
		const int before = rackOf(channel).chainCount();
		const int created = addedChain(channel);
		QCOMPARE(created, before);  // a rack appends
		QCOMPARE(rackOf(channel).chainCount(), before + 1);
		QVERIFY(undone());
		QCOMPARE(rackOf(channel).chainCount(), before);
		QVERIFY(rackOf(channel).chain(before) == nullptr);
	}

	/*! Reconfiguration path A, the finding's own case: a chain arrives AFTER the command's own, so
	 *  the rack's newest chain is not the one the command created. Undo takes the created chain and
	 *  leaves the later one exactly where it slid to. */
	void undoLeavesALaterChainAlone()
	{
		const int channel = 4;
		const int created = addedChain(channel);
		QVERIFY(created >= 1);
		const int later = rackOf(channel).addChain();
		EffectChain* const laterChain = rackOf(channel).chain(later);
		QVERIFY(undone());
		QCOMPARE(rackOf(channel).chainCount(), 2);
		QVERIFY2(rackOf(channel).chain(1) == laterChain,
			"control.undo took the chain added after the call instead of the one the call created");
	}

	/*! Reconfiguration path B: a chain is removed BELOW the created one, so the created chain slides
	 *  down an index. Undo has to follow the chain, not the index it was created at. */
	void undoFollowsTheCreatedChainDownWhenALowerChainGoes()
	{
		const int channel = 5;
		QCOMPARE(rackOf(channel).addChain(), 1);  // a chain the command's own will sit above
		QCOMPARE(addedChain(channel), 2);
		const int later = rackOf(channel).addChain();
		EffectChain* const laterChain = rackOf(channel).chain(later);
		QVERIFY(rackOf(channel).removeChain(1));
		QVERIFY(undone());
		QCOMPARE(rackOf(channel).chainCount(), 2);
		QVERIFY2(rackOf(channel).chain(1) == laterChain,
			"control.undo named an index, and after a lower chain went that index was another chain");
	}

	/*! Failure path: the chain the call created is already gone (the rack only went back to its old
	 *  length by other means). Undo then removes NOTHING - it must not take the chain that slid into
	 *  the freed slot. */
	void undoWhoseChainIsAlreadyGoneRemovesNothing()
	{
		const int channel = 6;
		const int created = addedChain(channel);
		const int later = rackOf(channel).addChain();
		EffectChain* const laterChain = rackOf(channel).chain(later);
		QVERIFY(rackOf(channel).removeChain(created));
		QVERIFY(undone());
		QCOMPARE(rackOf(channel).chainCount(), 2);
		QVERIFY2(rackOf(channel).chain(1) == laterChain,
			"control.undo removed a chain the call never created");
	}

	/*! Redo path: undo after a redo removes the chain the redo made. */
	void undoAfterRedoRemovesTheChainTheRedoMade()
	{
		const int channel = 7;
		QVERIFY(addedChain(channel) >= 1);
		QVERIFY(undone());
		QCOMPARE(rackOf(channel).chainCount(), 1);
		QVERIFY(redone());
		QCOMPARE(rackOf(channel).chainCount(), 2);
		QVERIFY(undone());
		QCOMPARE(rackOf(channel).chainCount(), 1);
	}

	/*! A reachable sequence that must not change: add a chain, remove it as a command records it,
	 *  put it back with undo, then undo the creation. The restored chain stands in for the created
	 *  one, so the second undo still leaves the channel with its own chain alone. */
	void undoingTheCreationAfterTheRemovalWasUndoneStillEmptiesTheRack()
	{
		const int channel = 8;
		QVERIFY(addedChain(channel) >= 1);
		QVERIFY(run(QStringLiteral("rack.remove_chain"),
			{{QStringLiteral("channel"), ch(channel)}, {QStringLiteral("chain"), 1}}).ok);
		QCOMPARE(rackOf(channel).chainCount(), 1);
		QVERIFY(undone());  // the removal's inverse appends the chain again
		QCOMPARE(rackOf(channel).chainCount(), 2);
		QVERIFY(undone());  // and now the creation itself
		QCOMPARE(rackOf(channel).chainCount(), 1);
	}

	/*! The identity has to survive a redo of BOTH steps: add, remove, undo twice, redo twice, undo
	 *  twice. The redo of the creation must re-create its chain under the SAME identity the step
	 *  recorded, because the removal step's recorded inverse carries that identity too; a redo that
	 *  mints a new one leaves the two steps naming different chains, and the last undo - the
	 *  creation's - then finds nothing to take back and leaves the rack with a chain it should have
	 *  emptied (the send-back this case exists for). */
	void undoRemovalAfterRedoingBothSteps()
	{
		const int channel = 9;
		QVERIFY(addedChain(channel) >= 1);
		QVERIFY(run(QStringLiteral("rack.remove_chain"),
			{{QStringLiteral("channel"), ch(channel)}, {QStringLiteral("chain"), 1}}).ok);
		QCOMPARE(rackOf(channel).chainCount(), 1);
		QVERIFY(undone());  // the removal's inverse: the chain is back
		QCOMPARE(rackOf(channel).chainCount(), 2);
		QVERIFY(undone());  // the creation
		QCOMPARE(rackOf(channel).chainCount(), 1);
		QVERIFY(redone());  // the creation again, and it must keep its identity
		QCOMPARE(rackOf(channel).chainCount(), 2);
		QVERIFY(redone());  // the removal again
		QCOMPARE(rackOf(channel).chainCount(), 1);
		QVERIFY(undone());  // the removal's inverse: the chain comes back under that identity
		QCOMPARE(rackOf(channel).chainCount(), 2);
		QVERIFY(undone());  // and now the creation itself
		QVERIFY2(rackOf(channel).chainCount() == 1,
			"undoing the creation after both steps were redone took nothing back: the redo minted a "
			"new identity, so the step no longer named the chain the removal's inverse restored");
	}
};

QTEST_MAIN(RackAddChainUndoTest)
#include "RackAddChainUndoTest.moc"
