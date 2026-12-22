/*
 * Instrument.cpp - base-class for all instrument-plugins (synths, samplers etc)
 *
 * Copyright (c) 2005-2009 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#include "Instrument.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <numbers>
#include <unordered_map>

#include <QHash>
#include <QMutex>
#include <QPointer>

#include "AutomatableModel.h"
#include "DummyInstrument.h"
#include "InstrumentOutputBuses.h"
#include "InstrumentTrack.h"
#include "LmmsTypes.h"

namespace lmms
{

namespace
{

//! Named automatable models owned by \a instrument, in QObject child order.
QList<AutomatableModel*> namedParameterModels(const Instrument* instrument)
{
	QList<AutomatableModel*> models;
	if (instrument == nullptr)
	{
		return models;
	}
	for (AutomatableModel* model : instrument->findChildren<AutomatableModel*>(
				QString(), Qt::FindChildrenRecursively))
	{
		// Unnamed models are internal bookkeeping, not user-facing parameters.
		if (!model->displayName().isEmpty())
		{
			models.append(model);
		}
	}
	return models;
}

/*! One instrument's parameter slots (cluster new-p14-118).
 *
 *  include/Instrument.h:276-277 promises that a parameter index names the same model for the
 *  instrument's lifetime, but the walk above answers whatever the tree looks like right now. A
 *  named model that appears under a child sitting earlier in the child order - the unnamed Model
 *  containers an instrument keeps (InstrumentSoundShaping, EnvelopeAndLfoParameters) hold named
 *  children, and a hosted instrument publishes its parameters after construction
 *  (plugins/Vestige/Vestige.cpp:223-229) - takes the index of the parameter behind it, and a
 *  destroyed parameter pulls every later one down. Both silently repoint an index a caller already
 *  read: the Lua API (LuaInstrument) and plugin.param_get/param_set (controlInstrumentParameters)
 *  address a parameter by nothing but this index.
 *
 *  The slots are that list once per instrument and only ever grow: a named model seen for the
 *  first time is appended, and a model that was destroyed leaves its own slot empty instead of
 *  moving its neighbours. parameterModel() answers nullptr for such a slot, which refuses the
 *  index rather than handing back a different parameter.
 */
struct ParameterSlots
{
	QList<QPointer<AutomatableModel>> models;
	//! Slot of each live model, so re-walking the tree costs one lookup per model.
	QHash<const AutomatableModel*, int> indexOf;
};

struct ParameterSlotRegistry
{
	QMutex mutex;
	std::unordered_map<const Instrument*, ParameterSlots> byInstrument;
};

//! Deliberately never destroyed: an instrument torn down during static teardown must not reach
//! into a registry that the runtime has already destroyed. ~Instrument erases its own entry.
ParameterSlotRegistry& parameterSlotRegistry()
{
	static ParameterSlotRegistry* const registry = new ParameterSlotRegistry;
	return *registry;
}

//! The caller holds the registry mutex.
QList<QPointer<AutomatableModel>>& parameterSlotsLocked(const Instrument* instrument)
{
	ParameterSlots& entry = parameterSlotRegistry().byInstrument[instrument];
	for (AutomatableModel* model : namedParameterModels(instrument))
	{
		const auto known = entry.indexOf.constFind(model);
		// A destroyed parameter's slot stays where it is; a new model reusing its address is a
		// new parameter and is appended like any other.
		if (known != entry.indexOf.constEnd() && entry.models.at(*known).data() == model) { continue; }
		entry.indexOf.insert(model, static_cast<int>(entry.models.size()));
		entry.models.append(model);
	}
	return entry.models;
}

//! The caller holds the registry mutex.
AutomatableModel* parameterSlotLocked(const Instrument* instrument, int index)
{
	const QList<QPointer<AutomatableModel>>& models = parameterSlotsLocked(instrument);
	return index < models.size() ? models.at(index).data() : nullptr;
}

void forgetParameterSlots(const Instrument* instrument)
{
	ParameterSlotRegistry& registry = parameterSlotRegistry();
	QMutexLocker locker(&registry.mutex);
	registry.byInstrument.erase(instrument);
}

} // namespace


