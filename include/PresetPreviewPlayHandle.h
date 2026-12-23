/*
 * PresetPreviewPlayHandle.h - a PlayHandle specialization for playback of a short
 *                             preview of a preset or a file processed by a plugin
 *
 * Copyright (c) 2005-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#ifndef LMMS_PRESET_PREVIEW_PLAY_HANDLE_H
#define LMMS_PRESET_PREVIEW_PLAY_HANDLE_H

#include <cstdint>

#include "NotePlayHandle.h"

namespace lmms
{


class DataFile;
class InstrumentTrack;
class PreviewTrackContainer;

class LMMS_EXPORT PresetPreviewPlayHandle : public PlayHandle
{
public:
	PresetPreviewPlayHandle( const QString& presetFile, bool loadByPlugin = false, DataFile *dataFile = 0 );
	~PresetPreviewPlayHandle() override;

	inline bool affinityMatters() const override
	{
		return true;
	}

	void play( std::span<SampleFrame> buffer ) override;
	bool isFinished() const override;

	bool isFromTrack( const Track * _track ) const override;

	static void init();
	static void cleanup();
	/*! The preview note playing on @a instrumentTrack, or nullptr if it has none.
	 *  It allocates nothing, so the arpeggio can ask for it on the audio thread
	 *  (cluster new-p12-94); the ConstNotePlayHandleList it used to hand back cost a
	 *  heap allocation there. */
	static const NotePlayHandle* previewNoteOfInstrumentTrack( const InstrumentTrack* instrumentTrack );

	/*! Tells the preview container that @a note is being destroyed, so that it stops
	 *  naming it. AudioEngine::disposePlayHandle calls this immediately before it
	 *  releases a note to NotePlayHandleManager's pool - the one place a note is
	 *  destroyed - which is what keeps every reader of the container's note (this
	 *  class's isFinished(), previewNoteOfInstrumentTrack(), the destructor) on live
	 *  storage. One compare-and-swap: no allocation, no lock, no log, so the render
	 *  path may call it (cluster new-p9-367). */
	static void forgetPreviewNote( NotePlayHandle* note ) noexcept;

	static bool isPreviewing();


private:
	static PreviewTrackContainer* s_previewTC;

	//! The note this handle installed, and the generation it had. The manager rebuilds
	//! the next note in a released note's storage, so the address is not an identity: a
	//! stale pointer can equal the live note that replaced it (cluster new-p9-367).
	NotePlayHandle* m_previewNote;
	std::uint64_t m_previewNoteGeneration;

} ;


} // namespace lmms

#endif // LMMS_PRESET_PREVIEW_PLAY_HANDLE_H
