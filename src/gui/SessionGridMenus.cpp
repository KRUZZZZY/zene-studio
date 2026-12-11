/*
 * SessionGridMenus.cpp - the clip launcher's context menus: cells, scenes and the grid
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

#include "SessionGridMenus.h"
#include "SessionGridView.h"

#include <algorithm>

#include <QMenu>
#include <QToolButton>

#include <QJsonArray>

#include "CommandForm.h"
#include "FollowActionEditor.h"
#include "ControlRegistry.h"
#include "GuiApplication.h"
#include "MainWindow.h"
#include "Song.h"
#include "Engine.h"

namespace lmms::gui::SessionGridMenus
{

namespace
{

QJsonObject cellArgs(int track, int scene)
{
	return {{QStringLiteral("track"), track}, {QStringLiteral("scene"), scene}};
}

CommandCall call(const QString& id, const QJsonObject& fixed, const QString& title, bool ask = true)
{
	return CommandCall{id, fixed, {}, title, ask};
}

//! WF-054: put a pattern into the cell by name (session.pattern_list), not by its number. It sets the cell's
//! clip and launches nothing, so the entry says Set, not Play.
void addPatternPicker(QMenu* menu, const QJsonObject& where, const QString& title)
{
	QMenu* patterns = menu->addMenu(QObject::tr("Set Pattern"));
	const QJsonArray listed = ControlRegistry::instance()->invoke(QStringLiteral("session.pattern_list")).result
		.value(QStringLiteral("patterns")).toArray();
	for (const QJsonValue& value : listed)
	{
		const QJsonObject pattern = value.toObject();
		const QString name = pattern.value(QStringLiteral("name")).toString();
		QJsonObject args = where;
		args.insert(QStringLiteral("type"), QStringLiteral("midi"));
		args.insert(QStringLiteral("pattern"), pattern.value(QStringLiteral("pattern")));
		args.insert(QStringLiteral("name"), name);
		addCommandAction(patterns, name.isEmpty() ? QObject::tr("Pattern %1").arg(pattern.value(QStringLiteral("pattern")).toInt() + 1) : name,
			QStringLiteral("session.set_slot"), [args, title] { return call(QStringLiteral("session.set_slot"), args, title, false); });
	}
	patterns->setEnabled(!listed.isEmpty());
}

//! WF-071: a step through the setlist. It opens another project, so unsaved work is asked about first, as every
//! other way of opening a project asks (MainWindow::mayChangeProject); session.setlist_go itself has nobody to ask.
void addSongStep(QMenu* menu, const QString& label, const QString& to)
{
	QAction* step = menu->addAction(label);
	step->setProperty("controlCommand", QStringLiteral("session.setlist_go"));
	step->setEnabled(ControlRegistry::instance()->hasCommand(QStringLiteral("session.setlist_go")));
	QObject::connect(step, &QAction::triggered, menu, [menu, to] {
		// The same end-of-set check PerformView::stepSong makes before it asks: past either end there is nothing to open.
		const QJsonObject setlist = ControlRegistry::instance()->invoke(QStringLiteral("session.setlist")).result;
		const int target = setlist.value(QStringLiteral("index")).toInt(-1) + (to == QLatin1String("previous") ? -1 : 1);
		if (target < 0 || target >= setlist.value(QStringLiteral("items")).toArray().size()) { return; }
		MainWindow* window = getGUI() != nullptr ? getGUI()->mainWindow() : nullptr;
		if (window != nullptr && !window->mayChangeProject(true)) { return; }
		// Parented past every QMenu, as addCommandAction does: a message must outlive the menu.
		QWidget* host = menu;
		while (qobject_cast<QMenu*>(host) != nullptr) { host = host->parentWidget(); }
		runCommand(host, call(QStringLiteral("session.setlist_go"), {{QStringLiteral("to"), to}}, QString(), false));
	});
}

//! WF-055: record the column's input into this cell (an empty one), for as long as it plays or for some bars, and
//! drop a take in hand. The two record entries carry "recordTake" so the grid knows to land what they start.
void addRecordEntries(QMenu* menu, const QJsonObject& where, const QString& title, bool empty)
{
	const bool idle = ControlRegistry::instance()->invoke(QStringLiteral("session.record_slot_status")).result
		.value(QStringLiteral("state")).toString() == QLatin1String("idle");
	QAction* record = addCommandAction(menu, QObject::tr("Record Audio Into Cell"), QStringLiteral("session.record_slot"),
		[where, title] { return call(QStringLiteral("session.record_slot"), where, title, false); });
	//! One timed entry: a form for session.record_slot with @a defaults filled (the length, and the MIDI clock when synced).
	const auto timed = [&](const QString& label, const QJsonObject& defaults) {
		return addCommandAction(menu, label, QStringLiteral("session.record_slot"), [where, title, defaults] {
			CommandCall form = call(QStringLiteral("session.record_slot"), where, title);
			form.defaults = defaults;
			return form;
		});
	};
	QAction* bars = timed(QObject::tr("Record Audio for Bars..."), {{QStringLiteral("bars"), 1}});
	QAction* steps = timed(QObject::tr("Record Audio for Steps..."), {{QStringLiteral("steps"), 16}});
	// Q050-277: the MIDI clock master starts and stops an external synth at the take's own boundaries.
	QAction* clockBars = timed(QObject::tr("Record Bars with MIDI Clock Start/Stop..."),
		{{QStringLiteral("bars"), 1}, {QStringLiteral("clock_sync"), true}});
	QAction* clockSteps = timed(QObject::tr("Record Steps with MIDI Clock Start/Stop..."),
		{{QStringLiteral("steps"), 16}, {QStringLiteral("clock_sync"), true}});
	for (QAction* action : {record, bars, steps, clockBars, clockSteps})
	{
		action->setProperty("recordTake", true);
		action->setEnabled(action->isEnabled() && empty && idle);
	}
	QAction* cancel = addCommandAction(menu, QObject::tr("Cancel Recording"), QStringLiteral("session.record_slot"), [where, title] {
		QJsonObject args = where;
		args.insert(QStringLiteral("cancel"), true);
		return call(QStringLiteral("session.record_slot"), args, title, false);
	});
	cancel->setEnabled(cancel->isEnabled() && !idle);
}

//! Q050-493: an audio cell's playback - gain, transpose, detune, loop region, tempo warp and RAM mode, every one of
//! session.set_slot's playback fields - from its menu, through session.set_slot as an agent sets them (one undo step
//! each). The form starts at the cell's current values, so Run with one field changed changes that field alone.
void addPlaybackEntries(QMenu* menu, const QJsonObject& where, const QJsonObject& slot, const QString& title)
{
	static const char* const keys[] = {"gain_db", "transpose", "detune", "loop_start", "loop_length", "warp", "warp_bpm", "ram"};
	const QString id = QStringLiteral("session.set_slot");
	QMenu* playback = menu->addMenu(QObject::tr("Playback and Warp"));
	addCommandAction(playback, QObject::tr("Gain, Pitch, Loop and Warp..."), id, [id, where, slot, title] {
		CommandCall edit = call(id, where, title);
		for (const char* key : keys)
		{
			const QString name = QLatin1String(key);
			if (slot.contains(name)) { edit.defaults.insert(name, slot.value(name)); }
		}
		return edit;
	});
	const auto set = [id, where, title] { return call(id, where, title); };
	addCommandChoices(playback, QObject::tr("Warp to Song Tempo"), id, QStringLiteral("warp"), set);
	addCommandChoices(playback, QObject::tr("RAM Mode"), id, QStringLiteral("ram"), set);
	playback->addSeparator();
	addCommandAction(playback, QObject::tr("Reset Gain, Pitch, Loop and Warp"), id, [id, where, title] {
		QJsonObject reset = where;
		reset.insert(QStringLiteral("gain_db"), 0.0);
		reset.insert(QStringLiteral("transpose"), 0);
		reset.insert(QStringLiteral("detune"), 0);
		reset.insert(QStringLiteral("loop_start"), 0);
		reset.insert(QStringLiteral("loop_length"), 0);
		reset.insert(QStringLiteral("warp"), false);
		return call(id, reset, title, false);
	});
}

/*! gui-1203: the arguments "Edit Cell..." starts a cell's form at - what the cell holds now, so Run with
 *  one field changed changes that field alone. A cell's state always reports `pattern` (session.get_state),
 *  and an audio or empty cell reports -1 for "no pattern"; session.set_slot takes a pattern id of 0 or
 *  more, so carrying that -1 into the form refused every unrelated edit (the finding's -6 dB gain) before
 *  the command was dispatched. A field the form does not carry is not sent, which is what "no pattern" is. */
