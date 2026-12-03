/*
 * ScriptMidiOutTest.cpp - zene.midiOut() notes leave through the engine's MIDI client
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

/*! LuaMidiOut::noteOn/noteOff used to be applied as a log line only ("MIDI out: ..."): the note never reached any
 *  MIDI client. ScriptEngine::applyCommand() now also hands it to ScriptMidiOut, which sends it through
 *  MidiClient::sendFromNonAudioThread() on the script's own output port. The log line is the documented mirror and
 *  stays. The client here is a recording, non-raw MidiClient installed through ScriptMidiOut's test seam. */

#include <QtTest>

#include <vector>

#include "ControlRegistry.h"
#include "Engine.h"
#include "MidiClient.h"
#include "MidiPort.h"
#include "ScriptBindings.h"
#include "ScriptEngine.h"
#include "ScriptMidiOut.h"

using namespace lmms;

namespace
{

struct Recorded
{
	int type;
	int channel;
	int key;
	int velocity;
	const MidiPort* port;
};

//! A non-raw MidiClient that records what reaches it on each of the two output paths.
class RecordingClient : public MidiClient
{
public:
	//! The audio path. A script note must never arrive here.
	void processOutEvent(const MidiEvent&, const TimePos&, const MidiPort*) override { ++audioPathCalls; }

	void reset()
	{
		events.clear();
		audioPathCalls = 0;
		accept = true;
	}

	std::vector<Recorded> events;
	int audioPathCalls = 0;
	bool accept = true;

protected:
	bool processNonAudioOutEvent(const MidiEvent& event, const MidiPort* port) override
	{
		events.push_back({static_cast<int>(event.type()), event.channel(), event.key(), event.velocity(), port});
		return accept;
	}
};

bool isNote(const Recorded& r, int type, int channel, int key, int velocity)
{
	return r.type == type && r.channel == channel && r.key == key && r.velocity == velocity;
}

//! How many of \a lines start with \a prefix.
int linesStartingWith(const QStringList& lines, const QString& prefix)
{
	int count = 0;
	for (const QString& line : lines) { count += line.startsWith(prefix) ? 1 : 0; }
	return count;
}

//! Queue one note-on and apply it.
void emitNoteOn(int channel, int key, int velocity)
{
	LuaMidiOut out;
	out.noteOn(channel, key, velocity);
	ScriptEngine::instance()->processCommands();
}

} // namespace

class ScriptMidiOutTest : public QObject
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
		ScriptMidiOut::setClientForTest(nullptr);
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init()
	{
		m_a.reset();
		m_b.reset();
		ScriptMidiOut::setClientForTest(nullptr);
		ScriptEngine::instance()->takeLogMessages();
		ScriptBindings::beginRun();
	}

	void cleanup() { ScriptMidiOut::setClientForTest(nullptr); }

	void aScriptNoteLeavesThroughTheMidiClient()
	{
		ScriptEngine* engine = ScriptEngine::instance();
		const quint64 sentBefore = ScriptMidiOut::sentCount();
		ScriptMidiOut::setClientForTest(&m_a);

		LuaMidiOut out;
		out.noteOn(2, 67, 111);
		out.noteOff(2, 67);
		QCOMPARE(engine->processCommands(), 2);

		QCOMPARE(m_a.events.size(), std::size_t{2});
		QVERIFY(isNote(m_a.events[0], MidiNoteOn, 2, 67, 111));
		QVERIFY(isNote(m_a.events[1], MidiNoteOff, 2, 67, 0));
		QVERIFY(ScriptMidiOut::port() != nullptr);
		QVERIFY(m_a.events[0].port == ScriptMidiOut::port());
		QVERIFY(m_a.events[1].port == ScriptMidiOut::port());
		QCOMPARE(ScriptMidiOut::port()->displayName(), ScriptMidiOut::portName());
		QCOMPARE(m_a.audioPathCalls, 0);
		QCOMPARE(ScriptMidiOut::sentCount(), sentBefore + 2);

		// The documented MIDI-out mirror is unchanged.
		const QStringList log = engine->takeLogMessages();
		QCOMPARE(log.size(), 2);
		QCOMPARE(log[0], QStringLiteral("MIDI out: note-on ch2 key67 vel111"));
		QCOMPARE(log[1], QStringLiteral("MIDI out: note-off ch2 key67 vel0"));
	}

	void outOfRangeNotesAreRefusedAndNotSent()
	{
		const quint64 refusedBefore = ScriptMidiOut::refusedCount();
		const quint64 sentBefore = ScriptMidiOut::sentCount();
		ScriptMidiOut::setClientForTest(&m_a);

		emitNoteOn(16, 60, 100);
		emitNoteOn(-1, 60, 100);
		emitNoteOn(0, 128, 100);
		emitNoteOn(0, 60, 128);

		QCOMPARE(m_a.events.size(), std::size_t{0});
		QCOMPARE(m_a.audioPathCalls, 0);
		QCOMPARE(ScriptMidiOut::sentCount(), sentBefore);
		QCOMPARE(ScriptMidiOut::refusedCount(), refusedBefore + 4);

		const QStringList log = ScriptEngine::instance()->takeLogMessages();
		QCOMPARE(linesStartingWith(log, QStringLiteral("MIDI out refused:")), 4);
		QVERIFY(log.contains(QStringLiteral(
			"MIDI out refused: ch16 key60 vel100 is outside channel 0-15, key 0-127, velocity 0-127")));
	}

	void aClientRefusalIsCountedNotSent()
	{
		const quint64 refusedBefore = ScriptMidiOut::refusedCount();
		const quint64 sentBefore = ScriptMidiOut::sentCount();
		m_a.accept = false;
		ScriptMidiOut::setClientForTest(&m_a);

		emitNoteOn(0, 60, 100);

		QCOMPARE(m_a.events.size(), std::size_t{1}); // it was offered, and refused
		QCOMPARE(ScriptMidiOut::sentCount(), sentBefore);
		QCOMPARE(ScriptMidiOut::refusedCount(), refusedBefore + 1);
		// A refusal by the client is not a script error: only the mirror line is logged.
		QCOMPARE(linesStartingWith(ScriptEngine::instance()->takeLogMessages(), QStringLiteral("MIDI out refused:")), 0);
	}

	void aNewClientGetsAFreshPort()
	{
		ScriptMidiOut::setClientForTest(&m_a);
		emitNoteOn(1, 60, 100);
		QCOMPARE(m_a.events.size(), std::size_t{1});
		QCOMPARE(ScriptMidiOut::port()->midiClient(), static_cast<MidiClient*>(&m_a));

		ScriptMidiOut::setClientForTest(&m_b);
		emitNoteOn(1, 62, 90);

		QCOMPARE(m_a.events.size(), std::size_t{1});
		QCOMPARE(m_b.events.size(), std::size_t{1});
		QVERIFY(isNote(m_b.events[0], MidiNoteOn, 1, 62, 90));
		QCOMPARE(ScriptMidiOut::port()->midiClient(), static_cast<MidiClient*>(&m_b));
		QVERIFY(m_b.events[0].port == ScriptMidiOut::port());
	}

private:
	RecordingClient m_a;
	RecordingClient m_b;
};

QTEST_GUILESS_MAIN(ScriptMidiOutTest)
#include "ScriptMidiOutTest.moc"
