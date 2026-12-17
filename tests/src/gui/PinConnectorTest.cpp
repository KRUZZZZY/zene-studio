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

#include <algorithm>

#include <QTemporaryDir>

#include <array>

#include <QtTest>

#include <QMdiArea>
#include <QMdiSubWindow>
#include <QMenu>
#include <QMouseEvent>
#include <QPointer>
#include <QToolButton>

#include "AudioEngine.h"
#include "AudioPortsModel.h"
#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "DevicePanel.h"
#include "Effect.h"
#include "EffectControls.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "InstrumentTrack.h"
#include "MainWindow.h"
#include "Mixer.h"
#include "PinConnector.h"
#include "ShellSelection.h"
#include "Song.h"
#include "SongEditor.h"
#include "Track.h"
#include "TrackOperationsWidget.h"
#include "TrackView.h"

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

//! Pin (0, 0)'s square, in a matrix widget's own coordinates: the cell starts at BorderWidth + line
//! thickness (1 + 1), then the one-pixel inner margin, and the square is s_pinSize (13) pixels wide,
//! so it spans pixels 3..15. Pixels 2 and 16 are its inner margins and 17 the next grid line.
constexpr int pinFirstPixel = 3;
constexpr int pinLastPixel = pinFirstPixel + 12;
constexpr int pinMiddlePixel = 9;
constexpr int pinLeadingMargin = pinFirstPixel - 1;
constexpr int pinTrailingMargin = pinLastPixel + 1;

//! Every pin of the 2x2 test model, in and out, so a press that reaches the wrong cell shows too.
using PinState = std::array<bool, 8>;

PinState pinsOf(const AudioPortsModel& model)
{
	PinState state{};
	for (int channel = 0; channel < 2; ++channel)
	{
		for (int processorChannel = 0; processorChannel < 2; ++processorChannel)
		{
			state[channel * 2 + processorChannel] = model.in().enabled(channel, processorChannel);
			state[4 + channel * 2 + processorChannel] = model.out().enabled(channel, processorChannel);
		}
	}
	return state;
}

//! A left-button press at @a position, in @a view's own coordinates.
void pressAt(QWidget* view, const QPoint& position)
{
	QMouseEvent press{QEvent::MouseButtonPress, QPointF{position}, QPointF{view->mapToGlobal(position)},
		Qt::LeftButton, Qt::LeftButton, Qt::NoModifier};
	QApplication::sendEvent(view, &press);
}

//! A hover (no button held) at @a position, in @a view's own coordinates.
void hoverAt(QWidget* view, const QPoint& position)
{
	QMouseEvent hover{QEvent::MouseMove, QPointF{position}, QPointF{view->mapToGlobal(position)},
		Qt::MouseButton::NoButton, Qt::MouseButton::NoButton, Qt::KeyboardModifier::NoModifier};
	QApplication::sendEvent(view, &hover);
}

//! Presses and hovers each of pin (0, 0)'s four one-pixel margins. A margin is empty, so no pin may
//! change and no hand may appear. Called with the pin off and again with it on, so a stray toggle in
//! either direction shows.
void marginsMustNotTouchThePin(QWidget* view, const AudioPortsModel& model)
{
	const QList<QPoint> margins{
		QPoint{pinLeadingMargin, pinMiddlePixel}, QPoint{pinTrailingMargin, pinMiddlePixel},
		QPoint{pinMiddlePixel, pinLeadingMargin}, QPoint{pinMiddlePixel, pinTrailingMargin}};
	const PinState before = pinsOf(model);
	for (const QPoint& margin : margins)
	{
		pressAt(view, margin);
		QVERIFY2(pinsOf(model) == before, "a click in a pin cell's margin toggled that pin");
		hoverAt(view, margin);
		QVERIFY2(view->cursor().shape() != Qt::CursorShape::PointingHandCursor,
			"a hover in a pin cell's margin offers the hand, so the pin reads as clickable there");
	}
}

//! Presses pin (0, 0)'s own square, and requires that the view's own matrix answers it.
void pressPinSquare(QWidget* view, const AudioPortsModel& model)
{
	const PinState before = pinsOf(model);
	pressAt(view, QPoint{pinMiddlePixel, pinMiddlePixel});
	QVERIFY2(pinsOf(model) != before, "the pin's own square no longer toggles the pin");
}

