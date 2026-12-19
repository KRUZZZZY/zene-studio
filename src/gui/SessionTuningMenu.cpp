/*
 * SessionTuningMenu.cpp - Edit > Session Tuning: load a Scala scale or keymap, reset, publish over MTS-ESP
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

#include "SessionTuningMenu.h"

#include <QAction>
#include <QApplication>
#include <QFileDialog>
#include <QJsonObject>
#include <QMenu>
#include <QMessageBox>
#include <QSignalBlocker>
#include <QStatusBar>

#include "ControlRegistry.h"
#include "GuiApplication.h"
#include "Keymap.h"
#include "MainWindow.h"
#include "UnattendedRun.h"

namespace lmms::gui
{

namespace
{

std::function<QString(const QString&)> s_picker;

QString pick(const QString& filter)
{
	if (s_picker) { return s_picker(filter); }
	return QFileDialog::getOpenFileName(QApplication::activeWindow(), QMenu::tr("Session Tuning"), QString(), filter);
}

//! The words a refused entry says: the entry's own name, never the control command's id, which means
//! nothing to whoever clicked - and one sentence that offers a way forward. A status bar elides a line
//! wider than the window, so it gets this pair and nothing else; the registry's own reason - a path and
//! the parser's detail - belongs in the warning box, which wraps it (gui-1202).
struct RefusalWords
{
	QString what;
	QString forward;
};

//! The pair for @a command, the control command an entry of this menu dispatches. Every entry
//! addSessionTuningMenu() adds is named here, so no refusal reaches the screen as a command id.
RefusalWords refusalWords(const QString& command)
{
	if (command == QLatin1String("mts.load_scale"))
	{
		return {QMenu::tr("Could not load the Scala scale"),
			QMenu::tr("Choose a valid .scl file; the current tuning is unchanged.")};
	}
	if (command == QLatin1String("mts.load_keymap"))
	{
		return {QMenu::tr("Could not load the keymap"),
			QMenu::tr("Choose a valid .kbm file; the current tuning is unchanged.")};
	}
	if (command == QLatin1String("mts.reset"))
	{
		return {QMenu::tr("Could not reset the session tuning"),
			QMenu::tr("Try again; the current tuning is unchanged.")};
	}
	return {QMenu::tr("Could not publish over MTS-ESP"), QMenu::tr("Map every key (or reset to 12-TET) if the table has unmapped keys; "
		"otherwise install the MTS-ESP library, then try again.")};
}

//! The warning box a refused entry raises: a real dialog, so the whole reason is read (a status bar
//! elides a long one), shown but never exec()'ed - an agent instance has nobody to click it and a nested
//! loop there is a wait that never comes back (UnattendedRun.h, task #625) - and raised to the keyboard
//! the way ClipEffectsDialog and SafeStartPrompt raise theirs, so it is noticed over the window the menu
//! closed back to (gui-1201). @a forward is its informative line: what went wrong is the reason, what to
//! do about it is the second line, and a reason on its own is not actionable (gui-1202).
void showRefusalBox(QWidget* parent, const QString& reason, const QString& forward)
{
	auto* box = new QMessageBox(QMessageBox::Warning, QMenu::tr("Session Tuning"), reason, QMessageBox::Ok, parent);
	box->setObjectName(QStringLiteral("sessionTuningRefusal"));
	box->setInformativeText(forward);
	box->setAttribute(Qt::WA_DeleteOnClose);
	box->setWindowModality(Qt::NonModal);
	box->show();
	box->raise();
	box->activateWindow();
}

//! A refusal in an instance driven by an agent: the reason is logged, raised as the warning box the
//! expected use names, and said in the main window's status bar - where it can still be read once the
//! box is gone, as ControlCommandsShell says the refusals of its own menu actions (gui-1129, gui-1201).
//! The status bar says @a words only: the id @a command and the reason @a reason are the log's and the
//! box's, and putting them on that line is what left it clipped and unactionable (gui-1202).
void sayUnattendedRefusal(const QString& command, const RefusalWords& words, const QString& reason)
{
	qWarning("%s refused: %s", qPrintable(command), qPrintable(reason));
	MainWindow* window = getGUI() != nullptr ? getGUI()->mainWindow() : nullptr;
	if (window == nullptr) { return; }
	showRefusalBox(window, reason, words.forward);
	window->statusBar()->showMessage(QStringLiteral("%1. %2").arg(words.what, words.forward), 8000);
}

void run(const QString& command, const QJsonObject& args = QJsonObject{})
{
	const ControlResult result = ControlRegistry::instance()->invoke(command, args);
	if (result.ok) { return; }
	const RefusalWords words = refusalWords(command);
	if (isUnattendedRun()) { sayUnattendedRefusal(command, words, result.errorMessage); }
	else
	{
		QMessageBox::warning(QApplication::activeWindow(), QMenu::tr("Session Tuning"),
			QStringLiteral("%1.\n\n%2\n\n%3").arg(words.what, result.errorMessage, words.forward));
	}
}

struct TuningItems
{
	QAction* line;
	QAction* master;
};

void showState(const TuningItems& items)
{
	const ControlResult state = ControlRegistry::instance()->invoke(QStringLiteral("mts.get_state"), QJsonObject{});
	items.line->setText(state.ok ? sessionTuningStatusText(state.result) : state.errorMessage);
	const QSignalBlocker block(items.master);
	items.master->setChecked(state.result.value(QStringLiteral("mts_master")).toBool());
	const QString library = state.result.value(QStringLiteral("mts_library")).toString();
	items.master->setEnabled(state.ok && !library.isEmpty() && library != QStringLiteral("absent"));
}

void addLoad(QMenu* menu, const QString& text, const char* command, const QString& filter, const TuningItems& items)
{
	QAction* load = menu->addAction(text);
	load->setData(QString::fromLatin1(command));
	QObject::connect(load, &QAction::triggered, menu, [command, filter, items] {
		const QString path = pick(filter);
		if (path.isEmpty()) { return; }
		run(QString::fromLatin1(command), {{QStringLiteral("path"), path}});
		showState(items);
	});
}

} // namespace

void setSessionTuningPicker(std::function<QString(const QString&)> picker) { s_picker = std::move(picker); }

QString sessionTuningStatusText(const QJsonObject& state)
{
	if (!state.value(QStringLiteral("active")).toBool()) { return QMenu::tr("12-TET (no session table)"); }
	// mts.get_state reports the Scala files' own description lines, not their paths.
	const QString scale = state.value(QStringLiteral("scale")).toString();
	const QString keymap = state.value(QStringLiteral("keymap")).toString();
	QString text = scale.isEmpty() ? QMenu::tr("Session table active (%1)").arg(state.value(QStringLiteral("source")).toString())
		: QMenu::tr("Scale: %1").arg(scale);
	// A default Keymap (the identity mapping) describes itself as "empty" (translated): not worth a word.
	if (!keymap.isEmpty() && keymap != Keymap().getDescription()) { text += QMenu::tr(", keymap: %1").arg(keymap); }
	if (state.value(QStringLiteral("mts_master")).toBool()) { text += QMenu::tr(", published over MTS-ESP"); }
	return text;
}

QMenu* addSessionTuningMenu(QMenu* menu)
{
	QMenu* tuning = menu->addMenu(QMenu::tr("Session Tuning"));
	QAction* line = tuning->addAction(QString());
	line->setEnabled(false);
	line->setData(QStringLiteral("mts.get_state"));
	tuning->addSeparator();
	QAction* master = new QAction(QMenu::tr("Publish as MTS-ESP Master"), tuning);
	const TuningItems items{line, master};
	addLoad(tuning, QMenu::tr("Load Scala Scale..."), "mts.load_scale", QMenu::tr("Scala scale (*.scl)"), items);
	addLoad(tuning, QMenu::tr("Load Keymap..."), "mts.load_keymap", QMenu::tr("Scala keymap (*.kbm)"), items);
	QAction* reset = tuning->addAction(QMenu::tr("Reset to 12-TET"));
	reset->setData(QStringLiteral("mts.reset"));
	QObject::connect(reset, &QAction::triggered, tuning, [items] { run(QStringLiteral("mts.reset")); showState(items); });
	tuning->addSeparator();
	master->setCheckable(true);
	master->setData(QStringLiteral("mts.master_set"));
	tuning->addAction(master);
	QObject::connect(master, &QAction::triggered, tuning, [items](bool on) {
		run(QStringLiteral("mts.master_set"), {{QStringLiteral("enabled"), on}});
		showState(items);
	});
	QObject::connect(tuning, &QMenu::aboutToShow, tuning, [items] { showState(items); });
	showState(items);
	return tuning;
}

} // namespace lmms::gui
