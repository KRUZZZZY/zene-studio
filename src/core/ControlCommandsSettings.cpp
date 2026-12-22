/*
 * ControlCommandsSettings.cpp - the settings.*, audio.*, midi.* and app.*
 *                               command group (SPEC A11-A14).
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
#include <QStringList>
#include <QXmlStreamReader>

#include "AudioEngine.h"

#include "Appearance.h"
#include "ControlVocabulary.h"
#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "ControlReversibility.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "MidiClient.h"
#include "MidiLearnGui.h"
#include "lmmsversion.h"

namespace lmms
{

using namespace control;  // the shared vocabulary lives in ControlVocabulary.h

namespace
{

//! The control protocol version (AGENT-TOOLING.md #2), as control.version
//! reports it.
constexpr int ControlProtocolVersion = 1;

//! Never a real config value (a config value comes from an XML attribute), so
//! it distinguishes "unset" from "set to the empty string".
const QString UnsetSentinel = QStringLiteral("\u0001unset\u0001");

//! Whether @a name can be a config class, or an attribute of one. The config file is XML and
//! ConfigManager::saveConfigFile() writes the class as an element name and the attribute as an attribute
//! name, verbatim, so a name the format cannot hold (a space, a second slash, a namespace colon) makes the
//! whole file unreadable at the next start - and ConfigManager::loadConfigFile() then leaves that file
//! alone, so every setting in it is lost.
bool isConfigName(const QString& name)
{
	// The XML parser decides, with the name production the config file has to satisfy: Unicode
	// categories are neither sufficient (the letter U+00AA is not an XML name character) nor necessary
	// (a combining mark is one, although it is no letter and no number). QXmlStreamReader rather than
	// QDomDocument::createElement, because the latter only rejects a bad name from Qt 6.12 on
	// (QDomImplementation::InvalidDataPolicy::ReturnNullNode is its default there; the earlier
	// AcceptInvalidChars stored the bad name anyway).
	if (name.isEmpty() || name.contains(QLatin1Char(':'))) { return false; }
	QXmlStreamReader reader(QStringLiteral("<%1/>").arg(name));
	while (!reader.atEnd())
	{
		reader.readNext();
		if (!reader.isStartElement()) { continue; }
		// A name only when the parser read the candidate back unchanged: `a b="1"` is markup, and
		// parses as an element named `a` with an attribute.
		return reader.name().toString() == name && reader.attributes().isEmpty();
	}
	return false;
}

//! Splits a config key "<class>/<attribute>"; false when malformed.
bool splitKey(const QString& key, QString* cls, QString* attribute, ControlResult* error)
{
	const int slash = key.indexOf(QLatin1Char('/'));
	if (slash <= 0 || slash == key.size() - 1)
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'%1' is not a config key of the form <class>/<attribute>, e.g. "
				"audioengine/audiodev").arg(key));
		return false;
	}
	const QString className = key.left(slash);
	const QString attributeName = key.mid(slash + 1);
	// The key is written into the config file as an element name and an attribute name, so a name the
	// format cannot hold must not reach ConfigManager's writer (Luna new-p14-58, BUG 11).
	if (!isConfigName(className) || !isConfigName(attributeName))
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'%1' is not a config key of the form <class>/<attribute>, e.g. "
				"audioengine/audiodev: the class and the attribute are written into the config file as an "
				"XML element name and an attribute name, so each must be a valid XML name without a colon")
				.arg(key));
		return false;
	}
	*cls = className;
	*attribute = attributeName;
	return true;
}

/*! One `paths/<attribute>` key. These live in ConfigManager's own fields, not in its key map: saveConfigFile()
 *  writes the fields OVER the map, so a value put only into the map was replaced by the old field on the very save
 *  that reported it persisted, and nothing read it (Rune W12). `read` and `write` are the field's accessors - the
 *  ones the settings dialog uses. */
struct PathSetting
{
	const char* attribute;
	QString (*read)();
	void (*write)(const QString&);
};

