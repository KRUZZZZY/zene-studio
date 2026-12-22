/*
 * RubberBandStretch.cpp - the optional Rubber Band time stretch (include/RubberBandStretch.h)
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

#include "RubberBandStretch.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

#include "CrashReporter.h"
#include "lmmsconfig.h"

#ifdef LMMS_HAVE_RUBBERBAND
#include <rubberband/RubberBandStretcher.h>
#else
// Without the library the voice is never constructed (the pool holds none), but
// its unique_ptr member still needs a complete type to be destroyed.
namespace RubberBand
{
class RubberBandStretcher {};
} // namespace RubberBand
#endif

namespace lmms
{

namespace
{

//! Set by release() on any thread, taken by the recycler: "some voice is dirty".
std::atomic<bool> s_dirtyPending{false};

//! Voices constructed and not yet destroyed (RubberBandVoice::liveVoices()).
std::atomic<int> s_liveVoices{0};

/*! The band a time ratio is trusted in, measured on the R3 real-time engine fed
 *  in MaxBlock blocks (RubberBandVoice::render). It renders cleanly while the
 *  ratio stays below about sourceRate/86: above that it logs "ideal inhop <
 *  minimum" from the audio thread, and from 1e5 it grows its own output buffer,
 *  which is an allocation. On the fast side it renders cleanly while the ratio
 *  stays above about the reciprocal of sourceRate/21, and below that it grows
 *  the same buffer. Both bounds here sit a factor of 1.5 to 4 inside those
 *  measured limits at every rate from 8 kHz to 192 kHz, and they cover the
 *  slowest rate the clip path can ask for (clipSpeedAt never goes below 1/32). */
constexpr double SlowRatioSpan = 128.0; //!< time ratio at most sourceRate / this
constexpr double FastRatioSpan = 64.0;  //!< time ratio at least this / sourceRate

//! The slowest and fastest rate (source frames per output frame) a voice built
//! at \a sourceRate is rendered at. 1.0 is always inside, so the fallback rate
//! and every ordinary speed pass through untouched. Only render()'s
//! Rubber Band branch calls these, so a build without the library leaves them
//! unused - [[maybe_unused]] keeps such a -Werror build compiling (the CI's
//! linux-arm64 job: WANT_RUBBERBAND=OFF, USE_WERROR=ON).
[[maybe_unused]] double slowestSpeed(int sourceRate)
{
	return std::min(1.0, SlowRatioSpan / static_cast<double>(std::max(sourceRate, 1)));
}

[[maybe_unused]] double fastestSpeed(int sourceRate)
{
	return std::max(1.0, static_cast<double>(std::max(sourceRate, 1)) / FastRatioSpan);
}

} // namespace

/*! The one thread that resets released voices, so the audio thread never pays
 *  for Rubber Band's allocating reset(). It polls a single atomic flag: a
 *  release is one store, never a lock or a wake-up syscall. The pool registry
 *  lock is taken only here and by pool construction/destruction (control
 *  thread), never by a claim or a release. */
class RubberBandRecycler
{
public:
	static RubberBandRecycler& instance()
	{
		static RubberBandRecycler recycler;
		return recycler;
	}

	void add(RubberBandPool* pool)
	{
		std::lock_guard lock(m_mutex);
		m_pools.push_back(pool);
		if (!m_thread.joinable())
		{
			// sigaltstack() is per-thread: resetting a voice can overflow the
			// recycler's ordinary stack, so register before run() can do it.
			m_thread = std::thread([this]
			{
				crashreporter::installAlternateStackForCurrentThread();
				run();
			});
		}
	}

