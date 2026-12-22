/*
 * Effect.cpp - base-class for effects
 *
 * Copyright (c) 2006-2007 Danny McRae <khjklujn/at/users.sourceforge.net>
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

#include "Effect.h"

#include <algorithm>

#include <QDomElement>

#include "AudioBuffer.h"
#include "AudioBus.h"
#include "ConfigManager.h"
#include "DspLoadProbe.h"
#include "EffectChain.h"
#include "EffectControls.h"
#include "EffectView.h"
#include "ParameterAliases.h"
#include "ProjectIds.h"
#include "SampleFrame.h"

namespace lmms
{


Effect::Effect( const Plugin::Descriptor * _desc,
			Model * _parent,
			const Descriptor::SubPluginFeatures::Key * _key ) :
	Plugin( _desc, _parent, _key ),
	m_parent( nullptr ),
	// The stable id, handed out once, here, at creation (SPEC-stable-ids.md
	// 2.1, slice 2). It is the number in fx-<n> and it never changes while the
	// effect lives, so a client that was told fx-4 keeps fx-4 when a sibling
	// effect is inserted, deleted, reordered or undone - and it is the same
	// number after a save/open cycle, because saveSettings writes it into the
	// project file and loadSettings takes it back. The counter is the
	// project-scoped ProjectIds, shared with the track, clip, note and channel
	// ids.
	m_id( ProjectIds::allocate() ),
	m_okay( true ),
	m_noRun( false ),
	m_awake(false),
	m_enabledModel( true, this, tr( "Effect enabled" ) ),
	m_wetDryModel( 1.0f, -1.0f, 1.0f, 0.01f, this, tr( "Wet/Dry mix" ) ),
	m_autoQuitModel( 1.0f, 1.0f, 8000.0f, 100.0f, 1.0f, this, tr( "Decay" ) ),
	m_autoQuitEnabled(ConfigManager::inst()->value("ui", "disableautoquit", "1").toInt() == 0)
{
	m_wetDryModel.setCenterValue(0);

	// Call the virtual method onEnabledChanged so that effects can react to changes,
	// e.g. by resetting state. A bypassed effect contributes no latency, so the
	// owning chain's PDC graph must be refreshed as well (#605).
	connect(&m_enabledModel, &BoolModel::dataChanged, [this] {
		onEnabledChanged();
		if (m_parent != nullptr) { m_parent->refreshLatency(); }
	});
}

void Effect::setDontRun(bool _state)
{
	if (m_noRun == _state)
	{
		return;
	}
	m_noRun = _state;
	if (m_parent != nullptr)
	{
		// Bypassed effects are not in the signal path, so their reported
		// latency must leave the chain's PDC accounting (#605).
		m_parent->refreshLatency();
	}
}

/*! Replace the id with \a id, and raise the project counter above it so the
 *  number can never be handed out again (SPEC-stable-ids.md rule R3).
 *
 *  A negative value is ignored: it is not a number this surface can address,
 *  and the constructor's id is always a valid answer.
 */
void Effect::setId( int id )
{
	if( id < 0 )
	{
		return;
	}
	m_id = id;
	ProjectIds::observe( id );
}

void Effect::saveGenericSettings( QDomDocument & _doc, QDomElement & _element )
{
	m_enabledModel.saveSettings( _doc, _element, "on" );
	m_wetDryModel.saveSettings( _doc, _element, "wet" );
	m_autoQuitModel.saveSettings( _doc, _element, "autoquit" );

	// The effect's stable id (SPEC-stable-ids.md slice 2). An ATTRIBUTE on the
	// effect's own element, never a child element: the loader walks the
	// element's children and turns each one into control state, so a child
	// would become a phantom control group on load.
	_element.setAttribute( "id", m_id );
	// 0.5.0 L10 (W3): the user's options for this device, as attributes written only when set.
	m_deviceOptions.save( _element );
}


QMap<QString, QString> Effect::genericSettings()
{
	// The canonical form: what a save writes for this device's generic
	// settings, read back as attributes.
	QDomDocument doc;
	QDomElement scratch = doc.createElement( nodeName() );
	saveGenericSettings( doc, scratch );

	QMap<QString, QString> settings;
	const QDomNamedNodeMap attributes = scratch.attributes();
	for (int i = 0; i < attributes.count(); ++i)
	{
		const QDomNode attribute = attributes.item(i);
		settings.insert( attribute.nodeName(), attribute.nodeValue() );
	}
	return settings;
}


void Effect::rememberLoadedGenericSettings()
{
	m_preservedGenericSettings = genericSettings();
}


