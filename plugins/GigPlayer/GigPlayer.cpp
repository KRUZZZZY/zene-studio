/*
 * GigPlayer.cpp - a GIG player using libgig (based on Sf2 player plugin)
 *
 * Copyright (c) 2008 Paul Giblock <drfaygo/at/gmail/dot/com>
 * Copyright (c) 2009-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
 *
 * A few lines of code taken from LinuxSampler (also GPLv2) where noted:
 * Copyright (C) 2003,2004 by Benno Senoner and Christian Schoenebeck
 * Copyright (C) 2005-2008 Christian Schoenebeck
 * Copyright (C) 2009-2010 Christian Schoenebeck and Grigor Iliev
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

#include "GigPlayer.h"

#include <algorithm>
#include <cstring>
#include <QDebug>
#include <QThread>
#include <QTimer>

#include "RealtimeScope.h"
#include <QLayout>
#include <QLabel>
#include <QDomDocument>
#include <QMessageBox>

#include "AudioEngine.h"
#include "ConfigManager.h"
#include "SampleFrame.h"
#include "endian_handling.h"
#include "Engine.h"
#include "FileDialog.h"
#include "InstrumentTrack.h"
#include "InstrumentPlayHandle.h"
#include "Knob.h"
#include "MixHelpers.h"
#include "NotePlayHandle.h"
#include "PathUtil.h"
#include "Sample.h"
#include "Song.h"

#include "PatchesDialog.h"
#include "LcdSpinBox.h"

#include "embed.h"
#include "plugin_export.h"

// libgig 4.6 deprecates the sequential instrument/region getters in favour of the indexed API;
// the plugin keeps using the iterators, whose behaviour is unchanged, so silence that one warning.
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif

namespace lmms
{

//! Where a forward loop reads its frames from; the test injects its own.
struct GigLoopSource
{
	void* context;
	long (*read)(void* context, void* destination, long frames);
	long (*position)(void* context);
	void (*seek)(void* context, long frame);
};

namespace
{

//! The hook that is called while a GIG file is opened, and its context.
std::atomic<GigInstrument::FileLoadHook> g_fileLoadHook { nullptr };
std::atomic<void*> g_fileLoadHookContext { nullptr };

//! The message a failed open reports: which file, and libgig's own reason when
//! it gives one. The name is the file's base name, like the soundfont player
//! reports a soundfont it could not load.
QString gigLoadFailureMessage( const QString & _file, const QString & _detail )
{
	QString message = GigInstrument::tr( "The GIG file %1 could not be loaded." )
		.arg( QFileInfo( _file ).baseName() );

	if( !_detail.isEmpty() )
	{
		message += QLatin1Char( ' ' ) + _detail;
	}

	return message;
}

} // namespace


extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT gigplayer_plugin_descriptor =
{
	LMMS_STRINGIFY( PLUGIN_NAME ),
	"GIG Player",
	QT_TRANSLATE_NOOP( "PluginBrowser", "Player for GIG files" ),
	"Garrett Wilson <g/at/floft/dot/net>",
	0x0100,
	Plugin::Type::Instrument,
	new PluginPixmapLoader( "logo" ),
	"gig",
	nullptr,
} ;



/*! \brief Mix one resampled block of a sample into the instrument's output buffer.
 *
 * \p out is the buffer of the whole instrument for this period: EVERY sample of
 * EVERY note is mixed into it, so this only ADDS to what is already there.
 *
 * A resampler that made no progress - it consumed no input and produced no
 * output - contributes nothing at all. The frames it does not fill are left
 * exactly as they are, because the other samples have already mixed their
 * audio into them.
 *
 * \returns the number of frames mixed into \p out.
 *
 * This is exported so that the regression test
 * (tests/src/plugins/PluginPortsMigrationTest.cpp) can drive the no-progress
 * path with an injected resampler result. The render path in
 * GigInstrument::playImpl() calls exactly this function.
 */
f_cnt_t PLUGIN_EXPORT gigplayerMixResampledBlock(
		SampleFrame* out, f_cnt_t outOffset, f_cnt_t outFrames,
		const SampleFrame* mix, f_cnt_t inputFramesUsed, f_cnt_t outputFramesGenerated)
{
	if (inputFramesUsed == 0 && outputFramesGenerated == 0)
	{
		// This sample has nothing to contribute to the rest of the block.
		// The output buffer is SHARED with the other samples and notes, so
		// the frames this sample does not fill are left alone: clearing
		// them would erase the audio they have already mixed in.
		return 0;
	}

	const auto framesToMix = std::min(outputFramesGenerated, outFrames - outOffset);
	for (f_cnt_t i = 0; i < framesToMix; ++i)
	{
		out[outOffset + i] += mix[i];
	}

	return framesToMix;
}

} // extern "C"

GigInstrument::GigInstrument(InstrumentTrack* _instrument_track)
	: Instrument(_instrument_track, &gigplayer_plugin_descriptor, nullptr, Flag::IsSingleStreamed | Flag::IsNotBendable)
	, m_filename("")
	, m_bankNum(0, 0, 999, this, tr("Bank"))
	, m_patchNum(0, 0, 127, this, tr("Patch"))
	, m_gain(1.0f, 0.0f, 5.0f, 0.01f, this, tr("Gain"))
	, m_RandomSeed(0)
	, m_currentKeyDimension(0)
{
	auto iph = new InstrumentPlayHandle(this, _instrument_track);
	Engine::audioEngine()->addPlayHandle( iph );

	// The pools are built here, before the audio thread can claim anything, so
	// that starting a note never allocates. They grow on this thread later,
	// driven by the timer, when the audio thread reports that they ran out.
	buildInitialPools();

	// The service runs on the thread the instrument lives on, never on the
	// audio thread: it appends segments, which allocates.
	connect( &m_poolGrowthTimer, &QTimer::timeout, this, &GigInstrument::servicePoolGrowth );
	m_poolGrowthTimer.start( 25 );

	updateSampleRate();

	connect( &m_bankNum, SIGNAL( dataChanged() ), this, SLOT( updatePatch() ) );
	connect( &m_patchNum, SIGNAL( dataChanged() ), this, SLOT( updatePatch() ) );
	connect( Engine::audioEngine(), SIGNAL( sampleRateChanged() ), this, SLOT( updateSampleRate() ) );
}




GigInstrument::~GigInstrument()
{
	m_poolGrowthTimer.stop();
	Engine::audioEngine()->removePlayHandlesOfTypes( instrumentTrack(),
				PlayHandle::Type::NotePlayHandle
				| PlayHandle::Type::InstrumentPlayHandle );
	freeInstance();

	// The published state and the retired ones are deleted here: the
	// instrument is gone, so no audio thread can be rendering with them any
	// more.
	delete m_fileState.exchange( nullptr, std::memory_order_acq_rel );
	for( auto * state : m_retiredStates )
	{
		delete state;
	}
	m_retiredStates.clear();

	// The pool segments are never moved while the instrument lives, so every
	// slot and voice that was handed out still points into them until here.
	for( std::uint32_t i = 0; i < m_noteSegmentCount.load( std::memory_order_relaxed ); ++i )
	{
		delete m_noteSegments[ i ].load( std::memory_order_relaxed );
	}
	for( std::uint32_t i = 0; i < m_voiceSegmentCount.load( std::memory_order_relaxed ); ++i )
	{
		delete m_voiceSegments[ i ].load( std::memory_order_relaxed );
	}
}




void GigInstrument::saveSettings( QDomDocument & _doc, QDomElement & _this )
{
	_this.setAttribute( "src", m_filename );
	m_patchNum.saveSettings( _doc, _this, "patch" );
	m_bankNum.saveSettings( _doc, _this, "bank" );

	m_gain.saveSettings( _doc, _this, "gain" );
}




void GigInstrument::loadSettings( const QDomElement & _this )
{
	openFile( _this.attribute( "src" ), false );
	m_patchNum.loadSettings( _this, "patch" );
	m_bankNum.loadSettings( _this, "bank" );

	m_gain.loadSettings( _this, "gain" );

	updatePatch();
}




void GigInstrument::loadFile( const QString & _file )
{
	if( !_file.isEmpty() && QFileInfo( _file ).exists() )
	{
		openFile( _file, false );
		updatePatch();
		updateSampleRate();
	}
}




AutomatableModel * GigInstrument::childModel( const QString & _modelName )
{
	if( _modelName == "bank" )
	{
		return &m_bankNum;
	}
	else if( _modelName == "patch" )
	{
		return &m_patchNum;
	}

	qCritical() << "requested unknown model " << _modelName;

	return nullptr;
}




QString GigInstrument::nodeName() const
{
	return gigplayer_plugin_descriptor.name;
}




