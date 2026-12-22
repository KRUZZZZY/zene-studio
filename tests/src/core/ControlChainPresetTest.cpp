/*
 * ControlChainPresetTest.cpp - the chain.* command group's SURFACE (SPEC A11-A16,
 *                              the release contract section 3.1).
 *
 * The ENGINE half is include/ControlChainPresetSupport.h; this file holds the
 * surface to account, in process: the six registered ids with their schemas, the
 * six contract rows, the store's name rule and its location, the preset
 * document's identity round trip, and - the part that is not optional - the
 * measured effect of an apply. A command that answered ok and applied nothing
 * fails here: the second track's device list AND its parameter values are read
 * back through dsp.get_state and compared with the chain that was captured.
 *
 * The end-to-end proof that an AGENT can drive all of this over a real socket,
 * including a real project.save -> project.open round trip, is the registered
 * ctest ControlChainPresets (tests/control-chain-presets.py).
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
#include <QDomDocument>
#include <QDomElement>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>

#include "ControlChainPresetSupport.h"
#include "ControlExportPresetSupport.h"
#include "ControlDeviceSupport.h"
#include "ControlRegistry.h"
#include "ControlReversibility.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "ProjectJournal.h"
#include "ReversibilityTestSupport.h"

using namespace lmms;
using namespace revtest;

namespace
{

//! The preset every check of this file uses.
const QString kPreset = QStringLiteral("ControlChainPresetTest Chain");
//! ... and the name a rename takes it to.
const QString kRenamed = QStringLiteral("ControlChainPresetTest Renamed");

//! The six ids of the group, in the order the registration docs list them.
QStringList chainIds()
{
	return {
		QStringLiteral("chain.list"), QStringLiteral("chain.get_state"),
		QStringLiteral("chain.save"), QStringLiteral("chain.apply"),
		QStringLiteral("chain.rename"), QStringLiteral("chain.remove"),
	};
}

/*! A device state document of the shape plugin.state_save writes one.
 *
 *  Written by hand on purpose: the identity rules under test are the document's
 *  own attributes (plugin, hosted_file, hosted_id, hosted_uri), and a hand-built
 *  document is the only way to assert them without depending on which devices a
 *  build happens to ship.
 */
QByteArray deviceDocument(const QString& plugin, const QString& file, const QString& label,
	int gain)
{
	QDomDocument doc;
	QDomElement root = doc.createElement(QStringLiteral("zenepluginstate"));
	root.setAttribute(QStringLiteral("version"), 1);
	root.setAttribute(QStringLiteral("plugin"), plugin);
	if (!file.isEmpty()) { root.setAttribute(QStringLiteral("hosted_file"), file); }
	if (!label.isEmpty()) { root.setAttribute(QStringLiteral("hosted_id"), label); }
	doc.appendChild(root);
	QDomElement body = doc.createElement(QStringLiteral("effect"));
	body.setAttribute(QStringLiteral("on"), 1);
	body.setAttribute(QStringLiteral("gain"), gain);
	root.appendChild(body);
	return doc.toString().toUtf8();
}

//! A stored device of a document built above.
ControlChainPresetDevice deviceOf(const QByteArray& state)
{
	ControlChainPresetDevice device;
	device.state = state;
	ControlResult error;
	controlChainPresetIdentity(&device, &error);
	return device;
}

/*! Writes a VALID preset file into the store under \a name.
 *
 *  The document is built by hand from a device state document, so a check that
 *  only needs a READABLE preset does not depend on which devices - or which
 *  plugins - a build happens to ship. chain.rename reads the preset and moves
 *  its file; it never loads a device.
 */
bool writePresetFile(const QString& name)
{
	const QString path = controlChainPresetDir() + name + QStringLiteral(".zcp");
	if (!QDir().mkpath(controlChainPresetDir())) { return false; }
	const QList<ControlChainPresetDevice> devices{
		deviceOf(deviceDocument(QStringLiteral("amplifier"), QString(), QString(), 7))};
	ControlResult error;
	return controlWriteFileBytes(path, controlChainPresetDocument(name, devices), true, &error);
}

//! Every preset the store holds, by name.
QStringList storeNames()
{
	QStringList names;
	for (const QJsonValue& value : run(QStringLiteral("chain.list"))
		.result.value(QStringLiteral("presets")).toArray())
	{
		names.append(value.toObject().value(QStringLiteral("name")).toString());
	}
	return names;
}

//! The plugin name of every device of a preset, in the preset's own order.
QStringList presetPlugins(const QString& name)
{
	QStringList plugins;
	for (const QJsonValue& value : run(QStringLiteral("chain.get_state"),
			QJsonObject{{QStringLiteral("name"), name}})
		.result.value(QStringLiteral("devices")).toArray())
	{
		plugins.append(value.toObject().value(QStringLiteral("plugin")).toString());
	}
	return plugins;
}

//! The plugin name of every device of a live target, in the chain's own order.
QStringList livePlugins(const QString& target)
{
	QStringList plugins;
	for (const QJsonValue& value : deviceChain(target))
	{
		plugins.append(value.toObject().value(QStringLiteral("plugin")).toString());
	}
	return plugins;
}

/*! Every parameter value of every device of a live target, as ONE string:
 *  "fx-0:<plugin>:<value>,<value>|fx-1:...". A string rather than a nested list
 *  because a failure has to NAME the value that differs, and because it compares
 *  the devices in the chain's own order.
 */
