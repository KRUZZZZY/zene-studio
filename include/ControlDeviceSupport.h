/*
 * ControlDeviceSupport.h - shared helpers for the plugin.* / dsp.* and
 *                          settings.* command groups (SPEC A11-A14).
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

#ifndef LMMS_CONTROL_DEVICE_SUPPORT_H
#define LMMS_CONTROL_DEVICE_SUPPORT_H

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>

#include "ControlRegistry.h"
#include "lmms_export.h"
#include "Plugin.h"

namespace lmms
{

class AudioPortsModel;
class AutomatableModel;
class Effect;
class EffectChain;
class Instrument;
class InstrumentTrack;
class Track;

//! One device of the build's catalogue: a built-in plugin module or a plugin
//! hosted from one of the formats the build includes (LADSPA and LV2 in this
//! tree).
struct ControlDeviceEntry
{
	QString name;        //!< plugin name ("amplifier"), LADSPA label ("amp_mono")
	                     //!< or, for LV2, the plugin URI
	QString displayName; //!< human name ("Amplifier")
	QString format;      //!< "builtin" | "ladspa" | "lv2" | "vst3" | "clap" | "au" | "vst2"
	QString kind;        //!< "effect" | "instrument" | "tool" | "other"
	QString file;        //!< LADSPA file stem, empty for other formats
	QString label;       //!< LADSPA label, empty for other formats
	QString uri;         //!< LV2 plugin URI, empty for other formats
	QString className;   //!< VST3 class name, empty for other formats
	QString component;   //!< Audio Unit "type:subtype:manufacturer" (Q050-491), empty for other formats
	QString vst2Id;      //!< VST2 unique id, decimal (Q050-481.1), empty for other formats
	QString vst2Binary;  //!< VST2 binary kind: "native" | "win64" | "win32" (Q050-481.1), empty for other formats
	bool loadable;       //!< plugin.load accepts this entry
	//! The n of this device's dev-<n> id, as controlDeviceCatalogue() numbered it (cluster
	//! new-p9-80): the number the process issued to this device's identity, NOT the entry's
	//! position in the list. -1 on an entry nobody numbered (a hand-built one).
	int number = -1;
};

//! Appends this build's VST3 classes to \a out, through the VST3 hosts' own
//! discovery path (the SubPluginFeatures::listSubPluginKeys() dispatch the
//! plug-in browser uses) - not a second scanner. A no-op when the build has no
//! VST3 host (WANT_VST3=OFF), so the catalogue is simply built-in + LADSPA +
//! LV2 there. Called by controlDeviceCatalogue() after the LV2 block, which is
//! what keeps the dev-<n> ids of the formats that were already there.
LMMS_EXPORT void controlVst3DeviceEntries(QList<ControlDeviceEntry>* out);

//! Appends this build's LV2 devices to \a out, through the LV2 host module's
//! own discovery path (the SubPluginFeatures::listSubPluginKeys() dispatch the
//! effect and instrument select dialogs use) - not a second scanner. A no-op
//! when the build has no LV2 host or the process has no LV2 world, so the
//! catalogue is simply built-in + LADSPA there. Called by
//! controlDeviceCatalogue() after the LADSPA block.
LMMS_EXPORT void controlLv2DeviceEntries(QList<ControlDeviceEntry>* out);

//! Appends this build's CLAP classes to \a out, through the CLAP hosts' own
//! discovery path (the SubPluginFeatures::listSubPluginKeys() dispatch
//! ClapSubPluginFeatures implements, which walks the product's plug-in
//! directory for *.clap modules) - not a second scanner. A no-op when the
//! build has no CLAP host (WANT_CLAP=OFF or no headers), so the catalogue is
//! simply built-in + LADSPA + LV2 + VST3 there. Called by
//! controlDeviceCatalogue() after the VST3 block, which is what keeps the
//! dev-<n> ids of the formats that were already there.
LMMS_EXPORT void controlClapDeviceEntries(QList<ControlDeviceEntry>* out);

//! Q050-491: appends this build's Audio Unit (AUv2) components to \a out, through the AU hosts' own
//! discovery (the system component registry, behind SubPluginFeatures::listSubPluginKeys()). The
//! hosts are built on macOS only, so everywhere else this is a no-op and plugin.list has no "au"
//! format. Called after the CLAP block, so the formats already there keep their dev-<n> ids.
LMMS_EXPORT void controlAuDeviceEntries(QList<ControlDeviceEntry>* out);

//! Q050-481.1: appends the VST2 instruments the Carla-backed VST2 host (plugins/CarlaVst2, module
//! "carlavst2") discovers, through its own SubPluginFeatures::listSubPluginKeys() - Carla's
//! out-of-process discovery tools, native and through Wine - and then (Q050-481.2) the VST2 effects
//! of plugins/CarlaVst2Effect ("carlavst2effect"). A no-op when the build has no such host or no
//! Carla runtime is installed. Called after every other format, so no existing dev-<n> moves.
LMMS_EXPORT void controlVst2DeviceEntries(QList<ControlDeviceEntry>* out);

//! The build's device catalogue as discovered right now: built-in effects,
//! built-in instruments, LADSPA (sorted by name), then LV2, VST3, CLAP, AU and
//! VST2. Every entry carries its stable number (ControlDeviceEntry::number): the
//! process keeps an append-only table from a device's identity (format, name,
//! file, label, uri, className, component, vst2Id) to its n, so a device keeps
//! its dev-<n> for the life of the process however the plug-in directory changes
//! - a device that appears later gets a NEW n, a device that goes away leaves its
//! n unused, and nothing is ever renumbered (cluster new-p9-80). The first
//! catalogue of a process is numbered in list order, so a fresh process numbers
//! the devices it finds exactly as every earlier build did.
LMMS_EXPORT QList<ControlDeviceEntry> controlDeviceCatalogue();

//! Test seam (cluster new-p9-80): the catalogue controlDeviceCatalogue() reports
//! instead of discovering this build's plug-ins, so a regression can change the
//! catalogue between a listing and a load deterministically, on every platform
//! and every plug-in-host option. nullptr restores the real discovery; only a
//! test sets it, and the product never does.
using ControlDeviceCatalogueSource = QList<ControlDeviceEntry> (*)();
LMMS_EXPORT void controlDeviceCatalogueSetSourceForTest(ControlDeviceCatalogueSource source);

//! The device whose dev-<n> id is \a id, found by its identity in a fresh
//! discovery; \a index receives n (the entry's own stable number, never its
//! position). InvalidArgs for a malformed id, NotFound for an n this process
//! never issued, Refused for an n it issued to a device the build no longer
//! lists - an id never loads a different device than the one it was handed out
//! for.
LMMS_EXPORT bool controlDeviceById(const QString& id, ControlDeviceEntry* entry, int* index,
	ControlResult* error);

//! JSON for one catalogue entry (the plugin.list element shape); its id is the
//! entry's stable number.
LMMS_EXPORT QJsonObject controlDeviceJson(const ControlDeviceEntry& entry);

//! Who made @a entry, as its own format reports it: "Zene Studio" for a
//! built-in, the LADSPA maker's string, the LV2 author's name, or the VST3 /
//! CLAP vendor the module's own factory reported when the catalogue listed it
//! (PluginVendors.h). Empty when the format reports none. The single
//! implementation both plugin.list (controlDeviceJson above) and the device
//! picker (gui::devicelabels::vendorOf, which adds the "Not reported" words)
//! read, so the wire and the window cannot disagree.
LMMS_EXPORT QString controlDeviceVendor(const ControlDeviceEntry& entry);

//! A plugin.* target: a Song track, a mixer channel or (Q050-111) an audio clip, and the effect chain it owns.
struct ControlTarget
{
	QString id;                      //!< "trk-<n>" / "ch-<n>" / "clip-<n>"
	QString kind;                    //!< "track" | "channel" | "clip"
	QString typeName;                //!< the track's type, or "channel"
	EffectChain* chain = nullptr;    //!< never null on success
	InstrumentTrack* instrumentTrack = nullptr;
};

//! Resolves "trk-<n>", "ch-<n>" or "clip-<n>" (an audio clip's own effects, Q050-111); false and *error set
//! on failure.
LMMS_EXPORT bool resolveControlTarget(const QString& id, ControlTarget* target, ControlResult* error);

/*! Q050-155.2: how many channels the bus a device in @a targetId ("ch-<n>", "trk-<n>", ...) addresses through its
 *  pins: N for a mixer channel set to discrete-N (its devices see every channel by index), 2 for any other host. */