QDomElement Effect::preservedXmlWithChangedGenericSettings( QDomDocument & _doc, const QDomElement & _preserved )
{
	// The file's own XML for this device, as an imported copy in the document
	// being saved, with the generic settings the user changed on the device
	// merged in (new-p14-97).
	QDomElement merged = _doc.importNode( _preserved, true ).toElement();
	const QMap<QString, QString> now = genericSettings();
	const QMap<QString, QString>& loaded = preservedGenericSettings();
	for (auto it = now.constBegin(); it != now.constEnd(); ++it)
	{
		if (loaded.value( it.key() ) != it.value()) { merged.setAttribute( it.key(), it.value() ); }
	}
	// A setting the user took back to its default is not written any more, so
	// the file does not keep the value it had.
	for (auto it = loaded.constBegin(); it != loaded.constEnd(); ++it)
	{
		if (!now.contains( it.key() )) { merged.removeAttribute( it.key() ); }
	}
	// new-p17-54: the stable id is not merged by the loops above when the file
	// carried none (or an unusable one) - the loaded snapshot then holds the id
	// the constructor assigned on load, which is the id held now, so the diff
	// writes nothing and the next open would assign a different one, orphaning
	// a cached fx-<n>. Write the current id unless the file already carries
	// it, as saveGenericSettings() does for a device that is present; a valid
	// id already in the file keeps its exact bytes.
	const QString currentId = QString::number( id() );
	if( merged.attribute( QStringLiteral( "id" ) ) != currentId ) { merged.setAttribute( QStringLiteral( "id" ), currentId ); }
	return merged;
}


void Effect::saveSettings( QDomDocument & _doc, QDomElement & _this )
{
	saveGenericSettings( _doc, _this );
	controls()->saveState( _doc, _this );
}




void Effect::loadSettings( const QDomElement & _this )
{
	m_enabledModel.loadSettings( _this, "on" );
	m_wetDryModel.loadSettings( _this, "wet" );
	m_autoQuitModel.loadSettings( _this, "autoquit" );
	m_deviceOptions.load( _this );

	// The stable id (SPEC-stable-ids.md slice 2; the slice-1 pattern of
	// Track::loadTrack). A file that carries one keeps it; a file that does
	// not leaves the number the constructor already handed out, which is
	// deterministic because EffectChain::loadSettings recreates the effects in
	// document order. Either way ProjectIds::loadAssignments() counts it.
	//
	// An effect element read out of a device-state document KEEPS the id it was
	// constructed with instead (rule R4). That document - the
	// <zenepluginstate> root plugin.state_save/state_load, plugin.preset_save/
	// preset_load and the chain preset's embedded device state all use - is a
	// snapshot of ONE instance, and it is loaded into an instance that is
	// already alive and already has an id of its own: taking the snapshot's id
	// would give that instance the id of the effect the snapshot came from,
	// which the surface may still be addressing (the defect class the contract
	// exists to remove). The wrapper decides it, not the element
	// (ProjectIds::isDocumentElement); a project's effects sit under their
	// channel's chain and are loaded from <song>.
	if( ProjectIds::isDocumentElement( _this ) )
	{
		if( _this.hasAttribute( "id" ) )
		{
			bool ok = false;
			const int stored = _this.attribute( "id" ).toInt( &ok );
			if( ok && stored >= 0 ) { setId( stored ); }
			else { ProjectIds::noteLoadAssignment( id() ); }
		}
		else
		{
			ProjectIds::noteLoadAssignment( id() );
		}
	}

	QDomNode node = _this.firstChild();
	while( !node.isNull() )
	{
		if( node.isElement() )
		{
			if( controls()->nodeName() == node.nodeName() )
			{
				controls()->restoreState( node.toElement() );
			}
		}
		node = node.nextSibling();
	}
	// 0.5.0: aliases a project kept by display name move to the parameters' stable keys.
	parameteraliases::adoptLegacyAliases( this, &m_deviceOptions );

	// Cluster new-p15-35-port: a load restores this device's enabled flag and
	// its device options (the latency override) in place. The attribute form
	// of the enabled model lands in setInitValue, which emits no dataChanged,
	// and the options load has no signal at all, so the owning chain's cached
	// PDC latency would keep describing the state before this load. An
	// in-place restore is how the ProjectJournal undo/redo of a device-state
	// checkpoint and every structural undo/redo of a device edit put a
	// device back, so without this refresh the mixer's compensation graph
	// compensates against the pre-undo latency until something else refreshes
	// it. A device not yet on a chain has no parent to tell.
	if (m_parent != nullptr) { m_parent->refreshLatency(); }
}




const AudioBuffer* Effect::sidechainBuffer() const
{
	return m_parent ? m_parent->sidechainBuffer() : nullptr;
}




