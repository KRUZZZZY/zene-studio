#ifndef MIDIFILE_HPP
#define MIDIFILE_HPP

/**
 * Name:        MidiFile.hpp
 * Purpose:     C++ re-write of the python module MidiFile.py
 * Author:      Mohamed Abdel Maksoud <mohamed at amaksoud.com>
 *-----------------------------------------------------------------------------
 * Name:        MidiFile.py
 * Purpose:     MIDI file manipulation utilities
 *
 * Author:      Mark Conway Wirt <emergentmusics) at (gmail . com>
 *
 * Created:     2008/04/17
 * Copyright:   (c) 2009 Mark Conway Wirt
 * License:     Please see License.txt for the terms under which this
 *              software is distributed.
 *-----------------------------------------------------------------------------
 */

#include <string.h>
#include <stdint.h>
#include <string>
#include <vector>
#include <set>
#include <algorithm>
#include <assert.h>
#include <array>

using std::string;
using std::vector;
using std::set;

namespace MidiFile
{

//! 480 ticks per quarter note: ten file ticks per LMMS tick (48 per quarter), so every LMMS tick
//! position is written exactly (the old 128 truncated 3 of every 8 positions).
const int TICKSPERBEAT = 480;

//! The largest chunk body an SMF chunk can record: the chunk length field is 32 bits.
const uint64_t SmfMaxChunkBody = 0xFFFFFFFFu;

//! The widest gap between two events of one track, in file ticks: a delta time is a
//! variable-length quantity of at most FOUR bytes, so 0x0FFFFFFF is all it can spell. A wider
//! gap has no encoding at all (a fifth byte is read as a status byte by every reader that obeys
//! the format), so a track carrying one is refused rather than written. The same limit the
//! conductor-track writer enforces: interchange::SmfMaxDeltaTicks.
const uint64_t SmfMaxDeltaTicks = 0x0FFFFFFF;

//! The widest absolute position one track may reach, in file ticks: the format's tick domain is
//! 32 bits, so a position past this wraps (a LMMS tick is scaled by ten into it, which is why a
//! position above 429,496,729 LMMS ticks is the first that cannot be recorded). Refused, never
//! written wrapped - the same rule as interchange::SmfMaxFileTicks.
const uint64_t SmfMaxFileTicks = 0xFFFFFFFFu;

//! Does \a denominator have an exact exponent in a time-signature meta event?
//!
//! The event states a metre as `nn dd`, where `dd = log2(denominator)`, so only a nonzero
//! power of two has an encoding. Counting right shifts for any other value writes a DIFFERENT
//! metre (3 as 2, 6 as 4, 0 as 1) that no reader can tell from the session's own. 128 is the
//! largest power of two the event's uint8_t denominator holds.
inline bool denominatorIsEncodable(int denominator)
{
	return denominator > 0 && denominator <= 128 && (denominator & (denominator - 1)) == 0;
}

// Every writer below APPENDS to a growable byte vector. Nothing is written into a fixed-size buffer,
// so a track is written whole up to the 32-bit SMF chunk length; a larger track is refused, never truncated.


inline int writeVarLength(uint32_t val, vector<uint8_t> &out)
{
	/*
	Accept an input, and append a MIDI-compatible variable length stream

	The MIDI format is a little strange, and makes use of so-called variable
	length quantities. These quantities are a stream of bytes. If the most
	significant bit is 1, then more bytes follow. If it is zero, then the
	byte in question is the last in the stream
	*/
	// A value past the four-byte VLQ limit has no encoding in the format: refuse it
	// before appending ANY byte, instead of emitting a fifth byte (which readers obeying
	// the format take for a status byte, garbling every event after it). Returns 0.
	if (val > SmfMaxDeltaTicks) { return 0; }
	uint8_t groups[4];
	int size = 0;
	groups[size++] = val & 0x7F;
	val = val >> 7;
	while (val > 0)
	{
		groups[size++] = (val & 0x7F) | 0x80;
		val = val >> 7;
	}
	// most significant group first
	for (int i = size - 1; i >= 0; i--)
	{
		out.push_back(groups[i]);
	}
	return size;
}

inline void writeBigEndian4(uint32_t val, vector<uint8_t> &out)
{
	out.push_back(uint8_t(val >> 24));
	out.push_back(uint8_t(val >> 16));
	out.push_back(uint8_t(val >> 8));
	out.push_back(uint8_t(val));
}

inline void writeBigEndian2(uint16_t val, vector<uint8_t> &out)
{
	out.push_back(uint8_t(val >> 8));
	out.push_back(uint8_t(val));
}


class MIDIHeader
{
	// Class to encapsulate the MIDI header structure.
	uint16_t numTracks;
	uint16_t ticksPerBeat;

	public:

