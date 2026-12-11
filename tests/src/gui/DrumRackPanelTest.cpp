/*
 * DrumRackPanelTest.cpp - Q050-066 stage 1: the drum rack's pad panel runs the agents' commands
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
/*! The rack folder's Folder menu opens "Drum Rack Pads..."; its Add Pad... button, a pad's name field, its
 *  trigger-key box and its Sample... button each run a track.drum_rack_* command, so what the panel did is
 *  what track.drum_rack_get_state reads, each edit is one undo step, and an agent's edit shows in the panel.
 *  Stage 2: a pad's Effects menu adds, bypasses and removes an effect on that pad's chain alone, through
 *  plugin.load / plugin.bypass / plugin.unload on the pad's channel.
 *  gui-1202: the status line under those controls names the control's own action ("Add Pad: done"), never the
 *  command key behind it ("track.drum_rack_pad_add: done"). */

#include <QtTest>

#include <QApplication>
#include <QDir>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QAction>
#include <QMainWindow>
#include <QMenu>
#include <QPointer>
#include <QSpinBox>
#include <QToolButton>

#include "ControlRegistry.h"
#include "DrumRackPanel.h"
#include "Engine.h"
#include "ProjectJournal.h"
#include "Song.h"
#include "TrackFolderMenu.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

QString sample(const char* file)
{
	return QStringLiteral(ZENE_DRUM_SAMPLES_DIR "/") + QLatin1String(file);
}

QAction* actionIn(QMenu* menu, const QString& text)
{
	for (QAction* action : menu->actions())
	{
		if (action->text() == text) { return action; }
		if (action->menu() != nullptr)
		{
			if (QAction* inner = actionIn(action->menu(), text)) { return inner; }
		}
	}
	return nullptr;
}

DrumRackPanel* openPanel()
{
	for (QWidget* widget : QApplication::topLevelWidgets())
	{
		if (auto* panel = qobject_cast<DrumRackPanel*>(widget); panel != nullptr && panel->isVisible()) { return panel; }
	}
	return nullptr;
}

//! Closes a panel a failed case left open, so the next case opens its own.
void closeOpenPanels()
{
	while (DrumRackPanel* panel = openPanel())
	{
		panel->close();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
	}
}

//! Type @a text into @a widget as a person does: select what is there, type, press Return.
void typeInto(QWidget* widget, const QString& text)
{
	QTest::keyClick(widget, Qt::Key_A, Qt::ControlModifier);
	QTest::keyClicks(widget, text);
	QTest::keyClick(widget, Qt::Key_Return);
}

//! What plugin.list shows a person for the built-in effect named @a name.
QString effectDisplayName(const QString& name)
{
	for (const QJsonValue& device : run(QStringLiteral("plugin.list"), {{QStringLiteral("kind"), QStringLiteral("effect")},
		{QStringLiteral("format"), QStringLiteral("builtin")}}).result.value(QStringLiteral("devices")).toArray())
	{
		if (device.toObject().value(QStringLiteral("name")).toString() == name)
		{
			return device.toObject().value(QStringLiteral("display_name")).toString();
		}
	}
	return QString();
}

//! The panel's status line after @a action ran: the control's own words and "done", as a musician reads them.
//! A command key ("track.drum_rack_pad_add", "plugin.load") has a dot, so none may appear in the line.
void saysDone(DrumRackPanel* panel, const QString& action)
{
	const QString text = panel->statusText();
	QVERIFY2(text == QObject::tr("%1: done").arg(action), qPrintable(text));
	QVERIFY2(!text.contains(QLatin1Char('.')), qPrintable(text));
}

