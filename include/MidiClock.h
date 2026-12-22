/*
 * MidiClock.h - the DAW as a MIDI clock MASTER and as a MIDI clock SLAVE
 *               (0.3.0, the `clock.*` command group's engine half).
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

#ifndef LMMS_MIDI_CLOCK_H
#define LMMS_MIDI_CLOCK_H

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>

#include <QJsonObject>
#include <QObject>
#include <QString>

#include "Midi.h"
#include "TimePos.h" // DefaultTicksPerBar / DefaultStepsPerBar: the tick grid
#include "lmms_export.h"

class QTimer;
#ifdef LMMS_TESTING
class MidiClockSourceTest;
#endif

namespace lmms
{

class MidiClient;
class MidiEventProcessor;
class MidiPort;

// ---------------------------------------------------------------------------
// The MIDI clock grid, derived from the MIDI 1.0 specification and this
// engine's own tick resolution. These are DEFINITIONS, not tunables:
//
//   * a MIDI clock pulse is 1/24 of a quarter note (24 F8 bytes per quarter);
//   * a MIDI BEAT - the unit of a Song Position Pointer - is six clock pulses,
//     i.e. a sixteenth note;
//   * LMMS resolves a sixteenth as a "step", and calls a step a *beat* in the
//     TimePos vocabulary (DefaultStepsPerBar of them to a bar).
//
// At this tree's 192 ticks/bar and 16 steps/bar a step is 12 ticks, so one
// clock pulse is 2 ticks and one SPP unit is 12 ticks. Every conversion in
// MidiClock.cpp is one of these two constants, so a reader can check the grid
// in one place instead of trusting a magic 24 somewhere on a timing path.
// ---------------------------------------------------------------------------
constexpr int MidiClockPulsesPerQuarter = 24;
constexpr int MidiClockPulsesPerBeat = 6;
constexpr int TicksPerMidiBeat = DefaultTicksPerBar / DefaultStepsPerBar;
constexpr int TicksPerMidiClockPulse = TicksPerMidiBeat / MidiClockPulsesPerBeat;

//! The clock-family messages this engine sends and understands, named once so
//! the command surface, the monitor and the tests agree on the vocabulary.
//! `None` is the empty monitor slot, not a MIDI message.
enum class MidiClockMessage
{
	None,
	Clock,        //!< 0xF8 - 24 per quarter note
	Start,        //!< 0xFA
	Continue,     //!< 0xFB
	Stop,         //!< 0xFC
	SongPosition, //!< 0xF2 - a position in MIDI beats, 14-bit
	TimeCode,     //!< 0xF1 - an MTC quarter-frame nibble
};

//! Wire name of \a message ("clock", "start", ...); empty for None.
LMMS_EXPORT QString midiClockMessageName(MidiClockMessage message);
//! The inverse of midiClockMessageName; None for anything unknown.
LMMS_EXPORT MidiClockMessage midiClockMessageFromName(const QString& name);
//! The MidiEventTypes byte of \a message (MidiSync for Clock, ...).
LMMS_EXPORT MidiEventTypes midiClockEventType(MidiClockMessage message);
/*! The clock-family message a raw MIDI byte names, or None for a system byte
 *  outside the family (0xF9 tick, 0xFE active sensing, 0xFF reset). The parser
 *  reads bytes, the rest of the engine reads messages, and this is the one
 *  conversion between them - so a byte no one consumes cannot be mistaken for
 *  one that is. */
LMMS_EXPORT MidiClockMessage midiClockMessageOfByte(quint8 status);