Instrument::Instrument(InstrumentTrack * _instrument_track,
			const Descriptor * _descriptor,
			const Descriptor::SubPluginFeatures::Key *key,
			Flags flags) :
	Plugin(_descriptor, nullptr/* _instrument_track*/, key),
	m_instrumentTrack( _instrument_track ),
	m_flags(flags)
{
}

Instrument::~Instrument()
{
	forgetParameterSlots(this);
	emit aboutToBeDestroyed();
	// MX-157: the latency was this instrument's; the next one on the track reports its own. The output
	// buses (a member of the hosting class) have already taken themselves off the mixer's list.
	if (drivesTrackLatency()) { m_instrumentTrack->audioBusHandle()->setSourceLatencyFrames(0); }
}

bool Instrument::drivesTrackLatency() const
{
	if (m_instrumentTrack == nullptr) { return false; }
	const Instrument* const live = m_instrumentTrack->instrument();
	return live == nullptr || live == this;
}

void Instrument::reportLatency(int frames)
{
	frames = std::max(0, frames);
	m_reportedLatency.store(frames, std::memory_order_relaxed);
	if (drivesTrackLatency()) { m_instrumentTrack->audioBusHandle()->setSourceLatencyFrames(frames); }
	if (InstrumentOutputBuses* buses = outputBuses()) { buses->setSourceLatencyFrames(frames); }
}

int Instrument::reportedLatencyFrames() const
{
	return m_instrumentTrack != nullptr ? m_instrumentTrack->audioBusHandle()->sourceLatencyFrames() : 0;
}

void Instrument::play( SampleFrame* )
{
}




void Instrument::deleteNotePluginData( NotePlayHandle * )
{
}

namespace
{
//! The test-installed render-workspace probe (cluster new-p20-86); null in production.
std::atomic<Instrument::VoiceScratchProbe> s_voiceScratchProbe{ nullptr };
} // namespace

void Instrument::setVoiceScratchProbeForTesting( VoiceScratchProbe probe )
{
	s_voiceScratchProbe.store( probe, std::memory_order_release );
}

Instrument::VoiceScratchProbe Instrument::voiceScratchProbe() noexcept
{
	return s_voiceScratchProbe.load( std::memory_order_acquire );
}




f_cnt_t Instrument::beatLen( NotePlayHandle * ) const
{
	return( 0 );
}




Instrument *Instrument::instantiate(const QString &_plugin_name,
	InstrumentTrack *_instrument_track, const Descriptor::SubPluginFeatures::Key *key, bool keyFromDnd)
{
	if(keyFromDnd)
		Q_ASSERT(!key);
	// copy from above // TODO! common cleaner func
	Plugin * p = Plugin::instantiateWithKey(_plugin_name, _instrument_track, key, keyFromDnd);
	if(dynamic_cast<Instrument *>(p))
		return dynamic_cast<Instrument *>(p);
	delete p;
	return( new DummyInstrument( _instrument_track ) );
}




bool Instrument::isFromTrack( const Track * _track ) const
{
	return( m_instrumentTrack == _track );
}

// helper function for Instrument::applyFadeIn
static int countZeroCrossings(SampleFrame* buf, f_cnt_t start, f_cnt_t frames)
{
	// zero point crossing counts of all channels
	auto zeroCrossings = std::array<int, DEFAULT_CHANNELS>{};
	// maximum zero point crossing of all channels
	int maxZeroCrossings = 0;

	// determine the zero point crossing counts
	for (f_cnt_t f = start; f < frames; ++f)
	{
		for (ch_cnt_t ch = 0; ch < DEFAULT_CHANNELS; ++ch)
		{
			// we don't want to count [-1, 0, 1] as two crossings
			if ((buf[f - 1][ch] <= 0.0 && buf[f][ch] > 0.0) ||
					(buf[f - 1][ch] >= 0.0 && buf[f][ch] < 0.0))
			{
				++zeroCrossings[ch];
				if (zeroCrossings[ch] > maxZeroCrossings)
				{
					maxZeroCrossings = zeroCrossings[ch];
				}
			}
		}
	}

	return maxZeroCrossings;
}

// helper function for Instrument::applyFadeIn
f_cnt_t getFadeInLength(float maxLength, f_cnt_t frames, int zeroCrossings)
{
	// calculate the length of the fade in
	// Length is inversely proportional to the max of zeroCrossings,
	// because for low frequencies, we need a longer fade in to
	// prevent clicking.
	return (f_cnt_t) (maxLength  / ((float) zeroCrossings / ((float) frames / 128.0f) + 1.0f));
}