QString liveValues(const QString& target)
{
	QStringList devices;
	for (const QJsonValue& value : deviceChain(target))
	{
		const QJsonObject device = value.toObject();
		QStringList values;
		for (const QJsonValue& parameter : device.value(QStringLiteral("parameters")).toArray())
		{
			values.append(QString::number(
				parameter.toObject().value(QStringLiteral("value")).toDouble(), 'g', 12));
		}
		devices.append(device.value(QStringLiteral("plugin")).toString()
			+ QLatin1Char(':') + values.join(QLatin1Char(',')));
	}
	return devices.join(QLatin1Char('|'));
}

//! Captures \a target's chain as \a name.
ControlResult savePreset(const QString& target, const QString& name)
{
	return run(QStringLiteral("chain.save"), QJsonObject{{QStringLiteral("target"), target},
		{QStringLiteral("name"), name}, {QStringLiteral("overwrite"), true}});
}

//! A preset of every loadable effect of this build, up to \a wanted of them.
int loadEffects(const QString& target, int wanted, QStringList* ids)
{
	const QStringList devices = loadableDevices(QStringLiteral("effect"));
	int loaded = 0;
	for (const QString& device : devices)
	{
		if (loaded >= wanted) { break; }
		const ControlResult result = run(QStringLiteral("plugin.load"),
			QJsonObject{{QStringLiteral("target"), target}, {QStringLiteral("device"), device}});
		if (!result.ok) { continue; }
		ids->append(result.result.value(QStringLiteral("id")).toString());
		++loaded;
	}
	return loaded;
}

} // namespace

class ControlChainPresetTest : public QObject
{
	Q_OBJECT
private slots:

