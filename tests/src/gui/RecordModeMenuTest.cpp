/*
 * RecordModeMenuTest.cpp - Q050-094: the record mode is ONE control for MIDI and audio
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

/*! The Record menu's "Record Mode" submenu and the header's Rec mode readout offer the same three
 *  choices (Overdub, Replace, Keep History) that transport.record_options takes, and choosing one
 *  in either place runs that command: the preference changes, and so does what the other control
 *  shows. The menu is installed on a bare QMenuBar exactly as the shell installs it, and its
 *  actions are triggered, not the command called. */

#include <QtTest>

#include <QAction>
#include <QApplication>
#include <QFontMetrics>
#include <QLabel>
#include <QLayout>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>

#include "CommandForm.h"
#include "ControlRegistry.h"
#include "DesignTokens.h"
#include "Engine.h"
#include "RecordLaunchMenus.h"
#include "RecordOptions.h"
#include "TransportReadouts.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

QMenu* recordMenu(QMainWindow& window)
{
	return window.findChild<QMenu*>(QStringLiteral("recordMenu"));
}

//! The Record menu's own entry with @a label (the person's way in), or nullptr.
QAction* recordEntry(QMenu* record, const QString& label)
{
	if (record == nullptr) { return nullptr; }
	for (QAction* action : record->actions())
	{
		if (action->menu() == nullptr && action->text() == label) { return action; }
	}
	return nullptr;
}

//! The text of the label @a name inside @a form (its object name is the form's own, CommandForm.cpp).
QString formText(const CommandForm* form, const char* name)
{
	auto* label = form->findChild<QLabel*>(QLatin1String(name));
	return label != nullptr ? label->text() : QString();
}

//! The product's own window.screenshot of @a form now up (window=active, the command the control socket serves in
//! src/gui/ControlCommandsShell.cpp); the offscreen platform keeps no active-window bookkeeping of its own, so when
//! it names another window the form's own grab() renders it, and the log says which one did.
bool captureForm(QWidget* form, const QString& path)
{
	form->activateWindow();
	QCoreApplication::processEvents();
	if (QApplication::activeWindow() == form)
	{
		const ControlResult taken = ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
		if (taken.ok)
		{
			qInfo() << "captured the count-in form with window.screenshot window=active:" << path;
			return true;
		}
	}
	qInfo() << "captured the count-in form with its own grab() (no active window on this platform):" << path;
	return form->grab().save(path, "PNG");
}

QMenu* recordModeSubmenu(QMainWindow& window)
{
	QMenu* record = recordMenu(window);
	if (record == nullptr) { return nullptr; }
	for (QAction* action : record->actions())
	{
		if (action->menu() != nullptr && action->text() == QObject::tr("Record Mode")) { return action->menu(); }
	}
	return nullptr;
}

//! The room ReadoutField::paintEvent draws the value into, as it computes it.
int valueRoom(const ReadoutField* field)
{
	return field->rect().adjusted(tokens::space::md, tokens::space::xs, -tokens::space::md, -tokens::space::xs).width();
}

//! The value as ReadoutField::paintEvent paints it (the same metrics and elide mode): the whole value when it
//! fits the field's room, and an ellipsis when it does not.
QString paintedValue(const ReadoutField* field)
{
	return QFontMetrics(tokens::font(tokens::TextRole::Display)).elidedText(field->valueText(), Qt::ElideRight,
		valueRoom(field));
}

} // namespace

class RecordModeMenuTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
		recordoptions::setOptions({});
	}

	void cleanupTestCase()
	{
		recordoptions::setOptions({});
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! The submenu is titled for both media, lists every mode the command takes, and each entry
	//! runs transport.record_options and leaves itself checked the next time the menu opens.
	void theRecordMenuOffersTheThreeModesAndEachOneRunsTheCommand()
	{
		QMainWindow window;
		installRecordLaunchMenus(window.menuBar());
		QMenu* sub = recordModeSubmenu(window);
		QVERIFY2(sub != nullptr, "the Record menu has no 'Record Mode' submenu (it was titled '(MIDI)')");

		const QStringList names = recordoptions::modeNames();
		QCOMPARE(names, (QStringList{QStringLiteral("overdub"), QStringLiteral("replace"), QStringLiteral("keep_history")}));
		QCOMPARE(sub->actions().size(), names.size());
		for (int i = 0; i < names.size(); ++i)
		{
			QAction* action = sub->actions().at(i);
			const auto mode = static_cast<recordoptions::Mode>(i);
			QCOMPARE(action->text(), recordoptions::modeChoice(mode));
			QCOMPARE(action->toolTip(), recordoptions::modeScope(mode));
			QCOMPARE(action->property("controlCommand").toString(), QStringLiteral("transport.record_options"));
			action->trigger();
			QVERIFY2(recordoptions::options().mode == mode, qPrintable(names.at(i)));
		}
		// The submenu names what the last choice does to audio as well as MIDI.
		QVERIFY(recordoptions::modeScope(recordoptions::Mode::KeepHistory).contains(QStringLiteral("take lane")));

		recordoptions::setOptions({});
		QMetaObject::invokeMethod(sub, "aboutToShow");
		QVERIFY(sub->actions().at(0)->isChecked());
		sub->actions().at(1)->trigger();
		QMetaObject::invokeMethod(sub, "aboutToShow");
		QVERIFY(sub->actions().at(1)->isChecked() && !sub->actions().at(0)->isChecked());
	}

	//! The header's Rec mode readout offers the same three choices (right-click) and takes typed words.
	void theHeaderReadoutOffersTheSameThreeChoices()
	{
		recordoptions::setOptions({});
		TransportReadouts readouts;
		ReadoutField* field = readouts.recordMode();
		QVERIFY(field != nullptr);
		QCOMPARE(field->actions().size(), 3);
		QCOMPARE(field->valueText(), recordoptions::modeLabel(recordoptions::Mode::Overdub));

		field->actions().at(2)->trigger();  // Keep History
		QVERIFY(recordoptions::options().mode == recordoptions::Mode::KeepHistory);
		readouts.tick();  // the readouts' periodic sync follows a mode set elsewhere
		for (int i = 0; i < 14; ++i) { readouts.tick(); }
		QCOMPARE(field->valueText(), QStringLiteral("Keep History"));
		QVERIFY2(field->toolTip().contains(recordoptions::modeScope(recordoptions::Mode::KeepHistory)), qPrintable(field->toolTip()));

		field->actions().at(1)->trigger();
		QVERIFY(recordoptions::options().mode == recordoptions::Mode::Replace);
		recordoptions::setOptions({});
	}

	//! gui-1201: the main transport shows the whole Rec mode, not an elided one. The strip has room to spare at
	//! the 1600 px working size, so every readout is laid out at its own size hint; a size hint a fraction of a
	//! pixel short of the value makes the paint elide it ("Overdub" as "Overd..."), which is what the GUI sweep
	//! saw on a fresh project's header. Each mode is checked, because choosing one changes the text in place.
	void theRecModeReadoutPaintsItsWholeValueAtItsOwnSizeHint()
	{
		recordoptions::setOptions({});
		// The header's own situation without the whole window: the strip has room to spare at the working size, so
		// the readouts are laid out at their size hint and every field is given its own (measured on the real
		// header: Tempo 54/54, Position 66/66, Rec mode 98/98 - width against size hint).
		TransportReadouts readouts;
		ReadoutField* field = readouts.recordMode();
		QVERIFY(field != nullptr);

		for (const recordoptions::Mode mode : {recordoptions::Mode::Overdub, recordoptions::Mode::Replace,
			recordoptions::Mode::KeepHistory})
		{
			field->actions().at(static_cast<int>(mode))->trigger();  // the field's own right-click choice
			for (int i = 0; i < 15; ++i) { readouts.tick(); }  // the readout's periodic sync picks the mode up
			QCOMPARE(field->valueText(), recordoptions::modeLabel(mode));
			// A longer label makes the readouts ask for more room; the strip re-fits to what they ask for.
			readouts.resize(readouts.sizeHint());
			readouts.layout()->activate();
			QVERIFY2(field->width() >= field->sizeHint().width(),
				qPrintable(QStringLiteral("the layout gave the field %1 px, less than the %2 px it asks for")
					.arg(field->width()).arg(field->sizeHint().width())));
			QVERIFY2(paintedValue(field) == field->valueText(),
				qPrintable(QStringLiteral("the header paints \"%1\" as \"%2\" in the %3 px its own size hint asks for")
					.arg(field->valueText(), paintedValue(field)).arg(field->width())));
		}
		recordoptions::setOptions({});
	}

	//! gui-1201-session-dialog-count-in-t04: Record > Count-In and Pre-Roll... is a person's dialog. Its entry
	//! names the command in words, so the form it opens is titled with them and leaves the raw command id off
	//! its foot (gui-1129's contract, as the launcher's Grid Size... does), and its instructions say the bars,
	//! the three modes and the undo in words instead of the argument keys, the wire keys of the reply and the
	//! comp.take_select id the registry text speaks. The registry keeps that text: the script, the socket and
	//! MCP still read the keys.
	void theCountInFormReadsInWordsWithoutTheCommandId()
	{
		const ControlCommand* options = ControlRegistry::instance()->command(QStringLiteral("transport.record_options"));
		QVERIFY2(options != nullptr, "transport.record_options is not registered");
		QVERIFY2(options->description.contains(QStringLiteral("count_in_bars")), qPrintable(options->description));
		QVERIFY2(options->description.contains(QStringLiteral("comp.take_select")), qPrintable(options->description));

		QMainWindow window;
		installRecordLaunchMenus(window.menuBar());
		QAction* entry = recordEntry(recordMenu(window), QObject::tr("Count-In and Pre-Roll..."));
		QVERIFY2(entry != nullptr, "the Record menu offered no Count-In and Pre-Roll...");
		QCOMPARE(entry->property("controlCommand").toString(), QStringLiteral("transport.record_options"));
		QVERIFY2(entry->isEnabled(), "the command the entry runs is not registered");

		entry->trigger();  // the entry itself, not the command: the entry opens the form
		CommandForm* form = window.findChild<CommandForm*>(QStringLiteral("commandForm"));
		QVERIFY2(form != nullptr, "Count-In and Pre-Roll... opened no command form");
		const QString about = formText(form, "commandFormAbout");
		QVERIFY2(!about.contains(QStringLiteral("count_in")), qPrintable(about));
		QVERIFY2(!about.contains(QStringLiteral("pre_roll")), qPrintable(about));
		QVERIFY2(!about.contains(QStringLiteral("comp.take_select")), qPrintable(about));
		QVERIFY2(!about.contains(QStringLiteral("_scope")), qPrintable(about));
		QVERIFY2(!about.contains(QLatin1Char('`')), qPrintable(about));
		QVERIFY2(about.contains(QObject::tr("Overdub")) && about.contains(QObject::tr("Replace"))
			&& about.contains(QObject::tr("Keep History")), qPrintable(about));
		QVERIFY2(about.contains(QStringLiteral("Undo")), qPrintable(about));
		QVERIFY2(form->findChild<QLabel*>(QStringLiteral("commandFormId")) == nullptr,
			"the form exposes the raw command id 'transport.record_options'");
		for (QLabel* label : form->findChildren<QLabel*>())
		{
			QVERIFY2(!label->text().contains(QStringLiteral("transport.record_options")), qPrintable(label->text()));
		}
		// The fields are still the command's own three, so the form still does its job.
		QCOMPARE(form->fields().size(), 3);
		for (const QString& key : {QStringLiteral("count_in_bars"), QStringLiteral("pre_roll_bars"), QStringLiteral("mode")})
		{
			QVERIFY2(form->fields().contains(key), qPrintable(key));
		}
		// The entry's words are the dialog's own name, now that the id is off its foot.
		QCOMPARE(form->windowTitle(), QObject::tr("Count-In and Pre-Roll"));
		// The dialog as the entry leaves it, for the evidence run that asks for it: not an assertion, a picture.
		const QString shot = qEnvironmentVariable("ZENE_COUNT_IN_FORM_SHOT");
		if (!shot.isEmpty())
		{
			form->resize(620, 460);  // the whole form, as the entry opens it wide enough to read
			QVERIFY2(captureForm(form, shot), qPrintable(shot));
		}
		form->close();
	}
};

QTEST_MAIN(RecordModeMenuTest)
#include "RecordModeMenuTest.moc"
