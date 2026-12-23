/*
 * RecordingPassGateReleaseTest.cpp - new-p16-96: a lost note-off must not stick a Gate cell
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 *  version 2 of the License, or (at your option) any later version.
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
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */
/*! new-p16-96 (BUG 10): a learned note whose note-off is lost leaves
 *  `m_learnedNotesAwaitingRelease` set in LaunchBindings, and a later press of the same key
 *  does not clear it - so that press's note-off is consumed as the learned release and a
 *  Gate cell it launched is never released. The fix clears the stale marker on a fresh
 *  press (LaunchBindings::applyNote / applyTrigger). The sibling command-held marker
 *  (`m_commandNotesHeld`) has the same shape and is fixed the same way. This file is the
 *  train's companion split of RecordingPassTest.cpp (which the file-length gate holds at
 *  500 lines): the scheduler harness is deterministic - the audio device is stopped and
 *  SessionScheduler::processAudio is driven directly, so no wall clock is involved. */

#include <QtTest>

#include <QJsonArray>
#include <QJsonObject>

#include "AudioEngine.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "LaunchBindings.h"
#include "MidiEvent.h"
#include "SessionScheduler.h"
#include "Song.h"
#include "Track.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

} // namespace

namespace
{

int s_commandCount = 0;

//! A no-argument command a note can bind: it only counts its dispatches.
void installCommandCounter()
{
	ControlRegistry* registry = ControlRegistry::instance();
	if (registry->hasCommand(QStringLiteral("recordingpassgate.count"))) { return; }
	ControlCommand command;
	command.id = QStringLiteral("recordingpassgate.count");
	command.group = QStringLiteral("recordingpassgate");
	command.verb = QStringLiteral("count");
	command.description = QStringLiteral("Counts dispatches; takes no arguments, so a MIDI note can bind it.");
	command.argsSchema = QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
		{QStringLiteral("properties"), QJsonObject{}}, {QStringLiteral("required"), QJsonArray{}}};
	command.resultSchema = QJsonObject{{QStringLiteral("type"), QStringLiteral("object")}};
	command.mutating = false;
	command.requiresEngine = false;
	command.handler = [](const QJsonObject&) {
		++s_commandCount;
		return ControlResult::success({{QStringLiteral("count"), s_commandCount}});
	};
	registry->registerCommand(command);
}

} // namespace

class RecordingPassGateReleaseTest : public QObject
{
	Q_OBJECT

private:
	//! A one-cell Gate grid (track 0, scene 0, pattern 0, quantisation none) with the audio
	//! device stopped, so a test drives SessionScheduler::processAudio itself (no wall clock).
	bool setUpGateCell()
	{
		Engine::audioEngine()->audioDev()->stopProcessing();
		Song* song = Engine::getSong();
		song->clearProject();
		if (Track::create(Track::Type::Instrument, song) == nullptr) { return false; }
		if (Track::create(Track::Type::Pattern, song) == nullptr) { return false; }
		if (!run(QStringLiteral("session.set_grid"), {{QStringLiteral("tracks"), 1}, {QStringLiteral("scenes"), 1}}).ok) { return false; }
		return run(QStringLiteral("session.set_slot"), {{QStringLiteral("track"), 0}, {QStringLiteral("scene"), 0},
			{QStringLiteral("type"), QStringLiteral("midi")}, {QStringLiteral("pattern"), 0},
			{QStringLiteral("mode"), QStringLiteral("gate")}, {QStringLiteral("quantisation"), QStringLiteral("none")}}).ok;
	}

