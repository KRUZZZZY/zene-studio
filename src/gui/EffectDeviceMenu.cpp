/*
 * EffectDeviceMenu.cpp - an effect's device entries: insert beside it, copy it, compare two settings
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
#include "EffectDeviceMenu.h"

#include <algorithm>

#include <QFileInfo>
#include <QJsonArray>
#include <QMenu>
#include <QPointer>

#include "ChannelPickDialog.h"
#include "CommandForm.h"
#include "CommandLists.h"
#include "ControlDeviceSupport.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "DeviceOptions.h"
#include "Effect.h"
#include "EffectChain.h"
#include "DevicePicker.h"
#include "Engine.h"
#include "Mixer.h"
#include "PluginNativeEditor.h"
#include "TakeRecorder.h"

namespace lmms::gui
{

namespace
{

int slotOf(const Effect* effect)
{
	const std::vector<Effect*>& effects = effect->effectChain()->effects();
	return static_cast<int>(std::find(effects.begin(), effects.end(), effect) - effects.begin());
}

//! 0.5.0 theme 12: the searchable device picker (DevicePicker.h), then the chosen effect's dev-<n>; empty when cancelled.
//! It lists plugin.list's own entries, so every choice is one plugin.load takes.
QString pickDevice(QWidget* parent, const QString& title)
{
	return DevicePicker::pick(parent, DevicePicker::Kind::Effect, title);
}

void insertBeside(QWidget* parent, const QPointer<Effect>& effect, bool after)
{
	const QString device = pickDevice(parent, after ? QObject::tr("Insert an effect after") : QObject::tr("Insert an effect before"));
	// The picker is modal: the device may have been unloaded (or its chain removed) while it was open.
	if (device.isEmpty() || effect.isNull() || effect->effectChain() == nullptr) { return; }
	const int slot = slotOf(effect);
	if (slot >= static_cast<int>(effect->effectChain()->effects().size())) { return; }  // taken off its chain meanwhile
	QJsonObject args = chainAddress(effect->effectChain());
	args.insert(QStringLiteral("device"), device);
	args.insert(QStringLiteral("position"), slot + (after ? 1 : 0));
	runCommand(parent, CommandCall{QStringLiteral("plugin.load"), args, {}, QString(), false});
}

//! The picker, then plugin.replace: another device in this one's place (L11, WF-016).
void replaceWith(QWidget* parent, const QJsonObject& device)
{
	const QString chosen = pickDevice(parent, QObject::tr("Replace the device with"));
	if (chosen.isEmpty()) { return; }
	QJsonObject args = device;
	args.insert(QStringLiteral("device"), chosen);
	runCommand(parent, CommandCall{QStringLiteral("plugin.replace"), args, {}, QString(), false});
}

//! W1: every chosen channel in ONE call ('to' as a list), so one undo step takes all the copies back.
void copyTo(QWidget* parent, const QJsonObject& self, const char* id, const QString& title)
{
	const QStringList channels = pickChannels(parent, title, self.value(QStringLiteral("target")).toString());
	if (channels.isEmpty()) { return; }
	QJsonObject args = self;
	args.insert(QStringLiteral("to"), QJsonArray::fromStringList(channels));
	runCommand(parent, CommandCall{QLatin1String(id), args, {}, QString(), false});
}

QAction* entry(QMenu* menu, const QString& text, const char* id, std::function<void()> run)
{
	return addCommandEntry(menu, text, id, std::move(run));
}

CommandCall deviceCall(const char* id, const QJsonObject& fixed, bool ask, const QJsonObject& defaults = {})
{
	return CommandCall{QLatin1String(id), fixed, defaults, QString(), ask};
}

//! 0.5.0 L10 (W3): find, rename and randomise parameters (MX-089 / MX-097 / MX-093), fold the card
//! (MX-113), the delta (MX-080), compatibility and editor options (MX-099 / MX-094), a convolution
//! reverb's impulse (MX-152). These commands name a device by
//! 'target' and its fx-<n> alone - a rack chain's device is found on its channel by its id.
void addParameterEntries(QMenu* menu, const QPointer<QWidget>& parent, const Effect* effect, const QJsonObject& device)
{
	const QJsonObject self{{QStringLiteral("target"), device.value(QStringLiteral("target"))},
		{QStringLiteral("plugin"), device.value(QStringLiteral("plugin"))}};
	QMenu* parameters = menu->addMenu(QObject::tr("Parameters"));
	entry(parameters, QObject::tr("Find Parameter..."), "plugin.param_search", [parent, self] {
		CommandCall find = deviceCall("plugin.param_search", {{QStringLiteral("target"), self.value(QStringLiteral("target"))}}, true);
		find.showResult = true;
		runCommand(parent.data(), find);
	});
	entry(parameters, QObject::tr("Rename Parameter..."), "plugin.param_rename", [parent, self] {
		runCommand(parent.data(), deviceCall("plugin.param_rename", self, true));
	});
	entry(parameters, QObject::tr("Randomise"), "plugin.randomise", [parent, self] { runCommand(parent.data(), deviceCall("plugin.randomise", self, false)); });
	entry(parameters, QObject::tr("Randomise by..."), "plugin.randomise", [parent, self] {
		runCommand(parent.data(), deviceCall("plugin.randomise", self, true, {{QStringLiteral("amount"), 0.25}}));
	});
	// Fold and delta are toggles, not sets: the text and check state describe the device as it is when
	// the menu is built, but the action must flip whatever the device holds when it runs - a control
	// command may have changed it while the menu was open, and sending the inverse of the captured
	// value would then re-assert the now-current one (a no-op success). plugin.fold / plugin.delta
	// both toggle when their flag is left out (ControlCommandsDeviceParams.cpp).
	const bool folded = effect->deviceOptions().folded;
	entry(menu, folded ? QObject::tr("Unfold") : QObject::tr("Fold"), "plugin.fold", [parent, self] {
		runCommand(parent.data(), deviceCall("plugin.fold", self, false));
	});
	const bool listening = effect->deltaTap().enabled();
	QAction* delta = entry(menu, QObject::tr("Hear Only What It Changes"), "plugin.delta", [parent, self] {
		runCommand(parent.data(), deviceCall("plugin.delta", self, false));
	});
	delta->setCheckable(true);
	delta->setChecked(listening);
	entry(menu, QObject::tr("Compatibility and Editor..."), "plugin.options", [parent, self] {
		runCommand(parent.data(), deviceCall("plugin.options", self, true));
	});
	// MX-156: a Recorder records what passes it and lands its last take on a track.
	if (const TakeRecorder* recorder = TakeRecorder::of(effect))
	{
		const bool recording = recorder->recording();
		// plugin.record toggles when 'on' is left out (ControlCommandsRecorder.cpp), so this flips the
		// recorder's state at click time rather than the inverse of the state when the menu was built.
		entry(menu, recording ? QObject::tr("Stop Recording") : QObject::tr("Record What Passes Here"), "plugin.record",
			[parent, self] { runCommand(parent.data(), deviceCall("plugin.record", self, false)); });
		QAction* land = entry(menu, QObject::tr("Put the Last Take on a New Track"), "plugin.recorder_land", [parent, self] {
			runCommand(parent.data(), deviceCall("plugin.recorder_land", self, false));
		});
		// Only offered once there is a finished take on disk (plugin.recorder_land refuses otherwise).
		land->setEnabled(!recording && !recorder->lastTake().isEmpty() && QFileInfo::exists(recorder->lastTake()));
	}
	// MX-152: a convolution reverb takes an impulse response file (the form offers a file picker).
	if (QString::fromUtf8(effect->descriptor()->name) == QLatin1String("convolutionreverb"))
	{
		entry(menu, QObject::tr("Load Impulse Response..."), "plugin.impulse_load", [parent, self] {
			runCommand(parent.data(), deviceCall("plugin.impulse_load", self, true));
		});
	}
}

} // namespace

QJsonObject chainAddress(const EffectChain* chain)
{
	const QString owner = targetIdOfChain(chain);
	if (!owner.isEmpty()) { return {{QStringLiteral("target"), owner}}; }
	Mixer* mixer = Engine::mixer();
	for (int i = 0; i < static_cast<int>(mixer->numChannels()); ++i)
	{
		const Rack& rack = mixer->mixerChannel(i)->m_rack;
		for (int c = 1; c < rack.chainCount(); ++c)
		{
			if (rack.chain(c) == chain)
			{
				return {{QStringLiteral("target"), control::channelIdOf(mixer->mixerChannel(i))}, {QStringLiteral("chain"), c}};
			}
		}
	}
	return {};
}

QAction* addCommandEntry(QMenu* menu, const QString& text, const char* id, std::function<void()> run)
{
	QAction* action = menu->addAction(text);
	action->setProperty("controlCommand", QLatin1String(id));
	QObject::connect(action, &QAction::triggered, menu, std::move(run));
	return action;
}

QJsonObject deviceAddress(const Effect* effect)
{
	if (effect == nullptr || effect->effectChain() == nullptr) { return {}; }
	QJsonObject device = chainAddress(effect->effectChain());
	if (!device.isEmpty()) { device.insert(QStringLiteral("plugin"), control::effectIdOf(effect)); }
	return device;
}

void addReplaceEntry(QMenu* menu, const QJsonObject& device)
{
	// The host is guarded: the menu may outlive the widget it belongs to (the card lets go of it
	// before it runs), so an entry triggered after that widget is gone runs its command with no
	// anchor instead of a dead widget.
	const QPointer<QWidget> parent = menu->parentWidget();
	entry(menu, QObject::tr("Replace With..."), "plugin.replace", [parent, device] { replaceWith(parent.data(), device); });
}

void addAbMenu(QMenu* menu, const QJsonObject& device)
{
	const QPointer<QWidget> parent = menu->parentWidget();
	QMenu* ab = menu->addMenu(QObject::tr("A/B"));
	const auto abCall = [device](const QString& action, const QString& slot) {
		QJsonObject args = device;
		args.insert(QStringLiteral("action"), action);
		if (!slot.isEmpty()) { args.insert(QStringLiteral("slot"), slot); }
		return CommandCall{QStringLiteral("plugin.ab"), args, {}, QString(), false};
	};
	for (const auto& [text, action, slot] : {std::tuple{QObject::tr("Store in A"), QStringLiteral("store"), QStringLiteral("a")},
			std::tuple{QObject::tr("Store in B"), QStringLiteral("store"), QStringLiteral("b")},
			std::tuple{QObject::tr("Toggle A/B"), QStringLiteral("toggle"), QString()}})
	{
		const CommandCall call = abCall(action, slot);
		entry(ab, text, "plugin.ab", [parent, call] { runCommand(parent.data(), call); });
	}
	entry(ab, QObject::tr("Blend A and B..."), "plugin.blend", [parent, device] {
		const QJsonObject self{{QStringLiteral("target"), device.value(QStringLiteral("target"))},
			{QStringLiteral("plugin"), device.value(QStringLiteral("plugin"))}};
		runCommand(parent.data(), deviceCall("plugin.blend", self, true, {{QStringLiteral("amount"), 0.5}}));
	});
}

void addInsertAndCopyEntries(QMenu* menu, Effect* effect, bool withReplace)
{
	const QJsonObject device = deviceAddress(effect);
	if (device.isEmpty()) { return; }
	QJsonObject self = device;
	self.remove(QStringLiteral("plugin"));
	const QPointer<QWidget> parent = menu->parentWidget();
	entry(menu, QObject::tr("Insert Effect Before..."), "plugin.load", [parent, guarded = QPointer<Effect>(effect)] {
		insertBeside(parent.data(), guarded, false);
	});
	entry(menu, QObject::tr("Insert Effect After..."), "plugin.load", [parent, guarded = QPointer<Effect>(effect)] {
		insertBeside(parent.data(), guarded, true);
	});
	if (withReplace) { addReplaceEntry(menu, device); }
	entry(menu, QObject::tr("Copy to Channels..."), "plugin.copy", [parent, device] {
		copyTo(parent.data(), device, "plugin.copy", QObject::tr("Copy the device to"));
	});
	entry(menu, QObject::tr("Copy Chain to Channels..."), "chain.copy", [parent, self] {
		copyTo(parent.data(), self, "chain.copy", QObject::tr("Copy the chain to"));
	});
}

void addParameterMenus(QMenu* menu, Effect* effect)
{
	const QJsonObject device = deviceAddress(effect);
	if (!device.isEmpty()) { addParameterEntries(menu, QPointer<QWidget>(menu->parentWidget()), effect, device); }
}

void addEffectDeviceMenus(QMenu* menu, Effect* effect)
{
	const QJsonObject device = deviceAddress(effect);
	if (device.isEmpty()) { return; }
	const QPointer<QWidget> parent = menu->parentWidget();
	addInsertAndCopyEntries(menu, effect, true);
	entry(menu, QObject::tr("Presets..."), "plugin.preset_list", [parent, device] {  // L11 (WF-025)
		showCommandList(parent.data(), CommandLists::devicePresets(device));
	});
	addAbMenu(menu, device);
	addParameterEntries(menu, parent, effect, device);
}

} // namespace lmms::gui