void Instrument::applyFadeIn(SampleFrame* buf, NotePlayHandle * n)
{
	const static float MAX_FADE_IN_LENGTH = 85.0;
	f_cnt_t total = n->totalFramesPlayed();
	if (total == 0)
	{
		const f_cnt_t frames = n->framesLeftForCurrentPeriod();
		const f_cnt_t offset = n->offset();

		// We need to skip the first sample because it almost always
		// produces a zero crossing; it's not helpful while
		// determining the fade in length. Hence 1
		int maxZeroCrossings = countZeroCrossings(buf, offset + 1, offset + frames);

		f_cnt_t length = getFadeInLength(MAX_FADE_IN_LENGTH, frames, maxZeroCrossings);
		n->m_fadeInLength = length;

		// apply fade in
		length = length < frames ? length : frames;
		for (f_cnt_t f = 0; f < length; ++f)
		{
			for (ch_cnt_t ch = 0; ch < DEFAULT_CHANNELS; ++ch)
			{
				buf[offset + f][ch] *= 0.5 - 0.5 * std::cos(std::numbers::pi_v<float> * static_cast<float>(f) / static_cast<float>(n->m_fadeInLength));
			}
		}
	}
	else if (total < n->m_fadeInLength)
	{
		const f_cnt_t frames = n->framesLeftForCurrentPeriod();

		int new_zc = countZeroCrossings(buf, 1, frames);
		f_cnt_t new_length = getFadeInLength(MAX_FADE_IN_LENGTH, frames, new_zc);

		for (f_cnt_t f = 0; f < frames; ++f)
		{
			for (ch_cnt_t ch = 0; ch < DEFAULT_CHANNELS; ++ch)
			{
				float currentLength = n->m_fadeInLength * (1.0f - (float) f / frames) + new_length * ((float) f / frames);
				buf[f][ch] *= 0.5 - 0.5 * std::cos(std::numbers::pi_v<float> * static_cast<float>(total + f) / currentLength);
				if (total + f >= currentLength)
				{
					n->m_fadeInLength = currentLength;
					return;
				}
			}
		}
		n->m_fadeInLength = new_length;
	}
}

void Instrument::applyRelease( SampleFrame* buf, const NotePlayHandle * _n )
{
	const auto fpp = Engine::audioEngine()->framesPerPeriod();
	const auto releaseFrames = desiredReleaseFrames();

	const auto endFrame = _n->framesLeft();
	const auto startFrame = endFrame - std::min(endFrame, releaseFrames);

	for (auto f = startFrame; f < endFrame && f < fpp; f++)
	{
		const float fac = (float)(endFrame - f) / (float)releaseFrames;
		for (ch_cnt_t ch = 0; ch < DEFAULT_CHANNELS; ch++)
		{
			buf[f][ch] *= fac;
		}
	}
}

float Instrument::computeReleaseTimeMsByFrameCount(f_cnt_t frames) const
{
	return frames / getSampleRate() * 1000.;
}


sample_rate_t Instrument::getSampleRate() const
{
	return Engine::audioEngine()->outputSampleRate();
}


QString Instrument::fullDisplayName() const
{
	return instrumentTrack()->displayName();
}


int Instrument::parameterCount() const
{
	ParameterSlotRegistry& registry = parameterSlotRegistry();
	QMutexLocker locker(&registry.mutex);
	return static_cast<int>(parameterSlotsLocked(this).size());
}


AutomatableModel* Instrument::parameterModel(int index) const
{
	if (index < 0)
	{
		return nullptr;
	}
	ParameterSlotRegistry& registry = parameterSlotRegistry();
	QMutexLocker locker(&registry.mutex);
	return parameterSlotLocked(this, index);
}


QString Instrument::parameterName(int index) const
{
	if (index < 0)
	{
		return QString();
	}
	ParameterSlotRegistry& registry = parameterSlotRegistry();
	QMutexLocker locker(&registry.mutex);
	const AutomatableModel* model = parameterSlotLocked(this, index);
	return model != nullptr ? model->displayName() : QString();
}


} // namespace lmms
