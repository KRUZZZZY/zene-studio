/*
 * SettingsNoEngineTest.cpp - the config-only audio/midi commands on an instance with no engine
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

/*! audio.device_list, audio.device_set and midi.device_list are CONFIGURATION commands (cluster
 *  new-p9-78): each handler guards the missing engine itself - audioDevicesJson() asks
 *  Engine::audioEngine() for nullptr before it reads a running device, and the midi handler touches the
 *  client only when there is one - and their descriptions say so ("Requires no audio device"; "with no
 *  MIDI backend open the client is the dummy one ... reported as such rather than as an error"). The
 *  settings commands beside them declare requiresEngine = false for exactly that reason
 *  (src/core/ControlCommandsSettings.cpp, settings.get). These three kept the true default
 *  (include/ControlRegistry.h), so ControlRegistry::dispatch() answered a typed Busy
 *  (src/core/ControlRegistry.cpp:261) BEFORE the handler ran - for the one class of command that exists
 *  to be answered before the engine is up: which backend the next start will use and what this build
 *  can open.
 *
 *  This executable never calls Engine::init(), so Engine::audioEngine(), Engine::getSong() and
 *  Engine::mixer() are null and isEngineReady() stays false after setReady(true) - the pre-engine state
 *  the finding describes. Every call below must therefore reach its handler and answer with the real
 *  result, and the engine-bound sibling (mixer.get_state) must still be refused, so the fix is per
 *  command and not a hole in the gate.
 *
 *  ConfigManager is pointed at a file of this test's own, because audio.device_set writes the config
 *  file and a development build would otherwise rewrite <build>/.zenestudio.xml (the isolation
 *  ControlMidiReconnectSharedTest.cpp's initTestCase documents). No wall clock, no sleeps: the state
 *  each case needs is set through the same commands and read back through the other one.
 *
 *  Cluster 2940 adds the settings-preset mutators to the same premise: settings.import,
 *  settings.preset_apply, settings.preset_save and settings.preset_remove are also registered with
 *  requiresEngine = false (src/core/ControlCommandsSettingsPresets.cpp), and each promises "One undo
 *  step" - an action checkpoint on Engine::projectJournal() (src/core/ControlReversibility.cpp).
 *  With no journal that step is silently dropped, so each must instead refuse typed (Busy) BEFORE
 *  writing anything. A call that would write nothing (an import of only unknown keys) and the
 *  validation failures ahead of the write keep their old answers. */

#include <QtTest>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "Engine.h"

using namespace lmms;

namespace
{

//! The dummy backends are always compiled in (AudioDummy::name() / MidiDummy::name()); the values are
//! spelled here so the test states the config it starts from instead of inheriting one.
const QString DummyAudio = QStringLiteral("Dummy (no sound output)");
const QString DummyMidi = QStringLiteral("Dummy (no MIDI output)");

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

QString configuredAudioDev()
{
	return ConfigManager::inst()->value(QStringLiteral("audioengine"), QStringLiteral("audiodev"));
}

QString configuredMidiDev()
{
	return ConfigManager::inst()->value(QStringLiteral("audioengine"), QStringLiteral("mididev"));
}

QString configuredValue(const QString& cls, const QString& attribute)
{
	return ConfigManager::inst()->value(cls, attribute);
}

void setConfiguredValue(const QString& cls, const QString& attribute, const QString& value)
{
	ConfigManager::inst()->setValue(cls, attribute, value);
}

//! A catalogue setting (in the presets file's catalogue) and its value now.
QString noteLabels()
{
	return configuredValue(QStringLiteral("ui"), QStringLiteral("printnotelabels"));
}

void setNoteLabels(const QString& value)
{
	setConfiguredValue(QStringLiteral("ui"), QStringLiteral("printnotelabels"), value);
}

//! Seed the presets key exactly as a preset_save that already ran would have left it.
void seedPresets(const QJsonObject& presets)
{
	setConfiguredValue(QStringLiteral("ui"), QStringLiteral("settings.presets"),
		QString::fromUtf8(QJsonDocument(presets).toJson(QJsonDocument::Compact)));
}

int presetCount()
{
	return run(QStringLiteral("settings.preset_list")).result.value(QStringLiteral("presets")).toArray().size();
}

void clearPresets()
{
	ConfigManager::inst()->deleteValue(QStringLiteral("ui"), QStringLiteral("settings.presets"));
}

//! Write a settings backup in settings.export's format to @a path.
bool writeBackup(const QString& path, const QJsonObject& settings)
{
	const QJsonObject doc{{QStringLiteral("format"), QStringLiteral("zene-settings")},
		{QStringLiteral("settings"), settings}};
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly)) { return false; }
	file.write(QJsonDocument(doc).toJson());
	file.close();
	return true;
}