void GigInstrument::setFileLoadHook( FileLoadHook _hook, void* _context )
{
	g_fileLoadHookContext.store( _context, std::memory_order_release );
	g_fileLoadHook.store( _hook, std::memory_order_release );
}




extern "C" PLUGIN_EXPORT void lmms_gigplayer_set_file_load_hook( void (*hook)(void*), void* context )
{
	GigInstrument::setFileLoadHook( hook, context );
}




// Runs the pool growth service for a test that has no event loop. The timer
// that normally drives it never fires in such a test, so the test runs it
// between periods, on the test thread, exactly where the control thread would
// have run it. It refuses to run inside a render, so it cannot allocate on the
// audio thread even when a test calls it by mistake.
extern "C" PLUGIN_EXPORT void lmms_gigplayer_service_pool_growth( GigInstrument * instrument )
{
	if( instrument != nullptr )
	{
		instrument->servicePoolGrowthForTest();
	}
}













void GigInstrument::freeInstance()
{
	// Publish an empty state: the audio thread sees that no file is open and
	// drops its notes. The old state is retired, not deleted right here: an
	// audio thread may still be rendering with it.
	publishFileState( new GigFileState() );
}




// Publishes a new file state and retires the previous one. The swap is a
// single atomic store, so the audio thread never waits for the file that is
// being loaded.
void GigInstrument::publishFileState( GigFileState * _state )
{
	GigFileState * previous = m_fileState.exchange( _state, std::memory_order_seq_cst );
	if( previous != nullptr )
	{
		m_retiredStates.push_back( previous );
	}
	reapRetiredStates();
}




// Deletes the retired file states that no audio thread is reading. A state
// that is still in use stays in the list until the next call.
void GigInstrument::reapRetiredStates()
{
	if( m_fileReaders.load( std::memory_order_seq_cst ) != 0 )
	{
		return;
	}

	for( auto * state : m_retiredStates )
	{
		delete state;
	}
	m_retiredStates.clear();
}




void GigInstrument::openFile( const QString & _gigFile, bool updateTrackName )
{
	emit fileLoading();

	m_loadFailure.clear();

	// The file is opened and the instrument is selected before anything is
	// published, so the audio thread never sees a half-loaded file and never
	// waits for the file to be read.
	GigFileState * state = new GigFileState();

	// libgig reports a file it cannot read by throwing, and its message says
	// why; keep it so the user is told instead of only seeing an empty player.
	QString failureDetail;
	bool opened = false;

	try
	{
		// The hook pauses the file preparation inside the block that the old
		// code protected with its mutex, so a test can pause the preparation
		// there and see that the audio thread goes on rendering.
		const FileLoadHook hook = g_fileLoadHook.load( std::memory_order_acquire );
		if( hook != nullptr )
		{
			hook( g_fileLoadHookContext.load( std::memory_order_acquire ) );
		}

		state->instance = new GigInstance( PathUtil::toAbsolute( _gigFile ) );
		m_filename = PathUtil::toShortestRelative( _gigFile );
		opened = true;
	}
	catch( const RIFF::Exception & e )
	{
		failureDetail = QString::fromStdString( e.Message );
	}
	catch( ... )
	{
	}

	if( !opened )
	{
		// Nothing is left open, as before: a file that could not be read must
		// not stay published to the audio thread.
		delete state->instance;
		state->instance = nullptr;
		m_filename = "";

		// An instrument that names no file is empty by design, not broken: a
		// new GIG player has no file, and reporting it would put a line in
		// every project that creates one.
		if( !_gigFile.isEmpty() )
		{
			m_loadFailure = gigLoadFailureMessage( _gigFile, failureDetail );
			collectErrorForUI( m_loadFailure );
		}
	}

	state->instrument.store( selectInstrument( state->instance ) );

	publishFileState( state );

	emit fileChanged();

	if( updateTrackName == true )
	{
		instrumentTrack()->setName(PathUtil::cleanName( _gigFile ) );
		updatePatch();
	}
}




void GigInstrument::updatePatch()
{
	if( m_bankNum.value() >= 0 && m_patchNum.value() >= 0 )
	{
		getInstrument();
	}
}




QString GigInstrument::getCurrentPatchName()
{
	// Take a reference on the published state, so that the file cannot be
	// deleted while it is read.
	m_fileReaders.fetch_add( 1, std::memory_order_seq_cst );
	GigFileState * state = m_fileState.load( std::memory_order_seq_cst );

	if( state == nullptr || state->instance == nullptr )
	{
		m_fileReaders.fetch_sub( 1, std::memory_order_seq_cst );
		return "";
	}

	int iBankSelected = m_bankNum.value();
	int iProgSelected = m_patchNum.value();

	gig::Instrument * pInstrument = state->instance->gig.GetFirstInstrument();

	while( pInstrument != nullptr )
	{
		int iBank = pInstrument->MIDIBank;
		int iProg = pInstrument->MIDIProgram;

		if( iBank == iBankSelected && iProg == iProgSelected )
		{
			QString name = QString::fromStdString( pInstrument->pInfo->Name );

			if( name == "" )
			{
				name = "<no name>";
			}

			m_fileReaders.fetch_sub( 1, std::memory_order_seq_cst );
			return name;
		}

		pInstrument = state->instance->gig.GetNextInstrument();
	}

	m_fileReaders.fetch_sub( 1, std::memory_order_seq_cst );
	return "";
}




// A key has been pressed
void GigInstrument::playNoteImpl(NotePlayHandle* _n, std::span<SampleFrame>)
{
	const float LOG440 = 2.643452676f;

	int midiNote = (int) floor( 12.0 * ( log2( _n->unpitchedFrequency() ) - LOG440 ) - 4.0 );

	// out of range?
	if( midiNote < 0 || midiNote >= 128 )
	{
		return;
	}

	if (!_n->m_pluginData)
	{
		const std::uint32_t slot = acquireNoteSlot();
		if( slot == GigNoIndex )
		{
			// The pool has no free slot this period. The control thread is
			// already adding another segment; this note is offered again on the
			// next period instead of being silently dropped.
			requestNotePoolGrowth();
			return;
		}

		_n->m_pluginData = _n;

		const int baseVelocity = instrumentTrack()->midiPort()->baseVelocity();
		const uint velocity = _n->midiVelocity( baseVelocity );

		GigNoteSlot & note = noteSlot( slot );
		note.note = GigNote( midiNote, velocity, _n->unpitchedFrequency() );
		note.firstVoice = GigNoIndex;
		note.lastVoice = GigNoIndex;
		note.voiceCount = 0;
		note.releasePassPending = false;
		note.active = true;
		note.fileState = m_fileState.load( std::memory_order_acquire );
		note.handle.store( _n, std::memory_order_release );
		m_activeNotes.fetch_add( 1, std::memory_order_release );
	}
}




// Build the note and voice segments the instrument starts with. The voices are
// built here, on the control thread, so that the audio thread only ever
// attaches a sample to a voice that already exists.
void GigInstrument::buildInitialPools()
{
	growNotePool( InitialGigNoteSegments );
	growVoicePool( InitialGigVoiceSegments );
}




// Appends one note segment. Control thread only: this allocates.
void GigInstrument::growNotePool( std::size_t _additionalSegments )
{
	for( std::size_t added = 0; added < _additionalSegments; ++added )
	{
		const std::uint32_t index = m_noteSegmentCount.load( std::memory_order_acquire );
		if( index >= MaxGigSegments )
		{
			return;
		}

		// Build the whole segment before it is published: a reader never sees
		// a free list that is still being filled.
		auto * segment = new GigNoteSegment();
		segment->noteSlots = std::make_unique<GigNoteSlot[]>( GigNoteSegmentSize );
		segment->freeSlots = std::make_unique<std::uint32_t[]>( GigNoteSegmentSize );
		for( std::size_t i = 0; i < GigNoteSegmentSize; ++i )
		{
			segment->freeSlots[ i ] = static_cast<std::uint32_t>( i );
		}
		segment->freeCount = GigNoteSegmentSize;

		m_noteSegments[ index ].store( segment, std::memory_order_release );
		m_noteSegmentCount.store( index + 1, std::memory_order_release );
	}
}




// Appends one voice segment. Control thread only: this allocates.
void GigInstrument::growVoicePool( std::size_t _additionalSegments )
{
	for( std::size_t added = 0; added < _additionalSegments; ++added )
	{
		const std::uint32_t index = m_voiceSegmentCount.load( std::memory_order_acquire );
		if( index >= MaxGigSegments )
		{
			return;
		}

		auto * segment = new GigVoiceSegment();
		segment->voices = std::make_unique<GigVoice[]>( GigVoiceSegmentSize );
		segment->freeVoices = std::make_unique<std::uint32_t[]>( GigVoiceSegmentSize );
		for( std::size_t i = 0; i < GigVoiceSegmentSize; ++i )
		{
			segment->freeVoices[ i ] = static_cast<std::uint32_t>( i );
		}
		segment->freeCount = GigVoiceSegmentSize;

		m_voiceSegments[ index ].store( segment, std::memory_order_release );
		m_voiceSegmentCount.store( index + 1, std::memory_order_release );
	}
}




