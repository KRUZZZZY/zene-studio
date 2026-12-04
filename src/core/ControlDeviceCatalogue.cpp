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

//! True when this build can instantiate the one module every LADSPA device is
//! hosted by ('ladspaeffect', ControlDeviceHosted.cpp's ladspaDeviceModule) -
//! the same check plugin.load makes before it instantiates.
bool ladspaHostIsBuilt()
{
	ControlResult ignored;
	return controlPluginIsInstantiable(QStringLiteral("ladspaeffect"), &ignored);
}

//! Which LADSPA entries the engine can actually load, and as what.
void collectLadspaCategories(Ladspa2LMMS* manager, QHash<QString, QString>* kinds,
	QSet<QString>* loadableKeys)
{
	// Only plugins hosted by the 'ladspaeffect' descriptor are loadable, and
	// only where this build carries that host: it is the single LADSPA host
	// descriptor and it is of Plugin::Type::Effect, so a build without the
	// module refuses every LADSPA entry (ControlDeviceHosted.cpp's
	// ladspaDeviceModule). LADSPA Source (instrument), analysis and other
	// plugins have no host of their own. All of them are reported as
	// loadable=false rather than hidden, so the pickers do not offer a device
	// plugin.load would refuse.
	const bool effectHostBuilt = ladspaHostIsBuilt();
	addLadspaCategory(manager->getValidEffects(), QStringLiteral("effect"), effectHostBuilt, kinds, loadableKeys);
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

QList<ControlDeviceEntry> controlDeviceCatalogue()
{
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

bool controlDeviceById(const QString& id, ControlDeviceEntry* entry, int* index, ControlResult* error)
{
	const QList<ControlDeviceEntry> catalogue = controlDeviceCatalogue();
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
	*entry = catalogue.at(wanted);
	*index = wanted;
	return true;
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
