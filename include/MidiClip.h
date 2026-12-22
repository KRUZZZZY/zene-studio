/*
 * MidiClip.h - declaration of class MidiClip, which contains all information
 *              about a clip
 *
 * Copyright (c) 2004-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#ifndef LMMS_MIDI_CLIP_H
#define LMMS_MIDI_CLIP_H

#include <cstdint>
#include <vector>
#include "Clip.h"
#include "MidiClipControllers.h"
#include "Note.h"


namespace lmms
{


class InstrumentTrack;

namespace gui
{
class MidiClipView;
}


class LMMS_EXPORT MidiClip : public Clip
{
	Q_OBJECT
public:
	enum class Type
	{
		BeatClip,
		MelodyClip
	} ;

	MidiClip( InstrumentTrack* instrumentTrack );
	~MidiClip() override;

	void init();

	void updateLength() override;

	// note management
	Note * addNote( const Note & _new_note, const bool _quant_pos = true );

	NoteVector::const_iterator removeNote(NoteVector::const_iterator it);
	NoteVector::const_iterator removeNote(Note* note);

	Note * noteAtStep( int _step );

	void rearrangeAllNotes();
	void clearNotes();
	//! Notify views after an in-place note edit and mirror the resulting shared content.
	void notesChanged();

	inline const NoteVector & notes() const
	{
		return m_notes;
	}

	/*! A process-unique serial of this clip instance, never reused - unlike its address or its notes'
	 *  ids - so a play handle that outlives the clip can't be mistaken for a note of a clip later built
	 *  at the same address (new-p15-139). Starts at 1; 0 means "no clip". */
	std::uint64_t playbackSerial() const { return m_playbackSerial; }

	//! 0.5.0 L07 (ED-130): the clip's CC / pitch-bend / aftertouch lanes (MidiClipControllers.h).
	const MidiClipControllers& controllers() const { return m_controllers; }
	//! Replace one lane's points (none removes it), with the instrument track locked.
	void setControllerPoints(ControllerKind kind, int controller, std::vector<ControllerPoint> points);
	//! Sync every controller lane to \a controllers, with the instrument track locked. This is
	//! the write path the link mirror uses for a member; it does not itself mirror. A lane whose
	//! points did not change keeps its audio-thread send cache (MidiClipControllers::syncFrom);
	//! a changed or new lane starts with no sent value, so playback resends it.
	void replaceControllerLanes(const MidiClipControllers& controllers);

	Note * addStepNote( int step );
	void setStep( int step, bool enabled );

	//! Horizontally flip the positions of the given notes.
	void reverseNotes(const NoteVector& notes);

	// Split the list of notes on the given position
	void splitNotes(const NoteVector& notes, TimePos pos);

	// Split the list of notes along a line
	void splitNotesAlongLine(const NoteVector notes, TimePos pos1, int key1, TimePos pos2, int key2, bool deleteShortEnds);

	// clip-type stuff
	inline Type type() const
	{
		return m_clipType;
	}


	// next/previous track based on position in the containing track
	MidiClip * previousMidiClip() const;
	MidiClip * nextMidiClip() const;

	// settings-management
	void exportToXML(QDomDocument& doc, QDomElement& midiClipElement, bool onlySelectedNotes = false);
	void saveSettings( QDomDocument & _doc, QDomElement & _parent ) override;
	void loadSettings( const QDomElement & _this ) override;
	static const QString classNodeName() { return "midiclip"; }
	inline QString nodeName() const override
	{
		return classNodeName();
	}

	inline InstrumentTrack * instrumentTrack() const
	{
		return m_instrumentTrack;
	}

	bool empty();


	gui::ClipView * createView( gui::TrackView * _tv ) override;

	MidiClip* clone() override
	{
		return new MidiClip(*this);
	}


	using Model::dataChanged;

public slots:
	void addSteps();
	void cloneSteps();
	void removeSteps();
	void clear();

protected:
	MidiClip( const MidiClip& other );
	void updatePatternTrack();

protected slots:
	void changeTimeSignature();


private:
	TimePos beatClipLength() const;

	void setType( Type _new_clip_type );
	void checkType();

	void resizeToFirstTrack();

	InstrumentTrack * m_instrumentTrack;

	Type m_clipType;

	// data-stuff
	NoteVector m_notes;
	int m_steps;
	MidiClipControllers m_controllers;

	//! The next never-used playbackSerial() value (thread-safe, lock-free).
	static std::uint64_t nextPlaybackSerial();

	//! Fresh for every instance, the copy constructor's too (a default member initializer).
	const std::uint64_t m_playbackSerial = nextPlaybackSerial();

	MidiClip * adjacentMidiClipByOffset(int offset) const;

	friend class gui::MidiClipView;


signals:
	void destroyedMidiClip( lmms::MidiClip* );
} ;


} // namespace lmms

#endif // LMMS_MIDI_CLIP_H
