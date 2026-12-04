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
 *  actions are triggered, not the command called.
 *  The menu's two settings dialogs (Count-In and Pre-Roll..., Metronome Sound and Level...) are a
 *  musician's forms: the entry names the settings in words, so the form says them in words and
 *  leaves the raw command id off its foot (gui-1204). */

#include <QtTest>

#include <QAction>
#include <QApplication>
#include <QFontMetrics>
#include <QLabel>
#include <QLayout>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QRegularExpression>
#include <QSet>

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

QMenu* recordModeSubmenu(QMainWindow& window)
{
	QMenu* record = window.findChild<QMenu*>(QStringLiteral("recordMenu"));
	if (record == nullptr) { return nullptr; }
	for (QAction* action : record->actions())
	{
		if (action->menu() != nullptr && action->text() == QObject::tr("Record Mode")) { return action->menu(); }
	}
	return nullptr;
}

//! The Record menu's entry @a label (the entry a person opens the dialog from), or nullptr.
QAction* recordEntry(QMenu* record, const QString& label)
{
	for (QAction* action : record->actions())
	{
		if (action->menu() == nullptr && action->text() == label) { return action; }
	}
	return nullptr;
}

//! The text of the form's about line, and of the id it keeps at its foot (theme 4).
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

//! Whether @a text still has a snake_case word a person would trip over (a dotted id or a path is not one).
bool hasSnakeWord(const QString& text)
{
	static const QRegularExpression snake(
		QStringLiteral("(?<![\\w./])[a-z][a-z0-9]*(?:_[a-z0-9]+)+(?![\\w/])"));
	return snake.match(text).hasMatch();
}

//! The control-API terms a musician's dialog still shows (Luna's T03): the raw command id at its foot or
//! in a label, and in its instructions the quoted keys a script sends, the reply it reads, the config
//! file it writes, or another command id. Empty for a dialog that reads as prose.
QStringList apiTermsOf(const CommandForm* form)
{
	QStringList found;
	if (!footnoteOf(form).isEmpty()) { found.append(QStringLiteral("the foot shows '%1'").arg(footnoteOf(form))); }
	for (const QLabel* label : form->findChildren<QLabel*>())
	{
		if (label->text().contains(QStringLiteral("transport."))) { found.append(label->text()); }
	}
	const QString about = aboutOf(form);
	for (const char* term : {"'", "\"", "reply", "config file", "with no arguments", "reads them"})
	{
		if (about.contains(QLatin1String(term))) { found.append(QStringLiteral("'%1' in the instructions").arg(QLatin1String(term))); }
	}
	if (hasSnakeWord(about)) { found.append(QStringLiteral("a snake_case word in the instructions")); }
	return found;
}

//! The form @a action opened, driven by the entry itself: the command form that was not on screen before
//! it ran, or nullptr when the entry opened none.
CommandForm* formOpenedBy(QAction* action)
{
	QSet<QWidget*> before;
	for (QWidget* widget : QApplication::topLevelWidgets())
	{
		if (qobject_cast<CommandForm*>(widget) != nullptr) { before.insert(widget); }
	}
	action->trigger();
	CommandForm* opened = nullptr;
	for (QWidget* widget : QApplication::topLevelWidgets())
	{
		auto* form = qobject_cast<CommandForm*>(widget);
		if (form != nullptr && form->isVisible() && !before.contains(widget)) { opened = form; }
	}
	return opened;
}

//! A Record menu entry that opens a settings dialog, and what its dialog must say.
struct RecordDialogCase
{
	const char* label;
	const char* id;
	QStringList fields;        // the schema's arguments, in the order QJsonObject keeps them (sorted)
	QStringList words;         // what the instructions say in a musician's words
	const char* registryTerm;  // the wire word the registry keeps for control.commands_list and MCP
};

const QList<RecordDialogCase>& recordDialogCases()
{
	static const QList<RecordDialogCase> cases{
		{"Count-In and Pre-Roll...", "transport.record_options",
			{QStringLiteral("count_in_bars"), QStringLiteral("mode"), QStringLiteral("pre_roll_bars")},
			{QStringLiteral("count-in"), QStringLiteral("pre-roll"), QStringLiteral("Overdub"), QStringLiteral("Undo")},
			"count_in_bars"},
		{"Metronome Sound and Level...", "transport.metronome_options",
			{QStringLiteral("accent"), QStringLiteral("level"), QStringLiteral("record_only"), QStringLiteral("sound")},
			{QStringLiteral("metronome"), QStringLiteral("accent"), QStringLiteral("Undo")},
			"record_only"},
	};
	return cases;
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

	//! Luna's T03 (gui-1204), both Record settings dialogs: an entry that names its settings in words opens
	//! a form that says them in a musician's words and leaves the raw command id off its foot (gui-1129's
	//! contract, as the launcher's Grid Size... does). The registry keeps the text that quotes argument keys
	//! and names the config file - control.commands_list and MCP report that - so it is asserted unchanged.
	void theRecordSettingsDialogsReadInWordsWithoutTheCommandIds()
	{
		QMainWindow window;
		installRecordLaunchMenus(window.menuBar());
		QMenu* record = window.findChild<QMenu*>(QStringLiteral("recordMenu"));
		QVERIFY2(record != nullptr, "the Record menu was not installed");
		for (const RecordDialogCase& kase : recordDialogCases())
		{
			const QString label = QObject::tr(kase.label);
			QAction* action = recordEntry(record, label);
			QVERIFY2(action != nullptr, qPrintable(QStringLiteral("the Record menu offered no %1").arg(label)));
			QCOMPARE(action->property("controlCommand").toString(), QString::fromLatin1(kase.id));
			QVERIFY2(action->isEnabled(), qPrintable(QStringLiteral("%1: the command it runs is not registered").arg(label)));
			CommandForm* form = formOpenedBy(action);
			QVERIFY2(form != nullptr, qPrintable(QStringLiteral("%1 opened no command form").arg(label)));
			// The dialog still asks for the settings it is about: only its words changed.
			QStringList fields = form->fields();
			fields.sort();
			QCOMPARE(fields, kase.fields);
			const ControlCommand* command = ControlRegistry::instance()->command(QString::fromLatin1(kase.id));
			QVERIFY(command != nullptr);
			QVERIFY2(command->description.contains(QLatin1String(kase.registryTerm)), qPrintable(command->description));
			// No id in the form, and no key, reply, config-file or command-id talk in its instructions.
			const QStringList problems = apiTermsOf(form);
			QVERIFY2(problems.isEmpty(), qPrintable(QStringLiteral("%1: %2").arg(label, problems.join(QStringLiteral(" | ")))));
			// And it does say the recording settings, in the words a musician reads.
			const QString about = aboutOf(form);
			for (const QString& word : kase.words)
			{
				QVERIFY2(about.contains(word),
					qPrintable(QStringLiteral("%1: the instructions do not say '%2': %3").arg(label, word, about)));
			}
			// The dialog as the entry leaves it, for the evidence run that asks for it: not an assertion, a picture.
			const QString shots = qEnvironmentVariable("ZENE_RECORD_SETTINGS_FORM_SHOT_DIR");
			if (!shots.isEmpty())
			{
				form->resize(560, 460);  // the whole form in one picture, as the entry opens it wide enough to read
				const QString shot = QStringLiteral("%1/%2.png").arg(shots, QString::fromLatin1(kase.id));
				QVERIFY2(form->grab().save(shot), qPrintable(shot));
			}
			form->close();
		}
	}
};

QTEST_MAIN(RecordModeMenuTest)
#include "RecordModeMenuTest.moc"
