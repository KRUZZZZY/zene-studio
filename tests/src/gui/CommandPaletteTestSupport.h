/*
 * CommandPaletteTestSupport.h - the palette suite's fixtures: the fake commands, the row lookups and the
 * one driver that presses a key on a real palette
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

/*! The fixtures CommandPaletteTest.cpp drives: the fake commands the palette lists (`palettetest.*`, one of
 *  them the real `safestart.clear`), the row finders, the result-line reader, the modal-answer helper and the
 *  one key driver, all reading the REAL palette widget. They lived in the test file's anonymous namespace
 *  until the suite outgrew the 500-code-line ratchet; nothing here asserts anything - every assertion stays in
 *  CommandPaletteTest.cpp, one per line, where the diff of a test can be read. */

#ifndef LMMS_TESTS_COMMAND_PALETTE_TEST_SUPPORT_H
#define LMMS_TESTS_COMMAND_PALETTE_TEST_SUPPORT_H

#include <QtTest>

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMetaObject>
#include <QTimer>
#include <QTranslator>
#include <QTreeWidget>

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <functional>

#include "CommandPalette.h"
#include "ControlRegistry.h"
#include "GuiApplication.h"

namespace lmms::gui::commandpalettetest
{

class PaletteWarningTranslator : public QTranslator
{
public:
	QString translate(const char* context, const char* sourceText, const char* disambiguation, int n) const override
	{
		Q_UNUSED(disambiguation)
		Q_UNUSED(n)
		if (qstrcmp(context, "CommandMetadata") == 0 && qstrcmp(sourceText, "This cannot be undone.") == 0)
		{
			return QStringLiteral("translated irreversible warning");
		}
		return {};
	}
};

inline int g_noopRuns = 0;
//! The arguments the last fake was handed: what a run dispatched, as the command itself saw it.
inline QJsonObject g_lastArgs;

inline void registerFakes()
{
	ControlRegistry* registry = ControlRegistry::instance();
	auto add = [registry](const char* id, QJsonObject args, QStringList needs, bool counts, bool refuses = false) {
		ControlCommand cmd;
		cmd.id = QLatin1String(id);
		cmd.group = cmd.id.section(QLatin1Char('.'), 0, 0);
		cmd.verb = cmd.id.section(QLatin1Char('.'), 1);
		cmd.description = QStringLiteral("A fake for the palette test. It does nothing else.");
		cmd.argsSchema = args;
		cmd.resultSchema = QJsonObject{{QStringLiteral("type"), QStringLiteral("object")}};
		cmd.requiresDecl = needs;
		cmd.requiresEngine = false;
		cmd.handler = [counts, refuses](const QJsonObject& given) {
			g_lastArgs = given;
			if (refuses) { return ControlResult::failure(ControlErrorKind::Refused, QStringLiteral("the fake refuses on purpose")); }
			if (counts) { ++g_noopRuns; }
			return ControlResult::success(QJsonObject());
		};
		if (!registry->hasCommand(cmd.id)) { registry->registerCommand(cmd); }  // a real command is used as it is
	};
	const QJsonObject none{{QStringLiteral("type"), QStringLiteral("object")}};
	add("palettetest.noop", none, {}, true);
	add("palettetest.needs_arg", QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
		{QStringLiteral("properties"), QJsonObject{{QStringLiteral("x"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}}}},
		{QStringLiteral("required"), QJsonArray{QStringLiteral("x")}}}, {}, false);
	add("palettetest.needs_human", none, {QStringLiteral("human")}, false);
	add("palettetest.in_a_menu", none, {}, false);
	add("palettetest.optional", QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
		{QStringLiteral("properties"), QJsonObject{{QStringLiteral("level"), QJsonObject{{QStringLiteral("type"), QStringLiteral("integer")}}}}}},
		{}, true);
	// A command that runs and refuses: the palette has to keep its reason on screen.
	add("palettetest.fails", none, {}, false, true);
	// new-p14-453: a required argument the selection fills and an optional one that declares its own default.
	add("palettetest.defaults", QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
		{QStringLiteral("properties"), QJsonObject{{QStringLiteral("track"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}},
			{QStringLiteral("mode"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}, {QStringLiteral("default"), QStringLiteral("auto")}}}}},
		{QStringLiteral("required"), QJsonArray{QStringLiteral("track")}}}, {}, true);
	// A real id the reversibility table classes irreversible (the registry already has it): the flag comes from the table.
	add("safestart.clear", none, {}, false);
}

