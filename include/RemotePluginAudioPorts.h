/*
 * RemotePluginAudioPorts.h - AudioPorts implementation for RemotePlugin
 *
 * Copyright (c) 2025 Dalton Messmer <messmer.dalton/at/gmail.com>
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

#ifndef LMMS_REMOTE_PLUGIN_AUDIO_PORTS_H
#define LMMS_REMOTE_PLUGIN_AUDIO_PORTS_H

#include "PluginAudioPorts.h"
#include "RemotePlugin.h"
#include "lmms_export.h"

namespace lmms {

/*
 * TODO: A better design would just have `RemotePluginAudioPorts<settings>` passed to
 *       RemotePlugin from the plugin implementation rather than
 *       RemotePluginAudioPortsController, and RemotePlugin would be a class
 *       template with an `AudioPortsSettings` template parameter.
 *       There would also be RemotePluginAudioPortsBuffer, a custom buffer implementation
 *       for remote plugins and remote plugin clients which RemotePlugin would
 *       derive from. This design would require C++20's class type NTTP on the
 *       remote plugin's client side.
 */

class LMMS_EXPORT RemotePluginAudioPortsController
{
public:
	RemotePluginAudioPortsController(AudioPortsModel& model)
		: m_model{&model}
	{
	}

	//! Severs a still-connected RemotePlugin from this controller (see
	//! RemotePlugin::detachAudioPortsController()). A plug-in can outlive
	//! the effect that owns these ports - the VST2 control dialog holds its
	//! plug-in in a QSharedPointer - so the plug-in must learn of the
	//! controller's death here, at the one point both lifetimes meet,
	//! instead of dereferencing a dangling pointer in its own destructor
	//! or a later UI/settings operation (cluster new-p15-239). Defined in
	//! RemotePlugin.cpp, where RemotePlugin is complete.
	virtual ~RemotePluginAudioPortsController();

	//! Connects RemotePlugin's buffers to the audio ports; Call after buffers are created
	void connectBuffers(RemotePlugin* buffers)
	{
		// The render thread reads this pointer (buffers()) for the whole period; hold rendering off
		// while it changes, as updateBuffers() does for the views.
		const RemotePluginBufferChangeGuard guard;
		m_buffers = buffers;
	}

	//! Disconnects RemotePlugin's buffers from the audio ports; Call before buffers are destroyed
	void disconnectBuffers()
	{
		// Waits for a render period in flight, so the render thread never holds the buffers across
		// their destruction; the next period sees no buffers.
		const RemotePluginBufferChangeGuard guard;
		m_buffers = nullptr;
	}

	//! Call after the RemotePlugin is fully initialized
	virtual void activate(f_cnt_t frames) = 0;

	auto audioPortsModel() -> AudioPortsModel&
	{
		return *m_model;
	}

protected:
	RemotePlugin* m_buffers = nullptr;
	AudioPortsModel* m_model = nullptr;

	f_cnt_t m_frames = 0;
};


//! AudioPorts implementation for RemotePlugin
template<AudioPortsSettings settings>
class RemotePluginAudioPorts
	: public CustomAudioPorts<settings>
	, public RemotePluginAudioPortsController
{
	using SampleT = GetAudioDataType<settings.kind>;

public:
	RemotePluginAudioPorts(bool isInstrument, Model* parent)
		: CustomAudioPorts<settings>{isInstrument, parent}
		, RemotePluginAudioPortsController{*static_cast<AudioPortsModel*>(this)}
	{
	}

	static_assert(settings.kind == AudioDataKind::F32, "RemotePlugin only supports float");
	static_assert(!settings.interleaved, "RemotePlugin only supports non-interleaved");
	static_assert(!settings.inplace, "RemotePlugin does not support in-place processing");
	static_assert(settings.buffered, "RemotePlugin must be buffered");

	auto controller() -> RemotePluginAudioPortsController&
	{
		return *static_cast<RemotePluginAudioPortsController*>(this);
	}

	void activate(f_cnt_t frames) override
	{
		assert(m_buffers != nullptr);
		updateBuffers(this->in().channelCount(), this->out().channelCount(), frames);
	}

	/*
	 * `AudioPorts` implementation
	 */

	//! Only returns the buffer interface if it's available
	auto buffers() -> AudioPorts<settings>::Buffer* override
	{
		return m_buffers != nullptr ? this : nullptr;
	}

protected:
	/*
	 * `AudioPorts::Buffer` implementation
	 */

	auto initialized() const -> bool override
	{
		return m_frames != 0; // See updateBuffers()
	}

	auto input() -> PlanarBufferView<SampleT, settings.inputs> override
	{
		assert(m_insOuts != nullptr);
		return {m_insOuts, this->in().channelCount(), m_frames};
	}

	auto output() -> PlanarBufferView<SampleT, settings.outputs> override
	{
		assert(m_insOuts != nullptr);
		return {m_insOuts + this->in().channelCount(), this->out().channelCount(), m_frames};
	}

	auto frames() const -> f_cnt_t override
	{
		return m_frames;
	}

	void updateBuffers(ch_cnt_t channelsIn, ch_cnt_t channelsOut, f_cnt_t frames) override
	{
		// The view pointers below are read by the render thread; hold rendering off while they change.
		const RemotePluginBufferChangeGuard guard;

		// Update the shared memory audio buffer in RemotePlugin
		if (!m_buffers) { return; }

		// The access table of a static configuration has exactly `inputs + outputs` entries, but the
		// counts come from the remote client. Refuse a mismatch before the shared block is sized or
		// the table is written (an assert compiles out and the loop below would write past the table).
		if constexpr (settings.staticChannelCount())
		{
			if (channelsIn != settings.inputs || channelsOut != settings.outputs)
			{
				deactivateViews();
				return;
			}
		}

		SampleT* ptr = m_buffers->updateAudioBuffer(channelsIn, channelsOut, frames);
		if (!ptr)
		{
			deactivateViews();
			return;
		}

		// Update our views into the RemotePlugin buffer
		const auto channels = channelsIn + channelsOut;
		if constexpr (!settings.staticChannelCount())
		{
			m_accessBuffer.resize(channels);
		}

		for (ch_cnt_t channel = 0; channel < channels; ++channel)
		{
			m_accessBuffer[channel] = ptr;
			ptr += frames;
		}

		m_insOuts = m_accessBuffer.data();

		// `m_frames` is last to be set, so non-zero `m_frames` means the buffers are initialized
		m_frames = frames;
	}

private:
	//! Reset m_frames as well as the table: initialized() is `m_frames != 0`, so a stale frame
	//! count would keep reporting the buffers as ACTIVE while m_insOuts is null, and the router's
	//! send would then dereference the null pointer table.
	void deactivateViews()
	{
		m_insOuts = nullptr;
		m_frames = 0;
	}

	// Views into RemotePlugin's shared memory buffer
	detail::AccessBufferType<settings> m_accessBuffer;
	SampleT** m_insOuts = nullptr;
};