/*! The timing core of a MIDI clock SLAVE: it turns a stream of timestamped
 *  clock pulses into a measured tempo, a lock state and a drift measurement.
 *
 * Deliberately a plain value type with no Qt objects, no I/O and no allocation,
 * so it is driven deterministically by a test with synthetic timestamps and by
 * the MIDI input thread with real ones (`MidiClock::nowNs()`).
 *
 * The measurement, stated rather than implied: the tempo is measured over a
 * WINDOW of one quarter note (24 pulses) whose ends are two pulse timestamps,
 * so it is an average rate, not an instantaneous one - a slave that reported
 * the last interval would report the jitter of the MIDI client's reader thread
 * as a tempo. The window slides by a whole window, and `driftMs()` reports how
 * far the LAST interval strayed from the window's mean; the lock drops when
 * that stray leaves the drift bound, or when a pulse stops arriving.
 *
 * The BOUND this implies (and that docs/KNOWN-LIMITATIONS.md states): pulse
 * timestamps are taken when the MIDI client's reader thread observes the byte,
 * not when the byte arrived, so a jittering timestamp costs a tempo error of at
 * most tempo * jitter / window. With the tree's ALSA Raw reader - which polls
 * after a 5 ms sleep (src/core/midi/MidiAlsaRaw.cpp) - that is <= ~1.2 BPM at
 * 120 BPM over one quarter-note window. pulseJitterBoundMs() is that 5 ms, and
 * tempoErrorBoundBpm() computes the number instead of leaving it implied.
 */
class LMMS_EXPORT MidiClockTracker
{
public:
	//! Pulses averaged before a tempo is reported: one quarter note.
	static constexpr int WindowPulses = MidiClockPulsesPerQuarter;
	//! Pulse-timestamp jitter of the tree's MIDI input readers, in ms.
	static constexpr double PulseJitterBoundMs = 5.0;
	//! Default drift bound, in ms: how far one interval may stray from the
	//! window's mean and still count as locked.
	static constexpr double DefaultDriftBoundMs = 10.0;
	//! The largest drift bound the surface accepts. Beyond it the bound stops
	//! describing a clock.
	static constexpr double MaxDriftBoundMs = 100.0;
	//! A lock is dropped when no pulse has arrived for this long, in ms.
	static constexpr quint64 LockTimeoutMs = 500;

	void reset() noexcept;

	//! One clock pulse (0xF8) observed at \a timestampNs on a monotonic clock.
	void pulse(quint64 timestampNs) noexcept;
	//! Any other clock-family message, with its payload (SPP beats / an F1 data
	//! byte, whose low nibble is the quarter-frame value and whose bits 4-6 name
	//! the frame part; ignored for the one-byte messages).
	void received(MidiClockMessage message, quint32 value, quint64 timestampNs) noexcept;
	//! Age the tracker against \a timestampNs; the audio period calls this so a
	//! clock that simply STOPS arriving loses its lock.
	void update(quint64 timestampNs) noexcept;

	bool locked() const noexcept { return m_locked.load(); }
	//! The measured tempo in BPM; 0.0 when not locked.
	double tempoBpm() const noexcept;
	//! Signed deviation of the last interval from the window's mean, in ms.
	double driftMs() const noexcept;
	//! The tempo error the pulse jitter can produce over the live window, in
	//! BPM. 0.0 when fewer than two pulses have been seen.
	double tempoErrorBoundBpm() const noexcept;
	//! The measurement window in ms (the span between the window's end pulses).
	double windowMs() const noexcept;

	double driftBoundMs() const noexcept { return m_driftBoundMs.load(); }
	void setDriftBoundMs(double ms) noexcept;

	int pulseCount() const noexcept { return m_pulseCount.load(); }
	quint64 lastPulseNs() const noexcept { return m_lastPulseNs.load(); }
	quint64 pulseIntervalNs() const noexcept { return m_intervalNs.load(); }
	quint32 messageCount(MidiClockMessage message) const noexcept;
	//! The last Song Position Pointer received, in MIDI beats; -1 when none.
	int lastSongPosition() const noexcept { return m_songPosition.load(); }
	//! The last MTC quarter-frame nibble received; -1 when none.
	int lastTimeCode() const noexcept { return m_timeCode.load(); }

private:
#ifdef LMMS_TESTING
	// The counter seam: MidiClockSourceTest writes m_messageCounts directly, because no
	// public path can take a session counter above INT32_MAX in a test.
	friend class ::MidiClockSourceTest;
#endif
	void unlock() noexcept;
	void accumulate(quint64 timestampNs) noexcept;
	void measure(quint64 timestampNs) noexcept;

