/*
 * ControlDeviceSupport.cpp - shared helpers for the plugin.* / dsp.* command
 *                            group (SPEC A11-A14).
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

#include "ControlDeviceSupport.h"

#include <QDomDocument>
#include <QHash>
#include <QLibrary>
#include <QStringList>

#include "AutomatableModel.h"
#include "ControlEdit.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "LinkedModelGroups.h"
#include "Mixer.h"
#include "ParameterReadOnly.h"
#include "Plugin.h"
#include "PluginFactory.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"
#include "Track.h"

namespace lmms
{

using namespace control;  // the shared vocabulary lives in ControlVocabulary.h

namespace
{

QString trackTypeName(Track::Type type)
{
	return control::trackTypeNameOf(type);
}

bool resolveTrackTarget(const QString& id, ControlTarget* target, ControlResult* error)
{
	const int wanted = control::idToIndex(id, QStringLiteral("trk-"));
	if (wanted < 0)
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'%1' is not a target id of the form trk-<n>").arg(id));
		return false;
	}
	// No song yet (or torn down): there is no track to find. remote.target is
	// engine-free, so it reaches this resolver before a song is open.
	const Song* song = Engine::getSong();
	if (song == nullptr)
	{
		*error = ControlResult::failure(ControlErrorKind::NotFound,
			QStringLiteral("no track %1 (no song is open)").arg(id));
		return false;
	}
	// By id, not by position (SPEC-stable-ids.md): the number names the track
	// object, so a device chain is still addressable after a sibling moves. The
	// Pattern Editor's own tracks carry devices like the song's (Rune D11).
	Track* track = control::resolveSongOrPatternTrack(id, error);
	if (track == nullptr) { return false; }

	target->id = id;
	target->kind = QStringLiteral("track");
	target->typeName = trackTypeName(track->type());
	if (auto* instrumentTrack = dynamic_cast<InstrumentTrack*>(track))
	{
		target->instrumentTrack = instrumentTrack;
		target->chain = instrumentTrack->audioBusHandle()->effects();
		return true;
	}
	if (auto* sampleTrack = dynamic_cast<SampleTrack*>(track))
	{
		target->chain = sampleTrack->audioBusHandle()->effects();
		return true;
	}
	*error = ControlResult::failure(ControlErrorKind::Refused,
		QStringLiteral("track %1 is a %2 track and carries no device chain")
			.arg(id, target->typeName));
	return false;
}

bool resolveChannelTarget(const QString& id, ControlTarget* target, ControlResult* error)
{
	const int wanted = control::idToIndex(id, QStringLiteral("ch-"));
	Mixer* mixer = Engine::mixer();
	// By id, not by position (SPEC-stable-ids.md slice 2), the same rule
	// resolveTrackTarget above applies to a trk-<n>: the number names the
	// channel OBJECT (MixerChannel::id(), written into the project file as the
	// <mixerchannel> element's `id` attribute and read back on load), so a
	// channel's device chain is still addressable after a sibling channel is
	// deleted or the mixer is reordered. No positional fallback - every channel
	// carries an id from construction, so one could only ever resolve a stale
	// position, and the typed not_found below is the honest answer.
	MixerChannel* channel = nullptr;
	if (wanted >= 0 && mixer != nullptr)
	{
		for (int i = 0; i < static_cast<int>(mixer->numChannels()); ++i)
		{
			MixerChannel* candidate = mixer->mixerChannel(i);
			if (candidate != nullptr && candidate->id() == wanted)
			{
				channel = candidate;
				break;
			}
		}
	}
	if (wanted < 0)
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("channel target '%1' must use the ch-<index> form").arg(id));
		return false;
	}
	if (channel == nullptr)
	{
		*error = ControlResult::failure(ControlErrorKind::NotFound,
			QStringLiteral("no mixer channel %1 (the mixer has %2)")
				.arg(id).arg(mixer == nullptr ? 0 : static_cast<int>(mixer->numChannels())));
		return false;
	}
	target->id = id;
	target->kind = QStringLiteral("channel");
	target->typeName = QStringLiteral("channel");
	target->chain = &channel->m_fxChain;
	target->instrumentTrack = nullptr;
	return true;
}

//! Appends the parameters a device keeps in LinkedModelGroups.
//!
//! A built-in effect puts its controls on itself as QObject children, so
//! findChildren() above finds them. A hosted LV2 device does not:
//! Lv2Proc::createPort() constructs each control-port model with a nullptr
//! parent and Lv2Proc::addModel() only names it (src/core/lv2/Lv2Proc.cpp:608,
//! :749), while the Lv2Proc itself - a LinkedModelGroup, i.e. a Model, i.e. a
//! QObject - *is* parented to the device (Lv2ControlBase::init(meAsModel)).
//! Without this walk an LV2 device reports zero parameters and plugin.param_get
//! could not address one of its ports at all - measured, not assumed.
//!
//! Order: groups in QObject child order (one Lv2Proc for a stereo plugin, two
//! for a mono one, in construction order) and, inside a group, the order of
//! LinkedModelGroup::m_models - a std::map<std::string, ModelInfo>
//! (include/LinkedModelGroups.h:136) keyed by the model's object name, which
//! Lv2Proc::addModel() sets to the port's symbol (Lv2Ports::PortBase::uri() is
//! lilv_port_get_symbol) - i.e. ascending port symbol. Both are deterministic
//! for a binary, which is what makes the parameter index stable.
void appendLinkedModelGroupParameters(QObject* device, QList<AutomatableModel*>* models)
{
	if (device == nullptr) { return; }
	for (LinkedModelGroup* group : device->findChildren<LinkedModelGroup*>(
			QString(), Qt::FindChildrenRecursively))
	{
		group->foreach_model([models](const std::string&, LinkedModelGroup::ModelInfo& info) {
			if (info.m_model != nullptr && !info.m_model->displayName().isEmpty())
			{
				models->append(info.m_model);
			}
		});
	}
}

} // namespace

bool controlPluginIsInstantiable(const QString& name, ControlResult* error)
{
	// Checked before instantiation because Plugin::instantiate() puts up a modal
	// QMessageBox on either failure, which would deadlock a headless
	// control-socket call.
	const PluginFactory::PluginInfo& info = getPluginFactory()->pluginInfo(name.toUtf8());
	if (info.isNull() || info.library == nullptr ||
		info.library->resolve("lmms_plugin_main") == nullptr)
	{
		*error = ControlResult::failure(ControlErrorKind::NotFound,
			QStringLiteral("plugin module '%1' is not loadable in this build (%2)")
				.arg(name, getPluginFactory()->errorString(name)));
		return false;
	}
	return true;
}

namespace
{

//! 0.5.0 MX-082: "ch-<n>/post" - channel n's post-fader inserts, addressed like its own chain.
bool resolvePostInsertsTarget(const QString& id, ControlTarget* target, ControlResult* error)
{
	if (!resolveChannelTarget(postinserts::channelOf(id), target, error)) { return false; }
	for (int i = 0; i < Engine::mixer()->numChannels(); ++i)
	{
		MixerChannel* channel = Engine::mixer()->mixerChannel(i);
		if (&channel->m_fxChain == target->chain) { target->chain = &channel->m_postInserts.chain(); }
	}
	target->id = id;
	return true;
}

/*! Q050-111: "clip-<n>" - an audio clip's own effects (SampleClip::clipEffects()), addressed like a track's
 *  chain by every device command. Only an audio clip carries one: a MIDI, pattern or automation clip is a typed
 *  refusal, not an empty chain that would take a device and never sound it. */