	/*! Takes \a pool out of the registry, and adopts every voice of it a play
	 *  handle still holds (cluster new-p9-398): a handle's claim outlives the
	 *  pool - a retired handle waits for a control tick before its destructor
	 *  releases the voice - so a claimed voice is freed here once released, never
	 *  with its pool. The rest die with the pool. Control thread, as the pool's
	 *  destruction is; no claim can race it, the pool being unreachable by now. */
	void remove(RubberBandPool* pool)
	{
		std::lock_guard lock(m_mutex);
		m_pools.erase(std::remove(m_pools.begin(), m_pools.end(), pool), m_pools.end());
		for (auto& voice : pool->m_voices)
		{
			if (voice && voice->m_state.load(std::memory_order_acquire) == RubberBandVoice::InUse)
			{
				m_orphans.push_back(std::move(voice));
			}
		}
	}

	void recycleAll()
	{
		s_dirtyPending.exchange(false, std::memory_order_acquire);
		std::lock_guard lock(m_mutex);
		recycleLocked();
	}

private:
	RubberBandRecycler() = default;
	~RubberBandRecycler()
	{
		{
			std::lock_guard lock(m_mutex);
			m_stop = true;
		}
		m_wake.notify_all();
		if (m_thread.joinable()) { m_thread.join(); }
	}

	void run()
	{
		std::unique_lock lock(m_mutex);
		while (!m_stop)
		{
			m_wake.wait_for(lock, std::chrono::milliseconds(4));
			if (m_stop) { break; }
			if (!s_dirtyPending.exchange(false, std::memory_order_acquire)) { continue; }
			recycleLocked();
		}
	}

	//! Resets the registered pools' dirty voices and frees the released orphans. Holds m_mutex.
	void recycleLocked()
	{
		for (RubberBandPool* pool : m_pools) { pool->recycleDirty(); }
		// release() is the holder's last touch of the voice, so a voice past InUse is free to go.
		m_orphans.erase(std::remove_if(m_orphans.begin(), m_orphans.end(), [](const auto& voice)
			{ return voice->m_state.load(std::memory_order_acquire) != RubberBandVoice::InUse; }),
			m_orphans.end());
	}

	std::mutex m_mutex;
	std::condition_variable m_wake;
	std::vector<RubberBandPool*> m_pools;
	//! Voices whose pool is gone while a handle still held them; freed once released.
	std::vector<std::unique_ptr<RubberBandVoice>> m_orphans;
	std::thread m_thread;
	bool m_stop = false;
};




RubberBandVoice::RubberBandVoice(int sourceRate, WarpStretchMode mode)
{
	s_liveVoices.fetch_add(1, std::memory_order_relaxed);
	m_sourceRate = std::max(sourceRate, 1);
#ifdef LMMS_HAVE_RUBBERBAND
	using RB = RubberBand::RubberBandStretcher;
	// R3 ("finer") in real-time mode: the engine whose steady state was measured
	// allocation-free. Channels together keeps the stereo image; the rate given
	// is the source's, which only tunes the engine's frequency bands.
	//
	// Q050-036: the two personalities the R3 engine actually has (its
	// transients/phase/long-window options are R2-only and render identically
	// here, measured): Beats restricts the engine to its single SHORT window -
	// the crispest timing, at some spectral cost - and Complex is the full
	// multi-resolution scheme, the settings the mode has always rendered. The
	// option is fixed here rather than set later: Rubber Band's window option
	// may reallocate when changed, and begin() runs on the audio thread.
	int options = RB::OptionProcessRealTime | RB::OptionEngineFiner | RB::OptionChannelsTogether;
	if (mode == WarpStretchMode::Beats) { options |= RB::OptionWindowShort; }
	m_stretcher = std::make_unique<RB>(static_cast<size_t>(m_sourceRate), 2, options);
	m_stretcher->setMaxProcessSize(MaxBlock);
#else
	(void) sourceRate; (void) mode;
#endif
}

RubberBandVoice::~RubberBandVoice()
{
	s_liveVoices.fetch_sub(1, std::memory_order_relaxed);
}

int RubberBandVoice::liveVoices() noexcept
{
	return s_liveVoices.load(std::memory_order_relaxed);
}

