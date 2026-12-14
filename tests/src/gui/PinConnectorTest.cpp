/*
 * PinConnectorTest.cpp - the pin matrix's hover cursor, over a real audio ports model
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

/*! Moving the pointer over a pin offers the pointing hand, and moving it while a button is held
 *  (a drag) does not: a mouse-move event reports the held buttons, not a button of its own, so a
 *  drag that keeps the hand cursor over the matrix reads as a hover. PinConnector's constructor
 *  needs the real application (it windows itself in the main window), hence the GuiTestApplication
 *  boot, and its matrices are a private nested class, so they are reached as the connector's own
 *  children rather than by name. */

#include <QTemporaryDir>

#include <QtTest>

#include <QMdiArea>
#include <QMdiSubWindow>
#include <QMouseEvent>
#include <QToolButton>

#include "AudioEngine.h"
#include "AudioPortsModel.h"
#include "ControlRegistry.h"
#include "DevicePanel.h"
#include "Effect.h"
#include "EffectControls.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "PinConnector.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! AudioPortsModel is abstract (bufferPropertiesChanging)
class TestAudioPortsModel : public AudioPortsModel
{
public:
	using AudioPortsModel::AudioPortsModel;

protected:
	void bufferPropertiesChanging(ch_cnt_t, ch_cnt_t, f_cnt_t) override {}
};

//! The centre of pin (0, 0), in a matrix widget's own coordinates: the cells start at
//! BorderWidth + line thickness (1 + 1) and are cellSize() (13 + 2 + 1) wide, both from PinConnector.h.
QPoint firstPin()
{
	return QPoint{6, 6};
}

//! The connector's own pin matrices, as the widgets they are (the class is private to PinConnector,
//! and moc names it with its namespace). sizeHint() is virtual, so it answers for the matrix too.
QList<QWidget*> matrices(const PinConnector& connector)
{
	QList<QWidget*> found;
	for (QWidget* child : connector.findChildren<QWidget*>())
	{
		if (child->inherits("lmms::gui::PinConnector::MatrixView"))
		{
			child->resize(child->sizeHint());
			found.append(child);
		}
	}
	return found;
}

//! A device with no view of its own, whose audio ports are the test model: all a device card needs to offer pins.
class PinsEffectControls final : public EffectControls
{
public:
	explicit PinsEffectControls(Effect* effect) : EffectControls{effect} {}
	int controlCount() override { return 0; }
	void saveSettings(QDomDocument&, QDomElement&) override {}
	void loadSettings(const QDomElement&) override {}
	QString nodeName() const override { return QStringLiteral("PinsEffectControls"); }
	gui::EffectControlDialog* createView() override { return nullptr; }
};

class PinsEffect final : public Effect
{
public:
	PinsEffect() : Effect{&s_descriptor, nullptr, nullptr}, m_controls{this}, m_ports{2, 2, false} {}
	EffectControls* controls() override { return &m_controls; }
	auto audioPortsModel() const -> const AudioPortsModel* override { return &m_ports; }

protected:
	ProcessStatus processImpl(SampleFrame*, const f_cnt_t) override { return ProcessStatus::Continue; }

private:
	PinsEffectControls m_controls;
	TestAudioPortsModel m_ports;
	static const Plugin::Descriptor s_descriptor;
};

const Plugin::Descriptor PinsEffect::s_descriptor{
	"zene-pins-test-effect", "Pins test effect", "", "Zene", 0x0100, Plugin::Type::Effect, nullptr, nullptr, nullptr};

//! The device card's "Route ... audio pins" header button.
QToolButton* pinsButton(const DeviceCard& card)
{
	for (auto* button : card.findChildren<QToolButton*>())
	{
		if (button->toolTip().startsWith(QStringLiteral("Route "))) { return button; }
	}
	return nullptr;
}

//! The workspace's windows, as the Pin Connector opened them.
QList<QMdiSubWindow*> workspaceWindows()
{
	return getGUI()->mainWindow()->workspace()->findChildren<QMdiSubWindow*>();
}

//! The windows that exist now and did not in @a before.
QList<QMdiSubWindow*> windowsOpenedSince(const QList<QMdiSubWindow*>& before)
{
	QList<QMdiSubWindow*> opened;
	for (auto* window : workspaceWindows())
	{
		if (!before.contains(window)) { opened.append(window); }
	}
	return opened;
}

} // namespace


class PinConnectorTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	//! A hover offers the hand; the same move with a button held (a drag) must not.
	void aDragDoesNotOfferTheHoverCursor()
	{
		TestAudioPortsModel model{2, 2, false};
		PinConnector connector{&model};
		const QList<QWidget*> views = matrices(connector);
		QVERIFY2(!views.isEmpty(), "the connector's matrices are missing, so this proves nothing");

		for (QWidget* view : views)
		{
			QMouseEvent hover{QEvent::MouseMove, firstPin(), firstPin(), Qt::MouseButton::NoButton,
				Qt::MouseButton::NoButton, Qt::KeyboardModifier::NoModifier};
			QApplication::sendEvent(view, &hover);
			QCOMPARE(view->cursor().shape(), Qt::CursorShape::PointingHandCursor);

			QMouseEvent drag{QEvent::MouseMove, firstPin(), firstPin(), Qt::MouseButton::NoButton,
				Qt::MouseButton::LeftButton, Qt::KeyboardModifier::NoModifier};
			QApplication::sendEvent(view, &drag);
			QVERIFY2(view->cursor().shape() != Qt::CursorShape::PointingHandCursor,
				"a move with a button held still shows the hover cursor, so a drag reads as a hover");
		}
	}

	/**
	 * Cluster 23: a pin edit rewrites the routing matrices and their caches, and the
	 * render thread reads exactly those while it owns the engine's model-change guard
	 * for a whole period. The pins are a packed std::vector<bool>, so an edit that runs
	 * beside the renderer does not merely let it read a stale value: it can let it read
	 * a torn word and route the wrong channel. Every routing edit must therefore be made
	 * under that same guard, so the next period sees the whole new routing.
	 *
	 * The seam: `AudioEngine::isChangeInModelHeld()` (compiled only with LMMS_TESTING)
	 * reports whether the CALLING thread holds the engine's model-change guard. The
	 * edit emits its model signal from inside the edit, so a direct-connected slot
	 * reads the guard while the edit is still running. No threads, no sleeps, no wall
	 * clock, no race.
	 */
	void pinEditsRunUnderTheEngineModelChangeGuard()
	{
		QVERIFY2(Engine::audioEngine() != nullptr,
			"the test needs an audio engine, because the guard it proves is the engine's");

		TestAudioPortsModel model{2, 2, false};
		int guardAtSignal = -1;
		connect(&model, &Model::dataChanged, &model,
			[&guardAtSignal] { guardAtSignal = Engine::audioEngine()->isChangeInModelHeld() ? 1 : 0; },
			Qt::DirectConnection);

		// The reported function: Matrix::setPin(), the write the pin connector makes.
		model.in().setPin(0, 1, true);
		QVERIFY2(guardAtSignal == 1,
			"Matrix::setPin() changed the routing outside the engine model-change guard, so the "
			"render thread can read the matrix while it is rewritten");

		// The pin edit still does its work: the guard must not swallow the edit.
		QVERIFY(model.in().enabled(0, 1));
		// ...and the routing caches are refreshed with it: the extra pin rules the direct
		// routing of this processor out, so the cached decision must be gone.
		QVERIFY(!model.directRouting().has_value());
	}

	/*! gui-1201 V17: the device card's pins button opened two windows - PinConnector already windows its own
	 *  scroll area, and the card wrapped the connector in a second window, which left the first one blank beside
	 *  the usable pins. The click must open one window, and the connector must be inside it. */
	void theCardsPinsButtonOpensOneWindowHoldingTheConnector()
	{
		PinsEffect effect;
		DeviceCard::Spec spec;
		spec.title = QStringLiteral("Pins test effect");
		spec.effect = &effect;
		DeviceCard card{spec, {}};
		QToolButton* button = pinsButton(card);
		QVERIFY2(button != nullptr, "the card offers no pins button, so this proves nothing");

		getGUI()->mainWindow()->show();
		const QList<QMdiSubWindow*> before = workspaceWindows();
		button->click();
		QCoreApplication::processEvents();
		const QList<QMdiSubWindow*> opened = windowsOpenedSince(before);

		QCOMPARE(opened.size(), 1);
		auto* connector = opened.first()->findChild<PinConnector*>();
		QVERIFY2(connector != nullptr, "the one window the click opened does not hold the pin connector");
		QVERIFY2(connector->isVisible(), "the pin connector is not on screen");
		// A SubWindow that floats out leaves its frame hidden and shows the content as the window: capture that.
		captureOpenedWindow(connector->window());
		card.closeEditor();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY2(windowsOpenedSince(before).isEmpty(), "closing the card left a pins window behind");
	}

private:
	//! With PINCONNECTOR_SHOT set to an absolute path, a PNG of the window the click opened (evidence for the report):
	//! the product's own window.screenshot with window=active when that window has focus (the offscreen platform
	//! keeps no active-window bookkeeping of its own), else the window's own grab(). Without it nothing is written.
	void captureOpenedWindow(QWidget* window)
	{
		const QString path = qEnvironmentVariable("PINCONNECTOR_SHOT");
		if (path.isEmpty()) { return; }
		window->activateWindow();
		QCoreApplication::processEvents();
		if (QApplication::activeWindow() == window)
		{
			ControlRegistry::setReady(true);
			const ControlResult taken = ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
				{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
			ControlRegistry::setReady(false);
			QVERIFY2(taken.ok, "window.screenshot refused");
			return;
		}
		QVERIFY2(window->grab().save(path, "PNG"), "the window could not be written");
	}

	QTemporaryDir m_home;
};

QTEST_MAIN(PinConnectorTest)
#include "PinConnectorTest.moc"
