/*
 * ControlCommandsLayouts.cpp - saved layouts, panels in their own windows, the user's header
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

/*! 0.5.0 L13: WF-091 saved window layouts (window.layout_*), WF-092 a panel in a window of its
 *  own for a second monitor (window.detach / window.attach) and WF-116 the header's buttons
 *  (window.header_get / window.header_set). Layouts and the header are interface state kept
 *  in the config file (UiConfigStore: one undo step per write); applying a layout or moving a
 *  panel is interface state the shell persists itself, as window.set_view is.
 *  Design theme 22: the saved layouts are the user's personal library, and besides it each project
 *  can remember a layout of its own (window.layout_project_*, <workspace>: project state, one undo
 *  step per write), put back when the project opens (LayoutMenu::recallProjectLayout). A save says
 *  what it kept ('captures') and can refuse to replace ('replace' false: the menu's Save never
 *  overwrites silently, its Replace does it by name and asks first). While a project's own layout is on
 *  screen the personal one it replaced is put aside (Shell::setPersonalAside) and comes back with the next
 *  project that has none; applying a personal layout makes it the personal one ('project_layout_shown'). */

#include <QGuiApplication>
#include <QJsonArray>

#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "ControlWindowCommands.h"
#include "MainWindow.h"
#include "ProjectWorkspace.h"
#include "Shell.h"
#include "ShellChrome.h"
#include "UiConfigStore.h"

namespace lmms
{

using namespace control;

namespace
{

const QString LayoutsKey = QStringLiteral("shell.layouts");
const QString HeaderKey = QStringLiteral("header");
constexpr int MaxLayouts = 32;

gui::Shell* shell()
{
	gui::MainWindow* window = controlMainWindow();
	return window != nullptr ? window->shell() : nullptr;
}

QJsonObject savedLayouts()
{
	return gui::uistore::read(LayoutsKey).value(QStringLiteral("layouts")).toObject();
}

ControlResult storeLayouts(const QJsonObject& layouts, QJsonObject result, const gui::uistore::Inverse& inverse)
{
	return gui::uistore::write(LayoutsKey, {{QStringLiteral("layouts"), layouts}}, std::move(result), inverse, {});
}

//! Theme 22: what a saved layout holds, by the snapshot's own parts (view, panels, sizes, floating...).
QJsonArray capturesOf(const QJsonObject& snapshot)
{
	return QJsonArray::fromStringList(snapshot.keys());
}

const QString QtKind = QStringLiteral("qt");

/*! Rune lane 3 (D3): whose layout @a snapshot is. This window's own is its snapshot as it stands ("qt"); another front end's is
 *  {kind, data}, and the data means something to that front end only. */
QString kindOf(const QJsonObject& snapshot)
{
	return snapshot.value(QStringLiteral("kind")).toString(QtKind);
}

//! The layout to keep: the one @a args bring, or the one on screen; the refusal otherwise.
ControlResult layoutToKeep(const QJsonObject& args, gui::Shell* s, QJsonObject* snapshot)
{
	const QString kind = args.value(QStringLiteral("kind")).toString();
	if (args.contains(QStringLiteral("data")) || !kind.isEmpty())
	{
		if (kind.isEmpty() || kind == QtKind || !args.contains(QStringLiteral("data")))
		{
			return ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("a front end's layout is its own 'kind' (not \"qt\") and "
				"its 'data', both"));
		}
		*snapshot = {{QStringLiteral("kind"), kind}, {QStringLiteral("data"), args.value(QStringLiteral("data")).toObject()}};
		return ControlResult::success();
	}
	if (s == nullptr)
	{
		return ControlResult::failure(ControlErrorKind::Requires, QStringLiteral("this instance has no window whose layout could be saved: a "
			"front end gives its own as 'kind' and 'data'"));
	}
	*snapshot = s->snapshot();
	return ControlResult::success();
}

//! The refusal to put another front end's layout on this window.
ControlResult otherKind(const QJsonObject& snapshot)
{
	return ControlResult::failure(ControlErrorKind::Refused, QStringLiteral("this is a layout of the front end '%1', not of this window")
		.arg(kindOf(snapshot)));
}

//! Why @a name cannot be saved into @a layouts now, or empty: the limit, a name in use with 'replace' false, or one
//! that is another window's layout (the built-in one's or another front end's) unless 'replace' is given as true.
QString saveRefusal(const QJsonObject& layouts, const QString& name, const QString& kind, const QJsonValue& replace)
{
	if (layouts.contains(name))
	{
		const QString owner = kindOf(layouts.value(name).toObject());
		if (owner != kind && !replace.toBool(false))
		{
			return QStringLiteral("'%1' is a layout of another kind (\"%2\"): choose another name, or pass replace: true").arg(name, owner);
		}
		return replace.toBool(true) ? QString() : QStringLiteral("a layout named '%1' is saved already: choose another name, or replace it "
			"(Window Layouts > Replace)").arg(name);
	}
	return layouts.size() >= MaxLayouts ? QStringLiteral("at most %1 layouts are kept; remove one first").arg(MaxLayouts) : QString();
}

ControlResult saveLayout(const QJsonObject& args)
{
	gui::Shell* s = shell();
	QJsonObject snapshot;
	if (const ControlResult found = layoutToKeep(args, s, &snapshot); !found.ok) { return found; }
	const QString name = args.value(QStringLiteral("name")).toString().trimmed();
	if (name.isEmpty()) { return ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("a layout needs a name")); }
	QJsonObject layouts = savedLayouts();
	if (const QString why = saveRefusal(layouts, name, kindOf(snapshot), args.value(QStringLiteral("replace"))); !why.isEmpty())
	{
		return ControlResult::failure(ControlErrorKind::Refused, why);
	}
	const bool replaced = layouts.contains(name);
	layouts.insert(name, snapshot);
	// A replaced layout comes back through the recorded step (control.undo): layout_save would save the
	// layout on screen then, not the one replaced.
	const gui::uistore::Inverse inverse = replaced
		? gui::uistore::Inverse{QStringLiteral("control.undo"), {}}
		: gui::uistore::Inverse{QStringLiteral("window.layout_remove"), {{QStringLiteral("name"), name}}};
	return storeLayouts(layouts, {{QStringLiteral("name"), name}, {QStringLiteral("replaced"), replaced},
		{QStringLiteral("count"), layouts.size()}, {QStringLiteral("max_layouts"), MaxLayouts},
		{QStringLiteral("captures"), capturesOf(snapshot)}}, inverse);
}

