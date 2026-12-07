/*
 * MidiControllerMenuTest.cpp - a MIDI-driven control's menu sets soft takeover and LED feedback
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

/*! A track's volume, driven by a MidiController: its knob's context menu has Soft takeover and LED
 *  feedback in the connection submenu, and toggling them runs controller.soft_takeover /
 *  controller.feedback - the controller's flags follow. A control with no MIDI connection gets
 *  neither item. */

#include <QtTest>

#include <QDomDocument>
#include <memory>

#include <QMenu>

#include <cstring>

#include "ControlRegistry.h"
#include "Controller.h"
#include "ControllerConnection.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "Knob.h"
#include "LfoController.h"
#include "MidiController.h"
#include "MidiSetupWidget.h"
#include "Song.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

class LifetimeProbeLfoController final : public LfoController
{
public:
	explicit LifetimeProbeLfoController(Model* parent) : LfoController(parent)
	{
		s_connectionCount = &m_connectionCount;
	}

	static int connectionCountAtDeallocation;

	static void operator delete(void* storage) noexcept
	{
		std::memcpy(&connectionCountAtDeallocation, s_connectionCount,
			sizeof(connectionCountAtDeallocation));
		::operator delete(storage);
	}

private:
	inline static const int* s_connectionCount = nullptr;
};

int LifetimeProbeLfoController::connectionCountAtDeallocation = -1;

struct TestMidiClient
{
	static QString name() { return QStringLiteral("Test MIDI"); }
	static QString configSection() { return QStringLiteral("test-midi"); }
	static QString probeDevice() { return QString(); }
};

QAction* find(QMenu& menu, const QString& text)
{
	for (QAction* action : menu.actions())
	{
		if (action->text() == text) { return action; }
		if (action->menu() != nullptr)
		{
			for (QAction* inner : action->menu()->actions())
			{
				if (inner->text() == text) { return inner; }
			}
		}
	}
	return nullptr;
}

} // namespace

class MidiControllerMenuTest : public QObject
{
	Q_OBJECT

private slots:
	void showingParentlessSetupWidgetIsSafe()
	{
		std::unique_ptr<MidiSetupWidget> setup(MidiSetupWidget::create<TestMidiClient>(nullptr));

		setup->show();

		QVERIFY(setup->isVisible());
	}

	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void theConnectionMenuTogglesTakeoverAndFeedback()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		FloatModel* volume = track->volumeModel();
		auto* midi = new MidiController(Engine::getSong());
		volume->setControllerConnection(new ControllerConnection(midi));

		Knob knob(KnobType::Bright26);
		knob.setModel(volume);
		QMenu menu;
		knob.addDefaultActions(&menu);
		QAction* takeover = find(menu, QMenu::tr("Soft takeover"));
		QAction* feedback = find(menu, QMenu::tr("LED feedback"));
		QVERIFY2(takeover != nullptr && feedback != nullptr, "no controller toggles in the connection menu");
		QVERIFY(!takeover->isChecked());

		takeover->trigger();
		QVERIFY(midi->softTakeoverEnabled());
		feedback->trigger();
		QVERIFY(midi->feedbackEnabled());
		takeover->trigger();
		QVERIFY(!midi->softTakeoverEnabled());

		FloatModel loose(0.f, 0.f, 1.f, 0.01f);
		Knob plain(KnobType::Bright26);
		plain.setModel(&loose);
		QMenu none;
		plain.addDefaultActions(&none);
		QVERIFY(find(none, QMenu::tr("Soft takeover")) == nullptr);
	}

	void feedbackTakeoverRestoresPortSettingsAfterReload()
	{
		MidiController original(Engine::getSong());
		original.midiPort().setInputChannel(7);
		original.midiPort().setOutputChannel(3);
		QCOMPARE(original.midiPort().mode(), MidiPort::Mode::Input);

		// Cluster 5137: feedback no longer borrows the port, so the user's own
		// settings are what is saved and what comes back.
		original.setFeedbackEnabled(true);
		QCOMPARE(original.midiPort().mode(), MidiPort::Mode::Input);
		QCOMPARE(original.midiPort().outputChannel(), 3);

		QDomDocument document;
		QDomElement settings = document.createElement(QStringLiteral("controller"));
		document.appendChild(settings);
		original.saveSettings(document, settings);
		QVERIFY(!settings.hasAttribute(QStringLiteral("feedbackoutputchannelbefore")));

		MidiController reloaded(Engine::getSong());
		reloaded.loadSettings(settings);
		QVERIFY(reloaded.feedbackEnabled());
		QCOMPARE(reloaded.midiPort().mode(), MidiPort::Mode::Input);
		QCOMPARE(reloaded.midiPort().outputChannel(), 3);

		reloaded.setFeedbackEnabled(false);
		QCOMPARE(reloaded.midiPort().mode(), MidiPort::Mode::Input);
		QCOMPARE(reloaded.midiPort().outputChannel(), 3);
	}

	//! A project saved by the borrowing design carries the output channel feedback
	//! had pointed at the input channel, and what it replaced: it loads back as the
	//! channel the user chose, and a channel edited since is left alone.
	void legacyFeedbackBorrowIsGivenBackOnLoad()
	{
		MidiController original(Engine::getSong());
		original.midiPort().setInputChannel(7);
		original.midiPort().setOutputChannel(3);
		QDomDocument document;
		QDomElement settings = document.createElement(QStringLiteral("controller"));
		document.appendChild(settings);
		original.saveSettings(document, settings);
		// What the borrowing design saved: the borrowed channel as the port's own.
		settings.setAttribute(QStringLiteral("feedback"), QStringLiteral("1"));
		settings.setAttribute(QStringLiteral("outputchannel"), QStringLiteral("7"));
		settings.setAttribute(QStringLiteral("feedbackmodebefore"), QStringLiteral("1"));
		settings.setAttribute(QStringLiteral("feedbackoutputchannelbefore"), QStringLiteral("3"));

		MidiController reloaded(Engine::getSong());
		reloaded.loadSettings(settings);
		QVERIFY(reloaded.feedbackEnabled());
		QCOMPARE(reloaded.midiPort().outputChannel(), 3);
		QCOMPARE(reloaded.midiPort().mode(), MidiPort::Mode::Input);

		settings.setAttribute(QStringLiteral("outputchannel"), QStringLiteral("5"));
		MidiController edited(Engine::getSong());
		edited.loadSettings(settings);
		QCOMPARE(edited.midiPort().outputChannel(), 5);
	}

	void destroyingNonMidiControllerDoesNotCallBackIntoIt()
	{
		const auto connectionsBefore = ControllerConnection::connections().size();
		auto* lfo = new LifetimeProbeLfoController(Engine::getSong());
		new ControllerConnection(lfo);
		QCOMPARE(lfo->connectionCount(), 1);

		delete lfo;

		QCOMPARE(LifetimeProbeLfoController::connectionCountAtDeallocation, 1);
		QCOMPARE(ControllerConnection::connections().size(), connectionsBefore);
	}

	void settingNullControllerRestoresDummy()
	{
		ControllerConnection connection(new MidiController(Engine::getSong()));
		connection.setController(nullptr);

		QVERIFY(connection.getController() != nullptr);
		QCOMPARE(connection.getController()->type(), Controller::ControllerType::Dummy);
	}
};

QTEST_MAIN(MidiControllerMenuTest)
#include "MidiControllerMenuTest.moc"