// Appends the segments the audio thread asked for. Control thread only.
void GigInstrument::servicePoolGrowth()
{
	// Never grow inside a render: the audio thread must not allocate, and the
	// engine renders on its own thread.
	if( RealtimeScope::isActive() || QThread::currentThread() != thread() )
	{
		return;
	}

	if( m_notePoolGrowthRequested.exchange( false, std::memory_order_acquire ) )
	{
		growNotePool( 1 );
	}
	if( m_voicePoolGrowthRequested.exchange( false, std::memory_order_acquire ) )
	{
		growVoicePool( 1 );
	}
}




// Runs the growth service on the calling thread. The regression tests drive the
// instrument without an event loop, so the timer never fires there; this seam
// lets them grow the pools the way the control thread would. It is a plain
// call: it allocates, so it must never run on the audio thread, and
// servicePoolGrowth() refuses to run inside a render.
void GigInstrument::servicePoolGrowthForTest()
{
	servicePoolGrowth();
}





// The slot with the given packed index. The segment is published before the
// index is handed out, so it is always there.
GigNoteSlot & GigInstrument::noteSlot( std::uint32_t _slot ) const
{
	const std::uint32_t segmentIndex = _slot >> GigNoteSegmentShift;
	GigNoteSegment * segment = m_noteSegments[ segmentIndex ].load( std::memory_order_acquire );
	return segment->noteSlots[ _slot & GigNoteSegmentMask ];
}




// The voice with the given packed index.
GigVoice & GigInstrument::voice( std::uint32_t _voice ) const
{
	const std::uint32_t segmentIndex = _voice >> GigVoiceSegmentShift;
	GigVoiceSegment * segment = m_voiceSegments[ segmentIndex ].load( std::memory_order_acquire );
	return segment->voices[ _voice & GigVoiceSegmentMask ];
}




// Takes a note slot out of the pool. Returns GigNoIndex when every published
// segment is full.
std::uint32_t GigInstrument::acquireNoteSlot()
{
	const std::uint32_t segmentCount = m_noteSegmentCount.load( std::memory_order_acquire );

	// The hint only decides where the search starts; a segment that filled up
	// since is skipped, so an empty pool is found in one pass at the worst.
	for( std::uint32_t probe = 0; probe < segmentCount; ++probe )
	{
		const std::uint32_t segmentIndex = ( m_noteHint + probe ) % segmentCount;
		GigNoteSegment * segment =
			m_noteSegments[ segmentIndex ].load( std::memory_order_acquire );
		if( segment->freeCount == 0 )
		{
			continue;
		}

		const std::uint32_t offset = segment->freeSlots[ --segment->freeCount ];
		const std::uint32_t slot = ( segmentIndex << GigNoteSegmentShift ) | offset;

		GigNoteSlot & note = segment->noteSlots[ offset ];
		note.generation.fetch_add( 1, std::memory_order_acq_rel );
		note.releaseGeneration.store( 0, std::memory_order_release );

		m_noteHint = segmentIndex;

		appendToNoteOrder( slot );
		return slot;
	}

	return GigNoIndex;
}




// Gives a note slot back to the pool and drops the voices it was playing.
void GigInstrument::releaseNote( std::uint32_t _slot )
{
	GigNoteSlot & note = noteSlot( _slot );

	while( note.firstVoice != GigNoIndex )
	{
		releaseVoiceOfNote( note, note.firstVoice );
	}
	note.active = false;
	note.releasePassPending = false;
	note.handle.store( nullptr, std::memory_order_release );
	m_activeNotes.fetch_sub( 1, std::memory_order_acq_rel );

	removeFromNoteOrder( _slot );

	const std::uint32_t segmentIndex = _slot >> GigNoteSegmentShift;
	GigNoteSegment * segment = m_noteSegments[ segmentIndex ].load( std::memory_order_acquire );
	segment->freeSlots[ segment->freeCount++ ] = _slot & GigNoteSegmentMask;
	m_noteHint = segmentIndex;
}




// Takes a voice out of the pool. Returns GigNoIndex when every published
// segment is full.
std::uint32_t GigInstrument::acquireVoice()
{
	const std::uint32_t segmentCount = m_voiceSegmentCount.load( std::memory_order_acquire );

	for( std::uint32_t probe = 0; probe < segmentCount; ++probe )
	{
		const std::uint32_t segmentIndex = ( m_voiceHint + probe ) % segmentCount;
		GigVoiceSegment * segment =
			m_voiceSegments[ segmentIndex ].load( std::memory_order_acquire );
		if( segment->freeCount == 0 )
		{
			continue;
		}

		const std::uint32_t offset = segment->freeVoices[ --segment->freeCount ];
		m_voiceHint = segmentIndex;
		return ( segmentIndex << GigVoiceSegmentShift ) | offset;
	}

	return GigNoIndex;
}




// Gives a voice back to the pool.
void GigInstrument::releaseVoice( std::uint32_t _voice )
{
	const std::uint32_t segmentIndex = _voice >> GigVoiceSegmentShift;
	GigVoiceSegment * segment = m_voiceSegments[ segmentIndex ].load( std::memory_order_acquire );
	segment->freeVoices[ segment->freeCount++ ] = _voice & GigVoiceSegmentMask;
	m_voiceHint = segmentIndex;
}




// Appends the note to the end of the note order. Audio thread only: the list
// is two indices per slot, so it never grows a container.
void GigInstrument::appendToNoteOrder( std::uint32_t _slot )
{
	GigNoteSlot & note = noteSlot( _slot );
	note.orderPrev = m_noteOrderTail;
	note.orderNext = GigNoIndex;

	if( m_noteOrderTail != GigNoIndex )
	{
		noteSlot( m_noteOrderTail ).orderNext = _slot;
	}
	else
	{
		m_noteOrderHead = _slot;
	}
	m_noteOrderTail = _slot;
}




// Removes the note from the note order.
void GigInstrument::removeFromNoteOrder( std::uint32_t _slot )
{
	GigNoteSlot & note = noteSlot( _slot );

	if( note.orderPrev != GigNoIndex )
	{
		noteSlot( note.orderPrev ).orderNext = note.orderNext;
	}
	else
	{
		m_noteOrderHead = note.orderNext;
	}
	if( note.orderNext != GigNoIndex )
	{
		noteSlot( note.orderNext ).orderPrev = note.orderPrev;
	}
	else
	{
		m_noteOrderTail = note.orderPrev;
	}
	note.orderPrev = GigNoIndex;
	note.orderNext = GigNoIndex;
}




// Takes away the voices a sample pass added after the given tail, so a pass
// that ran out of voices leaves the note exactly as it found it.
void GigInstrument::rollBackVoices( GigNoteSlot & _slot, std::uint32_t _tailBefore )
{
	while( _slot.lastVoice != _tailBefore )
	{
		if( _slot.lastVoice == GigNoIndex )
		{
			break;
		}
		releaseVoiceOfNote( _slot, _slot.lastVoice );
	}
}




// Appends the voice to the end of the note's voice list.
void GigInstrument::appendVoiceToNote( std::uint32_t _slotIndex, std::uint32_t _voice )
{
	GigNoteSlot & slot = noteSlot( _slotIndex );
	GigVoice & added = voice( _voice );
	added.nextInNote = GigNoIndex;
	added.prevInNote = slot.lastVoice;
	added.ownerSlot = _slotIndex;

	if( slot.lastVoice != GigNoIndex )
	{
		voice( slot.lastVoice ).nextInNote = _voice;
	}
	else
	{
		slot.firstVoice = _voice;
	}
	slot.lastVoice = _voice;
	++slot.voiceCount;
}




// Takes the voice out of the note's voice list and gives it back to the pool.
void GigInstrument::releaseVoiceOfNote( GigNoteSlot & _slot, std::uint32_t _voice )
{
	GigVoice & released = voice( _voice );

	if( released.prevInNote != GigNoIndex )
	{
		voice( released.prevInNote ).nextInNote = released.nextInNote;
	}
	else
	{
		_slot.firstVoice = released.nextInNote;
	}
	if( released.nextInNote != GigNoIndex )
	{
		voice( released.nextInNote ).prevInNote = released.prevInNote;
	}
	else
	{
		_slot.lastVoice = released.prevInNote;
	}

	released.prevInNote = GigNoIndex;
	released.nextInNote = GigNoIndex;
	released.ownerSlot = GigNoIndex;
	--_slot.voiceCount;

	releaseVoice( _voice );
}