LMMS_EXPORT int controlHostBusChannels(const QString& targetId);
/*! The speaker names (L, R, C, LFE, Ls, Rs, ...) of the bus a device in @a targetId addresses, in channel order -
 *  one per controlHostBusChannels() channel. Empty when the host has no named layout (stereo, mono, discrete-N). */
LMMS_EXPORT QStringList controlHostBusSpeakers(const QString& targetId);
//! Q050-155.2: grows @a model's track channels to its host bus (controlHostBusChannels) - never shrinks them.
LMMS_EXPORT void fitPinsToHostBus(const QString& targetId, AudioPortsModel* model);

//! The effect addressed by \a pluginId ("fx-<n>") inside \a target.
LMMS_EXPORT Effect* resolveControlEffect(const ControlTarget& target, const QString& pluginId,
	ControlResult* error);

//! Named automatable models of \a effect in the engine's own QObject child
//! order. Same rule as Instrument::parameterCount(): only models with a
//! non-empty display name are user-facing parameters. Allocates - control
//! thread only.
LMMS_EXPORT QList<AutomatableModel*> controlEffectParameters(Effect* effect);

//! The same list for an instrument, through Instrument's own parameter API: the live parameters a
//! panel shows or a knob drives, in stable order. It carries no index, so use
//! controlInstrumentParameterSlots() for anything that addresses a parameter by index.
LMMS_EXPORT QList<AutomatableModel*> controlInstrumentParameters(Instrument* instrument);

