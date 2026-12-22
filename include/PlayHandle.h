/*
 * PlayHandle.h - base class PlayHandle - core of rendering engine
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

#ifndef LMMS_PLAY_HANDLE_H
#define LMMS_PLAY_HANDLE_H

#include <QList>
#include <QVector>
#include <QMutex>
#include <array>
#include <span>
#include <vector>

#include "lmms_export.h"

#include "Flags.h"
#include "ThreadableJob.h"
#include "LmmsTypes.h"
#include "SampleFrame.h"

class QThread;

namespace lmms
{

class Track;
class AudioBusHandle;
class SampleFrame;
class SynthesisLoad;

class LMMS_EXPORT PlayHandle : public ThreadableJob
{
public:
	enum class Type
	{
		NotePlayHandle = 0x01,
		InstrumentPlayHandle = 0x02,
		SamplePlayHandle = 0x04,
		PresetPreviewHandle = 0x08,
		//! R2.1: a sample track's input monitor (InputMonitor.h) - persistent, like an
		//! instrument's own handle: the song-stop clear keeps it.
		InputMonitorHandle = 0x10,
		//! WF-055: a sample track's launcher-cell renderer (SessionAudioCells.h) - persistent too.
		SessionCellHandle = 0x20
	} ;
	using Types = Flags<Type>;

	constexpr static std::size_t MaxNumber = 1024;

	//! Frames of period buffer a handle holds inline, so constructing one on the audio thread allocates nothing. The
	//! engine's period never exceeds AudioEngine.h's DEFAULT_BUFFER_SIZE (checked in PlayHandle.cpp); a longer
	//! period (a test may ask for one) falls back to a heap buffer.
	constexpr static f_cnt_t InlineBufferFrames = 256;

	PlayHandle( const Type type, f_cnt_t offset = 0 );

	PlayHandle & operator = ( PlayHandle & p )
	{
		m_type = p.m_type;
		m_offset = p.m_offset;
		m_affinity = p.m_affinity;
		m_usesBuffer = p.m_usesBuffer;
		m_audioBusHandle = p.m_audioBusHandle;
		return *this;
	}

	virtual ~PlayHandle();

	virtual bool affinityMatters() const
	{
		return false;
	}

	//! True when the handle's owner frees it: the engine then drops its reference without deleting it. Must not
	//! allocate, lock or block (called on the render path).
	virtual bool handOverToOwner() noexcept
	{
		return false;
	}

	const QThread* affinity() const
	{
		return m_affinity;
	}

	Type type() const
	{
		return m_type;
	}

	// required for ThreadableJob
	void doProcessing() override;

	bool requiresProcessing() const override
	{
		return !isFinished();
	}

	void lock()
	{
		m_processingLock.lock();
	}
	void unlock()
	{
		m_processingLock.unlock();
	}
	bool tryLock()
	{
		return m_processingLock.tryLock();
	}
	virtual void play(std::span<SampleFrame> buffer) = 0;
	virtual bool isFinished() const = 0;

	// returns the frameoffset at the start of the playhandle,
	// ie. how many empty frames should be inserted at the start of the first period
	f_cnt_t offset() const
	{
		return m_offset;
	}

	void setOffset( f_cnt_t _offset )
	{
		m_offset = _offset;
	}


	virtual bool isFromTrack( const Track * _track ) const = 0;

	//! Q050-074.1: the instrument track's synthesis meter this handle's rendering counts toward, or
	//! nullptr for a handle that synthesises for no instrument track (samples, previews, monitors).
	virtual SynthesisLoad* synthesisLoad() noexcept { return nullptr; }

	bool usesBuffer() const
	{
		return m_usesBuffer;
	}
	
	void setUsesBuffer( const bool b )
	{
		m_usesBuffer = b;
	}
	
	AudioBusHandle* audioBusHandle()
	{
		return m_audioBusHandle;
	}
	
	void setAudioBusHandle(AudioBusHandle* busHandle)
	{
		m_audioBusHandle = busHandle;
	}
	
	void releaseBuffer();
	
	std::span<SampleFrame> buffer();

private:
	Type m_type;
	f_cnt_t m_offset;
	QThread* m_affinity;
	QMutex m_processingLock;
	// The buffer() view points into this object (the inline storage or the overflow vector), so the handle is not
	// copyable: QMutex already deletes the copy constructor, and operator= above copies no buffer state.
	std::array<SampleFrame, InlineBufferFrames> m_playHandleStorage{};
	std::vector<SampleFrame> m_playHandleOverflow;	// only filled for a period longer than InlineBufferFrames
	std::span<SampleFrame> m_playHandleBuffer;
	bool m_bufferReleased;
	bool m_usesBuffer;
	AudioBusHandle* m_audioBusHandle{nullptr};
} ;

#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
using PlayHandleList = QList<PlayHandle*>;
#else
// The render paths reserve this list on the main thread and append without growing on the audio thread
// (AudioEngine/AudioBusHandle: capacity()). Qt 5's QList has no capacity() and can reallocate on append
// after a front erase; QVector is contiguous and exact on Qt 5 (on Qt 6 QVector is QList).
using PlayHandleList = QVector<PlayHandle*>;
#endif
using ConstPlayHandleList = QList<const PlayHandle*>;

LMMS_DECLARE_OPERATORS_FOR_FLAGS(PlayHandle::Type)

} // namespace lmms

#endif // LMMS_PLAY_HANDLE_H