//! Writes the panel as a person sees it now to the absolute path in ZENE_DRUMRACK_SHOT, when that names one:
//! through the product's own window.screenshot (window=active, served by src/gui/ControlCommandsShell.cpp) and,
//! on a platform that keeps no active window, through the panel's own grab(). Nothing is written otherwise.
void saveShotIfAsked(DrumRackPanel* panel)
{
	const QString path = qEnvironmentVariable("ZENE_DRUMRACK_SHOT");
	if (path.isEmpty()) { return; }
	panel->raise();
	panel->activateWindow();
	panel->setFocus();
	QCoreApplication::processEvents();
	if (QApplication::activeWindow() == panel)
	{
		const ControlResult taken = run(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
		const QSize shot(taken.result.value(QStringLiteral("width")).toInt(), taken.result.value(QStringLiteral("height")).toInt());
		if (taken.ok && shot == panel->size())
		{
			qInfo() << "captured the pad panel with window.screenshot window=active:" << path;
			return;
		}
	}
	qInfo() << "captured the pad panel with its own grab() (no active window on this platform):" << path;
	QVERIFY(panel->grab().save(path, "PNG"));
}

} // namespace

class DrumRackPanelTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		DrumRackPanel::setSampleChooser({});
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void thePanelEditsPadsThroughTheCommands()
	{
		const ControlResult made = run(QStringLiteral("track.drum_rack"), {{QStringLiteral("name"), QStringLiteral("Kit")},
			{QStringLiteral("pads"), QJsonArray{QJsonObject{{QStringLiteral("sample"), sample("bassdrum01.ogg")}}}}});
		QVERIFY2(made.ok, qPrintable(made.errorMessage));
		const QString folder = made.result.value(QStringLiteral("folder")).toString();
		const auto pads = [folder] {
			return run(QStringLiteral("track.drum_rack_get_state"), {{QStringLiteral("track"), folder}}).result.value(QStringLiteral("pads")).toArray();
		};

		// The folder's own menu opens the panel.
		QMenu menu;
		addTrackFolderMenu(&menu, Engine::getSong()->findTrackById(folder.section(QLatin1Char('-'), 1).toInt()));
		QAction* open = actionIn(&menu, QObject::tr("Drum Rack Pads..."));
		QVERIFY2(open != nullptr, "the folder's menu has no Drum Rack Pads... item");
		open->trigger();
		DrumRackPanel* panel = openPanel();
		QVERIFY2(panel != nullptr, "the item opened no pad panel");
		QCOMPARE(panel->rowCount(), 1);
		QCOMPARE(panel->nameEdit(0)->text(), QStringLiteral("bassdrum01"));

		// Add Pad...: the sample asked for, then track.drum_rack_pad_add on the next key.
		QPointer<QLabel> oldChainLabel(panel->chainLabel(0));
		QPointer<QToolButton> oldEffectsButton(panel->effectsButton(0));
		DrumRackPanel::setSampleChooser([](QWidget*) { return sample("snare01.ogg"); });
		QTest::mouseClick(panel->addButton(), Qt::LeftButton);
		QVERIFY2(panel->rowCount() == 2, qPrintable(panel->statusText()));
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY(oldChainLabel.isNull());
		QVERIFY(oldEffectsButton.isNull());
		QCOMPARE(pads().size(), 2);
		QCOMPARE(pads().at(1).toObject().value(QStringLiteral("key")).toInt(), 37);

		// The name field and the key box: typed, then Return.
		typeInto(panel->nameEdit(1), QStringLiteral("Snare"));
		QCOMPARE(pads().at(1).toObject().value(QStringLiteral("name")).toString(), QStringLiteral("Snare"));
		typeInto(panel->keyBox(1), QStringLiteral("40"));
		QCOMPARE(pads().at(1).toObject().value(QStringLiteral("key")).toInt(), 40);

		// Sample...: the pad plays another file.
		DrumRackPanel::setSampleChooser([](QWidget*) { return sample("snare02.ogg"); });
		QTest::mouseClick(panel->sampleButton(1), Qt::LeftButton);
		QCOMPARE(pads().at(1).toObject().value(QStringLiteral("sample")).toString(), sample("snare02.ogg"));

		// An agent's edit shows in the panel.
		QVERIFY(run(QStringLiteral("track.drum_rack_pad_set"), {{QStringLiteral("track"), pads().at(0).toObject().value(QStringLiteral("track"))},
			{QStringLiteral("name"), QStringLiteral("Kick")}}).ok);
		panel->refresh();
		QCOMPARE(panel->nameEdit(0)->text(), QStringLiteral("Kick"));

		// Each panel edit was ONE undo step: the agent's, the sample, the key, the name, then the pad itself.
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(pads().at(1).toObject().value(QStringLiteral("sample")).toString(), sample("snare01.ogg"));
		QCOMPARE(pads().at(1).toObject().value(QStringLiteral("key")).toInt(), 40);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(pads().at(1).toObject().value(QStringLiteral("key")).toInt(), 37);
		QCOMPARE(pads().at(1).toObject().value(QStringLiteral("name")).toString(), QStringLiteral("Snare"));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(pads().at(1).toObject().value(QStringLiteral("name")).toString(), QStringLiteral("snare01"));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(pads().size(), 1);
		panel->refresh();
		QCOMPARE(panel->rowCount(), 1);
		panel->close();
	}

	//! Stage 2: Effects > Add Effect > Amplifier on pad 1 puts it on pad 1's chain and not on pad 2's; Bypass and
	//! Remove act on it; each is one undo step; an agent's plugin.unload on pad 2's channel shows in pad 2's row.
	void thePanelEditsAPadsChainThroughTheCommands()
	{
		const ControlResult made = run(QStringLiteral("track.drum_rack"), {{QStringLiteral("name"), QStringLiteral("Chains")},
			{QStringLiteral("pads"), QJsonArray{QJsonObject{{QStringLiteral("sample"), sample("bassdrum01.ogg")}},
				QJsonObject{{QStringLiteral("sample"), sample("snare01.ogg")}}}}});
		QVERIFY2(made.ok, qPrintable(made.errorMessage));
		const QString folder = made.result.value(QStringLiteral("folder")).toString();
		const auto chain = [folder](int pad) {
			return run(QStringLiteral("track.drum_rack_get_state"), {{QStringLiteral("track"), folder}}).result
				.value(QStringLiteral("pads")).toArray().at(pad).toObject().value(QStringLiteral("chain")).toArray();
		};
		const QString amplifier = effectDisplayName(QStringLiteral("amplifier"));
		QVERIFY2(!amplifier.isEmpty(), "the build lists no amplifier module");

		QMenu menu;
		addTrackFolderMenu(&menu, Engine::getSong()->findTrackById(folder.section(QLatin1Char('-'), 1).toInt()));
		actionIn(&menu, QObject::tr("Drum Rack Pads..."))->trigger();
		DrumRackPanel* panel = openPanel();
		QVERIFY(panel != nullptr);
		QCOMPARE(panel->rowCount(), 2);
		QCOMPARE(panel->chainLabel(0)->text(), QStringLiteral("(no effects)"));

		// Pad 1's Effects menu: Add Effect > Amplifier.
		QAction* add = actionIn(panel->effectsButton(0)->menu(), amplifier);
		QVERIFY2(add != nullptr, "pad 1's Effects menu offers no Amplifier");
		add->trigger();
		QVERIFY2(chain(0).size() == 1, qPrintable(panel->statusText()));
		QCOMPARE(chain(0).at(0).toObject().value(QStringLiteral("plugin")).toString(), QStringLiteral("amplifier"));
		QCOMPARE(chain(1).size(), 0);
		QCOMPARE(panel->chainLabel(0)->text(), amplifier);
		QCOMPARE(panel->chainLabel(1)->text(), QStringLiteral("(no effects)"));

		// Bypass - from the menu, which now lists the effect - one undo step and its redo.
		QAction* bypass = actionIn(panel->effectsButton(0)->menu(), QObject::tr("Bypass %1").arg(amplifier));
		QVERIFY2(bypass != nullptr, "the menu offers no Bypass for the added effect");
		bypass->trigger();
		QCOMPARE(chain(0).at(0).toObject().value(QStringLiteral("enabled")).toBool(), false);
		QCOMPARE(panel->chainLabel(0)->text(), QObject::tr("%1 (bypassed)").arg(amplifier));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(chain(0).at(0).toObject().value(QStringLiteral("enabled")).toBool(), true);
		QVERIFY(run(QStringLiteral("control.redo")).ok);
		QCOMPARE(chain(0).at(0).toObject().value(QStringLiteral("enabled")).toBool(), false);
		panel->refresh();

		// Remove: one undo step puts it back as it was (bypassed); its redo takes it off again.
		QAction* remove = actionIn(panel->effectsButton(0)->menu(), QObject::tr("Remove %1").arg(amplifier));
		QVERIFY2(remove != nullptr, "the menu offers no Remove for the added effect");
		remove->trigger();
		// The removed device goes by deleteLater, as in the running program before a person's next undo.
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QCOMPARE(chain(0).size(), 0);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(chain(0).size(), 1);
		QCOMPARE(chain(0).at(0).toObject().value(QStringLiteral("enabled")).toBool(), false);
		QVERIFY(run(QStringLiteral("control.redo")).ok);
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QCOMPARE(chain(0).size(), 0);
		panel->refresh();

		// Pad 2's own menu loads onto pad 2's chain only; an agent's unload there shows in pad 2's row.
		const QString snareChannel = run(QStringLiteral("track.drum_rack_get_state"), {{QStringLiteral("track"), folder}}).result
			.value(QStringLiteral("pads")).toArray().at(1).toObject().value(QStringLiteral("channel")).toString();
		QAction* addToSnare = actionIn(panel->effectsButton(1)->menu(), amplifier);
		QVERIFY(addToSnare != nullptr);
		addToSnare->trigger();
		QCOMPARE(chain(1).size(), 1);
		QCOMPARE(chain(0).size(), 0);
		QCOMPARE(panel->chainLabel(1)->text(), amplifier);
		QCOMPARE(panel->chainLabel(0)->text(), QStringLiteral("(no effects)"));
		QVERIFY(run(QStringLiteral("plugin.unload"), {{QStringLiteral("target"), snareChannel},
			{QStringLiteral("plugin"), chain(1).at(0).toObject().value(QStringLiteral("id"))}}).ok);
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		panel->refresh();
		QCOMPARE(panel->chainLabel(1)->text(), QStringLiteral("(no effects)"));

		// One undo step each, newest first: the agent's unload, pad 2's add, then pad 1's remove.
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(chain(1).size(), 1);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(chain(1).size(), 0);
		QCOMPARE(chain(0).size(), 0);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(chain(0).size(), 1);
		QCOMPARE(chain(1).size(), 0);
		panel->refresh();
		QCOMPARE(panel->chainLabel(0)->text(), QObject::tr("%1 (bypassed)").arg(amplifier));

		// A pad playing through a channel that is not its own: the menu will not add an effect there.
		Track* snare = Engine::getSong()->findTrackById(run(QStringLiteral("track.drum_rack_get_state"), {{QStringLiteral("track"), folder}})
			.result.value(QStringLiteral("pads")).toArray().at(1).toObject().value(QStringLiteral("track")).toString().section(QLatin1Char('-'), 1).toInt());
		snare->mixerChannelModel()->setValue(0);
		panel->refresh();
		QAction* addMenu = actionIn(panel->effectsButton(1)->menu(), QObject::tr("Add Effect"));
		QVERIFY(addMenu != nullptr);
		QVERIFY2(!addMenu->isEnabled(), "Add Effect is offered on a pad playing straight into the master");
		panel->close();
	}

	//! gui-1203: Effects > Add Effect on the kick pad and then on the snare pad, the panel closed, then the call
	//! Ctrl+Z makes (ProjectJournal::undo): the snare's effect goes, the kick's stays; a second undo takes the kick's.
	void ctrlZTakesBackThePadEffectsOneAtATime()
	{
		const ControlResult made = run(QStringLiteral("track.drum_rack"), {{QStringLiteral("name"), QStringLiteral("Undo")},
			{QStringLiteral("pads"), QJsonArray{QJsonObject{{QStringLiteral("sample"), sample("bassdrum01.ogg")}},
				QJsonObject{{QStringLiteral("sample"), sample("snare01.ogg")}}}}});
		QVERIFY2(made.ok, qPrintable(made.errorMessage));
		const QString folder = made.result.value(QStringLiteral("folder")).toString();
		const auto chainSize = [folder](int pad) {
			return run(QStringLiteral("track.drum_rack_get_state"), {{QStringLiteral("track"), folder}}).result
				.value(QStringLiteral("pads")).toArray().at(pad).toObject().value(QStringLiteral("chain")).toArray().size();
		};
		const QString amplifier = effectDisplayName(QStringLiteral("amplifier"));
		QVERIFY2(!amplifier.isEmpty(), "the build lists no amplifier module");

		QMenu menu;
		addTrackFolderMenu(&menu, Engine::getSong()->findTrackById(folder.section(QLatin1Char('-'), 1).toInt()));
		actionIn(&menu, QObject::tr("Drum Rack Pads..."))->trigger();
		DrumRackPanel* panel = openPanel();
		QVERIFY(panel != nullptr);
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY2(journal->isJournalling(), "the journal is not recording while the panel is open");
		const int before = journal->undoDepth();
		actionIn(panel->effectsButton(0)->menu(), amplifier)->trigger();
		actionIn(panel->effectsButton(1)->menu(), amplifier)->trigger();
		QCOMPARE(chainSize(0), 1);
		QCOMPARE(chainSize(1), 1);
		QVERIFY2(journal->undoDepth() > before, "the effect adds left no undo step");
		panel->close();

		journal->undo();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QCOMPARE(chainSize(1), 0);
		QCOMPARE(chainSize(0), 1);
		journal->undo();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QCOMPARE(chainSize(0), 0);
	}

	//! gui-1202: every success line of this panel reads the control's own action - the sweep saw
	//! "track.drum_rack_pad_add: done" and "plugin.load: done" after adding a pad and an effect.
	void theStatusLineNamesTheActionNotTheCommand()
	{
		const ControlResult made = run(QStringLiteral("track.drum_rack"), {{QStringLiteral("name"), QStringLiteral("Status")},
			{QStringLiteral("pads"), QJsonArray{QJsonObject{{QStringLiteral("sample"), sample("bassdrum01.ogg")}},
				QJsonObject{{QStringLiteral("sample"), sample("snare01.ogg")}}}}});
		QVERIFY2(made.ok, qPrintable(made.errorMessage));
		const QString folder = made.result.value(QStringLiteral("folder")).toString();
		const QString amplifier = effectDisplayName(QStringLiteral("amplifier"));
		QVERIFY2(!amplifier.isEmpty(), "the build lists no amplifier module");

		QMenu menu;
		addTrackFolderMenu(&menu, Engine::getSong()->findTrackById(folder.section(QLatin1Char('-'), 1).toInt()));
		actionIn(&menu, QObject::tr("Drum Rack Pads..."))->trigger();
		DrumRackPanel* panel = openPanel();
		QVERIFY(panel != nullptr);

		// Add Pad..., the sweep's control.
		DrumRackPanel::setSampleChooser([](QWidget*) { return sample("snare02.ogg"); });
		QTest::mouseClick(panel->addButton(), Qt::LeftButton);
		saysDone(panel, QObject::tr("Add Pad"));
		saveShotIfAsked(panel);
		QCOMPARE(panel->rowCount(), 3);

		// The name field, the trigger-key box and Sample... each name their own edit.
		typeInto(panel->nameEdit(2), QStringLiteral("Crash"));
		saysDone(panel, QObject::tr("Rename pad"));
		typeInto(panel->keyBox(2), QStringLiteral("40"));
		saysDone(panel, QObject::tr("Set the trigger key"));
		DrumRackPanel::setSampleChooser([](QWidget*) { return sample("snare01.ogg"); });
		QTest::mouseClick(panel->sampleButton(2), Qt::LeftButton);
		saysDone(panel, QObject::tr("Replace the sample"));

		// The Effects menu: Add, Bypass and Remove read as the menu items a person clicked.
		actionIn(panel->effectsButton(2)->menu(), amplifier)->trigger();
		saysDone(panel, QObject::tr("Add %1").arg(amplifier));
		actionIn(panel->effectsButton(2)->menu(), QObject::tr("Bypass %1").arg(amplifier))->trigger();
		saysDone(panel, QObject::tr("Bypass %1").arg(amplifier));
		actionIn(panel->effectsButton(2)->menu(), QObject::tr("Remove %1").arg(amplifier))->trigger();
		saysDone(panel, QObject::tr("Remove %1").arg(amplifier));

		// A refusal keeps the engine's own words: the panel neither invents a label nor claims "done".
		DrumRackPanel::setSampleChooser([](QWidget*) { return QDir::temp().filePath(QStringLiteral("zene-pad-not-here.wav")); });
		QTest::mouseClick(panel->sampleButton(2), Qt::LeftButton);
		QVERIFY2(panel->statusText().contains(QStringLiteral("no sample file")), qPrintable(panel->statusText()));
		QVERIFY2(!panel->statusText().contains(QStringLiteral(": done")), qPrintable(panel->statusText()));
		panel->close();
	}

	//! gui-1211: Ctrl+Z pressed in the pad panel itself (Add Pad... holding the focus, as after a
	//! click on it) takes back the last pad added, and Ctrl+Shift+Z puts it back - the panel routes
	//! the project undo/redo keys instead of leaving them to a main window it is not part of.
	void ctrlZInThePanelRemovesTheLastPadAdded()
	{
		closeOpenPanels();
		const ControlResult made = run(QStringLiteral("track.drum_rack"), {{QStringLiteral("name"), QStringLiteral("Keys")},
			{QStringLiteral("pads"), QJsonArray{QJsonObject{{QStringLiteral("sample"), sample("bassdrum01.ogg")}}}}});
		QVERIFY2(made.ok, qPrintable(made.errorMessage));
		const QString folder = made.result.value(QStringLiteral("folder")).toString();
		const auto pads = [folder] {
			return run(QStringLiteral("track.drum_rack_get_state"), {{QStringLiteral("track"), folder}}).result.value(QStringLiteral("pads")).toArray();
		};

		QMenu menu;
		addTrackFolderMenu(&menu, Engine::getSong()->findTrackById(folder.section(QLatin1Char('-'), 1).toInt()));
		actionIn(&menu, QObject::tr("Drum Rack Pads..."))->trigger();
		DrumRackPanel* panel = openPanel();
		QVERIFY(panel != nullptr);
		QCOMPARE(pads().size(), 1);

		DrumRackPanel::setSampleChooser([](QWidget*) { return sample("snare01.ogg"); });
		QTest::mouseClick(panel->addButton(), Qt::LeftButton);
		QVERIFY2(pads().size() == 2, qPrintable(panel->statusText()));
		QCOMPARE(pads().at(1).toObject().value(QStringLiteral("key")).toInt(), 37);

		// The key exact the sweep pressed, with the panel (its Add Pad... button) holding the focus.
		panel->raise();
		panel->activateWindow();
		panel->addButton()->setFocus(Qt::OtherFocusReason);
		QCoreApplication::processEvents();
		QVERIFY(panel->addButton()->hasFocus());
		// Meta is the physical Control key on macOS, not the primary shortcut modifier.
		QTest::keyClick(panel->addButton(), Qt::Key_Z, Qt::MetaModifier);
		QCOMPARE(pads().size(), 2);
		QTest::keyClick(panel->addButton(), Qt::Key_Z, Qt::ControlModifier);
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		panel->refresh();
		QCOMPARE(pads().size(), 1);
		QCOMPARE(panel->rowCount(), 1);
		saveShotIfAsked(panel);

		// Redo restores the pad; a second undo removes it again. One step each, never two.
		QTest::keyClick(panel->addButton(), Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		panel->refresh();
		QCOMPARE(pads().size(), 2);
		QTest::keyClick(panel->addButton(), Qt::Key_Z, Qt::ControlModifier);
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		panel->refresh();
		QCOMPARE(pads().size(), 1);
		QCOMPARE(panel->rowCount(), 1);

		// A pad's own text fields keep Ctrl+Z for their text, as everywhere in this codebase
		// (panelshortcuts::handle: "A text-entry widget with the focus keeps its keys"): the
		// typed X is taken back, the pad and its key are not.
		panel->nameEdit(0)->setFocus();
		QTest::keyClicks(panel->nameEdit(0), QStringLiteral("X"));
		QCOMPARE(panel->nameEdit(0)->text(), QStringLiteral("bassdrum01X"));
		QTest::keyClick(panel->nameEdit(0), Qt::Key_Z, Qt::ControlModifier);
		QCOMPARE(panel->nameEdit(0)->text(), QStringLiteral("bassdrum01"));
		QCOMPARE(pads().size(), 1);
		panel->keyBox(0)->setFocus();
		QTest::keyClick(panel->keyBox(0), Qt::Key_Z, Qt::ControlModifier);
		QCOMPARE(pads().size(), 1);
		QCOMPARE(panel->keyBox(0)->value(), 36);
		panel->close();
	}

	//! gui-1211, with a real main window present: its application-wide Undo/Redo actions are
	//! installed on the window (as MainWindow's Edit actions are, in its menu), and the panel's
	//! own route must not cancel either of them out as ambiguous or fire twice - one Ctrl+Z in
	//! the panel undoes exactly one step, one Ctrl+Y redoes it, and after the panel closes a
	//! Ctrl+Z on the main window undoes it again through the main window's action.
	void ctrlZInThePanelUndoesExactlyOnceWithAMainWindowPresent()
	{
		closeOpenPanels();
		QMainWindow mainWindow;
		auto* mainUndo = new QAction(&mainWindow);
		mainUndo->setShortcut(QKeySequence(QKeySequence::Undo));
		mainUndo->setShortcutContext(Qt::ApplicationShortcut);
		connect(mainUndo, &QAction::triggered, &mainWindow, [] { run(QStringLiteral("control.undo")); });
		mainWindow.addAction(mainUndo);
		auto* mainRedo = new QAction(&mainWindow);
		mainRedo->setShortcut(QKeySequence(QKeySequence::Redo));
		mainRedo->setShortcutContext(Qt::ApplicationShortcut);
		connect(mainRedo, &QAction::triggered, &mainWindow, [] { run(QStringLiteral("control.redo")); });
		mainWindow.addAction(mainRedo);
		mainWindow.show();

		const ControlResult made = run(QStringLiteral("track.drum_rack"), {{QStringLiteral("name"), QStringLiteral("KeysMain")},
			{QStringLiteral("pads"), QJsonArray{QJsonObject{{QStringLiteral("sample"), sample("bassdrum01.ogg")}}}}});
		QVERIFY2(made.ok, qPrintable(made.errorMessage));
		const QString folder = made.result.value(QStringLiteral("folder")).toString();
		const auto pads = [folder] {
			return run(QStringLiteral("track.drum_rack_get_state"), {{QStringLiteral("track"), folder}}).result.value(QStringLiteral("pads")).toArray();
		};

		QMenu menu;
		addTrackFolderMenu(&menu, Engine::getSong()->findTrackById(folder.section(QLatin1Char('-'), 1).toInt()));
		actionIn(&menu, QObject::tr("Drum Rack Pads..."))->trigger();
		DrumRackPanel* panel = openPanel();
		QVERIFY(panel != nullptr);

		DrumRackPanel::setSampleChooser([](QWidget*) { return sample("snare01.ogg"); });
		QTest::mouseClick(panel->addButton(), Qt::LeftButton);
		QVERIFY2(pads().size() == 2, qPrintable(panel->statusText()));

		panel->raise();
		panel->activateWindow();
		panel->addButton()->setFocus(Qt::OtherFocusReason);
		QCoreApplication::processEvents();
		QVERIFY(panel->addButton()->hasFocus());
		QTest::keyClick(panel->addButton(), Qt::Key_Z, Qt::ControlModifier);
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		panel->refresh();
		QCOMPARE(pads().size(), 1);
		QCOMPARE(panel->rowCount(), 1);
		// Redo in the panel: exactly the pad-add step comes back.
		QTest::keyClick(panel->addButton(), Qt::Key_Y, Qt::ControlModifier);
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		panel->refresh();
		QCOMPARE(pads().size(), 2);
		QCOMPARE(panel->rowCount(), 2);
		// After the panel closes, Ctrl+Z on the main window undoes through its own action.
		panel->close();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		mainWindow.raise();
		mainWindow.activateWindow();
		mainWindow.setFocus(Qt::OtherFocusReason);
		QCoreApplication::processEvents();
		QTest::keyClick(&mainWindow, Qt::Key_Z, Qt::ControlModifier);
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QCOMPARE(pads().size(), 1);
	}
};

QTEST_MAIN(DrumRackPanelTest)
#include "DrumRackPanelTest.moc"
