/*
 * PresetPreviewPlayHandle.cpp - implementation of class PresetPreviewPlayHandle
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

#include <QFileInfo>

#include "PresetPreviewPlayHandle.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "PluginFactory.h"
#include "ProjectJournal.h"
#include "TrackContainer.h"

#include <atomic>

namespace lmms
{

// invisible track-container which is needed as parent for preview-channels
class PreviewTrackContainer : public TrackContainer
{
public:
	PreviewTrackContainer() :
		m_previewInstrumentTrack( nullptr ),
		m_previewNote( nullptr ),
		m_dataMutex()
	{
		setJournalling( false );
		m_previewInstrumentTrack = dynamic_cast<InstrumentTrack *>( Track::create( Track::Type::Instrument, this ) );
		m_previewInstrumentTrack->setJournalling( false );
		m_previewInstrumentTrack->setPreviewMode( true );
	}

	~PreviewTrackContainer() override = default;

	QString nodeName() const override
	{
		return "previewtrackcontainer";
	}

	InstrumentTrack* previewInstrumentTrack()
	{
		return m_previewInstrumentTrack;
	}

	NotePlayHandle* previewNote()
	{
		return m_previewNote.load(std::memory_order_acquire);
	}

	void setPreviewNote( NotePlayHandle * _note )
	{
		m_previewNote.store(_note, std::memory_order_release);
	}

	bool testAndSetPreviewNote( NotePlayHandle * expectedVal, NotePlayHandle * newVal )
	{
		return m_previewNote.compare_exchange_strong(expectedVal, newVal);
	}

	/*! Drops the reference to @a note when it is the one held. The engine calls this
	 *  immediately before it destroys the note, so the container never names released
	 *  storage; one compare-and-swap, so the render path may call it (cluster
	 *  new-p9-367). The pointer is enough here: two live notes cannot share an address. */
	void forgetPreviewNote( NotePlayHandle * note ) noexcept
	{
		m_previewNote.compare_exchange_strong( note, nullptr );
	}

	/*! True when the container still holds @a note as the instance with @a generation.
	 *  A released note's storage is handed out for the next note, so a stale pointer can
	 *  equal a live one; the generation tells the two apart (cluster new-p9-367). Reads
	 *  the held note's generation only when the container names that note, which the
	 *  engine's forgetPreviewNote() call before every release keeps alive. */
	bool holdsPreviewNote( const NotePlayHandle * note, std::uint64_t generation ) const noexcept
	{
		const NotePlayHandle * const held = m_previewNote.load( std::memory_order_acquire );
		return held != nullptr && held == note && held->generation() == generation;
	}

	void lockData()
	{
		m_dataMutex.lock();
	}

	void unlockData()
	{
		m_dataMutex.unlock();
	}

	bool isPreviewing()
	{
		bool ret = !m_dataMutex.tryLock();
		if( ret == false )
		{
			m_dataMutex.unlock();
		}
		return ret;
	}


private:
	InstrumentTrack* m_previewInstrumentTrack;
	std::atomic<NotePlayHandle*> m_previewNote;
	QMutex m_dataMutex;

	friend class PresetPreviewPlayHandle;

} ;


PreviewTrackContainer * PresetPreviewPlayHandle::s_previewTC;