	/*! Every mutable field is atomic on purpose. The pulses arrive on the MIDI
	 *  client's reader thread while the control thread reads the state and may
	 *  reset it, and this project has already paid once for a MIDI-path race
	 *  (post-alpha/midi-race). The compound update is still a SEQUENCE of
	 *  atomic stores, so a reader can see the window's end pulse before its
	 *  mean: the reported numbers are each self-consistent, the set is
	 *  eventually consistent, and nothing here is used to make a timing
	 *  decision (the tempo the follower writes comes from the same sequence). */
	std::atomic<quint64> m_windowStartNs{0};
	std::atomic<quint64> m_lastPulseNs{0};
	std::atomic<quint64> m_intervalNs{0};
	std::atomic<double> m_meanIntervalNs{0.0};
	std::atomic<double> m_windowSpanMs{0.0};
	std::atomic<int> m_pulseCount{0};
	std::atomic<int> m_windowPulses{0};
	std::atomic<bool> m_locked{false};
	std::atomic<int> m_songPosition{-1};
	std::atomic<int> m_timeCode{-1};
	std::atomic<double> m_driftBoundMs{DefaultDriftBoundMs};
	std::array<std::atomic<quint32>, 7> m_messageCounts{};
};

/*! The DAW's MIDI clock: ONE object that is both the master generator and the
 *  slave follower, because both answer the same question ("what is this
 *  engine's clock doing") and a caller must be able to read it without asking
 *  two objects that can disagree.
 *
 * Deliberately NOT a QObject: it is reached from three threads (the audio
 * thread through Song::processNextBuffer, the MIDI client's reader thread
 * through the raw parser, and the control thread through `clock.*`), and the
 * first of those can be the first to touch it. A plain object with atomic state
 * has no thread affinity to get wrong; the one piece that DOES need an event
 * loop - the follower's tempo poll - is a QTimer this object creates on the
 * control thread, in startFollowTimer().
 *
 * MASTER (sending). `processAudioPeriod()` is called once per audio period from
 * Song::processNextBuffer() - BEFORE that function's transport gate, because
 * STOP is an edge and a stopped transport is exactly when it has to be sent.
 * It accumulates the ticks the period advanced and emits one 0xF8 per
 * TicksPerMidiClockPulse crossed, and it detects the transport's own edges:
 *   rising edge   -> a Song Position Pointer for the current position (when it
 *                    is not zero) then CONTINUE (or START from tick 0)
 *   a position jump while running -> a Song Position Pointer
 *   falling edge  -> STOP
 * Every message is handed to the engine's own MIDI output path - the client at
 * Engine::audioEngine()->midiClient(), through a MidiPort this object owns and
 * subscribes exactly like an instrument track's - and is recorded in a bounded,
 * lock-free monitor so the emission is observable. There is no second output
 * path in this tree and none is invented here; where the client is the dummy
 * one (a headless build with no MIDI backend) the messages are produced, handed
 * over and recorded, and the dummy client discards them. That is the bound.
 *
 * SLAVE (following). `handleInputMessage()` is called from the MIDI input
 * thread by the raw parser's system-realtime and system-common branches, which
 * until now discarded every one of these bytes. The tracker measures the tempo;
 * `applyMeasuredTempo()` is the single place the measured tempo reaches the
 * SONG, and it runs on the control thread (and, in the test, directly) because
 * a tempo write is project state, not a per-block timing scalar. With no clock
 * arriving the tracker never locks, nothing is written and the transport does
 * not move - the engine half of the `clock.slave_set` contract.
 *
 * WHICH CLOCK (Q050-026). `handleInputMessage()` takes the SOURCE the message
 * arrived on, and a follower with a source chosen follows that source alone:
 * a pulse from any other port is counted as ignored and never reaches the
 * tracker, so a device the user did not pick cannot move this session's tempo.
 * Before this, the source was stored and never read and every client delivered
 * clock bytes without identity, so any connected device could drive the
 * follower. An EMPTY source keeps the older behaviour - follow a clock from
 * wherever it arrives - and a client that cannot name its input (a raw client
 * has exactly one device) delivers an empty source, which matches an empty
 * configuration and nothing else. Changing the source forgets the measurement,
 * for the reason setSlaveEnabled(false) does: a tempo measured from the device
 * the user just moved off must not still be written.
 */
