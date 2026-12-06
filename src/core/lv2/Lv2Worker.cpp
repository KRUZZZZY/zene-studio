/*
 * Lv2Worker.cpp - Lv2Worker implementation
 *
 * Copyright (c) 2022-2022 Johannes Lorenz <jlsf2013$users.sourceforge.net, $=@>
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

#include "Lv2Worker.h"

#include <algorithm>
#include <cassert>
#include <cstring>

#include "AudioEngineWorkerThread.h"
#include "CrashReporter.h"

#ifdef LMMS_HAVE_LV2



namespace lmms
{

namespace
{

//! Depth of inline work() calls on THIS thread. A response must go straight to
//! run() only when it comes from work() running inline in the caller (offline
//! render); work() queued to the worker thread must queue its response for
//! emitResponses() on the audio thread instead. Thread-local because the same
//! instance may be inline-worked by its render thread and queued-worked by its
//! worker thread.
thread_local unsigned s_inlineWorkDepth = 0;
//! Depth of queued work() calls on THIS thread (the worker thread). A nested
//! schedule_work() from inside work() must queue, not try to take the work lock
//! this thread already holds.
thread_local unsigned s_queuedWorkDepth = 0;

struct InlineWorkScope
{
	InlineWorkScope() noexcept { ++s_inlineWorkDepth; }
	~InlineWorkScope() noexcept { --s_inlineWorkDepth; }
	InlineWorkScope(const InlineWorkScope&) = delete;
	InlineWorkScope& operator=(const InlineWorkScope&) = delete;
};

struct QueuedWorkScope
{
	QueuedWorkScope() noexcept { ++s_queuedWorkDepth; }
	~QueuedWorkScope() noexcept { --s_queuedWorkDepth; }
	QueuedWorkScope(const QueuedWorkScope&) = delete;
	QueuedWorkScope& operator=(const QueuedWorkScope&) = delete;
};

//! Copies @a count bytes out of a ring-buffer read/peak sequence to @a dest,
//! following the wrap at the buffer end.
//! The vendored seq_base::copy() sizes its first segment with
//! ringbuffer.cpp's read_space_1(), which returns the whole range whenever
//! read_ptr + range does not overflow and never clamps at the buffer end, so a
//! sequence that wraps is read past the data it holds and its wrapped part is
//! never read. A sequence already exposes both ends - second_half_ptr() is the
//! start of the ring and first_half_ptr() the read position - and the reader
//! knows the ring length, so both runs are copied here exactly.
template<typename Sequence>
void copySequence(const Sequence& seq, std::size_t count, std::size_t ringSize,
	char* dest)
{
	const char* const ringStart = seq.second_half_ptr();
	const std::size_t offset =
		static_cast<std::size_t>(seq.first_half_ptr() - ringStart);
	const std::size_t firstRun = std::min(count, ringSize - offset);
	std::memcpy(dest, ringStart + offset, firstRun);
	if(firstRun < count) { std::memcpy(dest + firstRun, ringStart, count - firstRun); }
}

} // namespace


// static wrappers

static LV2_Worker_Status
staticWorkerRespond(LV2_Worker_Respond_Handle handle,
	uint32_t size, const void* data)
{
	Lv2Worker* worker = static_cast<Lv2Worker*>(handle);
	return worker->respond(size, data);
}




std::size_t Lv2Worker::bufferSize() const
{
	// ardour uses this fixed size for ALSA:
	return 8192 * 4;
	// for jack, they use 4 * jack_port_type_get_buffer_size (..., JACK_DEFAULT_MIDI_TYPE)
	// (possible extension for AudioDevice)
}




Lv2Worker::Lv2Worker(Semaphore* commonWorkLock, bool threaded) :
	m_threaded(threaded),
	m_response(bufferSize()),
	m_requests(bufferSize()),
	m_responses(bufferSize()),
	m_requestsReader(m_requests),
	m_responsesReader(m_responses),
	m_sem(0),
	m_workLock(commonWorkLock)
{
	m_scheduleFeature.handle = static_cast<LV2_Worker_Schedule_Handle>(this);
	m_scheduleFeature.schedule_work = [](LV2_Worker_Schedule_Handle handle,
		uint32_t size, const void* data) -> LV2_Worker_Status
		{
			Lv2Worker* worker = static_cast<Lv2Worker*>(handle);
			return worker->scheduleWork(size, data);
		};

	// The worker thread always exists. A render-only worker (threaded == false)
	// still needs it: its inline path is legal only while a deterministic offline
	// render is running. AudioDummy paces renderNextPeriod() in real time without
	// that flag, and work() must stay off that thread. Starting it lazily on the
	// first such request is not an option - it would allocate on the audio thread.
	m_thread = std::thread([](Lv2Worker* self)
	{
		crashreporter::installAlternateStackForCurrentThread();
		self->workerFunc();
	}, this);


	m_requests.mlock();
	m_responses.mlock();
}




void Lv2Worker::setHandle(LV2_Handle handle)
{
	assert(handle);
	m_handle = handle;
}




void Lv2Worker::setInterface(const LV2_Worker_Interface* newInterface)
{
	assert(newInterface);
	m_interface = newInterface;
}




Lv2Worker::~Lv2Worker()
{
	m_exit = true;
	m_sem.post();
	m_thread.join();
}




// Let the worker send responses to the audio thread
LV2_Worker_Status Lv2Worker::respond(uint32_t size, const void* data)
{
	if(s_inlineWorkDepth == 0)
	{
		// A reply is one record: a size header followed by exactly that many
		// payload bytes. The header and the payload are queued with separate
		// writes (and a record that wraps the buffer end is published by the
		// ring buffer in two halves), so emitResponses() must tolerate the
		// moment in which only part of a record is there - but a record the
		// producer cannot complete must never be queued at all, because nothing
		// would ever complete it.
		if(size && !data) { return LV2_WORKER_ERR_UNKNOWN; }
		if(m_responses.free() < sizeof(size) + size)
		{
			return LV2_WORKER_ERR_NO_SPACE;
		}
		else
		{
			m_responses.write((const char*)&size, sizeof(size));
			if(size) { m_responses.write((const char*)data, size); }
		}
	}
	else
	{
		assert(m_handle);
		assert(m_interface);
		m_interface->work_response(m_handle, size, data);
	}
	return LV2_WORKER_SUCCESS;
}


#ifdef LMMS_TESTING
bool Lv2Worker::queueResponseBytesForTesting(const char* bytes, std::size_t count)
{
	if(m_responses.free() < count) { return false; }
	return m_responses.write(bytes, count) == count;
}
#endif




// Let the worker receive work from the audio thread and "work" on it
void Lv2Worker::workerFunc()
{
	std::vector<char> buf;
	uint32_t size;
	while (true) {
		m_sem.wait();
		if (m_exit) { break; }

		const std::size_t readSpace = m_requestsReader.read_space();
		if (readSpace <= sizeof(size)) { continue; } // (should not happen)

		// Same record layout as a reply, and the same wrap at the buffer end.
		const std::size_t ringSize = m_requestsReader.get_size();
		copySequence(m_requestsReader.peak(sizeof(size)), sizeof(size),
			ringSize, (char*)&size);
		assert(size <= readSpace - sizeof(size));
		if(size > buf.size()) { buf.resize(size); }
		m_requestsReader.read(sizeof(size));
		if(size)
		{
			const auto payload = m_requestsReader.read(size);
			copySequence(payload, size, ringSize, buf.data());
		}

		assert(m_handle);
		assert(m_interface);
		m_workLock->wait();
		QueuedWorkScope queuedScope;
		m_interface->work(m_handle, staticWorkerRespond, this, size, buf.data());
		m_workLock->post();
	}
}




// Let the audio thread schedule work for the worker
LV2_Worker_Status Lv2Worker::scheduleWork(uint32_t size, const void *data)
{
	// Inline execution is allowed only for the render-only worker AND only while
	// an offline (deterministic) render is running, where the LV2 Worker
	// specification permits immediate execution and there is no real-time
	// deadline. AudioDummy's paced renderNextPeriod() runs with that flag off, so
	// its schedule_work() queues to the worker thread below like live playback.
	const bool inlineWork = !m_threaded
		&& s_inlineWorkDepth == 0
		&& s_queuedWorkDepth == 0
		&& AudioEngineWorkerThread::deterministicProcessing();
	if (inlineWork)
	{
		assert(m_handle);
		assert(m_interface);
		// Execute work immediately in this (offline render) thread
		m_workLock->wait();
		InlineWorkScope inlineScope;
		m_interface->work(m_handle, staticWorkerRespond, this, size, data);
		m_workLock->post();
	}
	else
	{
		if(m_requests.free() < sizeof(size) + size)
		{
			return LV2_WORKER_ERR_NO_SPACE;
		}
		else
		{
			// Schedule a request to be executed by the worker thread
			m_requests.write((const char*)&size, sizeof(size));
			if(size && data) { m_requests.write((const char*)data, size); }
			m_sem.post();
		}
	}

	return LV2_WORKER_SUCCESS;
}




// Let the audio thread read incoming worker responses, and process it
void Lv2Worker::emitResponses()
{
	// A reply is one record: a size header followed by that many payload bytes.
	// respond() queues the two pieces with separate writes and the ring buffer
	// publishes a record that wraps in two halves, so the header can be visible
	// while its payload is not all there yet. Consume a record only once its
	// whole declared payload has been published: read earlier, the plug-in gets
	// stale bytes, and consuming the header before its payload would also leave
	// the read pointer in the middle of a record.
	const std::size_t ringSize = m_responsesReader.get_size();
	assert(m_handle);
	assert(m_interface);
	for (;;)
	{
		uint32_t size = 0;
		const std::size_t readSpace = m_responsesReader.read_space();
		if (readSpace < sizeof(size)) { break; }
		copySequence(m_responsesReader.peak(sizeof(size)), sizeof(size),
			ringSize, (char*)&size);
		if (readSpace < sizeof(size) + size) { break; }

		// Consuming sequences advance the read pointer when they go out of scope.
		m_responsesReader.read(sizeof(size));
		if(size)
		{
			const auto payload = m_responsesReader.read(size);
			copySequence(payload, size, ringSize, m_response.data());
		}
		m_interface->work_response(m_handle, size, m_response.data());
	}
}


} // namespace lmms

#endif // LMMS_HAVE_LV2