const PathSetting* pathSetting(const QString& cls, const QString& attribute)
{
	static const PathSetting table[] = {
		{"workingdir", [] { return ConfigManager::inst()->workingDir(); }, [](const QString& v) { ConfigManager::inst()->setWorkingDir(v); }},
		{"vstdir", [] { return ConfigManager::inst()->vstDir(); }, [](const QString& v) { ConfigManager::inst()->setVSTDir(v); }},
		{"ladspadir", [] { return ConfigManager::inst()->ladspaDir(); }, [](const QString& v) { ConfigManager::inst()->setLADSPADir(v); }},
		{"gigdir", [] { return ConfigManager::inst()->gigDir(); }, [](const QString& v) { ConfigManager::inst()->setGIGDir(v); }},
		{"sf2dir", [] { return ConfigManager::inst()->sf2Dir(); }, [](const QString& v) { ConfigManager::inst()->setSF2Dir(v); }},
#ifdef LMMS_HAVE_STK
		{"stkdir", [] { return ConfigManager::inst()->stkDir(); }, [](const QString& v) { ConfigManager::inst()->setSTKDir(v); }},
#endif
#ifdef LMMS_HAVE_FLUIDSYNTH
		{"defaultsf2", [] { return ConfigManager::inst()->sf2File(); }, [](const QString& v) { ConfigManager::inst()->setSF2File(v); }},
#endif
		{"theme", [] { return ConfigManager::inst()->themeDir(); }, [](const QString& v) { ConfigManager::inst()->setThemeDir(v); }},
		{"backgroundtheme", [] { return ConfigManager::inst()->backgroundPicFile(); },
			[](const QString& v) { ConfigManager::inst()->setBackgroundPicFile(v); }},
	};
	if (cls != QLatin1String("paths")) { return nullptr; }
	for (const PathSetting& entry : table)
	{
		if (attribute == QLatin1String(entry.attribute)) { return &entry; }
	}
	return nullptr;
}

//! The config value, and whether the key is present at all. A path field always has a value: the manager's own.
QString configValue(const QString& cls, const QString& attribute, bool* present)
{
	if (const PathSetting* path = pathSetting(cls, attribute))
	{
		*present = true;
		return path->read();
	}
	const QString value = ConfigManager::inst()->value(cls, attribute, UnsetSentinel);
	*present = value != UnsetSentinel;
	return *present ? value : QString();
}

QJsonObject settingJson(const QString& key)
{
	QString cls;
	QString attribute;
	ControlResult ignored;
	QJsonObject out;
	if (!splitKey(key, &cls, &attribute, &ignored)) { return out; }
	bool present = false;
	const QString value = configValue(cls, attribute, &present);
	out.insert(QStringLiteral("key"), key);
	out.insert(QStringLiteral("value"), value);
	out.insert(QStringLiteral("present"), present);
	return out;
}

/*! One config write, exactly as the settings dialog leaves it: the key is set (or DELETED, for an inverse of a
 *  key that was not there), the scale file is refreshed when the key is the one startup reads from that file,
 *  and the config file is written. Every write of these commands goes through here, so the file beside the
 *  config cannot fall behind the config itself (Luna cluster 4937). */
void writeSetting(const QString& cls, const QString& attribute, const QString& value, bool present)
{
	// A path goes into its field (which normalises it - a directory gains its trailing slash); the save below
	// writes the field into the key map and the file.
	if (const PathSetting* path = pathSetting(cls, attribute)) { path->write(present ? value : QString()); }
	else if (present) { ConfigManager::inst()->setValue(cls, attribute, value); }
	else { ConfigManager::inst()->deleteValue(cls, attribute); }
	if (cls == QStringLiteral("ui") && attribute == QStringLiteral("scale")) { appearance::syncScaleFile(); }
	ConfigManager::inst()->saveConfigFile();
}