//! No theme in this tree sets MatrixView's pin colours, so a pin paints black whether it is on or
//! off and a picture could not show which are on. Set the two properties the theme leaves unset, for
//! the captures only; nothing asserted in this file reads them.
void showPinColours(const QList<QWidget*>& views)
{
	for (QWidget* view : views)
	{
		view->setProperty("enabledColor", QColor{0, 200, 120});
		view->setProperty("disabledColor", QColor{62, 64, 70});
	}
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

//! One event-loop turn: queued view builds and deletions, then deferred deletions, then timers.
void runEvents()
{
	QCoreApplication::sendPostedEvents();
	QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
	QCoreApplication::processEvents();
}

TrackView* viewOf(const Track* track)
{
	for (TrackView* view : getGUI()->songEditor()->m_editor->trackViews())
	{
		if (view->getTrack() == track) { return view; }
	}
	return nullptr;
}

//! The panel's effect card (the one whose spec names an effect).
DeviceCard* effectCardOf(const DevicePanel& panel)
{
	for (DeviceCard* card : panel.findChildren<DeviceCard*>())
	{
		if (card->spec().effect != nullptr) { return card; }
	}
	return nullptr;
}

//! The operations menu's "Remove this track" action: the track header menu's delete entry.
QAction* removeTrackActionOf(QWidget* operations)
{
	for (QMenu* menu : operations->findChildren<QMenu*>())
	{
		for (QAction* action : menu->actions())
		{
			if (action->text() == QStringLiteral("Remove this track")) { return action; }
		}
	}
	return nullptr;
}

//! Write @a widget's grab to @a path when a path was given (evidence screenshots), else do nothing.
bool grabIfRequested(QWidget* widget, const QString& path)
{
	return path.isEmpty() || widget->grab().save(path, "PNG");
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

	/*! The click target is the pin's own square, not the cell it sits in: a one-pixel inner margin
	 *  surrounds the square inside its cell, and neither a press nor a hover in it reaches a pin. */
	void aClickInACellMarginDoesNotToggleThePin()
	{
		TestAudioPortsModel model{2, 2, false};
		PinConnector connector{&model};
		const QList<QWidget*> views = matrices(connector);
		QVERIFY2(views.size() == 2, "the connector's two matrices are missing, so this proves nothing");

		// The four captures below are written only when PINCONNECTOR_MARGIN_SHOT names a path, and they
		// run in the same order as the drives: a margin press must leave the window identical (2 = 1),
		// the square press must change it (3 != 2), and the margin presses on the pins it changed must
		// leave it identical again (4 = 3).
		captureStage(views, "1-before");
		for (QWidget* view : views) { marginsMustNotTouchThePin(view, model); }
		captureStage(views, "2-margins");

		for (QWidget* view : views) { pressPinSquare(view, model); }
		captureStage(views, "3-square");

		for (QWidget* view : views) { marginsMustNotTouchThePin(view, model); }
		captureStage(views, "4-margins");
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

	/*! BUG new-p15-54 (round 2): the reported workflow itself - a selected track whose Device
	 *  panel shows a device card with its editor OPEN (the mixer channel's effect card, drawn
	 *  beside the track's own cards, its pin-connector editor opened by the card's own pins
	 *  button) is deleted through the track header's own "Remove this track" menu action. The
	 *  card must be retired and the editor it opened closed on a pre-destruction signal, while
	 *  the effect is still alive on its channel: a probe connected after the panel's watch reads,
	 *  at the track's destroyedTrack, whether the editor is already shut, the effect still on its
	 *  chain, and the card already gone. */
	void deletingATrackWithItsDeviceEditorOpenClosesTheEditorWhileItsEffectIsAlive()
	{
		getGUI()->mainWindow()->show();
		getGUI()->songEditor()->parentWidget()->show();
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		const int channelIndex = Engine::mixer()->createChannel();
		MixerChannel* channel = Engine::mixer()->mixerChannel(channelIndex);
		QVERIFY(channel != nullptr);
		auto* effect = new PinsEffect();
		channel->m_fxChain.appendEffect(effect);
		const QPointer<PinsEffect> effectPointer = effect;
		track->mixerChannelModel()->setRange(0, static_cast<float>(std::max(channelIndex, static_cast<int>(Engine::mixer()->numChannels()))));
		track->mixerChannelModel()->setValue(channelIndex);
		runEvents();
		TrackView* view = viewOf(track);
		QVERIFY(view != nullptr);

		DevicePanel panel;
		panel.show();
		ShellSelection::instance()->setTrack(track);
		panel.rebuild();
		runEvents();
		DeviceCard* card = effectCardOf(panel);
		QVERIFY(card != nullptr);
		QCOMPARE(card->spec().effect, static_cast<Effect*>(effect));
		QToolButton* button = pinsButton(*card);
		QVERIFY(button != nullptr);
		button->click();
		runEvents();

		QList<PinConnector*> connectors = getGUI()->mainWindow()->findChildren<PinConnector*>();
		QVERIFY(!connectors.isEmpty());
		const QPointer<PinConnector> connector = connectors.first();
		QVERIFY2(connector->isVisible(), "the card's pins button did not open the pin-connector editor");
		captureOpenedWindow(connector->window());
		const QPointer<DeviceCard> cardPointer = card;

		bool editorClosedAtDestroyedTrack = false;
		bool effectAliveAtDestroyedTrack = false;
		bool cardGoneAtDestroyedTrack = false;
		int probes = 0;
		QObject::connect(track, &Track::destroyedTrack, &panel, [&] {
			++probes;
			editorClosedAtDestroyedTrack = connector.isNull() || !connector->isVisible();
			effectAliveAtDestroyedTrack = !effectPointer.isNull()
				&& std::find(channel->m_fxChain.effects().begin(), channel->m_fxChain.effects().end(), effect)
					!= channel->m_fxChain.effects().end();
			cardGoneAtDestroyedTrack = cardPointer.isNull() || !cardPointer->isVisibleTo(&panel);
		});

		ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("trackdeletionwarning"), QStringLiteral("0"));
		TrackOperationsWidget* operations = view->getTrackOperationsWidget();
		QVERIFY(QMetaObject::invokeMethod(operations, "updateMenu"));
		QAction* remove = removeTrackActionOf(operations);
		QVERIFY(remove != nullptr);
		remove->trigger();
		runEvents();
		runEvents();
		ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("trackdeletionwarning"), QStringLiteral("1"));

		QVERIFY(probes >= 1);
		QVERIFY2(effectAliveAtDestroyedTrack, "the channel effect was not alive on its chain at destroyedTrack");
		QVERIFY2(editorClosedAtDestroyedTrack, "the pin-connector editor was still open at destroyedTrack");
		QVERIFY2(cardGoneAtDestroyedTrack, "the effect card was still shown at destroyedTrack");
		QVERIFY(connector.isNull());
		QVERIFY(!effectPointer.isNull());
		QVERIFY(panel.describe().value(QStringLiteral("cards")).toArray().isEmpty());
		QVERIFY(grabIfRequested(getGUI()->mainWindow(), qEnvironmentVariable("P15_54_AFTER_SHOT")));
		ShellSelection::instance()->setTrack(nullptr);
	}

private:
	//! With PINCONNECTOR_SHOT set to an absolute path, a PNG of the window the click opened (evidence for the report).
	void captureOpenedWindow(QWidget* window)
	{
		const QString path = qEnvironmentVariable("PINCONNECTOR_SHOT");
		if (!path.isEmpty()) { captureWindow(window, path); }
	}

	//! With PINCONNECTOR_MARGIN_SHOT naming a path, a PNG of the matrices' window as evidence, with
	//! @a stage appended to the name: one file per drive of aClickInACellMarginDoesNotToggleThePin.
	void captureStage(const QList<QWidget*>& views, const char* stage)
	{
		const QString base = qEnvironmentVariable("PINCONNECTOR_MARGIN_SHOT");
		if (base.isEmpty()) { return; }
		showPinColours(views);
		captureWindow(views.first()->window(), base + QLatin1Char('-') + stage + QStringLiteral(".png"));
	}

	//! A PNG of @a window at @a path: the product's own window.screenshot with window=active when that
	//! window has focus (the offscreen platform keeps no active-window bookkeeping of its own), else the
	//! window's own grab().
	void captureWindow(QWidget* window, const QString& path)
	{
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