bool resolveClipTarget(const QString& id, ControlTarget* target, ControlResult* error)
{
	ClipRef ref;
	if (!resolveClip(id, &ref, error)) { return false; }
	auto* clip = dynamic_cast<SampleClip*>(ref.clip);
	if (clip == nullptr)
	{
		*error = ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("%1 is a %2 clip: clip effects are carried by audio clips only").arg(id, ref.clip->nodeName()));
		return false;
	}
	target->id = id;
	target->kind = QStringLiteral("clip");
	target->typeName = QStringLiteral("audio_clip");
	target->chain = clip->clipEffects();
	target->instrumentTrack = nullptr;
	return true;
}

} // namespace

bool resolveControlTarget(const QString& id, ControlTarget* target, ControlResult* error)
{
	if (postinserts::isTarget(id)) { return resolvePostInsertsTarget(id, target, error); }
	if (id.startsWith(QLatin1String("trk-"))) { return resolveTrackTarget(id, target, error); }
	if (id.startsWith(QLatin1String("ch-"))) { return resolveChannelTarget(id, target, error); }
	if (id.startsWith(QLatin1String("clip-"))) { return resolveClipTarget(id, target, error); }
	*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
		QStringLiteral("'%1' is not a target id of the form trk-<n>, ch-<n> or clip-<n>").arg(id));
	return false;
}