void RubberBandVoice::begin(double pitchScale, double formantScale) noexcept
{
	m_pitchScale = pitchScale > 0.0 ? pitchScale : 1.0;
	m_formantScale = formantScale > 0.0 ? formantScale : 0.0;
	m_started = false;
	m_sourcePos = 0.0;
	m_feedPos = 0;
	m_toDiscard = 0;
}

void RubberBandVoice::start(double timeRatio) noexcept
{
#ifdef LMMS_HAVE_RUBBERBAND
	m_stretcher->setPitchScale(m_pitchScale);
	// ED-153: formants kept (and scaled), or following the pitch as before.
	m_stretcher->setFormantOption(m_formantScale > 0.0 ? RubberBand::RubberBandStretcher::OptionFormantPreserved
		: RubberBand::RubberBandStretcher::OptionFormantShifted);
	m_stretcher->setFormantScale(m_formantScale);
	m_stretcher->setTimeRatio(timeRatio);
	m_timeRatio = timeRatio;
	// The documented real-time start: the preferred pad of silence goes in, and
	// the start delay's worth of output is dropped, so output frame 0 is source
	// frame 0 and a Rubber Band clip lands on the same timeline as a WSOLA one.
	std::fill(m_inLeft.begin(), m_inLeft.end(), 0.0f);
	std::fill(m_inRight.begin(), m_inRight.end(), 0.0f);
	const float* in[2] = { m_inLeft.data(), m_inRight.data() };
	auto pad = static_cast<std::int64_t>(m_stretcher->getPreferredStartPad());
	while (pad > 0)
	{
		const auto n = static_cast<size_t>(std::min<std::int64_t>(pad, MaxBlock));
		m_stretcher->process(in, n, false);
		pad -= static_cast<std::int64_t>(n);
	}
	m_toDiscard = static_cast<std::int64_t>(m_stretcher->getStartDelay());
#else
	(void) timeRatio;
#endif
	m_started = true;
}

void RubberBandVoice::feed(const SampleFrame* src, f_cnt_t srcFrames, int frames) noexcept
{
#ifdef LMMS_HAVE_RUBBERBAND
	for (int i = 0; i < frames; ++i)
	{
		const std::int64_t at = m_feedPos + i;
		const bool inside = at >= 0 && at < static_cast<std::int64_t>(srcFrames);
		m_inLeft[static_cast<std::size_t>(i)] = inside ? src[at].left() : 0.0f;
		m_inRight[static_cast<std::size_t>(i)] = inside ? src[at].right() : 0.0f;
	}
	const float* in[2] = { m_inLeft.data(), m_inRight.data() };
	m_stretcher->process(in, static_cast<size_t>(frames), false);
	m_feedPos += frames;
#else
	(void) src; (void) srcFrames; (void) frames;
#endif
}

f_cnt_t RubberBandVoice::render(const SampleFrame* src, f_cnt_t srcFrames, SampleFrame* dst,
	f_cnt_t dstFrames, double speed) noexcept
{
#ifdef LMMS_HAVE_RUBBERBAND
	if (!m_stretcher) { return 0; }
	/* An out-of-band rate is clamped into the band above, and the SAME rate
	 *  advances sourcePosition() below: the ratio the engine is given and the
	 *  cursor the caller reads have to describe one timeline. Unclamped, a tiny
	 *  positive rate is a time ratio of 1e300 - or infinity once the reciprocal
	 *  overflows - and Rubber Band drops the stretch and renders the source at
	 *  full speed while the cursor barely moves, and a huge one collapses the
	 *  ratio until the render stalls short of the block. Non-finite and
	 *  non-positive rates keep their 1.0 fallback. */
	const double validSpeed = std::isfinite(speed) && speed > 0.0
		? std::clamp(speed, slowestSpeed(m_sourceRate), fastestSpeed(m_sourceRate)) : 1.0;
	const double timeRatio = 1.0 / validSpeed;
	if (!m_started) { start(timeRatio); }
	else if (timeRatio != m_timeRatio)
	{
		m_stretcher->setTimeRatio(timeRatio);
		m_timeRatio = timeRatio;
	}

	f_cnt_t produced = 0;
	// A safety net against a stretcher that never yields, not a bound on the
	// render: at the fastest warp a period needs a few dozen feeds.
	int feeds = 0;
	while (produced < dstFrames && feeds < 4096)
	{
		const int available = m_stretcher->available();
		if (available > 0)
		{
			produced += drain(available, dst + produced, dstFrames - produced);
			continue;
		}
		const size_t required = m_stretcher->getSamplesRequired();
		feed(src, srcFrames, static_cast<int>(std::clamp<size_t>(required, 64, MaxBlock)));
		++feeds;
	}
	m_sourcePos += static_cast<double>(produced) * validSpeed;
	return produced;
#else
	(void) src; (void) srcFrames; (void) dst; (void) dstFrames; (void) speed;
	return 0;
#endif
}

