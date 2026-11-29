/*
 * ControlInterfaceRequirement.cpp - which commands need the main window (see ControlInterfaceRequirement.h).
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

#include "ControlInterfaceRequirement.h"

#include <QSet>

#include "ControlRegistry.h"
#include "UnattendedRun.h"

namespace lmms::control
{

namespace
{

/*! Every command whose handler answers `requires` when the process has no main window: the ids the GUI layer
 *  passes to noInterface() / noArranger(), and the few that spell the same refusal themselves. They declared no
 *  requirement, so a client could not tell from control.commands_list that serve mode refuses them (Rune W1, W6).
 *  tests/control-rune-engine-gaps.py's interface-declared check scans src/gui for those refusals and fails on
 *  an id missing here. */
const QSet<QString>& interfaceCommands()
{
	static const QSet<QString> ids{
		QStringLiteral("app.about"),
		QStringLiteral("app.help"),
		QStringLiteral("app.online_help"),
		QStringLiteral("app.tour"),
		QStringLiteral("arrangement.fit_tracks"),
		QStringLiteral("arrangement.nudge"),
		QStringLiteral("arrangement.scroll"),
		QStringLiteral("arrangement.set_tool"),
		QStringLiteral("arrangement.zoom"),
		QStringLiteral("arrangement.zoom_back"),
		QStringLiteral("arrangement.zoom_forward"),
		QStringLiteral("arrangement.zoom_toggle"),
		QStringLiteral("automation.editor_mode"),
		QStringLiteral("collab.show_panel"),
		QStringLiteral("plugin.selected_editor_open"),
		QStringLiteral("plugin.selected_load"),
		QStringLiteral("shortcuts.export"),
		QStringLiteral("shortcuts.import"),
		QStringLiteral("shortcuts.list"),
		QStringLiteral("shortcuts.preset_apply"),
		QStringLiteral("shortcuts.reset"),
		QStringLiteral("shortcuts.set"),
		QStringLiteral("task.show"),
		QStringLiteral("video.window_show"),
		QStringLiteral("window.accessibility_report"),
		QStringLiteral("window.ask"),
		QStringLiteral("window.attach"),
		QStringLiteral("window.attach_all"),
		QStringLiteral("window.command_palette"),
		QStringLiteral("window.detach"),
		QStringLiteral("window.detach_all"),
		QStringLiteral("window.focus_panel"),
		QStringLiteral("window.fullscreen"),
		QStringLiteral("window.get_state"),
		QStringLiteral("window.header_get"),
		QStringLiteral("window.header_set"),
		QStringLiteral("window.input_meters"),
		QStringLiteral("window.large_clock"),
		QStringLiteral("window.layout_apply"),
		QStringLiteral("window.layout_project_apply"),
		QStringLiteral("window.layout_project_save"),
		QStringLiteral("window.layout_save"),
		QStringLiteral("window.livecode"),
		QStringLiteral("window.mixer_zones"),
		QStringLiteral("window.modulators"),
		QStringLiteral("window.note_editor_set"),
		QStringLiteral("window.phase_scope"),
		QStringLiteral("window.pin"),
		QStringLiteral("window.progression"),
		QStringLiteral("window.sample_editor"),
		QStringLiteral("window.screenshot"),
		QStringLiteral("window.select"),
		QStringLiteral("window.settings"),
		QStringLiteral("window.set_view"),
		QStringLiteral("window.shortcuts"),
		QStringLiteral("window.start_hub"),
		QStringLiteral("window.stay_on_top"),
		QStringLiteral("window.step_grid"),
		QStringLiteral("window.tempo_map"),
		QStringLiteral("window.tidy"),
		QStringLiteral("window.toggle"),
		QStringLiteral("window.tool_menu"),
		QStringLiteral("window.tuner"),
		QStringLiteral("window.undo_history"),
		QStringLiteral("window.update_check"),
		QStringLiteral("window.update_download_page"),
		QStringLiteral("window.whats_new"),
	};
	return ids;
}

} // namespace

void declareInterfaceRequirementOn(ControlCommand* command)
{
	if (!interfaceCommands().contains(command->id) || command->requiresDecl.contains(InterfaceRequirement)) { return; }
	command->requiresDecl.append(InterfaceRequirement);
}

bool interfaceAvailable()
{
	return !isEngineServe();
}

} // namespace lmms::control