class LMMS_EXPORT MidiClock
{
public:
	//! How many emitted messages the monitor keeps.
	static constexpr int MonitorCapacity = 32;
	//! The capture handoff ring (a power of two), the slot a clock pulse leaves free for the open span's STOP, and the
	//! most pulses a stop may queue to catch up the period it falls in (Q050-277). A span is admitted only when START
	//! and its STOP both fit; from then on the ring always keeps ReservedSlots free for that STOP.
	static constexpr quint32 RingCapacity = 512;
	static constexpr quint32 ReservedSlots = 1;
	static constexpr quint32 MaxTopUpPulses = 64;
	//! The tempo dead band of the follower, in BPM: a measured tempo within this
	//! of the song's own is not written. A follower that chased every last digit
	//! would rewrite the project's tempo on every window.
	static constexpr double FollowDeadbandBpm = 0.5;
	/*! How many QChar units a clock-source name may hold (Q050-026). The name is
	 *  stored whole, in a fixed buffer the MIDI reader thread can compare against
	 *  without allocating, so a longer one is REFUSED rather than truncated: a
	 *  source that silently became a different name would follow nothing while
	 *  reporting that it was following something. ALSA's own "<client>:<port>
	 *  <client name>:<port name>" form is two orders of magnitude shorter.
	 */
	static constexpr int SourceNameCapacity = 96;
	//! How many times a reader re-reads the source name while a reconfiguration
	//! is in flight before it gives up and drops that one message.
	static constexpr int SourceReadAttempts = 4;

	static MidiClock* instance();

	//! The monotonic nanosecond clock EVERY timestamp in this class comes from.
	static quint64 nowNs() noexcept;

	/*! The MIDI-beat position (the payload of a Song Position Pointer) for a tick
	 *  position: a MIDI beat is six clock pulses, i.e. a sixteenth note, which is
	 *  TicksPerMidiBeat of this engine's ticks, and the wire form is 14-bit. It is
	 *  a public conversion because it is the one place the grid can be checked
	 *  without a MIDI device on the other end. */
	static quint32 songPositionOf(qint64 ticks) noexcept;
	/*! ONE PERIOD OF THE GENERATOR, as a pure function: given the tick carry the
	 *  previous period left and the ticks this period advances, how many clock
	 *  pulses it emits and what carry it leaves. The audio thread's emitPulses()
	 *  is this function plus the send, so the arithmetic - the one part of the
	 *  emission a test can hold to account without racing the audio device's own
	 *  period - has exactly one implementation. */
	static int pulsesForPeriod(double carryTicks, double advancedTicks,
		double* carryAfter) noexcept;

	// ---------------------------------------------------------------- master
	bool masterEnabled() const noexcept { return m_masterEnabled.load(); }
	/*! Enable or disable the master and name the writable client port it
	 *  subscribes to (empty keeps the current subscription). Answers false and
	 *  fills \a error when the engine has no MIDI client to send through, which
	 *  is a real refusal an agent must see rather than a silent no-op. */
	bool setMasterEnabled(bool enabled, const QString& port, QString* error);
	QString masterPort() const;
	//! Whether this object's own output port is currently SUBSCRIBED to the
	//! client port named \a port. The subscription map is what a switched
	//! destination has to keep honest: naming a new one is not enough, the old
	//! one has to stop receiving. Control thread, diagnostic only.
	bool masterSubscribedTo(const QString& port) const;
	/*! The exact inverse of setMasterEnabled for a recorded undo step: when the
	 *  before-state named no port, unsubscribe the one the call subscribed, so
	 *  control.undo restores the SUBSCRIPTION and not only the flag. */
	void restoreMaster(bool enabled, const QString& port);
	/*! True when the clock's client has an output DEVICE and its output port exists and is subscribed to a client
	 *  port - or, on a raw client that has a device, is simply enabled. FALSE on a client with no device at all (the
	 *  dummy, `MidiClient::hasOutputDevice()` false): there no byte can leave the machine whatever the port says, and
	 *  a subscribed name does not change that (cluster new-p10-241). */
	bool masterPortReady() const;
	/*! Why \a port cannot be this clock's master destination, empty when it can be one. A client that NAMES
	 *  its output destinations (every sequencer client: `midi.device_list`'s `outputs`) must offer it,
	 *  because a name it does not offer is a name nothing subscribes to - the master would then report
	 *  success while sending nowhere. A client that names no destinations - the raw device clients (ALSA Raw-MIDI,
	 *  JACK, OSS, sndio) and the dummy, which has no device - accepts any name: it is configuration memory a recorded
	 *  undo step replays, and whether output is possible at all is a separate question that masterPortReady() answers.
	 *  Control thread. */
	QString masterPortProblem(const QString& port) const;
	//! 1000 * framesPerPeriod / sampleRate: the largest delay between the tick
	//! a pulse belongs to and the pulse. The master's ONLY timing granularity,
	//! and the number the bound in KNOWN-LIMITATIONS quotes.
	double periodMs() const;

