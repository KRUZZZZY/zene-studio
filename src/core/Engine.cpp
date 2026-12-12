/*
 * Engine.cpp - implementation of LMMS' engine-system
 *
 * Copyright (c) 2006-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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


#include "Engine.h"
#include "AudioEngine.h"
#include "ConfigManager.h"
#include "McuSurface.h"
#include "MidiClient.h"
#include "Mixer.h"
#include "Ladspa2LMMS.h"
#include "Lv2Manager.h"
#include "PatternStore.h"
#include "Plugin.h"
#include "PresetPreviewPlayHandle.h"
#include "RealtimeMemory.h"
#include "ProjectJournal.h"
#include "ScriptClock.h"
#include "Song.h"
#include "BandLimitedWave.h"
#include "Oscillator.h"

namespace lmms
{

std::atomic<float> Engine::s_framesPerTick;
AudioEngine* Engine::s_audioEngine = nullptr;
Mixer * Engine::s_mixer = nullptr;
PatternStore * Engine::s_patternStore = nullptr;
Song * Engine::s_song = nullptr;
ProjectJournal * Engine::s_projectJournal = nullptr;
#ifdef LMMS_HAVE_LV2
Lv2Manager * Engine::s_lv2Manager = nullptr;
#endif
Ladspa2LMMS * Engine::s_ladspaManager = nullptr;
void* Engine::s_dndPluginKey = nullptr;




void Engine::init( bool renderOnly )
{
	Engine *engine = inst();

	// gui-1203: pin what the render threads touch before any of them starts - the AudioEngine constructor
	// below starts the workers, and each locks its stack as it starts (swap-in page faults made periods late).
	realtimememory::apply(realtimememory::defaultSystem());

	emit engine->initProgress(tr("Generating wavetables"));
	// generate (load from file) bandlimited wavetables
	BandLimitedWave::generateWaves();
	//initialize oscillators
	Oscillator::waveTableInit();

	emit engine->initProgress(tr("Initializing data structures"));
	s_projectJournal = new ProjectJournal;
	s_audioEngine = new AudioEngine( renderOnly );
	s_song = new Song;
	s_mixer = new Mixer;
	s_patternStore = new PatternStore;

#ifdef LMMS_HAVE_LV2
	s_lv2Manager = new Lv2Manager;
	s_lv2Manager->initPlugins();
#endif
	s_ladspaManager = new Ladspa2LMMS;

	s_projectJournal->setJournalling( true );

	emit engine->initProgress(tr("Opening audio and midi devices"));
	s_audioEngine->initDevices();

	PresetPreviewPlayHandle::init();

	emit engine->initProgress(tr("Launching audio engine threads"));
	s_audioEngine->startProcessing();
}




void Engine::stopAudioEngine()
{
	if( s_audioEngine != nullptr )
	{
		s_audioEngine->stopProcessing();
	}
}




void Engine::destroy()
{
	// A livecode hook may be running on the script worker; stop it before the
	// project it reads is torn down.
	ScriptClock::instance().shutdown();
	s_projectJournal->stopAllJournalling();
	stopAudioEngine();
	// Q050-488: a MIDI client's input thread dispatches to the ports the tracks own,
	// and clearProject() below destroys those tracks. Stop the input first, so no event
	// is dispatched to a port being destroyed or reads the port list while it shrinks.
	if (s_audioEngine->midiClient() != nullptr)
	{
		s_audioEngine->midiClient()->stopInput();
	}
	// A connected control surface also owns a port on the client's dispatch list.
	// Disconnect it after input is quiescent, but while the client still exists.
	McuSurface::disconnect();

	PresetPreviewPlayHandle::cleanup();

	s_song->clearProject();
	// The sample voice pool owns an AudioBusHandle, which must unregister while the engine pointer and device are live.
	s_audioEngine->shutdownSampleVoicePool();

	deleteHelper( &s_patternStore );

	deleteHelper( &s_mixer );
	deleteHelper( &s_audioEngine );

#ifdef LMMS_HAVE_LV2
	deleteHelper( &s_lv2Manager );
#endif
	deleteHelper( &s_ladspaManager );

	//delete ConfigManager::inst();
	deleteHelper( &s_projectJournal );

	deleteHelper( &s_song );

	ConfigManager::destroy();

	// The oscillator FFT plans remain throughout the application lifecycle
	// due to being expensive to create, and being used whenever a userwave form is changed
	Oscillator::destroyFFTPlans();
}




float Engine::framesPerTick(sample_rate_t sampleRate)
{
	return sampleRate * 60.0f * 4 /
			DefaultTicksPerBar / s_song->getTempo();
}




void Engine::updateFramesPerTick()
{
	s_framesPerTick.store(s_audioEngine->outputSampleRate() * 60.0f * 4 / DefaultTicksPerBar / s_song->getTempo(),
		std::memory_order_relaxed);
}




void Engine::updateFramesPerTickForTempo(int bpm)
{
	// The tempo map's follower (include/TempoMap.h, docs/TEMPO-MAP.md). The
	// expression is updateFramesPerTick()'s with the map's tempo substituted for
	// the global one, and TempoMap::framesPerTickAtTick() is the same expression
	// again, so a mapped tempo equal to the global one is bit-identical to the
	// unmapped scalar - which is what TempoMapTest pins. bpm reaches here only
	// from an event that passed TempoMap::validEvent(), so it is >= MinTempo.
	s_framesPerTick.store(s_audioEngine->outputSampleRate() * 60.0f * 4 / DefaultTicksPerBar / bpm,
		std::memory_order_relaxed);
}




void Engine::setDndPluginKey(void *newKey)
{
	Q_ASSERT(static_cast<Plugin::Descriptor::SubPluginFeatures::Key*>(newKey));
	s_dndPluginKey = newKey;
}




void *Engine::pickDndPluginKey()
{
	return s_dndPluginKey;
}




Engine * Engine::s_instanceOfMe = nullptr;

} // namespace lmms
