/*
 * RetroMidiCaptureCommandsTest.cpp - the retrospective MIDI capture surface:
 *                                    the note matcher, the commands, the
 *                                    persisted arm switch (owner item 14)
 *
 * Copyright (c) 2026 LMMS developers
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

#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

#include "AudioEngine.h"
#include "ConfigManager.h"
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "Midi.h"
#include "MidiClient.h"
#include "MidiClip.h"
#include "MidiEvent.h"
#include "Note.h"
#include "RetroMidiCapture.h"
#include "RetroMidiCaptureSettings.h"   // applyPersistedRetroCaptureArm()
#include "RetroMidiClipWriter.h"
#include "Song.h"
#include "TimePos.h"

using namespace lmms;

namespace
{

//! One note as the tests read it back off the clip.
struct WrittenNote
{
	int key;
	tick_t position;
	tick_t length;
	int velocity;
};

std::vector<WrittenNote> notesOf(const MidiClip* clip)
{
	std::vector<WrittenNote> notes;
	for (const Note* note : clip->notes())
	{
		notes.push_back(WrittenNote{note->key(), note->pos().getTicks(),
			note->length().getTicks(), static_cast<int>(note->getVolume())});
	}
	return notes;
}

//! A ring element with nothing left to chance (the writer's input, built the
//! way RetroMidiCapture::capture() builds one).
RetroMidiEvent element(std::uint8_t type, std::uint32_t tick, std::uint8_t param1,
	std::uint8_t param2, std::uint8_t channel = 0)
{
	RetroMidiEvent event{};
	event.tick = tick;
	event.type = type;
	event.channel = channel;
	event.param1 = param1;
	event.param2 = param2;
	return event;
}

MidiEvent noteOn(int channel, int key, int velocity)
{
	return MidiEvent(MidiNoteOn, channel, key, velocity);
}

MidiEvent noteOff(int channel, int key)
{
	return MidiEvent(MidiNoteOff, channel, key, 0);
}

//! Tag an element with the ALSA client and port it was received from.
/*!
 * Written against the identity the snapshot carries: an ALSA source is a
 * (client, port) address (`snd_seq_addr_t`, /usr/include/alsa/seq_event.h), and
 * ports are numbered per client, so two clients both use port 0. A snapshot that
 * has only a port (cluster new-p14-243) keeps the port and loses the client -
 * which is exactly the defect, and is what lets this same test source be rebuilt
 * against the reverted product to show that the test fails on it.
 *
 * A file-scope helper rather than a member: moc rejects a template function
 * inside a QObject.
 */
template <typename Event>
void tagSource(Event& event, std::uint16_t client, std::uint16_t port)
{
	if constexpr (requires { event.source.client; })
	{
		event.source.client = client;
		event.source.port = port;
	}
	else
	{
		event.source = port;
	}
}

} // namespace


