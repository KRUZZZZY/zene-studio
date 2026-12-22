/*
 * ControlCommandsPluginEditor.cpp - R4.4: plugin.editor_open / plugin.editor_close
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

/*! A plug-in's OWN editor (a VST3 IPlugView, or a CLAP plug-in's embedded clap.gui)
 *  opened in a window of its own through Plugin::openNativeEditor, so an agent can drive and
 *  test an editor the way a person opens one. They need a display - a process with no
 *  interface refuses them, typed - and they are interface state, not project state: nothing
 *  is saved and nothing is journalled. The generic parameter view stays; an editor is an
 *  addition beside it.
 */

#include <QJsonArray>
#include <QJsonObject>

#include "ControlCommandsOutOfProcessShared.h"
#include "ControlDeviceSupport.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Effect.h"
#include "Plugin.h"
#include "PluginNativeEditor.h"
#include "PluginWindowPlatform.h"

namespace lmms
{

namespace
{

QJsonObject editorState(const control::HostedDevice& device, bool open)
{
	// Rune 515: `name` is the descriptor's display name, which for a hosted format is the format ("VST3");
	// `plugin_name` is the plug-in's own.
	return QJsonObject{{QStringLiteral("target"), device.targetId}, {QStringLiteral("plugin"), device.deviceId},
		{QStringLiteral("name"), device.pluginLabel}, {QStringLiteral("open"), open},
		{QStringLiteral("plugin_name"), device.plugin() != nullptr ? controlPluginOwnName(device.plugin()) : device.pluginLabel}};
}

//! Why @a device's own editor cannot open whatever the placement, or an ok result.
ControlResult deviceRefusal(const control::HostedDevice& device)
{
	// 0.5.0 L10 (MX-099): a device set to the generic editor never opens its own window - the
	// caller (the Device panel's editor button) falls back to the host's generic controls.
	if (device.effect != nullptr && device.effect->deviceOptions().genericEditor)
	{
		return ControlResult::failure(ControlErrorKind::Refused, QStringLiteral("%1/%2 (%3) is set to the generic editor "
			"(plugin.options generic_editor)").arg(device.targetId, device.deviceId, device.pluginLabel));
	}
	// Q050-502: a session whose windows are not X11 windows cannot embed any format's editor - typed like the
	// missing display, with the reason and the way out.
	if (const QString platform = pluginwindow::editorRefusal(); !platform.isEmpty())
	{
		return ControlResult::failure(ControlErrorKind::Requires,
			QStringLiteral("%1/%2 (%3): %4").arg(device.targetId, device.deviceId, device.pluginLabel, platform));
	}
	return ControlResult::success();
}

//! Q050-522: 'parent' and 'on_top' into @a placement. False with the refusal in @a error when 'parent' is not a window
//! id for this engine's window system. A null 'parent' is no parent.
bool readPlacement(const QJsonObject& args, gui::PluginEditorPlacement* placement, ControlResult* error)
{
	placement->onTop = args.value(QStringLiteral("on_top")).toBool(false);
	const QJsonValue parent = args.value(QStringLiteral("parent"));
	if (parent.isUndefined() || parent.isNull()) { return true; }
	QString why;
	if (!pluginwindow::parseParentWindow(parent, pluginwindow::windowSystemName(), &placement->parent, &why))
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs, why);
		return false;
	}
	return true;
}

//! Why @a placement cannot be honoured in this process - a parent relation the window system does not have, or a
//! parent window that is not there - or an empty (ok) result.
ControlResult checkPlacement(const gui::PluginEditorPlacement& placement)
{
	if (placement.parent == 0) { return ControlResult::success(); }
	const QString system = pluginwindow::windowSystemName();
	if (!pluginwindow::parentRelationSupported(system))
	{
		return ControlResult::failure(ControlErrorKind::Requires, QStringLiteral("a parent window needs an X11 window "
			"system and this engine's windows are on '%1' (Windows: not yet; macOS has no window of another process to "
			"parent to): use 'on_top' instead").arg(system));
	}
	if (const QString missing = gui::PluginNativeEditor::checkParent(placement.parent); !missing.isEmpty())
	{
		return ControlResult::failure(ControlErrorKind::NotFound, missing);
	}
	return ControlResult::success();
}

//! The reply's placement fields, only when the call gave 'parent' or 'on_top': the reply is otherwise what it was.
void addPlacement(QJsonObject* result, const control::HostedDevice& device)
{
	const QJsonObject state = gui::PluginNativeEditor::stateOf(static_cast<const void*>(device.plugin()));
	for (const char* key : {"window", "parent", "on_top"})
	{
		result->insert(QLatin1String(key), state.value(QLatin1String(key)));
	}
	result->insert(QStringLiteral("window_system"), pluginwindow::windowSystemName());
}