namespace
{
Effect* rackChainEffect(const ControlTarget& target, int id);
}

Effect* resolveControlEffect(const ControlTarget& target, const QString& pluginId, ControlResult* error)
{
	if (pluginId == QLatin1String("inst"))
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'inst' is an instrument, not an effect: it has no unload or bypass. "
				"Read it with dsp.get_state, address its parameters with plugin.param_get / "
				"plugin.param_set and save it with plugin.preset_save / plugin.state_save"));
		return nullptr;
	}
	const int id = control::idToIndex(pluginId, QStringLiteral("fx-"));
	if (id < 0)
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'%1' is not a device instance id of the form fx-<n> (or 'inst')")
				.arg(pluginId));
		return nullptr;
	}
	const std::vector<Effect*>& effects = target.chain->effects();
	for (Effect* effect : effects)
	{
		if (effect->id() == id) { return effect; }
	}
	// 0.5.0 L10 (MX-102): a mixer channel's rack chains are its too, and fx-<n> is unique, so a device
	// on a parallel chain is found by its id - a caller edits it through effect->effectChain().
	if (Effect* onRack = rackChainEffect(target, id)) { return onRack; }
	*error = ControlResult::failure(ControlErrorKind::NotFound,
		QStringLiteral("no device %1 on %2 (its own chain carries %3)")
			.arg(pluginId, target.id).arg(effects.size()));
	return nullptr;
}

QList<EffectChain*> otherDeviceChains(const ControlTarget& target)
{
	QList<EffectChain*> chains;
	if (target.kind != QLatin1String("channel")) { return chains; }
	for (int i = 0; i < Engine::mixer()->numChannels(); ++i)
	{
		MixerChannel* channel = Engine::mixer()->mixerChannel(i);
		if (&channel->m_fxChain != target.chain) { continue; }
		for (int c = 1; c < channel->m_rack.chainCount(); ++c) { chains.append(channel->m_rack.chain(c)); }
		chains.append(&channel->m_postInserts.chain());  // 0.5.0 MX-082
	}
	return chains;
}

namespace
{

Effect* rackChainEffect(const ControlTarget& target, int id)
{
	for (const EffectChain* chain : otherDeviceChains(target))
	{
		for (Effect* effect : chain->effects())
		{
			if (effect->id() == id) { return effect; }
		}
	}
	return nullptr;
}

} // namespace

QList<AutomatableModel*> controlEffectParameters(Effect* effect)
{
	QList<AutomatableModel*> models;
	if (effect == nullptr) { return models; }
	// Same rule as Instrument::parameterCount(): a model without a display name
	// is internal bookkeeping, not a user-facing parameter, and the QObject
	// child order is stable for the device's lifetime.
	for (AutomatableModel* model : effect->findChildren<AutomatableModel*>(
			QString(), Qt::FindChildrenRecursively))
	{
		if (!model->displayName().isEmpty()) { models.append(model); }
	}
	appendLinkedModelGroupParameters(effect, &models);
	return models;
}