//! Put @a snapshot on screen; window.get_state's view of the result plus @a extra.
ControlResult showSnapshot(gui::Shell* s, const QJsonObject& snapshot, const QJsonObject& extra)
{
	s->restoreSnapshot(snapshot);
	QJsonObject result = s->state();
	for (auto it = extra.begin(); it != extra.end(); ++it) { result.insert(it.key(), it.value()); }
	return ControlResult::success(result);
}

ControlResult applyLayout(const QJsonObject& args)
{
	gui::Shell* s = shell();
	if (s == nullptr) { return noInterface(QStringLiteral("window.layout_apply")); }
	const QString name = args.value(QStringLiteral("name")).toString().trimmed();
	const QJsonObject layouts = savedLayouts();
	if (!layouts.contains(name)) { return ControlResult::failure(ControlErrorKind::NotFound, QStringLiteral("no saved layout '%1'").arg(name)); }
	const QJsonObject snapshot = layouts.value(name).toObject();
	if (kindOf(snapshot) != QtKind) { return otherKind(snapshot); }
	gui::Shell::dropPersonalAside();  // theme 22: the user chose a personal layout; it is theirs now
	return showSnapshot(s, snapshot, {{QStringLiteral("name"), name}, {QStringLiteral("captures"), capturesOf(snapshot)}});
}

QJsonObject projectLayout()
{
	return ProjectWorkspace::instance().part(ProjectWorkspace::Part::Layout);
}

//! Rune lane 3 (D3): one saved layout as it was given, for the front end that puts it on screen.
ControlResult getLayout(const QJsonObject& args)
{
	const QString name = args.value(QStringLiteral("name")).toString().trimmed();
	const QJsonObject snapshot = name.isEmpty() ? projectLayout() : savedLayouts().value(name).toObject();
	if (snapshot.isEmpty())
	{
		return ControlResult::failure(ControlErrorKind::NotFound, name.isEmpty() ? QStringLiteral("this project remembers no layout")
			: QStringLiteral("no saved layout '%1'").arg(name));
	}
	const QString kind = kindOf(snapshot);
	return ControlResult::success({{QStringLiteral("name"), name}, {QStringLiteral("kind"), kind},
		{QStringLiteral("data"), kind == QtKind ? snapshot : snapshot.value(QStringLiteral("data")).toObject()}});
}

