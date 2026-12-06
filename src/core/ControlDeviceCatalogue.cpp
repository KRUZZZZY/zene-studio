/*
 * ControlDeviceCatalogue.cpp - the build's device catalogue behind
 *                              plugin.list and the dev-<n> ids (SPEC A11-A14).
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

#include "AuComponent.h"

#include <algorithm>
#include <mutex>

#include <QHash>
#include <QSet>

#include "Engine.h"
#include "Ladspa2LMMS.h"
#include "LadspaBase.h"
#include "Plugin.h"
#include "PluginFactory.h"
#include "PluginVendors.h"
#include "lmmsconfig.h"

#ifdef LMMS_HAVE_LV2
#include "Lv2Basics.h"
#include "Lv2Manager.h"
#endif

namespace lmms
{

using namespace control;  // the shared vocabulary lives in ControlVocabulary.h

namespace
{

//! The catalogue the surface last published (plugin.list), and the catalogue
//! source the regression injects - the two pieces of state that keep a dev-<n>
//! from silently naming another device (cluster new-p9-80).
//!
//! Guarded by a mutex because the catalogue is resolved off the main thread as
//! well: the Lua script worker (ScriptEngine moves its worker to a QThread)
//! resolves a dev-<n> through ScriptDawEdit, and an injected source is read by
//! the test thread. Neither member is ever touched on the audio thread, so the
//! lock never sits in a render path. std::mutex rather than QMutex: this file
//! needs no Qt signal and no recursion.
struct CatalogueState
{
	bool published = false;                  //!< plugin.list has handed out dev-<n> ids
	QList<ControlDeviceEntry> publishedEntries;  //!< the devices those ids named
	ControlDeviceCatalogueSource source = nullptr;  //!< test seam; nullptr = discover
};

std::mutex& catalogueStateMutex()
{
	static std::mutex mutex;
	return mutex;
}

CatalogueState& catalogueState()
{
	static CatalogueState state;
	return state;
}

//! What the last published catalogue holds at \a index.
enum class PublishedId
{
	Unpublished,  //!< nothing was published yet: an id carries no listing claim
	Missing,      //!< the catalogue was published, but it did not reach \a index
	Device,       //!< *entry is the device the listing named there
};

//! Reads the published catalogue at \a index; \a count receives the published
//! size, so a refusal can say how many devices the listing named.
PublishedId publishedIdAt(int index, ControlDeviceEntry* entry, int* count)
{
	std::lock_guard<std::mutex> lock(catalogueStateMutex());
	const CatalogueState& state = catalogueState();
	*count = state.publishedEntries.size();
	if (!state.published) { return PublishedId::Unpublished; }
	if (index < 0 || index >= state.publishedEntries.size()) { return PublishedId::Missing; }
	*entry = state.publishedEntries.at(index);
	return PublishedId::Device;
}

//! True when \a a and \a b name the same device. The display name, the kind and
//! `loadable` are things a listing reports ABOUT a device and may be reported
//! differently without the device changing, so they are not identity: an index
//! that still holds its device keeps resolving.
bool sameDevice(const ControlDeviceEntry& a, const ControlDeviceEntry& b)
{
	return a.format == b.format && a.name == b.name && a.file == b.file && a.label == b.label
		&& a.uri == b.uri && a.className == b.className && a.component == b.component
		&& a.vst2Id == b.vst2Id;
}

//! False (and *error set) when \a id no longer names, in \a current, the device
//! the surface published at \a index - the stale-id refusal of cluster
//! new-p9-80. True when a dev-<n> still holds its device, or when nothing has
//! been published (an id a script or an interface action names on its own).
bool idMatchesPublishedCatalogue(const QString& id, int index, const ControlDeviceEntry& current,
	ControlResult* error)
{
	ControlDeviceEntry listed;
	int listedCount = 0;
	switch (publishedIdAt(index, &listed, &listedCount))
	{
	case PublishedId::Unpublished:
		return true;
	case PublishedId::Missing:
		*error = ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("'%1' is not in the device catalogue plugin.list last published "
				"(it named %2 devices): the catalogue changed - call plugin.list again and load "
				"the id it returns").arg(id).arg(listedCount));
		return false;
	case PublishedId::Device:
		break;
	}
	if (sameDevice(listed, current)) { return true; }
	*error = ControlResult::failure(ControlErrorKind::Refused,
		QStringLiteral("'%1' names '%2' (%3) in the device catalogue plugin.list last published "
			"and names '%4' (%5) now: the catalogue changed since that listing - call plugin.list "
			"again and load the id it returns")
			.arg(id, listed.name, listed.format, current.name, current.format));
	return false;
}

QString ladspaKeyName(const ladspa_key_t& key)
{
	return key.first + QLatin1Char('|') + key.second;
}

void addLadspaCategory(const l_sortable_plugin_t& plugins, const QString& kind, bool loadable,
	QHash<QString, QString>* kinds, QSet<QString>* loadableKeys)
{
	for (const sortable_plugin_t& plugin : plugins)
	{
		const QString key = ladspaKeyName(plugin.second);
		kinds->insert(key, kind);
		if (loadable) { loadableKeys->insert(key); }
	}
}

//! Which LADSPA entries the engine can actually load, and as what.
void collectLadspaCategories(Ladspa2LMMS* manager, QHash<QString, QString>* kinds,
	QSet<QString>* loadableKeys)
{
	// Only plugins hosted by the 'ladspaeffect' descriptor are loadable: this
	// build has one LADSPA host descriptor and it is of Plugin::Type::Effect.
	// LADSPA Source (instrument) plugins therefore have no host and refuse,
	// which plugin.list reports as loadable=false rather than hiding them.
	addLadspaCategory(manager->getValidEffects(), QStringLiteral("effect"), true, kinds, loadableKeys);
	addLadspaCategory(manager->getInstruments(), QStringLiteral("instrument"), false, kinds, loadableKeys);
	addLadspaCategory(manager->getAnalysisTools(), QStringLiteral("tool"), false, kinds, loadableKeys);
	addLadspaCategory(manager->getOthers(), QStringLiteral("other"), false, kinds, loadableKeys);
	addLadspaCategory(manager->getInvalidEffects(), QStringLiteral("effect"), false, kinds, loadableKeys);
}

void appendBuiltinDevices(Plugin::Type type, const QString& kind, QList<ControlDeviceEntry>* out)
{
	QList<const Plugin::Descriptor*> descriptors;
	for (const Plugin::Descriptor* descriptor : getPluginFactory()->descriptors(type))
	{
		// A descriptor with sub-plugin features is a host container, not a
		// device by itself. Its keyed devices are listed by their host-specific
		// catalogue below; advertising the container here would let plugin.load
		// instantiate it without the key it needs.
		if (descriptor != nullptr && descriptor->subPluginFeatures == nullptr)
		{
			descriptors.append(descriptor);
		}
	}
	// Sorted by plugin name so the catalogue order (and therefore every
	// dev-<n> id) is deterministic for one build.
	std::sort(descriptors.begin(), descriptors.end(),
		[](const Plugin::Descriptor* a, const Plugin::Descriptor* b) {
			return qstrcmp(a->name, b->name) < 0;
		});
	for (const Plugin::Descriptor* descriptor : descriptors)
	{
		ControlDeviceEntry entry;
		entry.name = QString::fromUtf8(descriptor->name);
		entry.displayName = QString::fromUtf8(descriptor->displayName);
		entry.format = QStringLiteral("builtin");
		entry.kind = kind;
		entry.loadable = true;
		out->append(entry);
	}
}

void appendLadspaDevices(QList<ControlDeviceEntry>* out)
{
	Ladspa2LMMS* manager = Engine::getLADSPAManager();
	if (manager == nullptr) { return; }

	QHash<QString, QString> kinds;
	QSet<QString> loadableKeys;
	collectLadspaCategories(manager, &kinds, &loadableKeys);

	for (const sortable_plugin_t& plugin : manager->getSortedPlugins())
	{
		const ladspa_key_t& key = plugin.second;
		ControlDeviceEntry entry;
		entry.name = key.second;          // the LADSPA label: the plugin's own id
		entry.displayName = plugin.first; // the descriptive name
		entry.format = QStringLiteral("ladspa");
		entry.file = key.first;
		entry.label = key.second;
		entry.kind = kinds.value(ladspaKeyName(key), QStringLiteral("other"));
		entry.loadable = loadableKeys.contains(ladspaKeyName(key));
		out->append(entry);
	}
}

QString ladspaVendorOf(const ControlDeviceEntry& entry)
{
	return Engine::getLADSPAManager() != nullptr
		? Engine::getLADSPAManager()->getMaker(ladspa_key_t(entry.file, entry.label)) : QString();
}

QString lv2VendorOf(const ControlDeviceEntry& entry)
{
#ifdef LMMS_HAVE_LV2
	if (Engine::getLv2Manager() == nullptr) { return QString(); }
	if (const LilvPlugin* plugin = Engine::getLv2Manager()->getPlugin(entry.uri))
	{
		return qStringFromPluginNode(plugin, lilv_plugin_get_author_name);
	}
#else
	(void)entry;
#endif
	return QString();
}

} // namespace

QString controlDeviceVendor(const ControlDeviceEntry& entry)
{
	QString maker;
	if (entry.format == QLatin1String("builtin")) { maker = QStringLiteral("Zene Studio"); }
	else if (entry.format == QLatin1String("ladspa")) { maker = ladspaVendorOf(entry); }
	else if (entry.format == QLatin1String("lv2")) { maker = lv2VendorOf(entry); }
	// VST3 and CLAP: the vendor the module's own factory reported when the catalogue listed it.
	else if (entry.format == QLatin1String("vst3"))
	{
		maker = pluginvendors::vendorOf(entry.file, entry.className);
	}
	else if (entry.format == QLatin1String("clap") || entry.format == QLatin1String("vst2"))
	{
		maker = pluginvendors::vendorOf(entry.file, entry.name);
	}
	// Q050-491: the maker the registry's "Vendor: Name" carried when the AU host listed the component.
	else if (entry.format == QLatin1String("au"))
	{
		maker = pluginvendors::vendorOf(QStringLiteral("au"), entry.component);
	}
	return maker.trimmed();
}

namespace
{

//! The catalogue this build discovers right now: the plug-in directory as it is
//! at this instant. controlDeviceCatalogue() hands it out (and publishes it);
//! controlDeviceById() calls it directly and must not publish, because a load
//! that published its own view would erase the mismatch it is there to catch.
QList<ControlDeviceEntry> discoverCatalogue()
{
	ControlDeviceCatalogueSource source = nullptr;
	{
		std::lock_guard<std::mutex> lock(catalogueStateMutex());
		source = catalogueState().source;
	}
	// The regression injects its catalogue here (cluster new-p9-80); the product
	// never sets a source, so this is the real discovery in every product run.
	if (source != nullptr) { return source(); }

	QList<ControlDeviceEntry> out;
	appendBuiltinDevices(Plugin::Type::Effect, QStringLiteral("effect"), &out);
	appendBuiltinDevices(Plugin::Type::Instrument, QStringLiteral("instrument"), &out);
	appendLadspaDevices(&out);
	// The hosted formats are appended in a fixed order (LADSPA, then LV2, then
	// VST3, then CLAP) so a build that gains a host keeps the dev-<n> ids of
	// the ones already there.
	controlLv2DeviceEntries(&out);
	controlVst3DeviceEntries(&out);
	controlClapDeviceEntries(&out);
	controlAuDeviceEntries(&out);  // Q050-491: macOS builds only, after every format already there
	controlVst2DeviceEntries(&out);  // Q050-481.1: VST2 through Carla, after every format already there
	return out;
}

} // namespace

QList<ControlDeviceEntry> controlDeviceCatalogue()
{
	QList<ControlDeviceEntry> catalogue = discoverCatalogue();
	// Handing a catalogue out IS publishing it: whoever asks for it here (a
	// listing, the device picker, the command form, a preset lookup) may hold a
	// dev-<n> from it, so it becomes the reference controlDeviceById() compares
	// against (cluster new-p9-80). The resolver itself uses discoverCatalogue(),
	// never this function, so a load cannot publish away the mismatch it is
	// checking for.
	controlDeviceCataloguePublish(catalogue);
	return catalogue;
}

bool controlDeviceById(const QString& id, ControlDeviceEntry* entry, int* index, ControlResult* error)
{
	const QList<ControlDeviceEntry> catalogue = discoverCatalogue();
	const int wanted = control::idToIndex(id, QStringLiteral("dev-"));
	if (wanted < 0)
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'%1' is not a device id of the form dev-<n>").arg(id));
		return false;
	}
	if (wanted >= catalogue.size())
	{
		*error = ControlResult::failure(ControlErrorKind::NotFound,
			QStringLiteral("no device %1 (the build lists %2 devices)")
				.arg(id).arg(catalogue.size()));
		return false;
	}
	// The catalogue is rebuilt per query, so index n can point at another device
	// after the plug-in directory changes. Every dev-<n> consumer resolves here
	// (plugin.load, plugin.organise, the rack, track presets, Lua, the effect
	// rack), so the refusal belongs here: an id that moved is refused, never
	// loaded as the device that took its place.
	if (!idMatchesPublishedCatalogue(id, wanted, catalogue.at(wanted), error)) { return false; }
	*entry = catalogue.at(wanted);
	*index = wanted;
	return true;
}

void controlDeviceCataloguePublish(const QList<ControlDeviceEntry>& catalogue)
{
	std::lock_guard<std::mutex> lock(catalogueStateMutex());
	catalogueState().published = true;
	catalogueState().publishedEntries = catalogue;
}

void controlDeviceCatalogueSetSourceForTest(ControlDeviceCatalogueSource source)
{
	std::lock_guard<std::mutex> lock(catalogueStateMutex());
	catalogueState().source = source;
}

QJsonObject controlDeviceJson(const ControlDeviceEntry& entry, int index)
{
	QJsonObject out;
	out.insert(QStringLiteral("id"), control::deviceId(index));
	out.insert(QStringLiteral("name"), entry.name);
	out.insert(QStringLiteral("display_name"), entry.displayName);
	out.insert(QStringLiteral("format"), entry.format);
	out.insert(QStringLiteral("kind"), entry.kind);
	out.insert(QStringLiteral("loadable"), entry.loadable);
	// Who made it, as its own format reports it (empty when it reports none):
	// the vendor the device picker's Vendor column shows, minus the
	// "Not reported" words the window adds. Q050-090.
	out.insert(QStringLiteral("vendor"), controlDeviceVendor(entry));
	if (entry.format == QLatin1String("ladspa"))
	{
		out.insert(QStringLiteral("file"), entry.file);
		out.insert(QStringLiteral("label"), entry.label);
	}
	if (entry.format == QLatin1String("lv2"))
	{
		out.insert(QStringLiteral("uri"), entry.uri);
	}
	if (entry.format == QLatin1String("vst3"))
	{
		// The bundle and the class inside it: what plugin.load resolves and
		// what a saved project stores in the plug-in key.
		out.insert(QStringLiteral("file"), entry.file);
		out.insert(QStringLiteral("class"), entry.className);
	}
	if (entry.format == QLatin1String("clap"))
	{
		// The module and the plug-in's own CLAP id - the key
		// ClapSubPluginFeatures builds and the host's load() matches on. The
		// plug-in's id travels under `clap_id` and NOT under `id`: `id` is
		// the catalogue's own dev-<n> (set above) and the only id plugin.load
		// accepts, for every format alike. Publishing the plug-in's id as
		// `id` (which is what this block did) overwrote the dev-<n> a client
		// needs and left the catalogue id unpublished - the VST3 `class`,
		// LADSPA `label` and LV2 `uri` entries all keep their dev-<n> id this
		// way.
		out.insert(QStringLiteral("file"), entry.file);
		out.insert(QStringLiteral("clap_id"), entry.name);
	}
	if (entry.format == QLatin1String("vst2"))
	{
		// Q050-481.1: the binary, the plug-in's VST2 unique id, and how Carla reaches it: in process
		// ("native") or through its Wine bridge ("win64"/"win32", then 'bridged' is true).
		out.insert(QStringLiteral("file"), entry.file);
		out.insert(QStringLiteral("unique_id"), entry.vst2Id);
		out.insert(QStringLiteral("binary"), entry.vst2Binary);
		out.insert(QStringLiteral("bridged"), entry.vst2Binary != QLatin1String("native"));
	}
	if (entry.format == QLatin1String("au"))
	{
		// Q050-491: the component's type:subtype:manufacturer - what the host instantiates and a saved
		// project stores - and its scan-cache path, the one plugin.scan_cache_quarantine_add takes.
		au::ComponentId id;
		au::parseComponentKey(entry.component, &id);
		out.insert(QStringLiteral("component"), entry.component);
		out.insert(QStringLiteral("scan_cache_path"), au::scanCachePath(id));
	}
	return out;
}

} // namespace lmms