// Asks the control thread for another note segment. Audio thread safe: one
// atomic store, no allocation and no wait.
void GigInstrument::requestNotePoolGrowth()
{
	m_notePoolGrowthRequested.store( true, std::memory_order_release );
}




// Asks the control thread for another voice segment.
void GigInstrument::requestVoicePoolGrowth()
{
	m_voicePoolGrowthRequested.store( true, std::memory_order_release );
}




// Drops every note and gives the voices back to the voice pool. This is
// called on the audio thread only.
void GigInstrument::clearNotes()
{
	while( m_noteOrderHead != GigNoIndex )
	{
		releaseNote( m_noteOrderHead );
	}
}




// Process the notes and output a certain number of frames (e.g. 256, set in
// the preferences)
void GigInstrument::playImpl(std::span<SampleFrame> out)
{
	const f_cnt_t frames = Engine::audioEngine()->framesPerPeriod();
	const auto rate = Engine::audioEngine()->outputSampleRate();

	// Initialize to zeros
	zeroSampleFrames(out.data(), out.size());

	// Take a reference on the published file state, so that the file cannot be
	// deleted while it is read. This never waits: the state is published by
	// swapping a pointer, and the file it owns is only deleted when no audio
	// thread is inside a render.
	m_fileReaders.fetch_add( 1, std::memory_order_seq_cst );
	GigFileState * state = m_fileState.load( std::memory_order_seq_cst );

	if( state == nullptr )
	{
		m_fileReaders.fetch_sub( 1, std::memory_order_seq_cst );
		return;
	}

	// The notes belong to the file that was open when they were started, so
	// they are dropped when another file is published.
	if( state != m_activeState )
	{
		m_activeState = state;
	}

	gig::Instrument * instrument = state->instrument.load( std::memory_order_acquire );
	if( state->instance == nullptr || instrument == nullptr )
	{
		m_fileReaders.fetch_sub( 1, std::memory_order_seq_cst );
		return;
	}

	// Another thread may have asked for the notes to be dropped
	if( m_clearNotes.exchange( false, std::memory_order_acquire ) )
	{
		clearNotes();
	}

	// The notes are processed in the order they were started. Removing a note
	// unlinks it from the order, so the walk holds on to the next slot before
	// it possibly releases the current one.
	std::uint32_t slotIndex = m_noteOrderHead;
	while( slotIndex != GigNoIndex )
	{
		const std::uint32_t nextSlot = noteSlot( slotIndex ).orderNext;
		GigNoteSlot & slot = noteSlot( slotIndex );
		if( !slot.active )
		{
			slotIndex = nextSlot;
			continue;
		}
		GigNote & note = slot.note;

		// A note that was started in a file that is not open any more is
		// dropped: its samples belong to that file.
		if( slot.fileState != state )
		{
			releaseNote( slotIndex );
			slotIndex = nextSlot;
			continue;
		}

		// A release that another thread asked for
		const std::uint32_t requested = slot.releaseGeneration.load( std::memory_order_acquire );
		if( requested != 0 && requested == slot.generation.load( std::memory_order_acquire ) )
		{
			slot.releaseGeneration.store( 0, std::memory_order_release );

			// Mark the note as being released, but only if it was playing or
			// was just pressed (i.e. not if the key was already released)
			if( note.state == GigState::KeyDown || note.state == GigState::PlayingKeyDown )
			{
				note.state = GigState::KeyUp;
			}
		}

		// Process notes in the KeyUp state, adding release samples if desired
		if( note.state == GigState::KeyUp )
		{
			// If there are no samples, we're done
			if( slot.voiceCount == 0 )
			{
				note.state = GigState::Completed;
			}
			else
			{
				note.state = GigState::PlayingKeyUp;

				// Notify each sample that the key has been released
				for( std::uint32_t v = slot.firstVoice; v != GigNoIndex; v = voice( v ).nextInNote )
				{
					voice( v ).sample.adsr.keyup();
				}

				// The release pass adds its layers now, or on a later period
				// when the voice pool had no room. It is not dropped in that
				// case, so a release sample is never lost to a pool size.
				slot.releasePassPending = note.release == true;
			}
		}

		// A release pass that could not get all of its voices is retried. A
		// pass either takes every layer it needs or rolls back, so retrying
		// cannot duplicate a layer.
		if( note.state == GigState::PlayingKeyUp && slot.releasePassPending )
		{
			if( addSamples( slotIndex, true, instrument ) )
			{
				slot.releasePassPending = false;
			}
			else
			{
				requestVoicePoolGrowth();
			}
		}
		// Process notes in the KeyDown state, adding samples for the notes.
		// addSamples() reports a full voice pool; the note then asks for
		// another segment and the pass is repeated next period, because the
		// note stays in KeyDown until its normal pass went through.
		else if( note.state == GigState::KeyDown )
		{
			if( addSamples( slotIndex, false, instrument ) )
			{
				note.state = GigState::PlayingKeyDown;
			}
			else
			{
				requestVoicePoolGrowth();
			}
		}

		// Delete ended samples. A note's voices are a list, so a voice that
		// ended is unlinked where it stands instead of shifting an array.
		for( std::uint32_t v = slot.firstVoice; v != GigNoIndex; )
		{
			const std::uint32_t nextVoice = voice( v ).nextInNote;
			GigSample & sample = voice( v ).sample;

			// Delete if the ADSR for a sample is complete for normal
			// notes, or if a release sample, then if we've reached
			// the end of the sample. The position counts frames already
			// read, so every frame must be rendered before the sample is
			// removed; a one-frame release sample starts at position zero.
			if( sample.sample == nullptr || sample.adsr.done() ||
				( note.isRelease == true &&
				  sample.pos >= sample.sample->SamplesTotal ) )
			{
				releaseVoiceOfNote( slot, v );
			}
			v = nextVoice;
		}

		// Delete ended notes: either the note completed, or all of its samples
		// ended. A note whose normal or release pass is still waiting for
		// voices is not playing yet, so it is kept until the pass went through.
		const bool playing = note.state == GigState::PlayingKeyDown ||
			note.state == GigState::PlayingKeyUp;
		if( note.state == GigState::Completed || ( playing && slot.voiceCount == 0 ) )
		{
			releaseNote( slotIndex );
		}

		slotIndex = nextSlot;
	}

	// Fill buffer with portions of the note samples
	for( std::uint32_t n = m_noteOrderHead; n != GigNoIndex; n = noteSlot( n ).orderNext )
	{
		GigNoteSlot & slot = noteSlot( n );
		if( !slot.active || slot.fileState != state )
		{
			continue;
		}
		GigNote & note = slot.note;

		// Only process the notes if we're in a playing state
		if (!(note.state == GigState::PlayingKeyDown || note.state == GigState::PlayingKeyUp ))
		{
			continue;
		}

		for( std::uint32_t v = slot.firstVoice; v != GigNoIndex; v = voice( v ).nextInNote )
		{
			GigSample & sample = voice( v ).sample;
			if (sample.sample == nullptr || sample.region == nullptr) { continue; }

			float freq_factor = 1.0; // How much to resample

			// Resample to be the correct pitch when the sample provided isn't
			// solely for this one note (e.g. one or two samples per octave) or
			// we are processing at a different sample rate
			if (sample.region->PitchTrack == true || rate != sample.sample->SamplesPerSecond)
			{
				// Factor just for resampling
				freq_factor = 1.0 * rate / sample.sample->SamplesPerSecond;

				// Factor for pitch shifting as well as resampling
				if (sample.region->PitchTrack == true) { freq_factor *= sample.freqFactor; }
			}

			// Apply ADSR using a copy so if we don't use these samples when
			// resampling, the ADSR doesn't get messed up
			ADSR copy = sample.adsr;

			sample.m_resampler.setRatio(freq_factor);

			// TODO: These kind of playback pipelines/graphs are repeated within other parts of the codebase that work
			// with audio samples. We should find a way to unify this but the right abstraction is not so clear yet.
			auto framesMixed = f_cnt_t{0};
			while (framesMixed < frames)
			{
				if (sample.m_sourceBufferView.empty())
				{
					loadSample(sample, sample.m_sourceBuffer.data(), sample.m_sourceBuffer.size());

					for (auto& frame : sample.m_sourceBuffer)
					{
						frame *= copy.value();
					}

					sample.pos += sample.m_sourceBuffer.size();
					sample.adsr.inc(sample.m_sourceBuffer.size());
					sample.m_sourceBufferView = sample.m_sourceBuffer;
				}

				if (sample.m_mixBufferView.empty()) { sample.m_mixBufferView = sample.m_mixBuffer; }

				const auto [inputFramesUsed, outputFramesGenerated] = sample.m_resampler.process(
					{&sample.m_sourceBufferView.data()[0][0], 2, sample.m_sourceBufferView.size()},
					{&sample.m_mixBufferView.data()[0][0], 2, sample.m_mixBufferView.size()});

				// The output buffer is shared by every sample of every note, so
				// mixing only adds to it. A resampler that made no progress
				// contributes nothing and leaves the rest of the block alone.
				const auto framesToMix = gigplayerMixResampledBlock(out.data(), framesMixed, frames,
						sample.m_mixBufferView.data(), inputFramesUsed, outputFramesGenerated);

				if (inputFramesUsed == 0 && outputFramesGenerated == 0)
				{
					break;
				}

				sample.m_sourceBufferView = sample.m_sourceBufferView.subspan(inputFramesUsed);
				sample.m_mixBufferView = sample.m_mixBufferView.subspan(framesToMix);
				framesMixed += framesToMix;
			}
		}
	}

	m_fileReaders.fetch_sub( 1, std::memory_order_seq_cst );

	// Set gain properly based on volume control
	for( f_cnt_t i = 0; i < frames; ++i )
	{
		out[i][0] *= m_gain.value();
		out[i][1] *= m_gain.value();
	}
}