	MIDIHeader(uint16_t nTracks, uint16_t ticksPB=TICKSPERBEAT): numTracks(nTracks), ticksPerBeat(ticksPB) {}

	inline bool writeToBuffer(vector<uint8_t> &out) const
	{
		// chunk ID
		out.push_back('M'); out.push_back('T'); out.push_back('h'); out.push_back('d');
		// chunk size (6 bytes always)
		writeBigEndian4(6, out);
		// format: 1 (multitrack)
		writeBigEndian2(1, out);
		writeBigEndian2(numTracks, out);
		writeBigEndian2(ticksPerBeat, out);
		return true;
	}

};


struct Event
{
	uint64_t time;
	uint32_t tempo;
	string trackName;
	enum {NOTE_ON, NOTE_OFF, TEMPO, TIME_SIG, PROG_CHANGE, TRACK_NAME} type;
	// TODO make a union to save up space
	uint8_t pitch;
	uint8_t programNumber;
	uint8_t duration;
	uint8_t volume;
	uint8_t channel;
	uint8_t numerator;
	uint8_t denominator;

	Event() {time=tempo=pitch=programNumber=duration=volume=channel=numerator=denominator=0; trackName="";}

	inline void writeToBuffer(vector<uint8_t> &out) const
	{
		switch (type)
		{
			case NOTE_ON:
			{
				writeVarLength(uint32_t(time), out);
				out.push_back(uint8_t(0x9 << 4 | channel));
				out.push_back(pitch);
				out.push_back(volume);
				break;
			}
			case NOTE_OFF:
			{
				writeVarLength(uint32_t(time), out);
				out.push_back(uint8_t(0x8 << 4 | channel));
				out.push_back(pitch);
				out.push_back(volume);
				break;
			}
			case TEMPO:
			{
				writeVarLength(uint32_t(time), out);
				out.push_back(0xFF);
				out.push_back(0x51);
				out.push_back(0x03);
				// microseconds per quarter note, ROUNDED: the same encoding as the interchange
				// writer (src/core/SmfInterchange.cpp), exact for every bpm 10..999.
				const auto usecs = uint32_t(60000000.0 / tempo + 0.5);
				out.push_back(uint8_t(usecs >> 16));
				out.push_back(uint8_t(usecs >> 8));
				out.push_back(uint8_t(usecs));
				break;
			}
			case TIME_SIG:
			{
				writeVarLength(uint32_t(time), out);
				out.push_back(0xFF);
				out.push_back(0x58);
				out.push_back(0x04);
				uint8_t power = 0;
				// dd = log2(denominator). addEvent() refuses a denominator with no exact
				// exponent (not a nonzero power of two), so this count never rounds.
				for (uint32_t d = denominator; d > 1; d >>= 1) { power++; }
				out.push_back(numerator);
				out.push_back(power);
				out.push_back(24); // MIDI clocks per metronome click
				out.push_back(8);  // 32nd notes per quarter note
				break;
			}
			case PROG_CHANGE:
			{
				writeVarLength(uint32_t(time), out);
				out.push_back(uint8_t(0xC << 4 | channel));
				out.push_back(programNumber);
				break;
			}
			case TRACK_NAME:
			{
				writeVarLength(uint32_t(time), out);
				out.push_back(0xFF);
				out.push_back(0x03);
				writeVarLength(uint32_t(trackName.size()), out);
				out.insert(out.end(), trackName.begin(), trackName.end());
				break;
			}
		}
	} // writeToBuffer


	// events are sorted by their time
	inline bool operator < (const Event& b) const {
		return this->time < b.time ||
			(this->time == b.time && this->type > b.type);
	}
};

class MIDITrack
{
	// A class that encapsulates a MIDI track
	// Nested class definitions.
	vector<Event> events;

	public:
	uint8_t channel;

	MIDITrack(): channel(0) {}

	inline void addEvent(const Event &e)
	{
		// A zero tempo is not a tempo: Event::writeToBuffer divides by it. Refused here, the one
		// place every event enters, so addTempo() and a direct addEvent() both keep it out.
		if (e.type == Event::TEMPO && e.tempo == 0) { return; }
		// A time signature's denominator is written as its base-2 exponent (meta FF 58 dd). A
		// denominator that is not a nonzero power of two has no exponent: counting right shifts
		// would state a DIFFERENT metre (3 as 2). Refused here, so neither addTimeSignature() nor
		// a direct addEvent() can put a metre the file cannot carry into it.
		if (e.type == Event::TIME_SIG && !denominatorIsEncodable(e.denominator)) { return; }
		Event E = e;
		events.push_back(E);
	}