QJsonObject cellEditDefaults(const QJsonObject& slot)
{
	QJsonObject defaults;
	for (const char* key : {"type", "name", "mode", "quantisation", "pattern", "source", "legato"})
	{
		const QString name = QLatin1String(key);
		if (!slot.contains(name)) { continue; }
		const QJsonValue value = slot.value(name);
		if (name == QLatin1String("pattern") && value.toInt() < 0) { continue; }
		defaults.insert(name, value);
	}
	return defaults;
}

} // namespace

//! WF-061: an entry opening the follow-action editor on @a chain, written back through @a command.
void chainEntry(QMenu* menu, const QString& command, const QJsonObject& where, const QJsonArray& chain, const QString& title)
{
	QAction* edit = menu->addAction(QObject::tr("Follow Action Chain..."));
	edit->setProperty("controlCommand", command);
	QObject::connect(edit, &QAction::triggered, menu, [menu, command, where, chain, title] {
		(new FollowActionEditor(command, where, chain, title, menu->parentWidget()))->show();
	});
}

void populateCell(QMenu* menu, int track, int scene, const QJsonObject& slot)
{
	const QJsonObject where = cellArgs(track, scene);
	const QString title = QObject::tr("Track %1, scene %2").arg(track + 1).arg(scene + 1);
	addCommandAction(menu, QObject::tr("Edit Cell..."), QStringLiteral("session.set_slot"), [where, slot, title] {
		CommandCall edit = call(QStringLiteral("session.set_slot"), where, title);
		edit.defaults = cellEditDefaults(slot);
		return edit;
	});
	addPatternPicker(menu, where, title);
	addCommandAction(menu, QObject::tr("Audio File..."), QStringLiteral("session.set_slot"), [where, title] {
		QJsonObject audio = where;
		audio.insert(QStringLiteral("type"), QStringLiteral("audio"));
		return call(QStringLiteral("session.set_slot"), audio, title);
	});
	if (slot.value(QStringLiteral("type")).toString() == QLatin1String("audio")) { addPlaybackEntries(menu, where, slot, title); }
	// Q050-273.1: the cell's audio into the shared library, through the same browser.save_clip an arrangement
	// clip's Save to Library uses - the command form comes up with the cell's own name filled in. Only a
	// populated AUDIO cell gets the entry: an empty cell has nothing to save, and a MIDI cell's pattern notes
	// are stage 2 (the command refuses one by name, so a menu entry that always refused would be a dead item).
	if (slot.value(QStringLiteral("type")).toString() == QLatin1String("audio") && !slot.isEmpty())
	{
		addCommandAction(menu, QObject::tr("Save to Library..."), QStringLiteral("browser.save_clip"), [where, slot, title] {
			CommandCall save = call(QStringLiteral("browser.save_clip"), where, title);
			const QString name = slot.value(QStringLiteral("name")).toString();
			if (!name.isEmpty()) { save.defaults.insert(QStringLiteral("name"), name); }
			return save;
		});
	}
	addRecordEntries(menu, where, title, slot.isEmpty());  // WF-055
	const auto set = [where, title] { return call(QStringLiteral("session.set_slot"), where, title); };
	addCommandChoices(menu, QObject::tr("Launch Mode"), QStringLiteral("session.set_slot"), QStringLiteral("mode"), set);
	addCommandChoices(menu, QObject::tr("Launch Quantisation"), QStringLiteral("session.set_slot"),
		QStringLiteral("quantisation"), set);
	menu->addSeparator();
	addCommandChoices(menu, QObject::tr("Follow Actions"), QStringLiteral("session.follow_set"), QStringLiteral("enabled"),
		[where, title] { return call(QStringLiteral("session.follow_set"), where, title); });
	chainEntry(menu, QStringLiteral("session.set_slot"), where, slot.value(QStringLiteral("follow_actions")).toArray(), title);  // WF-061
	addCommandAction(menu, QObject::tr("Jump To..."), QStringLiteral("session.jump_slot"), [where, title] {  // WF-070
		CommandCall jump = call(QStringLiteral("session.jump_slot"), where, title);
		jump.defaults.insert(QStringLiteral("position_ticks"), 0);
		return jump;
	});
	menu->addSeparator();
	QAction* clear = addCommandAction(menu, QObject::tr("Clear Cell"), QStringLiteral("session.clear_slot"),
		[where, title] { return call(QStringLiteral("session.clear_slot"), where, title, false); });
	clear->setEnabled(clear->isEnabled() && !slot.isEmpty());
}

