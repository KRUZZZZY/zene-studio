/*
 * MidiCommandBindingsTestParts.h - MIDI binding regression test methods
 * Copyright (c) 2026 Zene Studio contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

void MidiCommandBindingsTest::identicalEarlierLauncherBindingDoesNotReorderOrAddUndo()
	{
		const QJsonObject first{{QStringLiteral("key"), 60}, {QStringLiteral("channel"), 0},
			{QStringLiteral("action"), QStringLiteral("scene")}, {QStringLiteral("scene"), 1}};
		const QJsonObject second{{QStringLiteral("key"), 61}, {QStringLiteral("channel"), 0},
			{QStringLiteral("action"), QStringLiteral("scene")}, {QStringLiteral("scene"), 2}};
		QVERIFY(run(QStringLiteral("session.bind"), first).ok);
		QVERIFY(run(QStringLiteral("session.bind"), second).ok);
		const QJsonArray before = LaunchBindings::bindings();
		const int depth = undoDepth();
		const ControlResult repeated = run(QStringLiteral("session.bind"), first);
		QVERIFY(repeated.ok);
		QCOMPARE(repeated.result.value(QStringLiteral("bindings")).toArray(), before);
		QCOMPARE(undoDepth(), depth);
		QCOMPARE(LaunchBindings::bindings(), before);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(LaunchBindings::bindings().size(), 1);
		QCOMPARE(LaunchBindings::bindings().first().toObject(), before.first().toObject());
	}

void MidiCommandBindingsTest::identicalEarlierCommandBindingDoesNotReorderOrAddUndo()
	{
		const QJsonObject first = noteBinding(60, 0, QStringLiteral("miditest.count"));
		const QJsonObject second = noteBinding(61, 0, QStringLiteral("miditest.count"));
		QVERIFY(run(QStringLiteral("session.bind_command"), first).ok);
		QVERIFY(run(QStringLiteral("session.bind_command"), second).ok);
		const QJsonArray before = LaunchBindings::commandBindings();
		const int depth = undoDepth();
		const ControlResult repeated = run(QStringLiteral("session.bind_command"), first);
		QVERIFY(repeated.ok);
		QCOMPARE(repeated.result.value(QStringLiteral("bindings")).toArray(), before);
		QCOMPARE(undoDepth(), depth);
		QCOMPARE(LaunchBindings::commandBindings(), before);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(LaunchBindings::commandBindings().size(), 1);
		QCOMPARE(LaunchBindings::commandBindings().first().toObject(), before.first().toObject());
	}

namespace
{

//! The phase the audio thread last published for @a track (the atomic column state, cluster new-p8-141).
SlotPhase publishedPhase(int track)
{
	return Engine::getSong()->sessionScheduler().columnState(track).phase;
}

//! Scheduler commands the audio thread has consumed (an atomic, any-thread counter).
std::uint64_t schedulerProcessed()
{
	return Engine::getSong()->sessionScheduler().processedCommands();
}

/*! A one-track grid whose only cell is a MIDI clip launched in @a mode (quantisation none), with
 *  note 60 on channel 0 bound to that cell, and the controller connected. False on any failed step. */
bool prepareHeldSlot(const QString& mode)
{
	Song* song = Engine::getSong();
	if (song == nullptr) { return false; }
	song->clearProject();
	if (Track::create(Track::Type::Instrument, song) == nullptr) { return false; }
	if (Track::create(Track::Type::Pattern, song) == nullptr) { return false; }
	if (!run(QStringLiteral("session.set_grid"), {{QStringLiteral("tracks"), 1}, {QStringLiteral("scenes"), 1}}).ok) { return false; }
	if (!run(QStringLiteral("session.set_slot"), {{QStringLiteral("track"), 0}, {QStringLiteral("scene"), 0},
		{QStringLiteral("type"), QStringLiteral("midi")}, {QStringLiteral("pattern"), 0},
		{QStringLiteral("mode"), mode}, {QStringLiteral("quantisation"), QStringLiteral("none")}}).ok) { return false; }
	LaunchBindings::setCommandBindings({});
	LaunchBindings::setBindings(QJsonArray{QJsonObject{{QStringLiteral("key"), 60}, {QStringLiteral("channel"), 0},
		{QStringLiteral("action"), QStringLiteral("slot")}, {QStringLiteral("track"), 0}, {QStringLiteral("scene"), 0}}});
	return LaunchBindings::connect(QString(), QString()) != nullptr;
}

} // namespace

//! Cluster new-p8-141: a Gate cell pressed, then reconfigured to Trigger/Bar while its note is
//! held, still stops on the release - the press's mode governs (SessionScheduler stores the
//! press's mode/quantisation and a later Release uses what was stored). Synchronisation is on
//! the scheduler's published counters/column state (QTRY), never on a fixed sleep.
void MidiCommandBindingsTest::aGateReleaseStopsEvenAfterTheSlotBecomesTrigger()
{
	QVERIFY(prepareHeldSlot(QStringLiteral("gate")));
	LaunchBindings* bindings = LaunchBindings::instance();
	QVERIFY(bindings != nullptr);
	bindings->applyNote(LaunchNote{0, 60, true});
	QTRY_VERIFY(publishedPhase(0) == SlotPhase::Playing);

	// The reconfiguration the finding describes: mode and quantisation change under the held note.
	QVERIFY(run(QStringLiteral("session.set_slot"), {{QStringLiteral("track"), 0}, {QStringLiteral("scene"), 0},
		{QStringLiteral("mode"), QStringLiteral("trigger")}, {QStringLiteral("quantisation"), QStringLiteral("bar")}}).ok);
	const auto before = schedulerProcessed();
	bindings->applyNote(LaunchNote{0, 60, false});
	QTRY_VERIFY(schedulerProcessed() > before);  // the release command was drained
	QTRY_VERIFY(publishedPhase(0) == SlotPhase::Idle);  // Gate/none at press: the release stops it at once
}