	// ------------------------------------------------- capture span (Q050-277)
	/*! What one clock-synced capture has told the external device so far. The span is the capture's own:
	 *  START goes out when the capture starts, STOP at its end, and exactly (length / TicksPerMidiClockPulse)
	 *  pulses in between when the length is known up front. */
	struct CaptureReport
	{
		bool active = false;       //!< START sent, STOP not yet
		qint64 startTick = -1;     //!< the tick START carried (-1: no span yet)
		qint64 stopTick = -1;      //!< the tick STOP carried (-1: not stopped)
		qint64 lengthTicks = 0;    //!< the length asked for (0: until the cell stops)
		quint32 pulses = 0;        //!< clock pulses sent inside the span
		quint32 starts = 0;        //!< spans started since the process began
		quint32 stops = 0;         //!< spans stopped since the process began
		quint32 refused = 0;       //!< captures refused a span (no room for START and STOP) since the process began
	};
	/*! A capture is armed and will start soon: starts the sender thread if it is not running (control thread; the
	 *  thread that delivers the span's messages to the MIDI client - the audio thread never does, see captureStarted). */
	void captureArm();
	/*! The capture began on tick @a startTick and will run @a lengthTicks (0: until captureStopped). With the master
	 *  on, queues START now and opens a span; with it off nothing is sent. ADMISSION: the span opens only when the ring
	 *  has room for START and its STOP (earlier output still undelivered may fill it); otherwise it is refused BEFORE
	 *  START - nothing is queued, the device is never started, CaptureReport::refused counts it and the take records
	 *  unclocked. So every START queued has its STOP's slot held for it. While a span is open the clock pulses on its
	 *  own time (the song's transport may be stopped) and ignores the transport's edges. AUDIO THREAD: it only fills a
	 *  fixed lock-free ring (RingCapacity records, no allocation, no I/O, no logging, no wait); the sender thread
	 *  hands the records to the MIDI client in order, within about a millisecond. */
	void captureStarted(qint64 startTick, qint64 lengthTicks) noexcept;
	/*! The capture ended on tick @a stopTick: queues the pulses the periods have not yet (at most MaxTopUpPulses - a
	 *  bounded catch-up for the period the stop falls in; never a backlog that scales with the capture's length), then
	 *  STOP, and closes the span. The transport's own state is picked up again once the ring has drained. Audio thread. */
	void captureStopped(qint64 stopTick) noexcept;
	/*! The span ends where it is: STOP at the last pulse's tick and no catch-up. Called when the master is turned off
	 *  mid-capture (from processAudioPeriod, so the take goes on and the device is stopped) and by a cancel, which holds
	 *  the engine so no period renders. Also forgets an armed capture that never started. */
	void captureAbort() noexcept;
	//! Records queued for the MIDI client and not yet delivered (control thread / tests wait for 0 before reading counters).
	bool captureOutputPending() const noexcept { return m_outHead.load() != m_outTail.load(); }
	//! A capture is armed (captureArm) and its span has not opened or been forgotten yet: the sender keeps polling.
	bool captureAwaiting() const noexcept { return m_captureAwaiting.load(); }
	//! Records the ring had no room for: pulses only (a pulse leaves ReservedSlots free for the open span's STOP; a span
	//! with no room for both START and STOP is refused whole, see captureStarted).
	quint32 captureOutputDropped() const noexcept { return m_outDropped.load(); }
	//! Test seam: while held the sender delivers nothing, so a test can see what the audio thread queued and that it delivered none itself.
	void holdCaptureOutput(bool hold) noexcept { m_outHold.store(hold); }
	/*! The engine's MIDI client @a client is about to be destroyed (AudioEngine, before `delete`; control thread). Waits
	 *  for a send the capture sender has in flight, then forgets the client (the sender and the transport clock send to
	 *  nobody from here on) and RETIRES the capture output it has not delivered - those messages were for a client that
	 *  is going away - counting them (captureOutputRetired). After it returns nothing in this object calls @a client.
	 *  A different @a client than the one held is ignored. Never call it from the audio thread (it takes a lock). */
	void detachClient(MidiClient* client) noexcept;
	//! Capture records retired undelivered by detachClient().
	quint32 captureOutputRetired() const noexcept { return m_outRetired.load(); }
	//! Test seam: the client the clock sends through, swapped (returns the previous one) so a test can watch which thread
	//! hands it what. The output port is kept. Not for production use.
	MidiClient* swapClientForTesting(MidiClient* client) noexcept { return m_client.exchange(client); }
	CaptureReport captureReport() const noexcept;

