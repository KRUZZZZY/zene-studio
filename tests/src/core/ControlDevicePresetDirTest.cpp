/*
 * ControlDevicePresetDirTest.cpp - cluster new-p11-60: a device's preset
 * folder must not escape the preset directory.
 *
 * The folder an effect or instrument resolves to comes from the device
 * itself (a LADSPA plug-in's label, a hosted plug-in's identity, an
 * instrument's display name), so it is attacker-shaped input, unlike the
 * preset NAME, which controlSafePresetName already validates. A folder such
 * as "../../outside" made plugin.preset_save write outside the user preset
 * directory (and preset_load/list/remove/rename read, delete or move there).
 *
 * The rule under test: controlUserPresetDir, controlFactoryPresetDir and the
 * legacy shared folder answer empty when the folder would resolve outside
 * its preset directory as the filesystem actually traverses it - a ".."
 * after a symlink pops the symlink TARGET, not the link name, and a factory
 * folder under the "data:/" search alias is checked under every registered
 * search root. They answer exactly base + folder + '/' for every folder that
 * stays inside on that traversal - including the ones that were already
 * inside before this check (a name containing ".." as a substring, a nested
 * "a/b", an empty folder) and, where the host treats it as a literal filename
 * character, a name containing a backslash. Every plugin.preset_* command
 * refuses an unsafe own or legacy folder with a typed invalid_args error
 * instead of passing an empty directory (the current directory) to QDir/QFile.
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
#include <QStringList>
#include <QTemporaryDir>

#include "AudioBusHandle.h"
#include "ConfigManager.h"
#include "ControlDeviceSupport.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "Plugin.h"
#include "PluginFactory.h"
#include "Song.h"
#include "Track.h"

using namespace lmms;

namespace
{

ControlDeviceHandle handleForFolder(const QString& folder)
{
	ControlDeviceHandle handle;
	handle.pluginName = QStringLiteral("ladspaeffect");
	handle.folder = folder;
	return handle;
}

struct CurrentDirGuard
{
	QString previous = QDir::currentPath();
	explicit CurrentDirGuard(const QString& dir) { QDir::setCurrent(dir); }
	~CurrentDirGuard() { QDir::setCurrent(previous); }
};

struct SearchPathGuard
{
	QStringList previous = QDir::searchPaths(QStringLiteral("data"));
	~SearchPathGuard() { QDir::setSearchPaths(QStringLiteral("data"), previous); }
};

// Cluster 4984: a hosted effect's preset folder comes from its own class / id.
using HostKey = Plugin::Descriptor::SubPluginFeatures::Key;

HostKey::AttributeMap one(const char* name, const QString& value)
{
	return HostKey::AttributeMap{{QString::fromLatin1(name), value}};
}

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

ControlResult runCommand(const QString& id, const QJsonObject& args = QJsonObject())
{
	return ControlRegistry::instance()->invoke(id, args);
}

struct HostedDevice
{
	QString target;
	QString plugin;
	QByteArray state;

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

QString escapedDir()
{
	return QDir::cleanPath(ConfigManager::inst()->userPresetsDir()
		+ QStringLiteral("../../escape")) + QLatin1Char('/');
}

HostedDevice escapeDevice()
{
	const HostedDevice device = deviceOnTrack(one("plugin", QStringLiteral("../../escape")));
	if (!device.plugin.isEmpty())
	{
		writeBytes(escapedDir(), QStringLiteral("outside.xpf"), device.state);
	}
	return device;
}

} // namespace

class ControlDevicePresetDirTest : public QObject
{
	Q_OBJECT

	QTemporaryDir m_dir;

	void verifyAllCommandsReject(const HostedDevice& device, const QString& escapedPath)
	{
		const QByteArray before = readBytes(escapedPath);
		const ControlResult listed = runCommand(QStringLiteral("plugin.preset_list"), device.args());
		QCOMPARE(listed.errorKind, ControlErrorKind::InvalidArgs);
		const ControlResult saved = runCommand(QStringLiteral("plugin.preset_save"),
			device.args(QStringLiteral("newpreset")));
		QCOMPARE(saved.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY(!QFileInfo::exists(QFileInfo(escapedPath).absolutePath() + QStringLiteral("/newpreset.xpf")));
		const ControlResult loaded = runCommand(QStringLiteral("plugin.preset_load"),
			device.args(QStringLiteral("outside")));
		QCOMPARE(loaded.errorKind, ControlErrorKind::InvalidArgs);
		const ControlResult removed = runCommand(QStringLiteral("plugin.preset_remove"),
			device.args(QStringLiteral("outside")));
		QCOMPARE(removed.errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(readBytes(escapedPath), before);
		QJsonObject renameArgs = device.args(QStringLiteral("outside"));
		renameArgs.insert(QStringLiteral("new_name"), QStringLiteral("renamed"));
		const ControlResult renamed = runCommand(QStringLiteral("plugin.preset_rename"), renameArgs);
		QCOMPARE(renamed.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY(QFileInfo::exists(escapedPath));
	}

private slots:
	void initTestCase()
	{
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
		Engine::init(true);
		QVERIFY(m_dir.isValid());
		ConfigManager::inst()->setWorkingDir(QDir(m_dir.path()).filePath(QStringLiteral("work")));
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		if (Engine::getSong() != nullptr) { Engine::destroy(); }
	}

	void cleanup()
	{
		const QString root = ConfigManager::inst()->userPresetsDir();
		if (root.startsWith(m_dir.path())) { QDir(root).removeRecursively(); }
	}

	//! Every folder that resolves inside its preset directory keeps the
	//! exact path it had before the containment check - old presets stay
	//! where they were saved.
	void foldersInsideThePresetDirectoryAreUnchanged()
	{
		const QStringList folders{
			QStringLiteral("amplifier"),
			QStringLiteral("Triple Oscillator"),
			QStringLiteral("Foo..Bar"),
			QStringLiteral("a/b"),
			QStringLiteral("a/../b"),
			QStringLiteral("."),
			QStringLiteral(""),
		};
		for (const QString& folder : folders)
		{
			const ControlDeviceHandle handle = handleForFolder(folder);
			QCOMPARE(controlUserPresetDir(handle),
				ConfigManager::inst()->userPresetsDir() + folder + QLatin1Char('/'));
			QCOMPARE(controlFactoryPresetDir(handle),
				ConfigManager::inst()->factoryPresetsDir() + folder + QLatin1Char('/'));
		}
	}

	//! A folder with traversal components - the LADSPA-label case - must
	//! not produce a directory outside the preset tree, in either tree.
	void foldersEscapingThePresetDirectoryAreRefused()
	{
		const QStringList folders{
			QStringLiteral("../../outside"),
			QStringLiteral("../outside"),
			QStringLiteral(".."),
			QStringLiteral("a/../../outside"),
		};
		for (const QString& folder : folders)
		{
			const ControlDeviceHandle handle = handleForFolder(folder);
			QVERIFY2(controlUserPresetDir(handle).isEmpty(),
				qPrintable(QStringLiteral("user dir for '%1'").arg(folder)));
			QVERIFY2(controlFactoryPresetDir(handle).isEmpty(),
				qPrintable(QStringLiteral("factory dir for '%1'").arg(folder)));
		}
		// A pluginName fallback and an instrument-style display name are
		// contained on exactly the same rule.
		ControlDeviceHandle fallback;
		fallback.pluginName = QStringLiteral("../../outside");
		fallback.folder = fallback.pluginName;
		QVERIFY(controlUserPresetDir(fallback).isEmpty());
		QVERIFY(controlFactoryPresetDir(fallback).isEmpty());
	}

	//! A symlink inside the preset directory that points outside it must
	//! not launder the escape: the canonical path is what is checked.
	void aSymlinkedFolderPointingOutsideIsRefused()
	{
		const QString outside = m_dir.filePath(QStringLiteral("outside"));
		QVERIFY(QDir().mkpath(outside));
		const QString presets = ConfigManager::inst()->userPresetsDir();
		QVERIFY(QDir().mkpath(presets));
		if (QFile::link(outside, presets + QStringLiteral("linkout")))
		{
			QVERIFY(controlUserPresetDir(handleForFolder(QStringLiteral("linkout"))).isEmpty());
		}
		QVERIFY(QFileInfo::exists(outside));
	}

	//! A backslash is a separator on Windows and a literal filename
	//! character elsewhere. The same folder string must therefore be
	//! refused as traversal only where the host would traverse it, and
	//! kept byte-identical where it names a contained literal folder
	//! (presets already saved under such a name stay reachable).
	void backslashFolderFollowsTheHostSeparatorRule()
	{
		const QStringList literalFolders{
			QStringLiteral("Foo\\Bar"),
			QStringLiteral("..\\outside"),
			QStringLiteral("a\\..\\..\\outside"),
		};
#ifdef Q_OS_WIN32
		const QStringList refused{
			QStringLiteral("..\\outside"),
			QStringLiteral("a\\..\\..\\outside"),
		};
		for (const QString& folder : refused)
		{
			const ControlDeviceHandle handle = handleForFolder(folder);
			QVERIFY2(controlUserPresetDir(handle).isEmpty(),
				qPrintable(QStringLiteral("user dir for '%1'").arg(folder)));
			QVERIFY2(controlFactoryPresetDir(handle).isEmpty(),
				qPrintable(QStringLiteral("factory dir for '%1'").arg(folder)));
		}
		const ControlDeviceHandle nested = handleForFolder(QStringLiteral("Foo\\Bar"));
		QCOMPARE(controlUserPresetDir(nested),
			ConfigManager::inst()->userPresetsDir() + QStringLiteral("Foo\\Bar") + QLatin1Char('/'));
#else
		for (const QString& folder : literalFolders)
		{
			const ControlDeviceHandle handle = handleForFolder(folder);
			QCOMPARE(controlUserPresetDir(handle),
				ConfigManager::inst()->userPresetsDir() + folder + QLatin1Char('/'));
			QCOMPARE(controlFactoryPresetDir(handle),
				ConfigManager::inst()->factoryPresetsDir() + folder + QLatin1Char('/'));
		}
#endif
	}

	//! "link/.." must be judged as the filesystem traverses it: the ".."
	//! pops the symlink target's parent, not the directory holding the
	//! link. A lexical cleanup first would erase the link and wave the
	//! path through, and mkpath/QSaveFile on the returned string would
	//! then write in the target's parent - outside the preset tree.
	void symlinkFollowedByDotDotIsCheckedAsTraversed()
	{
		const QString presets = ConfigManager::inst()->userPresetsDir();
		const QString target = m_dir.filePath(QStringLiteral("outside/sub"));
		QVERIFY(QDir().mkpath(target));
		QVERIFY(QDir().mkpath(presets));
		if (QFile::link(target, presets + QStringLiteral("linkdot")))
		{
			QVERIFY(controlUserPresetDir(handleForFolder(QStringLiteral("linkdot/.."))).isEmpty());
			QVERIFY(controlUserPresetDir(handleForFolder(QStringLiteral("linkdot/../evil"))).isEmpty());
		}
		// A relative symlink target resolves the same way.
		if (QFile::link(QStringLiteral("../outside/sub"), presets + QStringLiteral("linkrel")))
		{
			QVERIFY(controlUserPresetDir(handleForFolder(QStringLiteral("linkrel/.."))).isEmpty());
		}
		// A dangling symlink has no canonical path: nothing below it can
		// be shown to stay inside, ".." included.
		if (QFile::link(QStringLiteral("../outside/missing"), presets + QStringLiteral("linkdangle")))
		{
			QVERIFY(controlUserPresetDir(handleForFolder(QStringLiteral("linkdangle/.."))).isEmpty());
		}
		QVERIFY(QFileInfo::exists(target));
	}

	//! The same shape staying inside is allowed unchanged: a link to a
	//! subdirectory of the preset tree, climbed out of with "..", still
	//! resolves inside it.
	void symlinkFollowedByDotDotInsideStaysAllowed()
	{
		const QString presets = ConfigManager::inst()->userPresetsDir();
		const QString target = presets + QStringLiteral("real/sub");
		QVERIFY(QDir().mkpath(target));
		if (QFile::link(target, presets + QStringLiteral("linkin")))
		{
			QCOMPARE(controlUserPresetDir(handleForFolder(QStringLiteral("linkin/.."))),
				presets + QStringLiteral("linkin/../"));
		}
		QVERIFY(QFileInfo::exists(target));
	}

	//! The factory tree is reached through the "data:/" Qt search alias.
	//! A symlink in one registered search root pointing outside that
	//! root's preset tree must refuse the factory folder - QFile picks
	//! the first root where the preset FILE exists, so such a root is
	//! an applicable resolution even when an earlier root is clean.
	void factorySymlinkPointingOutsideIsRefused()
	{
		SearchPathGuard guard;
		QTemporaryDir factoryWorld;
		QVERIFY(factoryWorld.isValid());
		const QString factoryRoot = factoryWorld.path();
		QVERIFY(QDir().mkpath(factoryRoot + QStringLiteral("/presets")));
		const QString outside = m_dir.filePath(QStringLiteral("factory-outside"));
		QVERIFY(QDir().mkpath(outside));
		QDir::addSearchPath(QStringLiteral("data"), factoryRoot);
		const bool linked = QFile::link(outside, factoryRoot + QStringLiteral("/presets/linkfact"));
		const QString linkDir = controlFactoryPresetDir(handleForFolder(QStringLiteral("linkfact")));
		const QString linkParent = controlFactoryPresetDir(handleForFolder(QStringLiteral("linkfact/..")));
		const QString amplifier = controlFactoryPresetDir(handleForFolder(QStringLiteral("amplifier")));
		if (linked)
		{
			QVERIFY(linkDir.isEmpty());
			QVERIFY(linkParent.isEmpty());
		}
		QVERIFY(!amplifier.isEmpty());
		QVERIFY(QFileInfo::exists(outside));
	}

	//! A legacy shared folder with traversal components is not read: the
	//! old lookup returns nothing instead of listing or finding the escaped
	//! directory's preset.
	void legacyFolderTraversalIsNotRead()
	{
		EffectChain chain{nullptr};
		ControlDeviceHandle handle = hostedHandle(chain, one("class", QStringLiteral("Reverb A")));
		QVERIFY(handle.effect != nullptr);
		const QByteArray state = controlDeviceStateBytes(handle);
		handle.folder = QStringLiteral("amplifier");
		handle.legacyFolder = QStringLiteral("../../outside");
		const QString outside = m_dir.filePath(QStringLiteral("outside"));
		QVERIFY(QDir().mkpath(ConfigManager::inst()->userPresetsDir()));
		QVERIFY(writeBytes(outside + QLatin1Char('/'), QStringLiteral("evil.xpf"), state));
		QVERIFY(controlListDevicePresets(handle).isEmpty());
		QVERIFY(controlFindDevicePreset(handle, QStringLiteral("evil.xpf")).path.isEmpty());
		QVERIFY(QFileInfo::exists(outside + QStringLiteral("/evil.xpf")));
	}

	//! Traversal in the device's own folder (a raw LADSPA label) is refused
	//! by every preset command with a typed invalid_args, and nothing outside
	//! the preset directory is written, read, deleted or renamed.
	void ownFolderTraversalIsRejectedByEveryPresetCommand()
	{
		CurrentDirGuard cwd(m_dir.path());
		const HostedDevice device = escapeDevice();
		QVERIFY(!device.plugin.isEmpty());
		const QString escaped = escapedDir() + QStringLiteral("outside.xpf");
		QVERIFY(QFileInfo::exists(escaped));
		verifyAllCommandsReject(device, escaped);
		QVERIFY(controlUserPresetDir(handleForFolder(QStringLiteral("../../escape"))).isEmpty());
	}

	//! A legacy folder whose symlink leaves the preset tree is refused by every
	//! preset command too, even though the device's own folder is inside it.
	void legacyFolderSymlinkEscapeIsRejectedByEveryPresetCommand()
	{
		HostedDevice device = deviceOnTrack(one("class", QStringLiteral("Reverb A")));
		QVERIFY(!device.plugin.isEmpty());
		const QString outside = m_dir.filePath(QStringLiteral("legacy-outside"));
		QVERIFY(writeBytes(outside + QLatin1Char('/'), QStringLiteral("outside.xpf"), device.state));
		const QString presets = ConfigManager::inst()->userPresetsDir();
		QVERIFY(QDir().mkpath(presets));
		if (!QFile::link(outside, presets + QStringLiteral("amplifier"))) { return; }
		verifyAllCommandsReject(device, outside + QStringLiteral("/outside.xpf"));
	}
};

QTEST_GUILESS_MAIN(ControlDevicePresetDirTest)
#include "ControlDevicePresetDirTest.moc"