namespace
{

bool readSampleSegment(gig::Sample& sample, std::int8_t* destination, f_cnt_t sourcePosition,
		f_cnt_t frames, bool reverse)
{
	const auto frameSize = sample.FrameSize;
	const auto readStart = reverse ? sourcePosition - frames + 1 : sourcePosition;
	sample.SetPos(readStart);
	const long samplesRead = sample.Read(destination, static_cast<long>(frames));
	const f_cnt_t framesRead = samplesRead > 0 ? static_cast<f_cnt_t>(samplesRead) : 0;

	if (reverse)
	{
		for (f_cnt_t left = 0; left < framesRead / 2; ++left)
		{
			const f_cnt_t right = framesRead - left - 1;
			for (unsigned long byte = 0; byte < frameSize; ++byte)
			{
				std::swap(destination[left * frameSize + byte], destination[right * frameSize + byte]);
			}
		}
	}

	if (framesRead < frames)
	{
		std::memset(destination + framesRead * frameSize, 0, (frames - framesRead) * frameSize);
	}
	return framesRead == frames;
}

bool repeatSampleFrame(gig::Sample& sample, std::int8_t* destination,
		f_cnt_t sourcePosition, f_cnt_t frames)
{
	const auto frameSize = sample.FrameSize;
	if (!readSampleSegment(sample, destination, sourcePosition, 1, false))
	{
		std::memset(destination + frameSize, 0, (frames - 1) * frameSize);
		return false;
	}

	for (f_cnt_t frame = 1; frame < frames; ++frame)
	{
		std::memcpy(destination + frame * frameSize, destination, frameSize);
	}
	return true;
}

long readGigSample(void* context, void* destination, long frames)
{
	return static_cast<long>(static_cast<gig::Sample*>(context)->Read(destination, static_cast<unsigned long>(frames)));
}

long gigSamplePosition(void* context)
{
	return static_cast<long>(static_cast<gig::Sample*>(context)->GetPos());
}

void seekGigSample(void* context, long frame)
{
	static_cast<gig::Sample*>(context)->SetPos(static_cast<unsigned long>(frame));
}

}

extern "C"
{

/*! \brief Fill \p buffer with \p samples frames of a forward loop that ends (exclusive) at \p loopEnd.
 *
 * Reading wraps to \p loopStart at the loop end. If the source runs out first (a
 * loop that lies past the end of the sample data, or a short Read()), the
 * frames that were not read are zeroed: the caller converts the whole buffer,
 * and the buffer is uninitialised stack memory.
 *
 * \returns the number of frames that were actually read.
 *
 * Exported so that PluginPortsMigrationTest can drive a short read with an
 * injected source. GigInstrument::loadSample() calls exactly this function.
 */
f_cnt_t PLUGIN_EXPORT gigplayerReadForwardLoop(const GigLoopSource* source, std::int8_t* buffer,
		unsigned long frameSize, f_cnt_t samples, f_cnt_t loopStart, f_cnt_t loopEnd)
{
	long samplesToRead = samples;
	long totalRead = 0;

	while (samplesToRead > 0)
	{
		const long samplesToLoopEnd = static_cast<long>(loopEnd) - source->position(source->context);
		if (samplesToLoopEnd <= 0) { break; }

		const long readSamples = source->read(source->context,
			&buffer[totalRead * frameSize], std::min(samplesToRead, samplesToLoopEnd));
		if (readSamples <= 0) { break; }

		samplesToRead -= readSamples;
		totalRead += readSamples;

		if (readSamples >= samplesToLoopEnd)
		{
			source->seek(source->context, loopStart);
		}
	}

	if (samplesToRead > 0)
	{
		std::memset(&buffer[totalRead * frameSize], 0, samplesToRead * frameSize);
	}
	return static_cast<f_cnt_t>(totalRead);
}

} // extern "C"



void GigInstrument::loadBidirectionalSample(gig::Sample& sample, std::int8_t* buffer,
		f_cnt_t position, f_cnt_t samples, f_cnt_t loopStart, f_cnt_t loopEnd)
{
	const f_cnt_t loopLength = loopEnd - loopStart;
	const f_cnt_t halfPeriod = loopLength > 0 ? loopLength - 1 : 0;
	const f_cnt_t fullPeriod = halfPeriod * 2;
	f_cnt_t totalRead = 0;

	while (totalRead < samples)
	{
		const f_cnt_t currentPosition = position + totalRead;
		const f_cnt_t remaining = samples - totalRead;
		f_cnt_t sourcePosition = currentPosition;
		f_cnt_t segmentLength = remaining;
		bool reverse = false;

		if (currentPosition < loopStart)
		{
			segmentLength = std::min(remaining, loopStart - currentPosition);
		}
		else if (currentPosition < loopEnd)
		{
			segmentLength = std::min(remaining, loopEnd - currentPosition);
		}
		else if (halfPeriod == 0)
		{
			std::int8_t* destination = buffer + totalRead * sample.FrameSize;
			if (!repeatSampleFrame(sample, destination, loopStart, remaining))
			{
				break;
			}
			totalRead += remaining;
			continue;
		}
		else
		{
			const f_cnt_t loopPosition = (currentPosition - loopEnd) % fullPeriod;
			sourcePosition = getPingPongIndex(currentPosition, loopStart, loopEnd);
			if (loopPosition < halfPeriod)
			{
				segmentLength = std::min(remaining, halfPeriod - loopPosition);
				reverse = true;
			}
			else
			{
				segmentLength = std::min(remaining, fullPeriod - loopPosition);
			}
		}

		std::int8_t* destination = buffer + totalRead * sample.FrameSize;
		if (!readSampleSegment(sample, destination, sourcePosition, segmentLength, reverse))
		{
			const f_cnt_t tailFrames = remaining - segmentLength;
			std::memset(destination + segmentLength * sample.FrameSize, 0,
				tailFrames * sample.FrameSize);
			break;
		}
		totalRead += segmentLength;
	}
}