	// ----------------------------------------------------------------- slave
	bool slaveEnabled() const noexcept { return m_slaveEnabled.load(); }
	void setSlaveEnabled(bool enabled) noexcept;
	bool slaveFollowTempo() const noexcept { return m_slaveFollowTempo.load(); }
	void setSlaveFollowTempo(bool follow) noexcept;
	/*! The port the follower follows, in the same vocabulary `midi.device_list`
	 *  lists as `readable` (Q050-026). Empty means "no port chosen", and that is
	 *  what the follower follows in: a clock from wherever it arrives, which is
	 *  what this release did before the source became load-bearing. */
	QString slaveSourcePort() const;
	/*! Choose the port to follow, or clear the choice with an empty name. Choosing
	 *  a DIFFERENT source forgets the measurement - a tempo measured from the
	 *  device just moved off must not still be written - and re-naming the current
	 *  source is not a change and must not drop the lock. Answers false and fills
	 *  \a error for a name SourceNameCapacity cannot hold; the reason is the same
	 *  string sourcePortProblem() gives, so `clock.slave_set` refuses the same
	 *  names for the same reason without duplicating either. Control thread. */
	bool setSlaveSourcePort(const QString& port, QString* error);
	//! Why \a port cannot be this follower's source (empty when it can be one).
	static QString sourcePortProblem(const QString& port);
	//! Clock-family messages dropped because they arrived on a port other than
	//! the configured one (Q050-026). Monotonic for the session; 0 whenever no
	//! source is configured, because nothing is dropped then.
	quint32 slaveIgnoredCount() const noexcept;
	double slaveDriftBoundMs() const noexcept { return m_tracker.driftBoundMs(); }
	void setSlaveDriftBoundMs(double ms) noexcept;

	const MidiClockTracker& tracker() const noexcept { return m_tracker; }

	// ------------------------------------------------------------ the engine
	//! The audio-thread entry point (Song::processNextBuffer). Allocation- and
	//! lock-free in this object; the emission it triggers goes through the MIDI
	//! client's own output path, which the render path already uses for a
	//! track's MIDI output (NotePlayHandle -> MidiPort -> MidiClient) and which
	//! the ALSA-sequencer client serves under its own mutex.
	void processAudioPeriod(int frames, bool transportRunning, qint64 playPosTicks,
		quint64 timestampNs) noexcept;
	/*! The MIDI input entry point (MidiClientRaw::parseData, MidiAlsaSeq::run).
	 *  \a sourcePort is the port the message arrived on, in `midi.device_list`'s
	 *  `readable` vocabulary, and an EMPTY name for a client that has one input
	 *  and cannot name it (Q050-026). The name is deliberate and not defaulted:
	 *  a dispatch site that cannot say where its bytes came from must pass an
	 *  empty name and be answerable for it, rather than inherit a source
	 *  silently. A message from another source is counted as ignored and does
	 *  not reach the tracker. Reader thread; allocates nothing, locks nothing. */
	void handleInputMessage(MidiClockMessage message, quint32 value,
		quint64 timestampNs, const QString& sourcePort) noexcept;

	//! Write the measured tempo to the Song when the follower is enabled, the
	//! slave is locked and the measurement has left the dead band. Returns the
	//! BPM written, 0 when nothing was written. Control thread only.
	int applyMeasuredTempo();

	// ------------------------------------------------------------- observab.
	//! The whole live state of this object as one result - what `clock.get_state`
	//! answers, and what the unit test reads back.
	QJsonObject stateJson() const;
	//! Milliseconds since the last clock pulse arrived; -1 when none ever has.
	qint64 lastPulseAgeMs() const;