QJsonObject controlParameterJson(const AutomatableModel* model, int index)
{
	// A boolean parameter's value is reported as the value the ENGINE acts on,
	// and the engine's own conversion is the model's: `BoolModel::value()`
	// applies `AutomatableModel::castValue<bool>` - `std::round(v) != 0`
	// (include/AutomatableModel.h) - so a model holding 0.5 is ENABLED, and
	// reporting 0.5 would name a value no reader can act on and none that
	// `plugin.param_set` takes (BUG-CTL-5). Reusing the model's own accessor
	// rather than re-deriving round() here is what keeps the two in step.
	const BoolModel* boolean = dynamic_cast<const BoolModel*>(model);
	QJsonObject out;
	out.insert(QStringLiteral("index"), index);
	out.insert(QStringLiteral("name"), model->displayName());
	out.insert(QStringLiteral("value"),
		boolean != nullptr ? (boolean->value() ? 1.0 : 0.0)
						   : static_cast<double>(model->value<float>()));
	out.insert(QStringLiteral("min"), static_cast<double>(model->minValue<float>()));
	out.insert(QStringLiteral("max"), static_cast<double>(model->maxValue<float>()));
	out.insert(QStringLiteral("step"), static_cast<double>(model->step<float>()));
	out.insert(QStringLiteral("type"),
		boolean != nullptr ? QStringLiteral("boolean") : QStringLiteral("number"));
	// stress-4: a parameter the plug-in owns (VST3 kIsReadOnly, CLAP_PARAM_IS_READONLY - a meter, an output,
	// DPF's "Buffer Size") says so, and plugin.param_set refuses it. Written only when true, so every other
	// parameter's object is what it was.
	if (isParameterReadOnly(model)) { out.insert(QStringLiteral("read_only"), true); }
	return out;
}

QJsonArray controlParameterList(const QList<AutomatableModel*>& models)
{
	QJsonArray parameters;
	for (int i = 0; i < models.size(); ++i)
	{
		parameters.append(controlParameterJson(models.at(i), i));
	}
	return parameters;
}

QJsonArray controlParameterList(Effect* effect)
{
	return controlParameterList(controlEffectParameters(effect));
}

QList<AutomatableModel*> controlInstrumentParameters(Instrument* instrument)
{
	QList<AutomatableModel*> models;
	if (instrument == nullptr) { return models; }
	for (int i = 0; i < instrument->parameterCount(); ++i)
	{
		AutomatableModel* model = instrument->parameterModel(i);
		if (model != nullptr) { models.append(model); }
	}
	appendLinkedModelGroupParameters(instrument, &models);
	return models;
}

QStringList parameterNames(const QList<AutomatableModel*>& models)
{
	QStringList names;
	for (const AutomatableModel* model : models) { names.append(model->displayName()); }
	return names;
}

//! The parameter at \a index, or a typed not_found.
AutomatableModel* parameterByIndex(const QList<AutomatableModel*>& models, int index,
	ControlResult* error)
{
	if (index < 0 || index >= models.size())
	{
		*error = ControlResult::failure(ControlErrorKind::NotFound,
			QStringLiteral("no parameter index %1 on this device (it has %2 parameters)")
				.arg(index).arg(models.size()));
		return nullptr;
	}
	return models.at(index);
}

//! The single parameter named \a name; an ambiguous name is invalid_args and an
//! unknown one is not_found, both naming what was found.
AutomatableModel* parameterByName(const QList<AutomatableModel*>& models, const QString& name,
	ControlResult* error)
{
	if (name.isEmpty())
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("give either 'name' or 'index'"));
		return nullptr;
	}

	QList<int> matches;
	for (int i = 0; i < models.size(); ++i)
	{
		if (models.at(i)->displayName() == name) { matches.append(i); }
	}
	if (matches.isEmpty())
	{
		*error = ControlResult::failure(ControlErrorKind::NotFound,
			QStringLiteral("'%1' is not a parameter of this device (%2 parameters: %3)")
				.arg(name).arg(models.size())
				.arg(parameterNames(models).join(QLatin1String(", "))));
		return nullptr;
	}
	if (matches.size() > 1)
	{
		QStringList indexes;
		for (int value : matches) { indexes.append(QString::number(value)); }
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("parameter name '%1' is ambiguous: %2 models carry it (indexes %3); "
				"address it with 'index'")
				.arg(name).arg(matches.size()).arg(indexes.join(QLatin1String(", "))));
		return nullptr;
	}
	return models.at(matches.first());
}

AutomatableModel* controlResolveParameterIn(const QList<AutomatableModel*>& models,
	const QString& name, int index, bool hasIndex, ControlResult* error)
{
	if (hasIndex) { return parameterByIndex(models, index, error); }
	return parameterByName(models, name, error);
}

AutomatableModel* controlResolveParameter(Effect* effect, const QString& name, int index,
	bool hasIndex, ControlResult* error)
{
	return controlResolveParameterIn(controlEffectParameters(effect), name, index, hasIndex, error);
}

