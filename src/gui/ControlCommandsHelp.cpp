/*
 * ControlCommandsHelp.cpp - app.help, app.tours, app.tour and window.appearance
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
/*! 0.5.0 L14: help and access on the spine.
 *  - app.help (WF-136) opens the manual - at a topic - or the command reference (HelpCenter.h), and (design
 *    theme 21) with 'context' the focused control's help above the manual at its section (HelpTasks.h);
 *  - app.tours / app.tour (WF-140) list the guided tours and start one;
 *  - window.appearance (WF-130 / WF-131, W3 WF-118, 0.5.0 UX themes 17 and 23) sets the one interface zoom, the
 *    palette, accessible mode and the workspace (standard or touch) (Appearance.h), from the next start; a change
 *    is one undo step, as settings.set's. */

#include <QApplication>
#include <QJsonArray>
#include <QWhatsThis>

#include "Appearance.h"
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "ControlWindowCommands.h"
#include "GuiApplication.h"
#include "HelpCenter.h"
#include "HelpTasks.h"
#include "MainWindow.h"

namespace lmms
{

using namespace control;

namespace
{

//! The manual's sections (its <h2 id>s, data/manual/index.html): the topics app.help opens it at.
const QStringList& manualTopics()
{
	return gui::help::topics();
}

//! Q050-323: the manual's quick-start task anchors (its <h3 id="task-...">s), in manual order.
const QStringList& manualTasks()
{
	static const QStringList tasks{QStringLiteral("task-first-beat"), QStringLiteral("task-arrange-clips"),
		QStringLiteral("task-edit-notes"), QStringLiteral("task-instrument-effect"), QStringLiteral("task-record-comp"),
		QStringLiteral("task-mix-export"), QStringLiteral("task-launch-cells"), QStringLiteral("task-save-share"),
		QStringLiteral("task-agent-script"), QStringLiteral("task-customise-look"), QStringLiteral("task-access-keyboard")};
	return tasks;
}

//! Design theme 21: help for the control with the keyboard focus, no hovering needed - the manual opened at its
//! section with what the control is and does above it.
ControlResult contextHelp()
{
	const QJsonObject context = gui::help::contextHelp(QApplication::focusWidget());
	gui::HelpCenter::showHelp(context.value(QStringLiteral("topic")).toString())->showContext(context);
	return ControlResult::success({{QStringLiteral("open"), true}, {QStringLiteral("context"), context}});
}

ControlResult help(const QJsonObject& args)
{
	// The Help Center is a window of the interface: a served engine with editors has a display but no interface.
	if (controlMainWindow() == nullptr) { return noInterface(QStringLiteral("app.help")); }
	if (args.value(QStringLiteral("context")).toBool()) { return contextHelp(); }
	if (args.value(QStringLiteral("whats_this")).toBool())
	{
		QWhatsThis::enterWhatsThisMode();  // 0.5.0 L14: the next click on a control shows its full description
		return ControlResult::success({{QStringLiteral("whats_this"), true}});
	}
	const QString topic = args.value(QStringLiteral("topic")).toString();
	// A misspelt topic would open the manual at its top and still answer "open".
	if (!topic.isEmpty() && !manualTopics().contains(topic) && !manualTasks().contains(topic))
	{
		return ControlResult::failure(ControlErrorKind::NotFound, QStringLiteral("the manual has no topic '%1' (%2)")
			.arg(topic, manualTopics().join(QStringLiteral(", "))));
	}
	gui::HelpCenter* centre = gui::HelpCenter::showHelp(topic, args.value(QStringLiteral("reference")).toBool());
	if (const QString query = args.value(QStringLiteral("query")).toString(); !query.isEmpty()) { centre->findCommand(query); }
	return ControlResult::success({{QStringLiteral("open"), true}});
}

ControlResult tours(const QJsonObject&) { return ControlResult::success({{QStringLiteral("tours"), gui::GuidedTour::tours()}}); }

//! Rune lane 3 (D17): a tour's steps, for a front end that shows them itself.
ControlResult tourSteps(const QJsonObject& args)
{
	const QString name = args.value(QStringLiteral("name")).toString();
	QString error;
	const QJsonObject tour = gui::GuidedTour::tour(name, &error);
	if (tour.isEmpty()) { return ControlResult::failure(ControlErrorKind::NotFound, error); }
	QJsonArray steps;
	for (const QJsonValue& value : tour.value(QStringLiteral("steps")).toArray())
	{
		const QJsonObject step = value.toObject();
		QJsonObject row;
		for (const char* field : {"title", "text", "target", "panel"})  // each a string in every step, empty when the file has none
		{
			row.insert(QLatin1String(field), step.value(QLatin1String(field)).toString());
		}
		steps.append(row);
	}
	return ControlResult::success({{QStringLiteral("name"), name}, {QStringLiteral("title"), tour.value(QStringLiteral("title")).toString()},
		{QStringLiteral("steps"), steps}, {QStringLiteral("count"), steps.size()}});
}

ControlResult tour(const QJsonObject& args)
{
	QString error;
	QWidget* window = gui::getGUI() != nullptr ? gui::getGUI()->mainWindow() : nullptr;
	if (window == nullptr) { return noInterface(QStringLiteral("app.tour")); }  // a tour walks the main window
	gui::GuidedTour* started = gui::GuidedTour::start(args.value(QStringLiteral("name")).toString(), window, &error);
	if (started == nullptr) { return ControlResult::failure(ControlErrorKind::NotFound, error); }
	return ControlResult::success({{QStringLiteral("name"), args.value(QStringLiteral("name"))}, {QStringLiteral("steps"), started->stepCount()}});
}

//! The appearance @a args ask for, on top of @a next: 'scale' is the one zoom, and the old 'font_scale' asks for that zoom
//! when 'scale' is not given; 'accessible' switches accessible mode, and the old 'density' does when it is not given;
//! 'workspace' picks the standard or touch workspace.
appearance::Options requestedAppearance(const QJsonObject& args, appearance::Options next)
{
	const QJsonValue zoom = args.contains(QStringLiteral("scale")) ? args.value(QStringLiteral("scale")) : args.value(QStringLiteral("font_scale"));
	next.scale = zoom.toDouble(next.scale);
	next.palette = args.value(QStringLiteral("palette")).toString(next.palette);
	if (args.contains(QStringLiteral("accessible"))) { next.accessible = args.value(QStringLiteral("accessible")).toBool(); }
	else if (args.contains(QStringLiteral("density"))) { next.accessible = appearance::densityIsAccessible(args.value(QStringLiteral("density")).toString()); }
	next.workspace = args.value(QStringLiteral("workspace")).toString(next.workspace);
	return next;
}

//! Whether @a after differs from @a before in the workspace alone (it applies at once; the rest apply from the next start).
bool onlyTheWorkspaceChanged(const appearance::Options& before, appearance::Options after)
{
	after.workspace = before.workspace;
	return after == before;
}

ControlResult appearanceCommand(const QJsonObject& args)
{
	const appearance::Options before = appearance::options();
	const appearance::Options after = requestedAppearance(args, before);
	const bool changed = after.scale != before.scale || after.palette != before.palette || after.accessible != before.accessible
		|| after.workspace != before.workspace;
	if (changed)
	{
		appearance::setOptions(after);
		addUndoStep([before]() { appearance::setOptions(before); }, [after]() { appearance::setOptions(after); });
		// theme 20: says when the change takes effect - unless only the workspace changed, which applies at once
		if (!onlyTheWorkspaceChanged(before, after)) { appearance::noticeAppliesNextStart(); }
	}
	return ControlResult::success(appearance::toJson(appearance::options()));
}

void add(ControlRegistry& registry, const char* id, const QString& description, const QJsonObject& args, bool mutating, bool display,
	ControlResult (*handler)(const QJsonObject&))
{
	ControlCommand cmd;
	cmd.id = QLatin1String(id);
	const int dot = cmd.id.indexOf(QLatin1Char('.'));
	cmd.group = cmd.id.left(dot);
	cmd.verb = cmd.id.mid(dot + 1);
	cmd.description = description;
	cmd.argsSchema = args;
	cmd.resultSchema = objectProperty();
	cmd.mutating = mutating;
	cmd.requiresEngine = false;
	if (display) { cmd.requiresDecl = QStringList{QStringLiteral("display")}; }
	cmd.handler = handler;
	registry.registerCommand(cmd);
}

} // namespace

void registerHelpCommands(ControlRegistry& registry)
{
	add(registry, "app.help", QStringLiteral("Open the manual inside the application - at 'topic' (%1) or at a quick-start task (%2) - or, with 'reference', "
		"the command reference: every command with "
		"its description and arguments, built from the registry and grouped by the manual's sections, found by 'query' when "
		"given (a name, a task, a shortcut or a word) - or, with 'whats_this', "
		"What's This? mode: the next click on a control shows its full description - or, with 'context' (F1), help for the "
		"control with the keyboard focus, needing no hover: the manual at its section with what the control is, the "
		"command it runs by name and its shortcut ('context' in the reply). Interface state.")
		.arg(manualTopics().join(QStringLiteral(", ")), manualTasks().join(QStringLiteral(", "))),
		objectSchema({{QStringLiteral("topic"), stringProperty()}, {QStringLiteral("reference"), booleanProperty()},
			{QStringLiteral("whats_this"), booleanProperty()}, {QStringLiteral("context"), booleanProperty()},
			{QStringLiteral("query"), stringProperty()}}), false, true, help);
	add(registry, "app.tours", QStringLiteral("The guided tours there are: each one's name, title and step count."),
		objectSchema({}), false, false, tours);
	add(registry, "app.tour_get", QStringLiteral("One guided tour ('name', as app.tours lists it) for a front end that shows it "
		"itself: each step's 'title' and 'text', the 'target' it points at (a control's id; empty for none) and the 'panel' to show "
		"first. Reads only; app.tour plays it in the interface."),
		objectSchema({{QStringLiteral("name"), stringProperty()}}, {QStringLiteral("name")}), false, false, tourSteps);
	add(registry, "app.tour", QStringLiteral("Start a guided tour ('name', as app.tours lists it): each step points at a part of the "
		"window - showing its panel first when it is hidden - with Back, Next and Close. Interface state."),
		objectSchema({{QStringLiteral("name"), stringProperty()}}, {QStringLiteral("name")}), false, true, tour);
	add(registry, "window.appearance", QStringLiteral("How the interface looks: 'scale' (0.5..3), the one "
		"interface zoom - text, icons and controls scale together; an explicit QT_SCALE_FACTOR still wins - 'palette' (dark, "
		"high_contrast - text at 7:1 on every surface - or light), 'accessible', accessible mode: larger click targets, "
		"strong focus rings, the high-contrast palette and reduced motion - these three apply from the next start - and "
		"'workspace' (standard or touch), which applies at once, with no restart: the touch workspace holds the launcher's "
		"cells, scene and stop buttons to at least 44 x 44 Qt logical pixels at 100% zoom, and the open launcher is re-sized "
		"when it changes ('workspace_applies' is \"now\"). "
		"Kept for older callers: 'font_scale' sets the zoom "
		"when 'scale' is not given, and 'density' sets accessible mode (standard off; comfortable or touch on) when "
		"'accessible' is not given - it does not choose the workspace. A field left out keeps its value; none reads them. "
		"A preference in the config file; a change is one undo step."),
		objectSchema({{QStringLiteral("scale"), numberProperty()}, {QStringLiteral("palette"), enumProperty(appearance::paletteNames())},
			{QStringLiteral("accessible"), booleanProperty()}, {QStringLiteral("workspace"), enumProperty(appearance::workspaceNames())},
			{QStringLiteral("font_scale"), numberProperty()},
			{QStringLiteral("density"), enumProperty(appearance::densityNames())}}), true, false, appearanceCommand);
}

} // namespace lmms
