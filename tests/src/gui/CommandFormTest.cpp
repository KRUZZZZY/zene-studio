/*
 * CommandFormTest.cpp - the schema-built command form, its dispatcher and the list dialog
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

/*! The 0.5.0 W1 interface spine, over fake commands (no engine):
 *  - CommandForm builds one typed field per schema property, leaves fixed arguments out of the
 *    fields and in the call, omits an empty optional field, refuses a missing required one or
 *    text of the wrong type before running, and keeps a refusal on screen;
 *  - runCommand dispatches at once when nothing is left to ask, otherwise opens the form;
 *  - addCommandChoices offers every enum value (On/Off for a boolean) and each runs the command;
 *  - CommandListDialog shows the rows a list command answers - one level down too - and a row
 *    action maps the row's fields onto another command's arguments;
 *  - 0.5.0 themes 4 and 5: labels with units, bounds and blank guidance, worded choices, comma lists,
 *    raw JSON only under Advanced, input and output paths told apart, the answer shown, and a command
 *    that cannot be undone flagged. */

#include <QtTest>

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonObject>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QList>
#include <QMenu>
#include <QMenuBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QToolButton>

#include "CommandForm.h"
#include "CommandFormFields.h"
#include "CommandMetadata.h"
#include "CommandListDialog.h"
#include "CommandLists.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "LibraryCommandMenus.h"
#include "ListTable.h"
#include "MenuBarExtras.h"
#include "MenuTestSupport.h"
#include "RecordLaunchMenus.h"
#include "RenameDialog.h"
#include "SessionGridMenus.h"
#include "ShortcutMap.h"
#include "Song.h"
#include "Track.h"
#include "WorkspaceMenus.h"

using namespace lmms;
using namespace lmms::gui;
using lmms::test::menuAction;

namespace
{

QJsonObject g_lastArgs;
int g_fixedRuns = 0;

QJsonObject prop(const char* type)
{
	return QJsonObject{{QStringLiteral("type"), QLatin1String(type)}};
}

QJsonObject boundedIntegerList()
{
	QJsonObject item = prop("integer");
	item.insert(QStringLiteral("minimum"), 1);
	item.insert(QStringLiteral("maximum"), 10);
	QJsonObject list = prop("array");
	list.insert(QStringLiteral("items"), item);
	list.insert(QStringLiteral("minItems"), 1);
	list.insert(QStringLiteral("maxItems"), 3);
	return list;
}

void add(const char* id, const QJsonObject& properties, const QJsonArray& required,
	std::function<ControlResult(const QJsonObject&)> handler, bool mutating = false)
{
	ControlCommand cmd;
	cmd.mutating = mutating;
	cmd.id = QLatin1String(id);
	cmd.group = cmd.id.section(QLatin1Char('.'), 0, 0);
	cmd.verb = cmd.id.section(QLatin1Char('.'), 1);
	cmd.description = QStringLiteral("A fake for the command form test. It does nothing else.");
	cmd.argsSchema = QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
		{QStringLiteral("properties"), properties}, {QStringLiteral("required"), required}};
	cmd.resultSchema = prop("object");
	cmd.requiresEngine = false;
	cmd.handler = std::move(handler);
	if (!ControlRegistry::instance()->hasCommand(cmd.id)) { ControlRegistry::instance()->registerCommand(cmd); }  // a real one stays
}

void registerFakes()
{
	QJsonObject count = prop("integer");
	count.insert(QStringLiteral("minimum"), 1);
	count.insert(QStringLiteral("maximum"), 9);
	QJsonObject mode = prop("string");
	mode.insert(QStringLiteral("enum"), QJsonArray{QStringLiteral("a"), QStringLiteral("b")});
	QJsonObject nullableMode = prop("string");
	nullableMode.insert(QStringLiteral("enum"),
		QJsonArray{QStringLiteral("a"), QJsonValue(QJsonValue::Null), QStringLiteral("b")});
	add("formtest.nullable", {{QStringLiteral("choice"), nullableMode}}, {},
		[](const QJsonObject& args) { g_lastArgs = args; return ControlResult::success(); });
	add("formtest.echo", {{QStringLiteral("name"), prop("string")}, {QStringLiteral("count"), count},
		{QStringLiteral("ratio"), prop("number")}, {QStringLiteral("loud"), prop("boolean")},
		{QStringLiteral("mode"), mode}, {QStringLiteral("items"), prop("array")}, {QStringLiteral("track"), prop("string")}},
		{QStringLiteral("name")}, [](const QJsonObject& args) {
			g_lastArgs = args;
			if (args.value(QStringLiteral("name")).toString() == QStringLiteral("bad"))
			{
				return ControlResult::failure(ControlErrorKind::Refused, QStringLiteral("bad name"));
			}
			return ControlResult::success(args);
		});
	add("formtest.fixed_only", {{QStringLiteral("track"), prop("string")}}, {QStringLiteral("track")},
		[](const QJsonObject&) { ++g_fixedRuns; return ControlResult::success(); });
	add("formtest.list", {}, {}, [](const QJsonObject&) {
		// gui-1201: beside the plain fields, a measured load as the sweep saw it (a float widened to a double), a
		// whole percentage, a count and a plain number - the shapes the Track Manager's columns take.
		const QJsonArray rows{QJsonObject{{QStringLiteral("id"), QStringLiteral("r1")}, {QStringLiteral("n"), 1},
				{QStringLiteral("cpu_percent"), 0.1151963472366333}, {QStringLiteral("ratio"), 0.123456789},
				{QStringLiteral("devices"), 3}},
			QJsonObject{{QStringLiteral("id"), QStringLiteral("r2")}, {QStringLiteral("n"), 2},
				{QStringLiteral("cpu_percent"), 1.0}, {QStringLiteral("ratio"), 0.5}, {QStringLiteral("devices"), 0}}};
		const QJsonArray groups{QJsonObject{{QStringLiteral("id"), QStringLiteral("g")},
			{QStringLiteral("items"), QJsonArray{QJsonObject{{QStringLiteral("k"), 1}}, QJsonObject{{QStringLiteral("k"), 2}}}}}};
		return ControlResult::success({{QStringLiteral("rows"), rows}, {QStringLiteral("groups"), groups}, {QStringLiteral("total"), 2},
			{QStringLiteral("engine_percent"), 0.1151963472366333}});
	});
	QJsonObject keys = prop("string");
	keys.insert(QStringLiteral("format"), QStringLiteral("keys"));
	add("formtest.editors", {{QStringLiteral("keys"), keys}, {QStringLiteral("file"), prop("string")},
		{QStringLiteral("out_dir"), prop("string")}, {QStringLiteral("color"), prop("string")}}, {},
		[](const QJsonObject& args) { g_lastArgs = args; return ControlResult::success(); });
	add("formtest.take", {{QStringLiteral("item"), prop("string")}}, {QStringLiteral("item")}, [](const QJsonObject& args) {
		g_lastArgs = args;
		return ControlResult::success();
	});
	QJsonObject gain = prop("number");
	gain.insert(QStringLiteral("minimum"), -60);
	gain.insert(QStringLiteral("maximum"), 6);
	QJsonObject snap = prop("string");
	snap.insert(QStringLiteral("enum"), QJsonArray{QStringLiteral("to_grid"), QStringLiteral("off")});
	QJsonObject names = prop("array");
	names.insert(QStringLiteral("items"), prop("string"));
	add("formtest.units", {{QStringLiteral("level"), prop("integer")}, {QStringLiteral("snap"), snap},
		{QStringLiteral("names"), names}, {QStringLiteral("gain_db"), gain}}, {QStringLiteral("gain_db")},
		[](const QJsonObject& args) { g_lastArgs = args; return ControlResult::success({{QStringLiteral("gain_db"), -3}}); }, true);
	// A real id the reversibility table classes irreversible, registered as a fake: the flag comes from the table.
	add("safestart.clear", {{QStringLiteral("note"), prop("string")}}, {}, [](const QJsonObject&) { return ControlResult::success(); }, true);
}

//! Whether @a widget sits inside the form's Advanced section.
bool underAdvanced(const QWidget* widget)
{
	for (const QWidget* at = widget; at != nullptr; at = at->parentWidget())
	{
		if (at->objectName() == QStringLiteral("commandFormAdvanced")) { return true; }
	}
	return false;
}

//! Keep a picture of @a widget when ZENE_FORM_SHOT names a folder: the GUI proof of what a test drove.
//! Without the variable there is no picture to keep, and nothing to check.
bool saveFormShot(QWidget& widget, const QString& name)
{
	const QString folder = qEnvironmentVariable("ZENE_FORM_SHOT");
	if (folder.isEmpty()) { return true; }
	if (!QDir().mkpath(folder)) { return false; }
	widget.resize(560, 480);
	widget.show();
	return widget.grab().save(QDir(folder).filePath(name));
}

CommandCall echo(QJsonObject fixed = {}, bool ask = true)
{
	return CommandCall{QStringLiteral("formtest.echo"), std::move(fixed), {}, QString(), ask};
}

//! @a percent as the "Label: value" line a reply's reading shows for a percentage field (cluster gui-1201).
QString percentLine(double percent)
{
	return resultSummary({{QStringLiteral("engine_percent"), percent}});
}

//! The text of the form's about line, and of the id it keeps at the foot (theme 4).
QString aboutOf(const CommandForm* form)
{
	auto* about = form->findChild<QLabel*>(QStringLiteral("commandFormAbout"));
	return about != nullptr ? about->text() : QString();
}

QString footnoteOf(const CommandForm* form)
{
	auto* id = form->findChild<QLabel*>(QStringLiteral("commandFormId"));
	return id != nullptr ? id->text() : QString();
}

//! The command forms on screen now: a menu action opens one, shown and WA_DeleteOnClose.
QSet<QWidget*> shownForms()
{
	QSet<QWidget*> out;
	for (QWidget* widget : QApplication::topLevelWidgets())
	{
		if (qobject_cast<CommandForm*>(widget) != nullptr && widget->isVisible()) { out.insert(widget); }
	}
	return out;
}

//! The form @a action opened: the command form that was not on screen before it ran, or nullptr.
CommandForm* formOpenedBy(QAction* action)
{
	const QSet<QWidget*> before = shownForms();
	action->trigger();
	CommandForm* opened = nullptr;
	for (QWidget* widget : QApplication::topLevelWidgets())
	{
		auto* form = qobject_cast<CommandForm*>(widget);
		if (form != nullptr && form->isVisible() && !before.contains(widget)) { opened = form; }
	}
	return opened;
}

//! Every command id @a menu offers, its submenus included: the `controlCommand` property each entry carries.
void collectCommands(const QMenu* menu, QStringList* ids)
{
	for (QAction* action : menu->actions())
	{
		if (action->menu() != nullptr) { collectCommands(action->menu(), ids); continue; }
		const QString id = action->property("controlCommand").toString();
		if (!id.isEmpty() && !ids->contains(id)) { ids->append(id); }
	}
}

//! Whether @a text still has a snake_case word a person would trip over (a dotted id or a path is not one).
bool hasSnakeWord(const QString& text)
{
	static const QRegularExpression snake(
		QStringLiteral("(?<![\\w./])[a-z][a-z0-9]*(?:_[a-z0-9]+)+(?![\\w/])"));
	return snake.match(text).hasMatch();
}

