/*
 * MidiExport.h - support for Exporting MIDI-files
 *
 * Copyright (c) 2015 Mohamed Abdel Maksoud <mohamed at amaksoud.com>
 * Copyright (c) 2017 Hyunjin Song <tteu.ingog/at/gmail.com>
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

#ifndef _MIDI_EXPORT_H
#define _MIDI_EXPORT_H


#include "ExportFilter.h"
#include "MidiFile.hpp"
#include "Note.h"

class QDomNode;

namespace lmms { class InstrumentTrack; }

namespace lmms
{


using MTrack = MidiFile::MIDITrack;

struct MidiNote
{
	int time;
	uint8_t pitch;
	int duration;
	uint8_t volume;
	Note::Type type;

	inline bool operator<(const MidiNote &b) const
	{
		return this->time < b.time;
	}
} ;

using MidiNoteVector = std::vector<MidiNote>;
using MidiNoteIterator = std::vector<MidiNote>::iterator;

class MidiExport: public ExportFilter
{
// 	Q_OBJECT
public:
	MidiExport();
	~MidiExport() override = default;

	// Default Beat Length in ticks for step notes
	// TODO: The beat length actually varies per note, however the method that
	// calculates it (InstrumentTrack::beatLen) requires a NotePlayHandle to do
	// so. While we don't figure out a way to hold the beat length of each note
	// on its member variables, we will use a default value as a beat length that
	// will be used as an upper limit of the midi note length. This doesn't worsen
	// the current logic used for MidiExport because right now the beat length is
	// not even considered during the generation of the MIDI.
	static constexpr int DefaultBeatLength = 1500;

	gui::PluginView* instantiateView(QWidget *) override
	{
		return nullptr;
	}

	ExportOutcome tryExport(const TrackContainer::TrackList &tracks,
				const TrackContainer::TrackList &patternTracks,
				int tempo, int masterPitch, const QString &filename) override;
	
private:
	void writeMidiClip(MidiNoteVector &midiClip, const QDomNode& n,
				int base_pitch, double base_volume, int base_time);
	//! The note events of one clip in file ticks. False when a position has no file tick at all
	//! (see toFileTicks in MidiExport.cpp): the export is then refused, never written wrapped.
	bool writeMidiClipToTrack(MTrack &mtrack, MidiNoteVector &nv);
	void writePatternClip(MidiNoteVector &src, MidiNoteVector &dst,
				int len, int base, int start, int end);
	void processPatternNotes(MidiNoteVector &nv, int cutPos);

	//! Name, program change and channel of one instrument track (see docs/050-features/Q050-020.md).
	static void beginInstrumentTrack(MTrack &mtrack, InstrumentTrack *track);
	//! Track 0: the session's tempo map, written by the same code as interchange.smf_export.
	//! False when an event's tick has no file tick: the export is then refused, never wrapped.
	static bool writeConductor(MTrack &mtrack, int globalTempo);

	void error();


} ;


} // namespace lmms

#endif