ControlResult listLayouts(const QJsonObject&)
{
	const QJsonObject layouts = savedLayouts();
	QJsonObject kinds;
	for (auto it = layouts.begin(); it != layouts.end(); ++it) { kinds.insert(it.key(), kindOf(it.value().toObject())); }
	return ControlResult::success({{QStringLiteral("layouts"), QJsonArray::fromStringList(layouts.keys())}, {QStringLiteral("kinds"), kinds},
		{QStringLiteral("project_layout_kind"), projectLayout().isEmpty() ? QString() : kindOf(projectLayout())},
		{QStringLiteral("max_layouts"), MaxLayouts}, {QStringLiteral("project_layout"), !projectLayout().isEmpty()},
		{QStringLiteral("project_layout_shown"), gui::Shell::personalAside()}});
}

//! window.layout_project_save: the layout on screen, remembered with the project.
ControlResult rememberLayout(const QJsonObject& args)
{
	gui::Shell* s = shell();
	QJsonObject snapshot;
	if (const ControlResult found = layoutToKeep(args, s, &snapshot); !found.ok) { return found; }
	const bool replaced = !projectLayout().isEmpty();
	QJsonObject result{{QStringLiteral("replaced"), replaced}, {QStringLiteral("captures"), capturesOf(snapshot)},
		{QStringLiteral("changed"), snapshot != projectLayout()}};
	if (snapshot == projectLayout()) { return ControlResult::success(result); }  // already remembered just so: no undo step
	// The step this writes is a layout step, so undoing (or redoing) it puts the project's layout BACK ON
	// SCREEN, not only in the project - the mechanism UiConfigStore::writeProject's own reason states.
	// An empty layout (the project kept none before this save) leaves the screen alone: the inverse named
	// for that case is window.layout_project_clear, and clearing a layout does not re-arrange the mixer.
	const auto apply = [s] {
		const QJsonObject doc = ProjectWorkspace::instance().part(ProjectWorkspace::Part::Layout);
		if (s == nullptr || doc.isEmpty() || kindOf(doc) != QtKind) { return; }
		if (doc != s->snapshot()) { s->restoreSnapshot(doc); }
	};
	return gui::uistore::writeProject(ProjectWorkspace::Part::Layout, snapshot, result, replaced
		? gui::uistore::Inverse{QStringLiteral("control.undo"), {}} : gui::uistore::Inverse{QStringLiteral("window.layout_project_clear"), {}}, apply);
}

ControlResult recallLayout(const QJsonObject&)
{
	gui::Shell* s = shell();
	if (s == nullptr) { return noInterface(QStringLiteral("window.layout_project_apply")); }
	if (projectLayout().isEmpty()) { return ControlResult::failure(ControlErrorKind::NotFound, QStringLiteral("this project remembers no layout")); }
	if (kindOf(projectLayout()) != QtKind) { return otherKind(projectLayout()); }
	s->setPersonalAside();  // theme 22: the personal layout comes back with the next project that has none
	return showSnapshot(s, projectLayout(), {{QStringLiteral("project"), true}, {QStringLiteral("captures"), capturesOf(projectLayout())}});
}

ControlResult forgetLayout(const QJsonObject&)
{
	if (projectLayout().isEmpty()) { return ControlResult::failure(ControlErrorKind::NotFound, QStringLiteral("this project remembers no layout")); }
	return gui::uistore::writeProject(ProjectWorkspace::Part::Layout, {}, {{QStringLiteral("cleared"), true}},
		{QStringLiteral("control.undo"), {}}, {});  // window.layout_project_save would remember the layout on screen, not this one
}

ControlResult removeLayout(const QJsonObject& args)
{
	const QString name = args.value(QStringLiteral("name")).toString().trimmed();
	QJsonObject layouts = savedLayouts();
	if (!layouts.contains(name)) { return ControlResult::failure(ControlErrorKind::NotFound, QStringLiteral("no saved layout '%1'").arg(name)); }
	layouts.remove(name);
	return storeLayouts(layouts, {{QStringLiteral("name"), name}, {QStringLiteral("count"), layouts.size()}},
		{QStringLiteral("control.undo"), {}});  // as a replace: layout_save could not bring the removed snapshot back
}

//! The refusal of a panel id that is none, naming the ids there are (window.get_state's).
ControlResult unknownPanel(const QString& panel)
{
	QStringList ids;
	for (const gui::ShellPanelSpec& spec : gui::ShellLayout::panels()) { ids << spec.id; }
	return ControlResult::failure(ControlErrorKind::NotFound, QStringLiteral("no panel '%1' (%2)").arg(panel, ids.join(QStringLiteral(", "))));
}

