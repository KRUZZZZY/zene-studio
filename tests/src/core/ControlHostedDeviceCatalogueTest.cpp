/*
 * ControlHostedDeviceCatalogueTest.cpp - the CLAP and VST3 halves of the device catalogue, through stand-in host modules
 *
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
 *
 */

/*! plugin.list and plugin.load reach hosted CLAP and VST3 classes through the host modules' own descriptors: the
 *  catalogue asks the descriptor named "clapeffect" / "vst3instrument" ... for its sub-plug-in keys, turns each
 *  complete key into an entry (id, display name, format, kind, module file, loadable) and, at load time,
 *  rebuilds the key from the entry or refuses it typed. A build without the CLAP headers or the VST3 SDK has none
 *  of those modules, so this runs against stand-ins (tests/src/plugins/FakeHostModule.cpp) built for clapeffect,
 *  vst3effect and vst3instrument - and deliberately NOT clapinstrument, so a CLAP instrument entry meets a missing
 *  host. Each stand-in lists a valid class, one whose module file is gone, and two with an attribute missing. */

#include <QtTest>

#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>

#include "ControlDeviceSupport.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "Ladspa2LMMS.h"
#include "PluginFactory.h"

using namespace lmms;

namespace
{

//! The LADSPA label of this test's own valid-effect fixture: tests/CMakeLists.txt's
//! catalogue_ladspa_fixture, built from tests/src/plugins/PartialInitFailureLadspa.cpp. It is one
//! audio input and one audio output with LADSPA_PROPERTY_HARD_RT_CAPABLE - the shape Ladspa2LMMS
//! classifies as a valid effect, whatever the machine has installed in its own LADSPA directories.
constexpr char LadspaFixtureLabel[] = "partial_init_failure";

//! The entries of one format and kind that \a list holds, in order.
QList<ControlDeviceEntry> entriesOf(const QList<ControlDeviceEntry>& list, const QString& format, const QString& kind)
{
	QList<ControlDeviceEntry> out;
	for (const ControlDeviceEntry& entry : list)
	{
		if (entry.format == format && entry.kind == kind) { out.append(entry); }
	}
	return out;
}

//! True when the LADSPA manager's own valid-effect list carries the fixture, i.e. when the entry
//! this regression asserts on really exists in the category the catalogue's loadable flag is about
//! (not as an invalid effect, and not only because some other library happened to be installed).
bool fixtureIsAValidLadspaEffect()
{
	Ladspa2LMMS* manager = Engine::getLADSPAManager();
	if (manager == nullptr) { return false; }
	for (const sortable_plugin_t& plugin : manager->getValidEffects())
	{
		if (plugin.second.second == QLatin1String(LadspaFixtureLabel)) { return true; }
	}
	return false;
}

//! True when plugin.load's own module resolution accepts \a entry - i.e. when the host it names is in
//! this build; false, and *error says why, when it is not.
bool resolvesToItsHost(const ControlDeviceEntry& entry, ControlResult* error)
{
	QString plugin;
	Plugin::Descriptor::SubPluginFeatures::Key key;
	bool useKey = false;
	return controlDeviceModule(entry, &plugin, &key, &useKey, error);
}

} // namespace

class ControlHostedDeviceCatalogueTest : public QObject
{
	Q_OBJECT