	inline void addNote(uint8_t pitch, uint8_t volume, double time, double duration)
	{
		const uint32_t startTick = (uint32_t) (time * TICKSPERBEAT);
		const uint32_t endTick = (uint32_t) ((time + duration) * TICKSPERBEAT);
		// A note that ends where it starts (or before) has no sounding length. Equal-time
		// events sort note-offs before note-ons (for adjacent notes), so serializing it
		// would put its note-off before its note-on and leave it sounding: omit it.
		if (endTick <= startTick) { return; }

		Event event; event.channel = channel;
		event.volume = volume;

		event.type = Event::NOTE_ON; event.pitch = pitch; event.time = startTick;
		addEvent(event);

		event.type = Event::NOTE_OFF; event.pitch = pitch; event.time = endTick;
		addEvent(event);
	}

	//! A note at exact file ticks (480 per quarter note); no floating-point rounding. The ticks
	//! are 64-bit so the caller can hand over the position it computed: a position the format
	//! cannot record is refused by writeToBuffer(), never wrapped into another one.
	inline void addNoteTicks(uint8_t pitch, uint8_t volume, uint64_t startTick, uint64_t endTick)
	{
		// As in addNote(): an empty or reversed range is omitted, never note-off first.
		if (endTick <= startTick) { return; }

		Event event; event.channel = channel;
		event.volume = volume;
		event.type = Event::NOTE_ON; event.pitch = pitch; event.time = startTick;
		addEvent(event);
		event.type = Event::NOTE_OFF; event.time = endTick;
		addEvent(event);
	}

	inline void addTimeSignature(uint8_t numerator, uint8_t denominator, uint64_t time)
	{
		Event event;
		event.type = Event::TIME_SIG; event.time = time;
		event.numerator = numerator; event.denominator = denominator;
		addEvent(event);
	}

	inline void addName(const string &name, uint64_t time)
	{
		Event event; event.channel = channel;
		event.type = Event::TRACK_NAME; event.time=time; event.trackName = name;
		addEvent(event);
	}

	inline void addProgramChange(uint8_t prog, uint64_t time)
	{
		Event event; event.channel = channel;
		event.type = Event::PROG_CHANGE; event.time=time; event.programNumber = prog;
		addEvent(event);
	}

	inline void addTempo(uint32_t tempo, uint64_t time)
	{
		Event event;
		event.channel = channel;

		event.type = Event::TEMPO;
		event.time = time;
		event.tempo = tempo;

		addEvent(event);
	}

	//! Appends the events to out as delta-timed MIDI events, sorted by time (no end-of-track
	//! event). False - with nothing appended - when a position or a gap is outside what the
	//! format can record: an absolute tick past 0xFFFFFFFF, or a delta past 0x0FFFFFFF (the
	//! five-byte quantity the format has no encoding for). The walk is 64-bit throughout, so a
	//! position is never narrowed before it has been checked. Validation runs before any byte
	//! is appended, so a refused track leaves out exactly as it was.
	inline bool writeEventsToBuffer(vector<uint8_t> &out) const
	{
		vector<Event> _events = events;
		std::sort(_events.begin(), _events.end());
		uint64_t time_last = 0;
		for (const Event &e : _events)
		{
			if (e.time > SmfMaxFileTicks) { return false; }
			const uint64_t gap = e.time - time_last;
			if (gap > SmfMaxDeltaTicks) { return false; }
			if (e.type == Event::TRACK_NAME && e.trackName.size() > SmfMaxDeltaTicks) { return false; }
			time_last = e.time;
		}
		time_last = 0;
		for (const Event &e : _events)
		{
			Event delta = e;
			delta.time = e.time - time_last;
			time_last = e.time;
			delta.writeToBuffer(out);
		}
		return true;
	}

	//! Appends one complete MTrk chunk: the events, then the end-of-track meta event.
	//! Every event is written, however many there are; the chunk length is the real length.
	//! A body larger than maxBody (the 32-bit SMF limit in production) cannot be recorded, so
	//! nothing is appended and false is returned: a wrapped length would misparse for every reader.
	//! The same answer covers an event the format's tick domain cannot hold (see
	//! writeEventsToBuffer), so a caller never learns of a refused track from a written file.
	inline bool writeToBuffer(vector<uint8_t> &out, uint64_t maxBody = SmfMaxChunkBody) const
	{
		vector<uint8_t> body;
		if (!writeEventsToBuffer(body)) { return false; }
		// end of track
		body.push_back(0x00);
		body.push_back(0xFF);
		body.push_back(0x2F);
		body.push_back(0x00);
		if (uint64_t(body.size()) > maxBody) { return false; }

		// chunk ID
		out.push_back('M'); out.push_back('T'); out.push_back('r'); out.push_back('k');
		// chunk size
		writeBigEndian4(uint32_t(body.size()), out);
		out.insert(out.end(), body.begin(), body.end());
		return true;
	}
};

}; // namespace

#endif