//! Appends the named ports of \a device's LinkedModelGroups in their stable order (the order the
//! slot list and controlEffectParameters() both use; not a command surface). Allocates.
LMMS_EXPORT void controlAppendLinkedModelGroupParameters(QObject* device,
	QList<AutomatableModel*>* models);

/*! One device parameter and the index the indexed commands address it by (cluster new-p14-118).
 *
 * \a index is the parameter's stable slot: it names the same model for as long as the device lives,
 * so an index a client read in one reply still names that model in the next one. A parameter that is
 * destroyed keeps its index (it then names nothing, and the index is never given to another model),
 * and a parameter the device gains later takes the next free index - never one already handed out,
 * and never one of the linked-model-group ports a hosted device publishes. \a model is null for a
 * destroyed slot, so a caller that walks the list must skip it.
 *
 * These accessors walk the QObject tree and allocate: control/GUI thread only, never the audio thread.
 */
struct ControlParameter
{
	int index = -1;
	AutomatableModel* model = nullptr;
};

//! The instrument's parameters as stable slots, destroyed slots included (model null).
LMMS_EXPORT QList<ControlParameter> controlInstrumentParameterSlots(Instrument* instrument);

//! The effect's parameters as (index, model) pairs; an effect keeps today's rule, where the index is
//! the position in controlEffectParameters().
LMMS_EXPORT QList<ControlParameter> controlEffectParameterSlots(Effect* effect);

//! One parameter as plugin.param_get reports it.
LMMS_EXPORT QJsonObject controlParameterJson(const AutomatableModel* model, int index);

//! Every parameter of \a effect (or of any model list).
LMMS_EXPORT QJsonArray controlParameterList(Effect* effect);
LMMS_EXPORT QJsonArray controlParameterList(const QList<AutomatableModel*>& models);
//! Every live parameter of \a parameters, each carrying its own stable index; destroyed slots are
//! not reported (the entries that are keep the index they were handed out with).
LMMS_EXPORT QJsonArray controlParameterList(const QList<ControlParameter>& parameters);

//! Resolves a parameter by \a name or \a index (exactly one must be given).
//! An ambiguous name is a typed invalid_args naming the candidate indexes.
LMMS_EXPORT AutomatableModel* controlResolveParameterIn(const QList<AutomatableModel*>& models,
	const QString& name, int index, bool hasIndex, ControlResult* error);
//! The same resolution against stable slots: \a index is a control index, and a slot whose parameter
//! was destroyed is a typed not_found naming that index instead of a different parameter.
LMMS_EXPORT AutomatableModel* controlResolveParameterIn(const QList<ControlParameter>& parameters,
	const QString& name, int index, bool hasIndex, ControlResult* error);
LMMS_EXPORT AutomatableModel* controlResolveParameter(Effect* effect, const QString& name,
	int index, bool hasIndex, ControlResult* error);

//! The parameters of the device \a pluginId names on \a target ("inst" a track's instrument, else an
//! fx-<n>), plus the device's plugin name - what plugin.param_get lists. False and *error otherwise.
LMMS_EXPORT bool controlDeviceParameters(const ControlTarget& target, const QString& pluginId,
	QList<AutomatableModel*>* models, QString* pluginName, ControlResult* error);

//! The same device's parameters as stable slots, in the order the indexed commands address them.
LMMS_EXPORT bool controlDeviceParameterSlots(const ControlTarget& target, const QString& pluginId,
	QList<ControlParameter>* parameters, QString* pluginName, ControlResult* error);

//! The effect as dsp.get_state reports it, addressing it as "fx-<index>".
LMMS_EXPORT QJsonObject controlEffectJson(Effect* effect, int index);

