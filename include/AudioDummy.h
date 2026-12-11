/*
 * AudioDummy.h - dummy audio-device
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

#ifndef LMMS_AUDIO_DUMMY_H
#define LMMS_AUDIO_DUMMY_H

#include <chrono>
#include <span>
#include <thread>
#include <vector>

#ifdef __linux__
#include <sched.h>
#include <sys/resource.h>
#endif

#include "AudioDevice.h"
#include "AudioDeviceSetupWidget.h"
#include "AudioEngine.h"
#include "CrashReporter.h"
#include "RealtimeMemory.h"

namespace lmms
{

class AudioDummy : public QThread, public AudioDevice
{
	Q_OBJECT
public:
	AudioDummy( bool & _success_ful, AudioEngine* audioEngine ) :
		AudioDevice( DEFAULT_CHANNELS, audioEngine )
	{
		_success_ful = true;
		configureLoopback();
	}

	//! R2.2: the loopback's configured figures (0 when it is off).
	f_cnt_t inputLatencyFrames() const override { return m_loopInLatency; }
	f_cnt_t outputLatencyFrames() const override { return m_loopOutLatency; }
	//! One capture push per rendered engine period (run() below).
	f_cnt_t captureBlockFrames() const override;

	~AudioDummy() override
	{
		stopProcessing();
	}

	inline static QString name()
	{
		return QT_TRANSLATE_NOOP( "AudioDeviceSetupWidget", "Dummy (no sound output)" );
	}


	class setupWidget : public gui::AudioDeviceSetupWidget
	{
	public:
		setupWidget( QWidget * _parent ) :
			gui::AudioDeviceSetupWidget( AudioDummy::name(), _parent )
		{
		}

		~setupWidget() override = default;

		void saveSettings() override
		{
		}

		void show() override
		{
			parentWidget()->hide();
			QWidget::show();
		}

	} ;


private:
	void startProcessingImpl() override
	{
		// gui-1211: like every other QThread audio backend (AudioAlsa, AudioOss,
		// AudioPulseAudio, AudioSndio), the render thread starts ahead of the host's
		// default priority. At the inherited priority a loaded host can starve the
		// sleeping thread past its period, and the engine records a late period for
		// a render whose work took a small fraction of the period (12.19 ms and
		// 6.20 ms against a 5.80 ms period in train-63). Regression:
		// DummyPacingTest::theRenderThreadStartsAtHighPriority. On Linux the request
		// alone changes no kernel scheduling (round 2): run() raises the thread itself
		// to SCHED_FIFO where permitted - see raiseRenderThreadScheduling() below.
		start( QThread::HighPriority );
	}

	void stopProcessingImpl() override
	{
		stopProcessingThread( this );
	}

	/*! gui-1211 (round 2): QThread::HighPriority only records a requested priority - on
	 *  Linux it leaves an unprivileged thread in SCHED_OTHER at its inherited nice value
	 *  (measured this session: kernel policy and nice identical for Normal and High). So
	 *  the render thread raises ITSELF here, once, before the paced loop: SCHED_FIFO at the
	 *  middle of the realtime range, bounded by RLIMIT_RTPRIO, falling back to SCHED_RR and
	 *  then to the untouched timesharing class where realtime priorities are not permitted.
	 *  Runs once at thread start, never per period. Regression:
	 *  DummyPacingTest::theRenderThreadReallyRunsFifo (reads sched_getscheduler() back). */
	void raiseRenderThreadScheduling()
	{
#ifdef __linux__
		const int lo = ::sched_get_priority_min( SCHED_FIFO );
		const int hi = ::sched_get_priority_max( SCHED_FIFO );
		if( lo < 0 || hi <= lo ) { return; }
		int priority = lo + ( hi - lo ) / 2;
		rlimit limit{};
		if( ::getrlimit( RLIMIT_RTPRIO, &limit ) == 0 && limit.rlim_cur > 0
			&& limit.rlim_cur != RLIM_INFINITY
			&& limit.rlim_cur < static_cast<rlim_t>( priority ) )
		{
			priority = static_cast<int>( limit.rlim_cur );
		}
		struct sched_param param{};
		param.sched_priority = priority;
		if( ::sched_setscheduler( 0, SCHED_FIFO, &param ) != 0
			&& ::sched_setscheduler( 0, SCHED_RR, &param ) != 0 )
		{
			// No realtime class permitted here: keep the timesharing class, record nothing.
		}
#endif
	}

	void run() override
	{
		crashreporter::installAlternateStackForCurrentThread();
		realtimememory::lockCurrentThreadStack();
		raiseRenderThreadScheduling();
		// Paced against an absolute deadline, not "a period minus the render time": each sleep's
		// overshoot used to be lost for good, so a host with coarse sleep slack (macOS) drifted
		// far below real time - two bars in 25 s on the hosted macos-arm64 runner (run
		// 36720131455, ControlLivecodeCommands). Now an overshoot is paid back by the next period
		// sleeping less; a stall longer than a quarter second is not caught up in a burst.
		using Clock = std::chrono::steady_clock;
		auto due = Clock::now();
		while (AudioDevice::isRunning())
		{
			const std::span<const SampleFrame> period = audioEngine()->renderNextPeriod();
			if( m_loopback ) { feedBack( period ); }

			due += std::chrono::microseconds( static_cast<long long>(
				audioEngine()->framesPerPeriod() * 1000000.0 / audioEngine()->outputSampleRate() ) );
			const auto now = Clock::now();
			if( now < due ) { std::this_thread::sleep_until( due ); }
			else if( now - due > std::chrono::milliseconds( 250 ) ) { due = now; }
		}
	}

	/*! R2.2's LOOPBACK FIXTURE, for a box with no audio interface: with
	 *  LMMS_DUMMY_LOOPBACK set, each rendered period is fed back as the capture input after
	 *  exactly LMMS_DUMMY_OUTPUT_LATENCY + LMMS_DUMMY_INPUT_LATENCY frames - a cable from
	 *  the output jack to the input jack of a device that reports those two figures (and, with
	 *  LMMS_DUMMY_LOOPBACK_GAIN, a box on the cable that scales the level). Off
	 *  (the default) the Dummy behaves as it always has. The delay line is allocated here,
	 *  once, never on the render loop. Defined in src/core/AudioEngine.cpp. */
	void configureLoopback();
	void feedBack( std::span<const SampleFrame> period );

	bool m_loopback = false;
	f_cnt_t m_loopInLatency = 0;
	f_cnt_t m_loopOutLatency = 0;
	float m_loopGain = 1.f;  //!< LMMS_DUMMY_LOOPBACK_GAIN (Q050-089.2): the cable's level, 1 unless set
	std::vector<SampleFrame> m_loopLine;
	std::vector<SampleFrame> m_loopBlock;
	std::size_t m_loopWrite = 0;

} ;

} // namespace lmms

#endif // LMMS_AUDIO_DUMMY_H