	quint32 emittedCount(MidiClockMessage message) const noexcept;
	quint32 emittedTotal() const noexcept { return m_emittedTotal.load(); }
	//! The \a indexFromLatest-th most recently emitted message (0 = the latest);
	//! None once the request runs past the recorded history.
	MidiClockMessage emittedAt(int indexFromLatest) const noexcept;
	//! The play position, in ticks, the \a indexFromLatest-th emission carried.
	qint64 emittedTickAt(int indexFromLatest) const noexcept;

	//! The poll the follower writes the measured tempo from. Created on the
	//! thread that calls it - the control thread - and created once.
	void startFollowTimer();
	void stopFollowTimer();

private:
#ifdef LMMS_TESTING
	// The counter seam: MidiClockSourceTest writes the session counters directly, because
	// no public path can take one above INT32_MAX in a test.
	friend class ::MidiClockSourceTest;
#endif
	explicit MidiClock();
	~MidiClock();

	//! Hand \a message to the MIDI client and record it. Audio thread. Named
	//! emitMessage and NOT emit, which Qt defines as a macro (grep the build's
	//! qglobal.h: `#define emit`) - calling it emit makes the declaration read
	//! `void (MidiClockMessage message, ...)` and the class body fail to parse.
	void emitMessage(MidiClockMessage message, qint64 positionTicks, quint32 payload = 0) noexcept;
	//! Create this object's own MidiPort, or return the existing one. Control
	//! thread: the constructor registers a port on the client, the same call an
	//! instrument track makes from the GUI thread when a track is added.
	MidiPort* outputPort();
	void record(MidiClockMessage message, qint64 positionTicks) noexcept;
	void trackTransport(bool transportRunning, qint64 playPosTicks, qint64 expectedAdvance) noexcept;
	//! The transport's own edges: STOP on the fall, and a Song Position Pointer
	//! (only off the top) plus CONTINUE or a START on the rise.
	void transportEdge(bool running, qint64 playPosTicks) noexcept;
	void emitPulses(int frames) noexcept;
	//! One period of an open capture span: pulses for the frames it renders, never past the span's count. Audio thread; queues only.
	void emitCapturePulses(int frames) noexcept;
	//! Pulses the span owes for @a ticks (whole pulses).
	static quint32 pulsesOfTicks(qint64 ticks) noexcept { return ticks <= 0 ? 0u : static_cast<quint32>(ticks / TicksPerMidiClockPulse); }
	//! Free slots in the capture ring (producer side).
	quint32 ringFree() const noexcept;
	//! Queues one record for the sender thread; false (and counted) when it would leave fewer than @a keepFree slots.
	bool queueOut(MidiClockMessage message, qint64 tick, quint32 keepFree) noexcept;
	//! The sender's delivery of one record: through MidiClient::sendFromNonAudioThread, never processOutEvent (whose
	//! queue the audio thread produces into). False: the client refused it for now; the sender retries it in order.
	bool deliverOffAudio(MidiClockMessage message, qint64 tick) noexcept;
	void queueCapturePulse() noexcept;
	void senderMain();
	void deliverQueued() noexcept;
	bool senderBusy() const noexcept;
	//! Sends STOP at @a stopTick and closes the span.
	void closeCapture(qint64 stopTick) noexcept;

	MidiClient* client() const;

	/*! Whether an incoming message from \a source may drive the follower
	 *  (Q050-026): with no source configured, any source may; with one, only an
	 *  exact match. The comparison runs on the MIDI reader thread against the
	 *  published buffer below, so it allocates nothing, locks nothing and waits
	 *  for nothing. */
	bool acceptsSource(const QString& source) const noexcept;
	//! Copy \a port into that buffer and publish it to the reader thread.
	void publishSource(const QString& port) noexcept;