f_cnt_t RubberBandVoice::drain(int available, SampleFrame* dst, f_cnt_t room) noexcept
{
#ifdef LMMS_HAVE_RUBBERBAND
	float* out[2] = { m_outLeft.data(), m_outRight.data() };
	// The start delay is output that precedes source frame 0: retrieved and dropped.
	if (m_toDiscard > 0)
	{
		const auto n = static_cast<size_t>(std::min<std::int64_t>(
			std::min<std::int64_t>(available, m_toDiscard), MaxBlock));
		m_stretcher->retrieve(out, n);
		m_toDiscard -= static_cast<std::int64_t>(n);
		return 0;
	}
	const auto n = static_cast<f_cnt_t>(std::min<std::int64_t>(
		std::min<std::int64_t>(available, room), MaxBlock));
	m_stretcher->retrieve(out, n);
	for (f_cnt_t i = 0; i < n; ++i) { dst[i] = SampleFrame(m_outLeft[i], m_outRight[i]); }
	return n;
#else
	(void) available; (void) dst; (void) room;
	return 0;
#endif
}

void RubberBandVoice::release() noexcept
{
	m_state.store(Dirty, std::memory_order_release);
	s_dirtyPending.store(true, std::memory_order_release);
}




bool RubberBandPool::available()
{
#ifdef LMMS_HAVE_RUBBERBAND
	return true;
#else
	return false;
#endif
}

RubberBandPool::RubberBandPool(int sourceRate, WarpStretchMode mode)
{
	if (!available()) { return; }
	for (auto& voice : m_voices) { voice = std::make_unique<RubberBandVoice>(sourceRate, mode); }
	RubberBandRecycler::instance().add(this);
}

RubberBandPool::~RubberBandPool()
{
	if (available()) { RubberBandRecycler::instance().remove(this); }
}

RubberBandVoice* RubberBandPool::claim() noexcept
{
	for (auto& voice : m_voices)
	{
		int expected = RubberBandVoice::Ready;
		if (voice && voice->m_state.compare_exchange_strong(expected, RubberBandVoice::InUse,
			std::memory_order_acq_rel))
		{
			return voice.get();
		}
	}
	m_misses.fetch_add(1, std::memory_order_relaxed);
	return nullptr;
}

int RubberBandPool::readyVoices() const noexcept
{
	int ready = 0;
	for (const auto& voice : m_voices)
	{
		ready += voice && voice->m_state.load(std::memory_order_acquire) == RubberBandVoice::Ready;
	}
	return ready;
}

void RubberBandPool::recycleNow()
{
	if (available()) { RubberBandRecycler::instance().recycleAll(); }
}

void RubberBandPool::recycleDirty()
{
#ifdef LMMS_HAVE_RUBBERBAND
	for (auto& voice : m_voices)
	{
		if (voice && voice->m_state.load(std::memory_order_acquire) == RubberBandVoice::Dirty)
		{
			voice->m_stretcher->reset();
			voice->m_state.store(RubberBandVoice::Ready, std::memory_order_release);
		}
	}
#endif
}

} // namespace lmms
