/*
 * Lv2Worker.h - Lv2Worker class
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

#ifndef LV2WORKER_H
#define LV2WORKER_H

#include "lmmsconfig.h"

#ifdef LMMS_HAVE_LV2

#include <lv2/worker/worker.h>
#include <thread>
#include <vector>

#include "LocklessRingBuffer.h"
#include "LmmsSemaphore.h"

namespace lmms
{

/**
	Worker container
*/
class Lv2Worker
{
public:
	// CTOR/DTOR/feature access
	//! @param threaded true: always queue work() to the worker thread (live
	//!        playback). false: the render-only mode, which runs work() inline
	//!        only while an offline (deterministic) render is active and queues
	//!        it otherwise. The worker thread always exists, so scheduling from
	//!        a real-time thread never has to allocate or start one.
	Lv2Worker(Semaphore* commonWorkLock, bool threaded);
	~Lv2Worker();
	void setHandle(LV2_Handle handle);
	void setInterface(const LV2_Worker_Interface* newInterface);
	LV2_Worker_Schedule* feature() { return &m_scheduleFeature; }

	// public API
	void emitResponses();
	void notifyPluginThatRunFinished()
	{
		// A plug-in may ask for the scheduler and offer no worker interface.
		if(m_interface && m_interface->end_run) { m_interface->end_run(m_handle); }
	}

	// to be called only by static functions
	LV2_Worker_Status scheduleWork(uint32_t size, const void* data);
	LV2_Worker_Status respond(uint32_t size, const void* data);

#ifdef LMMS_TESTING
	//! Test seam (cluster new-p20-63): queue raw reply bytes into the response
	//! ring buffer through the producer's own write path, so a regression can
	//! publish a reply's size header, stop there - the state a preempted worker
	//! thread is in - and publish the payload afterwards. Returns false when the
	//! bytes do not fit. Compiled out of the shipped build.
	bool queueResponseBytesForTesting(const char* bytes, std::size_t count);
	//! Test seam: the response ring size, so a regression can position the
	//! writer at a chosen offset for a header or a payload that wraps the end.
	std::size_t responseBufferSizeForTesting() const { return bufferSize(); }
#endif

private:
	// functions
	void workerFunc();
	std::size_t bufferSize() const;  //!< size of internal buffers

	// parameters
	const bool m_threaded;  //!< never execute work() inline (live audio thread)
	const LV2_Worker_Interface* m_interface = nullptr;
	LV2_Handle m_handle = nullptr;
	LV2_Worker_Schedule m_scheduleFeature;

	// threading/synchronization
	std::thread m_thread;
	std::vector<char> m_response;  //!< buffer where single requests from m_requests are unpacked
	LocklessRingBuffer<char> m_requests, m_responses;  //!< ringbuffer to queue multiple requests
	LocklessRingBufferReader<char> m_requestsReader, m_responsesReader;
	std::atomic<bool> m_exit = false;  //!< Whether the worker function should keep looping
	Semaphore m_sem;
	Semaphore* m_workLock;
};


} // namespace lmms

#endif // LMMS_HAVE_LV2

#endif // LV2WORKER_H

