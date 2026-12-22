/*
 * ExternalDeviceCardTest.cpp - Track > MIDI Out > External Device... runs the device.external_* commands (Q050-252.1)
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

/*! Q050-252.1: the card's controls (port, channel, bank MSB / LSB, program, preset name with Save / Recall / Delete)
 *  are driven the way a person drives them - a combo choice, a spin box value, a button click - and leave the device
 *  the commands leave; the bank and program reach the output; each edit is one control.undo, after which the card
 *  shows the previous settings. The menu entry opens the card and declares device.external_set. */

#include <QtTest>

#include <QAction>
#include <QComboBox>
#include <QDir>
#include <QJsonArray>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QSpinBox>

#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "ExternalDeviceCard.h"
#include "GroupBox.h"
#include "InstrumentMidiIOView.h"
#include "InstrumentTrack.h"
#include "LcdSpinBox.h"
#include "PixmapButton.h"
#include "MidiClient.h"
#include "MidiPort.h"
#include "MenuTestSupport.h"
#include "ShellCommandMenus.h"
#include "Song.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

class RecordingMidiClient : public MidiClient
{
public:
	QStringList writable{QStringLiteral("Synth:out"), QStringLiteral("Other:out")};
	QStringList sent;

	void processOutEvent(const MidiEvent& e, const TimePos&, const MidiPort*) override
	{
		sent.append(e.type() == MidiControlChange ? QStringLiteral("cc%1=%2").arg(e.controllerNumber()).arg(e.controllerValue())
				: QStringLiteral("pc%1").arg(e.program() + 1));
	}
	QStringList writablePorts() const override { return writable; }
};

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

template<class W> W* part(const ExternalDeviceCard& card, const char* name)
{
	auto* widget = card.findChild<W*>(QString::fromLatin1(name));
	return widget;
}

//! The LCD spin box in @a root whose model is the one named @a modelName, or nullptr.
LcdSpinBox* spinBoxNamed(const QWidget* root, const QString& modelName)
{
	for (LcdSpinBox* box : root->findChildren<LcdSpinBox*>())
	{
		if (box->model() != nullptr && box->model()->displayName() == modelName) { return box; }
	}
	return nullptr;
}

//! The ENABLE MIDI OUTPUT LED in @a root: the group LED bound to the port's writable model
//! (its display name, "Send MIDI-events"), or nullptr.
PixmapButton* midiOutputLed(const QWidget* root)
{
	for (GroupBox* group : root->findChildren<GroupBox*>())
	{
		PixmapButton* led = group->ledButton();
		if (led != nullptr && led->model() != nullptr
			&& led->model()->displayName() == QStringLiteral("Send MIDI-events")) { return led; }
	}
	return nullptr;
}

//! With ZENE_UI_SHOT_DIR set, write @a widget's rendering to <dir>/<name> (the grab pattern
//! InstrumentSetupUiTest uses where no control command opens the surface). Inert when unset.
void captureMidiIoView(QWidget* widget, const QString& name)
{
	const QString dir = qEnvironmentVariable("ZENE_UI_SHOT_DIR");
	if (dir.isEmpty() || widget == nullptr) { return; }
	widget->grab().save(QDir(dir).filePath(name));
}

} // namespace

class ExternalDeviceCardTest : public QObject
{
	Q_OBJECT

private:
	RecordingMidiClient m_client;

	InstrumentTrack* newTrack()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		track->midiPort()->rebindClientForTest(&m_client);
		m_client.sent.clear();
		return track;
	}

	QString sentSince()
	{
		const QString out = m_client.sent.join(QLatin1Char(' '));
		m_client.sent.clear();
		return out;
	}