QString controlPluginOwnName(const Plugin* plugin)
{
	// A hosted format's descriptor names the FORMAT ("VST3", "CLAP"); the plug-in's own name is its key's.
	const Plugin::Descriptor::SubPluginFeatures::Key& key = plugin->key();
	if (!key.name.isEmpty()) { return key.name; }
	return QString::fromUtf8(plugin->descriptor()->displayName);
}

QJsonObject controlEffectJson(Effect* effect, int index)
{
	QJsonObject out;
	out.insert(QStringLiteral("id"), control::effectIdOf(effect));
	out.insert(QStringLiteral("index"), index);
	out.insert(QStringLiteral("plugin"), QString::fromUtf8(effect->descriptor()->name));
	out.insert(QStringLiteral("display_name"), QString::fromUtf8(effect->descriptor()->displayName));
	out.insert(QStringLiteral("plugin_name"), controlPluginOwnName(effect));  // Rune 515: the plug-in's own name
	out.insert(QStringLiteral("delta"), effect->deltaTap().enabled());          // Rune W3: plugin.delta's switch
	out.insert(QStringLiteral("enabled"), effect->isEnabled());
	out.insert(QStringLiteral("processing"), effect->isProcessingAudio());
	out.insert(QStringLiteral("wet"), static_cast<double>(effect->wetLevel()));
	out.insert(QStringLiteral("latency_frames"), effect->latencyFrames());
	out.insert(QStringLiteral("parameters"), controlParameterList(effect));
	if (!effect->openableFileType().isEmpty())  // Rune lane 3 (D16): the model an amplifier runs
	{
		const Effect::OpenedFile file = effect->openedFile();
		out.insert(QStringLiteral("model_path"), file.path);
		out.insert(QStringLiteral("model_state"), file.state);
		out.insert(QStringLiteral("model_status"), file.status);
	}
	return out;
}

QString controlEffectStateXml(Effect* effect)
{
	QDomDocument doc;
	QDomElement root = doc.createElement(QStringLiteral("zenepluginstate"));
	root.setAttribute(QStringLiteral("version"), 1);
	root.setAttribute(QStringLiteral("plugin"), QString::fromUtf8(effect->descriptor()->name));
	const Plugin::Descriptor::SubPluginFeatures::Key& key = effect->key();
	const bool hosted = key.isValid() && !key.attributes.isEmpty();
	if (hosted)
	{
		// A hosted plugin's identity is its key (LADSPA: file + label; LV2: the
		// URI); the descriptor name alone ("ladspaeffect"/"lv2effect") would not
		// identify it, and it is shared by every device of the format.
		root.setAttribute(QStringLiteral("hosted_file"), key.attributes.value(QStringLiteral("file")));
		root.setAttribute(QStringLiteral("hosted_id"), key.attributes.value(QStringLiteral("plugin")));
		root.setAttribute(QStringLiteral("hosted_uri"), key.attributes.value(QStringLiteral("uri")));
	}
	doc.appendChild(root);

	QDomElement body = effect->saveState(doc, root);
	body.setAttribute(QStringLiteral("name"), QString::fromUtf8(effect->descriptor()->name));
	if (hosted) { body.appendChild(key.saveXML(doc)); }
	return doc.toString();
}