void GigInstrument::loadSample( GigSample& sample, SampleFrame* sampleData, f_cnt_t samples )
{
	if( sampleData == nullptr || samples < 1 )
	{
		return;
	}

	// Determine if we need to loop part of this sample
	bool loop = false;
	gig::loop_type_t loopType = gig::loop_type_normal;
	f_cnt_t loopStart = 0;
	f_cnt_t loopLength = 0;

	if( sample.region->pSampleLoops != nullptr )
	{
		for( uint32_t i = 0; i < sample.region->SampleLoops; ++i )
		{
			// A loop of zero length holds no frames, and the loop index
			// helpers take the index modulo the loop length: ignore such a
			// loop and play the sample straight through instead.
			if( sample.region->pSampleLoops[i].LoopLength == 0 )
			{
				continue;
			}

			loop = true;
			loopType = static_cast<gig::loop_type_t>( sample.region->pSampleLoops[i].LoopType );
			loopStart = sample.region->pSampleLoops[i].LoopStart;
			loopLength = sample.region->pSampleLoops[i].LoopLength;

			// Currently only support at max one loop
			break;
		}
	}

	unsigned long allocationsize = samples * sample.sample->FrameSize;
	int8_t buffer[allocationsize];

	// Load the sample in different ways depending on if we're looping or not
	if( loop == true && ( sample.pos >= loopStart || sample.pos + samples > loopStart ) )
	{
		if( loopType == gig::loop_type_bidirectional )
		{
			loadBidirectionalSample(*sample.sample, buffer, sample.pos, samples,
				loopStart, loopStart + loopLength);
		}
		else
		{
			// Calculate the new position based on the type of forward loop
			sample.pos = getLoopedIndex( sample.pos, loopStart, loopStart + loopLength );
			// TODO: also implement loop_type_backward support
			sample.sample->SetPos( sample.pos );

			// Load samples around the exclusive end, wrapping to the loop start.
			GigLoopSource source { sample.sample, readGigSample, gigSamplePosition, seekGigSample };
			gigplayerReadForwardLoop( &source, buffer, sample.sample->FrameSize, samples,
					loopStart, loopStart + loopLength );
		}
	}
	else
	{
		sample.sample->SetPos( sample.pos );

		unsigned long size = sample.sample->Read( &buffer, samples ) * sample.sample->FrameSize;
		std::memset( (int8_t*) &buffer + size, 0, allocationsize - size );
	}

	// Convert from 16 or 24 bit into 32-bit float
	if( sample.sample->BitDepth == 24 ) // 24 bit
	{
		auto pInt = reinterpret_cast<uint8_t*>(&buffer);

		for( f_cnt_t i = 0; i < samples; ++i )
		{
			// libgig gives 24-bit data as little endian, so we must
			// convert if on a big endian system
			int32_t valueLeft = swap32IfBE(
						( pInt[ 3 * sample.sample->Channels * i ] << 8 ) |
						( pInt[ 3 * sample.sample->Channels * i + 1 ] << 16 ) |
						( pInt[ 3 * sample.sample->Channels * i + 2 ] << 24 ) );

			// Store the notes to this buffer before saving to output
			// so we can fade them out as needed
			// The bytes are packed into the top 24 bits of a 32-bit value, so
			// normalise by 0x80000000 (not 0x100000000) to reach full scale.
			sampleData[i][0] = 1.0 / 0x80000000 * sample.attenuation * valueLeft;

			if( sample.sample->Channels == 1 )
			{
				sampleData[i][1] = sampleData[i][0];
			}
			else
			{
				int32_t valueRight = swap32IfBE(
							( pInt[ 3 * sample.sample->Channels * i + 3 ] << 8 ) |
							( pInt[ 3 * sample.sample->Channels * i + 4 ] << 16 ) |
							( pInt[ 3 * sample.sample->Channels * i + 5 ] << 24 ) );

				sampleData[i][1] = 1.0 / 0x80000000 * sample.attenuation * valueRight;
			}
		}
	}
	else // 16 bit
	{
		auto pInt = reinterpret_cast<int16_t*>(&buffer);

		for( f_cnt_t i = 0; i < samples; ++i )
		{
			sampleData[i][0] = 1.0 / 0x8000 *
				pInt[ sample.sample->Channels * i ] * sample.attenuation;

			if( sample.sample->Channels == 1 )
			{
				sampleData[i][1] = sampleData[i][0];
			}
			else
			{
				sampleData[i][1] = 1.0 / 0x8000 *
					pInt[ sample.sample->Channels * i + 1 ] * sample.attenuation;
			}
		}
	}
}




// These two loop index functions taken from SampleBuffer.cpp
f_cnt_t GigInstrument::getLoopedIndex( f_cnt_t index, f_cnt_t startf, f_cnt_t endf ) const
{
	if( index < endf )
	{
		return index;
	}

	return startf + ( index - startf )
				% ( endf - startf );
}




f_cnt_t GigInstrument::getPingPongIndex( f_cnt_t index, f_cnt_t startf, f_cnt_t endf ) const
{
	if( index < endf )
	{
		return index;
	}

	const f_cnt_t looplen = endf - startf;
	if (looplen <= 1)
	{
		return startf;
	}
	const f_cnt_t halfPeriod = looplen - 1;
	const f_cnt_t looppos = ( index - endf ) % ( halfPeriod * 2 );

	return ( looppos < halfPeriod )
		? endf - 2 - looppos
		: startf + 1 + ( looppos - halfPeriod );
}




// A key has been released
void GigInstrument::deleteNotePluginData( NotePlayHandle * _n )
{
	// The notes belong to the audio thread, so the release is only requested
	// here: a single atomic store per note slot, which neither blocks nor
	// allocates. The audio thread picks the request up in the next period.
	const std::uint32_t segmentCount = m_noteSegmentCount.load( std::memory_order_acquire );
	for( std::uint32_t s = 0; s < segmentCount; ++s )
	{
		GigNoteSegment * segment = m_noteSegments[ s ].load( std::memory_order_acquire );
		for( std::size_t i = 0; i < GigNoteSegmentSize; ++i )
		{
			GigNoteSlot & slot = segment->noteSlots[ i ];
			if( slot.handle.load( std::memory_order_acquire ) != _n )
			{
				continue;
			}
			const std::uint32_t generation = slot.generation.load( std::memory_order_acquire );
			slot.releaseGeneration.store( generation, std::memory_order_release );
			s = segmentCount;
			break;
		}
	}

	_n->m_pluginData = nullptr;
}




gui::PluginView* GigInstrument::instantiateView( QWidget * _parent )
{
	return new gui::GigInstrumentView( this, _parent );
}




// Add the desired samples (either the normal samples or the release samples)
// to the GigNote
//
// Note: not thread safe since libgig stores current region position data in
// the instrument object
bool GigInstrument::addSamples( std::uint32_t _slotIndex, bool wantReleaseSample,
		gig::Instrument * _instrument )
{
	GigNoteSlot & slot = noteSlot( _slotIndex );
	GigNote & gignote = slot.note;

	// The voices that this pass adds are appended to the note's list, so the
	// list's current tail is where the rollback stops if the pool runs out.
	const std::uint32_t tailBefore = slot.lastVoice;

	// Change key dimension, e.g. change samples based on what key is pressed
	// in a certain range. From LinuxSampler
	if( gignote.midiNote >= _instrument->DimensionKeyRange.low &&
			gignote.midiNote <= _instrument->DimensionKeyRange.high )
	{
		m_currentKeyDimension = float( gignote.midiNote -
				_instrument->DimensionKeyRange.low ) / (
					_instrument->DimensionKeyRange.high -
					_instrument->DimensionKeyRange.low + 1 );
	}

	gig::Region* pRegion = _instrument->GetFirstRegion();

	while( pRegion != nullptr )
	{
		Dimension dim = getDimensions( pRegion, gignote.velocity, wantReleaseSample );
		gig::DimensionRegion * pDimRegion = pRegion->GetDimensionRegionByValue( dim.DimValues );
		gig::Sample * pSample = pDimRegion->pSample;

		// If this is a release sample, the note won't ever be
		// released, so we handle it differently
		gignote.isRelease = wantReleaseSample;

		// Does this note have release samples? Set this only on the original
		// notes and not when we get the release samples.
		if( wantReleaseSample != true )
		{
			gignote.release = gignote.release || dim.release;
		}

		if( pSample != nullptr && pSample->SamplesTotal != 0 )
		{
			int keyLow = pRegion->KeyRange.low;
			int keyHigh = pRegion->KeyRange.high;

			if( gignote.midiNote >= keyLow && gignote.midiNote <= keyHigh )
			{
				float attenuation = pDimRegion->GetVelocityAttenuation( gignote.velocity );
				float length = (float) pSample->SamplesTotal / Engine::audioEngine()->outputSampleRate();

				// TODO: sample panning? crossfade different layers?

				if( wantReleaseSample == true )
				{
					// From LinuxSampler, not sure how it was created
					attenuation *= 1 - 0.01053 * ( 256 >> pDimRegion->ReleaseTriggerDecay ) * length;
				}
				else
				{
					attenuation *= pDimRegion->SampleAttenuation;
				}

				// Every matching region gets a voice: a note has no layer
				// ceiling. A pass that cannot get one rolls the whole pass
				// back and reports false, so the caller retries it later and
				// no layer is silently skipped.
				const std::uint32_t voiceIndex = acquireVoice();
				if( voiceIndex == GigNoIndex )
				{
					rollBackVoices( slot, tailBefore );
					return false;
				}

				// The voice was built when its segment was filled on the
				// control thread, so attaching a sample to it neither
				// allocates nor frees.
				voice( voiceIndex ).sample.attach( pSample, pDimRegion, attenuation,
						gignote.frequency );
				appendVoiceToNote( _slotIndex, voiceIndex );
			}
		}

		pRegion = _instrument->GetNextRegion();
	}

	return true;
}




