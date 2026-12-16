/*
 * ControlDeviceCatalogueTest.cpp - unit tests for the device catalogue behind
 *                                  plugin.list and the dev-<n> ids, in
 *                                  particular its LV2 half (SPEC A11-A14).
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

// Complete fixture method definitions; included once after the fixture declaration.

void ControlDeviceCatalogueTest::clapInstrumentListsAndLoadsThroughTheSurface() {
	if (getPluginFactory()->pluginInfo("clapinstrument").isNull())
	{
		QSKIP("this build has no clapinstrument module, so it has no CLAP instrument "
			"catalogue half");
	}
	const QString fixtureDir = QStringLiteral(CLAP_TEST_INSTRUMENT_DIR);
	if (fixtureDir.isEmpty() || !QFileInfo::exists(fixtureDir))
	{
		QSKIP("this build has no CLAP instrument fixture, so there is no CLAP class to list "
			"(the fixture is built from the pinned CLAP headers; see "
			"tests/data/clap-test-plugin)");
	}

	// The fixture is what this box offers; point the product's plug-in
	// search directory at it, exactly as an installed .clap module would
	// be found. The CLAP scan walks the same directory the VST3 one does.
	ConfigManager::inst()->setVSTDir(fixtureDir);

	ControlRegistry* registry = ControlRegistry::instance();
	QJsonObject filter;
	filter.insert(QStringLiteral("format"), QStringLiteral("clap"));
	const ControlResult clap = registry->invoke(QStringLiteral("plugin.list"), filter);
	QVERIFY2(clap.ok, qPrintable(clap.errorMessage));

	QString deviceId;
	QString clapId;
	QString module;
	for (const QJsonValue& value : clap.result.value(QStringLiteral("devices")).toArray())
	{
		const QJsonObject device = value.toObject();
		if (device.value(QStringLiteral("name")).toString()
			!= QStringLiteral("org.lmms.test.clap-instrument"))
		{
			continue;
		}
		deviceId = device.value(QStringLiteral("id")).toString();
		clapId = device.value(QStringLiteral("clap_id")).toString();
		module = device.value(QStringLiteral("file")).toString();
		QCOMPARE(device.value(QStringLiteral("kind")).toString(),
			QStringLiteral("instrument"));
		// The id is the CATALOGUE id (dev-<n>), the one id every format's
		// entry carries and the only one plugin.load takes - not the
		// plug-in's own CLAP id, which this case used to hand to
		// plugin.load and which no client can load (the VST3 case above
		// asserts the same shape).
		QVERIFY2(deviceId.startsWith(QStringLiteral("dev-")),
			qPrintable(QStringLiteral("the clap entry's id '%1' is not a dev-<n> "
				"catalogue id, so plugin.load cannot take it")
				.arg(deviceId)));
		// The (file, clap_id) pair the host's load() keys on: the module
		// path plus the plug-in's own CLAP id, under its own key.
		QCOMPARE(clapId, device.value(QStringLiteral("name")).toString());
		QVERIFY2(device.value(QStringLiteral("loadable")).toBool(),
			"the fixture class is not offered as loadable");
	}
	QVERIFY2(!deviceId.isEmpty(),
		"plugin.list format=clap does not carry the fixture's instrument class");
	QVERIFY2(!module.isEmpty(), "the clap entry carries no module path");
	QVERIFY2(!clapId.isEmpty(), "the clap entry carries no plug-in id");

	// plugin.load, onto an instrument track: the whole point of the block.
	auto* track = new InstrumentTrack(Engine::getSong());
	QJsonObject args;
	args.insert(QStringLiteral("target"), control::trackIdOf(track));
	args.insert(QStringLiteral("device"), deviceId);
	const ControlResult loaded = registry->invoke(QStringLiteral("plugin.load"), args);
	QVERIFY2(loaded.ok, qPrintable(loaded.errorMessage));
	QCOMPARE(loaded.result.value(QStringLiteral("kind")).toString(),
		QStringLiteral("instrument"));
	QCOMPARE(loaded.result.value(QStringLiteral("plugin")).toString(),
		QStringLiteral("clapinstrument"));

	Instrument* instrument = track->instrument();
	QVERIFY2(instrument != nullptr, "plugin.load reported success but the track has no "
		"instrument");
	QCOMPARE(QString::fromUtf8(instrument->descriptor()->name),
		QStringLiteral("clapinstrument"));
	QVERIFY2(instrument->isMidiBased(),
		"the loaded CLAP instrument is not MIDI based, so no clip could drive it");

	// The note path and the audio-output configuration, as the surface
	// reports them: the fixture is a generator with one note input port
	// and a stereo output and NO audio input.
	const ControlResult notes = registry->invoke(QStringLiteral("plugin.host_notes"));
	QVERIFY2(notes.ok, qPrintable(notes.errorMessage));
	QCOMPARE(notes.result.value(QStringLiteral("host")).toString(), QStringLiteral("clap"));
	const QJsonObject ports = notes.result.value(QStringLiteral("ports")).toObject();
	QCOMPARE(ports.value(QStringLiteral("count")).toInt(), 1);
	QCOMPARE(ports.value(QStringLiteral("preferred")).toInt(), 0);
	QVERIFY2(ports.value(QStringLiteral("dialects")).toObject()
			.value(QStringLiteral("clap")).toBool(),
		"the note port the surface reports does not declare the CLAP dialect");
	const QJsonObject audio = notes.result.value(QStringLiteral("audio")).toObject();
	QCOMPARE(audio.value(QStringLiteral("inputs")).toInt(), 0);
	QCOMPARE(audio.value(QStringLiteral("outputs")).toInt(), 2);
	QVERIFY(notes.result.value(QStringLiteral("counters")).toObject()
		.value(QStringLiteral("loads")).toInt() >= 1);

	qInfo("plugin.list format=clap: %s -> plugin.load on %s -> %s; plugin.host_notes ports=%d "
		  "audio=%d/%d",
		qPrintable(deviceId), qPrintable(control::trackIdOf(track)), qPrintable(module),
		ports.value(QStringLiteral("count")).toInt(),
		audio.value(QStringLiteral("inputs")).toInt(),
		audio.value(QStringLiteral("outputs")).toInt());
}
void ControlDeviceCatalogueTest::hostedEffectsListAndLoadThroughTheSurface() {
	const QList<QStringList> cases{
		{QStringLiteral(VST3_TEST_EFFECT_DIR), QStringLiteral("vst3"), QStringLiteral("AGain Sample Accurate"),
			QStringLiteral("vst3effect")},
		{QStringLiteral(CLAP_TEST_EFFECT_DIR), QStringLiteral("clap"), QStringLiteral("LMMS CLAP Test Gain"),
			QStringLiteral("clapeffect")}};
	int checked = 0;
	for (const QStringList& c : cases)
	{
		if (c[0].isEmpty() || !QFileInfo::exists(c[0])) { continue; }
		ConfigManager::inst()->setVSTDir(c[0]);
		const QJsonObject device = listedDevice(c[1], c[2]);
		QVERIFY2(!device.isEmpty(), qPrintable(QStringLiteral("plugin.list format=%1 does not carry '%2'")
			.arg(c[1], c[2])));
		QCOMPARE(device.value(QStringLiteral("kind")).toString(), QStringLiteral("effect"));
		auto* track = new InstrumentTrack(Engine::getSong());
		const ControlResult loaded = ControlRegistry::instance()->invoke(QStringLiteral("plugin.load"),
			QJsonObject{{QStringLiteral("target"), control::trackIdOf(track)},
				{QStringLiteral("device"), device.value(QStringLiteral("id")).toString()}});
		QVERIFY2(loaded.ok, qPrintable(loaded.errorMessage));
		QCOMPARE(loaded.result.value(QStringLiteral("kind")).toString(), QStringLiteral("effect"));
		QCOMPARE(loaded.result.value(QStringLiteral("plugin")).toString(), c[3]);
		++checked;
	}
	if (checked == 0) { QSKIP("this build has neither in-tree effect fixture"); }
}
void ControlDeviceCatalogueTest::hostedVendorsAreTheFactoriesOwn() {
	const QList<QStringList> cases{
		{QStringLiteral(VST3_TEST_INSTRUMENT_DIR), QStringLiteral("vst3"), QStringLiteral("Zene VST3 Test Instrument"),
			QStringLiteral("Zene Studio test fixture")},
		{QStringLiteral(CLAP_TEST_INSTRUMENT_DIR), QStringLiteral("clap"), QStringLiteral("org.lmms.test.clap-instrument"),
			QStringLiteral("LMMS contributors")},
		{QStringLiteral(CLAP_TEST_EFFECT_DIR), QStringLiteral("clap"), QStringLiteral("LMMS CLAP Test Gain"),
			QStringLiteral("LMMS contributors")}};
	int checked = 0;
	for (const QStringList& c : cases)
	{
		if (c[0].isEmpty() || !QFileInfo::exists(c[0])) { continue; }
		ConfigManager::inst()->setVSTDir(c[0]);
		const QString id = listedDevice(c[1], c[2]).value(QStringLiteral("id")).toString();
		ControlDeviceEntry entry;
		int index = -1;
		ControlResult error;
		QVERIFY2(controlDeviceById(id, &entry, &index, &error), qPrintable(c[2] + QStringLiteral(" is not listed")));
		QCOMPARE(gui::devicelabels::vendorOf(entry), c[3]);
		++checked;
	}
	if (checked == 0) { QSKIP("this build has no in-tree VST3 or CLAP fixture"); }
}

namespace
{

//! The catalogue the stale-id regression injects instead of this build's
//! discovery: "the plug-in directory changed between the listing and the load"
//! becomes an in-process, deterministic event on every platform and every
//! plug-in-host option (cluster new-p9-80).
QList<ControlDeviceEntry> injectedCatalogue;

QList<ControlDeviceEntry> injectedCatalogueSource()
{
	return injectedCatalogue;
}

//! The first two indexes of loadable devices in \a format that instantiate through
//! the same host path (one kind, one format), or empty; an empty \a format accepts
//! any. A loadable pair is what makes the regression show a WRONG LOAD rather than
//! a failed lookup: without the fix, plugin.load really instantiates the device
//! that took the id's place.
QList<int> pairOfLoadableDevices(const QList<ControlDeviceEntry>& catalogue, const QString& format)
{
	for (int i = 0; i < catalogue.size(); ++i)
	{
		if (!catalogue.at(i).loadable) { continue; }
		if (!format.isEmpty() && catalogue.at(i).format != format) { continue; }
		for (int j = i + 1; j < catalogue.size(); ++j)
		{
			const ControlDeviceEntry& candidate = catalogue.at(j);
			if (candidate.loadable && candidate.kind == catalogue.at(i).kind
				&& candidate.format == catalogue.at(i).format)
			{
				return {i, j};
			}
		}
	}
	return {};
}

//! The pair the regression moves: an LV2 pair when this build has one - the LV2
//! host ships in every test build here, so both devices really instantiate - else
//! any same-host pair the catalogue offers.
QList<int> sameHostDeviceIndexes(const QList<ControlDeviceEntry>& catalogue)
{
	const QList<int> lv2 = pairOfLoadableDevices(catalogue, QStringLiteral("lv2"));
	return lv2.isEmpty() ? pairOfLoadableDevices(catalogue, QString()) : lv2;
}

//! \a catalogue with the entries at \a first and \a second exchanged: the plug-in
//! directory listing the same devices in another order.
QList<ControlDeviceEntry> catalogueWithSwappedEntries(QList<ControlDeviceEntry> catalogue,
	int first, int second)
{
	const ControlDeviceEntry moved = catalogue.at(first);
	catalogue[first] = catalogue.at(second);
	catalogue[second] = moved;
	return catalogue;
}

//! \a catalogue after the plug-in at \a position was uninstalled: every entry
//! behind it moves up one place.
QList<ControlDeviceEntry> catalogueWithoutEntry(QList<ControlDeviceEntry> catalogue, int position)
{
	catalogue.removeAt(position);
	return catalogue;
}

//! The device a plug-in install adds: \a like under another name (a different identity), listed FIRST so
//! every device that was there sits one place later.
QList<ControlDeviceEntry> catalogueWithAddedFirstEntry(QList<ControlDeviceEntry> catalogue,
	const ControlDeviceEntry& like)
{
	ControlDeviceEntry added = like;
	added.name = like.name + QStringLiteral("-installed-after-the-listing");
	catalogue.prepend(added);
	return catalogue;
}

//! Points the catalogue at \a catalogue and lists it, as a client does before it
//! holds a dev-<n>.
ControlResult listInjectedCatalogue(const QList<ControlDeviceEntry>& catalogue)
{
	injectedCatalogue = catalogue;
	controlDeviceCatalogueSetSourceForTest(&injectedCatalogueSource);
	return ControlRegistry::instance()->invoke(QStringLiteral("plugin.list"), QJsonObject{});
}

//! Drops the seam: the seam is process-wide, so a slot never leaves its own behind.
struct RealCatalogueOnExit
{
	~RealCatalogueOnExit() { controlDeviceCatalogueSetSourceForTest(nullptr); }
};

//! The id plugin.list reports for the device \a name of \a format in \a listed, or empty.
QString listedIdOf(const ControlResult& listed, const QString& name, const QString& format)
{
	for (const QJsonValue& value : listed.result.value(QStringLiteral("devices")).toArray())
	{
		const QJsonObject device = value.toObject();
		if (device.value(QStringLiteral("name")).toString() == name
			&& device.value(QStringLiteral("format")).toString() == format)
		{
			return device.value(QStringLiteral("id")).toString();
		}
	}
	return QString();
}

QSet<QString> listedIds(const ControlResult& listed)
{
	QSet<QString> ids;
	for (const QJsonValue& value : listed.result.value(QStringLiteral("devices")).toArray())
	{
		ids.insert(value.toObject().value(QStringLiteral("id")).toString());
	}
	return ids;
}

//! The name \a id resolves to; empty and *error set when it is refused.
QString resolvedName(const QString& id, ControlResult* error)
{
	ControlDeviceEntry entry;
	int index = -1;
	return controlDeviceById(id, &entry, &index, error) ? entry.name : QString();
}

//! A listed catalogue and two of its loadable same-host devices, with the ids the
//! listing gave them: what a client holds when it calls plugin.load later.
struct HeldPair
{
	QList<ControlDeviceEntry> real;
	int held = -1;
	int other = -1;
	QString heldId;
	QString otherId;
	ControlResult listed;

	const ControlDeviceEntry& heldEntry() const { return real.at(held); }
	const ControlDeviceEntry& otherEntry() const { return real.at(other); }
};

bool listHeldPair(HeldPair* pair)
{
	pair->real = controlDeviceCatalogue();
	const QList<int> indexes = sameHostDeviceIndexes(pair->real);
	if (indexes.size() != 2) { return false; }
	pair->held = indexes.at(0);
	pair->other = indexes.at(1);
	pair->listed = listInjectedCatalogue(pair->real);
	pair->heldId = listedIdOf(pair->listed, pair->heldEntry().name, pair->heldEntry().format);
	pair->otherId = listedIdOf(pair->listed, pair->otherEntry().name, pair->otherEntry().format);
	return pair->listed.ok && !pair->heldId.isEmpty() && !pair->otherId.isEmpty();
}

//! The stored-preset identity of \a entry, as controlChainPresetEntry() matches it.
ControlChainPresetDevice presetDeviceOf(const ControlDeviceEntry& entry)
{
	ControlChainPresetDevice device;
	device.plugin = entry.name;
	device.format = entry.format;
	device.file = entry.file;
	device.label = entry.label;
	device.uri = entry.uri;
	return device;
}

} // namespace

void ControlDeviceCatalogueTest::idStaysOnItsDeviceWhenTheCatalogueIsReordered() {
	RealCatalogueOnExit restore;
	HeldPair pair;
	QVERIFY2(listHeldPair(&pair), "this build lists no two loadable devices of one kind and format");

	// The plug-in directory lists the same devices in another order: each id the client holds keeps
	// naming the device it was handed out for.
	injectedCatalogue = catalogueWithSwappedEntries(pair.real, pair.held, pair.other);

	ControlResult error;
	QCOMPARE(resolvedName(pair.heldId, &error), pair.heldEntry().name);
	QCOMPARE(resolvedName(pair.otherId, &error), pair.otherEntry().name);
	const ControlResult relisted = ControlRegistry::instance()->invoke(QStringLiteral("plugin.list"), QJsonObject{});
	QCOMPARE(listedIdOf(relisted, pair.heldEntry().name, pair.heldEntry().format), pair.heldId);
	QCOMPARE(listedIdOf(relisted, pair.otherEntry().name, pair.otherEntry().format), pair.otherId);
}
void ControlDeviceCatalogueTest::idOfAnUninstalledDeviceIsRefusedNotRepointed() {
	RealCatalogueOnExit restore;
	HeldPair pair;
	QVERIFY2(listHeldPair(&pair), "this build lists no two loadable devices of one kind and format");

	injectedCatalogue = catalogueWithoutEntry(pair.real, pair.held);

	ControlResult error;
	const QString resolved = resolvedName(pair.heldId, &error);
	QVERIFY2(resolved.isEmpty(), qPrintable(QStringLiteral("the id of the removed '%1' resolved to '%2'")
		.arg(pair.heldEntry().name, resolved)));
	QCOMPARE(error.errorKind, ControlErrorKind::Refused);
	QVERIFY2(error.errorMessage.contains(pair.heldEntry().name), qPrintable(error.errorMessage));
	// Only the uninstalled device's id is lost: the device behind it keeps its id although it moved up.
	ControlResult otherError;
	QCOMPARE(resolvedName(pair.otherId, &otherError), pair.otherEntry().name);
}
void ControlDeviceCatalogueTest::idOfAnUninstalledDeviceCannotBeLoadedOntoATrack() {
	RealCatalogueOnExit restore;
	HeldPair pair;
	QVERIFY2(listHeldPair(&pair), "this build lists no two loadable devices of one kind and format");
	injectedCatalogue = catalogueWithoutEntry(pair.real, pair.held);

	// A stale id must not put the device that took its place on the target: what the load path would
	// have created is measured, not just the refusal.
	auto* track = new InstrumentTrack(Engine::getSong());
	ControlTarget target;
	ControlResult resolved;
	QVERIFY(resolveControlTarget(control::trackIdOf(track), &target, &resolved));
	const int effectsBefore = static_cast<int>(target.chain->effects().size());
	const QString instrumentBefore = track->instrument() != nullptr
		? QString::fromUtf8(track->instrument()->descriptor()->name) : QString();

	const ControlResult loaded = ControlRegistry::instance()->invoke(QStringLiteral("plugin.load"),
		QJsonObject{{QStringLiteral("target"), control::trackIdOf(track)}, {QStringLiteral("device"), pair.heldId}});
	QVERIFY2(!loaded.ok, qPrintable(QStringLiteral("plugin.load loaded a device for the id of the removed '%1'")
		.arg(pair.heldEntry().name)));
	QCOMPARE(loaded.errorKind, ControlErrorKind::Refused);
	QCOMPARE(static_cast<int>(target.chain->effects().size()), effectsBefore);
	QCOMPARE(track->instrument() != nullptr ? QString::fromUtf8(track->instrument()->descriptor()->name)
		: QString(), instrumentBefore);

	// The load the other id exists for still runs, and its reply names the id it was loaded by.
	const ControlResult loadedOther = ControlRegistry::instance()->invoke(QStringLiteral("plugin.load"),
		QJsonObject{{QStringLiteral("target"), control::trackIdOf(track)}, {QStringLiteral("device"), pair.otherId}});
	QVERIFY2(loadedOther.ok, qPrintable(loadedOther.errorMessage));
	QCOMPARE(loadedOther.result.value(QStringLiteral("device")).toString(), pair.otherId);
}
void ControlDeviceCatalogueTest::deviceInstalledLaterGetsAnIdNoDeviceHad() {
	RealCatalogueOnExit restore;
	HeldPair pair;
	QVERIFY2(listHeldPair(&pair), "this build lists no two loadable devices of one kind and format");
	const QSet<QString> before = listedIds(pair.listed);

	injectedCatalogue = catalogueWithAddedFirstEntry(pair.real, pair.heldEntry());
	const ControlResult relisted = ControlRegistry::instance()->invoke(QStringLiteral("plugin.list"), QJsonObject{});
	const QString addedId = listedIdOf(relisted, pair.heldEntry().name + QStringLiteral("-installed-after-the-listing"),
		pair.heldEntry().format);
	QVERIFY2(!addedId.isEmpty(), "the installed device is not listed");
	QVERIFY2(!before.contains(addedId), qPrintable(QStringLiteral("the installed device took '%1', an id the "
		"earlier listing already gave a device").arg(addedId)));
	ControlResult error;
	QCOMPARE(resolvedName(addedId, &error), pair.heldEntry().name + QStringLiteral("-installed-after-the-listing"));

	// Every device that was there keeps its id although each now sits one place later, and an id no
	// device ever had is a not_found, not another device.
	QCOMPARE(resolvedName(pair.heldId, &error), pair.heldEntry().name);
	QCOMPARE(resolvedName(pair.otherId, &error), pair.otherEntry().name);
	ControlResult unknown;
	QVERIFY(resolvedName(QStringLiteral("dev-999999"), &unknown).isEmpty());
	QCOMPARE(unknown.errorKind, ControlErrorKind::NotFound);
}
void ControlDeviceCatalogueTest::presetDeviceReportsTheIdPluginListGave() {
	RealCatalogueOnExit restore;
	HeldPair pair;
	QVERIFY2(listHeldPair(&pair), "this build lists no two loadable devices of one kind and format");
	injectedCatalogue = catalogueWithSwappedEntries(pair.real, pair.held, pair.other);

	// A chain preset names its device by identity; the dev-<n> its reply carries must still be the id
	// plugin.list gave that device, not the device's place in the refreshed list.
	ControlDeviceEntry entry;
	int index = -1;
	ControlResult error;
	QVERIFY2(controlChainPresetEntry(presetDeviceOf(pair.heldEntry()), &entry, &index, &error),
		qPrintable(error.errorMessage));
	QCOMPARE(entry.name, pair.heldEntry().name);
	QCOMPARE(control::deviceId(index), pair.heldId);
}