namespace
{

//! The attribute values of \a attributes that identify a hosted plugin: every
//! attribute but display metadata ("name" and VST2 "maker").
Plugin::Descriptor::SubPluginFeatures::Key::AttributeMap identityOf(
	Plugin::Descriptor::SubPluginFeatures::Key::AttributeMap attributes)
{
	attributes.remove(QStringLiteral("name"));
	attributes.remove(QStringLiteral("maker"));
	return attributes;
}

//! The reason a document's hosted_id (a LADSPA label, the "plugin" key attribute)
//! is not the device's, or an empty string when it is or the document has none.
QString hostedIdMismatch(const QDomElement& root,
	const Plugin::Descriptor::SubPluginFeatures::Key& key)
{
	const QString hostedId = root.attribute(QStringLiteral("hosted_id"));
	const QString deviceId = key.attributes.value(QStringLiteral("plugin"));
	if (hostedId.isEmpty() || hostedId == deviceId) { return QString(); }
	return QStringLiteral("the state file holds hosted plugin '%1'; this device is '%2'")
		.arg(hostedId, deviceId);
}

//! An empty string when a state document names the hosted plugin \a key, else
//! the reason it names another one.
//!
//! The root's hosted_id and hosted_uri only identify a LADSPA label or an LV2
//! URI. A VST3 key is (file, class) and a CLAP key is (file, id), so for those
//! formats both are empty and the document's own identity is hosted_file plus
//! the wrapper's <key> element (the last child of the body, where
//! controlEffectStateXml() appends it): state saved from one class or plugin ID
//! must not load into another. A document older than either of them carries no
//! such field and is not held to it.
QString hostedIdentityMismatch(const QDomElement& root, const QDomElement& body,
	const Plugin::Descriptor::SubPluginFeatures::Key& key)
{
	if (key.attributes.isEmpty()) { return QString(); }
	const QString deviceFile = key.attributes.value(QStringLiteral("file"));
	if (root.hasAttribute(QStringLiteral("hosted_file"))
		&& root.attribute(QStringLiteral("hosted_file")) != deviceFile)
	{
		return QStringLiteral("the state file holds hosted plugin file '%1'; this device is '%2'")
			.arg(root.attribute(QStringLiteral("hosted_file")), deviceFile);
	}
	const QDomElement keyElement = body.lastChildElement(QStringLiteral("key"));
	if (keyElement.isNull()) { return QString(); }
	const Plugin::Descriptor::SubPluginFeatures::Key documentKey(keyElement);
	if (identityOf(documentKey.attributes) == identityOf(key.attributes)) { return QString(); }
	return QStringLiteral("the state file holds a different hosted plugin than this device "
		"(its bundle, class or plugin ID does not match)");
}

} // namespace

ControlResult controlRestoreEffectState(Effect* effect, const QByteArray& xml)
{
	QDomDocument doc;
	QString parseError;
	int line = 0;
	int column = 0;
	if (!doc.setContent(xml, &parseError, &line, &column))
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("the state file is not valid XML: %1 (line %2, column %3)")
				.arg(parseError).arg(line).arg(column));
	}

	const QDomElement root = doc.documentElement();
	if (root.tagName() != QLatin1String("zenepluginstate"))
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("the state file is not a zenepluginstate document (root <%1>)")
				.arg(root.tagName()));
	}
	const QString plugin = QString::fromUtf8(effect->descriptor()->name);
	if (root.attribute(QStringLiteral("plugin")) != plugin)
	{
		return ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("the state file holds '%1' state; this device is '%2'")
				.arg(root.attribute(QStringLiteral("plugin")), plugin));
	}
	const Plugin::Descriptor::SubPluginFeatures::Key& key = effect->key();
	const QString hostedIdMessage = hostedIdMismatch(root, key);
	if (!hostedIdMessage.isEmpty())
	{
		return ControlResult::failure(ControlErrorKind::Refused, hostedIdMessage);
	}
	// An LV2 device is identified by its URI, and every LV2 effect shares the
	// descriptor name "lv2effect" - so without this check a state file written
	// for one LV2 plugin would be accepted by any other one.
	const QString hostedUri = root.attribute(QStringLiteral("hosted_uri"));
	const QString deviceUri = key.attributes.value(QStringLiteral("uri"));
	if (hostedUri != deviceUri)
	{
		return ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("the state file holds LV2 plugin '%1'; this device is '%2'")
				.arg(hostedUri.isEmpty() ? QStringLiteral("(none)") : hostedUri,
					deviceUri.isEmpty() ? QStringLiteral("(none)") : deviceUri));
	}

	const QDomElement body = root.firstChildElement(effect->nodeName());
	if (body.isNull())
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("the state file carries no <%1> element").arg(effect->nodeName()));
	}
	const QString identityMismatch = hostedIdentityMismatch(root, body, key);
	if (!identityMismatch.isEmpty())
	{
		return ControlResult::failure(ControlErrorKind::Refused, identityMismatch);
	}
	effect->restoreState(body);

	QJsonObject result;
	result.insert(QStringLiteral("restored"), true);
	result.insert(QStringLiteral("plugin"), plugin);
	return ControlResult::success(result);
}

} // namespace lmms
