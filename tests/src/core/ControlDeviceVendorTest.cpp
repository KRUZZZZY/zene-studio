/*
 * ControlDeviceVendorTest.cpp - plugin.list's `vendor` is the device picker's
 *                               vendor (Q050-090).
 *
 * Every device entry carries who made it, as its own format reports it, and the
 * device picker reads the same core string and only adds its "Not reported"
 * words - the wire and the window cannot disagree. Split out of
 * ControlDeviceCatalogueTest.cpp, which the file-length ratchet had already
 * flagged, so the vendor proof lives in its own registered binary.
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

#include <QtTest>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QTemporaryDir>

#include "AudioBusHandle.h"
#include "ConfigManager.h"
#include "ControlDeviceSupport.h"
#include "ControlVocabulary.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Plugin.h"
#include "PluginFactory.h"
#include "ControlRegistry.h"
#include "DevicePicker.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "Song.h"
#include "Track.h"

using namespace lmms;

namespace
{

//! The plugin.list entry of @a format named @a name (its "name" or "display_name"), or an empty object.
QJsonObject listedDevice(const QString& format, const QString& name)
{
	const ControlResult listed = ControlRegistry::instance()->invoke(QStringLiteral("plugin.list"),
		QJsonObject{{QStringLiteral("format"), format}});
	for (const QJsonValue& value : listed.result.value(QStringLiteral("devices")).toArray())
	{
		const QJsonObject device = value.toObject();
		if (device.value(QStringLiteral("name")).toString() == name
			|| device.value(QStringLiteral("display_name")).toString() == name)
		{
			return device;
		}
	}
	return QJsonObject();
}


// Cluster 4984: a hosted effect's preset folder comes from its own class / id.
using HostKey = Plugin::Descriptor::SubPluginFeatures::Key;

//! The built-in amplifier hosted under a key carrying @a attributes: the key is
//! what the effect reports, exactly as a VST3 / CLAP / LADSPA host's key is.
ControlDeviceHandle hostedHandle(EffectChain& chain, const HostKey::AttributeMap& attributes)
{
	const Plugin::Descriptor* descriptor = getPluginFactory()->pluginInfo("amplifier").descriptor;
	HostKey key(descriptor, QStringLiteral("hosted"), attributes);
	Effect* effect = Effect::instantiate(QStringLiteral("amplifier"), &chain, &key);
	chain.appendEffect(effect);
	ControlTarget target;
	target.chain = &chain;
	ControlDeviceHandle handle;
	ControlResult error;
	if (!resolveControlDevice(target, control::effectIdOf(effect), &handle, &error)) { return ControlDeviceHandle(); }
	return handle;
}

HostKey::AttributeMap one(const char* name, const QString& value)
{
	return HostKey::AttributeMap{{QString::fromLatin1(name), value}};
}

// Cluster 4984: presets saved in the old shared folder are still found, by plugin identity.

ControlResult runCommand(const QString& id, const QJsonObject& args = QJsonObject())
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The folder every effect of one host module shared before each got its own: for
//! the built-in amplifier hosted under a key with no `plugin` attribute, its module name.
QString legacyDir()
{
	return ConfigManager::inst()->userPresetsDir() + QStringLiteral("amplifier/");
}

bool writeBytes(const QString& dir, const QString& fileName, const QByteArray& bytes)
{
	if (!QDir().mkpath(dir)) { return false; }
	QFile file(dir + fileName);
	if (!file.open(QIODevice::WriteOnly)) { return false; }
	const bool written = file.write(bytes) == bytes.size();
	file.close();
	return written;
}

QByteArray readBytes(const QString& path)
{
	QFile file(path);
	return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

//! True when @a present exists and @a absent does not.
bool onlyAt(const QString& present, const QString& absent)
{
	return QFileInfo::exists(present) && !QFileInfo::exists(absent);
}

//! An amplifier hosted under a key, on a track's effect chain, addressable by the commands.
struct HostedDevice
{
	QString target;
	QString plugin;
	QByteArray state; //!< what plugin.preset_save would write for it

	QJsonObject args(const QString& name = QString()) const
	{
		QJsonObject args{{QStringLiteral("target"), target}, {QStringLiteral("plugin"), plugin}};
		if (!name.isEmpty()) { args.insert(QStringLiteral("name"), name); }
		return args;
	}
};

HostedDevice deviceOnTrack(const HostKey::AttributeMap& attributes)
{
	HostedDevice device;
	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	if (track == nullptr) { return device; }
	const ControlDeviceHandle handle = hostedHandle(*track->audioBusHandle()->effects(), attributes);
	if (handle.effect == nullptr) { return device; }
	device.target = control::trackIdOf(track);
	device.plugin = control::effectIdOf(handle.effect);
	device.state = controlDeviceStateBytes(handle);
	return device;
}

//! The state document of an amplifier hosted under @a attributes (written for some other device).
QByteArray stateOf(const HostKey::AttributeMap& attributes)
{
	EffectChain chain{nullptr};
	const ControlDeviceHandle handle = hostedHandle(chain, attributes);
	return handle.effect != nullptr ? controlDeviceStateBytes(handle) : QByteArray();
}

//! Into the old shared folder: the device's own preset, another class's, and a plain amplifier's (no key).
bool writeLegacyPresets(const HostedDevice& device)
{
	return writeBytes(legacyDir(), QStringLiteral("mine.xpf"), device.state)
		&& writeBytes(legacyDir(), QStringLiteral("other.xpf"), stateOf(one("class", QStringLiteral("Reverb B"))))
		&& writeBytes(legacyDir(), QStringLiteral("nokey.xpf"), stateOf(HostKey::AttributeMap()));
}

QJsonObject listing(const HostedDevice& device)
{
	return runCommand(QStringLiteral("plugin.preset_list"), device.args()).result;
}

//! The entries of plugin.preset_list's `presets` named @a name.
QJsonArray presetsNamed(const QJsonObject& listed, const QString& name)
{
	QJsonArray found;
	for (const QJsonValue& value : listed.value(QStringLiteral("presets")).toArray())
	{
		if (value.toObject().value(QStringLiteral("name")).toString() == name) { found.append(value); }
	}
	return found;
}

} // namespace

//! plugin.list's `vendor` is the picker's vendor, minus the window's
//! "Not reported" words - the wire and the window cannot disagree.
class ControlDeviceVendorTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		// Tell PluginFactory where the build-tree plugins live *before* it is
		// first instantiated (it reads LMMS_PLUGIN_DIR in its constructor).
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
		Engine::init(true);
		// A private working directory: the presets these slots write and remove are never the developer's own.
		QVERIFY(m_dir.isValid());
		ConfigManager::inst()->setWorkingDir(QDir(m_dir.path()).filePath(QStringLiteral("work")));
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		// The last slot tears the engine down itself; it must not be torn down twice.
		if (Engine::getSong() != nullptr) { Engine::destroy(); }
	}

	//! Every slot starts with an empty preset tree (only ever the private one).
	void cleanup()
	{
		const QString root = ConfigManager::inst()->userPresetsDir();
		if (root.startsWith(m_dir.path())) { QDir(root).removeRecursively(); }
	}

	void listedVendorIsThePickerVendor()
	{
		const ControlResult listed = ControlRegistry::instance()->invoke(QStringLiteral("plugin.list"));
		QVERIFY2(listed.ok, qPrintable(listed.errorMessage));
		const QJsonArray devices = listed.result.value(QStringLiteral("devices")).toArray();
		QVERIFY(!devices.isEmpty());
		for (const QJsonValue& value : devices)
		{
			const QJsonObject device = value.toObject();
			const QString id = device.value(QStringLiteral("id")).toString();
			QVERIFY2(device.contains(QStringLiteral("vendor")),
				qPrintable(QStringLiteral("device %1 carries no vendor").arg(id)));
			ControlDeviceEntry entry;
			int index = -1;
			ControlResult error;
			QVERIFY(controlDeviceById(id, &entry, &index, &error));
			const QString picker = gui::devicelabels::vendorOf(entry);
			const QString wire = device.value(QStringLiteral("vendor")).toString();
			if (wire.isEmpty())
			{
				QCOMPARE(picker, QStringLiteral("Not reported"));
			}
			else
			{
				QCOMPARE(wire, picker);
			}
		}
		// A built-in names its maker.
		const QJsonObject amplifier = listedDevice(QStringLiteral("builtin"), QStringLiteral("amplifier"));
		QVERIFY(!amplifier.isEmpty());
		QCOMPARE(amplifier.value(QStringLiteral("vendor")).toString(), QStringLiteral("Zene Studio"));
	}


	//! Two VST3 classes of one host module keep separate preset directories.
	void vst3ClassesDoNotShareAFolder()
	{
		EffectChain chain{nullptr};
		const ControlDeviceHandle a = hostedHandle(chain, one("class", QStringLiteral("Reverb A")));
		const ControlDeviceHandle b = hostedHandle(chain, one("class", QStringLiteral("Reverb B")));
		QVERIFY(a.effect != nullptr && b.effect != nullptr);
		QVERIFY2(controlUserPresetDir(a) != controlUserPresetDir(b), qPrintable(controlUserPresetDir(a)));
		QVERIFY2(controlFactoryPresetDir(a) != controlFactoryPresetDir(b), qPrintable(controlFactoryPresetDir(a)));
		// The same class resolves to the same folder every time.
		const ControlDeviceHandle again = hostedHandle(chain, one("class", QStringLiteral("Reverb A")));
		QCOMPARE(controlUserPresetDir(again), controlUserPresetDir(a));
	}

	//! Two CLAP ids of one host module keep separate preset directories.
	void clapIdsDoNotShareAFolder()
	{
		EffectChain chain{nullptr};
		const ControlDeviceHandle a = hostedHandle(chain, one("id", QStringLiteral("com.example.a")));
		const ControlDeviceHandle b = hostedHandle(chain, one("id", QStringLiteral("com.example.b")));
		QVERIFY(a.effect != nullptr && b.effect != nullptr);
		QVERIFY2(controlUserPresetDir(a) != controlUserPresetDir(b), qPrintable(controlUserPresetDir(a)));
	}

	//! A class name that is not a safe directory name stays one directory under
	//! the presets tree, and two such names stay distinct.
	void hostileIdentityStaysOneDirectory()
	{
		EffectChain chain{nullptr};
		const ControlDeviceHandle up = hostedHandle(chain, one("class", QStringLiteral("../../evil")));
		const ControlDeviceHandle dots = hostedHandle(chain, one("class", QStringLiteral("..")));
		const ControlDeviceHandle slash = hostedHandle(chain, one("class", QStringLiteral("a/b")));
		const ControlDeviceHandle under = hostedHandle(chain, one("class", QStringLiteral("a_b")));
		const QString root = QDir::cleanPath(ConfigManager::inst()->userPresetsDir());
		for (const ControlDeviceHandle* handle : {&up, &dots, &slash, &under})
		{
			QVERIFY(handle->effect != nullptr);
			const QString dir = QDir::cleanPath(controlUserPresetDir(*handle));
			QCOMPARE(QFileInfo(dir).dir().path(), root);
		}
		QVERIFY(controlUserPresetDir(slash) != controlUserPresetDir(under));
	}

	//! An over-long identity is cut to a usable name and stays distinct.
	void longIdentityIsBoundedAndDistinct()
	{
		EffectChain chain{nullptr};
		const QString stem(400, QLatin1Char('x'));
		const ControlDeviceHandle a = hostedHandle(chain, one("class", stem + QLatin1Char('1')));
		const ControlDeviceHandle b = hostedHandle(chain, one("class", stem + QLatin1Char('2')));
		QVERIFY(a.effect != nullptr && b.effect != nullptr);
		QVERIFY(a.folder.size() < 200);
		QVERIFY(a.folder != b.folder);
	}

	//! A LADSPA key's folder is its `plugin` label, unchanged, and a key with no
	//! identity attribute (a built-in) keeps the module's own name.
	void ladspaAndBuiltinFoldersAreUnchanged()
	{
		EffectChain chain{nullptr};
		const ControlDeviceHandle ladspa = hostedHandle(chain, one("plugin", QStringLiteral("amp_1181")));
		QCOMPARE(ladspa.folder, QStringLiteral("amp_1181"));
		const ControlDeviceHandle builtin = hostedHandle(chain, HostKey::AttributeMap());
		QCOMPARE(builtin.folder, QStringLiteral("amplifier"));
	}

	//! A preset saved in the old shared folder is listed for the device whose key it embeds,
	//! tagged legacy; another class's preset and a key-less one are not.
	void legacyPresetOfTheSamePluginIsListed()
	{
		const HostedDevice a = deviceOnTrack(one("class", QStringLiteral("Reverb A")));
		QVERIFY(!a.plugin.isEmpty());
		QVERIFY(writeLegacyPresets(a));
		const QJsonObject listed = listing(a);
		const QJsonArray mine = presetsNamed(listed, QStringLiteral("mine"));
		QCOMPARE(mine.size(), 1);
		QVERIFY(mine.first().toObject().value(QStringLiteral("legacy")).toBool());
		QCOMPARE(presetsNamed(listed, QStringLiteral("other")).size(), 0);
		QCOMPARE(presetsNamed(listed, QStringLiteral("nokey")).size(), 0);
	}

	//! ... and it loads from the old folder; another class's preset is not found.
	void legacyPresetOfTheSamePluginIsLoaded()
	{
		const HostedDevice a = deviceOnTrack(one("class", QStringLiteral("Reverb A")));
		QVERIFY(!a.plugin.isEmpty());
		QVERIFY(writeLegacyPresets(a));
		const ControlResult loaded = runCommand(QStringLiteral("plugin.preset_load"), a.args(QStringLiteral("mine")));
		QVERIFY2(loaded.ok, qPrintable(loaded.errorMessage));
		QCOMPARE(loaded.result.value(QStringLiteral("path")).toString(), legacyDir() + QStringLiteral("mine.xpf"));
		const ControlResult foreign = runCommand(QStringLiteral("plugin.preset_load"), a.args(QStringLiteral("other")));
		QVERIFY(!foreign.ok);
		QCOMPARE(foreign.errorKind, ControlErrorKind::NotFound);
	}

	//! A same-named file in the device's own folder hides the legacy one.
	void aSameNamedNewPresetHidesTheLegacyOne()
	{
		const HostedDevice a = deviceOnTrack(one("class", QStringLiteral("Reverb A")));
		QVERIFY(!a.plugin.isEmpty());
		QVERIFY(writeLegacyPresets(a));
		const QString newDir = listing(a).value(QStringLiteral("dir")).toString();
		QVERIFY(writeBytes(newDir, QStringLiteral("mine.xpf"), a.state));
		const QJsonArray mine = presetsNamed(listing(a), QStringLiteral("mine"));
		QCOMPARE(mine.size(), 1);
		const QJsonObject entry = mine.first().toObject();
		QVERIFY(!entry.contains(QStringLiteral("legacy")));
		QCOMPARE(entry.value(QStringLiteral("path")).toString(), newDir + QStringLiteral("mine.xpf"));
	}

	//! Renaming a legacy preset moves it into the device's own folder; one undo puts it back.
	void renamingALegacyPresetMovesItIntoTheNewFolder()
	{
		const HostedDevice a = deviceOnTrack(one("class", QStringLiteral("Reverb A")));
		QVERIFY(!a.plugin.isEmpty());
		QVERIFY(writeLegacyPresets(a));
		const QString newDir = listing(a).value(QStringLiteral("dir")).toString();
		const QString oldPath = legacyDir() + QStringLiteral("mine.xpf");
		QJsonObject args = a.args(QStringLiteral("mine"));
		args.insert(QStringLiteral("new_name"), QStringLiteral("moved"));
		const ControlResult renamed = runCommand(QStringLiteral("plugin.preset_rename"), args);
		QVERIFY2(renamed.ok, qPrintable(renamed.errorMessage));
		QCOMPARE(renamed.result.value(QStringLiteral("path")).toString(), newDir + QStringLiteral("moved.xpf"));
		QVERIFY(onlyAt(newDir + QStringLiteral("moved.xpf"), oldPath));
		QVERIFY(runCommand(QStringLiteral("control.undo")).ok);
		QVERIFY(onlyAt(oldPath, newDir + QStringLiteral("moved.xpf")));
	}

	//! Removing a legacy preset deletes the old file; one undo writes it back.
	void removingALegacyPresetDeletesIt()
	{
		const HostedDevice a = deviceOnTrack(one("class", QStringLiteral("Reverb A")));
		QVERIFY(!a.plugin.isEmpty());
		QVERIFY(writeLegacyPresets(a));
		const QString oldPath = legacyDir() + QStringLiteral("mine.xpf");
		const ControlResult removed = runCommand(QStringLiteral("plugin.preset_remove"), a.args(QStringLiteral("mine")));
		QVERIFY2(removed.ok, qPrintable(removed.errorMessage));
		QVERIFY(!QFileInfo::exists(oldPath));
		QVERIFY(runCommand(QStringLiteral("control.undo")).ok);
		QCOMPARE(readBytes(oldPath), a.state);
	}

	//! A plain amplifier's own folder IS that folder: its file is listed once, not tagged legacy.
	void aBuiltinIsListedOnce()
	{
		const HostedDevice plain = deviceOnTrack(HostKey::AttributeMap());
		QVERIFY(!plain.plugin.isEmpty());
		QVERIFY(writeBytes(legacyDir(), QStringLiteral("mine.xpf"), plain.state));
		const QJsonArray mine = presetsNamed(listing(plain), QStringLiteral("mine"));
		QCOMPARE(mine.size(), 1);
		QVERIFY(!mine.first().toObject().contains(QStringLiteral("legacy")));
	}

	//! A trk-<n> asked of a session with no song is a typed not_found, not a
	//! crash: the engine-free remote.target command reaches this resolver before
	//! any song is open. Runs last - it tears the engine down itself, and
	//! cleanupTestCase() leaves an already-destroyed engine alone.
	void trackTargetWithNoSongIsNotFound()
	{
		Engine::destroy();
		QVERIFY(Engine::getSong() == nullptr);
		ControlTarget target;
		ControlResult error;
		QVERIFY(!resolveControlTarget(QStringLiteral("trk-1"), &target, &error));
		QVERIFY2(error.errorKind == ControlErrorKind::NotFound, qPrintable(error.errorMessage));
	}

private:
	QTemporaryDir m_dir;
};

QTEST_GUILESS_MAIN(ControlDeviceVendorTest)
#include "ControlDeviceVendorTest.moc"
