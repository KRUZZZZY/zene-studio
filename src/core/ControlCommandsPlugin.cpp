/*
 * ControlCommandsPlugin.cpp - the plugin.list / load / unload / bypass commands
 *                             (SPEC A11-A16).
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

#include <QJsonArray>
#include <QJsonObject>

#include "ControlDevicePlacement.h"
#include "ControlDeviceSupport.h"
#include "ControlInstrumentCommands.h"

#include "ControlVocabulary.h"
#include "ControlRegistry.h"
#include "ControlReversibility.h"
#include "ControlStructuralSupport.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "PluginInstantiationFailure.h"

namespace lmms
{

using namespace control;  // the shared vocabulary lives in ControlVocabulary.h

namespace
{

// Bounds the state XML a transaction keeps. SPEC A16's fallback is a *bounded*
// snapshot, not an unbounded one.
constexpr int MaxSnapshotChars = 65536;

//! Which catalogue entries plugin.list returns for the given filters. The id
//! reported is the entry's index in the *whole* catalogue, never in the
//! filtered subset, so a dev-<n> means one device whatever the filter was.
//! (The id is the entry's stable number - see ControlDeviceEntry::number.)
bool matchesDeviceFilter(const ControlDeviceEntry& entry, const QString& format,
	const QString& kind, bool loadableOnly)
{
	if (!format.isEmpty() && entry.format != format) { return false; }
	if (!kind.isEmpty() && entry.kind != kind) { return false; }
	if (loadableOnly && !entry.loadable) { return false; }
	return true;
}

//! The state XML of \a effect, capped at MaxSnapshotChars.
QJsonObject stateSnapshot(Effect* effect)
{
	QJsonObject snapshot;
	QString xml = controlEffectStateXml(effect);
	const bool truncated = xml.size() > MaxSnapshotChars;
	if (truncated) { xml.clear(); }
	snapshot.insert(QStringLiteral("state_xml"), xml);
	snapshot.insert(QStringLiteral("state_truncated"), truncated);
	return snapshot;
}

//! The formats plugin.list filters by: "au" only on a build that hosts Audio Units (Q050-491).
QStringList pluginListFormats()
{
	QStringList formats{QStringLiteral("builtin"), QStringLiteral("ladspa"), QStringLiteral("lv2"),
		QStringLiteral("vst3"), QStringLiteral("clap")};
	if (controlAuHostingBuilt()) { formats << QStringLiteral("au"); }
	formats << QStringLiteral("vst2");  // Q050-481.1: listed after every format, like its entries
	return formats;
}

void registerPluginList(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("plugin.list");
	cmd.group = QStringLiteral("plugin");
	cmd.verb = QStringLiteral("list");
	cmd.description = QStringLiteral("Every device this build can load: built-in effect and "
		"instrument modules plus the devices of the shipped hosting formats (LADSPA, LV2, "
		"VST3 and CLAP), each with a dev-<n> id that is stable for the process: a device keeps its "
		"dev-<n> however the plug-in directory changes while Zene runs (a device added later gets a new "
		"number, a removed device's id is refused rather than re-pointed at another device). dev-<n> "
		"is a catalogue selector, not a persisted project id - a restart numbers the devices afresh - and 'loadable' says whether "
		"plugin.load accepts the entry. Each entry carries 'vendor' - who made it, as its own "
		"format reports it (\"Zene Studio\" for a built-in, the LADSPA maker, the LV2 author, "
		"the VST3 or CLAP factory's vendor; empty when the format reports none, which the "
		"device picker reads as \"Not reported\"). Format order is built-in, then LADSPA, then LV2, then "
		"VST3, then CLAP, then AU, so adding a host does not renumber the ids of the formats that were "
		"already there. macOS builds also list Audio Units (format 'au', from the system component "
		"registry; each entry carries its 'component' type:subtype:manufacturer and the "
		"'scan_cache_path' its quarantine entry uses); other builds have no 'au' format. VST2 instruments, "
		"then VST2 effects (format 'vst2', Q050-481.1/.2), come last: hosted through Carla, found by Carla's own out-of-process "
		"discovery under ZENE_VST2_PATH or else VST_PATH, the VST directory setting and ~/.vst; each carries "
		"its 'file', VST2 'unique_id', 'binary' (native, win64, win32) and 'bridged' (a Windows binary run "
		"through Carla's Wine bridge). None are listed when no Carla runtime is installed.");
	cmd.argsSchema = objectSchema({
		{QStringLiteral("format"), enumProperty(pluginListFormats())},
		{QStringLiteral("kind"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")},
			{QStringLiteral("enum"), QJsonArray{QStringLiteral("effect"),
				QStringLiteral("instrument"), QStringLiteral("tool"), QStringLiteral("other")}}}},
		{QStringLiteral("loadable_only"), booleanProperty()},
	});
	cmd.resultSchema = objectSchema({
		{QStringLiteral("devices"), arrayProperty()},
		{QStringLiteral("count"), integerProperty()},
		{QStringLiteral("total"), integerProperty()},
		{QStringLiteral("loadable_count"), integerProperty()},
		// Maps (format or kind -> count), so free-form: a closed objectSchema({}) refused every key.
		{QStringLiteral("counts_by_format"), objectProperty()},
		{QStringLiteral("counts_by_kind"), objectProperty()},
	});
	cmd.handler = [](const QJsonObject& args) {
		const QString format = args.value(QStringLiteral("format")).toString();
		const QString kind = args.value(QStringLiteral("kind")).toString();
		const bool loadableOnly = args.value(QStringLiteral("loadable_only")).toBool(false);
		const QList<ControlDeviceEntry> catalogue = controlDeviceCatalogue();

		QJsonArray list;
		QJsonObject byFormat;
		QJsonObject byKind;
		int loadable = 0;
		for (const ControlDeviceEntry& entry : catalogue)
		{
			if (!matchesDeviceFilter(entry, format, kind, loadableOnly)) { continue; }
			list.append(controlDeviceJson(entry));
			byFormat.insert(entry.format, byFormat.value(entry.format).toInt() + 1);
			byKind.insert(entry.kind, byKind.value(entry.kind).toInt() + 1);
			if (entry.loadable) { ++loadable; }
		}

		QJsonObject result;
		result.insert(QStringLiteral("devices"), list);
		result.insert(QStringLiteral("count"), list.size());
		result.insert(QStringLiteral("total"), catalogue.size());
		result.insert(QStringLiteral("loadable_count"), loadable);
		result.insert(QStringLiteral("counts_by_format"), byFormat);
		result.insert(QStringLiteral("counts_by_kind"), byKind);
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

//! Appends \a entry to the target's chain and describes the new instance.
ControlResult loadEffect(const ControlTarget& target, const ControlDeviceEntry& entry,
	int deviceIndex, const QJsonObject& args)
{
	ControlResult error;
	EffectChain* chain = resolveDeviceChain(target, args, &error);
	if (chain == nullptr) { return error; }
	// The chain's switch as it stood before the append: appending a device switches a chain on, and the load's
	// undo - which takes that device off again - must put the switch back where the user left it (new-p14-80).
	const bool chainWasEnabled = chain->isEnabled();
	Effect* effect = controlInstantiateDevice(entry, chain, &error);
	if (effect == nullptr) { return error; }
	const int position = args.contains(QStringLiteral("position")) ? args.value(QStringLiteral("position")).toInt() : -1;
	const int index = placeEffect(chain, effect, position);

	// SPEC A16: an APPENDED effect carries only defaults, so the inverse is the
	// OPERATION and it is exact - ONE action step unloads the instance it
	// created, and its redo instantiates the same catalogue entry again. (An
	// instrument REPLACEMENT has no such inverse: see loadInstrument.) The step
	// finds the chain again by its target's id and the device by its slot: a
	// removed track and its undo rebuild both as new objects.
	control::journalEffectLoad(chain, effect, entry, index, chainWasEnabled);

	QJsonObject result;
	result.insert(QStringLiteral("target"), target.id);
	result.insert(QStringLiteral("kind"), QStringLiteral("effect"));
	result.insert(QStringLiteral("id"), control::effectIdOf(effect));
	result.insert(QStringLiteral("index"), index);
	result.insert(QStringLiteral("chain"), args.value(QStringLiteral("chain")).toInt(0));
	result.insert(QStringLiteral("device"), control::deviceId(deviceIndex));
	result.insert(QStringLiteral("plugin"), QString::fromUtf8(effect->descriptor()->name));
	result.insert(QStringLiteral("display_name"),
		QString::fromUtf8(effect->descriptor()->displayName));

	QJsonObject transaction;
	transaction.insert(QStringLiteral("before"),
		QJsonObject{{QStringLiteral("target"), target.id},  // the count before the new one, wherever 'position' put it
			{QStringLiteral("devices_on_target"), static_cast<int>(chain->effects().size()) - 1}});
	transaction.insert(QStringLiteral("inverse"),
		QJsonObject{{QStringLiteral("op"), QStringLiteral("plugin.unload")},
			{QStringLiteral("args"),
				QJsonObject{{QStringLiteral("target"), target.id},
					{QStringLiteral("plugin"), control::effectIdOf(effect)}}}});
	transaction.insert(QStringLiteral("reversible"), true);
	transaction.insert(QStringLiteral("mechanism"),
		QStringLiteral("action checkpoint: the recorded undo step unloads the device this command "
			"appended, through the same EffectChain::removeEffect + deleteLater path "
			"plugin.unload uses; an appended effect carries only defaults, so unloading it "
			"restores the chain exactly"));
	result.insert(QStringLiteral("__transaction"), transaction);
	return ControlResult::success(result);
}

//! Q050-359: the answer of a refused load is the instrument the track kept, which can be of the very module that was
//! asked for (two CLAP devices share one name), so the outcome is read from `refused`, not from the name alone.
bool loadWasRefused(bool refused, const Instrument* instrument, const QString& pluginName)
{
	return refused || instrument == nullptr || QString::fromUtf8(instrument->descriptor()->name) != pluginName;
}

//! The refusal reply; Q050-491: the host module's own reason (an Audio Unit's typed instantiation error) follows, as
//! controlInstantiateDevice() does for an effect.
ControlResult instrumentRefusal(const QString& pluginName)
{
	const QString reason = pluginload::takeInstantiationFailure();
	const QString refusal = QStringLiteral("the engine could not load instrument '%1'").arg(pluginName);
	return ControlResult::failure(ControlErrorKind::Refused,
		reason.isEmpty() ? refusal : QStringLiteral("%1: %2").arg(refusal, reason));
}

//! Replaces the instrument of an instrument track.
ControlResult loadInstrument(const ControlTarget& target, const ControlDeviceEntry& entry,
	int deviceIndex)
{
	if (target.instrumentTrack == nullptr)
	{
		return ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("'%1' is a %2 target: an instrument loads onto an instrument track")
				.arg(target.id, target.typeName));
	}
	const Instrument* previousInstrument = target.instrumentTrack->instrument();
	const QString previous = previousInstrument != nullptr
		? QString::fromUtf8(previousInstrument->descriptor()->name)
		: QString();

	ControlResult error;
	QString pluginName;
	Plugin::Descriptor::SubPluginFeatures::Key key;
	bool useKey = false;
	if (!controlDeviceModule(entry, &pluginName, &key, &useKey, &error)) { return error; }
	if (!controlPluginIsInstantiable(pluginName, &error)) { return error; }
	pluginload::takeInstantiationFailure();  // a reason an earlier load left is not this load's
	bool refused = false;
	Instrument* instrument = target.instrumentTrack->loadInstrument(pluginName,
		useKey ? &key : nullptr, false, &refused);
	if (loadWasRefused(refused, instrument, pluginName)) { return instrumentRefusal(pluginName); }

	QJsonObject result;
	result.insert(QStringLiteral("target"), target.id);
	result.insert(QStringLiteral("kind"), QStringLiteral("instrument"));
	result.insert(QStringLiteral("id"), QStringLiteral("inst"));
	result.insert(QStringLiteral("device"), control::deviceId(deviceIndex));
	result.insert(QStringLiteral("plugin"), pluginName);
	result.insert(QStringLiteral("display_name"),
		entry.displayName.isEmpty() ? entry.name : entry.displayName);
	result.insert(QStringLiteral("previous_plugin"), previous);

	QJsonObject transaction;
	transaction.insert(QStringLiteral("before"),
		QJsonObject{{QStringLiteral("target"), target.id},
			{QStringLiteral("plugin"), previous}});
	transaction.insert(QStringLiteral("inverse"),
		QJsonObject{});
	transaction.insert(QStringLiteral("reversible"), false);
	transaction.insert(QStringLiteral("mechanism"),
		QStringLiteral("snapshot only: replacing an instrument has no ProjectJournal checkpoint "
			"and the replaced instrument's state is not preserved"));
	result.insert(QStringLiteral("__transaction"), transaction);
	return ControlResult::success(result);
}

void registerPluginLoad(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("plugin.load");
	cmd.group = QStringLiteral("plugin");
	cmd.verb = QStringLiteral("load");
	cmd.description = QStringLiteral("Load a device by its dev-<n> id: an effect onto a track's "
		"device chain or a mixer channel's insert chain, an instrument onto an instrument track. "
		"Returns the new instance id (fx-<n>, or inst for an instrument). Headless-safe: it "
		"declares no 'requires' at all, because no editor is created here - neither a built-in "
		"plugin view nor an LV2 UI. An LV2 device whose bundle ships a GUI loads and is fully "
		"parametrisable through plugin.param_get / plugin.param_set on a display-less instance. "
		"Optional for an effect: `chain` (default 0) puts it on parallel chain n of a mixer "
		"channel's rack (rack.add_chain), and `position` (0 = first) inserts it at that slot "
		"instead of appending; the reply's `index` is the slot it landed in. Q050-111: a `target` of clip-<n> (an audio "
		"clip) puts the effect on that clip's OWN chain - realtime, processing that clip alone before the track sums "
		"its clips; plugin.unload / plugin.bypass / plugin.move / plugin.param_set take the same clip-<n> target, and "
		"dsp.get_state reads it.");
	cmd.argsSchema = objectSchema(
		{{QStringLiteral("target"), stringProperty()},
			{QStringLiteral("device"), stringProperty()},
			{QStringLiteral("chain"), integerProperty(0, 64)},
			{QStringLiteral("position"), integerProperty(0, 1024)}},
		{QStringLiteral("target"), QStringLiteral("device")});
	cmd.resultSchema = objectSchema({
		{QStringLiteral("target"), stringProperty()},
		{QStringLiteral("kind"), stringProperty()},
		{QStringLiteral("id"), stringProperty()},
		{QStringLiteral("plugin"), stringProperty()},
		{QStringLiteral("device"), stringProperty()},
		{QStringLiteral("display_name"), stringProperty()},
		{QStringLiteral("index"), numberProperty()},
		{QStringLiteral("chain"), integerProperty()},
		{QStringLiteral("previous_plugin"), stringProperty()},
	});
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) {
		ControlTarget target;
		ControlResult error;
		if (!resolveControlTarget(args.value(QStringLiteral("target")).toString(), &target, &error))
		{
			return error;
		}
		ControlDeviceEntry entry;
		int deviceIndex = -1;
		if (!controlDeviceById(args.value(QStringLiteral("device")).toString(), &entry,
				&deviceIndex, &error))
		{
			return error;
		}
		if (entry.kind != QLatin1String("instrument")) { return loadEffect(target, entry, deviceIndex, args); }
		if (args.contains(QStringLiteral("chain")) || args.contains(QStringLiteral("position")))
		{
			return ControlResult::failure(ControlErrorKind::InvalidArgs,
				QStringLiteral("`chain` and `position` place an effect; an instrument replaces the track's instrument"));
		}
		return loadInstrument(target, entry, deviceIndex);
	};
	registry.registerCommand(cmd);
}

void registerPluginUnload(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("plugin.unload");
	cmd.group = QStringLiteral("plugin");
	cmd.verb = QStringLiteral("unload");
	cmd.description = QStringLiteral("Remove a device instance (fx-<n>) from a track's chain, a "
		"mixer channel or an audio clip's own chain (clip-<n>). When its state fits the capture cap and the undo stack is addressable, "
		"one control.undo re-instantiates the same plugin at the same index with its settings "
		"restored. If state exceeds the cap, 'state_xml' is empty and 'state_truncated' is true; "
		"its settings cannot be manually restored from that snapshot. When state fits the cap but no inverse is "
		"recorded, the transaction's 'before' snapshot contains usable XML for a manual rebuild.");
	cmd.argsSchema = objectSchema(
		{{QStringLiteral("target"), stringProperty()},
			{QStringLiteral("plugin"), stringProperty()}},
		{QStringLiteral("target"), QStringLiteral("plugin")});
	cmd.resultSchema = objectSchema({
		{QStringLiteral("target"), stringProperty()},
		{QStringLiteral("removed"), stringProperty()},
		{QStringLiteral("plugin"), stringProperty()},
		{QStringLiteral("index"), integerProperty()},
		{QStringLiteral("reversible"), booleanProperty()},
		{QStringLiteral("count"), integerProperty()},
	});
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) {
		ControlTarget target;
		ControlResult error;
		if (!resolveControlTarget(args.value(QStringLiteral("target")).toString(), &target, &error))
		{
			return error;
		}
		const QString pluginId = args.value(QStringLiteral("plugin")).toString();
		Effect* effect = resolveControlEffect(target, pluginId, &error);
		if (effect == nullptr) { return error; }
		const QString pluginName = QString::fromUtf8(effect->descriptor()->name);
		// The device's own chain: a rack chain's device is found by its id too (MX-102).
		EffectChain* chain = effect->effectChain();
		const std::vector<Effect*>& effects = chain->effects();
		const auto it = std::find(effects.begin(), effects.end(), effect);
		const int index = static_cast<int>(std::distance(effects.begin(), it));
		QJsonObject snapshot = stateSnapshot(effect);
		const bool stateTruncated = snapshot.value(QStringLiteral("state_truncated")).toBool();
		snapshot.insert(QStringLiteral("target"), target.id);
		snapshot.insert(QStringLiteral("index"), index);
		snapshot.insert(QStringLiteral("plugin"), pluginName);

		// SPEC A16 deliverable 5 / task #664: the removal is RECORDED before it
		// happens, and by the one implementation both this command and the
		// product's own rack share (control::journalEffectRemoval). The
		// difference it makes is the point: a removed device used to be
		// `reversible: false` - "snapshot only, rebuild it by hand from
		// before.state_xml" - because a deleted Effect has no live object a
		// checkpoint could restore. The recorded structural step RE-INSTANTIATES
		// it, at the index it was removed from, with its settings.
		const bool reversible = control::journalEffectRemoval(chain, effect, index);
		control::detachEffect(chain, effect);
		// Same lifetime as the rack's own delete: the audio engine may still
		// hold the pointer for the period in flight.
		effect->deleteLater();

		QJsonObject result;
		result.insert(QStringLiteral("target"), target.id);
		result.insert(QStringLiteral("removed"), pluginId);
		result.insert(QStringLiteral("plugin"), pluginName);
		result.insert(QStringLiteral("index"), index);
		result.insert(QStringLiteral("reversible"), reversible);
		result.insert(QStringLiteral("count"), static_cast<int>(chain->effects().size()));

		QJsonObject transaction;
		transaction.insert(QStringLiteral("before"), snapshot);
		const QString inverseNote = reversible
			? QStringLiteral("the recorded undo step re-instantiates the same dev-<n> at index %1 "
				"with its captured settings, so no reload is needed by hand").arg(index)
			: stateTruncated
				? QStringLiteral("reload the same dev-<n>; no usable state snapshot was captured, "
					"so before.state_xml cannot restore its settings")
				: QStringLiteral("reload the same dev-<n>, then plugin.state_load from "
					"'before.state_xml' written to a file");
		transaction.insert(QStringLiteral("inverse"),
			QJsonObject{{QStringLiteral("op"), QStringLiteral("plugin.load")},
				{QStringLiteral("args"),
					QJsonObject{{QStringLiteral("target"), target.id},
						{QStringLiteral("note"), inverseNote}}}});
		transaction.insert(QStringLiteral("reversible"), reversible);
		QString mechanism;
		if (reversible)
		{
			mechanism = QStringLiteral("action checkpoint (structural step): the device's own state "
				"document (controlEffectStateXml - including the sub-plugin key that identifies "
				"a hosted plugin) is captured before the removal, and the recorded undo step "
				"re-instantiates the device through the chain's own instantiate path and puts "
				"the settings back, at the index it was removed from. The document's measured "
				"size is charged to the undo stack's byte budget, so a long run of removals is "
				"evicted like any other step");
		}
		else if (stateTruncated)
		{
			mechanism = QStringLiteral("state unavailable: this device's state document exceeds "
				"the %1-character cap, so no inverse was recorded and no usable state snapshot "
				"was captured").arg(control::StructuralSnapshotLimit);
		}
		else
		{
			mechanism = QStringLiteral("snapshot only: no inverse was recorded because the engine's "
				"undo stack is not addressable; 'before.state_xml' is a usable record for a "
				"manual rebuild");
		}
		transaction.insert(QStringLiteral("mechanism"), mechanism);
		result.insert(QStringLiteral("__transaction"), transaction);
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

void registerPluginBypass(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("plugin.bypass");
	cmd.group = QStringLiteral("plugin");
	cmd.verb = QStringLiteral("bypass");
	cmd.description = QStringLiteral("Switch a device instance off or on. This drives the same "
		"enabled control the rack's On/Off LED drives, so a bypassed device reports "
		"processing=false in dsp.get_state. Reversible through the ProjectJournal.");
	cmd.argsSchema = objectSchema(
		{{QStringLiteral("target"), stringProperty()},
			{QStringLiteral("plugin"), stringProperty()},
			{QStringLiteral("bypass"), booleanProperty()}},
		{QStringLiteral("target"), QStringLiteral("plugin"), QStringLiteral("bypass")});
	cmd.resultSchema = objectSchema({
		{QStringLiteral("target"), stringProperty()},
		{QStringLiteral("plugin"), stringProperty()},
		{QStringLiteral("enabled"), booleanProperty()},
		{QStringLiteral("processing"), booleanProperty()},
	});
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) {
		ControlTarget target;
		ControlResult error;
		if (!resolveControlTarget(args.value(QStringLiteral("target")).toString(), &target, &error))
		{
			return error;
		}
		const QString pluginId = args.value(QStringLiteral("plugin")).toString();
		Effect* effect = resolveControlEffect(target, pluginId, &error);
		if (effect == nullptr) { return error; }

		const bool previouslyEnabled = effect->isEnabled();
		const bool wanted = !args.value(QStringLiteral("bypass")).toBool();
		effect->setEnabled(wanted);

		QJsonObject result;
		result.insert(QStringLiteral("target"), target.id);
		result.insert(QStringLiteral("plugin"), pluginId);
		result.insert(QStringLiteral("enabled"), effect->isEnabled());
		result.insert(QStringLiteral("processing"), effect->isProcessingAudio());

		// new-p23-15: the enabled MODEL refuses an equal value before it writes
		// (AutomatableModel::setValue returns ahead of addJournalCheckPoint), so a
		// call that asks for the state the effect already has pushes no journal
		// step. Recording a transaction for it anyway put a record that describes
		// no step - downgraded to reversible:false - on top of the last real edit,
		// and control.undo reads the newest record first: it refused
		// 'irreversible' while the edit the caller meant to take back stayed in
		// place. Nothing changed, so nothing is recorded; the registry's own no-op
		// rule (ControlRegistry::changedNothing) then reports changed:false and
		// leaves the journal, the record list and any coalescing run alone.
		if (wanted != previouslyEnabled)
		{
			QJsonObject transaction;
			transaction.insert(QStringLiteral("before"),
				QJsonObject{{QStringLiteral("enabled"), previouslyEnabled}});
			// `bypass` and `enabled` are OPPOSITE flags - the handler above applies
			// setEnabled(!bypass) - so the inverse restores the state the command found
			// by asking for !previouslyEnabled. Storing previouslyEnabled here re-applied
			// the change instead of undoing it: bypassing an enabled effect recorded an
			// inverse that bypassed it again.
			transaction.insert(QStringLiteral("inverse"),
				QJsonObject{{QStringLiteral("op"), QStringLiteral("plugin.bypass")},
					{QStringLiteral("args"),
						QJsonObject{{QStringLiteral("target"), target.id},
							{QStringLiteral("plugin"), pluginId},
							{QStringLiteral("bypass"), !previouslyEnabled}}}});
			transaction.insert(QStringLiteral("reversible"), true);
			transaction.insert(QStringLiteral("mechanism"),
				QStringLiteral("ProjectJournal (Effect enabled-model checkpoint)"));
			result.insert(QStringLiteral("__transaction"), transaction);
		}
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

} // namespace

void registerPluginDeviceCommands(ControlRegistry& registry)
{
	registerPluginList(registry);
	registerPluginLoad(registry);
	registerPluginUnload(registry);
	registerPluginBypass(registry);
}

void registerPluginCommands(ControlRegistry& registry)
{
	registerPluginDeviceCommands(registry);
	registerPluginParameterCommands(registry);
	registerPluginStateCommands(registry);
	registerPluginBusCommands(registry);   // 0.5.0 MX-114: output buses
	registerPluginPartCommands(registry);  // 0.5.0 MX-114: MIDI parts
}

} // namespace lmms