inline bool hasLabel(const QList<PaletteEntry>& entries, const QString& label)
{
	return std::any_of(entries.begin(), entries.end(), [&](const PaletteEntry& e) { return e.label == label; });
}

inline bool hasCommand(const QList<PaletteEntry>& entries, const QString& id)
{
	return std::any_of(entries.begin(), entries.end(), [&](const PaletteEntry& e) { return e.command == id; });
}

inline PaletteEntry entryFor(const QList<PaletteEntry>& entries, const QString& id)
{
	const auto found = std::find_if(entries.begin(), entries.end(), [&](const PaletteEntry& e) { return e.command == id; });
	return found != entries.end() ? *found : PaletteEntry();
}

//! The product's own View > Command Palette... entry, found by the command it declares. The View menu
//! rebuilds itself on show (MainWindow::updateViewMenu), so it is asked to rebuild first - the way the
//! palette's own walk does - and the live action is returned.
inline QAction* paletteEntry(QMenuBar* bar)
{
	for (QAction* top : bar->actions())
	{
		QMenu* menu = top->menu();
		if (menu == nullptr) { continue; }
		QMetaObject::invokeMethod(menu, "aboutToShow");
		for (QAction* entry : menu->actions())
		{
			if (entry->property("controlCommand").toString() == QStringLiteral("window.command_palette")) { return entry; }
		}
	}
	return nullptr;
}

//! The palette on screen, or nullptr when none is visible (a closed one is deleted).
inline CommandPalette* openPalette()
{
	for (QWidget* widget : QApplication::topLevelWidgets())
	{
		auto* palette = qobject_cast<CommandPalette*>(widget);
		if (palette != nullptr && palette->isVisible()) { return palette; }
	}
	return nullptr;
}

//! The list row whose ID column is @a id, or -1.
inline int rowOfId(const QTreeWidget* list, const QString& id)
{
	for (int row = 0; row < list->topLevelItemCount(); ++row)
	{
		if (list->topLevelItem(row)->text(3) == id) { return row; }
	}
	return -1;
}

//! The palette's own result line - the one place a refused, declined or failed run says why.
inline QString statusText(const CommandPalette& palette)
{
	for (QLabel* label : palette.findChildren<QLabel*>()) { if (label->accessibleName() == QStringLiteral("Last result")) { return label->text(); } }
	return QString();
}

//! Runs @a action and answers the modal confirmation it asks with @a answer, from inside the question's own
//! event loop (a zero-delay timer, so nothing waits on wall-clock time). Answers whether anything was asked.
inline bool answerWhileRunning(QObject* owner, const std::function<void()>& action, QMessageBox::StandardButton answer)
{
	bool asked = false;
	QTimer timer;
	timer.setSingleShot(true);
	QObject::connect(&timer, &QTimer::timeout, owner, [&asked, answer] {
		auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
		if (box == nullptr) { return; }
		if (QAbstractButton* button = box->button(answer)) { asked = true; button->click(); }
	});
	timer.start(0);
	action();
	timer.stop();
	return asked;
}

//! A palette over @a bar (parented to @a host) filtered by @a query, shown, with Return pressed on its top
//! row with @a mods - what the person's key does. Answers whether it is STILL on screen, and in @a line the
//! result line it leaves; false also when the query matched nothing.
inline bool enterOnTopRow(QMenuBar* bar, QWidget* host, const QString& query, Qt::KeyboardModifiers mods, QString* line)
{
	CommandPalette palette(bar, host);
	palette.setQuery(query);
	QLineEdit* filter = palette.findChild<QLineEdit*>();
	if (palette.shown().isEmpty() || filter == nullptr) { return false; }
	palette.show();
	QTest::keyClick(filter, Qt::Key_Return, mods);
	if (line != nullptr) { *line = statusText(palette); }
	return palette.isVisible();
}

//! How many steps the project's journal can undo right now (`control.undo_depth`'s `depth`).
inline int undoDepth()
{
	return ControlRegistry::instance()->invoke(QStringLiteral("control.undo_depth")).result.value(QStringLiteral("depth")).toInt(-1);
}

} // namespace lmms::gui::commandpalettetest

#endif // LMMS_TESTS_COMMAND_PALETTE_TEST_SUPPORT_H