bool Effect::processAudioBuffer(AudioBuffer& inOut)
{
	// 0.5.0 W3 (WF-104): this device's share of the period (two clock reads, one relaxed store).
	const DspLoadProbe dspLoad(m_dspLoad, inOut.frames(), Engine::audioEngine()->baseSampleRate());
	if (!isAwake())
	{
		if (!inOut.hasSignal(0b11))
		{
			// Sleeping plugins need to zero any track channels their output is routed to in order to
			// prevent sudden track channel passthrough behavior when the plugin is put to sleep.
			// Otherwise auto-quit could become audibly noticeable, which is not intended.

			inOut.silenceChannels(0b11);

			return false;
		}

		wakeUp();
	}

	if (!isProcessingAudio())
	{
		// Plugin is awake but not processing audio
		processBypassedImpl();
		return false;
	}

	const auto status = processImpl(inOut.interleavedBuffer().asSampleFrames().data(), inOut.frames());

	// Copy interleaved plugin output to planar
	toPlanar(inOut.interleavedBuffer(), inOut.groupBuffers(0));

	const auto sanitized = Engine::audioEngine()->sanitizationEnabled() ? inOut.sanitize(0b11) : false;
	m_corrupted.store(sanitized, std::memory_order_relaxed);

	// Update silence status for track channels the processor wrote to
	const bool silentOutput = inOut.updateSilenceFlags(0b11);

	switch (status)
	{
		case ProcessStatus::Continue:
			break;
		case ProcessStatus::ContinueIfNotQuiet:
			handleAutoQuit(silentOutput);
			break;
		case ProcessStatus::Sleep:
			goToSleep();
			return false;
		default:
			break;
	}

	return isAwake();
}


bool Effect::processAudioBuffer(AudioBus& inOut)
{
	const DspLoadProbe dspLoad(m_dspLoad, inOut.frames(), Engine::audioEngine()->baseSampleRate());  // 0.5.0 W3 (WF-104)
	const auto* apm = audioPortsModel();

	if (!isAwake())
	{
		// Sleeping plugins need to zero any track channels their output is routed to in order to
		// prevent sudden track channel passthrough behavior when the plugin is put to sleep.
		// Otherwise auto-quit could become audibly noticeable, which is not intended.

		const auto hasInputNoise = apm
			? inOut.hasInputNoise(*apm)
			: !(inOut.quietChannels()[0] && inOut.quietChannels()[1]);

		if (!hasInputNoise)
		{
			if (apm)
			{
				inOut.silenceChannels(*apm);
			}
			else if (inOut.channelPairs() == 1)
			{
				inOut.silenceAllChannels();
			}
			else
			{
				// Q050-155.2: a device without pins owns the first pair only (it processes nothing else),
				// so on a wide discrete insert bus only that pair is silenced: the other channels pass it
				// untouched. A one-pair bus (every other bus) is silenced exactly as before, above.
				std::fill_n(inOut[0], static_cast<std::size_t>(inOut.frames()) * 2, 0.f);
				inOut.quietChannels().set(0);
				inOut.quietChannels().set(1);
			}

			return false;
		}

		wakeUp();
	}

	if (!isProcessingAudio())
	{
		// Plugin is awake but not processing audio
		processBypassedImpl();
		return false;
	}

	// Effects without audio ports process the first track channel pair, which
	// matches the single-buffer AudioBuffer interface. Effects with audio ports
	// (AudioPlugin) override this method in order to route their ports instead.
	const auto status = processImpl(inOut.bus()[0], inOut.frames());

	const auto sanitized = Engine::audioEngine()->sanitizationEnabled() ? inOut.sanitizeAll() : false;
	m_corrupted.store(sanitized, std::memory_order_relaxed);

	// Update silence status for the track channels the processor wrote to
	const bool silentOutput = apm ? inOut.update(*apm) : inOut.updateAll();

	switch (status)
	{
		case ProcessStatus::Continue:
			break;
		case ProcessStatus::ContinueIfNotQuiet:
			handleAutoQuit(silentOutput);
			break;
		case ProcessStatus::Sleep:
			goToSleep();
			return false;
		default:
			break;
	}

	return isAwake();
}




Effect * Effect::instantiate( const QString& pluginName,
				Model * _parent,
				Descriptor::SubPluginFeatures::Key * _key )
{
	Plugin * p = Plugin::instantiateWithKey( pluginName, _parent, _key );
	// check whether instantiated plugin is an effect
	if( dynamic_cast<Effect *>( p ) != nullptr )
	{
		// everything ok, so return pointer
		auto effect = dynamic_cast<Effect*>(p);
		effect->m_parent = dynamic_cast<EffectChain *>(_parent);
		return effect;
	}

	// not quite... so delete plugin and leave it up to the caller to instantiate a DummyEffect
	delete p;

	return nullptr;
}




void Effect::handleAutoQuit(bool silentOutput)
{
	// 0.5.0 L10 (MX-099): a device set to keep running is never put to sleep on silence.
	if (!m_autoQuitEnabled || m_deviceOptions.keepRunning)
	{
		return;
	}

	// Check whether we need to continue processing input. Restart the
	// counter if the threshold has been exceeded.

	if (silentOutput)
	{
		// The output buffer is quiet, so check if auto-quit should be activated yet
		if (++m_quietBufferCount > timeout())
		{
			// Activate auto-quit
			goToSleep();
		}
	}
	else
	{
		// The output buffer is not quiet
		m_quietBufferCount = 0;
	}
}




gui::PluginView * Effect::instantiateView( QWidget * _parent )
{
	return new gui::EffectView( this, _parent );
}

} // namespace lmms