class RetroMidiCaptureCommandsTest : public QObject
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

	// ------------------------------------------------------------------
	// the note matcher, against a real MidiClip
	// ------------------------------------------------------------------

	//! Creates an instrument track with one empty MIDI clip; both ids come back
	//! through the out-parameters because QVERIFY's `return` needs a void scope.
	void makeInstrumentClip(QString* trackId, QString* clipId)
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const ControlResult track = registry->invoke(QStringLiteral("track.add"),
			QJsonObject{{QStringLiteral("type"), QStringLiteral("instrument")}});
		QVERIFY2(track.ok, qPrintable(track.errorMessage));
		*trackId = track.result.value(QStringLiteral("track")).toString();
		const ControlResult clip = registry->invoke(QStringLiteral("clip.add"),
			QJsonObject{{QStringLiteral("track"), *trackId},
				{QStringLiteral("position"), 0},
				{QStringLiteral("length"), 192}});
		QVERIFY2(clip.ok, qPrintable(clip.errorMessage));
		*clipId = clip.result.value(QStringLiteral("clip")).toString();
	}

	MidiClip* resolvedClip(const QString& clipId)
	{
		ControlResult error;
		control::ClipRef ref;
		MidiClip* clip = control::resolveMidiClip(clipId, &ref, &error);
		return clip;
	}

	//! AN EMPTY WINDOW WRITES NOTHING and reports nothing consumed - the
	//! "Capture MIDI" case with no capture armed.
	void emptyWindowWritesNothing()
	{
		QString trackId;
		QString clipId;
		makeInstrumentClip(&trackId, &clipId);
		MidiClip* clip = resolvedClip(clipId);
		QVERIFY(clip != nullptr);

		const RetroMidiClipWrite written = writeWindowToClip(clip, nullptr, 0, 0);
		QCOMPARE(written.notes, 0);
		QCOMPARE(written.consumed, 0);
		QVERIFY(clip->notes().empty());

		// A null clip is a refusal, not a crash.
		const RetroMidiEvent one = element(MidiNoteOn, 10, 60, 100);
		const RetroMidiClipWrite refused = writeWindowToClip(nullptr, &one, 1, 10);
		QCOMPARE(refused.notes, 0);
	}

	//! ONE PAIR becomes exactly one note, with the caller's ticks taken as given.
	void singleNoteOnOffWritesOneNote()
	{
		QString trackId;
		QString clipId;
		makeInstrumentClip(&trackId, &clipId);
		MidiClip* clip = resolvedClip(clipId);
		QVERIFY(clip != nullptr);

		const RetroMidiEvent window[] = {
			element(MidiNoteOn, 100, 60, 100),
			element(MidiNoteOff, 148, 60, 64),
		};
		const RetroMidiClipWrite written = writeWindowToClip(clip, window, 2, 100);

		QCOMPARE(written.notes, 1);
		QCOMPARE(written.unmatchedOns, 0);
		QCOMPARE(written.unmatchedOffs, 0);
		QCOMPARE(written.consumed, 2);
		QCOMPARE(written.windowStart, 100);
		// The window ends at the newest NOTE event, which is this release (a
		// control change after it would not move the end).
		QCOMPARE(written.windowEnd, 148);
		const std::vector<WrittenNote> notes = notesOf(clip);
		QCOMPARE(static_cast<int>(notes.size()), 1);
		QCOMPARE(notes[0].key, 60);
		QCOMPARE(notes[0].position, 0);   // 100 - windowStart 100
		QCOMPARE(notes[0].length, 48);
		QCOMPARE(notes[0].velocity, 100);
	}

	//! OVERLAPPING notes: two keys sounding at once are two notes, and a
	//! release closes the OLDEST open note of its own (channel, key) - FIFO -
	//! so a repeated key does not swallow the first note's length.
	void overlappingWindowWritesEachNoteItsOwnLength()
	{
		QString trackId;
		QString clipId;
		makeInstrumentClip(&trackId, &clipId);
		MidiClip* clip = resolvedClip(clipId);
		QVERIFY(clip != nullptr);

		// Two different keys overlap; then the same key twice, its first release
		// arriving after the second strike.
		const RetroMidiEvent window[] = {
			element(MidiNoteOn, 0, 60, 100),    // A: 0..30
			element(MidiNoteOn, 10, 64, 90),    // B: 10..20
			element(MidiNoteOff, 20, 64, 0),    // closes B
			element(MidiNoteOn, 25, 60, 80),    // C: 25..40, same key as A
			element(MidiNoteOff, 30, 60, 0),    // closes A (oldest 60), not C
			element(MidiNoteOff, 40, 60, 0),    // closes C
		};
		const RetroMidiClipWrite written = writeWindowToClip(clip, window, 6, 0);

		QCOMPARE(written.notes, 3);
		QCOMPARE(written.unmatchedOns, 0);
		QCOMPARE(written.unmatchedOffs, 0);
		QCOMPARE(written.windowEnd, 40);
		const std::vector<WrittenNote> notes = notesOf(clip);
		QCOMPARE(static_cast<int>(notes.size()), 3);
		// The clip's list is position-sorted (MidiClip::addNote).
		QCOMPARE(notes[0].key, 60);
		QCOMPARE(notes[0].position, 0);
		QCOMPARE(notes[0].length, 30);   // closed by the 30 release, FIFO
		QCOMPARE(notes[1].key, 64);
		QCOMPARE(notes[1].position, 10);
		QCOMPARE(notes[1].length, 10);
		QCOMPARE(notes[2].key, 60);
		QCOMPARE(notes[2].position, 25);
		QCOMPARE(notes[2].length, 15);
	}

	//! element() with the ALSA client AND port set, for the tests that need two
	//! distinct input sources.
	RetroMidiEvent fromSource(std::uint16_t client, std::uint16_t port, std::uint8_t type,
		std::uint32_t tick, std::uint8_t param1, std::uint8_t param2, std::uint8_t channel = 0)
	{
		RetroMidiEvent event = element(type, tick, param1, param2, channel);
		tagSource(event, client, port);
		return event;
	}

	//! element() with the ALSA source port set, for the tests that need two ports.
	RetroMidiEvent fromPort(std::uint16_t source, std::uint8_t type, std::uint32_t tick,
		std::uint8_t param1, std::uint8_t param2, std::uint8_t channel = 0)
	{
		return fromSource(0, source, type, tick, param1, param2, channel);
	}

	//! TWO PORTS playing the SAME channel and key do not cross-match: the
	//! matching key is (source, channel, key), so each port's release closes its
	//! OWN open note. Matching on (channel, key) alone let a release from one
	//! port close the other port's note, producing two notes of the wrong length
	//! (measured: two 20-tick notes where the notes are 10 and 30).
	void twoPortsSameKeyDoNotCrossMatch()
	{
		QString trackId;
		QString clipId;
		makeInstrumentClip(&trackId, &clipId);
		MidiClip* clip = resolvedClip(clipId);
		QVERIFY(clip != nullptr);

		const RetroMidiEvent window[] = {
			fromPort(0, MidiNoteOn, 0, 60, 100),    // port 0: 0..30
			fromPort(1, MidiNoteOn, 10, 60, 100),   // port 1: 10..20, same channel+key
			fromPort(1, MidiNoteOff, 20, 60, 0),    // closes port 1's OWN note
			fromPort(0, MidiNoteOff, 30, 60, 0),    // closes port 0's note
		};
		const RetroMidiClipWrite written = writeWindowToClip(clip, window, 4, 0);

		QCOMPARE(written.notes, 2);
		QCOMPARE(written.unmatchedOns, 0);
		QCOMPARE(written.unmatchedOffs, 0);
		QCOMPARE(written.windowEnd, 30);
		const std::vector<WrittenNote> notes = notesOf(clip);
		QCOMPARE(static_cast<int>(notes.size()), 2);
		QCOMPARE(notes[0].position, 0);
		QCOMPARE(notes[0].length, 30);
		QCOMPARE(notes[1].position, 10);
		QCOMPARE(notes[1].length, 10);
	}

	//! The three notes the two-client window must produce, by position and
	//! length. Split out of the test so each function stays well inside the
	//! complexity gate's limit.
	void verifyTwoClientsNotes(const std::vector<WrittenNote>& notes)
	{
		QCOMPARE(static_cast<int>(notes.size()), 3);
		QCOMPARE(notes[0].position, 0);
		QCOMPARE(notes[0].length, 40);
		QCOMPARE(notes[1].position, 10);
		QCOMPARE(notes[1].length, 10);
		QCOMPARE(notes[2].position, 25);
		QCOMPARE(notes[2].length, 5);
	}

	//! cluster new-p14-243: TWO ALSA CLIENTS WHOSE PORTS CARRY THE SAME NUMBER
	//! are two input sources, not one. An ALSA address is a (client, port) pair
	//! and ports are numbered per client (`snd_seq_addr_t`, alsa/seq_event.h), so
	//! client 20 port 0 and client 24 port 0 are as different as ports 0 and 1.
	//! The snapshot stored the port alone, so a release from one client closed
	//! the other client's older note and every note came out the wrong length.
	//!
	//! Measured with a port-only identity: 20, 20 and 15 ticks. Measured with the
	//! (client, port) identity: 40, 10 and 5, and no note lost in either world -
	//! one merged port still pairs each release with some open note, so the loss
	//! is in the lengths, not in the counts.
	void twoClientsOnTheSamePortDoNotCrossMatch()
	{
		QString trackId;
		QString clipId;
		makeInstrumentClip(&trackId, &clipId);
		MidiClip* clip = resolvedClip(clipId);
		QVERIFY(clip != nullptr);

		const RetroMidiEvent window[] = {
			fromSource(20, 0, MidiNoteOn, 0, 60, 100),    // client 20: 0..40
			fromSource(24, 0, MidiNoteOn, 10, 60, 100),   // client 24: 10..20
			fromSource(24, 0, MidiNoteOff, 20, 60, 0),    // closes client 24's note
			fromSource(24, 0, MidiNoteOn, 25, 60, 90),    // client 24 again: 25..30
			fromSource(24, 0, MidiNoteOff, 30, 60, 0),    // closes it
			fromSource(20, 0, MidiNoteOff, 40, 60, 0),    // closes client 20's note
		};
		const RetroMidiClipWrite written = writeWindowToClip(clip, window, 6, 0);

		QCOMPARE(written.notes, 3);
		// Every strike is still matched with a release in both worlds; these pin
		// that the fix costs no pair, it only stops the pairs from crossing.
		QCOMPARE(written.unmatchedOns, 0);
		QCOMPARE(written.unmatchedOffs, 0);
		QCOMPARE(written.windowEnd, 40);
		verifyTwoClientsNotes(notesOf(clip));
	}

	//! An unmatched note-on is closed at the window's end (one tick minimum)
	//! AND counted, so the caller can see the capture was cut off.
	void unmatchedNoteOnIsClosedAtTheWindowEnd()
	{
		QString trackId;
		QString clipId;
		makeInstrumentClip(&trackId, &clipId);
		MidiClip* clip = resolvedClip(clipId);
		QVERIFY(clip != nullptr);

		const RetroMidiEvent window[] = {
			element(MidiNoteOn, 0, 60, 100),    // never released
			element(MidiControlChange, 12, 7, 64),
			element(MidiNoteOn, 40, 62, 100),   // never released; sets the window end
		};
		const RetroMidiClipWrite written = writeWindowToClip(clip, window, 3, 0);

		QCOMPARE(written.notes, 2);
		QCOMPARE(written.unmatchedOns, 2);
		QCOMPARE(written.skipped, 1);
		QCOMPARE(written.windowEnd, 40);
		const std::vector<WrittenNote> notes = notesOf(clip);
		QCOMPARE(static_cast<int>(notes.size()), 2);
		QCOMPARE(notes[0].length, 40);
		QCOMPARE(notes[1].length, 1);  // closed at the end, clamped to one tick
	}

	//! An omitted edge uses the latest note tick even when that tick is negative;
	//! -1 is a valid tick and cannot double as the default-edge sentinel.
	void omittedWindowEndAtNegativeTickUsesLatestEvent()
	{
		QString trackId;
		QString clipId;
		makeInstrumentClip(&trackId, &clipId);
		MidiClip* clip = resolvedClip(clipId);
		QVERIFY(clip != nullptr);

		RetroMidiEvent event = element(MidiNoteOn, 0, 60, 100);
		event.tick = -10;
		const RetroMidiClipWrite written = writeWindowToClip(clip, &event, 1, -10);

		QCOMPARE(written.notes, 1);
		QCOMPARE(written.unmatchedOns, 1);
		QCOMPARE(written.windowStart, -10);
		QCOMPARE(written.windowEnd, -10);
		const std::vector<WrittenNote> notes = notesOf(clip);
		QCOMPARE(static_cast<int>(notes.size()), 1);
		QCOMPARE(notes[0].position, 0);
		QCOMPARE(notes[0].length, 1);
	}

	//! A release with no note-on before it (the capture started mid-note) is
	//! counted, never invented into a note.
	void releaseWithoutNoteOnIsCounted()
	{
		QString trackId;
		QString clipId;
		makeInstrumentClip(&trackId, &clipId);
		MidiClip* clip = resolvedClip(clipId);
		QVERIFY(clip != nullptr);

		const RetroMidiEvent window[] = {element(MidiNoteOff, 0, 60, 0)};
		const RetroMidiClipWrite written = writeWindowToClip(clip, window, 1, 0);
		QCOMPARE(written.notes, 0);
		QCOMPARE(written.unmatchedOffs, 1);
		QVERIFY(clip->notes().empty());
	}

	//! A note-on with velocity 0 is a note-off (the running-status form).
	void zeroVelocityNoteOnIsARelease()
	{
		QString trackId;
		QString clipId;
		makeInstrumentClip(&trackId, &clipId);
		MidiClip* clip = resolvedClip(clipId);
		QVERIFY(clip != nullptr);

		const RetroMidiEvent window[] = {
			element(MidiNoteOn, 0, 60, 100),
			element(MidiNoteOn, 24, 60, 0),
		};
		const RetroMidiClipWrite written = writeWindowToClip(clip, window, 2, 0);
		QCOMPARE(written.notes, 1);
		QCOMPARE(written.unmatchedOns, 0);
		const std::vector<WrittenNote> notes = notesOf(clip);
		QCOMPARE(static_cast<int>(notes.size()), 1);
		QCOMPARE(notes[0].length, 24);
	}

	//! Non-note events are counted and written nowhere.
	void nonNoteEventsAreSkipped()
	{
		QString trackId;
		QString clipId;
		makeInstrumentClip(&trackId, &clipId);
		MidiClip* clip = resolvedClip(clipId);
		QVERIFY(clip != nullptr);

		const RetroMidiEvent window[] = {
			element(MidiControlChange, 0, 7, 100),
			element(MidiPitchBend, 1, 0, 64),
			element(MidiNoteOn, 2, 60, 100),
			element(MidiNoteOff, 10, 60, 0),
			element(MidiSysEx, 11, 0, 0),
		};
		const RetroMidiClipWrite written = writeWindowToClip(clip, window, 5, 0);
		QCOMPARE(written.notes, 1);
		QCOMPARE(written.skipped, 3);
		QCOMPARE(written.consumed, 5);
		QCOMPARE(static_cast<int>(clip->notes().size()), 1);
	}

	// ------------------------------------------------------------------
	// the commands
	// ------------------------------------------------------------------

	//! The three commands are registered with the contract's parts, and the two
	//! modes are headless-safe (empty `requires`), which is what the A15 reverse
	//! sweep requires of them.
	void theThreeCommandsAreRegistered()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const QStringList required = {
			QStringLiteral("midi.retro_capture_arm"),
			QStringLiteral("midi.retro_capture_status"),
			QStringLiteral("midi.retro_capture_to_clip"),
		};
		for (const QString& id : required)
		{
			QVERIFY2(registry->hasCommand(id), qPrintable(id));
			const ControlCommand* cmd = registry->command(id);
			QVERIFY(cmd != nullptr);
			QCOMPARE(cmd->group, QStringLiteral("midi"));
			QVERIFY(!cmd->verb.isEmpty());
			QVERIFY(!cmd->description.isEmpty());
			QVERIFY(!cmd->argsSchema.isEmpty());
			QVERIFY(!cmd->resultSchema.isEmpty());
			QVERIFY2(cmd->requiresDecl.isEmpty(),
				qPrintable(id + " declares a requirement; it is headless-safe"));
		}
		QVERIFY(registry->command(QStringLiteral("midi.retro_capture_to_clip"))->mutating);
		QVERIFY(!registry->command(QStringLiteral("midi.retro_capture_arm"))->mutating);
		QVERIFY(!registry->command(QStringLiteral("midi.retro_capture_status"))->mutating);
	}

	//! Arm, re-arm, disarm: `changed` says whether the mode moved, and the
	//! status command reads the same flag.
	void armDisarmAndStatusThroughTheCommands()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		MidiClient* client = Engine::audioEngine() != nullptr
			? Engine::audioEngine()->midiClient() : nullptr;
		QVERIFY(client != nullptr);

		const ControlResult disarmed = registry->invoke(QStringLiteral("midi.retro_capture_arm"),
			QJsonObject{{QStringLiteral("armed"), false}});
		QVERIFY2(disarmed.ok, qPrintable(disarmed.errorMessage));
		QVERIFY(!disarmed.result.value(QStringLiteral("armed")).toBool());
		QVERIFY(!client->retroCapture().isArmed());

		// No argument means arm - the deterministic reading of the verb.
		const ControlResult armed = registry->invoke(QStringLiteral("midi.retro_capture_arm"));
		QVERIFY2(armed.ok, qPrintable(armed.errorMessage));
		QVERIFY(armed.result.value(QStringLiteral("armed")).toBool());
		QVERIFY(armed.result.value(QStringLiteral("changed")).toBool());
		QVERIFY(client->retroCapture().isArmed());
		QCOMPARE(armed.result.value(QStringLiteral("capacity_events")).toInt(),
			static_cast<int>(client->retroCapture().ring().capacity()));

		// Arming an armed capture changes nothing.
		const ControlResult again = registry->invoke(QStringLiteral("midi.retro_capture_arm"));
		QVERIFY2(again.ok, qPrintable(again.errorMessage));
		QVERIFY(again.result.value(QStringLiteral("armed")).toBool());
		QVERIFY(!again.result.value(QStringLiteral("changed")).toBool());

		const ControlResult status = registry->invoke(QStringLiteral("midi.retro_capture_status"));
		QVERIFY2(status.ok, qPrintable(status.errorMessage));
		QVERIFY(status.result.value(QStringLiteral("armed")).toBool());
		QCOMPARE(status.result.value(QStringLiteral("capacity_events")).toInt(),
			static_cast<int>(client->retroCapture().ring().capacity()));
		QCOMPARE(status.result.value(QStringLiteral("events_buffered")).toInt(),
			static_cast<int>(client->retroCapture().ring().bufferedCount()));
		QVERIFY(status.result.contains(QStringLiteral("out_queue_overflows")));
		QVERIFY(status.result.value(QStringLiteral("out_queue_overflows")).toDouble() >= 0.0);
		QVERIFY(!status.result.value(QStringLiteral("client")).toString().isEmpty());

		const ControlResult off = registry->invoke(QStringLiteral("midi.retro_capture_arm"),
			QJsonObject{{QStringLiteral("armed"), false}});
		QVERIFY2(off.ok, qPrintable(off.errorMessage));
		QVERIFY(!off.result.value(QStringLiteral("armed")).toBool());
		QVERIFY(off.result.value(QStringLiteral("changed")).toBool());
		QVERIFY(!client->retroCapture().isArmed());
	}

	//! An unarmed capture has nothing to write: a typed refusal, no clip.
	void toClipRefusesWhenNothingWasCaptured()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const int clipsBefore = registry->invoke(QStringLiteral("arrangement.get_state"))
			.result.value(QStringLiteral("clip_count")).toInt();

		const ControlResult captured = registry->invoke(QStringLiteral("midi.retro_capture_to_clip"));
		QVERIFY2(!captured.ok, "an empty capture window was written to a clip");
		QCOMPARE(captured.errorKind, ControlErrorKind::NotFound);
		QVERIFY(captured.errorMessage.contains(QStringLiteral("empty")));

		const int clipsAfter = registry->invoke(QStringLiteral("arrangement.get_state"))
			.result.value(QStringLiteral("clip_count")).toInt();
		QCOMPARE(clipsAfter, clipsBefore);
	}

	//! The persisted switch: the config key is the restored state, and the arm
	//! command rewrites it only when the mode moved.
	void persistedArmSwitchRoundTrips()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		MidiClient* client = Engine::audioEngine() != nullptr
			? Engine::audioEngine()->midiClient() : nullptr;
		QVERIFY(client != nullptr);
		ConfigManager* config = ConfigManager::inst();

		// Leave the store as we found it (the TelemetryTest convention).
		const QString previous = config->value(QStringLiteral("midi"),
			QStringLiteral("retrocapture"), QString());

		// The persisted key is applied by the startup hook, not by the capture
		// object's constructor (which runs before main()).
		config->setValue(QStringLiteral("midi"), QStringLiteral("retrocapture"), QStringLiteral("1"));
		applyPersistedRetroCaptureArm();
		QVERIFY(client->retroCapture().isArmed());

		config->setValue(QStringLiteral("midi"), QStringLiteral("retrocapture"), QStringLiteral("0"));
		applyPersistedRetroCaptureArm();
		QVERIFY(!client->retroCapture().isArmed());

		// The command writes the key when - and only when - the mode moves.
		const ControlResult armed = registry->invoke(QStringLiteral("midi.retro_capture_arm"));
		QVERIFY2(armed.ok, qPrintable(armed.errorMessage));
		QVERIFY(armed.result.value(QStringLiteral("persisted")).toBool());
		QCOMPARE(config->value(QStringLiteral("midi"), QStringLiteral("retrocapture"), QString()),
			QStringLiteral("1"));

		const ControlResult disarmed = registry->invoke(QStringLiteral("midi.retro_capture_arm"),
			QJsonObject{{QStringLiteral("armed"), false}});
		QVERIFY2(disarmed.ok, qPrintable(disarmed.errorMessage));
		QCOMPARE(config->value(QStringLiteral("midi"), QStringLiteral("retrocapture"), QString()),
			QStringLiteral("0"));
		QVERIFY(!disarmed.result.value(QStringLiteral("persisted")).toBool());

		// Restore what the runner's config held before this test.
		if (previous.isEmpty())
		{
			config->deleteValue(QStringLiteral("midi"), QStringLiteral("retrocapture"));
		}
		else
		{
			config->setValue(QStringLiteral("midi"), QStringLiteral("retrocapture"), previous);
		}
		config->saveConfigFile();
	}

	//! The whole seam end to end: record through RetroMidiCapture::capture()
	//! (the MIDI-thread entry point), then materialise the window into ONE clip
	//! on a named track, with one journalled checkpoint under it.
	void captureThenToClipWritesTheWindowIntoOneClip()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		MidiClient* client = Engine::audioEngine() != nullptr
			? Engine::audioEngine()->midiClient() : nullptr;
		QVERIFY(client != nullptr);
		RetroMidiCapture& capture = client->retroCapture();

		const int bufferedBefore = static_cast<int>(capture.ring().bufferedCount());
		QVERIFY(registry->invoke(QStringLiteral("midi.retro_capture_arm"),
			QJsonObject{{QStringLiteral("armed"), true}}).ok);

		// Two notes, plus a CC the matcher must skip.
		capture.capture(noteOn(0, 60, 100), 480);
		capture.capture(noteOff(0, 60), 528);
		capture.capture(noteOn(0, 64, 90), 600);
		capture.capture(noteOff(0, 64), 624);
		capture.capture(MidiEvent(MidiControlChange, 0, 7, 100), 700);

		const ControlResult status = registry->invoke(QStringLiteral("midi.retro_capture_status"));
		QVERIFY2(status.ok, qPrintable(status.errorMessage));
		QCOMPARE(status.result.value(QStringLiteral("events_buffered")).toInt(),
			bufferedBefore + 5);
		QVERIFY(status.result.value(QStringLiteral("ticks_span")).toInt() >= 220);
		QVERIFY(status.result.value(QStringLiteral("seconds_span")).toDouble() > 0.0);

		QString trackId;
		QString unusedClipId;
		makeInstrumentClip(&trackId, &unusedClipId);
		const int clipsBefore = registry->invoke(QStringLiteral("arrangement.get_state"))
			.result.value(QStringLiteral("clip_count")).toInt();

		const ControlResult captured = registry->invoke(
			QStringLiteral("midi.retro_capture_to_clip"),
			QJsonObject{{QStringLiteral("track"), trackId}});
		QVERIFY2(captured.ok, qPrintable(captured.errorMessage));
		const QString clipId = captured.result.value(QStringLiteral("clip")).toString();
		QVERIFY(clipId.startsWith(QStringLiteral("clip-")));
		QCOMPARE(captured.result.value(QStringLiteral("track")).toString(), trackId);
		QCOMPARE(captured.result.value(QStringLiteral("events_written")).toInt(), 2);
		QCOMPARE(captured.result.value(QStringLiteral("unmatched_ons")).toInt(), 0);
		QCOMPARE(captured.result.value(QStringLiteral("events")).toInt(), bufferedBefore + 5);
		// The clip starts at the window's first tick and is a whole number of
		// bars: the window is 480..700 (220 ticks), which is 2 bars of 192.
		QCOMPARE(captured.result.value(QStringLiteral("position")).toInt(), 480);
		QCOMPARE(captured.result.value(QStringLiteral("length")).toInt(),
			2 * Engine::getSong()->ticksPerBar());
		QCOMPARE(registry->invoke(QStringLiteral("arrangement.get_state"))
			.result.value(QStringLiteral("clip_count")).toInt(), clipsBefore + 1);

		MidiClip* clip = resolvedClip(clipId);
		QVERIFY(clip != nullptr);
		const std::vector<WrittenNote> notes = notesOf(clip);
		QVERIFY(static_cast<int>(notes.size()) >= 2);
		bool sawFirst = false;
		bool sawSecond = false;
		for (const WrittenNote& note : notes)
		{
			if (note.key == 60 && note.position == 0 && note.length == 48) { sawFirst = true; }
			if (note.key == 64 && note.position == 120 && note.length == 24) { sawSecond = true; }
		}
		QVERIFY2(sawFirst, "the 60 note is missing from the captured clip");
		QVERIFY2(sawSecond, "the 64 note is missing from the captured clip");

		// SPEC A16: the transaction records clip.delete as the inverse, and one
		// control.undo removes the whole capture.
		const ControlResult undo = registry->invoke(QStringLiteral("control.undo"));
		QVERIFY2(undo.ok, qPrintable(undo.errorMessage));
		QCOMPARE(registry->invoke(QStringLiteral("arrangement.get_state"))
			.result.value(QStringLiteral("clip_count")).toInt(), clipsBefore);
		// The clip is gone from the arrangement - the undo restored the track.
		QVERIFY(resolvedClip(clipId) == nullptr);

		registry->invoke(QStringLiteral("midi.retro_capture_arm"),
			QJsonObject{{QStringLiteral("armed"), false}});
	}

	//! R5.4, "Capture MIDI into the focused view": with no track named and no clip selected,
	//! the capture lands on the track being MONITORED - the one the auto-assigned MIDI input
	//! follows (the newest track, or the one last focused in the piano roll) - not the song's
	//! first instrument track; 'chosen_by' names the rule, and a named track still wins.
	void captureLandsOnTheMonitoredTrack()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		RetroMidiCapture& capture = Engine::audioEngine()->midiClient()->retroCapture();
		QVERIFY(registry->invoke(QStringLiteral("midi.retro_capture_arm"),
			QJsonObject{{QStringLiteral("armed"), true}}).ok);
		capture.capture(noteOn(0, 62, 100), 960);
		capture.capture(noteOff(0, 62), 1008);

		QString first;
		QString second;
		QString unusedClip;
		makeInstrumentClip(&first, &unusedClip);
		makeInstrumentClip(&second, &unusedClip);
		const auto landsOn = [registry](const QJsonObject& args, QString* track, QString* rule) {
			const ControlResult captured = registry->invoke(QStringLiteral("midi.retro_capture_to_clip"), args);
			*track = captured.ok ? captured.result.value(QStringLiteral("track")).toString() : captured.errorMessage;
			*rule = captured.result.value(QStringLiteral("chosen_by")).toString();
			if (captured.ok) { registry->invoke(QStringLiteral("control.undo")); }
		};
		QString track;
		QString rule;
		// The newest track is the monitored one: its constructor took the auto-assigned input.
		landsOn(QJsonObject{}, &track, &rule);
		QCOMPARE(track, second);
		QCOMPARE(rule, QStringLiteral("monitored"));
		// Focus moves the input (what the piano roll and piano view do), and the capture follows it.
		ControlResult error;
		auto* firstTrack = dynamic_cast<InstrumentTrack*>(control::resolveTrack(first, &error));
		QVERIFY(firstTrack != nullptr);
		firstTrack->autoAssignMidiDevice(true);
		landsOn(QJsonObject{}, &track, &rule);
		QCOMPARE(track, first);
		QCOMPARE(rule, QStringLiteral("monitored"));
		landsOn(QJsonObject{{QStringLiteral("track"), second}}, &track, &rule);
		QCOMPARE(track, second);
		QCOMPARE(rule, QStringLiteral("track"));

		registry->invoke(QStringLiteral("midi.retro_capture_arm"), QJsonObject{{QStringLiteral("armed"), false}});
	}

	//! The default clip length: the window rounded UP to whole bars, and never
	//! less than one bar. A window that is already a whole number of bars is
	//! that many bars - the old formula added a bar after the division, so a
	//! note played from tick 0 and released at tick 192 (one 192-tick bar)
	//! produced a clip twice as long as the playing it holds.
	//!
	//! Each window empties the ring first: the ring is drop-OLDEST,
	//! so a full capacity of controller events (which the note matcher skips)
	//! leaves a window holding nothing but this case's own, at a tick it picks.
	void theDefaultLengthIsTheWindowRoundedUpToWholeBars()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		RetroMidiCapture& capture = Engine::audioEngine()->midiClient()->retroCapture();
		QVERIFY(registry->invoke(QStringLiteral("midi.retro_capture_arm"),
			QJsonObject{{QStringLiteral("armed"), true}}).ok);
		const tick_t bar = Engine::getSong()->ticksPerBar();
		QVERIFY(bar > 0);

		QString trackId;
		QString unusedClipId;
		makeInstrumentClip(&trackId, &unusedClipId);

		//! Overwrites every retained event, then plays one note pair at \a at.
		const auto window = [&capture](tick_t at, int key, tick_t release) {
			for (std::size_t i = 0; i < capture.ring().capacity(); ++i)
			{
				capture.capture(MidiEvent(MidiControlChange, 0, 7, 100), at);
			}
			capture.capture(noteOn(0, key, 100), at);
			capture.capture(noteOff(0, key), release);
		};

		// Exactly one bar of playing: the clip is that one bar, not two.
		window(100000, 60, 100000 + bar);
		const ControlResult exact = registry->invoke(
			QStringLiteral("midi.retro_capture_to_clip"),
			QJsonObject{{QStringLiteral("track"), trackId}});
		QVERIFY2(exact.ok, qPrintable(exact.errorMessage));
		QCOMPARE(exact.result.value(QStringLiteral("position")).toInt(), 100000);
		QCOMPARE(exact.result.value(QStringLiteral("length")).toInt(),
			static_cast<int>(bar));
		QVERIFY(registry->invoke(QStringLiteral("control.undo")).ok);

		// Eight ticks of playing still gets a clip a hand can grab: one bar.
		window(200000, 62, 200008);
		const ControlResult shortWindow = registry->invoke(
			QStringLiteral("midi.retro_capture_to_clip"),
			QJsonObject{{QStringLiteral("track"), trackId}});
		QVERIFY2(shortWindow.ok, qPrintable(shortWindow.errorMessage));
		QCOMPARE(shortWindow.result.value(QStringLiteral("position")).toInt(), 200000);
		QCOMPARE(shortWindow.result.value(QStringLiteral("length")).toInt(),
			static_cast<int>(bar));

		// Half a bar over the line rounds up to two, not to one.
		window(300000, 64, 300000 + bar + 8);
		const ControlResult overLine = registry->invoke(
			QStringLiteral("midi.retro_capture_to_clip"),
			QJsonObject{{QStringLiteral("track"), trackId}});
		QVERIFY2(overLine.ok, qPrintable(overLine.errorMessage));
		QCOMPARE(overLine.result.value(QStringLiteral("length")).toInt(),
			static_cast<int>(2 * bar));

		registry->invoke(QStringLiteral("midi.retro_capture_arm"),
			QJsonObject{{QStringLiteral("armed"), false}});
	}

	//! A window stamped past the end of the timeline does not wrap the bar
	//! rounding into a short clip. The stamp is not always a song position: the
	//! ALSA sequencer records its own queue tick (`ev->time.tick`,
	//! src/core/midi/MidiAlsaSeq.cpp:1003), which no schema and no song-length
	//! check bounds, so a window can reach the top of tick_t.
	//!
	//! `span + bar - 1` overflowed signed tick_t there. With a span of
	//! INT32_MAX - 16 and a 192-tick bar the sum wrapped negative, the division
	//! and the multiplication stayed negative, the one-bar minimum won and the
	//! clip came out ONE BAR long - every tick of the window dropped. The
	//! rounding is 64-bit now and the length is capped at MaxSongLength, the
	//! largest length this command's own resultSchema (and clip.add's `length`
	//! argument) admits.
	//!
	//! The window holds controller events only, so the note matcher writes no
	//! note: the writer bounds its reported `window_end` by the NOTE events,
	//! and a note at the far tick would put that reply field outside the
	//! command's schema and hide the length under a schema refusal.
	void aWindowStampedPastTheTimelineClampsItsLengthInsteadOfWrapping()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		RetroMidiCapture& capture = Engine::audioEngine()->midiClient()->retroCapture();
		QVERIFY(registry->invoke(QStringLiteral("midi.retro_capture_arm"),
			QJsonObject{{QStringLiteral("armed"), true}}).ok);
		const tick_t bar = Engine::getSong()->ticksPerBar();
		QVERIFY(bar > 0);

		QString trackId;
		QString unusedClipId;
		makeInstrumentClip(&trackId, &unusedClipId);

		// The far edge: span + bar - 1 is past INT32_MAX from tick 0, so the
		// 32-bit rounding used to wrap.
		constexpr tick_t pastTheTimeline = INT32_MAX - 16;
		QVERIFY(pastTheTimeline > MaxSongLength);
		for (std::size_t i = 0; i < capture.ring().capacity(); ++i)
		{
			capture.capture(MidiEvent(MidiControlChange, 0, 7, 100), 0);
		}
		capture.capture(MidiEvent(MidiControlChange, 0, 7, 100), 0);
		capture.capture(MidiEvent(MidiControlChange, 0, 7, 100), pastTheTimeline);
		// The capture edge, made deterministic: a stale published tick from
		// another case could stretch the window further.
		const tick_t previousPublishedTick = RetroMidiCapture::publishedTick();
		RetroMidiCapture::publishTick(0);
		const ControlResult captured = registry->invoke(
			QStringLiteral("midi.retro_capture_to_clip"),
			QJsonObject{{QStringLiteral("track"), trackId}});
		RetroMidiCapture::publishTick(previousPublishedTick);

		QVERIFY2(captured.ok, qPrintable(captured.errorMessage));
		QCOMPARE(captured.result.value(QStringLiteral("position")).toInt(), 0);
		QCOMPARE(captured.result.value(QStringLiteral("length")).toInt(),
			static_cast<int>(MaxSongLength));
		MidiClip* clip = resolvedClip(captured.result.value(QStringLiteral("clip")).toString());
		QVERIFY(clip != nullptr);
		QCOMPARE(clip->length().getTicks(), MaxSongLength);

		QVERIFY(registry->invoke(QStringLiteral("control.undo")).ok);
		registry->invoke(QStringLiteral("midi.retro_capture_arm"),
			QJsonObject{{QStringLiteral("armed"), false}});
	}

	//! The status span across opposite tick_t extremes does not wrap negative.
	//! `newest - oldest` in tick_t (int32) overflows signed when the window
	//! holds INT32_MIN and INT32_MAX - a retained window can, after a
	//! transport jump, since the ring keeps the most recent events at
	//! whatever tick the producer stamped them. The span is computed in
	//! 64 bits: ticks_span saturates at MaxSongLength (its declared
	//! resultSchema maximum, the same cap clipLengthFor applies), and
	//! seconds_span is derived from the full 64-bit span, so it stays
	//! positive and correct instead of going negative with the wrap.
	void statusSpanAcrossExtremeTicksDoesNotWrapNegative()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		RetroMidiCapture& capture = Engine::audioEngine()->midiClient()->retroCapture();
		QVERIFY(registry->invoke(QStringLiteral("midi.retro_capture_arm"),
			QJsonObject{{QStringLiteral("armed"), true}}).ok);
		for (std::size_t i = 0; i < capture.ring().capacity(); ++i)
		{
			capture.capture(MidiEvent(MidiControlChange, 0, 7, 100),
				std::numeric_limits<tick_t>::min());
		}
		capture.capture(MidiEvent(MidiControlChange, 0, 7, 100),
			std::numeric_limits<tick_t>::max());

		const ControlResult status = registry->invoke(QStringLiteral("midi.retro_capture_status"));
		registry->invoke(QStringLiteral("midi.retro_capture_arm"),
			QJsonObject{{QStringLiteral("armed"), false}});

		QVERIFY2(status.ok, qPrintable(status.errorMessage));
		QCOMPARE(status.result.value(QStringLiteral("ticks_span")).toInt(),
			static_cast<int>(MaxSongLength));
		const double spanTicks = static_cast<double>(
			static_cast<std::int64_t>(std::numeric_limits<tick_t>::max())
			- static_cast<std::int64_t>(std::numeric_limits<tick_t>::min()));
		const double expectedSeconds = TimePos::ticksToMilliseconds(
			spanTicks, Engine::getSong()->getTempo()) / 1000.0;
		const double actualSeconds = status.result.value(QStringLiteral("seconds_span")).toDouble();
		QVERIFY2(actualSeconds > 0.0, "seconds_span went negative with the wrapped span");
		QVERIFY2(std::abs(actualSeconds - expectedSeconds) < 0.01,
			"seconds_span does not match the full 64-bit tick span");
	}

	//! An unmatched note remains held through the capture edge, even when no
	//! later MIDI event arrives to carry that tick.
	void heldNoteClosesAtCaptureEdge()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		RetroMidiCapture& capture = Engine::audioEngine()->midiClient()->retroCapture();
		QVERIFY(registry->invoke(QStringLiteral("midi.retro_capture_arm"),
			QJsonObject{{QStringLiteral("armed"), true}}).ok);

		QString trackId;
		QString unusedClipId;
		makeInstrumentClip(&trackId, &unusedClipId);

		// Remove earlier events from the retained window, then leave only an
		// unmatched note-on at the first captured tick.
		for (std::size_t i = 0; i < capture.ring().capacity(); ++i)
		{
			capture.capture(MidiEvent(MidiControlChange, 0, 7, 100), 100);
		}
		capture.capture(noteOn(0, 65, 100), 100);

		const tick_t previousPublishedTick = RetroMidiCapture::publishedTick();
		constexpr tick_t captureEnd = 2000;
		RetroMidiCapture::publishTick(captureEnd);
		const ControlResult captured = registry->invoke(
			QStringLiteral("midi.retro_capture_to_clip"),
			QJsonObject{{QStringLiteral("track"), trackId}});
		QVERIFY2(captured.ok, qPrintable(captured.errorMessage));
		QCOMPARE(captured.result.value(QStringLiteral("unmatched_ons")).toInt(), 1);

		MidiClip* clip = resolvedClip(captured.result.value(QStringLiteral("clip")).toString());
		QVERIFY(clip != nullptr);
		const std::vector<WrittenNote> notes = notesOf(clip);
		QCOMPARE(static_cast<int>(notes.size()), 1);
		QCOMPARE(notes[0].key, 65);
		QCOMPARE(notes[0].length, captureEnd - 100);
		QCOMPARE(captured.result.value(QStringLiteral("window_end")).toInt(),
			static_cast<int>(captureEnd));

		QVERIFY(registry->invoke(QStringLiteral("control.undo")).ok);
		registry->invoke(QStringLiteral("midi.retro_capture_arm"),
			QJsonObject{{QStringLiteral("armed"), false}});
		RetroMidiCapture::publishTick(previousPublishedTick);
	}
};

QTEST_GUILESS_MAIN(RetroMidiCaptureCommandsTest)

#include "RetroMidiCaptureCommandsTest.moc"