//! The control-API terms a person's form still shows (cluster gui-1201, UX T03): the command id at its
//! foot or in a label, and in its instructions the id of the command it runs, the wire word for a flag,
//! a catalogue position, a C++ scope, an empty call or a code span. Empty for a form that reads as prose.
QStringList wireTermsOf(const CommandForm* form)
{
	QStringList found;
	if (!footnoteOf(form).isEmpty()) { found.append(QStringLiteral("the foot shows '%1'").arg(footnoteOf(form))); }
	for (const QLabel* label : form->findChildren<QLabel*>())
	{
		if (label->text().contains(QStringLiteral("plugin.selected_load"))) { found.append(label->text()); }
	}
	const QString about = aboutOf(form);
	for (const char* term : {"plugin.load", "plugin.selected_load", "reversible", "dev-", "::", "()"})
	{
		if (about.contains(QLatin1String(term))) { found.append(QStringLiteral("'%1' in the instructions").arg(QLatin1String(term))); }
	}
	if (about.contains(QLatin1Char('`'))) { found.append(QStringLiteral("a code span in the instructions")); }
	if (hasSnakeWord(about)) { found.append(QStringLiteral("a snake_case word in the instructions")); }
	return found;
}

//! The control-API terms a MIDI clock form still shows (cluster gui-1201-session-c, UX T03): the id at its foot or
//! in a label, and in its instructions a dotted command id, a documentation path, a wire error kind, a code span
//! or a snake_case word. Empty for a form that reads as prose.
QStringList clockWireTermsOf(const CommandForm* form, const QString& id)
{
	QStringList found;
	if (!footnoteOf(form).isEmpty()) { found.append(QStringLiteral("the foot shows '%1'").arg(footnoteOf(form))); }
	for (const QLabel* label : form->findChildren<QLabel*>())
	{
		if (label->text().contains(id)) { found.append(label->text()); }
	}
	const QString about = aboutOf(form);
	for (const char* term : {"clock.", "midi.", "control.", "docs/", ".md", "invalid_args", "audio thread", "`"})
	{
		if (about.contains(QLatin1String(term))) { found.append(QStringLiteral("'%1' in the instructions").arg(QLatin1String(term))); }
	}
	if (hasSnakeWord(about)) { found.append(QStringLiteral("a snake_case word in the instructions")); }
	return found;
}

//! The product's Window menu, installed the way the shell installs it (WorkspaceMenus.cpp installWorkspaceMenus, run
//! over a bar that already holds the Help menu it goes before), or nullptr when it did not appear.
QMenu* workspaceWindowMenu(QMenuBar* bar)
{
	bar->addMenu(QStringLiteral("Help"));
	installWorkspaceMenus(bar);
	for (QAction* top : bar->actions())
	{
		if (top->menu() != nullptr && top->menu()->objectName() == QStringLiteral("workspaceMenu")) { return top->menu(); }
	}
	return nullptr;
}

//! One entry of the product's Window or Customise menus and the command it names in words.
struct WordedEntry
{
	QStringList path;  //!< the submenu labels to walk, the entry's own label last
	QString id;
};

//! The Window and Customise entries WorkspaceMenus.cpp builds with its `run` helper that ask a question: the seven
//! whose command takes an argument the entry does not fix, so each opens its form (cluster gui-1202).
QList<WordedEntry> wordedWorkspaceEntries()
{
	return {
		{{QStringLiteral("Save Memory Location...")}, QStringLiteral("location.save")},
		{{QStringLiteral("Save the Selection...")}, QStringLiteral("selection.save")},
		{{QStringLiteral("Theme"), QStringLiteral("Export Theme...")}, QStringLiteral("theme.export")},
		{{QStringLiteral("Theme"), QStringLiteral("Import Theme...")}, QStringLiteral("theme.import")},
		{{QStringLiteral("Settings"), QStringLiteral("Find a Setting...")}, QStringLiteral("settings.search")},
		{{QStringLiteral("Settings"), QStringLiteral("Back Up to a File...")}, QStringLiteral("settings.export")},
		{{QStringLiteral("Settings"), QStringLiteral("Restore from a File...")}, QStringLiteral("settings.import")},
	};
}

//! The entry at @a path under @a window, else under @a customise - the two menus the helper fills.
QAction* workspaceEntry(QMenu* window, QMenu* customise, const QStringList& path)
{
	QAction* action = menuAction(window, path);
	return action != nullptr ? action : menuAction(customise, path);
}

//! What is wrong with the form @a action opened for @a id - its title, or any label in it, printing the raw id - or
//! empty when the entry's own words are all it says. The form is closed either way.
QString rawIdLeak(QAction* action, const QString& id)
{
	CommandForm* form = formOpenedBy(action);
	if (form == nullptr) { return QStringLiteral("the entry opened no form"); }
	QStringList problems;
	if (form->windowTitle().contains(id)) { problems.append(QStringLiteral("the title says '%1'").arg(form->windowTitle())); }
	for (const QLabel* label : form->findChildren<QLabel*>())
	{
		if (label->text().contains(id)) { problems.append(label->text()); }
	}
	form->close();
	return problems.join(QStringLiteral(" | "));
}

//! The Record and the Launcher menu RecordLaunchMenus.cpp installs (object names recordMenu, launcherMenu),
//! found the way the shell's bar holds them: as the top-level menus it was given.
QList<QMenu*> recordLaunchMenus(QMenuBar* bar)
{
	installRecordLaunchMenus(bar);
	QList<QMenu*> out;
	for (QAction* top : bar->actions())
	{
		QMenu* menu = top->menu();
		if (menu != nullptr && (menu->objectName() == QStringLiteral("recordMenu")
			|| menu->objectName() == QStringLiteral("launcherMenu"))) { out.append(menu); }
	}
	return out;
}

//! The entry at @a path under whichever of @a menus holds it, or nullptr.
QAction* menuEntryIn(const QList<QMenu*>& menus, const QStringList& path)
{
	for (QMenu* menu : menus)
	{
		if (QAction* action = menuAction(menu, path)) { return action; }
	}
	return nullptr;
}

//! The Record and Launcher entries RecordLaunchMenus.cpp builds with its `run` helper that ask a question: each
//! names its command in words and each opens that command's form (cluster gui-1202).
QList<WordedEntry> wordedRecordLaunchEntries()
{
	return {
		{{QStringLiteral("Count-In and Pre-Roll...")}, QStringLiteral("transport.record_options")},
		{{QStringLiteral("Metronome Sound and Level...")}, QStringLiteral("transport.metronome_options")},
		{{QStringLiteral("Record From the Master or a Channel...")}, QStringLiteral("record.route_source")},
		{{QStringLiteral("Record What I Played Into a Cell...")}, QStringLiteral("session.capture_to_slot")},
		{{QStringLiteral("Controller"), QStringLiteral("Connect...")}, QStringLiteral("session.bindings_connect")},
		{{QStringLiteral("Controller"), QStringLiteral("Bind the Next Note...")}, QStringLiteral("session.bind_learn")},
		{{QStringLiteral("Controller"), QStringLiteral("Bind a Note...")}, QStringLiteral("session.bind")},
		{{QStringLiteral("Controller"), QStringLiteral("Unbind a Note...")}, QStringLiteral("session.unbind")},
		{{QStringLiteral("Controller"), QStringLiteral("Bind a Command to a Note or Control Change...")},
			QStringLiteral("session.bind_command")},
		{{QStringLiteral("Controller"), QStringLiteral("Unbind a Command...")}, QStringLiteral("session.unbind_command")},
	};
}

//! A sample track called `<b>Muted</b>` in a project of its own: a name the project's data holds and the fixed row
//! of a form for that track shows back (cluster new-p15-298). Null only when the track could not be made.
Track* trackNamedForTheFixedRow()
{
	if (Engine::getSong() == nullptr) { Engine::init(true); }
	Engine::getSong()->clearProject();
	Track* track = Track::create(Track::Type::Sample, Engine::getSong());
	if (track != nullptr) { track->setName(QStringLiteral("<b>Muted</b>")); }
	return track;
}

} // namespace

class CommandFormTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase() { registerFakes(); }
	void cleanupTestCase() { if (Engine::getSong() != nullptr) { Engine::destroy(); } }

	void closingRenameDialogRestoresUnconfirmedText()
	{
		QString name = QStringLiteral("Original name");
		RenameDialog dialog(name);
		QLineEdit* editor = dialog.findChild<QLineEdit*>();
		QVERIFY(editor != nullptr);
		dialog.show();
		editor->setText(QStringLiteral("Unconfirmed name"));
		QCOMPARE(editor->text(), QStringLiteral("Unconfirmed name"));
		QVERIFY(dialog.close());
		QCOMPARE(name, QStringLiteral("Original name"));
	}

	void fieldsFollowTheSchemaAndLeaveFixedOut()
	{
		CommandForm form(echo({{QStringLiteral("track"), QStringLiteral("trk-1")}}));
		const QStringList fields = form.fields();
		QCOMPARE(fields.size(), 6);
		QVERIFY(!fields.contains(QStringLiteral("track")));
		QVERIFY(fields.contains(QStringLiteral("name")) && fields.contains(QStringLiteral("items")));
		QVERIFY(form.findChild<QWidget*>(QStringLiteral("fixed:track")) != nullptr);
	}

	void collectTypesEachFieldAndOmitsTheEmptyOnes()
	{
		CommandForm form(echo({{QStringLiteral("track"), QStringLiteral("trk-1")}}));
		QVERIFY(form.setField(QStringLiteral("name"), QStringLiteral("x")));
		QJsonObject args;
		QString error;
		QVERIFY2(form.collect(&args, &error), qPrintable(error));
		QCOMPARE(args, (QJsonObject{{QStringLiteral("track"), QStringLiteral("trk-1")}, {QStringLiteral("name"), QStringLiteral("x")}}));

		QVERIFY(form.setField(QStringLiteral("count"), 3));
		QVERIFY(form.setField(QStringLiteral("ratio"), 0.5));
		QVERIFY(form.setField(QStringLiteral("loud"), true));
		QVERIFY(form.setField(QStringLiteral("mode"), QStringLiteral("b")));
		QVERIFY(form.setField(QStringLiteral("items"), QJsonArray{1, 2}));
		QVERIFY2(!form.setField(QStringLiteral("mode"), QStringLiteral("z")), "an enum field took a value outside it");
		QVERIFY(!form.setField(QStringLiteral("nope"), 1));
		QVERIFY2(form.collect(&args, &error), qPrintable(error));
		QCOMPARE(args.value(QStringLiteral("count")).toInt(), 3);
		QCOMPARE(args.value(QStringLiteral("ratio")).toDouble(), 0.5);
		QCOMPARE(args.value(QStringLiteral("loud")).toBool(), true);
		QCOMPARE(args.value(QStringLiteral("mode")).toString(), QStringLiteral("b"));
		QCOMPARE(args.value(QStringLiteral("items")).toArray(), (QJsonArray{1, 2}));
	}

	//! A number written with setField() comes back as the number given, not rounded to six digits.
	void aNumberWrittenToAFieldIsReadBackUnrounded()
	{
		CommandForm form(echo({{QStringLiteral("track"), QStringLiteral("trk-1")}}));
		QVERIFY(form.setField(QStringLiteral("name"), QStringLiteral("x")));  // required by the schema
		QVERIFY(form.setField(QStringLiteral("ratio"), 0.123456789));
		QJsonObject args;
		QString error;
		QVERIFY2(form.collect(&args, &error), qPrintable(error));
		QCOMPARE(args.value(QStringLiteral("ratio")).toDouble(), 0.123456789);
	}

	//! A form default is written through the same formatter, so it is not rounded either.
	void aNumberDefaultIsSentUnrounded()
	{
		CommandCall call = echo({{QStringLiteral("track"), QStringLiteral("trk-1")}});
		call.defaults.insert(QStringLiteral("name"), QStringLiteral("x"));  // required by the schema
		call.defaults.insert(QStringLiteral("ratio"), 0.123456789);
		CommandForm form(call);
		QJsonObject args;
		QString error;
		QVERIFY2(form.collect(&args, &error), qPrintable(error));
		QCOMPARE(args.value(QStringLiteral("ratio")).toDouble(), 0.123456789);
	}

	//! The text a number reads as stays short: the fix keeps the digits a number needs and no more.
	void aNumberReadsAsItsShortestExactText()
	{
		QCOMPARE(valueText(QJsonValue(0.5)), QStringLiteral("0.5"));
		QCOMPARE(valueText(QJsonValue(1234567.0)), QStringLiteral("1234567"));
		QCOMPARE(valueText(QJsonValue(0.1)), QStringLiteral("0.1"));
		QCOMPARE(valueText(QJsonValue(0.123456789)), QStringLiteral("0.123456789"));
	}

	//! setField()'s contract: false when the value does not fit the field's type, so a caller never
	//! takes "accepted" for "this field now holds your value" when it holds the wrong thing.
	void aValueOfTheWrongTypeIsRefusedByTheFieldItDoesNotFit()
	{
		CommandForm form(echo());
		QVERIFY2(!form.setField(QStringLiteral("count"), QStringLiteral("abc")), "an integer field took a word");
		QVERIFY2(!form.setField(QStringLiteral("ratio"), QStringLiteral("abc")), "a number field took a word");
		QVERIFY2(!form.setField(QStringLiteral("name"), 42), "a string field took a number");
		QVERIFY2(!form.setField(QStringLiteral("items"), QStringLiteral("a, b")), "an array field took a comma list");
		// Refused means untouched: the field still holds what it held, and a fitting value goes in.
		QVERIFY(form.setField(QStringLiteral("name"), QStringLiteral("x")));
		QVERIFY(form.setField(QStringLiteral("count"), 3));
		QJsonObject args;
		QString error;
		QVERIFY2(form.collect(&args, &error), qPrintable(error));
		QCOMPARE(args.value(QStringLiteral("count")).toInt(), 3);
		QVERIFY(!args.contains(QStringLiteral("ratio")));
	}

	//! An integer field reads its text back with toLongLong(), so a fractional number could be written
	//! into it but never read back: setField() refuses it before the field holds it. A whole number is
	//! an integer however JSON spells it, and a number field beside it still takes a fraction.
	void anIntegerFieldRefusesAFractionalValue()
	{
		CommandForm form(echo());
		auto* count = form.findChild<QLineEdit*>(QStringLiteral("field:count"));
		QVERIFY(count != nullptr);
		QVERIFY2(!form.setField(QStringLiteral("count"), 1.5), "an integer field took a fractional value");
		QVERIFY2(!form.setField(QStringLiteral("count"), -3.25), "an integer field took a negative fraction");
		QCOMPARE(count->text(), QString());  // refused means untouched: the field still holds nothing
		QVERIFY2(form.setField(QStringLiteral("count"), 3), "an integer field refused a whole number");
		QCOMPARE(count->text(), QStringLiteral("3"));
		QVERIFY2(form.setField(QStringLiteral("count"), 4.0), "an integer field refused a whole number written 4.0");
		QCOMPARE(count->text(), QStringLiteral("4"));
		QJsonObject args;
		QString error;
		QVERIFY(form.setField(QStringLiteral("name"), QStringLiteral("x")));
		QVERIFY2(form.collect(&args, &error), qPrintable(error));
		QCOMPARE(args.value(QStringLiteral("count")).toInt(), 4);
		// The number field beside it still takes a fraction: only integer fields changed.
		QVERIFY2(form.setField(QStringLiteral("ratio"), 1.25), "a number field refused a fraction");
		QVERIFY2(form.collect(&args, &error), qPrintable(error));
		QCOMPARE(args.value(QStringLiteral("ratio")).toDouble(), 1.25);
		QVERIFY2(saveFormShot(form, QStringLiteral("command-form-integer-count.png")),
			"the form's state could not be kept for the GUI proof");
	}

	void stringFieldsPreserveEdgeWhitespace()
	{
		QWidget parent;
		const QJsonObject spec = prop("string");
		const auto editor = formfield::makeEditor(&parent, QStringLiteral("formtest.echo"), QStringLiteral("name"), spec, false);
		auto* line = qobject_cast<QLineEdit*>(editor.value);
		QVERIFY(line != nullptr);
		line->setText(QStringLiteral("  take name  "));

		QJsonValue value;
		QString error;
		QVERIFY2(formfield::readValue(line, spec, &value, &error), qPrintable(error));
		QCOMPARE(value.toString(), QStringLiteral("  take name  "));
	}

	//! new-p14-452: an optional enum that offers an explicit null must round-trip null, not the
	//! blank "(Default)". The blank item is first in the box, so writeChoice must not match null
	//! against it before reaching the real null item; collect must then send the null, while a
	//! genuinely blank (Undefined) field still omits the argument, and an enum without null
	//! still reads a null write as the blank (the command's own default).
	void anExplicitNullChoiceIsNotTheBlank()
	{
		CommandForm form(CommandCall{QStringLiteral("formtest.nullable"), {}, {}, QString(), true});
		auto* box = form.findChild<QComboBox*>(QStringLiteral("field:choice"));
		QVERIFY(box != nullptr);
		QCOMPARE(box->itemText(0), QStringLiteral("(Default)"));
		QVERIFY2(form.setField(QStringLiteral("choice"), QJsonValue(QJsonValue::Null)),
			"the null choice was refused");
		QJsonObject args;
		QString error;
		QVERIFY2(form.collect(&args, &error), qPrintable(error));
		QVERIFY2(args.contains(QStringLiteral("choice")), "an explicit null was omitted as the blank");
		QVERIFY2(args.value(QStringLiteral("choice")).isNull(), "an explicit null was not collected as null");
		// The blank is still the blank: clearing to Undefined omits the argument again.
		QVERIFY(form.setField(QStringLiteral("choice"), QJsonValue(QJsonValue::Undefined)));
		QCOMPARE(box->currentText(), QStringLiteral("(Default)"));
		QVERIFY2(form.collect(&args, &error), qPrintable(error));
		QVERIFY2(!args.contains(QStringLiteral("choice")), "a blank choice was sent as an argument");
		// A normal enum value on the same box still round-trips.
		QVERIFY(form.setField(QStringLiteral("choice"), QStringLiteral("b")));
		QVERIFY2(form.collect(&args, &error), qPrintable(error));
		QCOMPARE(args.value(QStringLiteral("choice")).toString(), QStringLiteral("b"));
		// GUI proof of the driven state when ZENE_FORM_SHOT names a folder.
		QVERIFY(form.setField(QStringLiteral("choice"), QJsonValue(QJsonValue::Null)));
		QVERIFY2(saveFormShot(form, QStringLiteral("command-form-null-choice.png")),
			"the form's state could not be kept for the GUI proof");
	}

	//! new-p14-452 sibling: an optional enum with no null value keeps today's meaning of a null
	//! write - it selects the blank "(Default)" and collect omits the argument (existing callers
	//! pass null to mean "leave it to the command's default"). The explicit-null box above is the
	//! only one whose null means something else.
	void aNullWriteToAnEnumWithoutNullStillMeansTheBlank()
	{
		CommandForm form(echo({{QStringLiteral("track"), QStringLiteral("trk-1")}}));
		QVERIFY(form.setField(QStringLiteral("name"), QStringLiteral("x")));
		QVERIFY(form.setField(QStringLiteral("mode"), QStringLiteral("b")));
		QVERIFY2(form.setField(QStringLiteral("mode"), QJsonValue(QJsonValue::Null)),
			"a null write to the blank was refused");
		auto* box = form.findChild<QComboBox*>(QStringLiteral("field:mode"));
		QVERIFY(box != nullptr);
		QCOMPARE(box->currentText(), QStringLiteral("(Default)"));
		QJsonObject args;
		QString error;
		QVERIFY2(form.collect(&args, &error), qPrintable(error));
		QVERIFY2(!args.contains(QStringLiteral("mode")), "a blanked enum was sent as an argument");
	}

	void pathFieldsPreserveEdgeWhitespace()
	{
		QWidget parent;
		QJsonObject spec = prop("string");
		spec.insert(QStringLiteral("path"), QStringLiteral("input"));
		const auto editor = formfield::makeEditor(&parent, QStringLiteral("formtest.editors"), QStringLiteral("file"), spec, false);
		auto* line = qobject_cast<QLineEdit*>(editor.value);
		QVERIFY(line != nullptr);
		line->setText(QStringLiteral(" /tmp/ take name .wav "));

		QJsonValue value;
		QString error;
		QVERIFY2(formfield::readValue(line, spec, &value, &error), qPrintable(error));
		QCOMPARE(value.toString(), QStringLiteral(" /tmp/ take name .wav "));
	}

	void aMissingRequiredOrMistypedFieldIsRefusedBeforeRunning()
	{
		CommandForm form(echo());
		QJsonObject args;
		QString error;
		QVERIFY(!form.collect(&args, &error));
		QVERIFY2(error.contains(QStringLiteral("Name")), qPrintable(error));
		form.setField(QStringLiteral("name"), QStringLiteral("x"));
		// Mistyped text as a user types it: setField() refuses it now, so it goes into the editor.
		form.findChild<QLineEdit*>(QStringLiteral("field:count"))->setText(QStringLiteral("abc"));
		QVERIFY(!form.collect(&args, &error));
		QVERIFY2(error.contains(QStringLiteral("Count")), qPrintable(error));
		form.findChild<QLineEdit*>(QStringLiteral("field:count"))->clear();
		form.findChild<QLineEdit*>(QStringLiteral("field:items"))->setText(QStringLiteral("{not json"));
		QVERIFY(!form.collect(&args, &error));
		g_lastArgs = {};
		form.accept();
		QVERIFY2(g_lastArgs.isEmpty(), "the command ran with an argument the form could not read");
		QVERIFY(!form.errorText().isEmpty());
	}

	void acceptRunsTheCommandAndKeepsARefusalOnScreen()
	{
		CommandForm form(echo());
		QSignalSpy ran(&form, &CommandForm::ran);
		form.setField(QStringLiteral("name"), QStringLiteral("bad"));
		form.accept();
		QVERIFY(!form.result().ok);
		QVERIFY(form.errorText().contains(QStringLiteral("bad name")));
		form.setField(QStringLiteral("name"), QStringLiteral("good"));
		form.accept();
		QVERIFY(form.result().ok);
		QCOMPARE(form.result().result.value(QStringLiteral("name")).toString(), QStringLiteral("good"));
		QCOMPARE(form.result().result.value(QStringLiteral("name")).toString(), g_lastArgs.value(QStringLiteral("name")).toString());
		QCOMPARE(ran.count(), 2);
	}

	void aFailedRerunDropsTheAnswerThePreviousRunLeft()
	{
		CommandForm form(echo());
		form.setField(QStringLiteral("name"), QStringLiteral("good"));
		form.accept();
		QVERIFY(form.result().ok);
		const QString firstAnswer = form.resultText();
		QVERIFY2(!firstAnswer.isEmpty(), "the successful run showed no answer to go stale");

		QPushButton* copy = nullptr;
		for (QPushButton* button : form.findChildren<QPushButton*>())
		{
			if (button->text().contains(QStringLiteral("Copy"), Qt::CaseInsensitive)) { copy = button; }
		}
		QVERIFY(copy != nullptr);
		QVERIFY(!copy->isHidden());

		form.setField(QStringLiteral("name"), QStringLiteral("bad"));
		form.accept();
		QVERIFY(!form.result().ok);
		QVERIFY(!form.errorText().isEmpty());
		QVERIFY2(form.resultText().isEmpty(), "the failed rerun left the previous answer on screen");
		QVERIFY2(copy->isHidden(), "the failed rerun left Copy Result enabled to copy the failed result");
	}

	void aRefusedEditorAfterASuccessDropsTheAnswerToo()
	{
		CommandForm form(echo());
		form.setField(QStringLiteral("name"), QStringLiteral("good"));
		form.accept();
		QVERIFY(form.result().ok);
		QVERIFY2(!form.resultText().isEmpty(), "the successful run showed no answer to go stale");
		QPushButton* copy = nullptr;
		for (QPushButton* button : form.findChildren<QPushButton*>())
		{
			if (button->text().contains(QStringLiteral("Copy"), Qt::CaseInsensitive)) { copy = button; }
		}
		QVERIFY(copy != nullptr);
		QVERIFY(!copy->isHidden());

		// The collect step refuses the form before the command runs: the previous success is no answer now.
		g_lastArgs = {};
		form.findChild<QLineEdit*>(QStringLiteral("field:count"))->setText(QStringLiteral("abc"));
		form.accept();
		QVERIFY2(g_lastArgs.isEmpty(), "the refused form still ran the command");
		QVERIFY(!form.errorText().isEmpty());
		QVERIFY2(form.resultText().isEmpty(), "a refused attempt left the previous answer on screen");
		QVERIFY2(copy->isHidden(), "a refused attempt left Copy Result enabled");
		QVERIFY2(saveFormShot(form, QStringLiteral("command-form-refused-rerun.png")),
			"the evidence capture of the refused rerun failed");
	}

	void runCommandDispatchesWhenNothingIsLeftToAsk()
	{
		CommandForm* form = nullptr;
		g_fixedRuns = 0;
		const ControlResult fixed = runCommand(nullptr,
			CommandCall{QStringLiteral("formtest.fixed_only"), {{QStringLiteral("track"), QStringLiteral("trk-1")}}, {}, QString(), true}, &form);
		QVERIFY(fixed.ok);
		QCOMPARE(g_fixedRuns, 1);
		QVERIFY(form == nullptr);
		QVERIFY(runCommand(nullptr, echo({{QStringLiteral("name"), QStringLiteral("n")}}, false), &form).ok);
		QVERIFY(form == nullptr);
		const ControlResult asked = runCommand(nullptr, echo(), &form);
		QCOMPARE(asked.errorKind, ControlErrorKind::Busy);
		QVERIFY(form != nullptr);
		QVERIFY(form->isVisible());
		form->close();
	}

	void choicesOfferEveryEnumValueAndOnOffForABoolean()
	{
		QMenu menu;
		const auto make = [] { return echo({{QStringLiteral("name"), QStringLiteral("n")}}); };
		QMenu* modes = addCommandChoices(&menu, QStringLiteral("Mode"), QStringLiteral("formtest.echo"), QStringLiteral("mode"), make);
		QCOMPARE(modes->actions().size(), 2);
		menuAction(&menu, {QStringLiteral("Mode"), QStringLiteral("B")})->trigger();
		QCOMPARE(g_lastArgs.value(QStringLiteral("mode")).toString(), QStringLiteral("b"));
		addCommandChoices(&menu, QStringLiteral("Loud"), QStringLiteral("formtest.echo"), QStringLiteral("loud"), make);
		menuAction(&menu, {QStringLiteral("Loud"), QStringLiteral("Off")})->trigger();
		QCOMPARE(g_lastArgs.value(QStringLiteral("loud")), QJsonValue(false));
		QMenu* none = addCommandChoices(&menu, QStringLiteral("None"), QStringLiteral("formtest.echo"), QStringLiteral("name"), make);
		QVERIFY2(!none->isEnabled(), "a free string offered choices");
	}

	void anActionForAnUnknownCommandIsDisabled()
	{
		QMenu menu;
		QAction* known = addCommandAction(&menu, QStringLiteral("Known"), QStringLiteral("formtest.echo"), [] { return echo(); });
		QAction* unknown = addCommandAction(&menu, QStringLiteral("Unknown"), QStringLiteral("formtest.missing"), [] { return echo(); });
		QVERIFY(known->isEnabled());
		QVERIFY(!unknown->isEnabled());
		QCOMPARE(known->property("controlCommand").toString(), QStringLiteral("formtest.echo"));
		QVERIFY(selectionContext(QStringLiteral("formtest.echo")).isEmpty());
	}

	//! L13: a `format: keys` field captures a shortcut; a path or colour field has a picker.
	void keysPathsAndColoursGetTheirOwnEditors()
	{
		CommandForm form(CommandCall{QStringLiteral("formtest.editors"), {}, {}, QString(), true});
		QVERIFY(qobject_cast<QKeySequenceEdit*>(form.findChild<QWidget*>(QStringLiteral("field:keys"))) != nullptr);
		QVERIFY(form.setField(QStringLiteral("keys"), QStringLiteral("Ctrl+Shift+K")));
		QJsonObject args;
		QString error;
		QVERIFY2(form.collect(&args, &error), qPrintable(error));
		QCOMPARE(args.value(QStringLiteral("keys")).toString(), QStringLiteral("Ctrl+Shift+K"));
		for (const char* key : {"file", "out_dir", "color"})
		{
			QWidget* field = form.findChild<QWidget*>(QStringLiteral("field:") + QLatin1String(key));
			QVERIFY2(field != nullptr && field->parentWidget()->findChild<QToolButton*>() != nullptr,
				qPrintable(QStringLiteral("no picker beside ") + QLatin1String(key)));
		}
		QCOMPARE(ShortcutMap::portable(QStringLiteral("ctrl+k")), QStringLiteral("Ctrl+K"));
		ShortcutMap::Binding a;
		a.id = QStringLiteral("A");
		a.keys = QStringLiteral("Ctrl+K");
		ShortcutMap::Binding b;
		b.id = QStringLiteral("B");
		QCOMPARE(ShortcutMap::conflicts({a, b}, QStringLiteral("Ctrl+K"), QStringLiteral("B")), QStringList{QStringLiteral("A")});
		QVERIFY(ShortcutMap::conflicts({a, b}, QStringLiteral("Ctrl+K"), QStringLiteral("A")).isEmpty());
	}

	//! cluster new-p15-296: shortcut text that names no key sequence is refused. Qt keeps a null key
	//! for a token it cannot read, so the text became one empty key (or a half-parsed sequence) and
	//! the field read back blank while setField() answered true - the binding it held was gone and
	//! the caller was never told. The same "empty reads as a blank / an unbind" trap clusters 4959
	//! and 4960 closed for shortcuts.import and shortcuts.set.
	void aShortcutFieldRefusesTextThatIsNoKeySequence()
	{
		CommandForm form(CommandCall{QStringLiteral("formtest.editors"), {}, {}, QString(), true});
		QVERIFY2(form.setField(QStringLiteral("keys"), QStringLiteral("Ctrl+K")), "the shortcut field refused a key sequence");
		for (const char* text : {"not a key", "Ctrl+K, Bogus"})
		{
			QVERIFY2(!form.setField(QStringLiteral("keys"), QLatin1String(text)),
				qPrintable(QStringLiteral("the shortcut field took '%1', which names no key sequence").arg(QLatin1String(text))));
		}
		QJsonObject args;
		QString error;
		QVERIFY2(form.collect(&args, &error), qPrintable(error));
		QVERIFY2(args.value(QStringLiteral("keys")).toString() == QStringLiteral("Ctrl+K"),
			qPrintable(QStringLiteral("the refused text emptied the field: '%1'").arg(args.value(QStringLiteral("keys")).toString())));
		// A blank is still an optional argument left out, exactly as for every other field kind.
		QVERIFY2(form.setField(QStringLiteral("keys"), QString()), "a blank shortcut was refused");
		QVERIFY2(form.collect(&args, &error), qPrintable(error));
		QVERIFY2(!args.contains(QStringLiteral("keys")), "a blank shortcut was sent as an empty argument");
	}

	//! 0.5.0 theme 5: a label in words with its unit, the bounds, what a blank means; required fields first.
	void eachFieldSaysWhatItWants()
	{
		QCOMPARE(fieldLabel(QStringLiteral("gain_db")), QStringLiteral("Gain (dB)"));
		QCOMPARE(fieldLabel(QStringLiteral("track_id")), QStringLiteral("Track"));
		QCOMPARE(fieldLabel(QStringLiteral("cpu_percent")), QStringLiteral("CPU (%)"));
		QCOMPARE(fieldLabel(QStringLiteral("missing_count")), QStringLiteral("Missing count"));
		QCOMPARE(fieldUnit(QStringLiteral("length_ticks"), prop("integer")), QStringLiteral("ticks"));
		QVERIFY2(fieldUnit(QStringLiteral("name_db"), prop("string")).isEmpty(), "a text field was given a unit");
		CommandForm form(CommandCall{QStringLiteral("formtest.units"), {}, {}, QString(), true});
		QCOMPARE(form.windowTitle(), commandName(QStringLiteral("formtest.units")));
		QCOMPARE(form.fields().first(), QStringLiteral("gain_db"));
		const auto* gainHelp = form.findChild<QLabel*>(QStringLiteral("help:gain_db"));
		QVERIFY(gainHelp != nullptr);
		QVERIFY2(gainHelp->text().contains(QStringLiteral("-60 to 6 dB")), qPrintable(gainHelp->text()));
		QVERIFY2(gainHelp->text().contains(QStringLiteral("Required")), qPrintable(gainHelp->text()));
		QVERIFY(form.findChild<QLabel*>(QStringLiteral("help:level"))->text().contains(QStringLiteral("blank")));
		QVERIFY(form.findChild<QWidget*>(QStringLiteral("field:gain_db"))->accessibleName().contains(QStringLiteral("required")));
		// Out of its bounds: refused before running, naming the field and the range.
		QVERIFY(form.setField(QStringLiteral("gain_db"), 99));
		QJsonObject args;
		QString error;
		QVERIFY(!form.collect(&args, &error));
		QVERIFY2(error.contains(QStringLiteral("Gain (dB)")) && error.contains(QStringLiteral("-60 to 6")), qPrintable(error));
		QVERIFY(form.setField(QStringLiteral("gain_db"), -6));
		QVERIFY2(form.collect(&args, &error), qPrintable(error));
		QCOMPARE(args.value(QStringLiteral("gain_db")).toDouble(), -6.0);
	}

	//! A list editor enforces item types and ranges for both supported input syntaxes.
	void jsonAndCommaListsRejectOutOfRangeItems()
	{
		const QJsonObject spec = boundedIntegerList();
		QWidget parent;
		const formfield::Editor editor = formfield::makeEditor(&parent, QStringLiteral("formtest.list"), QStringLiteral("values"), spec, true);
		auto* input = qobject_cast<QLineEdit*>(editor.value);
		QVERIFY(input != nullptr);
		QJsonValue value;
		QString error;

		input->setText(QStringLiteral("[11]"));
		QVERIFY2(!formfield::readValue(editor.value, spec, &value, &error), "JSON list accepted an item above its maximum");
		input->setText(QStringLiteral("1, 11"));
		QVERIFY2(!formfield::readValue(editor.value, spec, &value, &error), "comma list accepted an item above its maximum");
	}

	//! JSON list elements must match the declared item type, including integer rather than fractional values.
	void jsonListsRejectNonIntegerItems()
	{
		const QJsonObject spec = boundedIntegerList();
		QWidget parent;
		const formfield::Editor editor = formfield::makeEditor(&parent, QStringLiteral("formtest.list"), QStringLiteral("values"), spec, true);
		auto* input = qobject_cast<QLineEdit*>(editor.value);
		QVERIFY(input != nullptr);
		input->setText(QStringLiteral("[1.5]"));
		QJsonValue value;
		QString error;
		QVERIFY2(!formfield::readValue(editor.value, spec, &value, &error), "JSON list accepted a fractional integer item");
	}

	//! Both list syntaxes enforce the array's declared item-count bounds.
	void jsonAndCommaListsRespectArrayLength()
	{
		const QJsonObject spec = boundedIntegerList();
		QWidget parent;
		const formfield::Editor editor = formfield::makeEditor(&parent, QStringLiteral("formtest.list"), QStringLiteral("values"), spec, true);
		auto* input = qobject_cast<QLineEdit*>(editor.value);
		QVERIFY(input != nullptr);
		QJsonValue value;
		QString error;

		input->setText(QStringLiteral("[]"));
		QVERIFY2(!formfield::readValue(editor.value, spec, &value, &error), "JSON list ignored its minimum item count");
		input->setText(QStringLiteral("[1, 2, 3, 4]"));
		QVERIFY2(!formfield::readValue(editor.value, spec, &value, &error), "JSON list ignored its maximum item count");
		input->setText(QStringLiteral("1, 2, 3, 4"));
		QVERIFY2(!formfield::readValue(editor.value, spec, &value, &error), "comma list ignored its maximum item count");
	}

	//! A comma list with an empty item is malformed input, not a shorter list: it is refused, so the
	//! user hears about it instead of the command running with values they never typed.
	void commaListsRefuseEmptyItems()
	{
		const QJsonObject spec = boundedIntegerList();
		QWidget parent;
		const formfield::Editor editor = formfield::makeEditor(&parent, QStringLiteral("formtest.list"), QStringLiteral("values"), spec, true);
		auto* input = qobject_cast<QLineEdit*>(editor.value);
		QVERIFY(input != nullptr);
		QJsonValue value;
		QString error;

		input->setText(QStringLiteral("1,,2"));
		QVERIFY2(!formfield::readValue(editor.value, spec, &value, &error), "a comma list with an empty item was read as a shorter list");
		QVERIFY2(error.contains(QStringLiteral("empty")), qPrintable(error));
		input->setText(QStringLiteral("1, 2,"));
		QVERIFY2(!formfield::readValue(editor.value, spec, &value, &error), "a comma list ending in a comma was read as a shorter list");
		// A blank field is no list at all: it stays empty, and the command's own default is used.
		input->setText(QString());
		QVERIFY2(formfield::readValue(editor.value, spec, &value, &error), qPrintable(error));
		QVERIFY(value.isUndefined());
	}

	//! A string list's items may hold a comma: the editor's text escapes it, and what it reads
	//! back is the list that was set - the text is not a lossy rendering of the list.
	void stringListItemsKeepTheirCommas()
	{
		QJsonObject spec = prop("array");
		spec.insert(QStringLiteral("items"), prop("string"));
		QWidget parent;
		const formfield::Editor editor = formfield::makeEditor(&parent, QStringLiteral("formtest.units"), QStringLiteral("names"), spec, false);
		auto* input = qobject_cast<QLineEdit*>(editor.value);
		QVERIFY(input != nullptr);
		QJsonValue value;
		QString error;

		// What the writer puts in the editor reads back as the same list.
		QVERIFY(formfield::writeValue(editor.value, spec, QJsonArray{QStringLiteral("take, 1"), QStringLiteral("rest")}));
		QVERIFY2(formfield::readValue(editor.value, spec, &value, &error), qPrintable(error));
		QCOMPARE(value.toArray(), (QJsonArray{QStringLiteral("take, 1"), QStringLiteral("rest")}));

		// Typed as text: an escaped comma is one item's comma.
		input->setText(QStringLiteral("take\\, 1, rest"));
		QVERIFY2(formfield::readValue(editor.value, spec, &value, &error), qPrintable(error));
		QCOMPARE(value.toArray(), (QJsonArray{QStringLiteral("take, 1"), QStringLiteral("rest")}));

		// A backslash that escapes nothing stands for itself: "folder\sample" is that path, not
		// "foldersample".
		input->setText(QStringLiteral("folder\\sample, rest"));
		QVERIFY2(formfield::readValue(editor.value, spec, &value, &error), qPrintable(error));
		QCOMPARE(value.toArray(), (QJsonArray{QStringLiteral("folder\\sample"), QStringLiteral("rest")}));

		// And the writer escapes a backslash, so the list it writes reads back unchanged.
		QVERIFY(formfield::writeValue(editor.value, spec, QJsonArray{QStringLiteral("folder\\sample"), QStringLiteral("rest")}));
		QVERIFY2(formfield::readValue(editor.value, spec, &value, &error), qPrintable(error));
		QCOMPARE(value.toArray(), (QJsonArray{QStringLiteral("folder\\sample"), QStringLiteral("rest")}));
	}

	//! 0.5.0 theme 5: an enum offers its values in words (the blank entry says "(Default)"), a list of plain
	//! values is typed as "a, b", and raw JSON waits under Advanced.
	void choicesListsAndRawJsonHaveTheirPlaces()
	{
		CommandForm form(CommandCall{QStringLiteral("formtest.units"), {}, {}, QString(), true});
		auto* snap = form.findChild<QComboBox*>(QStringLiteral("field:snap"));
		QVERIFY(snap != nullptr);
		QCOMPARE(snap->itemText(0), QStringLiteral("(Default)"));
		QVERIFY(form.setField(QStringLiteral("snap"), QStringLiteral("to_grid")));
		QCOMPARE(snap->currentText(), QStringLiteral("To grid"));
		QVERIFY(form.setField(QStringLiteral("names"), QJsonArray{QStringLiteral("a"), QStringLiteral("b")}));
		QCOMPARE(form.findChild<QLineEdit*>(QStringLiteral("field:names"))->text(), QStringLiteral("a, b"));
		form.findChild<QLineEdit*>(QStringLiteral("field:names"))->setText(QStringLiteral("x, y"));
		QVERIFY(form.setField(QStringLiteral("gain_db"), 0));
		QJsonObject args;
		QString error;
		QVERIFY2(form.collect(&args, &error), qPrintable(error));
		QCOMPARE(args.value(QStringLiteral("snap")).toString(), QStringLiteral("to_grid"));
		QCOMPARE(args.value(QStringLiteral("names")).toArray(), (QJsonArray{QStringLiteral("x"), QStringLiteral("y")}));
		QVERIFY2(!underAdvanced(form.findChild<QWidget*>(QStringLiteral("field:names"))), "a list of plain values was hidden as JSON");
		CommandForm echoForm(echo());
		QVERIFY2(underAdvanced(echoForm.findChild<QWidget*>(QStringLiteral("field:items"))), "a raw JSON field was not under Advanced");
		QVERIFY(!underAdvanced(echoForm.findChild<QWidget*>(QStringLiteral("field:name"))));
		QVERIFY(echoForm.findChild<QWidget*>(QStringLiteral("commandFormAdvanced"))->isHidden());
	}

	//! 0.5.0 theme 5: a path says whether the command reads it or writes it, and its picker matches.
	void pathsAreToldApartAsInputOrOutput()
	{
		QCOMPARE(pathRole(QStringLiteral("formtest.editors"), QStringLiteral("file")), PathRole::OpenFile);
		QCOMPARE(pathRole(QStringLiteral("theme.export"), QStringLiteral("file")), PathRole::SaveFile);
		QCOMPARE(pathRole(QStringLiteral("project.merge"), QStringLiteral("report")), PathRole::SaveFile);
		QCOMPARE(pathRole(QStringLiteral("project.merge"), QStringLiteral("base")), PathRole::OpenFile);
		QCOMPARE(pathRole(QStringLiteral("formtest.editors"), QStringLiteral("out_dir")), PathRole::SaveFolder);
		QCOMPARE(pathRole(QStringLiteral("formtest.editors"), QStringLiteral("sample_dir")), PathRole::OpenFolder);
		QCOMPARE(pathRole(QStringLiteral("formtest.editors"), QStringLiteral("color")), PathRole::None);
		QVERIFY(pathRoleText(PathRole::OpenFile).startsWith(QStringLiteral("Input")));
		QVERIFY(pathRoleText(PathRole::SaveFile).startsWith(QStringLiteral("Output")));
		CommandForm form(CommandCall{QStringLiteral("formtest.editors"), {}, {}, QString(), true});
		const auto pickerOf = [&form](const char* key) {
			return form.findChild<QWidget*>(QStringLiteral("field:") + QLatin1String(key))->parentWidget()->findChild<QToolButton*>()->text();
		};
		QCOMPARE(pickerOf("file"), QStringLiteral("Open…"));
		QCOMPARE(pickerOf("out_dir"), QStringLiteral("Choose Folder…"));
		QVERIFY(form.findChild<QLabel*>(QStringLiteral("help:file"))->text().contains(QStringLiteral("Input")));
		QVERIFY(form.findChild<QLabel*>(QStringLiteral("help:out_dir"))->text().contains(QStringLiteral("Output")));
	}

	//! 0.5.0 themes 4 and 5: a read keeps its answer on screen (and Close is not Cancel), a change closes, and a
	//! command that cannot be undone says so; the id is shown, secondary.
	void theResultIsShownAndAnIrreversibleCommandWarns()
	{
		CommandForm read(echo());
		QSignalSpy accepted(&read, &QDialog::accepted);
		QSignalSpy rejected(&read, &QDialog::rejected);
		read.setField(QStringLiteral("name"), QStringLiteral("good"));
		read.accept();
		QVERIFY2(read.resultText().contains(QStringLiteral("good")), qPrintable(read.resultText()));
		read.reject();
		QCOMPARE(accepted.count(), 1);
		QCOMPARE(rejected.count(), 0);

		CommandForm change(CommandCall{QStringLiteral("formtest.units"), {}, {}, QString(), true});
		QSignalSpy closed(&change, &QDialog::accepted);
		change.setField(QStringLiteral("gain_db"), -3);
		change.accept();
		QVERIFY(change.result().ok);
		QCOMPARE(closed.count(), 1);
		QVERIFY2(change.resultText().isEmpty(), "a change kept the form open");
		QVERIFY(change.warningText().isEmpty());
		QVERIFY(change.findChild<QLabel*>(QStringLiteral("commandFormId"))->text().contains(QStringLiteral("formtest.units")));

		CommandForm risky(CommandCall{QStringLiteral("safestart.clear"), {}, {}, QString(), true});
		QVERIFY2(risky.warningText().contains(QStringLiteral("cannot be undone")), qPrintable(risky.warningText()));
		QVERIFY(resultSummary({{QStringLiteral("gain_db"), -3}, {QStringLiteral("rows"), QJsonArray{QJsonObject{}}}})
			.contains(QStringLiteral("Gain (dB): -3 dB")));
	}

	void theListDialogMapsARowOntoAnotherCommand()
	{
		ListSpec spec;
		spec.title = QStringLiteral("Rows");
		spec.listId = QStringLiteral("formtest.list");
		spec.arrayKey = QStringLiteral("rows");
		spec.columns = QStringList{QStringLiteral("id"), QStringLiteral("n")};
		spec.summaryKeys = QStringList{QStringLiteral("total")};
		RowAction take;
		take.label = QStringLiteral("Take");
		take.id = QStringLiteral("formtest.take");
		take.fromRow = {{QStringLiteral("item"), QStringLiteral("id")}};
		spec.actions = {take};
		CommandListDialog dialog(spec);
		QCOMPARE(dialog.rowCount(), 2);
		QCOMPARE(dialog.listResult().value(QStringLiteral("total")).toInt(), 2);
		QVERIFY(dialog.runAction(1, 0).ok);
		QCOMPARE(g_lastArgs.value(QStringLiteral("item")).toString(), QStringLiteral("r2"));
		QVERIFY(dialog.statusText().contains(QStringLiteral("done")));
		QCOMPARE(dialog.runAction(5, 0).errorKind, ControlErrorKind::InvalidArgs);

		spec.arrayKey = QStringLiteral("groups");
		spec.nestedKeys = QStringList{QStringLiteral("items")};
		spec.parentFields = QStringList{QStringLiteral("id")};
		const QJsonArray rows = listRows(spec, dialog.listResult());
		QCOMPARE(rows.size(), 2);
		QCOMPARE(rows.at(1).toObject().value(QStringLiteral("k")).toInt(), 2);
		QCOMPARE(rows.at(1).toObject().value(QStringLiteral("parent_id")).toString(), QStringLiteral("g"));
	}

	//! Design theme 18: the shared list finds, sorts by a column (numbers by value, a third click back to the list's
	//! order), runs its primary action on Enter - on the row chosen, wherever the sort put it - offers every action
	//! from the Menu key or Shift+F10, and keeps each outcome in its Results log.
	void sortsScientificNotationByNumericValue()
	{
		ListTable table;
		const QList<ListRow> rows{
			{QStringList{QStringLiteral("1e3 ms")}, {}, QString()},
			{QStringList{QStringLiteral("20 ms")}, {}, QString()}
		};
		table.setRows({QStringLiteral("value")}, rows);
		table.sortRows(0);
		QCOMPARE(table.item(0, 0)->text(), QStringLiteral("20 ms"));
	}

	void aChangedHeaderListDropsTheSortItNoLongerNames()
	{
		ListTable table;
		const QStringList names{QStringLiteral("Name"), QStringLiteral("Type")};
		const QList<ListRow> byType{
			{QStringList{QStringLiteral("b"), QStringLiteral("zulu")}, {}, QString()},
			{QStringList{QStringLiteral("a"), QStringLiteral("alpha")}, {}, QString()}
		};
		table.setRows(names, byType);
		table.sortRows(1);  // by Type: alpha before zulu
		QCOMPARE(table.sortColumn(), 1);
		QCOMPARE(table.item(0, 0)->text(), QStringLiteral("a"));
		// The columns unchanged: a refresh keeps the sort, as setRows documents.
		table.setRows(names, byType);
		QCOMPARE(table.sortColumn(), 1);
		QCOMPARE(table.item(0, 0)->text(), QStringLiteral("a"));
		// The same number of columns under other names: the sort index names no column of this table.
		table.setRows({QStringLiteral("Name"), QStringLiteral("Value")}, {
			{QStringList{QStringLiteral("a"), QStringLiteral("10")}, {}, QString()},
			{QStringList{QStringLiteral("b"), QStringLiteral("9")}, {}, QString()}
		});
		const QString shot = qEnvironmentVariable("ZENE_LIST_HEADER_SHOT");
		if (!shot.isEmpty())
		{
			table.resize(420, 160);
			QVERIFY2(table.grab().save(shot), qPrintable(shot));
		}
		QCOMPARE(table.sortColumn(), -1);
		QVERIFY(!table.horizontalHeader()->isSortIndicatorShown());
		QCOMPARE(table.item(0, 0)->text(), QStringLiteral("a"));  // its own order, not the new column's
		// And the list still sorts when asked: 9 by value before 10.
		table.sortRows(1);
		QCOMPARE(table.item(0, 0)->text(), QStringLiteral("b"));
		// A header list that shrank under the sort drops it too.
		table.setRows({QStringLiteral("Name")}, {{QStringList{QStringLiteral("a")}, {}, QString()}});
		QCOMPARE(table.sortColumn(), -1);
	}

	void theListFindsSortsAndActsFromTheKeyboard()
	{
		ListSpec spec;
		spec.title = QStringLiteral("Rows");
		spec.listId = QStringLiteral("formtest.list");
		spec.arrayKey = QStringLiteral("rows");
		spec.columns = QStringList{QStringLiteral("id"), QStringLiteral("n")};
		RowAction take;
		take.label = QStringLiteral("Take");
		take.id = QStringLiteral("formtest.take");
		take.fromRow = {{QStringLiteral("item"), QStringLiteral("id")}};
		spec.actions = {take};
		CommandListDialog dialog(spec);
		QCOMPARE(dialog.find(QStringLiteral("r2")), 1);
		QCOMPARE(dialog.find(QString()), 2);
		ListTable* table = dialog.table();
		table->sortRows(1, false);  // by n, highest first
		QCOMPARE(table->item(0, 0)->text(), QStringLiteral("r2"));
		table->selectDataRow(0);  // r1, shown second now
		QCOMPARE(table->currentRow(), 1);
		g_lastArgs = {};
		QTest::keyClick(table, Qt::Key_Return);
		QCOMPARE(g_lastArgs.value(QStringLiteral("item")).toString(), QStringLiteral("r1"));
		QCOMPARE(table->currentDataRow(), 0);  // the refresh after the action kept the row and the sort
		QCOMPARE(table->item(0, 0)->text(), QStringLiteral("r2"));
		QVERIFY2(dialog.resultsText().contains(QStringLiteral("Take: done")), qPrintable(dialog.resultsText()));
		QObject::disconnect(table, &ListTable::rowMenuRequested, &dialog, nullptr);  // no menu to block the test
		QSignalSpy menus(table, &ListTable::rowMenuRequested);
		QTest::keyClick(table, Qt::Key_F10, Qt::ShiftModifier);
		QCOMPARE(menus.count(), 1);
		QCOMPARE(menus.first().first().toInt(), 0);
		QMenu menu;
		dialog.buildRowMenu(&menu, 0);
		QVERIFY(menu.defaultAction() != nullptr && menu.defaultAction()->text() == QStringLiteral("Take"));
		table->sortRows(-1);
		QCOMPARE(table->item(0, 0)->text(), QStringLiteral("r1"));
	}

	//! cluster gui-1201 (UX T16): the Track Manager's CPU (%) column shows each track's load the way a person
	//! reads a percentage - one decimal - instead of the round-trip digits of a measured float, which the sweep
	//! saw as "0.1151963472366333". The columns are the product's own (CommandLists::trackManager, the spec the
	//! Window menu's "Track Manager..." entry opens); the rows are the fake reply above.
	void theTrackManagersCpuColumnReadsAsAPercentage()
	{
		ListSpec spec = CommandLists::trackManager();
		spec.listId = QStringLiteral("formtest.list");
		spec.arrayKey = QStringLiteral("rows");
		const int cpu = spec.columns.indexOf(QStringLiteral("cpu_percent"));
		const int devices = spec.columns.indexOf(QStringLiteral("devices"));
		QVERIFY(cpu >= 0 && devices >= 0);
		CommandListDialog dialog(spec);
		QCOMPARE(dialog.row(0).value(QStringLiteral("cpu_percent")).toDouble(), 0.1151963472366333);
		QCOMPARE(dialog.table()->item(0, cpu)->text(), QStringLiteral("0.1"));
		QCOMPARE(dialog.table()->item(1, cpu)->text(), QStringLiteral("1.0"));
		QCOMPARE(dialog.table()->item(0, devices)->text(), QStringLiteral("3"));  // a count keeps its whole reading
	}

	//! The reading itself, as every reply's "Label: value" lines show it: one decimal place, a whole percentage
	//! keeping it, and no "-0" for a load that rounds to nothing.
	void aPercentageReadsAtOneDecimalPlace()
	{
		QCOMPARE(percentLine(0.1151963472366333), QStringLiteral("Engine (%): 0.1 %"));
		QCOMPARE(percentLine(1.0), QStringLiteral("Engine (%): 1.0 %"));
		QCOMPARE(percentLine(42.46), QStringLiteral("Engine (%): 42.5 %"));
		QCOMPARE(percentLine(-0.0), QStringLiteral("Engine (%): 0.0 %"));
	}

	//! Beside the rows and under them: a reply's percentage field reads the same way in the line above the list
	//! as in the "Label: value" lines of the Results log, while a column that is not a percentage keeps
	//! valueText's exact reading (a value typed into a form must not change on its way to the command).
	void aListSummaryAndAPlainColumnKeepTheirOwnReading()
	{
		ListSpec spec;
		spec.title = QStringLiteral("Tracks");
		spec.listId = QStringLiteral("formtest.list");
		spec.arrayKey = QStringLiteral("rows");
		spec.columns = QStringList{QStringLiteral("id"), QStringLiteral("cpu_percent"), QStringLiteral("ratio")};
		spec.summaryKeys = QStringList{QStringLiteral("engine_percent")};
		CommandListDialog dialog(spec);
		auto* summary = dialog.findChild<QLabel*>(QStringLiteral("commandListSummary"));
		QVERIFY(summary != nullptr);
		QVERIFY2(summary->text().endsWith(QStringLiteral("Engine (%): 0.1")), qPrintable(summary->text()));
		QCOMPARE(dialog.table()->item(0, 2)->text(), QStringLiteral("0.123456789"));
	}

	//! cluster gui-1129 (UX T04): Edit Scene... opens the shared form with the scene's Follow Action
	//! instructions in words - no `follow_actions`, no session.scene_follow_set, no backticks - while the
	//! registry keeps the wording the agent surface documents, and the id stays at the foot (theme 4).
	void theSceneFormSaysItsFollowActionsInWords()
	{
		const ControlCommand* scene = ControlRegistry::instance()->command(QStringLiteral("session.set_scene"));
		QVERIFY(scene != nullptr);
		QVERIFY2(scene->description.contains(QStringLiteral("follow_actions")), qPrintable(scene->description));
		QVERIFY2(scene->description.contains(QStringLiteral("session.scene_follow_set")), qPrintable(scene->description));
		QMenu menu;
		SessionGridMenus::populateScene(&menu, 0, QJsonObject{{QStringLiteral("name"), QStringLiteral("A")}});
		QAction* edit = menuAction(&menu, {QStringLiteral("Edit Scene...")});
		QVERIFY2(edit != nullptr, "the scene's menu offered no Edit Scene...");
		QCOMPARE(edit->property("controlCommand").toString(), QStringLiteral("session.set_scene"));
		CommandForm* form = formOpenedBy(edit);
		QVERIFY2(form != nullptr, "Edit Scene... opened no command form");
		const QString about = aboutOf(form);
		QVERIFY2(!about.contains(QStringLiteral("follow_actions")), qPrintable(about));
		QVERIFY2(!about.contains(QStringLiteral("session.scene_follow_set")), qPrintable(about));
		QVERIFY2(!about.contains(QLatin1Char('`')), qPrintable(about));
		QVERIFY2(about.contains(QStringLiteral("Follow Action")), qPrintable(about));
		QVERIFY2(footnoteOf(form).contains(QStringLiteral("session.set_scene")), qPrintable(footnoteOf(form)));
		form->close();
	}

	//! The grid form the sweep opened beside it, the cell form (the scene chain's sibling), and a command
	//! whose description already reads for a person: that one still shows the registry's own text.
	void theGridAndCellFormsReadInWordsAndOtherCommandsKeepTheirText()
	{
		QMenu menu;
		SessionGridMenus::populateGrid(&menu, 1, 1);
		QAction* size = menuAction(&menu, {QStringLiteral("Grid Size...")});
		QVERIFY2(size != nullptr, "the launcher's menu offered no Grid Size...");
		QCOMPARE(size->property("controlCommand").toString(), QStringLiteral("session.set_grid"));
		CommandForm* grid = formOpenedBy(size);
		QVERIFY2(grid != nullptr, "Grid Size... opened no command form");
		QVERIFY2(!aboutOf(grid).contains(QStringLiteral("ProjectJournal")), qPrintable(aboutOf(grid)));
		QVERIFY2(!aboutOf(grid).contains(QStringLiteral("<session>")), qPrintable(aboutOf(grid)));
		QVERIFY(grid->findChild<QLabel*>(QStringLiteral("commandFormId")) == nullptr);
		grid->close();
		// The menu hides this wire detail; the default form still exposes it for scripts.
		CommandForm defaultGrid(CommandCall{QStringLiteral("session.set_grid"), {}, {}, QString(), true});
		QVERIFY2(footnoteOf(&defaultGrid).contains(QStringLiteral("session.set_grid")), qPrintable(footnoteOf(&defaultGrid)));

		CommandForm cell(CommandCall{QStringLiteral("session.set_slot"), {}, {}, QString(), true});
		QVERIFY2(!aboutOf(&cell).contains(QStringLiteral("follow_actions")), qPrintable(aboutOf(&cell)));
		QVERIFY2(aboutOf(&cell).contains(QStringLiteral("Follow Action")), qPrintable(aboutOf(&cell)));

		const ControlCommand* sample = ControlRegistry::instance()->command(QStringLiteral("sample.generate"));
		QVERIFY(sample != nullptr);
		CommandForm unchanged(CommandCall{QStringLiteral("sample.generate"), {}, {}, QString(), true});
		QCOMPARE(aboutOf(&unchanged), sample->description);
	}

	//! cluster gui-1201 (UX T04): Navigate > Second Tool on a Modifier Key... is a person's dialog - the menu
	//! entry names the command in words, so its form is titled with them and leaves the raw id off its foot
	//! (gui-1129's contract for an entry that speaks the name; every other form keeps its id, above).
	void theSecondToolFormNamesItselfWithoutTheRawCommandId()
	{
		QMenuBar bar;
		QMenu* navigate = installNavigateMenu(&bar);
		QVERIFY2(navigate != nullptr, "the Navigate menu was not installed");
		QAction* item = menuAction(navigate, {QStringLiteral("Second Tool on a Modifier Key...")});
		QVERIFY2(item != nullptr, "the Navigate menu offered no Second Tool on a Modifier Key...");
		QCOMPARE(item->property("controlCommand").toString(), QStringLiteral("arrangement.modifier_tools"));
		QVERIFY2(item->isEnabled(), "the command the entry runs is not registered");
		CommandForm* form = formOpenedBy(item);
		QVERIFY2(form != nullptr, "Second Tool on a Modifier Key... opened no command form");
		QCOMPARE(form->windowTitle(), QStringLiteral("Second Tool on a Modifier Key"));
		QVERIFY2(form->findChild<QLabel*>(QStringLiteral("commandFormId")) == nullptr,
			"the form exposes the raw command id 'arrangement.modifier_tools'");
		for (QLabel* label : form->findChildren<QLabel*>())
		{
			QVERIFY2(!label->text().contains(QStringLiteral("arrangement.modifier_tools")), qPrintable(label->text()));
		}
		// cluster gui-1201 (UX T04, round 2): the internal preference key stays in the registry text - what List
		// Commands, the socket and MCP read - and out of the dialog a person opened from the menu.
		const ControlCommand* command = ControlRegistry::instance()->command(QStringLiteral("arrangement.modifier_tools"));
		QVERIFY(command != nullptr);
		QVERIFY2(command->description.contains(QStringLiteral("ui/modifiertools")), qPrintable(command->description));
		const QString about = aboutOf(form);
		QVERIFY2(!about.contains(QStringLiteral("ui/modifiertools")), qPrintable(about));
		QVERIFY2(!about.contains(QStringLiteral("config ")), qPrintable(about));
		QVERIFY2(about.contains(QStringLiteral("preference")), qPrintable(about));
		// The palette's detail line says a description in the same words, so a search there cannot show it either.
		QCOMPARE(commandDescriptionInWords(QStringLiteral("arrangement.modifier_tools")), about);
		QCOMPARE(form->fields().size(), 3);
		for (const QString& key : {QStringLiteral("alt"), QStringLiteral("ctrl"), QStringLiteral("shift")})
		{
			QVERIFY2(form->fields().contains(key), qPrintable(key));
		}
		// The dialog as the entry leaves it, for the evidence run that asks for it: not an assertion, a picture.
		const QString shot = qEnvironmentVariable("ZENE_SECOND_TOOL_FORM_SHOT");
		if (!shot.isEmpty())
		{
			form->resize(560, 420);  // the whole form in one picture, as the entry opens it wide enough to read
			QVERIFY2(form->grab().save(shot), qPrintable(shot));
		}
		// And it still does its job: the key a person picks is the argument the command takes.
		QVERIFY(form->setField(QStringLiteral("alt"), QStringLiteral("knife")));
		QJsonObject args;
		QString error;
		QVERIFY2(form->collect(&args, &error), qPrintable(error));
		QCOMPARE(args.value(QStringLiteral("alt")).toString(), QStringLiteral("knife"));
		form->close();
	}

	//! cluster gui-1202 (UX T04): Window > Save Memory Location... is a person's dialog. The entry names the command
	//! in words, so the form it opens leaves the raw id off its foot (gui-1129's contract, as the Second Tool form
	//! above) - and still asks for the name the command takes, and keeps the 'replace' the entry decided.
	void theSaveMemoryLocationFormLeavesOutTheRawCommandId()
	{
		QMenuBar bar;
		QMenu* window = workspaceWindowMenu(&bar);
		QVERIFY2(window != nullptr, "the Window menu was not installed");
		QAction* save = menuAction(window, {QStringLiteral("Save Memory Location...")});
		QVERIFY2(save != nullptr, "the Window menu offered no Save Memory Location...");
		QCOMPARE(save->property("controlCommand").toString(), QStringLiteral("location.save"));
		QVERIFY2(save->isEnabled(), "the command the entry runs is not registered");
		CommandForm* form = formOpenedBy(save);
		QVERIFY2(form != nullptr, "Save Memory Location... opened no command form");
		QCOMPARE(form->windowTitle(), commandName(QStringLiteral("location.save")));
		QVERIFY2(footnoteOf(form).isEmpty(), qPrintable(footnoteOf(form)));
		for (QLabel* label : form->findChildren<QLabel*>())
		{
			QVERIFY2(!label->text().contains(QStringLiteral("location.save")), qPrintable(label->text()));
		}
		QCOMPARE(form->fields(), (QStringList{QStringLiteral("name"), QStringLiteral("tick")}));
		// The dialog as the entry leaves it, for the evidence run that asks for it: not an assertion, a picture.
		const QString shot = qEnvironmentVariable("ZENE_SAVE_LOCATION_FORM_SHOT");
		if (!shot.isEmpty())
		{
			form->resize(560, 420);  // the whole form in one picture, as the entry opens it wide enough to read
			QVERIFY2(form->grab().save(shot), qPrintable(shot));
		}
		// And it still does its job: the name a person types is the argument the command takes, beside the entry's
		// own 'replace' - a name in use is refused, never replaced silently.
		QVERIFY(form->setField(QStringLiteral("name"), QStringLiteral("verse")));
		QJsonObject args;
		QString error;
		QVERIFY2(form->collect(&args, &error), qPrintable(error));
		QCOMPARE(args.value(QStringLiteral("name")).toString(), QStringLiteral("verse"));
		QCOMPARE(args.value(QStringLiteral("replace")).toBool(), false);
		form->close();
	}

	//! cluster gui-1202, the class rather than the one entry: every Window and Customise entry WorkspaceMenus.cpp
	//! builds with its `run` helper names its command in words, so the form each opens leaves the raw id off. The
	//! registry, the palette and the Command Lists dialog keep theirs, where the id is the point.
	void everyWordedWorkspaceEntryLeavesTheRawIdOffItsForm()
	{
		QMenuBar bar;
		QMenu* window = workspaceWindowMenu(&bar);
		QVERIFY2(window != nullptr, "the Window menu was not installed");
		QMenu customise;
		populateCustomiseExtras(&customise);
		QStringList problems;
		for (const WordedEntry& entry : wordedWorkspaceEntries())
		{
			const QString label = entry.path.join(QStringLiteral(" > "));
			QAction* action = workspaceEntry(window, &customise, entry.path);
			if (action == nullptr) { problems.append(QStringLiteral("%1: no such entry").arg(label)); continue; }
			if (action->property("controlCommand").toString() != entry.id)
			{
				problems.append(QStringLiteral("%1 runs %2").arg(label, action->property("controlCommand").toString()));
				continue;
			}
			const QString leak = rawIdLeak(action, entry.id);
			if (!leak.isEmpty()) { problems.append(QStringLiteral("%1: %2").arg(label, leak)); }
		}
		QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QStringLiteral(" || "))));
	}

	//! cluster gui-1201 (UX T03): Selected Track > Load a Plug-in... is a person's dialog. The entry names
	//! the command in words, so its form leaves the raw id off its foot (gui-1129's contract, as the Second
	//! Tool form above), and its instructions say the load in words a musician reads - no command id it
	//! would call, no wire flag, no catalogue position. The registry keeps its own text for
	//! control.commands_list and MCP, where those terms are the point.
	void theSelectedTrackLoadFormReadsInWordsWithoutTheWireTerms()
	{
		QMenu menu;
		LibraryCommandMenus::populateProject(&menu);
		QAction* load = menuAction(&menu, {QStringLiteral("Selected Track"), QStringLiteral("Load a Plug-in...")});
		QVERIFY2(load != nullptr, "the Selected Track menu offered no Load a Plug-in...");
		QCOMPARE(load->property("controlCommand").toString(), QStringLiteral("plugin.selected_load"));
		QVERIFY2(load->isEnabled(), "the command the entry runs is not registered");
		CommandForm* form = formOpenedBy(load);
		QVERIFY2(form != nullptr, "Load a Plug-in... opened no command form");
		QCOMPARE(form->windowTitle(), QStringLiteral("Load a Plug-in"));
		// The command's own documentation still names the route it runs and the flag it reports.
		const ControlCommand* command = ControlRegistry::instance()->command(QStringLiteral("plugin.selected_load"));
		QVERIFY(command != nullptr);
		QVERIFY2(command->description.contains(QStringLiteral("plugin.load")), qPrintable(command->description));
		QVERIFY2(command->description.contains(QStringLiteral("reversible:false")), qPrintable(command->description));
		// The dialog does not: no id at the foot, and no id, wire flag or catalogue position in its text.
		const QStringList problems = wireTermsOf(form);
		QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QStringLiteral(" | "))));
		// And it still says what the load does, and what it costs: the plug-in to choose and the undo.
		const QString about = aboutOf(form);
		QVERIFY2(about.contains(QStringLiteral("plug-in")), qPrintable(about));
		QVERIFY2(about.contains(QStringLiteral("undo")), qPrintable(about));
		QCOMPARE(form->fields(), QStringList{QStringLiteral("device")});
		// The dialog as the entry leaves it, for the evidence run that asks for it: not an assertion, a picture.
		const QString shot = qEnvironmentVariable("ZENE_SELECTED_LOAD_FORM_SHOT");
		if (!shot.isEmpty())
		{
			form->resize(560, 420);  // the whole form in one picture, as the entry opens it wide enough to read
			QVERIFY2(form->grab().save(shot), qPrintable(shot));
		}
		form->close();
	}

	//! cluster gui-1201-session-c (UX T03): Project tools > Sync > Follow MIDI Clock... (and its sibling Send MIDI
	//! Clock...) are a person's dialogs. The entry names the command in words, so the form leaves the raw id off its
	//! foot (gui-1129's contract), and its instructions carry no command id, documentation path or wire term. The
	//! registry keeps its own text for control.commands_list and MCP, where those terms are the point.
	void theSyncClockFormsReadInWordsWithoutTheWireTerms()
	{
		QMenu menu;
		LibraryCommandMenus::populateProject(&menu);
		const QList<QStringList> entries{{QStringLiteral("Follow MIDI Clock..."), QStringLiteral("clock.slave_set")},
			{QStringLiteral("Send MIDI Clock..."), QStringLiteral("clock.master_set")}};
		QStringList problems;
		for (const QStringList& entry : entries)
		{
			QAction* action = menuAction(&menu, {QStringLiteral("Sync"), entry.at(0)});
			QVERIFY2(action != nullptr, qPrintable(entry.at(0)));
			QCOMPARE(action->property("controlCommand").toString(), entry.at(1));
			QVERIFY2(action->isEnabled(), "the command the entry runs is not registered");
			// The command's own documentation still names the route it takes.
			const ControlCommand* command = ControlRegistry::instance()->command(entry.at(1));
			QVERIFY(command != nullptr);
			QVERIFY2(command->description.contains(QStringLiteral("midi.device_list")) ||
				command->description.contains(QStringLiteral("clock.get_state")), qPrintable(command->description));
			CommandForm* form = formOpenedBy(action);
			QVERIFY2(form != nullptr, qPrintable(entry.at(0)));
			for (const QString& term : clockWireTermsOf(form, entry.at(1)))
			{
				problems.append(QStringLiteral("%1: %2").arg(entry.at(0), term));
			}
			QVERIFY2(aboutOf(form).contains(QStringLiteral("clock"), Qt::CaseInsensitive), qPrintable(aboutOf(form)));
			// The dialog as the entry leaves it, for the evidence run that asks for it: not an assertion, a picture.
			const QString shot = qEnvironmentVariable("ZENE_SYNC_CLOCK_FORM_SHOT");
			if (!shot.isEmpty())
			{
				form->resize(560, 560);
				QVERIFY2(form->grab().save(QStringLiteral("%1-%2.png").arg(shot, entry.at(1))), qPrintable(shot));
			}
			form->close();
		}
		QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QStringLiteral(" | "))));
	}

	//! cluster gui-1129 (UX T04), the class rather than the three strings: every command the launcher's
	//! scene, cell and grid menus can open says its description without Markdown backticks and without a
	//! snake_case word. The registry's own text (control.commands_list, MCP) is not touched.
	void noMenuReachableFormShowsCodeSyntax()
	{
		if (Engine::getSong() == nullptr) { Engine::init(true); }
		QMenu scene;
		SessionGridMenus::populateScene(&scene, 0, QJsonObject{{QStringLiteral("name"), QStringLiteral("A")}});
		QMenu cell;
		SessionGridMenus::populateCell(&cell, 0, 0, QJsonObject{});
		QMenu grid;
		SessionGridMenus::populateGrid(&grid, 1, 1);
		QStringList ids;
		for (const QMenu* menu : {&scene, &cell, &grid}) { collectCommands(menu, &ids); }
		QVERIFY2(ids.size() >= 8, qPrintable(QStringLiteral("only %1 commands reachable").arg(ids.size())));
		QStringList bad;
		for (const QString& id : ids)
		{
			CommandForm form(CommandCall{id, {}, {}, QString(), true});
			const QString about = aboutOf(&form);
			if (about.contains(QLatin1Char('`')) || hasSnakeWord(about))
			{
				bad.append(QStringLiteral("%1 [%2]").arg(id, about.left(80)));
			}
		}
		QVERIFY2(bad.isEmpty(), qPrintable(bad.join(QStringLiteral(" | "))));
	}

	//! cluster gui-1201 (UX B08): the customizable Keyboard Shortcuts list - Project tools > Customise >
	//! Keyboard Shortcuts, the CommandListDialog over CommandLists::shortcuts() - is a window of its own,
	//! shown non-modally (showCommandList), and a session's windows need not be decorated (a tiling or kiosk
	//! desktop, and this product's own automation screen), where Escape reaches only a window that already
	//! holds the keyboard. So the list carries the control that closes it, in its own button row.
	void theCustomizableShortcutsListEndsFromItsOwnCloseControl()
	{
		CommandListDialog dialog(CommandLists::shortcuts());
		QCOMPARE(dialog.windowTitle(), QStringLiteral("Keyboard Shortcuts"));
		auto* close = dialog.findChild<QPushButton*>(QStringLiteral("closeCommandList"));
		QVERIFY2(close != nullptr, "the customizable Keyboard Shortcuts list has no in-dialog Close control");
		QVERIFY2(!close->accessibleName().isEmpty(), "the Close control has no accessible name");
		dialog.show();
		QVERIFY(dialog.isVisible());
		QVERIFY(close->isVisible());
		QTest::mouseClick(close, Qt::LeftButton);
		QVERIFY2(!dialog.isVisible(), "Close left the customizable Keyboard Shortcuts list open");
	}

	//! cluster new-p15-298: a fixed row names its target from the project, so the name is the person's data, not
	//! markup. A track called `<b>Muted</b>` must read literally in the row the entry's form fixes.
	void aFixedTargetNameIsShownAsPlainText()
	{
		Track* track = trackNamedForTheFixedRow();
		QVERIFY(track != nullptr);
		QMenu menu;
		LibraryCommandMenus::populateTrack(&menu, track);
		QAction* entry = menuAction(&menu, {QStringLiteral("Add Spacer Below...")});
		QVERIFY2(entry != nullptr, "the track menu offered no Add Spacer Below...");
		CommandForm* form = formOpenedBy(entry);
		QVERIFY2(form != nullptr, "Add Spacer Below... opened no command form");
		QLabel* value = form->findChild<QLabel*>(QStringLiteral("fixed:track"));
		QVERIFY2(value != nullptr, "the form has no fixed row for the track it acts on");
		QVERIFY2(value->text().contains(QStringLiteral("<b>Muted</b>")), qPrintable(value->text()));
		QVERIFY2(value->textFormat() == Qt::PlainText,
			qPrintable(QStringLiteral("the fixed row renders the project's own name '%1' as rich text").arg(value->text())));
		form->close();
	}

	//! cluster gui-1202 (UX T04): Launcher > Record What I Played Into a Cell... is a person's dialog. The entry
	//! names the command in words, so the form it opens leaves the raw id off its foot (gui-1129's contract, as
	//! the Grid Size, Second Tool and Save Memory Location forms above) - and still asks for the cell the notes
	//! land in.
	void theLauncherCaptureFormLeavesOutTheRawCommandId()
	{
		if (Engine::getSong() == nullptr) { Engine::init(true); }
		QMenuBar bar;
		const QList<QMenu*> menus = recordLaunchMenus(&bar);
		QAction* capture = menuEntryIn(menus, {QStringLiteral("Record What I Played Into a Cell...")});
		QVERIFY2(capture != nullptr, "the Launcher menu offered no Record What I Played Into a Cell...");
		QCOMPARE(capture->property("controlCommand").toString(), QStringLiteral("session.capture_to_slot"));
		QVERIFY2(capture->isEnabled(), "the command the entry runs is not registered");
		CommandForm* form = formOpenedBy(capture);
		QVERIFY2(form != nullptr, "Record What I Played Into a Cell... opened no command form");
		QCOMPARE(form->windowTitle(), commandName(QStringLiteral("session.capture_to_slot")));
		QVERIFY2(footnoteOf(form).isEmpty(), qPrintable(footnoteOf(form)));
		for (const QLabel* label : form->findChildren<QLabel*>())
		{
			QVERIFY2(!label->text().contains(QStringLiteral("session.capture_to_slot")), qPrintable(label->text()));
		}
		// It still asks for the cell it lands in, and the arguments go where the fields say.
		QCOMPARE(form->fields().size(), 4);
		for (const char* key : {"track", "scene", "instrument", "bars"})
		{
			QVERIFY2(form->fields().contains(QLatin1String(key)), key);
		}
		QVERIFY(form->setField(QStringLiteral("track"), 1));
		QVERIFY(form->setField(QStringLiteral("scene"), 0));
		QJsonObject args;
		QString error;
		QVERIFY2(form->collect(&args, &error), qPrintable(error));
		QCOMPARE(args.value(QStringLiteral("track")).toInt(), 1);
		QCOMPARE(args.value(QStringLiteral("scene")).toInt(), 0);
		// The dialog the entry leaves on screen, for the evidence run that asks for it: not an assertion, a picture.
		const QString shot = qEnvironmentVariable("ZENE_LAUNCHER_CAPTURE_FORM_SHOT");
		if (!shot.isEmpty())
		{
			form->resize(560, 460);  // the whole form in one picture, as the entry opens it wide enough to read
			QVERIFY2(form->grab().save(shot), qPrintable(shot));
		}
		form->close();
	}

	//! cluster gui-1202, the class rather than the one entry: every Record and Launcher entry RecordLaunchMenus.cpp
	//! builds with its `run` helper names its command in words, so the form each opens leaves the raw id off its
	//! foot. The registry, the palette and the Command Lists dialog keep theirs, where the id is the point.
	void everyWordedRecordAndLauncherEntryLeavesTheRawIdOffItsForm()
	{
		if (Engine::getSong() == nullptr) { Engine::init(true); }
		QMenuBar bar;
		const QList<QMenu*> menus = recordLaunchMenus(&bar);
		QVERIFY2(menus.size() == 2, qPrintable(QStringLiteral("the bar holds %1 of the two menus").arg(menus.size())));
		QStringList problems;
		for (const WordedEntry& entry : wordedRecordLaunchEntries())
		{
			const QString label = entry.path.join(QStringLiteral(" > "));
			QAction* action = menuEntryIn(menus, entry.path);
			if (action == nullptr) { problems.append(QStringLiteral("%1: no such entry").arg(label)); continue; }
			if (action->property("controlCommand").toString() != entry.id)
			{
				problems.append(QStringLiteral("%1 runs %2").arg(label, action->property("controlCommand").toString()));
				continue;
			}
			const QString leak = rawIdLeak(action, entry.id);
			if (!leak.isEmpty()) { problems.append(QStringLiteral("%1: %2").arg(label, leak)); }
		}
		QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QStringLiteral(" || "))));
	}
};

QTEST_MAIN(CommandFormTest)
#include "CommandFormTest.moc"