//! The effect's own state XML, wrapped in this fork's container element
//! (<zenepluginstate plugin="..." ladspa_file="..." ladspa_label="...">).
LMMS_EXPORT QString controlEffectStateXml(Effect* effect);

//! Restores \a effect from a document written by controlEffectStateXml().
//! Refuses (typed) when the document was written for a different device.
LMMS_EXPORT ControlResult controlRestoreEffectState(Effect* effect, const QByteArray& xml);

//! "Add an effect to this chain" for a built-in or hosted device.
LMMS_EXPORT Effect* controlInstantiateDevice(const ControlDeviceEntry& entry, EffectChain* chain,
	ControlResult* error);

//! Which plugin module instantiates \a entry and with which SubPluginFeatures
//! key - the same key shape the effect/instrument select dialogs build (LADSPA:
//! file + label; LV2: the URI).
//! \param pluginName receives the module to instantiate ("amplifier",
//!        "ladspaeffect" or "lv2effect").
//! \param key receives the sub-plugin key; \param useKey says whether the
//!        engine's instantiate call must be given it (false for a built-in,
//!        whose plugin name alone selects it).
//! False and *error set when this build does not ship the host the entry needs.
LMMS_EXPORT bool controlDeviceModule(const ControlDeviceEntry& entry, QString* pluginName,
	Plugin::Descriptor::SubPluginFeatures::Key* key, bool* useKey, ControlResult* error);

//! The same for a VST3 entry: the host module ("vst3effect" / "vst3instrument")
//! and the (file, class) key its own SubPluginFeatures resolves - the key shape
//! plugins/Vst3Effect/Vst3SubPluginFeatures.h builds and a saved project stores.
//! False and *error set when this build has no VST3 host, when the entry names
//! no class, or when the bundle it named is gone.
LMMS_EXPORT bool controlVst3DeviceModule(const ControlDeviceEntry& entry, QString* pluginName,
	Plugin::Descriptor::SubPluginFeatures::Key* key, bool* useKey, ControlResult* error);

//! The same for a CLAP entry: the host module ("clapeffect" / "clapinstrument")
//! and the (file, id) key its own SubPluginFeatures resolves - the key shape
//! plugins/ClapEffect/ClapSubPluginFeatures.cpp builds (module path plus the
//! plug-in's own CLAP id) and a saved project stores. False and *error set when
//! this build has no CLAP host, when the entry names no plug-in id, or when the
//! module it named is gone.
LMMS_EXPORT bool controlClapDeviceModule(const ControlDeviceEntry& entry, QString* pluginName,
	Plugin::Descriptor::SubPluginFeatures::Key* key, bool* useKey, ControlResult* error);

//! Q050-491: the same for an Audio Unit entry: the host module ("aueffect" / "auinstrument") and the
//! "component" key plugins/AuEffect/AuSubPluginFeatures.cpp builds. False and *error set (Refused) on
//! a build without an AU host - every build but macOS - and when the entry names no valid component.
LMMS_EXPORT bool controlAuDeviceModule(const ControlDeviceEntry& entry, QString* pluginName,
	Plugin::Descriptor::SubPluginFeatures::Key* key, bool* useKey, ControlResult* error);

//! Q050-481.1: the same for a VST2 entry: the "carlavst2" module (an instrument) or, Q050-481.2,
//! "carlavst2effect" (an effect), and the (file, name, uniqueid, binary) key both build and a saved
//! project stores. False and *error set when the build has no such host or its binary is gone.
LMMS_EXPORT bool controlVst2DeviceModule(const ControlDeviceEntry& entry, QString* pluginName,
	Plugin::Descriptor::SubPluginFeatures::Key* key, bool* useKey, ControlResult* error);

//! Q050-491: true when this build hosts Audio Units (macOS). plugin.list offers "au" only then.
LMMS_EXPORT bool controlAuHostingBuilt();

//! True when the module is present and exposes lmms_plugin_main - the check
//! that keeps Plugin::instantiate()'s modal error box out of a headless call.
LMMS_EXPORT bool controlPluginIsInstantiable(const QString& pluginName, ControlResult* error);

// ---------------------------------------------------------------------------
// State files and presets (plugin.state_* / plugin.preset_*)
// ---------------------------------------------------------------------------

//! Bounded snapshot size: SPEC A16's fallback is a *bounded* record, not an
//! unbounded one.
constexpr int ControlSnapshotLimit = 65536;