void populateScene(QMenu* menu, int scene, const QJsonObject& sceneState)
{
	const QJsonObject where{{QStringLiteral("scene"), scene}};
	const QString title = QObject::tr("Scene %1").arg(scene + 1);
	addCommandAction(menu, QObject::tr("Edit Scene..."), QStringLiteral("session.set_scene"), [where, sceneState, title] {
		CommandCall edit = call(QStringLiteral("session.set_scene"), where, title);
		edit.defaults.insert(QStringLiteral("name"), sceneState.value(QStringLiteral("name")));
		edit.defaults.insert(QStringLiteral("color"), sceneState.value(QStringLiteral("color")));
		// A supplied tempo or metre switches its override ON: pre-fill one only while it is
		// already on, so editing the name alone never turns an override back on.
		if (sceneState.value(QStringLiteral("tempo_enabled")).toBool())
		{
			edit.defaults.insert(QStringLiteral("tempo"), sceneState.value(QStringLiteral("tempo")));
		}
		if (sceneState.value(QStringLiteral("timesig_enabled")).toBool())
		{
			edit.defaults.insert(QStringLiteral("timesig_numerator"), sceneState.value(QStringLiteral("numerator")));
			edit.defaults.insert(QStringLiteral("timesig_denominator"), sceneState.value(QStringLiteral("denominator")));
		}
		return edit;
	});
	const auto off = [where, title](const char* key) {
		QJsonObject args = where;
		args.insert(QLatin1String(key), false);
		return call(QStringLiteral("session.set_scene"), args, title, false);
	};
	addCommandAction(menu, QObject::tr("Tempo Override Off"), QStringLiteral("session.set_scene"),
		[off] { return off("tempo_override"); })->setEnabled(sceneState.value(QStringLiteral("tempo_enabled")).toBool());
	addCommandAction(menu, QObject::tr("Metre Override Off"), QStringLiteral("session.set_scene"),
		[off] { return off("timesig_override"); })->setEnabled(sceneState.value(QStringLiteral("timesig_enabled")).toBool());
	chainEntry(menu, QStringLiteral("session.set_scene"), where, sceneState.value(QStringLiteral("follow_actions")).toArray(), title);  // WF-061
	addCommandAction(menu, QObject::tr("Play Scenes in Order..."), QStringLiteral("session.set_playlist"), [scene, title] {  // WF-067
		CommandCall playlist = call(QStringLiteral("session.set_playlist"), {}, title);
		const int last = std::max(0, Engine::getSong()->sessionModel().sceneCount() - 1);
		playlist.defaults = {{QStringLiteral("scenes"), scene < last ? QJsonArray{scene, scene + 1} : QJsonArray{scene}}, {QStringLiteral("loop"), false}};
		return playlist;
	});
	addCommandAction(menu, QObject::tr("Launch a Folder's Cells Here..."), QStringLiteral("session.launch_group"),  // WF-064
		[where, title] { return call(QStringLiteral("session.launch_group"), where, title); });
	menu->addSeparator();
	addCommandAction(menu, QObject::tr("Launch Scene"), QStringLiteral("session.launch_scene"),
		[where, title] { return call(QStringLiteral("session.launch_scene"), where, title, false); });
}