ControlResult editorOpen(const QJsonObject& args)
{
	const bool placed = args.contains(QStringLiteral("parent")) || args.contains(QStringLiteral("on_top"));
	gui::PluginEditorPlacement placement;
	control::HostedDevice device;
	ControlResult error;
	if (!readPlacement(args, &placement, &error)) { return error; }
	if (!control::resolveHostedDevice(args, &device, &error)) { return error; }
	if (const ControlResult refused = deviceRefusal(device); !refused.ok) { return refused; }
	if (const ControlResult refused = checkPlacement(placement); !refused.ok) { return refused; }
	QString why;
	const gui::PluginNativeEditor::RequestScope request(placed ? &placement : nullptr);
	if (!device.plugin()->openNativeEditor(&why))
	{
		return ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("%1/%2 (%3): %4").arg(device.targetId, device.deviceId, device.pluginLabel, why));
	}
	QJsonObject result = editorState(device, device.plugin()->nativeEditorOpen());
	if (placed) { addPlacement(&result, device); }
	return ControlResult::success(result);
}

ControlResult editorClose(const QJsonObject& args)
{
	control::HostedDevice device;
	ControlResult error;
	if (!control::resolveHostedDevice(args, &device, &error)) { return error; }
	const bool wasOpen = device.plugin()->nativeEditorOpen();
	const gui::PluginNativeEditor::RequestScope request(nullptr);  // the plugin_editor event's reason: "command"
	device.plugin()->closeNativeEditor();
	QJsonObject result = editorState(device, device.plugin()->nativeEditorOpen());
	result.insert(QStringLiteral("was_open"), wasOpen);
	return ControlResult::success(result);
}

ControlResult editorGetState(const QJsonObject&)
{
	const QString unavailable = pluginwindow::editorUnavailableReason();
	QJsonObject result{{QStringLiteral("window_system"), pluginwindow::windowSystemName()},
		{QStringLiteral("editors_available"), unavailable.isEmpty()},
		{QStringLiteral("editors"), gui::PluginNativeEditor::openEditors()}};
	if (!unavailable.isEmpty()) { result.insert(QStringLiteral("reason"), unavailable); }
	return ControlResult::success(result);
}

//! An integer, or null where there is none: the window id fields.
QJsonObject windowIdProperty()
{
	return control::nullable(control::integerProperty());
}

//! An array of @a entry objects.
QJsonObject editorList(const QJsonObject& entry)
{
	QJsonObject list = control::arrayProperty();
	list.insert(QStringLiteral("items"), control::objectSchema(entry));
	return list;
}

//! The placement fields: in plugin.editor_open's reply when the call gave 'parent' or 'on_top', and in every
//! plugin.editor_get_state entry.
void insertPlacementSchema(QJsonObject* properties)
{
	properties->insert(QStringLiteral("window"), windowIdProperty());
	properties->insert(QStringLiteral("parent"), windowIdProperty());
	properties->insert(QStringLiteral("on_top"), control::booleanProperty());
}

void registerOne(ControlRegistry& registry, const char* verb, const QString& description,
	ControlResult (*handler)(const QJsonObject&), bool reportsWasOpen)
{
	ControlCommand cmd;
	cmd.group = QStringLiteral("plugin");
	cmd.verb = QLatin1String(verb);
	cmd.id = cmd.group + QLatin1Char('.') + cmd.verb;
	cmd.description = description;
	QJsonObject args{
		{QStringLiteral("target"), control::stringProperty()},
		{QStringLiteral("plugin"), control::stringProperty()},
	};
	QJsonObject result{
		{QStringLiteral("target"), control::stringProperty()},
		{QStringLiteral("plugin"), control::stringProperty()},
		{QStringLiteral("name"), control::stringProperty()},
		{QStringLiteral("open"), control::booleanProperty()},
		{QStringLiteral("plugin_name"), control::stringProperty()},
	};
	if (reportsWasOpen) { result.insert(QStringLiteral("was_open"), control::booleanProperty()); }
	else
	{
		// Q050-522: plugin.editor_open's placement.
		args.insert(QStringLiteral("parent"), QJsonObject{{QStringLiteral("type"),
			QJsonArray{QStringLiteral("integer"), QStringLiteral("string"), QStringLiteral("null")}}});
		args.insert(QStringLiteral("on_top"), control::booleanProperty());
		insertPlacementSchema(&result);
		result.insert(QStringLiteral("window_system"), control::stringProperty());
	}
	cmd.argsSchema = control::objectSchema(args, {QStringLiteral("target"), QStringLiteral("plugin")});
	cmd.resultSchema = control::objectSchema(result);
	cmd.mutating = false;
	cmd.requiresDecl = QStringList{QStringLiteral("display")};
	cmd.handler = handler;
	registry.registerCommand(cmd);
}

} // namespace