//! The audio backends this box can be built with. Filtered through the engine's
//! own table (AudioEngine::isAudioDevNameValid), so a name the running build
//! does not know is never reported as available.
QStringList audioDeviceCandidates()
{
	return {
		QStringLiteral("Dummy (no sound output)"),
		QStringLiteral("SDL (Simple DirectMedia Layer)"),
		QStringLiteral("ALSA (Advanced Linux Sound Architecture)"),
		QStringLiteral("PulseAudio"),
		QStringLiteral("OSS (Open Sound System)"),
		QStringLiteral("sndio"),
		QStringLiteral("JACK (JACK Audio Connection Kit)"),
		QStringLiteral("PortAudio"),
		QStringLiteral("soundio"),
	};
}

void registerSettingsGet(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("settings.get");
	cmd.group = QStringLiteral("settings");
	cmd.verb = QStringLiteral("get");
	// ConfigManager only: no engine. Declaring that is load-bearing twice. A
	// setting is exactly what has to be readable and writable BEFORE the engine
	// exists - many are read at startup, which is when they have to be set - so
	// requiring readiness refused them at the one moment they are for. And
	// ControlRegistry::invoke() consults this flag, so a command that declares
	// it needs the engine cannot be driven from the interface at all: an
	// interactive run never calls ControlRegistry::setReady (only the control
	// server does, in src/core/main.cpp), so every invoke() would answer Busy.
	cmd.requiresEngine = false;
	cmd.description = QStringLiteral("Read one UI/engine setting by the key the config file "
		"uses, '<class>/<attribute>' (for example audioengine/audiodev, ui/saveinterval, "
		"app/configured). 'value' is the config file's own string form and 'present' says "
		"whether the key is set at all rather than defaulted.");
	cmd.argsSchema = objectSchema({{QStringLiteral("key"), stringProperty()}},
		{QStringLiteral("key")});
	cmd.resultSchema = objectSchema({
		{QStringLiteral("key"), stringProperty()},
		{QStringLiteral("value"), stringProperty()},
		{QStringLiteral("present"), QJsonObject{{QStringLiteral("type"), QStringLiteral("boolean")}}},
	});
	cmd.handler = [](const QJsonObject& args) {
		const QString key = args.value(QStringLiteral("key")).toString();
		QString cls;
		QString attribute;
		ControlResult error;
		if (!splitKey(key, &cls, &attribute, &error)) { return error; }
		return ControlResult::success(settingJson(key));
	};
	registry.registerCommand(cmd);
}

