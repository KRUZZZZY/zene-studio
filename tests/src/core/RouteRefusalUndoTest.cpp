/*
 * RouteRefusalUndoTest.cpp - a route creation the mixer refuses leaves no
 *                            undo step behind (cluster 5711).
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 */

/*! The route-write handlers (mixer.route_to / mixer.send_to /
 *  mixer.sidechain_to) capture the before-state, ask the mixer to create
 *  the route, and record the undo step. Cluster 5711: the recording must
 *  happen only after creation succeeds; recording first leaves a phantom
 *  undo step when the engine refuses. The generic registry rollback for
 *  failed commands (cluster 4039) masks this on the invoke() path, but
 *  mixer.send_many calls handleRouteWrite directly, so the handler's own
 *  ordering is the invariant under test here. */

#include <QtTest>

#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "Mixer.h"
#include "ProjectJournal.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

QString ch(int index) { return control::channelIdOf(Engine::mixer()->mixerChannel(index)); }

//! Runs a registered route handler directly, bypassing
//! ControlRegistry::runHandler's failed-command rollback (cluster 4039) —
//! the same shape mixer.send_many uses for handleRouteWrite.
ControlResult runRouteHandlerDirectly(const QString& id, const QJsonObject& args)
{
	const ControlCommand* command = ControlRegistry::instance()->command(id);
	if (command == nullptr || !command->handler)
	{
		return ControlResult::failure(ControlErrorKind::NotFound,
			QStringLiteral("test setup: no handler for %1").arg(id));
	}
	return command->handler(args);
}

} // namespace

class RouteRefusalUndoTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		Mixer* mixer = Engine::mixer();
		while (mixer->numChannels() <= 2) { mixer->createChannel(); }
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! Setup reaches the engine's own nullptr branch, past
	//! resolveRoutingEnds: a regular 1->2 send plus a DEFERRED sidechain
	//! 2->1 (checkInfiniteLoop skips deferred edges, so the pre-check
	//! permits a further 1->2 sidechain write) — but
	//! Mixer::createSidechainSend refuses it outright because
	//! checkSidechainCycle sees the sidechain-only cycle 1->2->1. The
	//! handler captured `before` (no such sidechain send), called the
	//! engine, got nullptr, and must have recorded nothing.
	void aRefusedSidechainCreationLeavesNoUndoStep()
	{
		Mixer* mixer = Engine::mixer();
		mixer->deleteSidechainSend(1, 2);
		mixer->deleteSidechainSend(2, 1);
		mixer->deleteChannelSend(1, 2);
		QVERIFY(mixer->createChannelSend(1, 2, 1.0f) != nullptr);
		MixerSidechainRoute* deferred = mixer->createSidechainSend(2, 1, 0.5f);
		QVERIFY(deferred != nullptr);
		QVERIFY2(deferred->deferred(), "the 2->1 sidechain must be deferred over the regular cycle");

		Engine::projectJournal()->clearJournal();
		ControlRegistry::instance()->clearTransactions();
		QVERIFY(Engine::projectJournal()->isJournalling());
		const int depthBefore = Engine::projectJournal()->undoDepth();
		QCOMPARE(depthBefore, 0);

		const ControlResult refused = runRouteHandlerDirectly(QStringLiteral("mixer.sidechain_to"),
			QJsonObject{{QStringLiteral("channel"), ch(1)}, {QStringLiteral("to"), ch(2)},
				{QStringLiteral("amount"), 0.75}, {QStringLiteral("tap_point"), QStringLiteral("post_fader")}});
		const int depthAfterRefusal = Engine::projectJournal()->undoDepth();
		const bool canUndoAfterRefusal = Engine::projectJournal()->canUndo();
		QVERIFY2(!refused.ok, qPrintable(refused.errorMessage));
		QCOMPARE(refused.errorKind, ControlErrorKind::Refused);
		QCOMPARE(mixer->channelSidechainSend(1, 2), nullptr);
		QCOMPARE(depthAfterRefusal, depthBefore);
		QVERIFY2(!canUndoAfterRefusal, "the refused creation left an undo step behind");

		mixer->deleteSidechainSend(2, 1);
		mixer->deleteChannelSend(1, 2);

		// Control case: a real creation still records its one step and undo takes it back.
		QVERIFY2(run(QStringLiteral("mixer.sidechain_to"),
			QJsonObject{{QStringLiteral("channel"), ch(1)}, {QStringLiteral("to"), ch(2)},
				{QStringLiteral("amount"), 0.5}, {QStringLiteral("tap_point"), QStringLiteral("post_fader")}}).ok,
			"a normal sidechain send must be accepted");
		QVERIFY(mixer->channelSidechainSend(1, 2) != nullptr);
		QCOMPARE(Engine::projectJournal()->undoDepth(), depthBefore + 1);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(mixer->channelSidechainSend(1, 2), nullptr);
		QCOMPARE(Engine::projectJournal()->undoDepth(), depthBefore);
	}
};

QTEST_MAIN(RouteRefusalUndoTest)
#include "RouteRefusalUndoTest.moc"