void registerPluginEditorCommands(ControlRegistry& registry)
{
	registerOne(registry, "editor_open", QStringLiteral("Open a device's OWN editor - the plug-in's "
		"interface, not the host's generic knob view (which stays) - in a window of its own. 'target' "
		"is the track or channel (trk-<n>/ch-<n>) and 'plugin' the device on it (fx-<n>, or 'inst' for "
		"a track's instrument), as plugin.param_set names them. VST3 and CLAP plug-ins whose editor "
		"embeds in this platform's window (X11, a Windows HWND, a macOS NSView) open; a plug-in with no "
		"editor, one that cannot embed on this platform (the refusal names the platform and the window "
		"API), or one that can only float, refuses with the reason. On Linux editors embed only in X11 windows: on a "
		"Wayland desktop Zene runs through XWayland, and natively on Wayland (QT_QPA_PLATFORM=wayland, no XWayland) "
		"every editor refuses ('requires') with the reason. An editor already open is brought forward. "
		"Optional placement (Q050-522), for a front end in another process: 'parent' is a top-level window of that "
		"process by its native id on this engine's window system - on X11 the window id, as an integer or a string "
		"(\"0x1a00007\", decimal, or with the window system named: \"x11:0x1a00007\") - and the editor becomes a "
		"dialog-type window transient for it before it is shown, so the window manager keeps it above that window "
		"(focus still moves both ways); a parent that is not a window on this display is refused 'not_found', a "
		"window system with no such relation (anything but X11 today) 'requires'. 'on_top' keeps the editor above "
		"every window instead, the fallback where no parent can be given (a native-Wayland front end, macOS). With "
		"either, the reply adds 'window' (the editor's native id), 'parent', 'on_top' and 'window_system', and an editor "
		"already open with another placement is closed and reopened with this one. Without them the call is what it "
		"always was. Events: a subscribed connection receives {\"event\":\"plugin_editor\",\"kind\":\"opened\"|"
		"\"closed\",\"reason\",...} (events.subscribe). Needs a display (serve mode: zene --engine --editors); interface state, "
		"not project state: nothing is saved or journalled."), &editorOpen, false);
	registerOne(registry, "editor_close", QStringLiteral("Close a device's own editor window, if "
		"it has one open. 'was_open' says whether there was one; closing a closed editor is not an "
		"error. Needs a display; nothing is saved or journalled."), &editorClose, true);

	ControlCommand state;
	state.group = QStringLiteral("plugin");
	state.verb = QStringLiteral("editor_get_state");
	state.id = QStringLiteral("plugin.editor_get_state");
	state.description = QStringLiteral("Read-only (Q050-522): every plug-in editor window open in this process - "
		"'editors', each {target, plugin, name (the window title), window (its native id), parent (the window it is "
		"transient for, or null), on_top} in the order they opened - with 'window_system' (x11, windows, cocoa; the "
		"Qt platform when editors cannot embed there; none in a process with no GUI application) and "
		"'editors_available', false with the 'reason' when plugin.editor_open cannot open a window here (a headless "
		"instance, zene --engine without --editors or without a display, native Wayland). An editor the user closed "
		"from its own window is gone from the list at once, and a subscribed connection gets a plugin_editor event "
		"for it (reason 'window'). Answers on a headless instance too. Interface state: nothing is saved.");
	state.argsSchema = control::objectSchema({});
	QJsonObject entry{
		{QStringLiteral("target"), control::stringProperty()},
		{QStringLiteral("chain"), control::integerProperty()},  // an effect in a rack chain of a mixer channel
		{QStringLiteral("plugin"), control::stringProperty()},
		{QStringLiteral("name"), control::stringProperty()},
	};
	insertPlacementSchema(&entry);
	state.resultSchema = control::objectSchema({
		{QStringLiteral("window_system"), control::stringProperty()},
		{QStringLiteral("editors_available"), control::booleanProperty()},
		{QStringLiteral("reason"), control::stringProperty()},
		{QStringLiteral("editors"), editorList(entry)},
	});
	state.mutating = false;
	state.handler = &editorGetState;
	registry.registerCommand(state);
}

} // namespace lmms