//! window.detach's 'screen' (-1 when not given, and for the -1 that asks for no screen); @a refusal is set when it
//! names no connected screen.
int screenArg(const QJsonObject& args, QString& refusal)
{
	if (!args.contains(QStringLiteral("screen"))) { return -1; }
	const QJsonValue value = args.value(QStringLiteral("screen"));
	if (value.toDouble() == -1) { return -1; }  // only the actual sentinel, not a failed integer conversion
	const int screen = value.toInt(-1);
	const int count = static_cast<int>(QGuiApplication::screens().size());
	if (screen < 0 || screen >= count)
	{
		// The schema's integer has no bounds (ControlSchema.cpp:50-53), so a value outside int's range converts to
		// -1 here: refuse it as the screen that was asked for, never as the -1 the conversion gives back.
		refusal = QStringLiteral("no screen %1: there are %2").arg(QString::number(value.toDouble(), 'f', 0)).arg(count);
	}
	return screen;
}

//! Float @a panel (a panel already floating stays so) and, with @a screen, move its window there; false with @a reason
//! when it could not float.
bool detachTo(gui::Shell* s, const QString& panel, int screen, bool* changed, QString* reason)
{
	*changed = s->detachPanel(panel, reason);
	if (!*changed && !s->isDetached(panel)) { return false; }
	if (screen >= 0) { s->moveFloatingToScreen(panel, screen); }
	return true;
}

ControlResult movePanel(const QJsonObject& args, bool detach)
{
	gui::Shell* s = shell();
	const QString id = detach ? QStringLiteral("window.detach") : QStringLiteral("window.attach");
	if (s == nullptr) { return noInterface(id); }
	const QString panel = args.value(QStringLiteral("panel")).toString();
	if (!gui::ShellLayout::isPanel(panel)) { return unknownPanel(panel); }
	QString refusal;
	const int screen = detach ? screenArg(args, refusal) : -1;
	if (!refusal.isEmpty()) { return ControlResult::failure(ControlErrorKind::InvalidArgs, refusal); }
	QString reason;
	bool done = false;
	if (!detach) { done = s->attachPanel(panel); }
	else if (!detachTo(s, panel, screen, &done, &reason)) { return ControlResult::failure(ControlErrorKind::Refused, reason); }
	return ControlResult::success({{QStringLiteral("panel"), panel}, {QStringLiteral("floating"), s->isDetached(panel)},
		{QStringLiteral("changed"), done}});
}

ControlResult headerState(const QJsonObject&)
{
	gui::Shell* s = shell();
	if (s == nullptr) { return noInterface(QStringLiteral("window.header_get")); }
	QJsonObject result = gui::uistore::read(HeaderKey);
	result.insert(QStringLiteral("buttons"), s->header()->buttons());
	return ControlResult::success(result);
}

//! Why @a value cannot be one of the header's added buttons, or empty: window.header_get's own form,
//! an object whose 'command' is a string ('label', when it has one, the text the button shows).
QString extraButtonProblem(const QJsonValue& value)
{
	if (!value.isObject()) { return QStringLiteral("each added header button is an object {'command', 'label'}"); }
	const QJsonObject button = value.toObject();
	if (!button.value(QStringLiteral("command")).isString())
	{
		return QStringLiteral("an added header button needs a 'command' naming a registry command");
	}
	const QJsonValue label = button.value(QStringLiteral("label"));
	if (!label.isUndefined() && !label.isString())
	{
		return QStringLiteral("an added header button's 'label' is the string it shows");
	}
	return QString();
}

//! Why @a args' 'hidden' and 'extra' cannot be stored, or empty: every hidden entry is a button name (a
//! string) and every added button is extraButtonProblem's form. A choice that is not a button name hides
//! or adds nothing, so it would sit in the config file having no effect.
QString headerChoicesProblem(const QJsonObject& args)
{
	for (const QJsonValue& name : args.value(QStringLiteral("hidden")).toArray())
	{
		if (!name.isString()) { return QStringLiteral("'hidden' holds a value that is not a button name"); }
	}
	for (const QJsonValue& value : args.value(QStringLiteral("extra")).toArray())
	{
		if (const QString why = extraButtonProblem(value); !why.isEmpty()) { return why; }
	}
	return QString();
}