PresetPreviewPlayHandle::PresetPreviewPlayHandle( const QString & _preset_file, bool _load_by_plugin, DataFile *dataFile ) :
	PlayHandle( Type::PresetPreviewHandle ),
	m_previewNote(nullptr),
	m_previewNoteGeneration(0)
{
	setUsesBuffer( false );

	s_previewTC->lockData();

	Engine::audioEngine()->requestChangeInModel();
	s_previewTC->setPreviewNote( nullptr );
	s_previewTC->previewInstrumentTrack()->silenceAllNotes();
	Engine::audioEngine()->doneChangeInModel();

	const bool j = Engine::projectJournal()->isJournalling();
	Engine::projectJournal()->setJournalling( false );

	if( _load_by_plugin )
	{
		Instrument * i = s_previewTC->previewInstrumentTrack()->instrument();
		const QString ext = QFileInfo( _preset_file ).
							suffix().toLower();
		if( i == nullptr || !i->descriptor()->supportsFileType( ext ) )
		{
			const PluginFactory::PluginInfoAndKey& infoAndKey =
				getPluginFactory()->pluginSupportingExtension(ext);
			bool refused = false;
			i = s_previewTC->previewInstrumentTrack()->
				loadInstrument(infoAndKey.info.name(), &infoAndKey.key, false, &refused);
			if( refused ) { i = nullptr; }  // Q050-359: the kept instrument does not open this file
		}
		if( i != nullptr )
		{
			i->loadFile( _preset_file );
		}
	}
	else
	{
		bool dataFileCreated = false;
		if( dataFile == 0 )
		{
			dataFile = new DataFile( _preset_file );
			dataFileCreated = true;
		}

		s_previewTC->previewInstrumentTrack()->loadTrackSpecificSettings(
					dataFile->content().firstChild().toElement());

		if( dataFileCreated )
		{
			delete dataFile;
		}
	}
	dataFile = 0;
	// make sure, our preset-preview-track does not appear in any MIDI-
	// devices list, so just disable receiving/sending MIDI-events at all
	s_previewTC->previewInstrumentTrack()->
				midiPort()->setMode( MidiPort::Mode::Disabled );

	Engine::audioEngine()->requestChangeInModel();
	// create note-play-handle for it
	m_previewNote = NotePlayHandleManager::acquire(
			s_previewTC->previewInstrumentTrack(), 0,
			std::numeric_limits<f_cnt_t>::max() / 2,
				Note( 0, 0, DefaultKey, 100 ) );
	m_previewNoteGeneration = m_previewNote->generation();

	setAudioBusHandle(s_previewTC->previewInstrumentTrack()->audioBusHandle());

	s_previewTC->setPreviewNote( m_previewNote );

	Engine::audioEngine()->addPlayHandle( m_previewNote );

	Engine::audioEngine()->doneChangeInModel();
	s_previewTC->unlockData();
	Engine::projectJournal()->setJournalling( j );
}




PresetPreviewPlayHandle::~PresetPreviewPlayHandle()
{
	Engine::audioEngine()->requestChangeInModel();
	// Take back only the note this handle installed - a newer preset-preview-handle may own the
	// container by now - and only as the instance it installed, because the manager rebuilds the
	// next note in a released note's storage (cluster new-p9-367). The note the container names is
	// alive: AudioEngine::disposePlayHandle drops the reference before it destroys one.
	if (m_previewNote != nullptr
		&& s_previewTC->holdsPreviewNote(m_previewNote, m_previewNoteGeneration)
		&& s_previewTC->testAndSetPreviewNote(m_previewNote, nullptr))
	{
		m_previewNote->noteOff();
	}
	Engine::audioEngine()->doneChangeInModel();
}




void PresetPreviewPlayHandle::play( std::span<SampleFrame> buffer )
{
	// Do nothing; the preview instrument is played by m_previewNote, which
	// has been added to the audio engine
}




bool PresetPreviewPlayHandle::isFinished() const
{
	// The note belongs to the engine, not to this handle: AudioEngine::disposePlayHandle destroys
	// it and returns its storage to the pool (forgetPreviewNote() runs first). So a container that
	// no longer names this handle's note - or names another instance in the same storage - means
	// this preview is over, and only a container that does name it may be dereferenced (cluster
	// new-p9-367). This runs once per period on the render thread, where the note it reads cannot
	// be disposed of underneath it: disposal happens in the same stage loop.
	if (s_previewTC == nullptr
		|| !s_previewTC->holdsPreviewNote(m_previewNote, m_previewNoteGeneration))
	{
		return true;
	}
	return m_previewNote->isMuted();
}




bool PresetPreviewPlayHandle::isFromTrack( const Track * _track ) const
{
	return s_previewTC && s_previewTC->previewInstrumentTrack() == _track;
}




void PresetPreviewPlayHandle::init()
{
	if( !s_previewTC )
	{
		s_previewTC = new PreviewTrackContainer;
	}
}




void PresetPreviewPlayHandle::cleanup()
{
	delete s_previewTC;
	s_previewTC = nullptr;
}




const NotePlayHandle * PresetPreviewPlayHandle::previewNoteOfInstrumentTrack(
						const InstrumentTrack * _it )
{
	if( s_previewTC == nullptr )
	{
		return nullptr;
	}
	// Live storage: AudioEngine::disposePlayHandle drops this reference before it destroys the
	// note, so an arpeggio that asks on the render thread never gets a released note back.
	const NotePlayHandle * previewNote = s_previewTC->previewNote();
	if( previewNote != nullptr && previewNote->instrumentTrack() == _it )
	{
		return previewNote;
	}
	return nullptr;
}




void PresetPreviewPlayHandle::forgetPreviewNote( NotePlayHandle * _note ) noexcept
{
	if( s_previewTC != nullptr && _note != nullptr )
	{
		s_previewTC->forgetPreviewNote( _note );
	}
}




bool PresetPreviewPlayHandle::isPreviewing()
{
	if (s_previewTC) {
		return s_previewTC->isPreviewing();
	}
	return false;
}


} // namespace lmms