//! The refusal every preset mutator owes when no undo journal can record its step.
void verifyNoJournalRefusal(const ControlResult& refused, const QString& id)
{
	QVERIFY2(!refused.ok, qPrintable(QStringLiteral("%1 wrote config with no undo journal to record it").arg(id)));
	QCOMPARE(refused.errorKind, ControlErrorKind::Busy);
	QVERIFY2(refused.errorMessage.contains(QStringLiteral("undo journal")),
		qPrintable(QStringLiteral("the refusal does not say why no step was recorded: %1").arg(refused.errorMessage)));
}

//! The backend names audio.device_list offers this build, in the list's own order.
QStringList deviceNames(const QJsonObject& list)
{
	QStringList names;
	for (const QJsonValue& value : list.value(QStringLiteral("devices")).toArray())
	{
		const QString name = value.toObject().value(QStringLiteral("name")).toString();
		if (!name.isEmpty()) { names.append(name); }
	}
	return names;
}

} // namespace

class SettingsNoEngineTest : public QObject
{
	Q_OBJECT

	QTemporaryDir m_config;

private slots:
	void initTestCase()
	{
		// The premise, asserted: no engine at all, so the registry's engine gate is closed.
		QVERIFY2(Engine::audioEngine() == nullptr,
			"premise: this executable never calls Engine::init(), so there is no audio engine");
		QVERIFY2(Engine::getSong() == nullptr && Engine::mixer() == nullptr,
			"premise: no engine means no song and no mixer");
		ControlRegistry::setReady(true);
		QVERIFY2(!ControlRegistry::isEngineReady(),
			"premise: readiness needs a song and a mixer, and this instance has neither");

		QVERIFY(m_config.isValid());
		ConfigManager* config = ConfigManager::inst();
		config->loadConfigFile(m_config.filePath(QStringLiteral("zene-test-config.xml")));
		// The starting state, set and then asserted rather than assumed: the device list reports the
		// config file's own choice, which is all a pre-engine caller can be told.
		config->setValue(QStringLiteral("audioengine"), QStringLiteral("audiodev"), DummyAudio);
		config->setValue(QStringLiteral("audioengine"), QStringLiteral("mididev"), DummyMidi);
		QCOMPARE(configuredAudioDev(), DummyAudio);
		QCOMPARE(configuredMidiDev(), DummyMidi);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
	}

	//! The device table is a build fact plus the config file, so it answers with no engine running - and
	//! it says that nothing is running instead of inventing a device.
	void audioDeviceListAnswersWithoutAnEngine()
	{
		const ControlResult listed = run(QStringLiteral("audio.device_list"));
		QVERIFY2(listed.ok, qPrintable(QStringLiteral("audio.device_list refused with no engine: %1")
			.arg(listed.errorMessage)));

		const QJsonObject result = listed.result;
		const QStringList names = deviceNames(result);
		QVERIFY2(!names.isEmpty(), "audio.device_list named no backend at all");
		QVERIFY2(names.contains(DummyAudio), "the dummy backend this build always has is missing from the list");
		QCOMPARE(result.value(QStringLiteral("count")).toInt(), static_cast<int>(names.size()));

		// The configured backend is the answer the pre-engine caller came for.
		QCOMPARE(result.value(QStringLiteral("configured")).toString(), DummyAudio);
		// Nothing is running: no engine exists to name one.
		QVERIFY2(result.value(QStringLiteral("current")).toString().isEmpty(),
			"a running backend was named while there is no engine");
		// The engine-only fields are absent rather than made up.
		QVERIFY2(!result.contains(QStringLiteral("start_failed")), "start_failed was reported with no engine");
		QVERIFY2(!result.contains(QStringLiteral("requested")), "requested was reported with no engine");
		QVERIFY2(!result.contains(QStringLiteral("failure_reason")), "failure_reason was reported with no engine");
		QVERIFY2(!result.contains(QStringLiteral("fallback")), "fallback was reported with no engine");
	}