//! One device of a target: an effect instance, or a track's instrument.
struct ControlDeviceHandle
{
	Effect* effect = nullptr;
	InstrumentTrack* track = nullptr;
	QString pluginName; //!< "amplifier", "ladspaeffect", "tripleoscillator"
	QString folder;     //!< the preset sub-directory the product uses for this device
	//! Cluster 4984: the folder this device's presets used before `folder` became per plugin (the key's `plugin`
	//! attribute, else pluginName); empty when equal to `folder`. Read only.
	QString legacyFolder;
	QString identityAttribute; //!< the key attribute `folder` was derived from (e.g. "class")
	QString identityValue;     //!< ... and its value (e.g. "Reverb A")
};

//! Resolves \a pluginId ("fx-<n>" or "inst") on \a target.
LMMS_EXPORT bool resolveControlDevice(const ControlTarget& target, const QString& pluginId,
	ControlDeviceHandle* handle, ControlResult* error);

//! The device's state as bytes: an effect uses this fork's zenepluginstate
//! document, an instrument the product's own instrument-track preset document.
LMMS_EXPORT QByteArray controlDeviceStateBytes(const ControlDeviceHandle& handle);

//! Restores \a handle from bytes written by controlDeviceStateBytes().
LMMS_EXPORT ControlResult controlRestoreDeviceState(const ControlDeviceHandle& handle,
	const QByteArray& bytes);

/*! Restores a device to a state captured earlier, RE-RESOLVING the device by id
 * (SPEC A16).
 *
 * An undo step may run long after the command that recorded it, and a
 * ControlDeviceHandle holds raw device pointers, so an inverse step must not
 * carry one: it carries the target id, the plugin id and the captured bytes,
 * and this helper resolves the device again at undo time. A device that is no
 * longer there is a typed not_found, not a dangling dereference.
 */
LMMS_EXPORT ControlResult controlRestoreCapturedState(const QString& targetId,
	const QString& pluginId, const QByteArray& bytes);

/*! The product's preset directories for this device (trailing slash included).
 *  Empty when the device's folder would escape that directory - the folder
 *  comes from the device itself (a hosted plug-in's label, an instrument's
 *  display name), so callers must refuse rather than read or write through
 *  the empty path. */
LMMS_EXPORT QString controlUserPresetDir(const ControlDeviceHandle& handle);
LMMS_EXPORT QString controlFactoryPresetDir(const ControlDeviceHandle& handle);

//! Where one preset file of a device lives.
struct ControlPresetLocation
{
	QString path;
	bool factory = false;
	bool legacy = false;
};

//! True when every preset folder of @a handle (own user/factory and any old
//! shared folder) stays inside its preset directory; false with *error set to
//! InvalidArgs otherwise.
LMMS_EXPORT bool controlCheckDevicePresetFolders(const ControlDeviceHandle& handle, ControlResult* error);

//! Cluster 4984: the device's presets: its user then factory folder, then (read only) the old shared folder's
//! user then factory files that belong to this device. Empty when the device's own or legacy folder escapes
//! the preset directory; when @a error is given, that refusal is reported as InvalidArgs.
LMMS_EXPORT QJsonArray controlListDevicePresets(const ControlDeviceHandle& handle,
	ControlResult* error = nullptr);
LMMS_EXPORT ControlPresetLocation controlFindDevicePreset(const ControlDeviceHandle& handle,
	const QString& fileName, ControlResult* error = nullptr);

//! Selects the bounded reader's input class. Project documents have a separate
//! allowance from device state and preset files.
enum class ControlFileReadPurpose
{
	ControlData,
	ProjectDocument,
};

//! File helpers for control data; project-document callers request their own bound.
LMMS_EXPORT bool controlReadFileBytes(const QString& path, QByteArray* bytes, ControlResult* error,
	ControlFileReadPurpose purpose = ControlFileReadPurpose::ControlData);
LMMS_EXPORT bool controlWriteFileBytes(const QString& path, const QByteArray& bytes,
	bool overwrite, ControlResult* error);
LMMS_EXPORT QString controlSha256OfBytes(const QByteArray& bytes);
//! What the command replaced: existence, size, hash and the bounded content.
LMMS_EXPORT QJsonObject controlFileSnapshot(const QString& path);
//! Adds the bounded replaced bytes to \a snapshot as `previous_content` (text view) and
//! `previous_content_base64` (byte-exact, for content that is not UTF-8).
LMMS_EXPORT void controlInsertPreviousContent(QJsonObject* snapshot, const QByteArray& bytes);
//! Refuses a preset name that would escape its preset directory.
LMMS_EXPORT bool controlSafePresetName(const QString& name, ControlResult* error);
//! The preset file name for \a name (".xpf" appended when missing).
LMMS_EXPORT QString controlPresetFileName(const QString& name);

} // namespace lmms

#endif // LMMS_CONTROL_DEVICE_SUPPORT_H