// Based on our input parameters, generate a "dimension" that specifies which
// note we wish to select from the GIG file with libgig. libgig will use this
// information to select the sample.
Dimension GigInstrument::getDimensions( gig::Region * pRegion, int velocity, bool release )
{
	Dimension dim;

	if( pRegion == nullptr )
	{
		return dim;
	}

	for( int i = pRegion->Dimensions - 1; i >= 0; --i )
	{
		switch( pRegion->pDimensionDefinitions[i].dimension )
		{
			case gig::dimension_layer:
				// TODO: implement this
				dim.DimValues[i] = 0;
				break;
			case gig::dimension_velocity:
				dim.DimValues[i] = velocity;
				break;
			case gig::dimension_releasetrigger:
				dim.release = true;
				dim.DimValues[i] = (uint) release;
				break;
			case gig::dimension_keyboard:
				dim.DimValues[i] = (uint) ( m_currentKeyDimension * pRegion->pDimensionDefinitions[i].zones );
				break;
			case gig::dimension_roundrobin:
			case gig::dimension_roundrobinkeyboard:
				// TODO: implement this
				dim.DimValues[i] = 0;
				break;
			case gig::dimension_random:
				// From LinuxSampler, untested
				m_RandomSeed = m_RandomSeed * 1103515245 + 12345;
				// zones is the zone count; bits is only the width that
				// encodes it (3 bits encode 8 zones). The division is in
				// double so the fraction stays below 1 for every seed,
				// keeping the result inside [0, zones).
				dim.DimValues[i] = uint(
					m_RandomSeed / 4294967296.0 * pRegion->pDimensionDefinitions[i].zones );
				break;
			case gig::dimension_samplechannel:
			case gig::dimension_channelaftertouch:
			case gig::dimension_modwheel:
			case gig::dimension_breath:
			case gig::dimension_foot:
			case gig::dimension_portamentotime:
			case gig::dimension_effect1:
			case gig::dimension_effect2:
			case gig::dimension_genpurpose1:
			case gig::dimension_genpurpose2:
			case gig::dimension_genpurpose3:
			case gig::dimension_genpurpose4:
			case gig::dimension_sustainpedal:
			case gig::dimension_portamento:
			case gig::dimension_sostenutopedal:
			case gig::dimension_softpedal:
			case gig::dimension_genpurpose5:
			case gig::dimension_genpurpose6:
			case gig::dimension_genpurpose7:
			case gig::dimension_genpurpose8:
			case gig::dimension_effect1depth:
			case gig::dimension_effect2depth:
			case gig::dimension_effect3depth:
			case gig::dimension_effect4depth:
			case gig::dimension_effect5depth:
			case gig::dimension_none:
			default:
				dim.DimValues[i] = 0;
				break;
		}
	}

	return dim;
}




// Get the selected instrument from the GIG file we opened if we haven't gotten
// it already. This is based on the bank and patch numbers.
gig::Instrument * GigInstrument::selectInstrument( GigInstance * _instance ) const
{
	if( _instance == nullptr )
	{
		return nullptr;
	}

	const int iBankSelected = m_bankNum.value();
	const int iProgSelected = m_patchNum.value();

	gig::Instrument * pInstrument = _instance->gig.GetFirstInstrument();

	while( pInstrument != nullptr )
	{
		const int iBank = pInstrument->MIDIBank;
		const int iProg = pInstrument->MIDIProgram;

		if( iBank == iBankSelected && iProg == iProgSelected )
		{
			break;
		}

		pInstrument = _instance->gig.GetNextInstrument();
	}

	return pInstrument;
}




void GigInstrument::getInstrument()
{
	// Take a reference on the published state, so that the file cannot be
	// deleted while the instrument is selected in it.
	m_fileReaders.fetch_add( 1, std::memory_order_seq_cst );
	GigFileState * state = m_fileState.load( std::memory_order_seq_cst );

	if( state != nullptr )
	{
		state->instrument.store( selectInstrument( state->instance ) );
	}

	m_fileReaders.fetch_sub( 1, std::memory_order_seq_cst );
}




// Since the sample rate changes when we start an export, clear all the
// currently-playing notes when we get this signal. Then, the export won't
// include leftover notes that were playing in the program.
//
// The notes belong to the audio thread, so this only asks it to drop them.
void GigInstrument::updateSampleRate()
{
	// Asking the audio thread to drop the notes it plays is only worth it
	// when there are notes.
	if( m_activeNotes.load( std::memory_order_acquire ) > 0 )
	{
		m_clearNotes.store( true, std::memory_order_release );
	}
}



namespace gui
{


class gigKnob : public Knob
{
public:
	gigKnob( QWidget * _parent ) :
			Knob( KnobType::Bright26, _parent )
	{
		setFixedSize( 31, 38 );
	}
} ;




GigInstrumentView::GigInstrumentView( Instrument * _instrument, QWidget * _parent ) :
        InstrumentViewFixedSize( _instrument, _parent )
{
	auto k = castModel<GigInstrument>();

	connect( &k->m_bankNum, SIGNAL( dataChanged() ), this, SLOT( updatePatchName() ) );
	connect( &k->m_patchNum, SIGNAL( dataChanged() ), this, SLOT( updatePatchName() ) );

	// File Button
	m_fileDialogButton = new PixmapButton( this );
	m_fileDialogButton->setCursor(Qt::PointingHandCursor);
	m_fileDialogButton->setActiveGraphic( PLUGIN_NAME::getIconPixmap( "fileselect_on" ) );
	m_fileDialogButton->setInactiveGraphic( PLUGIN_NAME::getIconPixmap( "fileselect_off" ) );
	m_fileDialogButton->move( 223, 68 );

	connect( m_fileDialogButton, SIGNAL( clicked() ), this, SLOT( showFileDialog() ) );

	m_fileDialogButton->setToolTip(tr("Open GIG file"));

	// Patch Button
	m_patchDialogButton = new PixmapButton( this );
	m_patchDialogButton->setCursor(Qt::PointingHandCursor);
	m_patchDialogButton->setActiveGraphic( PLUGIN_NAME::getIconPixmap( "patches_on" ) );
	m_patchDialogButton->setInactiveGraphic( PLUGIN_NAME::getIconPixmap( "patches_off" ) );
	m_patchDialogButton->setEnabled( false );
	m_patchDialogButton->move( 223, 94 );

	connect( m_patchDialogButton, SIGNAL( clicked() ), this, SLOT( showPatchDialog() ) );

	m_patchDialogButton->setToolTip(tr("Choose patch"));

	// LCDs
	m_bankNumLcd = new LcdSpinBox( 3, "21pink", this );
	m_bankNumLcd->move( 111, 150 );

	m_patchNumLcd = new LcdSpinBox( 3, "21pink", this );
	m_patchNumLcd->move( 161, 150 );

	// Next row
	m_filenameLabel = new QLabel( this );
	m_filenameLabel->setGeometry( 61, 70, 156, 14 );
	m_patchLabel = new QLabel( this );
	m_patchLabel->setGeometry( 61, 94, 156, 14 );

	// Gain
	m_gainKnob = new gigKnob( this );
	m_gainKnob->setHintText( tr( "Gain:" ) + " ", "" );
	m_gainKnob->move( 32, 140 );

	setAutoFillBackground( true );
	QPalette pal;
	pal.setBrush( backgroundRole(), PLUGIN_NAME::getIconPixmap( "artwork" ) );
	setPalette( pal );

	updateFilename();
}




void GigInstrumentView::modelChanged()
{
	auto k = castModel<GigInstrument>();
	m_bankNumLcd->setModel( &k->m_bankNum );
	m_patchNumLcd->setModel( &k->m_patchNum );

	m_gainKnob->setModel( &k->m_gain );

	connect( k, SIGNAL( fileChanged() ), this, SLOT( updateFilename() ) );
	connect( k, SIGNAL( fileLoading() ), this, SLOT( invalidateFile() ) );

	updateFilename();
}




void GigInstrumentView::updateFilename()
{
	auto i = castModel<GigInstrument>();
	QFontMetrics fm( m_filenameLabel->font() );
	QString file = i->m_filename.endsWith( ".gig", Qt::CaseInsensitive ) ?
			i->m_filename.left( i->m_filename.length() - 4 ) :
			i->m_filename;
	// A file that could not be opened leaves the player with no name at all, so
	// say that the load failed and keep the reason in the tooltip instead of
	// showing a blank name (cluster new-p23-106).
	if( !i->lastLoadFailure().isEmpty() )
	{
		file = tr( "load failed" );
	}
	m_filenameLabel->setText( fm.elidedText( file, Qt::ElideLeft, m_filenameLabel->width() ) );
	m_filenameLabel->setToolTip( i->lastLoadFailure() );

	m_patchDialogButton->setEnabled( !i->m_filename.isEmpty() );

	updatePatchName();
	update();
}




void GigInstrumentView::updatePatchName()
{
	auto i = castModel<GigInstrument>();
	QFontMetrics fm( font() );
	QString patch = i->getCurrentPatchName();
	m_patchLabel->setText( fm.elidedText( patch, Qt::ElideLeft, m_patchLabel->width() ) );

	update();
}




void GigInstrumentView::invalidateFile()
{
	m_patchDialogButton->setEnabled( false );
}




void GigInstrumentView::showFileDialog()
{
	auto k = castModel<GigInstrument>();

	FileDialog ofd( nullptr, tr( "Open GIG file" ) );
	ofd.setFileMode( FileDialog::ExistingFiles );

	QStringList types;
	types << tr( "GIG Files (*.gig)" );
	ofd.setNameFilters( types );

	if( k->m_filename != "" )
	{
		QString f = PathUtil::toAbsolute( k->m_filename );
		ofd.setDirectory( QFileInfo( f ).absolutePath() );
		ofd.selectFile( QFileInfo( f ).fileName() );
	}
	else
	{
		ofd.setDirectory( ConfigManager::inst()->gigDir() );
	}

	m_fileDialogButton->setEnabled( false );

	if( ofd.exec() == QDialog::Accepted && !ofd.selectedFiles().isEmpty() )
	{
		QString f = ofd.selectedFiles()[0];

		if( f != "" )
		{
			k->openFile( f );
			Engine::getSong()->setModified();

			// The player looks the same whether the file failed or none was
			// picked, so a file the user chose that cannot be opened is told
			// to them here, where they asked for it (cluster new-p23-106).
			if( !k->lastLoadFailure().isEmpty() )
			{
				QMessageBox::warning( this, tr( "Open GIG file" ), k->lastLoadFailure() );
			}
		}
	}

	m_fileDialogButton->setEnabled( true );
}




void GigInstrumentView::showPatchDialog()
{
	auto k = castModel<GigInstrument>();
	PatchesDialog pd( this );

	// Take a reference on the published state, so that the file cannot be
	// deleted while the dialog is open.
	k->m_fileReaders.fetch_add( 1, std::memory_order_seq_cst );
	GigFileState * state = k->m_fileState.load( std::memory_order_seq_cst );
	GigInstance * instance = state != nullptr ? state->instance : nullptr;

	pd.setup( instance, 1, k->instrumentTrack()->name(), &k->m_bankNum, &k->m_patchNum, m_patchLabel );
	pd.exec();

	k->m_fileReaders.fetch_sub( 1, std::memory_order_seq_cst );
}


} // namespace gui