	//! Same contract for MIDI: the configured client and empty port lists, not an error.
	void midiDeviceListAnswersWithoutAnEngine()
	{
		const ControlResult listed = run(QStringLiteral("midi.device_list"));
		QVERIFY2(listed.ok, qPrintable(QStringLiteral("midi.device_list refused with no engine: %1")
			.arg(listed.errorMessage)));

		const QJsonObject result = listed.result;
		QCOMPARE(result.value(QStringLiteral("configured")).toString(), DummyMidi);
		QVERIFY2(result.value(QStringLiteral("client")).toString().isEmpty(),
			"a MIDI client was named while there is no engine");
		QCOMPARE(result.value(QStringLiteral("readable")).toArray().size(), 0);
		QCOMPARE(result.value(QStringLiteral("writable")).toArray().size(), 0);
		QCOMPARE(result.value(QStringLiteral("count")).toInt(), 0);
	}

	//! Selecting the next start's backend is a config write: it works before the engine exists, and it
	//! changes only what the next start reads.
	void deviceSetChoosesTheNextStartBackendWithoutAnEngine()
	{
		const QStringList names = deviceNames(run(QStringLiteral("audio.device_list")).result);
		QVERIFY2(!names.isEmpty(), "audio.device_list named no backend to choose");
		// Reconfiguration: away from the configured one when the build offers a second backend.
		const QString chosen = names.size() > 1 ? names.last() : names.first();

		const ControlResult set = run(QStringLiteral("audio.device_set"),
			{{QStringLiteral("device"), chosen}});
		QVERIFY2(set.ok, qPrintable(QStringLiteral("audio.device_set refused with no engine: %1")
			.arg(set.errorMessage)));
		QCOMPARE(set.result.value(QStringLiteral("device")).toString(), chosen);
		QCOMPARE(set.result.value(QStringLiteral("previous")).toString(), DummyAudio);
		QCOMPARE(set.result.value(QStringLiteral("applied")).toString(), QStringLiteral("next_start"));
		QVERIFY2(set.result.value(QStringLiteral("restart_required")).toBool(),
			"audio.device_set did not ask for a restart");
		QVERIFY2(!set.result.value(QStringLiteral("live_switch")).toBool(),
			"audio.device_set claimed a live switch it does not do");

		// What was chosen is in the config file and in the table's own answer.
		QCOMPARE(configuredAudioDev(), chosen);
		QCOMPARE(run(QStringLiteral("audio.device_list")).result.value(QStringLiteral("configured")).toString(),
			chosen);
	}

	//! The failure path reaches the handler too: a name this build does not know is a typed NotFound
	//! (not the registry's Busy), and it leaves the config alone.
	void deviceSetRefusesAnUnknownBackendWithoutAnEngine()
	{
		const QString before = configuredAudioDev();
		const QString bogus = QStringLiteral("Not A Backend In This Build");
		const ControlResult refused = run(QStringLiteral("audio.device_set"),
			{{QStringLiteral("device"), bogus}});
		QVERIFY2(!refused.ok, "audio.device_set accepted a backend this build does not have");
		QCOMPARE(refused.errorKind, ControlErrorKind::NotFound);
		QVERIFY2(refused.errorMessage.contains(bogus),
			qPrintable(QStringLiteral("the refusal does not name the backend: %1").arg(refused.errorMessage)));
		QVERIFY2(refused.errorMessage.contains(QStringLiteral("audio.device_list")),
			qPrintable(QStringLiteral("the refusal does not name the command that lists them: %1")
				.arg(refused.errorMessage)));
		QCOMPARE(configuredAudioDev(), before);
	}

	//! Cluster 2940: preset_save promises one undo step, so with no journal it must change nothing -
	//! no preset stored, the file answered Busy naming the journal. Its argument validation is still
	//! the validation's answer, ahead of any journal question.
	void presetSaveWithoutAJournalChangesNothing()
	{
		QVERIFY2(Engine::projectJournal() == nullptr,
			"premise: no engine means no undo journal for preset_save to record a step on");
		clearPresets();
		setNoteLabels(QStringLiteral("1"));
		QCOMPARE(run(QStringLiteral("settings.preset_save")).errorKind, ControlErrorKind::InvalidArgs);
		const ControlResult saved = run(QStringLiteral("settings.preset_save"),
			{{QStringLiteral("name"), QStringLiteral("studio")}});
		verifyNoJournalRefusal(saved, QStringLiteral("settings.preset_save"));
		QCOMPARE(presetCount(), 0);
		QVERIFY2(configuredValue(QStringLiteral("ui"), QStringLiteral("settings.presets")).isEmpty(),
			"settings.preset_save stored a preset with no undo step recorded");
	}