	//! A private working directory, so the store this test writes is a temp one:
	//! a test must never touch the developer's own preset tree.
	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
		Engine::init(true);
		ControlRegistry::setReady(true);
		QVERIFY(m_world.isValid());
		ConfigManager::inst()->setWorkingDir(m_world.path());
	}

	void cleanupTestCase()
	{
		// Leave no preset behind, whatever an earlier check did.
		run(QStringLiteral("chain.remove"), QJsonObject{{QStringLiteral("name"), kPreset}});
		run(QStringLiteral("chain.remove"), QJsonObject{{QStringLiteral("name"), kRenamed}});
		run(QStringLiteral("chain.remove"),
			QJsonObject{{QStringLiteral("name"), QStringLiteral("ControlChainPresetTest Renamed2")}});
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! Files beyond the control reader's documented cap must be refused before
	//! their contents are copied into a QByteArray.
	void fileReaderRefusesOversizedFiles()
	{
		constexpr qint64 kOversizedFileSize = 64LL * 1024 * 1024 + 1;
		QTemporaryDir temp;
		QVERIFY(temp.isValid());
		const QString path = temp.filePath(QStringLiteral("oversized-state.xpf"));
		QFile file(path);
		QVERIFY(file.open(QIODevice::WriteOnly));
		QVERIFY(file.resize(kOversizedFileSize));
		file.close();

		QByteArray bytes("sentinel");
		ControlResult error;
		QVERIFY(!controlReadFileBytes(path, &bytes, &error));
		QCOMPARE(error.errorKind, ControlErrorKind::Refused);
		QCOMPARE(bytes, QByteArray("sentinel"));
	}

	//! Every command of the group declares the contract's parts.
	void requiredCommandsAreRegistered()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const QStringList mutating = {
			QStringLiteral("chain.save"), QStringLiteral("chain.apply"),
			QStringLiteral("chain.rename"), QStringLiteral("chain.remove")};
		for (const QString& id : chainIds())
		{
			QVERIFY2(registry->hasCommand(id), qPrintable(QStringLiteral("missing %1").arg(id)));
			const ControlCommand* cmd = registry->command(id);
			QVERIFY(cmd != nullptr);
			QCOMPARE(cmd->group, QStringLiteral("chain"));
			QVERIFY(!cmd->verb.isEmpty());
			QVERIFY(!cmd->description.isEmpty());
			QVERIFY(!cmd->argsSchema.isEmpty());
			QVERIFY(!cmd->resultSchema.isEmpty());
			QVERIFY2(cmd->requiresDecl.isEmpty(), qPrintable(id + " declares a requires excuse"));
			QCOMPARE(cmd->mutating, mutating.contains(id));
		}
	}

	//! The contract table classifies the group: four recorded-action
	//! true_inverse rows and two read-only rows, each with its reason.
	void contractRowsClassifyTheGroup()
	{
		const control::ReversibilityTable& table = control::ReversibilityTable::instance();
		for (const QString& id : chainIds())
		{
			const control::ReversibilityEntry* row = table.lookup(id);
			QVERIFY2(row != nullptr, qPrintable(id + " has no contract row"));
			QVERIFY(!row->reason.isEmpty());
			QVERIFY(!row->mechanism.isEmpty());
			const QString expected = id.startsWith(QLatin1String("chain.list"))
					|| id == QLatin1String("chain.get_state")
				? QStringLiteral("not_mutating") : QStringLiteral("true_inverse");
			QCOMPARE(control::reversibilityClassName(row->cls), expected);
			QCOMPARE(row->reversible, expected == QLatin1String("true_inverse"));
		}
		// The apply's inverse names the mechanism it really uses, not a promise:
		// the chain's own <fxchain> XML written back through the loader's path.
		QVERIFY(table.lookup(QStringLiteral("chain.apply"))->mechanism.contains(
			QStringLiteral("<fxchain>")));
		QVERIFY(table.lookup(QStringLiteral("chain.apply"))->mechanism.contains(
			QStringLiteral("EffectChain::loadSettings")));
		// ... and the removal's says the bytes go back, which is what control.undo
		// then does.
		QVERIFY(table.lookup(QStringLiteral("chain.remove"))->mechanism.contains(
			QStringLiteral("byte for byte")));
	}

	//! The name rule: a preset name is a bare file name, and it never escapes.
	void theNameRuleRefusesANameThatWouldEscapeTheStore()
	{
		ControlResult error;
		QString path;
		QVERIFY(!controlChainPresetPath(QStringLiteral("../escape"), &path, &error));
		QVERIFY(!error.errorMessage.isEmpty());
		QVERIFY(!controlChainPresetPath(QStringLiteral("a/b"), &path, &error));
		QVERIFY(!controlChainPresetPath(QString(), &path, &error));
		QVERIFY(!controlChainPresetPath(QStringLiteral(".hidden"), &path, &error));
		QVERIFY(controlChainPresetPath(QStringLiteral("Fine Name"), &path, &error));
		QCOMPARE(path, controlChainPresetDir() + QStringLiteral("Fine Name.zcp"));
		QVERIFY(controlChainPresetPath(QStringLiteral("Fine Name.zcp"), &path, &error));
		QCOMPARE(path, controlChainPresetDir() + QStringLiteral("Fine Name.zcp"));
	}

	//! The store is the user preset tree, OUTSIDE the project - the property that
	//! makes a preset usable in another project at all.
	void theStoreIsTheUserPresetTreeAndNotTheProject()
	{
		QVERIFY(QDir::isAbsolutePath(controlChainPresetDir()));
		QCOMPARE(controlChainPresetDir(),
			ConfigManager::inst()->userPresetsDir() + QStringLiteral("chainpresets/"));
		// The project's own directory (working/projects) is a different tree: a
		// preset is never written under it.
		QVERIFY(!controlChainPresetDir().startsWith(ConfigManager::inst()->userProjectsDir()));
	}

	//! A document keeps every device, in order, with the identity its own state
	//! document carries - and the state bytes come back unchanged.
	void aPresetKeepsEveryDeviceInOrderWithItsOwnIdentity()
	{
		const QByteArray builtin = deviceDocument(QStringLiteral("amplifier"), QString(), QString(),
			7);
		const QByteArray ladspa = deviceDocument(QStringLiteral("ladspaeffect"),
			QStringLiteral("amp"), QStringLiteral("amp_mono"), 3);
		QList<ControlChainPresetDevice> devices{deviceOf(builtin), deviceOf(ladspa)};
		QCOMPARE(devices.at(0).format, QStringLiteral("builtin"));
		QCOMPARE(devices.at(0).plugin, QStringLiteral("amplifier"));
		QCOMPARE(devices.at(1).format, QStringLiteral("ladspa"));
		QCOMPARE(devices.at(1).file, QStringLiteral("amp"));
		QCOMPARE(devices.at(1).label, QStringLiteral("amp_mono"));

		const QString path = controlChainPresetDir() + QStringLiteral("document-test.zcp");
		QDir().mkpath(controlChainPresetDir());
		ControlResult error;
		QVERIFY(controlWriteFileBytes(path,
			controlChainPresetDocument(QStringLiteral("document-test"), devices), true, &error));

		ControlChainPreset read;
		QVERIFY2(controlReadChainPreset(path, &read, &error), qPrintable(error.errorMessage));
		QCOMPARE(read.name, QStringLiteral("document-test"));
		QCOMPARE(read.devices.size(), 2);
		// Order and identity, and the state documents byte for byte.
		QCOMPARE(read.devices.at(0).plugin, QStringLiteral("amplifier"));
		QCOMPARE(read.devices.at(1).label, QStringLiteral("amp_mono"));
		QCOMPARE(read.devices.at(0).state, builtin);
		QCOMPARE(read.devices.at(1).state, ladspa);
		QVERIFY(QFile::remove(path));
	}

	//! A document that is not a device state is refused, typed, and names why.
	void aStateDocumentThatIsNotZenePluginStateIsRefused()
	{
		ControlChainPresetDevice device;
		device.state = QByteArray("<notadevice plugin=\"x\"/>");
		ControlResult error;
		QVERIFY(!controlChainPresetIdentity(&device, &error));
		QCOMPARE(error.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY(error.errorMessage.contains(QStringLiteral("zenepluginstate")));

		// An identity no build has is a typed not_found, not a silent apply.
		ControlDeviceEntry entry;
		int index = -1;
		const ControlChainPresetDevice missing = deviceOf(deviceDocument(
			QStringLiteral("ladspaeffect"), QStringLiteral("no-such-file"),
			QStringLiteral("no_such_label"), 0));
		QVERIFY(!controlChainPresetEntry(missing, &entry, &index, &error));
		QCOMPARE(error.errorKind, ControlErrorKind::NotFound);
		// ... and the refusal names the device in the FORMAT's own terms (a bare
		// "ladspaeffect" names every LADSPA device, so the label and file are named).
		QVERIFY2(error.errorMessage.contains(QStringLiteral("no_such_label (no-such-file)")),
			qPrintable(error.errorMessage));
	}

	void aPresetRefusesADamagedDeviceCount_data()
	{
		QTest::addColumn<QString>("count");
		for (const QString& count : {QStringLiteral("2"), QStringLiteral("0"),
			QStringLiteral("-1"), QStringLiteral("invalid"), QString()})
		{
			QTest::newRow(qPrintable(count.isEmpty() ? QStringLiteral("missing") : count)) << count;
		}
	}

	void aPresetRefusesADamagedDeviceCount()
	{
		QFETCH(QString, count);
		QDomDocument doc;
		QVERIFY(doc.setContent(controlChainPresetDocument(QStringLiteral("count-test"),
			{deviceOf(deviceDocument(QStringLiteral("amplifier"), {}, {}, 7))})));
		if (count.isEmpty()) { doc.documentElement().removeAttribute(QStringLiteral("devices")); }
		else { doc.documentElement().setAttribute(QStringLiteral("devices"), count); }
		const QString path = controlChainPresetDir() + QStringLiteral("count-test.zcp");
		QVERIFY(QDir().mkpath(controlChainPresetDir()));
		ControlResult error;
		QVERIFY(controlWriteFileBytes(path, doc.toByteArray(), true, &error));
		ControlChainPreset preset;
		const bool read = controlReadChainPreset(path, &preset, &error);
		QVERIFY(QFile::remove(path));
		QVERIFY(!read);
		QCOMPARE(error.errorKind, ControlErrorKind::InvalidArgs);
	}

	void aPresetRefusesAnUnsupportedVersion_data()
	{
		QTest::addColumn<QString>("version");
		for (const QString& version : {QStringLiteral("0"), QStringLiteral("2"),
			QStringLiteral("1.0"), QStringLiteral("invalid"), QString()})
		{
			QTest::newRow(qPrintable(version.isEmpty() ? QStringLiteral("missing") : version))
				<< version;
		}
	}

	//! A document whose version is not the one this build writes is refused, typed,
	//! and names the version: another format's layout is not read as the current one.
	void aPresetRefusesAnUnsupportedVersion()
	{
		QFETCH(QString, version);
		QDomDocument doc;
		QVERIFY(doc.setContent(controlChainPresetDocument(QStringLiteral("version-test"),
			{deviceOf(deviceDocument(QStringLiteral("amplifier"), {}, {}, 7))})));
		if (version.isEmpty()) { doc.documentElement().removeAttribute(QStringLiteral("version")); }
		else { doc.documentElement().setAttribute(QStringLiteral("version"), version); }
		const QString path = controlChainPresetDir() + QStringLiteral("version-test.zcp");
		QVERIFY(QDir().mkpath(controlChainPresetDir()));
		ControlResult error;
		QVERIFY(controlWriteFileBytes(path, doc.toByteArray(), true, &error));
		ControlChainPreset preset;
		const bool read = controlReadChainPreset(path, &preset, &error);
		QVERIFY(QFile::remove(path));
		QVERIFY(!read);
		QCOMPARE(error.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY2(error.errorMessage.contains(QStringLiteral("version")),
			qPrintable(error.errorMessage));
	}

	//! A versionless document that declares no devices is the shape that would
	//! clear a chain when applied, so it must be refused - and the same document
	//! with the supported version is still a valid, empty preset.
	void aVersionlessEmptyPresetCannotClearAChain()
	{
		const QString path = controlChainPresetDir() + QStringLiteral("empty-version-test.zcp");
		QVERIFY(QDir().mkpath(controlChainPresetDir()));
		ControlResult error;
		ControlChainPreset preset;

		QVERIFY(controlWriteFileBytes(path,
			QByteArrayLiteral("<zenechainpreset name=\"empty\" devices=\"0\"/>"), true, &error));
		const bool versionless = controlReadChainPreset(path, &preset, &error);
		QVERIFY(!versionless);
		QCOMPARE(error.errorKind, ControlErrorKind::InvalidArgs);

		QVERIFY(controlWriteFileBytes(path,
			QByteArrayLiteral("<zenechainpreset version=\"1\" name=\"empty\" devices=\"0\"/>"),
			true, &error));
		const bool supported = controlReadChainPreset(path, &preset, &error);
		QVERIFY(QFile::remove(path));
		QVERIFY2(supported, qPrintable(error.errorMessage));
		QCOMPARE(preset.devices.size(), 0);
	}

	void aFailedApplyKeepsTheOriginalDevicesAndHistory()
	{
		const QString target = addInstrumentTrack();
		if (target.isEmpty()) { QSKIP("this build exposes no loadable built-in instrument"); }
		QStringList ids;
		QCOMPARE(loadEffects(target, 1, &ids), 1);
		const QJsonArray before = deviceChain(target);
		const QString name = QStringLiteral("failed-apply");
		const QString path = controlChainPresetDir() + name + QStringLiteral(".zcp");
		const QByteArray valid = deviceDocument(livePlugins(target).first(), {}, {}, 7);
		QDomDocument invalid;
		QVERIFY(invalid.setContent(valid));
		invalid.documentElement().removeChild(invalid.documentElement().firstChildElement());
		ControlResult error;
		QVERIFY(QDir().mkpath(controlChainPresetDir()));
		QVERIFY(controlWriteFileBytes(path, controlChainPresetDocument(name,
			{deviceOf(valid), deviceOf(invalid.toByteArray())}), true, &error));
		const quint64 serial = Engine::projectJournal()->topStepSerial();
		const ControlResult applied = run(QStringLiteral("chain.apply"),
			{{QStringLiteral("target"), target}, {QStringLiteral("name"), name}});
		QVERIFY(QFile::remove(path));
		QVERIFY(!applied.ok);
		QCOMPARE(applied.errorKind, ControlErrorKind::InvalidArgs);
		const bool chainUnchanged = deviceChain(target) == before;
		const bool historyUnchanged = Engine::projectJournal()->topStepSerial() == serial
			&& !applied.result.contains(QStringLiteral("__transaction"));
		QVERIFY2(chainUnchanged && historyUnchanged,
			qPrintable(QStringLiteral("failed apply left chain unchanged=%1 and history unchanged=%2")
				.arg(chainUnchanged).arg(historyUnchanged)));
	}


	void anUnreadablePresetCannotBeOverwritten_data()
	{
		QTest::addColumn<bool>("chain");
		QTest::newRow("chain") << true;
		QTest::newRow("export") << false;
	}

	void anUnreadablePresetCannotBeOverwritten()
	{
		QFETCH(bool, chain);
		const QString name = QStringLiteral("unreadable-preset");
		QJsonObject args{{QStringLiteral("name"), name}, {QStringLiteral("overwrite"), true}};
		if (chain)
		{
			const QString target = addInstrumentTrack();
			if (target.isEmpty()) { QSKIP("this build exposes no loadable built-in instrument"); }
			QStringList ids;
			QCOMPARE(loadEffects(target, 1, &ids), 1);
			args.insert(QStringLiteral("target"), target);
		}
		else
		{
			args.insert(QStringLiteral("sample_rate"), 48000);
			args.insert(QStringLiteral("bit_depth"), QStringLiteral("24"));
			args.insert(QStringLiteral("stereo_mode"), QStringLiteral("stereo"));
		}
		const QString command = chain ? QStringLiteral("chain.save") : QStringLiteral("export.preset_add");
		const ControlResult created = run(command, args);
		QVERIFY2(created.ok, qPrintable(created.errorMessage));
		const QString path = created.result.value(QStringLiteral("path")).toString();
		const QByteArray bytes = readBytes(path);
		QVERIFY(!bytes.isEmpty());
		const QFile::Permissions permissions = QFile::permissions(path);
		QVERIFY(QFile::setPermissions(path, QFile::WriteOwner));
		QFile probe(path);
		if (probe.open(QIODevice::ReadOnly))
		{
			probe.close();
			QVERIFY(QFile::setPermissions(path, permissions));
			QSKIP("this runner can read write-only files; unreadable-file failure is unobservable");
		}
		const quint64 serial = Engine::projectJournal()->topStepSerial();
		const ControlResult overwritten = run(command, args);
		QVERIFY(QFile::setPermissions(path, permissions));
		const bool refused = !overwritten.ok && overwritten.errorKind == ControlErrorKind::Refused;
		const bool fileUnchanged = readBytes(path) == bytes;
		const bool historyUnchanged = Engine::projectJournal()->topStepSerial() == serial;
		QVERIFY2(refused && fileUnchanged && historyUnchanged,
			qPrintable(QStringLiteral("overwrite refused=%1, file unchanged=%2, history unchanged=%3")
				.arg(refused).arg(fileUnchanged).arg(historyUnchanged)));
		QVERIFY(QFile::remove(path));
	}


	/*! THE MEASURED EFFECT. A chain captured from one track, applied to a second,
	 *  must give that second track the same ordered device list and the same
	 *  parameter values - read back through dsp.get_state, not asserted from the
	 *  command's own answer.
	 */
	void aCapturedChainAppliesToASecondTrackWithTheSameDevicesAndValues()
	{
		const QString source = addInstrumentTrack();
		const QString target = addInstrumentTrack();
		// No loadable instrument means there is no chain to capture, and that is a
		// platform fact, not a defect: a Windows test host cannot load a plugin MODULE
		// (its import descriptor names zene.exe), so plugin.list is empty there. The
		// sibling ReversibilityUndoTest skips on this same measurement.
		if (source.isEmpty() || target.isEmpty())
		{
			QSKIP("this build exposes no loadable built-in instrument");
		}
		QStringList ids;
		QCOMPARE(loadEffects(source, 2, &ids), 2);
		QCOMPARE(deviceCount(target), 0);

		// A parameter away from its default, so "the same values" means something -
		// and it must be a NUMBER: a boolean's accepted domain is the two values the
		// engine acts on, so plugin.param_set REFUSES a fractional value on one
		// (BUG-CTL-5, booleanRefusal()). "Index 0" blindly picks the amplifier's
		// boolean "Effect enabled" and asserts a value the honest contract refuses.
		QString parameterised;
		int parameterIndex = -1;
		for (const QString& fx : ids)
		{
			parameterIndex = firstParameterIndexOfType(source, fx, QStringLiteral("number"));
			if (parameterIndex >= 0) { parameterised = fx; break; }
		}
		QVERIFY2(parameterIndex >= 0, "no loaded effect exposes a number parameter");
		const QJsonObject parameter = deviceParameters(source, parameterised)
			.at(parameterIndex).toObject();
		const double wanted = (parameter.value(QStringLiteral("min")).toDouble()
			+ parameter.value(QStringLiteral("max")).toDouble()) / 3.0;
		QVERIFY(run(QStringLiteral("plugin.param_set"),
			QJsonObject{{QStringLiteral("target"), source},
				{QStringLiteral("plugin"), parameterised},
				{QStringLiteral("index"), parameterIndex}, {QStringLiteral("value"), wanted}}).ok);

		// STRENGTHENING (BUG-CTL-5): the SAME command on a BOOLEAN parameter refuses
		// that fractional value, typed - the honest contract that is why the parameter
		// above had to be a number. Asserted on every boolean this build loads.
		bool sawBoolean = false;
		for (const QString& fx : ids)
		{
			const int index = firstParameterIndexOfType(source, fx, QStringLiteral("boolean"));
			if (index < 0) { continue; }
			const ControlResult onBoolean = run(QStringLiteral("plugin.param_set"),
				QJsonObject{{QStringLiteral("target"), source}, {QStringLiteral("plugin"), fx},
					{QStringLiteral("index"), index}, {QStringLiteral("value"), 0.333}});
			QVERIFY2(!onBoolean.ok && onBoolean.errorKind == ControlErrorKind::InvalidArgs,
				qPrintable(onBoolean.errorMessage));
			sawBoolean = true;
		}
		if (!sawBoolean)
		{
			qWarning("no loaded effect exposes a boolean parameter: the fractional-on-boolean "
				"refusal of BUG-CTL-5 is UNEXERCISED here");
		}
		// The device's POSITION on the source. chain.apply creates NEW devices on
		// the target, so the id to read the value back with is the target's own,
		// asked for at the same position (line 419 asserts the same devices in
		// the same order) - never "fx-<position>" (SPEC-stable-ids.md R1).
		const int parameterisedIndex = ids.indexOf(parameterised);

		const QStringList sourcePlugins = livePlugins(source);
		const QString sourceValues = liveValues(source);
		QCOMPARE(sourcePlugins.size(), 2);

		const ControlResult saved = run(QStringLiteral("chain.save"),
			QJsonObject{{QStringLiteral("target"), source}, {QStringLiteral("name"), kPreset},
				{QStringLiteral("overwrite"), true}});
		QVERIFY2(saved.ok, qPrintable(saved.errorMessage));
		QCOMPARE(saved.result.value(QStringLiteral("device_count")).toInt(), 2);
		QVERIFY(saved.result.value(QStringLiteral("bytes")).toInt() > 0);
		QCOMPARE(presetPlugins(kPreset), sourcePlugins);
		QCOMPARE(storeNames().contains(kPreset), true);

		const ControlResult applied = run(QStringLiteral("chain.apply"),
			QJsonObject{{QStringLiteral("name"), kPreset}, {QStringLiteral("target"), target}});
		QVERIFY2(applied.ok, qPrintable(applied.errorMessage));
		QCOMPARE(applied.result.value(QStringLiteral("replaced")).toInt(), 0);

		// THE REAL EFFECT: the same devices in the same ORDER, and the same
		// values, read off the target itself.
		QCOMPARE(livePlugins(target), sourcePlugins);
		QCOMPARE(liveValues(target), sourceValues);
		// A device parameter is a float, so the value that comes back is the float
		// the engine stored: compare within float precision, not bit for bit.
		const QString targetParameterised = deviceIdAt(target, parameterisedIndex);
		QVERIFY2(!targetParameterised.isEmpty(),
			"the target's chain has no device at the parameterised position");
		QVERIFY(qAbs(deviceParameterValue(target, targetParameterised, parameterIndex)
			- wanted) < 1e-6);

		// The A16 record classes it as the table says, and the undo really
		// reverses it: the target is empty again.
		QCOMPARE(stateOf(QStringLiteral("chain.apply")).value(QStringLiteral("class")).toString(),
			QStringLiteral("true_inverse"));
		REV_UNDO_OR_FAIL();
		QCOMPARE(deviceCount(target), 0);
	}

	//! BUG 10 (cluster 3823): an overwrite advertised `chain.save` with only a name -
	//! a command that requires `target` and that would re-capture the chain rather
	//! than restore the replaced bytes. The advertised inverse must be a command a
	//! client can replay as given, and replaying it must put the old revision back.
	void anOverwriteAdvertisesAReplayableInverseThatRestoresThePreviousBytes()
	{
		const QString source = addInstrumentTrack();
		QStringList ids;
		QVERIFY2(!source.isEmpty(), "could not create an instrument track");
		QVERIFY2(loadEffects(source, 1, &ids) == 1, "could not load an effect");
		QVERIFY2(savePreset(source, kPreset).ok, "the first capture failed");
		const QString path = controlChainPresetDir() + kPreset + QStringLiteral(".zcp");
		const QByteArray previous = readBytes(path);
		QVERIFY(!previous.isEmpty());

		QCOMPARE(loadEffects(source, 1, &ids), 1);  // a different chain, so different bytes
		const ControlResult overwritten = savePreset(source, kPreset);
		QVERIFY2(overwritten.ok, qPrintable(overwritten.errorMessage));
		QVERIFY(overwritten.result.value(QStringLiteral("replaced")).toBool());
		QVERIFY2(readBytes(path) != previous, "the overwrite did not change the file");

		const QJsonObject inverse = stateOf(QStringLiteral("chain.save"))
			.value(QStringLiteral("inverse")).toObject();
		const QString op = inverse.value(QStringLiteral("op")).toString();
		const ControlCommand* command = ControlRegistry::instance()->command(op);
		QVERIFY2(command != nullptr, qPrintable(QStringLiteral("the advertised inverse names "
			"no registered command: '%1'").arg(op)));
		const QJsonObject inverseArgs = inverse.value(QStringLiteral("args")).toObject();
		for (const QJsonValue& required : command->argsSchema.value(QStringLiteral("required")).toArray())
		{
			QVERIFY2(inverseArgs.contains(required.toString()),
				qPrintable(QStringLiteral("the advertised inverse %1 is missing the required "
					"argument '%2'").arg(op, required.toString())));
		}
		QVERIFY2(op == QStringLiteral("control.undo"), qPrintable(QStringLiteral(
			"the inverse is '%1', not the recorded undo step that restores the bytes").arg(op)));

		const ControlResult replayed = run(op, inverseArgs);
		QVERIFY2(replayed.ok, qPrintable(replayed.errorMessage));
		QVERIFY2(readBytes(path) == previous, "replaying the inverse did not restore the replaced bytes");
		run(QStringLiteral("chain.remove"), QJsonObject{{QStringLiteral("name"), kPreset}});
	}

	//! Rename and remove are reversible too, and the store is left as it was.
	void theStoreEditsAreReversible()
	{
		const QString source = addInstrumentTrack();
		// Neither guard is an excuse: both measure the catalogue (plugin.list with
		// loadable_only), the same measurement ReversibilityUndoTest skips on, and the
		// assertions below still run on any build that advertises the devices. A Windows
		// test host cannot load a plugin MODULE (its import descriptor names zene.exe),
		// so both lists are empty there.
		if (source.isEmpty())
		{
			QSKIP("this build exposes no loadable built-in instrument");
		}
		if (firstLoadableEffect().isEmpty())
		{
			QSKIP("this build exposes no loadable built-in effect");
		}
		QStringList ids;
		QVERIFY2(loadEffects(source, 1, &ids) == 1, "this build has no loadable effect");
		QVERIFY2(savePreset(source, kPreset).ok, "the preset could not be captured");
		// A capture of an EMPTY chain is refused: there is nothing to store.
		const ControlResult empty = run(QStringLiteral("chain.save"),
			QJsonObject{{QStringLiteral("target"), addInstrumentTrack()},
				{QStringLiteral("name"), kRenamed}, {QStringLiteral("overwrite"), true}});
		QVERIFY(!empty.ok);
		QCOMPARE(empty.errorKind, ControlErrorKind::InvalidArgs);

		QVERIFY(savePreset(source, kRenamed).ok);
		const QStringList before = storeNames();
		QVERIFY(!run(QStringLiteral("chain.rename"),
			QJsonObject{{QStringLiteral("name"), kPreset}, {QStringLiteral("to"), kRenamed}}).ok);
		QCOMPARE(storeNames(), before);

		QVERIFY(run(QStringLiteral("chain.rename"),
			QJsonObject{{QStringLiteral("name"), kPreset},
				{QStringLiteral("to"), QStringLiteral("ControlChainPresetTest Renamed2")}}).ok);
		QVERIFY(storeNames().contains(QStringLiteral("ControlChainPresetTest Renamed2")));
		REV_UNDO_OR_FAIL();
		QVERIFY(storeNames().contains(kPreset));

		QVERIFY(run(QStringLiteral("chain.remove"),
			QJsonObject{{QStringLiteral("name"), kPreset}}).ok);
		QVERIFY(!storeNames().contains(kPreset));
		REV_UNDO_OR_FAIL();
		QVERIFY(storeNames().contains(kPreset));
		run(QStringLiteral("chain.remove"), QJsonObject{{QStringLiteral("name"), kPreset}});
	}

	//! Renaming a preset to its current name changes nothing and records no undo step.
	void renamingToTheCurrentNameRecordsNoUndoStep()
	{
		const QString renamed = QStringLiteral("ControlChainPresetTest RenamedNoOp");
		// A VALID preset file, written by hand: chain.rename only reads the preset
		// and moves its file, it never loads a device, so this check must not depend
		// on which instruments or effects a build happens to ship.
		QVERIFY(writePresetFile(kPreset));
		// One command, one step: the seam that keeps the two renames below from
		// being coalesced into a single undo step.
		QVERIFY(run(QStringLiteral("control.set_undo_coalescing"),
			QJsonObject{{QStringLiteral("window_ms"), 0}}).ok);

		// A REAL rename: the file moves and an undo step is recorded.
		QVERIFY(run(QStringLiteral("chain.rename"),
			QJsonObject{{QStringLiteral("name"), kPreset},
				{QStringLiteral("to"), renamed}}).ok);
		QVERIFY(storeNames().contains(renamed));
		QVERIFY(!storeNames().contains(kPreset));

		// The SAME name again: the store does not change - and no undo step is
		// recorded, so the single undo below still belongs to the real rename.
		const ControlResult same = run(QStringLiteral("chain.rename"),
			QJsonObject{{QStringLiteral("name"), renamed}, {QStringLiteral("to"), renamed}});
		QVERIFY2(same.ok, qPrintable(same.errorMessage));
		QVERIFY(storeNames().contains(renamed));
		QVERIFY(!storeNames().contains(kPreset));

		const ControlResult undone = run(QStringLiteral("control.undo"));
		QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
		QVERIFY2(undone.result.value(QStringLiteral("undone")).toBool(),
			qPrintable(QStringLiteral("nothing was undone")));
		QVERIFY(storeNames().contains(kPreset));
		QVERIFY(!storeNames().contains(renamed));

		run(QStringLiteral("chain.remove"), QJsonObject{{QStringLiteral("name"), kPreset}});
		run(QStringLiteral("chain.remove"), QJsonObject{{QStringLiteral("name"), renamed}});
		run(QStringLiteral("control.set_undo_coalescing"),
			QJsonObject{{QStringLiteral("window_ms"), control::UndoCoalesceWindowMs}});
	}

	//! BUG 11 (cluster new-p8-92): as with cluster 3823's chain.save, an
	//! OVERWRITE of export.preset_add advertised only export.preset_remove as
	//! its inverse. Replaying that deletes the preset instead of restoring the
	//! replaced revision, even though the recorded undo step itself captures the
	//! previous bytes. The advertised inverse must be replayable as given and
	//! must put the old revision back byte for byte.
	void anExportPresetOverwriteAdvertisesAReplayableInverseThatRestoresThePreviousBytes()
	{
		const QString name = QStringLiteral("ControlChainPresetTest ExportUndo");
		const QString path = controlExportPresetDir() + name + controlExportPresetSuffix();
		QVERIFY(QDir().mkpath(controlExportPresetDir()));
		QFile::remove(path);
		const auto add = [this, &name](int rate) {
			return run(QStringLiteral("export.preset_add"),
				QJsonObject{{QStringLiteral("name"), name},
					{QStringLiteral("sample_rate"), rate},
					{QStringLiteral("bit_depth"), QStringLiteral("16")},
					{QStringLiteral("stereo_mode"), QStringLiteral("stereo")},
					{QStringLiteral("overwrite"), true}});
		};
		const ControlResult first = add(48000);
		QVERIFY2(first.ok, qPrintable(first.errorMessage));
		const QByteArray previous = readBytes(path);
		QVERIFY2(!previous.isEmpty(), "the first preset document was not written");

		const ControlResult overwritten = add(44100);
		QVERIFY2(overwritten.ok, qPrintable(overwritten.errorMessage));
		QVERIFY(overwritten.result.value(QStringLiteral("replaced")).toBool());
		QVERIFY2(readBytes(path) != previous, "the overwrite did not change the file");

		const QJsonObject inverse = stateOf(QStringLiteral("export.preset_add"))
			.value(QStringLiteral("inverse")).toObject();
		const QString op = inverse.value(QStringLiteral("op")).toString();
		const ControlCommand* command = ControlRegistry::instance()->command(op);
		QVERIFY2(command != nullptr, qPrintable(QStringLiteral("the advertised inverse names "
			"no registered command: '%1'").arg(op)));
		const QJsonObject inverseArgs = inverse.value(QStringLiteral("args")).toObject();
		for (const QJsonValue& required : command->argsSchema.value(QStringLiteral("required")).toArray())
		{
			QVERIFY2(inverseArgs.contains(required.toString()),
				qPrintable(QStringLiteral("the advertised inverse %1 is missing the required "
					"argument '%2'").arg(op, required.toString())));
		}
		QVERIFY2(op == QStringLiteral("control.undo"), qPrintable(QStringLiteral(
			"the inverse is '%1', not the recorded undo step that restores the bytes").arg(op)));

		const ControlResult replayed = run(op, inverseArgs);
		QVERIFY2(replayed.ok, qPrintable(replayed.errorMessage));
		QVERIFY2(readBytes(path) == previous, "replaying the inverse did not restore the replaced bytes");
		run(QStringLiteral("export.preset_remove"), QJsonObject{{QStringLiteral("name"), name}});
		QFile::remove(path);
	}

	//! A file snapshot must reproduce the replaced bytes exactly, even when they are not UTF-8
	//! (new-p8-74): `previous_content` is text and lossy, `previous_content_base64` is exact.
	void fileSnapshotPreservesNonUtf8Bytes()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString path = dir.filePath(QStringLiteral("binary.bin"));
		QByteArray original;
		original.append(char(0xff)).append(char(0xfe)).append("AB").append(char(0x80)).append('\0');
		QFile out(path);
		QVERIFY(out.open(QIODevice::WriteOnly));
		QCOMPARE(out.write(original), qint64(original.size()));
		out.close();

		const QJsonObject snapshot = controlFileSnapshot(path);
		QVERIFY(snapshot.contains(QStringLiteral("previous_content_base64")));
		const QByteArray restored = QByteArray::fromBase64(
			snapshot.value(QStringLiteral("previous_content_base64")).toString().toLatin1());
		QCOMPARE(restored, original);
		QCOMPARE(snapshot.value(QStringLiteral("previous_truncated")).toBool(), false);
	}

	//! BUG cluster 2726: a detailed chain preset result promises the file size
	//! AND hash (ControlChainPresetSupport.h), but only the size was reported,
	//! so a caller could not verify the preset file's integrity from
	//! chain.get_state or a named chain.list. The unnamed listing stays cheap.
	void aDetailedChainPresetListingCarriesTheFileHash()
	{
		const QString name = QStringLiteral("ControlChainPresetTest DetailedHash");
		QVERIFY(writePresetFile(name));
		const QString path = controlChainPresetDir() + name + QStringLiteral(".zcp");
		QFile file(path);
		QVERIFY(file.open(QIODevice::ReadOnly));
		const QByteArray bytes = file.readAll();
		file.close();
		QVERIFY(!bytes.isEmpty());
		const QString expectedHash = controlSha256OfBytes(bytes);

		const ControlResult state = run(QStringLiteral("chain.get_state"),
			QJsonObject{{QStringLiteral("name"), name}});
		QVERIFY2(state.ok, qPrintable(state.errorMessage));
		QCOMPARE(state.result.value(QStringLiteral("bytes")).toInt(), int(bytes.size()));
		const QString hash = state.result.value(QStringLiteral("sha256")).toString();
		QVERIFY2(hash == expectedHash,
			qPrintable(QStringLiteral("chain.get_state sha256 was \"%1\", expected \"%2\"")
				.arg(hash, expectedHash)));

		const QJsonArray presets = run(QStringLiteral("chain.list"),
			QJsonObject{{QStringLiteral("name"), name}})
			.result.value(QStringLiteral("presets")).toArray();
		QCOMPARE(presets.size(), 1);
		const QJsonObject detailed = presets.first().toObject();
		QCOMPARE(detailed.value(QStringLiteral("bytes")).toInt(), int(bytes.size()));
		QCOMPARE(detailed.value(QStringLiteral("sha256")).toString(), expectedHash);

		// The unnamed listing passes detailed=false and must stay hash-free.
		bool found = false;
		for (const QJsonValue& value : run(QStringLiteral("chain.list"))
			.result.value(QStringLiteral("presets")).toArray())
		{
			const QJsonObject entry = value.toObject();
			if (entry.value(QStringLiteral("name")).toString() == name)
			{
				found = true;
				QVERIFY(!entry.contains(QStringLiteral("sha256")));
				QVERIFY(!entry.contains(QStringLiteral("bytes")));
			}
		}
		QVERIFY(found);

		// A detailed result whose file cannot be opened omits the hash rather
		// than reporting an empty one, as the export-preset sibling does.
		ControlChainPreset missing;
		missing.name = name;
		missing.path = controlChainPresetDir() + QStringLiteral("no-such-preset.zcp");
		QVERIFY(!controlChainPresetJson(missing, true)
			.contains(QStringLiteral("sha256")));

		QVERIFY(QFile::remove(path));
	}

private:
	QTemporaryDir m_world;
};

QTEST_GUILESS_MAIN(ControlChainPresetTest)

#include "ControlChainPresetTest.moc"
