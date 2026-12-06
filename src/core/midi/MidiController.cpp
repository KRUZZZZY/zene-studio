/*
 * MidiController.cpp - implementation of class midi-controller which handles
 *                      MIDI control change messages
 *
 * Copyright (c) 2008 Paul Giblock <drfaygo/at/gmail.com>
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


#include <algorithm>
#include <cmath>
#include <thread>

#include <QDomElement>

#include "AudioEngine.h"
#include "MidiController.h"

namespace lmms
{

namespace
{

//! The test seam's state (see MidiController::armTestSeam): the point a test
//! armed, and 0 idle / 1 a thread waiting there / 2 released by the test.
std::atomic<int> s_seamPoint{static_cast<int>(MidiController::SeamPoint::Off)};
std::atomic<int> s_seamState{0};

} // namespace


void MidiController::armTestSeam( SeamPoint point )
{
	s_seamState.store( 0, std::memory_order_release );
	s_seamPoint.store( static_cast<int>( point ), std::memory_order_release );
}


void MidiController::releaseTestSeam()
{
	s_seamState.store( 2, std::memory_order_release );
}


int MidiController::testSeamState()
{
	return s_seamState.load( std::memory_order_acquire );
}


void MidiController::reachTestSeam( SeamPoint point )
{
	if( s_seamPoint.load( std::memory_order_acquire ) != static_cast<int>( point ) )
	{
		return;
	}
	s_seamState.store( 1, std::memory_order_release );
	// A spin BUDGET, not a clock: a test that never releases cannot hang the suite
	// for ever, and a released seam leaves this at its first check.
	for( long spin = 0; spin < 100000000L; ++spin )
	{
		if( s_seamState.load( std::memory_order_acquire ) != 1 )
		{
			break;
		}
		std::this_thread::yield();
	}
	s_seamPoint.store( static_cast<int>( SeamPoint::Off ), std::memory_order_release );
}


MidiController::MidiController( Model * _parent ) :
	Controller( ControllerType::Midi, _parent, tr( "MIDI Controller" ) ),
	MidiEventProcessor(),
	m_midiPort( tr( "unnamed_midi_controller" ), Engine::audioEngine()->midiClient(), this, this, MidiPort::Mode::Input ),
	m_values( pack( ValuePair{ 0.0f, 0.0f } ) ),
	m_settings( packSettings( Settings{} ) )
{
	// Both words are read and written by the MIDI input thread as well as the
	// render and control threads (see MidiController.h), and neither may take a
	// lock to do it.
	static_assert( std::atomic<std::uint64_t>::is_always_lock_free,
		"the render and MIDI input threads must never take a lock for this" );
	setSampleExact( true );
	connect( &m_midiPort, SIGNAL(modeChanged()),
			this, SLOT(updateName()));
}



void MidiController::updateValueBuffer()
{
	std::uint64_t bits = m_values.load( std::memory_order_acquire );
	const ValuePair values = unpack( bits );
	if( values.previous != values.last )
	{
		m_valueBuffer.interpolate( values.previous, values.last );
		// Settle on the value just rendered, unless an event moved it meanwhile: that newer pair is
		// rendered by the next block.
		m_values.compare_exchange_strong( bits, pack( ValuePair{ values.last, values.last } ),
			std::memory_order_acq_rel, std::memory_order_acquire );
	}
	else
	{
		m_valueBuffer.fill( values.last );
	}
	m_bufferLastUpdated = s_periods;
}

void MidiController::updateName()
{
	setName( QString("MIDI ch%1 ctrl%2").
			arg( m_midiPort.inputChannel() ).
			arg( m_midiPort.inputController() ) );
}




void MidiController::processInEvent(const MidiEvent& event, const TimePos& time, f_cnt_t offset)
{
	switch(event.type())
	{
		case MidiControlChange:
		{
			unsigned char controllerNum = event.controllerNumber();

			if (m_midiPort.inputController() == controllerNum &&
				(m_midiPort.inputChannel() == event.channel() + 1 || m_midiPort.inputChannel() == 0))
			{
				const unsigned char val = event.controllerValue();
				const float incoming = static_cast<float>(val) / 127.0f;

				// ONE read of the shared state, at entry: the control thread
				// rewrites it (a GUI toggle, controller.soft_takeover /
				// controller.feedback, a template, a project load) while this event
				// is in flight on this thread. The target comes from the same word
				// as the gate it is judged against, so an event that read the old
				// state can never capture a gate re-armed for a new target
				// (cluster 5137).
				const Settings settings = currentSettings();
				reachTestSeam(SeamPoint::AfterSettingsRead);

				if (settings.softTakeoverEnabled && !settings.captured
					&& !softTakeoverCapturedBy(val))
				{
					// Ignore: the hardware has not yet reached the stored value.
					break;
				}

				std::uint64_t bits = m_values.load( std::memory_order_acquire );
				while( !m_values.compare_exchange_weak( bits, pack( ValuePair{ unpack( bits ).last, incoming } ),
					std::memory_order_acq_rel, std::memory_order_acquire ) ) {}
				emit valueChanged();

				if (settings.feedbackEnabled)
				{
					sendFeedback();
				}
			}
			break;
		}
		default:
			// Don't care - maybe add special cases for pitch and mod later
			break;
	}
}

void MidiController::processOutEvent(const MidiEvent& event, const TimePos& time, f_cnt_t offset)
{
	m_midiPort.processOutEvent(event, time, offset);
}

MidiController::Settings MidiController::feedRaw(const Settings& settings, std::uint8_t raw) noexcept
{
	// The sample this event carries and the one it is compared against are both
	// control-change values, so the same k/127 the state keeps them as.
	const float value = static_cast<float>(raw) / 127.0f;
	const float previous = static_cast<float>(settings.previousRaw) / 127.0f;
	const float target = settings.softTakeoverTarget;

	// At the target: within one MIDI step, since a knob cannot be placed on an
	// arbitrary stored value and refusing this step would mean a surface that
	// never takes over.
	const bool atTarget = std::abs(value - target) <= (1.0f / 127.0f);

	// Crossing: the hardware has been SEEN to pass the target. haveRawSample is
	// false for the first value after arming, which can be at the target but has
	// not crossed it - so the last value (the one the MODEL accepted, stale until
	// capture) is not what this compares against.
	const bool crossed = settings.haveRawSample &&
		((previous <= target && value >= target) || (previous >= target && value <= target));

	Settings next = settings;
	// The hardware moved, whether or not the model followed it: that is the
	// sample the next event is compared against.
	next.previousRaw = raw;
	next.haveRawSample = true;
	next.captured = settings.captured || atTarget || crossed;
	return next;
}


MidiController::Settings MidiController::rearmed(const Settings& settings) noexcept
{
	Settings next = settings;
	next.previousRaw = 0;
	next.haveRawSample = false;
	next.captured = false;
	return next;
}


bool MidiController::softTakeoverCapturedBy(std::uint8_t raw)
{
	// One compare-exchange over the whole state, target included: the decision is
	// made from the value that lands, so it can never mix the target of one
	// arming with the gate of another (cluster 5137).
	std::uint64_t bits = m_settings.load(std::memory_order_acquire);
	for (;;)
	{
		const Settings next = feedRaw(unpackSettings(bits), raw);
		if (m_settings.compare_exchange_weak(bits, packSettings(next),
			std::memory_order_acq_rel, std::memory_order_acquire))
		{
			return next.captured;
		}
	}
}


void MidiController::setSoftTakeoverEnabled(bool enabled)
{
	rewriteSettings([enabled](const Settings& current)
	{
		Settings next = current;
		next.softTakeoverEnabled = enabled;
		// Disarming forgets the crossing history; arming keeps whatever the gate
		// has (it can only have been captured while armed).
		return enabled ? next : rearmed(next);
	});
}

void MidiController::setSoftTakeoverTarget(float target)
{
	const float clamped = std::clamp(target, 0.0f, 1.0f);
	rewriteSettings([clamped](const Settings& current)
	{
		// ONE rewrite: the new target and the cleared history are published
		// together, so no event can see the new target with the old history - or
		// arm against the target it replaced.
		Settings next = rearmed(current);
		next.softTakeoverTarget = clamped;
		return next;
	});
}

void MidiController::resetSoftTakeover()
{
	rewriteSettings([](const Settings& current) { return rearmed(current); });
}

void MidiController::setFeedbackEnabled(bool enabled)
{
	if (!enabled)
	{
		// Publish "off" FIRST: from here on no event hands a write to a port that
		// is about to stop being an output.
		rewriteSettings([](const Settings& current)
		{
			Settings next = current;
			next.feedbackEnabled = false;
			return next;
		});
		// Give back exactly what enabling feedback borrowed, so an input-only
		// control does not stay exposed as an output on a channel the user
		// never chose - and does not save those settings.
		if (m_tookOverPortMode)
		{
			m_midiPort.setMode(m_modeBeforeFeedback);
			m_tookOverPortMode = false;
		}
		if (m_tookOverPortChannel)
		{
			m_midiPort.setOutputChannel(m_outputChannelBeforeFeedback);
			m_tookOverPortChannel = false;
		}
		return;
	}

	// A port that is not output-enabled cannot carry the write, and
	// MidiPort::processOutEvent gates on the port's output CHANNEL: a feedback
	// event written on the channel this control transmits on would be filtered
	// out as "not the channel the user selected" against any other setting. So
	// point the output channel at the channel this control receives on, which is
	// the channel the hardware listens to for its own control's lamp.
	reachTestSeam(SeamPoint::FeedbackEnable);
	if (!m_midiPort.isOutputEnabled())
	{
		// Remember it only if feedback is the one doing it: a port the user
		// already made Duplex is not theirs to have undone.
		m_modeBeforeFeedback = m_midiPort.mode();
		m_tookOverPortMode = true;
		m_midiPort.setMode(MidiPort::Mode::Duplex);
	}
	if (m_midiPort.inputChannel() > 0 && m_midiPort.outputChannel() != m_midiPort.inputChannel())
	{
		m_outputChannelBeforeFeedback = m_midiPort.outputChannel();
		m_tookOverPortChannel = true;
		m_midiPort.setOutputChannel(m_midiPort.inputChannel());
	}

	// Publish "on" LAST, once the port can carry the write: an event that sees
	// feedback on can always be honoured, so no lamp update is lost between the
	// flag and the port it needs (cluster 5137).
	rewriteSettings([](const Settings& current)
	{
		Settings next = current;
		next.feedbackEnabled = true;
		return next;
	});
	sendFeedback();
}

int MidiController::feedbackByte() const
{
	return static_cast<int>(std::lround(std::clamp(unpack(m_values.load(std::memory_order_acquire)).last, 0.0f, 1.0f) * 127.0f));
}

bool MidiController::sendFeedback()
{
	const int controller = m_midiPort.inputController();
	if (controller < 0) { return false; }  // nothing is bound to a controller number

	// "MIDI chX ctrlY" is a 1-based channel; a MidiEvent carries the wire
	// channel, so it is one lower. realOutputChannel() is the same byte for a
	// port whose output channel was pointed at this control's channel above.
	const int channel = m_midiPort.realOutputChannel();
	processOutEvent(MidiEvent(MidiControlChange, channel, controller, feedbackByte()),
		TimePos());

	// The event was handed to the port. Whether it then reached the client is
	// the port's own measurement - see MidiController.h.
	return true;
}



void MidiController::subscribeReadablePorts( const MidiPort::Map & _map )
{
	for( MidiPort::Map::ConstIterator it = _map.constBegin();
						it != _map.constEnd(); ++it )
	{
		m_midiPort.subscribeReadablePort( it.key(), *it );
	}
}




void MidiController::saveSettings( QDomDocument & _doc, QDomElement & _this )
{
	Controller::saveSettings( _doc, _this );
	m_midiPort.saveSettings( _doc, _this );
	// ONE read: the three attributes describe one state, not three reads that a
	// control-thread toggle could land between.
	const Settings settings = currentSettings();
	_this.setAttribute("softtakeover", settings.softTakeoverEnabled ? "1" : "0");
	// The target is project state too: restoring only the flag would reopen a
	// control with a target of 0.0, which captures on the very first
	// control-change - the one thing soft takeover exists to prevent.
	_this.setAttribute("softtakeovertarget", QString::number(settings.softTakeoverTarget, 'f', 6));
	_this.setAttribute("feedback", settings.feedbackEnabled ? "1" : "0");
	if (m_tookOverPortMode)
	{
		_this.setAttribute("feedbackmodebefore", QString::number(static_cast<int>(m_modeBeforeFeedback)));
	}
	else
	{
		_this.removeAttribute("feedbackmodebefore");
	}
	if (m_tookOverPortChannel)
	{
		_this.setAttribute("feedbackoutputchannelbefore", QString::number(m_outputChannelBeforeFeedback));
	}
	else
	{
		_this.removeAttribute("feedbackoutputchannelbefore");
	}
}



void MidiController::loadSettings( const QDomElement & _this )
{
	Controller::loadSettings( _this );

	m_midiPort.loadSettings( _this );
	const bool softTakeover = _this.attribute("softtakeover", "0") == "1";
	// A project saved before the target was persisted carries no attribute: it
	// then keeps the default 0.0, as before.
	const float target = std::clamp(
		_this.attribute("softtakeovertarget", "0").toFloat(), 0.0f, 1.0f);
	const bool feedback = _this.attribute("feedback", "0") == "1";
	// ONE publication, with the crossing history cleared: a freshly loaded
	// control has not been captured by anything yet.
	rewriteSettings([softTakeover, target, feedback](const Settings& current)
	{
		Settings next = rearmed(current);
		next.softTakeoverEnabled = softTakeover;
		next.softTakeoverTarget = target;
		next.feedbackEnabled = feedback;
		return next;
	});
	m_tookOverPortMode = false;
	if (_this.hasAttribute("feedbackmodebefore"))
	{
		bool validMode = false;
		const int mode = _this.attribute("feedbackmodebefore").toInt(&validMode);
		if (validMode && mode >= static_cast<int>(MidiPort::Mode::Disabled)
			&& mode <= static_cast<int>(MidiPort::Mode::Duplex))
		{
			m_modeBeforeFeedback = static_cast<MidiPort::Mode>(mode);
			m_tookOverPortMode = true;
		}
	}
	m_tookOverPortChannel = false;
	if (_this.hasAttribute("feedbackoutputchannelbefore"))
	{
		bool validChannel = false;
		const int channel = _this.attribute("feedbackoutputchannelbefore").toInt(&validChannel);
		if (validChannel && channel >= 0 && channel <= MidiChannelCount)
		{
			m_outputChannelBeforeFeedback = channel;
			m_tookOverPortChannel = true;
		}
	}
	updateName();
}




QString MidiController::nodeName() const
{
	return( "Midicontroller" );
}



gui::ControllerDialog* MidiController::createDialog( QWidget * _parent )
{
	return nullptr;
}



} // namespace lmms