void populateSubScenes(QMenu* menu, int scene, const QJsonArray& subScenes, const QJsonObject& selection)
{
	QMenu* sub = menu->addMenu(QObject::tr("Sub-scenes"));
	const int picked = selection.value(QStringLiteral("tracks")).toArray().size();
	const QString title = QObject::tr("Sub-scene");
	QAction* make = addCommandAction(sub, QObject::tr("Make a Sub-scene From the Selection"), QStringLiteral("session.subscene_create"),
		[selection, title] { return call(QStringLiteral("session.subscene_create"), selection, title, false); });
	make->setEnabled(make->isEnabled() && picked > 0);
	make->setToolTip(picked > 0 ? QObject::tr("Scene %1, %n track(s); rename it after", nullptr, picked).arg(selection.value(QStringLiteral("scene")).toInt() + 1)
		: QObject::tr("Ctrl+click the cells of one scene first"));
	sub->setToolTipsVisible(true);
	for (const QJsonValue& value : subScenes)
	{
		const QJsonObject one = value.toObject();
		if (scene < 0 || one.value(QStringLiteral("scene")).toInt() != scene) { continue; }
		const QJsonObject which{{QStringLiteral("subscene"), one.value(QStringLiteral("subscene"))}};
		const QString name = one.value(QStringLiteral("name")).toString();
		sub->addSeparator();
		addCommandAction(sub, QObject::tr("Launch %1").arg(name), QStringLiteral("session.subscene_launch"),
			[which, name] { return call(QStringLiteral("session.subscene_launch"), which, name, false); });
		addCommandAction(sub, QObject::tr("Rename %1...").arg(name), QStringLiteral("session.subscene_rename"), [which, name] {
			CommandCall rename = call(QStringLiteral("session.subscene_rename"), which, name);
			rename.defaults.insert(QStringLiteral("name"), name);
			return rename;
		});
		addCommandAction(sub, QObject::tr("Delete %1").arg(name), QStringLiteral("session.subscene_delete"),
			[which, name] { return call(QStringLiteral("session.subscene_delete"), which, name, false); });
	}
}