ControlResult setHeader(const QJsonObject& args)
{
	gui::Shell* s = shell();
	if (s == nullptr) { return noInterface(QStringLiteral("window.header_set")); }
	if (const QString why = headerChoicesProblem(args); !why.isEmpty())
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs, why);
	}
	for (const QJsonValue& value : args.value(QStringLiteral("extra")).toArray())
	{
		const QString command = value.toObject().value(QStringLiteral("command")).toString();
		const ControlCommand* found = ControlRegistry::instance()->command(command);
		if (found == nullptr)
		{
			return ControlResult::failure(ControlErrorKind::NotFound, QStringLiteral("no command '%1' for a header button").arg(command));
		}
		// A click runs the command with no arguments (dispatchShellCommand), so one that needs some would only ever fail.
		if (!found->argsSchema.value(QStringLiteral("required")).toArray().isEmpty())
		{
			return ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("'%1' needs arguments, and a header button "
				"runs its command with none").arg(command));
		}
	}
	const QJsonObject previous = gui::uistore::read(HeaderKey);
	QJsonObject doc = previous;
	for (const char* key : {"hidden", "extra"})
	{
		if (args.contains(QLatin1String(key))) { doc.insert(QLatin1String(key), args.value(QLatin1String(key))); }
	}
	QPointer<gui::Shell> guarded(s);
	return gui::uistore::write(HeaderKey, doc, doc,
		{QStringLiteral("window.header_set"), {{QStringLiteral("hidden"), previous.value(QStringLiteral("hidden")).toArray()},
			{QStringLiteral("extra"), previous.value(QStringLiteral("extra")).toArray()}}},
		[guarded] { if (!guarded.isNull()) { guarded->header()->customise(gui::uistore::read(HeaderKey)); } });
}

void add(ControlRegistry& registry, const char* verb, const QString& description, const QJsonObject& args,
	const QJsonObject& result, bool mutating, std::function<ControlResult(const QJsonObject&)> handler)
{
	ControlCommand cmd = guiCommand("window", verb);
	cmd.description = description;
	cmd.argsSchema = args;
	cmd.resultSchema = result;
	cmd.mutating = mutating;
	cmd.handler = std::move(handler);
	registry.registerCommand(cmd);
}

} // namespace

//! Theme 22: the layout each project remembers, beside the personal library.
void registerProjectLayoutCommands(ControlRegistry& registry)
{
	ProjectWorkspace::instance();  // registers the section before any project loads
	const QJsonObject given = objectSchema({{QStringLiteral("kind"), stringProperty()}, {QStringLiteral("data"), objectProperty()}});
	add(registry, "layout_project_save", QStringLiteral("Remember the window layout on screen with the project (the same parts "
		"window.layout_save keeps: 'captures' lists them), replacing the one it remembered ('replaced'). Saved with the project "
		"and put back when it opens; one undo step ('changed' false, and no step, when it remembered just this one). A front end "
		"in another process gives its own layout as 'kind' and 'data', as in window.layout_save."),
		given, objectSchema({{QStringLiteral("replaced"), booleanProperty()}, {QStringLiteral("captures"), arrayProperty()},
		{QStringLiteral("changed"), booleanProperty()}}), true, rememberLayout);
	add(registry, "layout_project_apply", QStringLiteral("Put back the layout the project remembers; answers window.get_state's "
		"view of the result and the parts it put back ('captures'). The personal layout on screen before is put aside and comes "
		"back when a project without a layout of its own opens, a new project starts, or at the next start "
		"(window.layout_list's 'project_layout_shown'). Interface state: not recorded. Refused NotFound when it remembers none."),
		objectSchema({}),
		objectProperty(), false, recallLayout);
	add(registry, "layout_project_clear", QStringLiteral("Forget the layout the project remembers (the personal layouts are "
		"kept). One undo step; refused NotFound when it remembers none."), objectSchema({}),
		objectSchema({{QStringLiteral("cleared"), booleanProperty()}}), true, forgetLayout);
}