//! An `AudioPorts` implementation that can choose between RemotePlugin or a local buffer at runtime
template<AudioPortsSettings settings, template<AudioPortsSettings> class LocalBufferT>
class ConfigurableAudioPorts
	: public RemotePluginAudioPorts<settings>
{
	using SampleT = GetAudioDataType<settings.kind>;

public:
	ConfigurableAudioPorts(bool isInstrument, Model* parent, bool beginAsRemote = true)
		: RemotePluginAudioPorts<settings>{isInstrument, parent}
	{
		setBufferType(beginAsRemote);
	}

	/**
	 * Call this to switch to a different buffer type, then call `activate`.
	 *
	 * It's unsafe to call while the current buffers are initialized *unless* the processor's
	 * process method is protected by a mutex.
	 *
	 * TODO: Threading conventions and plugin states (inactive/active/processing) need to be defined
	 *       and a pre-process event introduced so this can be used without a mutex.
	 */
	void setBufferType(bool remote)
	{
		m_isRemote = remote;
	}

	auto isRemote() const -> bool { return m_isRemote; }

	//! Activates `AudioPorts` after switching buffer types
	void activate(f_cnt_t frames) override
	{
		if (isRemote()) { RemotePluginAudioPorts<settings>::activate(frames); return; }

		updateBuffers(this->in().channelCount(), this->out().channelCount(), frames);
	}

	/*
	 * `AudioPorts` implementation
	 */

	auto buffers() -> AudioPorts<settings>::Buffer* override
	{
		return isRemote()
			? RemotePluginAudioPorts<settings>::buffers()
			: &m_localBuffer;
	}

protected:
	/*
	 * `AudioPorts::Buffer` implementation
	 */

	auto initialized() const -> bool override
	{
		return isRemote()
			? RemotePluginAudioPorts<settings>::initialized()
			: m_localBuffer.initialized();
	}

	auto input() -> PlanarBufferView<SampleT, settings.inputs> override
	{
		return isRemote()
			? RemotePluginAudioPorts<settings>::input()
			: m_localBuffer.input();
	}

	auto output() -> PlanarBufferView<SampleT, settings.outputs> override
	{
		return isRemote()
			? RemotePluginAudioPorts<settings>::output()
			: m_localBuffer.output();
	}

	auto frames() const -> f_cnt_t override
	{
		return isRemote()
			? RemotePluginAudioPorts<settings>::frames()
			: m_localBuffer.frames();
	}

	void updateBuffers(ch_cnt_t channelsIn, ch_cnt_t channelsOut, f_cnt_t frames) override
	{
		if (isRemote())
		{
			RemotePluginAudioPorts<settings>::updateBuffers(channelsIn, channelsOut, frames);
		}
		else
		{
			m_localBuffer.updateBuffers(channelsIn, channelsOut, frames);
		}
	}

private:
	LocalBufferT<settings> m_localBuffer;
	bool m_isRemote = true;
};


template<AudioPortsSettings settings>
using DefaultConfigurableAudioPorts = ConfigurableAudioPorts<settings, PluginAudioPortsBuffer>;


} // namespace lmms

#endif // LMMS_REMOTE_PLUGIN_AUDIO_PORTS_H