	std::atomic<bool> m_masterEnabled{false};
	std::atomic<bool> m_slaveEnabled{false};
	std::atomic<bool> m_slaveFollowTempo{false};
	mutable std::atomic<MidiClient*> m_client{nullptr};
	std::atomic<MidiPort*> m_outputPort{nullptr};
	std::atomic<MidiEventProcessor*> m_processor{nullptr};
	std::atomic<double> m_tickRemainder{0.0};
	std::atomic<qint64> m_lastPlayPosTicks{0};
	std::atomic<bool> m_transportWasRunning{false};
	std::atomic<bool> m_positionKnown{false};
	// The capture span (Q050-277): written by the audio thread (and captureAbort with the engine held), read as a diagnostic.
	std::atomic<bool> m_captureActive{false};
	std::atomic<bool> m_captureAwaiting{false};  //!< armed, span not opened yet: keeps the sender polling
	//! The bounded handoff from the audio thread to the sender thread: a single-producer / single-consumer ring of
	//! plain records (head written by the producer, tail by the consumer, release/acquire between them).
	struct OutRecord
	{
		quint32 message = 0;
		qint64 tick = 0;
	};
	std::array<OutRecord, RingCapacity> m_outRing;
	std::atomic<quint32> m_outHead{0};
	std::atomic<quint32> m_outTail{0};
	std::atomic<quint32> m_outDropped{0};
	std::atomic<bool> m_outHold{false};
	std::atomic<quint32> m_outRetired{0};
	//! Set by detachClient() before it waits for m_deliverMutex: the sender stops after the send in flight.
	std::atomic<bool> m_detaching{false};
	//! Held by the sender around each delivery and by detachClient(): the ring's consumer side is one holder at a time,
	//! and a client is never forgotten (then freed) while a send to it is in flight. Never taken by the audio thread.
	std::mutex m_deliverMutex;
	std::thread m_sender;
	std::mutex m_senderMutex;
	std::condition_variable m_senderWake;
	std::atomic<qint64> m_captureStart{-1};
	std::atomic<qint64> m_captureStop{-1};
	std::atomic<qint64> m_captureLength{0};
	std::atomic<quint32> m_capturePulses{0};
	std::atomic<quint32> m_captureStarts{0};
	std::atomic<quint32> m_captureStops{0};
	std::atomic<quint32> m_captureRefused{0};
	std::atomic<quint32> m_emittedTotal{0};
	std::atomic<quint32> m_monitorWrite{0};
	std::array<std::atomic<quint32>, 7> m_emittedCounts{};
	//! The bounded emission monitor: a fixed ring of (message, tick) slots,
	//! written by the audio thread and read as a diagnostic. Best-effort by
	//! construction - a reader that races a writer may see one slot mid-update,
	//! which is why the COUNTERS, not the ring, are what a test asserts when it
	//! wants a number and the ring is what it asserts when it wants an ORDER.
	struct MonitorSlot
	{
		std::atomic<quint32> message{0};
		std::atomic<qint64> ticks{0};
	};
	std::array<MonitorSlot, MonitorCapacity> m_monitor;
	MidiClockTracker m_tracker;
	QTimer* m_followTimer = nullptr;
	QString m_masterPort;
	//! The configured source, on the CONTROL thread (stateJson reads it).
	QString m_slavePort;
	/*! The same name, published for the MIDI reader thread (Q050-026): UTF-16
	 *  code units the reader can compare a port name against without allocating a
	 *  QString on the way in from a device. Written only by publishSource()
	 *  (control thread) and read only by acceptsSource() (a MIDI reader thread).
	 *  Each unit is its OWN std::atomic, so the two threads never race on the
	 *  buffer. m_sourceVersion is the ODD-WHILE-WRITING sequence counter, and the
	 *  payload accesses around it are ordered by RELEASE/ACQUIRE FENCES
	 *  (std::atomic_thread_fence), which is what makes a reader's snapshot one
	 *  published name under the C++ memory model: a bare counter with a relaxed
	 *  payload does NOT guarantee that - a reader could pair an even version read
	 *  with a code unit from the following write. The fences close exactly that
	 *  gap; a reader whose two version reads still disagree drops the message.
	 *  m_sourceLength is the snapshot's length, also atomic. */
	std::array<std::atomic<quint16>, SourceNameCapacity> m_sourceChars{};
	std::atomic<int> m_sourceLength{0};
	std::atomic<quint32> m_sourceVersion{0};
	//! Clock-family messages the source filter dropped (Q050-026).
	std::atomic<quint32> m_ignoredTotal{0};
};

} // namespace lmms

#endif // LMMS_MIDI_CLOCK_H