void registerSettingsSet(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("settings.set");
	cmd.group = QStringLiteral("settings");
	cmd.verb = QStringLiteral("set");
	// ConfigManager only, for the same two reasons settings.get states: a
	// setting has to be writable before the engine exists, and invoke() refuses
	// any command that declares it needs the engine - which is what keeps a UI
	// action from being able to drive it. The handler touches ConfigManager and
	// control::addUndoStep, and the latter returns without a journal, so this is
	// a declaration of what the handler actually needs, not a relaxation of it.
	cmd.requiresEngine = false;
	cmd.description = QStringLiteral("Write one UI/engine setting by its config-file key and "
		"persist the config file, exactly as the settings dialog does on OK. 'value' is the "
		"config file's own string form (booleans are \"1\"/\"0\"). Settings the engine reads at "
		"startup (audioengine/audiodev, samplerate, ...) take effect on the next start. A paths/<name> "
		"key (workingdir, vstdir, ladspadir, gigdir, sf2dir, stkdir, defaultsf2, theme, backgroundtheme) is "
		"written to the folder field the engine reads, and 'value' in the reply is that field as the engine "
		"normalised it (a directory gains its trailing slash). The "
		"write is recorded with the previous value as its inverse, but ConfigManager is not "
		"journalled, so control.undo cannot reverse it.");
	cmd.argsSchema = objectSchema({
		{QStringLiteral("key"), stringProperty()},
		{QStringLiteral("value"), stringProperty()},
	}, {QStringLiteral("key"), QStringLiteral("value")});
	cmd.resultSchema = objectSchema({
		{QStringLiteral("key"), stringProperty()},
		{QStringLiteral("value"), stringProperty()},
		{QStringLiteral("previous"), stringProperty()},
		{QStringLiteral("persisted"), QJsonObject{{QStringLiteral("type"), QStringLiteral("boolean")}}},
		{QStringLiteral("present"), booleanProperty()},
	});
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) {
		const QString key = args.value(QStringLiteral("key")).toString();
		const QString value = args.value(QStringLiteral("value")).toString();
		QString cls;
		QString attribute;
		ControlResult error;
		if (!splitKey(key, &cls, &attribute, &error)) { return error; }

		bool present = false;
		const QString previous = configValue(cls, attribute, &present);
		// SPEC A16: ConfigManager is not a JournallingObject, but the inverse is
		// a bounded scalar, so it becomes ONE action step on the engine's own
		// undo stack - and a key that did not exist is deleted again rather than
		// left behind with an empty value.
		control::addUndoStep(
			[cls, attribute, previous, present]() {
				writeSetting(cls, attribute, previous, present);
			},
			[cls, attribute, value]() {
				writeSetting(cls, attribute, value, true);
			});
		control::markLastUndoStepSessionOnly();  // a preference, not project state (Rune W6)
		writeSetting(cls, attribute, value, true);

		QJsonObject result = settingJson(key);
		result.insert(QStringLiteral("previous"), previous);
		result.insert(QStringLiteral("persisted"), true);

		QJsonObject transaction;
		transaction.insert(QStringLiteral("before"),
			QJsonObject{{QStringLiteral("key"), key},
				{QStringLiteral("value"), previous},
				{QStringLiteral("present"), present}});
		// The inverse is the pair that really reverses this call. When the key was
		// THERE, settings.set with the previous value is that pair exactly. When it
		// was NOT, that same pair would write an empty key where the client was told
		// none existed - and settings.set has no delete verb to name instead - so
		// the action checkpoint is advertised, which is the one command that replays
		// it and which deletes the key (Luna cluster 4940).
		transaction.insert(QStringLiteral("inverse"),
			present ? QJsonObject{{QStringLiteral("op"), QStringLiteral("settings.set")},
					{QStringLiteral("args"), QJsonObject{{QStringLiteral("key"), key},
						{QStringLiteral("value"), previous}}}}
				: QJsonObject{{QStringLiteral("op"), QStringLiteral("control.undo")},
					{QStringLiteral("args"), QJsonObject()}});
		transaction.insert(QStringLiteral("reversible"), true);
		transaction.insert(QStringLiteral("mechanism"),
			QStringLiteral("action checkpoint: the recorded undo step writes the previous value "
				"back (or deletes the key when it did not exist) and saves the config file, "
				"exactly as this command does"));
		result.insert(QStringLiteral("__transaction"), transaction);
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

QJsonObject audioDevicesJson()
{
	const QString current = Engine::audioEngine() != nullptr
		? Engine::audioEngine()->audioDevName()
		: QString();
	const QString configured = ConfigManager::inst()->value(QStringLiteral("audioengine"),
		QStringLiteral("audiodev"));

	QJsonArray devices;
	for (const QString& candidate : audioDeviceCandidates())
	{
		if (!AudioEngine::isAudioDevNameValid(candidate)) { continue; }
		QJsonObject entry;
		entry.insert(QStringLiteral("name"), candidate);
		entry.insert(QStringLiteral("current"), candidate == current);
		entry.insert(QStringLiteral("configured"), candidate == configured);
		devices.append(entry);
	}
	QJsonObject out;
	out.insert(QStringLiteral("devices"), devices);
	out.insert(QStringLiteral("count"), devices.size());
	out.insert(QStringLiteral("current"), current);
	out.insert(QStringLiteral("configured"), configured);
	if (Engine::audioEngine() != nullptr)
	{
		out.insert(QStringLiteral("start_failed"), Engine::audioEngine()->audioDevStartFailed());
		// Q050-183.1: what was asked for, why it could not start, and whether the running backend is a fallback.
		const QString requested = Engine::audioEngine()->audioDevRequestName();
		out.insert(QStringLiteral("requested"), requested);
		out.insert(QStringLiteral("failure_reason"), Engine::audioEngine()->audioDevStartReason());
		out.insert(QStringLiteral("fallback"), Engine::audioEngine()->audioDevStartFailed()
			|| (!requested.isEmpty() && requested != current));
	}
	return out;
}

void registerAudioDeviceList(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("audio.device_list");
	cmd.group = QStringLiteral("audio");
	cmd.verb = QStringLiteral("device_list");
	// ConfigManager and the build's own backend table only: no engine, on purpose.
	// This is the command a caller runs BEFORE one exists - what the next start will
	// open, and what this build can open at all - so the engine gate would refuse it at
	// the one moment it is for (the reason settings.get states at length).
	cmd.requiresEngine = false;
	cmd.description = QStringLiteral("The audio backends this build knows, with the one that is "
		"running and the one the config file selects. Requires no audio device: the running "
		"name is whatever the engine opened, the dummy device when nothing else would open. With an engine running it "
			"also says what was requested, why the device could not start (failure_reason) and whether the running "
			"backend is a fallback.");
	cmd.argsSchema = objectSchema({});
	cmd.resultSchema = objectSchema({
		{QStringLiteral("devices"), QJsonObject{{QStringLiteral("type"), QStringLiteral("array")}}},
		{QStringLiteral("count"), integerProperty()},
		{QStringLiteral("current"), stringProperty()},
		{QStringLiteral("configured"), stringProperty()},
		{QStringLiteral("start_failed"), booleanProperty()},
		{QStringLiteral("requested"), stringProperty()},
		{QStringLiteral("failure_reason"), stringProperty()},
		{QStringLiteral("fallback"), booleanProperty()},
	});
	cmd.handler = [](const QJsonObject&) { return ControlResult::success(audioDevicesJson()); };
	registry.registerCommand(cmd);
}

void registerAudioDeviceSet(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("audio.device_set");
	cmd.group = QStringLiteral("audio");
	cmd.verb = QStringLiteral("device_set");
	// A config write like settings.set, and no engine either: the handler touches
	// ConfigManager and the static backend table only, and control::addUndoStep()
	// returns without a journal, so nothing here needs a running device - the next
	// start reads the key this writes.
	cmd.requiresEngine = false;
	cmd.description = QStringLiteral("Choose the audio backend for the next start: the device "
		"name is written to the config file's audioengine/audiodev, the same key the settings "
		"dialog writes. The running device is NOT switched - the engine constructs its device in "
		"AudioEngine::initDevices() during startup and the product's own settings dialog also "
		"only stores the preference and warns that a restart is needed. The result says so "
		"explicitly with applied=\"next_start\".");
	cmd.argsSchema = objectSchema({{QStringLiteral("device"), stringProperty()}},
		{QStringLiteral("device")});
	cmd.resultSchema = objectSchema({
		{QStringLiteral("device"), stringProperty()},
		{QStringLiteral("previous"), stringProperty()},
		{QStringLiteral("applied"), stringProperty()},
		{QStringLiteral("restart_required"), QJsonObject{{QStringLiteral("type"),
			QStringLiteral("boolean")}}},
		{QStringLiteral("live_switch"), booleanProperty()},
	});
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) {
		const QString device = args.value(QStringLiteral("device")).toString();
		if (!AudioEngine::isAudioDevNameValid(device))
		{
			return ControlResult::failure(ControlErrorKind::NotFound,
				QStringLiteral("'%1' is not an audio backend of this build (see "
					"audio.device_list)").arg(device));
		}
		bool present = false;
		const QString previous = configValue(QStringLiteral("audioengine"),
			QStringLiteral("audiodev"), &present);
		// SPEC A16: the same action-step inverse settings.set uses - a bounded
		// scalar in a subsystem the engine does not journal - carrying the SAME
		// 'was the key there at all' state, because the empty previous value of a
		// key that was absent is not a device name to write back (Luna cluster 4941).
		control::addUndoStep(
			[previous, present]() {
				writeSetting(QStringLiteral("audioengine"), QStringLiteral("audiodev"),
					previous, present);
			},
			[device]() {
				writeSetting(QStringLiteral("audioengine"), QStringLiteral("audiodev"),
					device, true);
			});
		control::markLastUndoStepSessionOnly();  // a preference, not project state (Rune W6)
		writeSetting(QStringLiteral("audioengine"), QStringLiteral("audiodev"), device, true);

		QJsonObject result;
		result.insert(QStringLiteral("device"), device);
		result.insert(QStringLiteral("previous"), previous);
		result.insert(QStringLiteral("applied"), QStringLiteral("next_start"));
		result.insert(QStringLiteral("restart_required"), true);
		result.insert(QStringLiteral("live_switch"), false);

		QJsonObject transaction;
		transaction.insert(QStringLiteral("before"),
			QJsonObject{{QStringLiteral("device"), previous},
				{QStringLiteral("present"), present}});
		// An absent key, or a present key whose value is not a backend this build
		// accepts, is reversed by the action checkpoint instead: audio.device_set
		// refuses such a name, so advertising it as the inverse would be unusable.
		// (Luna cluster 4941 / new-p12-46.)
		const bool previousDeviceValid = AudioEngine::isAudioDevNameValid(previous);
		const QJsonObject inverseArgs = previousDeviceValid
			? QJsonObject{{QStringLiteral("device"), previous}} : QJsonObject();
		transaction.insert(QStringLiteral("inverse"),
			QJsonObject{{QStringLiteral("op"), previousDeviceValid
				? QStringLiteral("audio.device_set") : QStringLiteral("control.undo")},
				{QStringLiteral("args"), inverseArgs}});
		transaction.insert(QStringLiteral("reversible"), true);
		transaction.insert(QStringLiteral("mechanism"),
			QStringLiteral("action checkpoint: the recorded undo step writes the previous device "
				"name back and saves the config file; the RUNNING device is unchanged either way "
				"(a live switch happens only at the next start)"));
		result.insert(QStringLiteral("__transaction"), transaction);
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

void registerMidiDeviceList(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("midi.device_list");
	cmd.group = QStringLiteral("midi");
	cmd.verb = QStringLiteral("device_list");
	// The handler answers with the config file's client and empty port lists when no
	// engine is open (its description says so), so this is a config read: no engine, as
	// settings.get and audio.device_list.
	cmd.requiresEngine = false;
	cmd.description = QStringLiteral("The MIDI client that is running, the client the config "
		"file selects, and every readable/writable port it exposes. With no MIDI backend open "
		"the client is the dummy one and both port lists are empty, which is reported as such "
		"rather than as an error. `clients` are the ones this build can run: what settings.set takes for "
		"audioengine/mididev, read at the next start.");
	cmd.argsSchema = objectSchema({});
	cmd.resultSchema = objectSchema({
		{QStringLiteral("client"), stringProperty()},
		{QStringLiteral("configured"), stringProperty()},
		{QStringLiteral("readable"), QJsonObject{{QStringLiteral("type"), QStringLiteral("array")}}},
		{QStringLiteral("writable"), QJsonObject{{QStringLiteral("type"), QStringLiteral("array")}}},
		{QStringLiteral("clients"), QJsonObject{{QStringLiteral("type"), QStringLiteral("array")}}},
		{QStringLiteral("count"), integerProperty()},
	});
	cmd.handler = [](const QJsonObject&) {
		AudioEngine* engine = Engine::audioEngine();
		QJsonObject result;
		result.insert(QStringLiteral("client"),
			engine != nullptr ? engine->midiClientName() : QString());
		result.insert(QStringLiteral("configured"), settingJson(QStringLiteral("audioengine"
			"/mididev")).value(QStringLiteral("value")).toString());
		MidiClient* client = engine != nullptr ? engine->midiClient() : nullptr;
		QJsonArray readable;
		QJsonArray writable;
		if (client != nullptr)
		{
			for (const QString& port : client->readablePorts()) { readable.append(port); }
			for (const QString& port : client->writablePorts()) { writable.append(port); }
		}
		result.insert(QStringLiteral("readable"), readable);
		result.insert(QStringLiteral("writable"), writable);
		result.insert(QStringLiteral("clients"), QJsonArray::fromStringList(AudioEngine::midiClientNames()));
		result.insert(QStringLiteral("count"), readable.size() + writable.size());
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

void registerMidiLearnToggle(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("midi.learn_toggle");
	cmd.group = QStringLiteral("midi");
	cmd.verb = QStringLiteral("learn_toggle");
	cmd.description = QStringLiteral("Arm or disarm global MIDI learn - the mode the "
		"Edit > MIDI Learn menu item drives (SPEC A11: the menu action declares this "
		"command id and its slot invokes this command, so both the user and an agent "
		"arm the mode through one implementation). While the mode is armed, the next "
		"hardware control movement binds itself to the control the user last touched, "
		"and the mode then disarms itself. The armed flag is GUI/engine mode state, "
		"not project state, so no transaction is recorded and control.undo has nothing "
		"to reverse.");
	// A13: no display, device or human is required - an offscreen instance arms the
	// mode exactly like a visible one, which is why this command is swept headlessly
	// instead of being allowlisted. A run with no GUI at all (--no-gui / render-only)
	// refuses, typed, because there is no Edit > MIDI Learn action to arm; the same
	// shape control.surface_report uses when it is asked for a reflection it has no
	// window to take.
	cmd.argsSchema = objectSchema({});
	cmd.resultSchema = objectSchema({
		{QStringLiteral("armed"), booleanProperty()},
		{QStringLiteral("changed"), booleanProperty()},
	});
	cmd.handler = [](const QJsonObject&) {
		gui::GuiApplication* application = gui::getGUI();
		if (application == nullptr || application->mainWindow() == nullptr)
		{
			return ControlResult::failure(ControlErrorKind::Refused,
				QStringLiteral("MIDI learn is a GUI mode and this instance was started "
					"without a GUI: there is no Edit > MIDI Learn action to arm. Start "
					"an instance with the offscreen Qt platform (QT_QPA_PLATFORM=offscreen) "
					"to drive it headlessly."));
		}
		gui::MidiLearnGui* learn = gui::MidiLearnGui::instance();
		const bool wasArmed = learn->isArmed();
		learn->setArmed(!wasArmed);
		QJsonObject result;
		result.insert(QStringLiteral("armed"), learn->isArmed());
		result.insert(QStringLiteral("changed"), learn->isArmed() != wasArmed);
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

void registerAppVersion(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("app.version");
	cmd.group = QStringLiteral("app");
	cmd.verb = QStringLiteral("version");
	cmd.description = QStringLiteral("The product name, the version string, the control protocol "
		"version and the build options the binary was compiled with.");
	cmd.argsSchema = objectSchema({});
	cmd.resultSchema = objectSchema({
		{QStringLiteral("product"), stringProperty()},
		{QStringLiteral("version"), stringProperty()},
		{QStringLiteral("proto"), integerProperty()},
		{QStringLiteral("build_options"), stringProperty()},
	});
	cmd.handler = [](const QJsonObject&) {
		QJsonObject result;
		result.insert(QStringLiteral("product"), QStringLiteral("Zene Studio"));
		result.insert(QStringLiteral("version"), QString::fromUtf8(LMMS_VERSION));
		result.insert(QStringLiteral("proto"), ControlProtocolVersion);
		result.insert(QStringLiteral("build_options"), QString::fromUtf8(LMMS_BUILD_OPTIONS));
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

} // namespace

void registerSettingsCommands(ControlRegistry& registry)
{
	registerSettingsGet(registry);
	registerSettingsSet(registry);
	registerAudioDeviceList(registry);
	registerAudioDeviceSet(registry);
	registerMidiDeviceList(registry);
	registerMidiLearnToggle(registry);
	registerAppVersion(registry);
}

} // namespace lmms