	QTemporaryDir m_cache;

private slots:
	void initTestCase()
	{
		QVERIFY(m_cache.isValid());
		qputenv("LMMS_PLUGIN_DIR", QByteArrayLiteral(LMMS_FAKE_HOSTS_DIR));
		qputenv("LADSPA_PATH", QFileInfo(QString::fromUtf8(CATALOGUE_LADSPA_FIXTURE_PATH)).absolutePath().toUtf8());
		qputenv("LMMS_PLUGIN_SCAN_CACHE", QFile::encodeName(m_cache.filePath(QStringLiteral("scan-cache.json"))));
		Engine::init(true);
		ControlRegistry::setReady(true);
		for (const char* host : {"clapeffect", "vst3effect", "vst3instrument"})
		{
			QVERIFY2(PluginFactory::instance()->pluginInfo(host).descriptor != nullptr,
				qPrintable(QStringLiteral("stand-in host %1 not discovered: %2").arg(QLatin1String(host), PluginFactory::instance()->scanReport())));
		}
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void clapClassesAreListedFromTheHostDescriptor()
	{
		QList<ControlDeviceEntry> list;
		controlClapDeviceEntries(&list);
		controlClapDeviceEntries(nullptr);  // a null sink is ignored

		const QList<ControlDeviceEntry> effects = entriesOf(list, QStringLiteral("clap"), QStringLiteral("effect"));
		QCOMPARE(effects.size(), 2);  // the valid class and the one whose file is gone; the two incomplete keys are not offered
		QCOMPARE(effects.at(0).name, QStringLiteral("clapeffect.valid"));
		QCOMPARE(effects.at(0).displayName, QStringLiteral("clapeffect Valid"));
		QVERIFY(QFileInfo::exists(effects.at(0).file));
		QVERIFY(effects.at(0).loadable);
		QCOMPARE(effects.at(1).name, QStringLiteral("clapeffect.gone"));
		// No clapinstrument host in this directory: no instrument entries, and effects come first.
		QVERIFY(entriesOf(list, QStringLiteral("clap"), QStringLiteral("instrument")).isEmpty());
		QCOMPARE(list.size(), 2);
	}

	void vst3ClassesAreListedEffectsFirst()
	{
		QList<ControlDeviceEntry> list;
		controlVst3DeviceEntries(&list);
		controlVst3DeviceEntries(nullptr);

		QCOMPARE(list.size(), 4);
		QCOMPARE(list.at(0).kind, QStringLiteral("effect"));
		QCOMPARE(list.at(1).kind, QStringLiteral("effect"));
		QCOMPARE(list.at(2).kind, QStringLiteral("instrument"));
		QCOMPARE(list.at(3).kind, QStringLiteral("instrument"));
		QCOMPARE(list.at(0).name, QStringLiteral("vst3effect.valid"));
		QCOMPARE(list.at(0).className, QStringLiteral("vst3effect.valid"));  // the class name is the device's id
		QCOMPARE(list.at(0).displayName, list.at(0).name);
		QCOMPARE(list.at(0).format, QStringLiteral("vst3"));
		QVERIFY(list.at(0).loadable);
		QCOMPARE(list.at(2).name, QStringLiteral("vst3instrument.valid"));
		QCOMPARE(list.at(3).name, QStringLiteral("vst3instrument.gone"));
	}

	void theCatalogueAndPluginListCarryTheHostedEntries()
	{
		const QList<ControlDeviceEntry> catalogue = controlDeviceCatalogue();
		QCOMPARE(entriesOf(catalogue, QStringLiteral("clap"), QStringLiteral("effect")).size(), 2);
		QCOMPARE(entriesOf(catalogue, QStringLiteral("vst3"), QStringLiteral("instrument")).size(), 2);

		const ControlResult listed = ControlRegistry::instance()->invoke(QStringLiteral("plugin.list"),
			QJsonObject{{QStringLiteral("format"), QStringLiteral("vst3")}, {QStringLiteral("kind"), QStringLiteral("effect")}});
		QVERIFY2(listed.ok, qPrintable(listed.errorMessage));
		QCOMPARE(listed.result.value(QStringLiteral("count")).toInt(), 2);
		const QJsonObject first = listed.result.value(QStringLiteral("devices")).toArray().first().toObject();
		QCOMPARE(first.value(QStringLiteral("name")).toString(), QStringLiteral("vst3effect.valid"));
		QCOMPARE(first.value(QStringLiteral("format")).toString(), QStringLiteral("vst3"));
		QVERIFY(first.value(QStringLiteral("id")).toString().startsWith(QStringLiteral("dev-")));
	}

	void aClapEntryBecomesTheKeyTheHostLoadsBy()
	{
		QList<ControlDeviceEntry> list;
		controlClapDeviceEntries(&list);
		const ControlDeviceEntry valid = list.at(0);
		QString plugin;
		Plugin::Descriptor::SubPluginFeatures::Key key;
		bool useKey = false;
		ControlResult error;
		QVERIFY2(controlClapDeviceModule(valid, &plugin, &key, &useKey, &error), qPrintable(error.errorMessage));
		QCOMPARE(plugin, QStringLiteral("clapeffect"));
		QVERIFY(useKey);
		QVERIFY(key.isValid());
		QCOMPARE(key.attributes.value(QStringLiteral("file")), valid.file);
		QCOMPARE(key.attributes.value(QStringLiteral("id")), valid.name);
		QCOMPARE(key.attributes.value(QStringLiteral("name")), valid.displayName);
		QCOMPARE(key.name, valid.displayName);

		// With no display name the id stands in for it.
		ControlDeviceEntry bare = valid;
		bare.displayName.clear();
		QVERIFY(controlClapDeviceModule(bare, &plugin, &key, &useKey, &error));
		QCOMPARE(key.name, bare.name);
		QCOMPARE(key.attributes.value(QStringLiteral("name")), bare.name);
	}

	void aClapEntryThatCannotLoadIsRefusedTyped()
	{
		QList<ControlDeviceEntry> list;
		controlClapDeviceEntries(&list);
		QString plugin;
		Plugin::Descriptor::SubPluginFeatures::Key key;
		bool useKey = false;
		ControlResult error;

		// An entry whose module file does not exist (the stand-in lists one: the case of a plug-in uninstalled while the
		// product runs) is refused typed.
		QVERIFY2(list.size() >= 2, "the stand-in host should list a valid class and one whose module is gone");
		QVERIFY(!controlClapDeviceModule(list.at(1), &plugin, &key, &useKey, &error));
		QCOMPARE(error.errorKind, ControlErrorKind::NotFound);
		QVERIFY(error.errorMessage.contains(QStringLiteral("no longer there")));

		// An entry that names no module / no class.
		ControlDeviceEntry noFile = list.at(0);
		noFile.file.clear();
		QVERIFY(!controlClapDeviceModule(noFile, &plugin, &key, &useKey, &error));
		QCOMPARE(error.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY(error.errorMessage.contains(QStringLiteral("module path")));
		ControlDeviceEntry noId = list.at(0);
		noId.name.clear();
		QVERIFY(!controlClapDeviceModule(noId, &plugin, &key, &useKey, &error));
		QCOMPARE(error.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY(error.errorMessage.contains(QStringLiteral("plug-in id")));

		// A CLAP instrument entry with no clapinstrument host in this build.
		ControlDeviceEntry instrument = list.at(0);
		instrument.kind = QStringLiteral("instrument");
		QVERIFY(!controlClapDeviceModule(instrument, &plugin, &key, &useKey, &error));
		QCOMPARE(error.errorKind, ControlErrorKind::NotFound);
		QVERIFY(error.errorMessage.contains(QStringLiteral("clapinstrument")));
	}

	void aVst3EntryBecomesTheKeyTheHostLoadsByOrIsRefusedTyped()
	{
		QList<ControlDeviceEntry> list;
		controlVst3DeviceEntries(&list);
		QString plugin;
		Plugin::Descriptor::SubPluginFeatures::Key key;
		bool useKey = false;
		ControlResult error;

		QCOMPARE(list.size(), 4);
		QVERIFY2(controlVst3DeviceModule(list.at(0), &plugin, &key, &useKey, &error), qPrintable(error.errorMessage));
		QCOMPARE(plugin, QStringLiteral("vst3effect"));
		QVERIFY(useKey);
		QCOMPARE(key.attributes.value(QStringLiteral("file")), list.at(0).file);
		QCOMPARE(key.attributes.value(QStringLiteral("class")), list.at(0).className);
		QVERIFY2(controlVst3DeviceModule(list.at(2), &plugin, &key, &useKey, &error), qPrintable(error.errorMessage));
		QCOMPARE(plugin, QStringLiteral("vst3instrument"));

		QVERIFY(!controlVst3DeviceModule(list.at(1), &plugin, &key, &useKey, &error));
		QCOMPARE(error.errorKind, ControlErrorKind::NotFound);
		QVERIFY(error.errorMessage.contains(QStringLiteral("no longer there")));
		ControlDeviceEntry noFile = list.at(0);
		noFile.file.clear();
		QVERIFY(!controlVst3DeviceModule(noFile, &plugin, &key, &useKey, &error));
		QCOMPARE(error.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY(error.errorMessage.contains(QStringLiteral("bundle path")));
		ControlDeviceEntry noClass = list.at(0);
		noClass.className.clear();
		QVERIFY(!controlVst3DeviceModule(noClass, &plugin, &key, &useKey, &error));
		QCOMPARE(error.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY(error.errorMessage.contains(QStringLiteral("class name")));
	}

	//! LADSPA effects are listed as loadable only with the host that instantiates them (cluster
	//! gui-1203). Every LADSPA device is instantiated through the one 'ladspaeffect' module, and this
	//! process's plug-in directory - the stand-ins above - deliberately carries no such host, exactly
	//! like a build without the LADSPA host module. plugin.load refuses every LADSPA entry here ("the
	//! LADSPA host plugin 'ladspaeffect' is not in this build"), so plugin.list must not call one
	//! loadable: the pickers offer only loadable devices, and offering a device that refuses to load is
	//! what the finding describes.
	void ladspaEffectsAreListedAsLoadableOnlyWithTheirHost()
	{
		ControlResult hostError;
		QVERIFY2(!controlPluginIsInstantiable(QStringLiteral("ladspaeffect"), &hostError),
			"the stand-in plug-in directory should carry no ladspaeffect host");

		// The regression is about a valid LADSPA effect the picker offers without its host, so the
		// fixture must be here before any of it counts: LADSPA_PATH carries the target's own module,
		// so this cannot pass merely because this machine has no LADSPA effects installed.
		QVERIFY2(fixtureIsAValidLadspaEffect(),
			qPrintable(QStringLiteral("the valid LADSPA effect fixture '%1' (%2) was not discovered, so "
				"this regression would prove nothing")
				.arg(QLatin1String(LadspaFixtureLabel), QString::fromUtf8(CATALOGUE_LADSPA_FIXTURE_PATH))));
		const QList<ControlDeviceEntry> effects = entriesOf(controlDeviceCatalogue(),
			QStringLiteral("ladspa"), QStringLiteral("effect"));
		bool fixtureFound = false;
		for (const ControlDeviceEntry& entry : effects)
		{
			if (entry.name == QLatin1String(LadspaFixtureLabel)) { fixtureFound = true; }
			ControlResult error;
			QVERIFY2(!resolvesToItsHost(entry, &error),
				qPrintable(QStringLiteral("LADSPA effect '%1' resolved to a host in a build without one")
					.arg(entry.name)));
			QCOMPARE(error.errorKind, ControlErrorKind::NotFound);
			QVERIFY2(!entry.loadable,
				qPrintable(QStringLiteral("LADSPA effect '%1' (%2) is listed as loadable although this build "
					"has no ladspaeffect host: plugin.load refuses it").arg(entry.name, entry.displayName)));
		}
		QVERIFY2(fixtureFound, "the valid LADSPA effect fixture is not in the catalogue's LADSPA effects");

		// A missing effect host changes nothing for the other LADSPA kinds: they have no host of their
		// own and were never loadable.
		for (const ControlDeviceEntry& entry : controlDeviceCatalogue())
		{
			if (entry.format != QLatin1String("ladspa") || entry.kind == QLatin1String("effect")) { continue; }
			QVERIFY2(!entry.loadable, qPrintable(QStringLiteral("LADSPA %1 '%2' is listed as loadable")
				.arg(entry.kind, entry.name)));
		}
		qInfo("catalogue: %d LADSPA effect(s), none loadable without the LADSPA host", int(effects.size()));
	}

	//! The listing a picker reads carries the same flag as the catalogue it indexes, so a LADSPA effect
	//! the loader refuses is not offered by plugin.list either (cluster gui-1203).
	void pluginListOffersNoLadspaEffectWithoutItsHost()
	{
		const ControlResult listed = ControlRegistry::instance()->invoke(QStringLiteral("plugin.list"),
			QJsonObject{{QStringLiteral("format"), QStringLiteral("ladspa")}});
		QVERIFY2(listed.ok, qPrintable(listed.errorMessage));

		int offered = 0;
		int fixtures = 0;
		for (const QJsonValue& value : listed.result.value(QStringLiteral("devices")).toArray())
		{
			const QJsonObject device = value.toObject();
			ControlDeviceEntry entry;
			int index = -1;
			ControlResult lookup;
			QVERIFY2(controlDeviceById(device.value(QStringLiteral("id")).toString(), &entry, &index, &lookup),
				qPrintable(lookup.errorMessage));
			QCOMPARE(device.value(QStringLiteral("loadable")).toBool(), entry.loadable);
			if (entry.name == QLatin1String(LadspaFixtureLabel)) { ++fixtures; }
			if (entry.kind == QLatin1String("effect")
				&& device.value(QStringLiteral("loadable")).toBool())
			{
				++offered;
			}
		}
		// The listing must carry the fixture the regression is about - a listing with no LADSPA row
		// at all would satisfy "nothing loadable" without testing anything.
		QCOMPARE(fixtures, 1);
		QCOMPARE(offered, 0);
	}
};

QTEST_MAIN(ControlHostedDeviceCatalogueTest)
#include "ControlHostedDeviceCatalogueTest.moc"