void populateGrid(QMenu* menu, int tracks, int scenes)
{
	addCommandAction(menu, QObject::tr("Grid Size..."), QStringLiteral("session.set_grid"), [tracks, scenes] {
		CommandCall size = call(QStringLiteral("session.set_grid"), {}, QObject::tr("Grid Size"));
		size.defaults = {{QStringLiteral("tracks"), std::max(tracks, 1)}, {QStringLiteral("scenes"), std::max(scenes, 1)}};
		// gui-1129: a person's dialog, titled Grid Size - its id is a wire detail, not a name to read.
		size.showCommandId = false;
		return size;
	});
	addCommandChoices(menu, QObject::tr("Launch Quantisation"), QStringLiteral("session.set_quantisation"),
		QStringLiteral("quantisation"), [] { return call(QStringLiteral("session.set_quantisation"), {}, QString()); });
	addCommandChoices(menu, QObject::tr("Follow Actions"), QStringLiteral("session.set_follow_actions"),
		QStringLiteral("enabled"), [] { return call(QStringLiteral("session.set_follow_actions"), {}, QString()); });
	menu->addSeparator();
	addCommandAction(menu, QObject::tr("Capture Playing Cells to a Scene"), QStringLiteral("session.capture_scene"),  // WF-068
		[] { return call(QStringLiteral("session.capture_scene"), {}, QString(), false); });
	// WF-071: the setlist - projects to play through.
	addCommandAction(menu, QObject::tr("Setlist..."), QStringLiteral("session.setlist"),
		[] { return call(QStringLiteral("session.setlist"), {}, QObject::tr("Setlist")); });
	addSongStep(menu, QObject::tr("Next Song"), QStringLiteral("next"));
	addSongStep(menu, QObject::tr("Previous Song"), QStringLiteral("previous"));
}

} // namespace lmms::gui::SessionGridMenus

namespace lmms::gui
{

void SessionGridView::showMenu(QToolButton* button, const QPoint& global)
{
	QMenu menu(this);
	populateMenu(&menu, button);
	if (!menu.isEmpty()) { menu.exec(global); }
	refresh();
}


void SessionGridView::populateMenu(QMenu* menu, QToolButton* button) const
{
	const auto cell = std::find(m_cells.begin(), m_cells.end(), button);
	const auto scene = std::find(m_sceneButtons.begin(), m_sceneButtons.end(), button);
	if (button != nullptr && cell != m_cells.end())
	{
		const int index = static_cast<int>(cell - m_cells.begin());
		const int track = index / m_scenes;
		const int row = index % m_scenes;
		SessionGridMenus::populateCell(menu, track, row, slotAt(track, row));
		for (QAction* action : menu->actions())  // WF-055: a take this grid starts, it lands
		{
			if (action->property("recordTake").toBool()) { connect(action, &QAction::triggered, this, [this] { m_landTake = true; }); }
		}
		SessionGridMenus::populateSubScenes(menu, -1, m_subScenes, selection());  // WF-064
	}
	else if (button != nullptr && scene != m_sceneButtons.end())
	{
		const int row = static_cast<int>(scene - m_sceneButtons.begin());
		SessionGridMenus::populateScene(menu, row, m_sceneStates.at(row).toObject());
		SessionGridMenus::populateSubScenes(menu, row, m_subScenes, selection());  // WF-064
	}
	else { SessionGridMenus::populateGrid(menu, m_gridTracks, m_gridScenes); }
}


} // namespace lmms::gui