void registerLayoutCommands(ControlRegistry& registry)
{
	const QJsonObject named = objectSchema({{QStringLiteral("name"), stringProperty()}}, {QStringLiteral("name")});
	const QJsonObject panel = objectSchema({{QStringLiteral("panel"), stringProperty()}}, {QStringLiteral("panel")});
	add(registry, "layout_save", QStringLiteral("Save the window layout - the view, the open, pinned and floating panels and "
		"the splitter sizes ('captures' lists the parts kept) - under 'name' in the personal library, replacing one of that "
		"name ('replaced') unless 'replace' is false, when a name in use is refused; a layout of another 'kind' is replaced only with 'replace' true. At most 32 are kept ('max_layouts'), in "
		"the config file; one undo step. A front end in another process gives its own layout as 'kind' (its name) and 'data' (an "
		"object only it reads); without them it is the layout of this instance's window."), objectSchema({{QStringLiteral("name"), stringProperty()},
		{QStringLiteral("replace"), booleanProperty()}, {QStringLiteral("kind"), stringProperty()}, {QStringLiteral("data"), objectProperty()}}, {QStringLiteral("name")}), objectSchema({{QStringLiteral("name"), stringProperty()},
		{QStringLiteral("replaced"), booleanProperty()}, {QStringLiteral("count"), integerProperty()},
		{QStringLiteral("max_layouts"), integerProperty()}, {QStringLiteral("captures"), arrayProperty()}}), true, saveLayout);
	add(registry, "layout_apply", QStringLiteral("Switch to the saved layout 'name'; answers window.get_state's view "
		"of the result and the parts it put back ('captures'). It becomes the personal layout: one a project's layout had put "
		"aside is dropped. Interface state, as window.set_view is: not recorded."), named, objectProperty(), false, applyLayout);
	add(registry, "layout_list", QStringLiteral("The personal library's layout names, its limit, whether the project "
		"remembers a layout of its own ('project_layout', window.layout_project_*), and whether a project's layout is on "
		"screen with the personal one put aside ('project_layout_shown'). 'kinds' says whose each layout is (name -> \"qt\" for the "
		"built-in window's, else the front end's 'kind'), and 'project_layout_kind' the project's."), objectSchema({}),
		objectSchema({{QStringLiteral("layouts"), arrayProperty()}, {QStringLiteral("max_layouts"), integerProperty()},
		{QStringLiteral("kinds"), objectProperty()}, {QStringLiteral("project_layout_kind"), stringProperty()},
		{QStringLiteral("project_layout"), booleanProperty()}, {QStringLiteral("project_layout_shown"), booleanProperty()}}),
		false, listLayouts);
	add(registry, "layout_get", QStringLiteral("One saved layout as it was given: its 'kind' and 'data'. 'name' is one of "
		"window.layout_list's; without it, the layout the project remembers. A front end asked to apply a layout reads it here."),
		objectSchema({{QStringLiteral("name"), stringProperty()}}), objectSchema({{QStringLiteral("name"), stringProperty()},
		{QStringLiteral("kind"), stringProperty()}, {QStringLiteral("data"), objectProperty()}}), false, getLayout);
	add(registry, "layout_remove", QStringLiteral("Forget the saved layout 'name'. One undo step."), named,
		objectSchema({{QStringLiteral("name"), stringProperty()}, {QStringLiteral("count"), integerProperty()}}), true, removeLayout);
	registerProjectLayoutCommands(registry);
	const QJsonObject moved = objectSchema({{QStringLiteral("panel"), stringProperty()},
		{QStringLiteral("floating"), booleanProperty()}, {QStringLiteral("changed"), booleanProperty()}});
	add(registry, "detach", QStringLiteral("Show shell panel 'panel' (window.get_state's panel ids) in a window of its "
		"own - one that can sit on a second monitor; it stays there whatever view is chosen until window.attach or "
		"its window is closed. With 'screen' (an index into the connected screens, 0 = the first) its window moves "
		"onto that screen, also when it already floats. Interface state: not recorded."),
		objectSchema({{QStringLiteral("panel"), stringProperty()}, {QStringLiteral("screen"), integerProperty()}}, {QStringLiteral("panel")}),
		moved, false,
		[](const QJsonObject& args) { return movePanel(args, true); });
	add(registry, "attach", QStringLiteral("Put a panel shown in its own window (window.detach) back in the shell."),
		panel, moved, false, [](const QJsonObject& args) { return movePanel(args, false); });
	add(registry, "header_get", QStringLiteral("The header's buttons - name, text, command, shown or not - and the "
		"user's choices (hidden names, extra command buttons)."), objectSchema({}), objectProperty(), false, headerState);
	add(registry, "header_set", QStringLiteral("Customise the header: 'hidden' lists button names to hide (the rest "
		"show), 'extra' adds buttons that run registry commands ([{command, label}], commands that need no arguments). A field not given is kept. "
		"Kept in the config file; one undo step."), objectSchema({{QStringLiteral("hidden"), arrayProperty()},
		{QStringLiteral("extra"), arrayProperty()}}), objectProperty(), true, setHeader);
}

} // namespace lmms