	SessionClockContext gateClock() const
	{
		SessionClockContext clock;
		clock.ticksPerBar = Engine::getSong()->ticksPerBar();
		clock.framesPerTick = 4.0f;
		clock.transportRunning = true;
		return clock;
	}

private slots:
	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
		installCommandCounter();
	}

	void cleanupTestCase()
	{
		LaunchBindings::disconnect();
		LaunchBindings::setBindings({});
		LaunchBindings::setCommandBindings({});
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void cleanup()
	{
		LaunchBindings::disconnect();
		LaunchBindings::setBindings({});
		LaunchBindings::setCommandBindings({});
		s_commandCount = 0;
	}

	//! new-p16-96 BUG 10: a learned note whose note-off is lost must not eat the release of the
	//! next press of that key. The Gate cell struck by the second press must stop on ITS release.
	void aLostLearnedReleaseDoesNotStickTheNextGatePress()
	{
		QVERIFY2(setUpGateCell(), "the Gate cell could not be set up");
		Song* song = Engine::getSong();
		SessionScheduler& scheduler = song->sessionScheduler();
		const SessionClockContext clock = gateClock();

		LaunchBindings* bindings = LaunchBindings::connect(QString(), QString());
		QVERIFY(bindings != nullptr);
		QVERIFY(run(QStringLiteral("session.bind_learn"), {{QStringLiteral("action"), QStringLiteral("slot")},
			{QStringLiteral("track"), 0}, {QStringLiteral("scene"), 0}}).ok);
		// The learned press consumes the note; its note-off is NEVER delivered (lost).
		bindings->applyNote(LaunchNote{0, 60, true});
		QVERIFY(bindings->learning().isEmpty());
		QCOMPARE(LaunchBindings::bindings().size(), 1);
		// The key is pressed again: a real Gate press of the just-learned binding.
		bindings->applyNote(LaunchNote{0, 60, true});
		scheduler.processAudio(clock, 16);
		QCOMPARE(scheduler.slotPhase(0, 0), SlotPhase::Playing);
		// Its release must stop the cell, not be swallowed as the stale learned release.
		bindings->applyNote(LaunchNote{0, 60, false});
		scheduler.processAudio(clock, 16);
		QCOMPARE(scheduler.slotPhase(0, 0), SlotPhase::Idle);
		LaunchBindings::disconnect();
		LaunchBindings::setBindings({});
	}

	//! new-p16-96 sibling: a command binding's held-note marker has the same shape. A lost
	//! release must not eat the release of a later launcher press of the same key.
	void aLostCommandReleaseDoesNotStickTheNextGatePress()
	{
		QVERIFY2(setUpGateCell(), "the Gate cell could not be set up");
		Song* song = Engine::getSong();
		SessionScheduler& scheduler = song->sessionScheduler();
		const SessionClockContext clock = gateClock();

		LaunchBindings::setCommandBindings({});
		LaunchBindings* bindings = LaunchBindings::connect(QString(), QString());
		QVERIFY(bindings != nullptr);
		// A note bound to a command (a no-argument command), then the same key learnt as a Gate slot.
		QVERIFY(run(QStringLiteral("session.bind_command"), {{QStringLiteral("trigger"), QStringLiteral("note")},
			{QStringLiteral("key"), 60}, {QStringLiteral("channel"), 0}, {QStringLiteral("command"), QStringLiteral("transport.stop")}}).ok);
		bindings->applyTrigger(LaunchTrigger{LaunchTrigger::Kind::Note, 0, 60, 0, true});
		// Its release is lost (never delivered); then learn the key as a slot on this channel.
		QVERIFY(run(QStringLiteral("session.bind_learn"), {{QStringLiteral("action"), QStringLiteral("slot")},
			{QStringLiteral("track"), 0}, {QStringLiteral("scene"), 0}}).ok);
		bindings->applyNote(LaunchNote{0, 60, true});  // the learning press
		bindings->applyNote(LaunchNote{0, 60, false});  // the learning release (normally delivered)
		// Press again through applyTrigger (where the command-marker release is consumed):
		// the real Gate press. Its release must stop the cell, not the stale marker.
		bindings->applyTrigger(LaunchTrigger{LaunchTrigger::Kind::Note, 0, 60, 0, true});
		scheduler.processAudio(clock, 16);
		QCOMPARE(scheduler.slotPhase(0, 0), SlotPhase::Playing);
		bindings->applyTrigger(LaunchTrigger{LaunchTrigger::Kind::Note, 0, 60, 0, false});
		scheduler.processAudio(clock, 16);
		QCOMPARE(scheduler.slotPhase(0, 0), SlotPhase::Idle);
		LaunchBindings::disconnect();
		LaunchBindings::setBindings({});
		LaunchBindings::setCommandBindings({});
	}

	//! new-p17-74: repeated note-ons for one key are separate held presses - the first note-off
	//! must not release the Gate cell the other press still holds; the final note-off does.
	void repeatedNoteOnsDoNotReleaseAGateCellEarly()
	{
		QVERIFY2(setUpGateCell(), "the Gate cell could not be set up");
		Song* song = Engine::getSong();
		SessionScheduler& scheduler = song->sessionScheduler();
		const SessionClockContext clock = gateClock();
		LaunchBindings::setBindings(QJsonArray{QJsonObject{{QStringLiteral("key"), 60}, {QStringLiteral("channel"), 0},
			{QStringLiteral("action"), QStringLiteral("slot")}, {QStringLiteral("track"), 0}, {QStringLiteral("scene"), 0}}});
		LaunchBindings::setCommandBindings({});
		LaunchBindings* bindings = LaunchBindings::connect(QString(), QString());
		QVERIFY(bindings != nullptr);

		bindings->applyNote(LaunchNote{0, 60, true});
		scheduler.processAudio(clock, 16);
		QCOMPARE(scheduler.slotPhase(0, 0), SlotPhase::Playing);
		bindings->applyNote(LaunchNote{0, 60, true});  // a second press of the same key
		scheduler.processAudio(clock, 16);
		QCOMPARE(scheduler.slotPhase(0, 0), SlotPhase::Playing);
		bindings->applyNote(LaunchNote{0, 60, false});  // one release: the second press is still held
		scheduler.processAudio(clock, 16);
		QCOMPARE(scheduler.slotPhase(0, 0), SlotPhase::Playing);
		bindings->applyNote(LaunchNote{0, 60, false});  // the final matching release
		scheduler.processAudio(clock, 16);
		QCOMPARE(scheduler.slotPhase(0, 0), SlotPhase::Idle);

		bindings->applyNote(LaunchNote{0, 60, true});  // rearmed: a fresh press launches again
		scheduler.processAudio(clock, 16);
		QCOMPARE(scheduler.slotPhase(0, 0), SlotPhase::Playing);
		bindings->applyNote(LaunchNote{0, 60, false});
		scheduler.processAudio(clock, 16);
		QCOMPARE(scheduler.slotPhase(0, 0), SlotPhase::Idle);
		LaunchBindings::disconnect();
		LaunchBindings::setBindings({});
	}

	//! new-p17-74 sibling: two presses of a command-bound note run the command twice, and neither
	//! release may fall through to the launcher binding and release a playing Gate cell.
	void repeatedCommandNoteOnsDoNotReleaseAPlayingGateCell()
	{
		QVERIFY2(setUpGateCell(), "the Gate cell could not be set up");
		Song* song = Engine::getSong();
		SessionScheduler& scheduler = song->sessionScheduler();
		const SessionClockContext clock = gateClock();
		QVERIFY(run(QStringLiteral("session.bind_command"), {{QStringLiteral("trigger"), QStringLiteral("note")},
			{QStringLiteral("key"), 60}, {QStringLiteral("channel"), 0},
			{QStringLiteral("command"), QStringLiteral("recordingpassgate.count")}}).ok);
		QVERIFY(run(QStringLiteral("session.bind"), {{QStringLiteral("key"), 60}, {QStringLiteral("channel"), 0},
			{QStringLiteral("action"), QStringLiteral("slot")}, {QStringLiteral("track"), 0}, {QStringLiteral("scene"), 0}}).ok);
		LaunchBindings* bindings = LaunchBindings::connect(QString(), QString());
		QVERIFY(bindings != nullptr);
		QVERIFY(run(QStringLiteral("session.launch_slot"), {{QStringLiteral("track"), 0}, {QStringLiteral("scene"), 0}}).ok);
		scheduler.processAudio(clock, 16);
		QCOMPARE(scheduler.slotPhase(0, 0), SlotPhase::Playing);
		s_commandCount = 0;

		bindings->applyTrigger(LaunchTrigger{LaunchTrigger::Kind::Note, 0, 60, 0, true});
		QCOMPARE(s_commandCount, 1);
		bindings->applyTrigger(LaunchTrigger{LaunchTrigger::Kind::Note, 0, 60, 0, true});
		QCOMPARE(s_commandCount, 2);
		bindings->applyTrigger(LaunchTrigger{LaunchTrigger::Kind::Note, 0, 60, 0, false});
		scheduler.processAudio(clock, 16);
		QCOMPARE(scheduler.slotPhase(0, 0), SlotPhase::Playing);
		bindings->applyTrigger(LaunchTrigger{LaunchTrigger::Kind::Note, 0, 60, 0, false});
		scheduler.processAudio(clock, 16);
		QCOMPARE(scheduler.slotPhase(0, 0), SlotPhase::Playing);
		bindings->applyTrigger(LaunchTrigger{LaunchTrigger::Kind::Note, 0, 60, 0, true});
		QCOMPARE(s_commandCount, 3);
		bindings->applyTrigger(LaunchTrigger{LaunchTrigger::Kind::Note, 0, 60, 0, false});
		QCOMPARE(s_commandCount, 3);
		LaunchBindings::disconnect();
		LaunchBindings::setBindings({});
		LaunchBindings::setCommandBindings({});
	}

	//! new-p17-74 sibling: two learn-consumed presses are counted, so neither matching release
	//! falls through to the launcher and releases a Gate cell that was already playing.
	void repeatedLearnedNoteOnsDoNotReleaseAPlayingGateCell()
	{
		QVERIFY2(setUpGateCell(), "the Gate cell could not be set up");
		Song* song = Engine::getSong();
		SessionScheduler& scheduler = song->sessionScheduler();
		const SessionClockContext clock = gateClock();
		LaunchBindings::setBindings({});
		LaunchBindings::setCommandBindings({});
		LaunchBindings* bindings = LaunchBindings::connect(QString(), QString());
		QVERIFY(bindings != nullptr);
		QVERIFY(run(QStringLiteral("session.launch_slot"), {{QStringLiteral("track"), 0}, {QStringLiteral("scene"), 0}}).ok);
		scheduler.processAudio(clock, 16);
		QCOMPARE(scheduler.slotPhase(0, 0), SlotPhase::Playing);

		QVERIFY(run(QStringLiteral("session.bind_learn"), {{QStringLiteral("action"), QStringLiteral("slot")},
			{QStringLiteral("track"), 0}, {QStringLiteral("scene"), 0}}).ok);
		bindings->applyNote(LaunchNote{0, 60, true});
		QVERIFY(bindings->learning().isEmpty());
		QVERIFY(run(QStringLiteral("session.bind_learn"), {{QStringLiteral("action"), QStringLiteral("slot")},
			{QStringLiteral("track"), 0}, {QStringLiteral("scene"), 0}}).ok);
		bindings->applyNote(LaunchNote{0, 60, true});
		QVERIFY(bindings->learning().isEmpty());
		bindings->applyNote(LaunchNote{0, 60, false});
		scheduler.processAudio(clock, 16);
		QCOMPARE(scheduler.slotPhase(0, 0), SlotPhase::Playing);
		bindings->applyNote(LaunchNote{0, 60, false});
		scheduler.processAudio(clock, 16);
		QCOMPARE(scheduler.slotPhase(0, 0), SlotPhase::Playing);
		LaunchBindings::disconnect();
		LaunchBindings::setBindings({});
	}

};

QTEST_MAIN(RecordingPassGateReleaseTest)
#include "RecordingPassGateReleaseTest.moc"