private slots:
	void initTestCase()
	{
		Engine::init(true);
		// The theme pixmaps the LCD fields size themselves from, as GuiApplication registers
		// them (src/gui/GuiApplication.cpp:148-150); without them the MIDI tab's fields
		// collapse to nothing and the screenshot below would show no field at all.
		QDir::addSearchPath(QStringLiteral("artwork"), ConfigManager::inst()->themeDir());
		QDir::addSearchPath(QStringLiteral("artwork"), ConfigManager::inst()->defaultThemeDir());
		QDir::addSearchPath(QStringLiteral("artwork"), QStringLiteral(":/artwork"));
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::getSong()->clearProject();
		Engine::destroy();
	}

	void init()
	{
		Engine::getSong()->clearProject();
		m_client.writable = QStringList{QStringLiteral("Synth:out"), QStringLiteral("Other:out")};
	}

	//! Driving the controls leaves the device the commands leave, and the patch reaches the output.
	void theControlsConfigureTheDevice()
	{
		InstrumentTrack* track = newTrack();
		InstrumentTrack* viaCommand = newTrack();
		ExternalDeviceCard card(control::trackIdOf(track));
		auto* port = part<QComboBox>(card, "externalDevicePort");
		auto* channel = part<QSpinBox>(card, "externalDeviceChannel");
		auto* msb = part<QSpinBox>(card, "externalDeviceBankMsb");
		auto* lsb = part<QSpinBox>(card, "externalDeviceBankLsb");
		auto* program = part<QSpinBox>(card, "externalDeviceProgram");
		QVERIFY(port && channel && msb && lsb && program);
		QCOMPARE(port->count(), 3);  // (output off), Synth:out, Other:out
		QCOMPARE(port->currentIndex(), 0);

		port->setCurrentIndex(port->findData(QStringLiteral("Synth:out")));  // the choice of a person
		QVERIFY2(card.message().isEmpty(), qPrintable(card.message()));
		QVERIFY(track->midiPort()->isWritable());
		channel->setValue(5);
		msb->setValue(2);
		QCOMPARE(sentSince(), QStringLiteral("cc0=2 pc1"));  // the bank on its own goes with the program it takes effect on
		lsb->setValue(3);
		program->setValue(17);
		QCOMPARE(sentSince(), QStringLiteral("cc0=2 cc32=3 pc1 cc0=2 cc32=3 pc17"));

		QVERIFY(run(QStringLiteral("device.external_set"), {{QStringLiteral("track"), control::trackIdOf(viaCommand)},
			{QStringLiteral("port"), QStringLiteral("Synth:out")}, {QStringLiteral("channel"), 5}, {QStringLiteral("bank_msb"), 2},
			{QStringLiteral("bank_lsb"), 3}, {QStringLiteral("program"), 17}}).ok);
		auto stateOf = [](InstrumentTrack* t) { return run(QStringLiteral("device.external_get_state"), {{QStringLiteral("track"), control::trackIdOf(t)}}).result; };
		QJsonObject a = stateOf(track);
		QJsonObject b = stateOf(viaCommand);
		a.remove(QStringLiteral("track"));
		b.remove(QStringLiteral("track"));
		QCOMPARE(a, b);
		QCOMPARE(card.state().value(QStringLiteral("program")).toInt(), 17);

		// the card follows a change it did not make (an agent's, or an undo)
		QVERIFY(run(QStringLiteral("device.external_set"), {{QStringLiteral("track"), control::trackIdOf(track)}, {QStringLiteral("program"), 80}}).ok);
		card.refresh();
		QCOMPARE(program->value(), 80);
		// bank off sends none
		sentSince();
		msb->setValue(-1);
		lsb->setValue(-1);
		QCOMPARE(sentSince(), QStringLiteral("cc32=3 pc80 pc80"));
		// the output off
		port->setCurrentIndex(0);
		QVERIFY(!track->midiPort()->isWritable());
		QCOMPARE(port->currentIndex(), 0);
	}

	//! One control.undo puts back what one control change did, and the card shows it.
	void eachEditIsOneUndoStepAndTheCardFollowsIt()
	{
		InstrumentTrack* track = newTrack();
		ExternalDeviceCard card(control::trackIdOf(track));
		auto* program = part<QSpinBox>(card, "externalDeviceProgram");
		auto* channel = part<QSpinBox>(card, "externalDeviceChannel");
		auto* port = part<QComboBox>(card, "externalDevicePort");
		port->setCurrentIndex(port->findData(QStringLiteral("Synth:out")));
		program->setValue(30);
		channel->setValue(7);
		QCOMPARE(track->midiPort()->outputChannel(), 7);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		card.refresh();
		QCOMPARE(channel->value(), 1);
		QCOMPARE(program->value(), 30);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		card.refresh();
		QCOMPARE(program->value(), 1);
		QCOMPARE(track->midiPort()->outputProgram(), 1);
	}

	//! Save, change, Recall: the buttons run the preset commands; the combo lists the presets.
	void thePresetButtonsSaveRecallAndDelete()
	{
		InstrumentTrack* track = newTrack();
		ExternalDeviceCard card(control::trackIdOf(track));
		auto* port = part<QComboBox>(card, "externalDevicePort");
		auto* msb = part<QSpinBox>(card, "externalDeviceBankMsb");
		auto* program = part<QSpinBox>(card, "externalDeviceProgram");
		auto* name = part<QComboBox>(card, "externalDevicePresetName");
		auto* save = part<QPushButton>(card, "externalDevicePresetSave");
		auto* recall = part<QPushButton>(card, "externalDevicePresetRecall");
		auto* remove = part<QPushButton>(card, "externalDevicePresetRemove");
		QVERIFY(name && save && recall && remove);
		port->setCurrentIndex(port->findData(QStringLiteral("Synth:out")));
		msb->setValue(4);
		program->setValue(21);
		name->setEditText(QStringLiteral("Pad"));
		save->click();
		QVERIFY2(card.message().isEmpty(), qPrintable(card.message()));
		QCOMPARE(name->count(), 1);
		QCOMPARE(track->midiPort()->devicePresets().size(), 1);
		QCOMPARE(name->currentText(), QStringLiteral("Pad"));

		program->setValue(60);
		msb->setValue(-1);
		sentSince();
		recall->click();
		QCOMPARE(program->value(), 21);
		QCOMPARE(msb->value(), 4);
		QCOMPARE(sentSince(), QStringLiteral("cc0=4 pc21"));

		// The preset's port can disappear while another output is selected; tell the musician what was not applied.
		port->setCurrentIndex(port->findData(QStringLiteral("Other:out")));
		m_client.writable = QStringList{QStringLiteral("Other:out")};
		name->setEditText(QStringLiteral("Pad"));
		recall->click();
		QVERIFY(card.message().contains(QStringLiteral("Synth:out")));
		QCOMPARE(track->midiPort()->outputProgram(), 21);

		name->setEditText(QStringLiteral("Nothing"));
		recall->click();
		QVERIFY(!card.message().isEmpty());  // refused, and it says why
		QCOMPARE(program->value(), 21);
		name->setEditText(QStringLiteral("Pad"));
		remove->click();
		QCOMPARE(track->midiPort()->devicePresets().size(), 0);
		QCOMPARE(name->count(), 0);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		card.refresh();
		QCOMPARE(name->count(), 1);
	}

	//! The menu entry exists, declares the command it runs, and opens the card for that track.
	void theTrackMenuOpensTheCard()
	{
		InstrumentTrack* track = newTrack();
		QMenu menu;
		ShellCommandMenus::populateTrack(&menu, track);
		QAction* entry = test::menuAction(&menu, {QStringLiteral("MIDI Out"), QStringLiteral("External Device...")});
		QVERIFY2(entry != nullptr, "Track > MIDI Out has no External Device entry");
		QCOMPARE(entry->property("controlCommand").toString(), QStringLiteral("device.external_set"));
		QVERIFY(ControlRegistry::instance()->hasCommand(QStringLiteral("device.external_set")));
		entry->trigger();
		ExternalDeviceCard* opened = nullptr;
		for (QWidget* widget : QApplication::topLevelWidgets())
		{
			if (widget->objectName() == QLatin1String("externalDeviceCard-") + control::trackIdOf(track)) { opened = qobject_cast<ExternalDeviceCard*>(widget); }
		}
		QVERIFY2(opened != nullptr, "the entry did not open the card");
		QVERIFY(opened->isVisible());
		QCOMPARE(opened->state().value(QStringLiteral("track")).toString(), control::trackIdOf(track));
		opened->close();
	}

	//! cluster new-p23-123-port: the MIDI tab's output CHAN selector follows the ENABLE MIDI
	//! OUTPUT LED like its siblings (VELOC, PROG, NOTE) and like the input CHAN does - disabled
	//! while output is off (on open and on toggle), enabled while it is on, including for a view
	//! first opened on an already-enabled port.
	void midiOutputChannelFollowsMidiOutputEnable()
	{
		InstrumentTrack* track = newTrack();
		MidiPort* port = track->midiPort();
		port->setWritable(false);
		InstrumentMidiIOView view(nullptr);
		view.setModel(port);
		LcdSpinBox* channel = spinBoxNamed(&view, QStringLiteral("Output channel"));
		LcdSpinBox* velocity = spinBoxNamed(&view, QStringLiteral("Fixed output velocity"));
		LcdSpinBox* program = spinBoxNamed(&view, QStringLiteral("Output MIDI program"));
		LcdSpinBox* note = spinBoxNamed(&view, QStringLiteral("Fixed output note"));
		QVERIFY(channel && velocity && program && note);
		QVERIFY2(!channel->isEnabled(), "output CHAN stayed enabled while MIDI output was off");
		QVERIFY(!velocity->isEnabled() && !program->isEnabled() && !note->isEnabled());

		view.show();
		view.resize(560, 340);
		QCoreApplication::processEvents();
		captureMidiIoView(&view, QStringLiteral("gui-midi-output-channel-disabled.png"));

		// Clicking the ENABLE MIDI OUTPUT LED itself, the way a person turns output on.
		PixmapButton* led = midiOutputLed(&view);
		QVERIFY(led != nullptr);
		QTest::mouseClick(led, Qt::LeftButton);
		QVERIFY2(port->isWritable(), "clicking the LED did not turn MIDI output on");
		QVERIFY2(channel->isEnabled(), "output CHAN stayed disabled while MIDI output was on");
		QVERIFY(velocity->isEnabled() && program->isEnabled() && note->isEnabled());
		captureMidiIoView(&view, QStringLiteral("gui-midi-output-channel-enabled.png"));

		QTest::mouseClick(led, Qt::LeftButton);
		QVERIFY2(!port->isWritable(), "clicking the LED again did not turn MIDI output off");
		QVERIFY2(!channel->isEnabled(), "output CHAN stayed enabled after MIDI output was turned off");
		QVERIFY(!velocity->isEnabled() && !program->isEnabled() && !note->isEnabled());

		// Reconfiguration: a view first opened on an already-enabled port enables CHAN at once.
		port->setWritable(true);
		InstrumentMidiIOView freshView(nullptr);
		freshView.setModel(port);
		LcdSpinBox* freshChannel = spinBoxNamed(&freshView, QStringLiteral("Output channel"));
		QVERIFY(freshChannel != nullptr);
		QVERIFY2(freshChannel->isEnabled(), "a view opened on an enabled output kept CHAN disabled");

		// And a view on another, disabled port keeps it disabled.
		InstrumentTrack* other = newTrack();
		other->midiPort()->setWritable(false);
		InstrumentMidiIOView disabledView(nullptr);
		disabledView.setModel(other->midiPort());
		LcdSpinBox* disabledChannel = spinBoxNamed(&disabledView, QStringLiteral("Output channel"));
		QVERIFY(disabledChannel != nullptr);
		QVERIFY2(!disabledChannel->isEnabled(), "a view opened on a disabled output enabled CHAN");
	}
};

QTEST_MAIN(ExternalDeviceCardTest)
#include "ExternalDeviceCardTest.moc"