	//! Cluster 2940, the other two storePresets/applyValues paths: a seeded preset can neither be
	//! applied (its settings would change) nor removed (the preset would be gone), and an unknown
	//! preset is still NotFound rather than the journal refusal.
	void presetApplyAndRemoveWithoutAJournalChangeNothing()
	{
		seedPresets({{QStringLiteral("studio"),
			QJsonObject{{QStringLiteral("ui/printnotelabels"), QStringLiteral("0")}}}});
		setNoteLabels(QStringLiteral("1"));
		QCOMPARE(run(QStringLiteral("settings.preset_apply"),
			{{QStringLiteral("name"), QStringLiteral("missing")}}).errorKind, ControlErrorKind::NotFound);
		verifyNoJournalRefusal(run(QStringLiteral("settings.preset_apply"),
			{{QStringLiteral("name"), QStringLiteral("studio")}}), QStringLiteral("settings.preset_apply"));
		QCOMPARE(noteLabels(), QStringLiteral("1"));
		verifyNoJournalRefusal(run(QStringLiteral("settings.preset_remove"),
			{{QStringLiteral("name"), QStringLiteral("studio")}}), QStringLiteral("settings.preset_remove"));
		QCOMPARE(presetCount(), 1);
	}

	//! Cluster 2940: settings.import takes applyValues too, so a backup that would change a setting
	//! is refused whole and the setting keeps its value. A file that is not a backup at all is still
	//! InvalidArgs ahead of the journal question.
	void settingsImportWithoutAJournalChangesNothing()
	{
		setNoteLabels(QStringLiteral("1"));
		QCOMPARE(run(QStringLiteral("settings.import"),
			{{QStringLiteral("file"), m_config.filePath(QStringLiteral("none.json"))}}).errorKind,
			ControlErrorKind::InvalidArgs);
		const QString backup = m_config.filePath(QStringLiteral("cluster2940-backup.json"));
		QVERIFY(writeBackup(backup, {{QStringLiteral("ui/printnotelabels"), QStringLiteral("0")}}));
		verifyNoJournalRefusal(run(QStringLiteral("settings.import"),
			{{QStringLiteral("file"), backup}}), QStringLiteral("settings.import"));
		QCOMPARE(noteLabels(), QStringLiteral("1"));
	}

	//! The no-op path owes no step and keeps its old answer: an import whose keys are all unknown
	//! applies nothing, lists them as ignored, and succeeds even with no journal.
	void settingsImportOfNothingKnownSucceedsWithoutAJournal()
	{
		setNoteLabels(QStringLiteral("1"));
		const QString backup = m_config.filePath(QStringLiteral("cluster2940-unknown.json"));
		QVERIFY(writeBackup(backup, {{QStringLiteral("nope/x"), QStringLiteral("1")}}));
		const ControlResult imported = run(QStringLiteral("settings.import"),
			{{QStringLiteral("file"), backup}});
		QVERIFY2(imported.ok, qPrintable(imported.errorMessage));
		QCOMPARE(imported.result.value(QStringLiteral("applied")).toInt(), 0);
		QCOMPARE(imported.result.value(QStringLiteral("ignored")).toArray().size(), 1);
		QCOMPARE(noteLabels(), QStringLiteral("1"));
	}

	//! The gate itself is untouched: a command that really does need the engine is still refused, typed
	//! and explained, so the fix is per command and not a way around readiness.
	void engineBoundSiblingStillRefusesWithoutAnEngine()
	{
		const ControlResult state = run(QStringLiteral("mixer.get_state"));
		QVERIFY2(!state.ok, "mixer.get_state answered while there is no engine");
		QCOMPARE(state.errorKind, ControlErrorKind::Busy);
		QVERIFY2(state.errorMessage.contains(QStringLiteral("engine"), Qt::CaseInsensitive),
			qPrintable(QStringLiteral("the refusal does not name the engine: %1").arg(state.errorMessage)));
		QVERIFY2(state.errorMessage.contains(QStringLiteral("engine_missing")),
			qPrintable(QStringLiteral("the refusal does not say why the engine is unusable: %1")
				.arg(state.errorMessage)));
	}
};

QTEST_MAIN(SettingsNoEngineTest)
#include "SettingsNoEngineTest.moc"