// Store information related to playing a sample from the GIG file
//
// A voice is built before the audio thread starts, so that attaching a
// sample to it on the audio thread neither allocates nor frees. The
// resampler and the two frame buffers belong to the voice.
GigSample::GigSample()
	: sample(nullptr)
	, region(nullptr)
	, attenuation(0.0f)
	, pos(0)
	, pitchtrack(false)
	, m_resampler(AudioResampler::Mode::Linear, DEFAULT_CHANNELS)
	, sampleFreq(0)
	, freqFactor(1)
{
}




// Attaches a sample to this voice. This does exactly what the old GigSample
// constructor did, except that the resampler is reset instead of being built
// from scratch: a reset converter behaves like a fresh one.
void GigSample::attach( gig::Sample* pSample, gig::DimensionRegion* pDimRegion, float attenuation,
		float desiredFreq )
{
	sample = pSample;
	region = pDimRegion;
	this->attenuation = attenuation;
	pos = 0;
	pitchtrack = false;
	sampleFreq = 0;
	freqFactor = 1;
	m_sourceBufferView = std::span<SampleFrame>();
	m_mixBufferView = std::span<SampleFrame>();
	m_resampler.reset();

	if( sample != nullptr && region != nullptr )
	{
		// Calculate note pitch and frequency factor only if we're actually
		// going to be changing the pitch of the notes
		if( region->PitchTrack == true )
		{
			// Calculate what frequency the provided sample is
			sampleFreq = 440.0f * std::exp2((region->UnityNote - 69 - region->FineTune * 0.01) / 12.0f);
			freqFactor = sampleFreq / desiredFreq;
		}

		// The sample rate we pass in is affected by how we are going to be
		// resampling the note so that a 1.5 second release ends up being 1.5
		// seconds after resampling
		adsr = ADSR( region, sample->SamplesPerSecond / freqFactor );
	}
	else
	{
		adsr = ADSR();
	}
}

ADSR::ADSR()
	: preattack( 0 ), attack( 0 ), decay1( 0 ), decay2( 0 ), infiniteSustain( false ),
	  sustain( 0 ), release( 0 ),
	  amplitude( 0 ), isAttack( true ), isRelease( false ), isDone( false ),
	  attackPosition( 0 ), attackLength( 0 ), decayLength( 0 ),
	  releasePosition( 0 ), releaseLength( 0 )
{
}




// Create the ADSR envelope from the settings in the GIG file
ADSR::ADSR( gig::DimensionRegion * region, int sampleRate )
	: preattack( 0 ), attack( 0 ), decay1( 0 ), decay2( 0 ), infiniteSustain( false ),
	  sustain( 0 ), release( 0 ),
	  amplitude( 0 ), isAttack( true ), isRelease( false ), isDone( false ),
	  attackPosition( 0 ), attackLength( 0 ), decayLength( 0 ),
	  releasePosition( 0 ), releaseLength( 0 )
{
	if( region != nullptr )
	{
		// Parameters from GIG file
		preattack = 1.0 * region->EG1PreAttack / 1000; // EG1PreAttack is 0-1000 permille
		attack = region->EG1Attack;
		decay1 = region->EG1Decay1;
		decay2 = region->EG1Decay2;
		infiniteSustain = region->EG1InfiniteSustain;
		sustain = 1.0 * region->EG1Sustain / 1000; // EG1Sustain is 0-1000 permille
		release = region->EG1Release;

		// Simple ADSR using positions in sample
		amplitude = preattack;
		attackLength = attack * sampleRate;
		decayLength = decay1 * sampleRate; // TODO: ignoring decay2 for now
		releaseLength = release * sampleRate;

		// If there is no attack or decay, start at the sustain amplitude
		if( attackLength == 0 && decayLength == 0 )
		{
			amplitude = sustain;
		}
		// If there is no attack, start at the full amplitude
		else if( attackLength == 0 )
		{
			amplitude = 1.0;
		}
	}
}




// Next time we get the amplitude, we'll be releasing the note
void ADSR::keyup()
{
	isRelease = true;
}




// Can we delete the sample now?
bool ADSR::done()
{
	return isDone;
}




// Return the current amplitude and increment internal positions
float ADSR::value()
{
	float currentAmplitude = amplitude;

	// If we're done, don't output any signal
	if( isDone == true )
	{
		return 0;
	}
	// If we're still in the attack phase, release from the current volume
	// instead of jumping to the sustain volume and fading out
	else if( isAttack == true && isRelease == true )
	{
		sustain = amplitude;
		isAttack = false;
	}

	// If we're in the attack phase, start at the preattack amplitude and
	// increase to the full before decreasing to sustain
	if( isAttack == true )
	{
		if( attackPosition < attackLength )
		{
			amplitude = preattack + ( 1.0 - preattack ) / attackLength * attackPosition;
		}
		else if( attackPosition < attackLength + decayLength )
		{
			amplitude = 1.0 - ( 1.0 - sustain ) / decayLength * ( attackPosition - attackLength );
		}
		else
		{
			isAttack = false;
		}

		++attackPosition;
	}
	// If we're in the sustain phase, decrease from sustain to zero
	else if( isRelease == true )
	{
		// Maybe not the best way of doing this, but it appears to be about right
		// Satisfies f(0) = sustain and f(releaseLength) = very small
		amplitude = (sustain + 1e-3) * std::exp(-5.0f / releaseLength * releasePosition) - 1e-3;

		// Don't have an infinite exponential decay
		if( amplitude <= 0 || releasePosition >= releaseLength )
		{
			amplitude = 0;
			isDone = true;
		}

		++releasePosition;
	}

	return currentAmplitude;
}




// Increment internal positions a certain number of times
void ADSR::inc( f_cnt_t num )
{
	for( f_cnt_t i = 0; i < num; ++i )
	{
		value();
	}
}




extern "C"
{

// necessary for getting instance out of shared lib
PLUGIN_EXPORT Plugin * lmms_plugin_main( Model *m, void * )
{
	return new GigInstrument( static_cast<InstrumentTrack *>( m ) );
}

}


} // namespace lmms

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif
