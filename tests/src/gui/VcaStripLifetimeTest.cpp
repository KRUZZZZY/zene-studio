/*
 * VcaStripLifetimeTest.cpp - BUGS_FOUND 11.12: a removed VCA group's strip never paints freed models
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

/*! BUGS_FOUND 11.12, found by the gate run's ControlVcaCommands failing once and reproduced at
 *  ~1 in 12: vca.remove frees the group's fader, mute and solo models, the mixer rebuilds its VCA
 *  strips only on its 500 ms sync, and a paint in between read the freed fader model (SIGSEGV in
 *  Fader::calculateKnobPosYFromModel, fault address 0x6c - ModelView's QPointer had gone null).
 *  Here the window is made deterministic: the group is removed and the mixer is repainted AT
 *  ONCE, before any sync can run. Needs the real application (a Fader cannot be built without
 *  it - the reason VcaStripViewTest skips its strip slot). */

#include <QtTest>
#include <QDir>
#include <QFileInfo>
#include <QLabel>
#include <QMouseEvent>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>

#include "ControlRegistry.h"
#include "Engine.h"
#include "FadeButton.h"
#include "Fader.h"
#include "FloatModelEditorBase.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "Knob.h"
#include "MainWindow.h"
#include "MixerView.h"
#include "LocklessRingBuffer.h"
#include "SampleFrame.h"
#include "SimpleTextFloat.h"
#include "VcaStripView.h"
#include "ColorChooser.h"
#include "FontHelper.h"
#include "../../../plugins/Vectorscope/VecControls.h"

// Reuse the product implementation in this preconfigured GUI test target. Its MOC data is not
// needed for the direct double-click call below, so keep VectorView's meta-object macros out.
#pragma push_macro("Q_OBJECT")
#pragma push_macro("slots")
#undef Q_OBJECT
#define Q_OBJECT
#undef slots
#define slots
#include "../../../plugins/Vectorscope/VectorView.cpp"
#pragma pop_macro("slots")
#pragma pop_macro("Q_OBJECT")

class TestVectorView : public lmms::gui::VectorView
{
public:
	using lmms::gui::VectorView::VectorView;
	void triggerDoubleClick()
	{
		QMouseEvent event{QEvent::MouseButtonDblClick, QPointF{}, QPointF{}, QPointF{},
			Qt::LeftButton, Qt::LeftButton, Qt::NoModifier};
		mouseDoubleClickEvent(&event);
	}
};

using namespace lmms;
using namespace lmms::gui;

//! Exposes the protected value-text seam the tooltip and the screen reader both read.
class ValueTextProbeEditor : public FloatModelEditorBase
{
public:
	ValueTextProbeEditor() = default;
	QString valueText() { return currentValueToText(); }
};

//! The same seam on the volume knob, whose currentValueToText() is an override of its own.
class ValueTextProbeVolumeKnob : public VolumeKnob
{
public:
	ValueTextProbeVolumeKnob() = default;
	QString valueText() { return currentValueToText(); }
};

//! A knob whose protected tooltip seam the capture can read: the shared SimpleTextFloat a hover fills in.
class CaptureKnob : public Knob
{
public:
	using Knob::Knob;

	QString tooltipText() const
	{
		const auto* label = textFloat().findChild<QLabel*>();
		return label != nullptr ? label->text() : QString();
	}
};

/*! The pointer entering a control - the event the product's own enterEvent handles, which fills the floating
 *  text through currentValueToText() and starts the tooltip's display delay. */
void moveThePointerOnto(QWidget& control)
{
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
	QEnterEvent enter{QPointF{10., 10.}, QPointF{10., 10.}, QPointF{10., 10.}};
#else
	QEvent enter{QEvent::Enter};
#endif
	QCoreApplication::sendEvent(&control, &enter);
}

/*! The capture panel for cluster new-p21-167-port: a real Knob bound to a FloatModel, the same knob with its
 *  model cleared - InstrumentTrackWindow's own way of clearing one (src/gui/instrument/InstrumentTrackWindow
 *  .cpp:373) - and, under them, what the product reports for whichever was hovered last: the tooltip's own
 *  text and the screen reader's value (FloatModelEditorBase::accessibleValueText, what
 *  src/gui/AccessibleWidgets.cpp:360 returns). The product's `window.screenshot` command renders it. */
class ValueTextCapturePanel : public QWidget
{
public:
	explicit ValueTextCapturePanel(QWidget* parent) : QWidget(parent)
	{
		setGeometry(40, 200, 560, 200);
		auto* layout = new QVBoxLayout(this);
		m_live = new CaptureKnob(KnobType::Styled, QStringLiteral("Cutoff"), this);
		m_live->setModel(&m_liveModel);
		m_live->setDescription(QStringLiteral("Cutoff"));
		m_live->setUnit(QStringLiteral(" Hz"));
		m_cleared = new CaptureKnob(KnobType::Styled, QStringLiteral("Pitch"), this);
		m_cleared->setModel(nullptr);
		m_cleared->setDescription(QStringLiteral("Pitch"));
		m_cleared->setUnit(QStringLiteral(" st"));
		m_report = new QLabel(this);
		m_report->setWordWrap(true);
		layout->addWidget(m_live);
		layout->addWidget(m_cleared);
		layout->addWidget(m_report);
	}

	//! The pointer moving onto @a control: the event the product's enterEvent handles, which fills the
	//! floating text through currentValueToText(), the function this cluster changed.
	void pointAt(CaptureKnob& control, const QString& name)
	{
		moveThePointerOnto(control);
		m_hovered = &control;
		m_hoveredName = name;
		m_report->setText(summary());
	}

	QString summary() const
	{
		if (m_hovered == nullptr) { return QString(); }
		return QStringLiteral("hovered \"%1\": tooltip \"%2\"   screen reader \"%3\"")
			.arg(m_hoveredName, m_hovered->tooltipText(), m_hovered->accessibleValueText());
	}

	CaptureKnob& live() { return *m_live; }
	CaptureKnob& cleared() { return *m_cleared; }

private:
	FloatModel m_liveModel{440.f, 20.f, 20000.f, 1.f, nullptr, QStringLiteral("Cutoff")};
	CaptureKnob* m_live = nullptr;
	CaptureKnob* m_cleared = nullptr;
	QLabel* m_report = nullptr;
	CaptureKnob* m_hovered = nullptr;
	QString m_hoveredName;
};

//! ColorChooser has no Q_OBJECT, so findChildren<ColorChooser*> matched any QColorDialog (and Qt 6.12 refuses it):
//! list the dialogs and keep only real ColorChoosers.
static QList<ColorChooser*> colorChoosers(const QWidget& parent)
{
	QList<ColorChooser*> found;
	for (auto* dialog : parent.findChildren<QColorDialog*>())
	{
		if (auto* chooser = dynamic_cast<ColorChooser*>(dialog)) { found.append(chooser); }
	}
	return found;
}

//! One wheel notch over @a at, aimed at @a widget with QCoreApplication::sendEvent. Qt's own dispatch drops a
//! mouse or wheel event aimed at a disabled widget (measured here: the model does not move), so the model's
//! value is what says whether the control acted - the event's accepted flag does not.
static void wheelNotch(QWidget* widget, const QPointF& at)
{
	QWheelEvent wheel{at, at, QPoint{}, QPoint{0, 120}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false};
	QCoreApplication::sendEvent(widget, &wheel);
}

//! "yes"/"no" for the capture's text: the state read from the driven widget itself.
static QString yesNo(bool value) { return value ? QStringLiteral("yes") : QStringLiteral("no"); }

class VcaStripLifetimeTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void aRemovedGroupsStripIsNeverPaintedAgain()
	{
		MixerView* mixer = getGUI()->mixerView();
		getGUI()->mainWindow()->show();
		// The mixer is a shell panel since 0.5.0 (docs/UI-SHELL.md): bring it on screen the way
		// the interface does, not by showing a sub-window it no longer has.
		getGUI()->mainWindow()->revealPanel(QStringLiteral("mixer"));
		const ControlResult created = ControlRegistry::instance()->invoke(QStringLiteral("vca.create"),
			{{QStringLiteral("name"), QStringLiteral("Drums")}});
		QVERIFY2(created.ok, qPrintable(created.errorMessage));
		mixer->syncWithMixer();
		QCOMPARE(mixer->findChildren<VcaStripView*>().size(), 1);
		QVERIFY(mixer->findChildren<VcaStripView*>().first()->isVisible());

		const ControlResult removed = ControlRegistry::instance()->invoke(QStringLiteral("vca.remove"),
			{{QStringLiteral("group"), created.result.value(QStringLiteral("group")).toString()}});
		QVERIFY2(removed.ok, qPrintable(removed.errorMessage));
		// No event has run: the sync has not rebuilt anything. This paint is the one that crashed
		// (grab() renders synchronously; repaint() skips a window offscreen has not exposed).
		for (VcaStripView* strip : mixer->findChildren<VcaStripView*>()) { strip->grab(); }
		mixer->grab();
		for (VcaStripView* strip : mixer->findChildren<VcaStripView*>()) { QVERIFY(!strip->isVisible()); }
		QTRY_VERIFY(mixer->findChildren<VcaStripView*>().isEmpty());
	}

	void aFaderWhoseModelDiesPaintsNothing()
	{
		auto* model = new FloatModel(1.f, 0.f, 2.f, 0.01f);
		Fader fader(model, QStringLiteral("Doomed"), nullptr);
		fader.grab();
		delete model;
		QVERIFY(fader.model() == nullptr);
		fader.grab();  // must not read through the null
	}

	void aLiveFaderStillTakesWheelInput()
	{
		FloatModel model(1.f, 0.f, 2.f, 0.01f);
		Fader fader(&model, QStringLiteral("Live"), nullptr);
		const QPointF at{20., 100.};
		QWheelEvent wheel{at, at, QPoint{}, QPoint{0, 120}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false};
		QCoreApplication::sendEvent(&fader, &wheel);
		QVERIFY(model.value() > 1.f);  // +1 dB on a live model: the guards must not swallow normal input
	}

	void aFaderWhoseModelDiesIgnoresMousePressAndDrag()
	{
		auto* model = new FloatModel(1.f, 0.f, 2.f, 0.01f);
		Fader fader(model, QStringLiteral("Doomed"), nullptr);
		fader.resize(40, 200);
		delete model;
		QVERIFY(fader.model() == nullptr);
		// Press and drag read the freed model through calculateKnobPosYFromModel and setVolumeByLocalPixelValue.
		const QPointF at{20., 100.};
		QMouseEvent press{QEvent::MouseButtonPress, at, at, at, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier};
		QCoreApplication::sendEvent(&fader, &press);
		QMouseEvent move{QEvent::MouseMove, at, at, at, Qt::NoButton, Qt::LeftButton, Qt::NoModifier};
		QCoreApplication::sendEvent(&fader, &move);
		QMouseEvent release{QEvent::MouseButtonRelease, at, at, at, Qt::LeftButton, Qt::NoButton, Qt::NoModifier};
		QCoreApplication::sendEvent(&fader, &release);
		QVERIFY(fader.model() == nullptr);
	}

	void aFaderWhoseModelDiesIgnoresWheel()
	{
		auto* model = new FloatModel(1.f, 0.f, 2.f, 0.01f);
		Fader fader(model, QStringLiteral("Doomed"), nullptr);
		delete model;
		QVERIFY(fader.model() == nullptr);
		const QPointF at{20., 100.};
		QWheelEvent wheel{at, at, QPoint{}, QPoint{0, 120}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false};
		QCoreApplication::sendEvent(&fader, &wheel);
		QVERIFY(fader.model() == nullptr);
	}

	void aFaderWhoseModelDiesIgnoresKeyboardAdjust()
	{
		// MixerView's arrow keys reach a fader through adjust(), not through keyPressEvent.
		auto* model = new FloatModel(1.f, 0.f, 2.f, 0.01f);
		Fader fader(model, QStringLiteral("Doomed"), nullptr);
		delete model;
		fader.adjust(Qt::NoModifier, Fader::AdjustmentDirection::Up);
		fader.adjust(Qt::NoModifier, Fader::AdjustmentDirection::Down);
		QVERIFY(fader.model() == nullptr);
	}

	void aFaderWhoseModelDiesOpensNoContextMenu()
	{
		// The context menu's Reset and Copy entries read the model, and exec() would block the test.
		auto* model = new FloatModel(1.f, 0.f, 2.f, 0.01f);
		Fader fader(model, QStringLiteral("Doomed"), nullptr);
		delete model;
		QContextMenuEvent menu{QContextMenuEvent::Mouse, QPoint{20, 100}, QPoint{20, 100}};
		QCoreApplication::sendEvent(&fader, &menu);
		QVERIFY(fader.model() == nullptr);
	}

	void aFaderWhoseModelDiesIgnoresDoubleClick()
	{
		// The double-click opens the "Set value" dialog; with no model there must be no dialog and no read.
		auto* model = new FloatModel(1.f, 0.f, 2.f, 0.01f);
		Fader fader(model, QStringLiteral("Doomed"), nullptr);
		delete model;
		const QPointF at{20., 100.};
		QMouseEvent dblClick{QEvent::MouseButtonDblClick, at, at, at, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier};
		QCoreApplication::sendEvent(&fader, &dblClick);
		QVERIFY(fader.model() == nullptr);
	}

	void aFadeButtonKeepsItsSuppliedParentWithoutALayout()
	{
		QWidget parent;
		FadeButton button(&parent);

		QCOMPARE(button.parentWidget(), &parent);
	}

	void repeatedDoubleClicksReleaseColorDialogs()
	{
		LocklessRingBuffer<SampleFrame> inputBuffer{8};
		TestVectorView view{nullptr, &inputBuffer};

		for (int i = 0; i < 3; ++i)
		{
			bool dialogOpened = false;
			QTimer::singleShot(0, [&view, &dialogOpened]()
			{
				const auto dialogs = colorChoosers(view);
				dialogOpened = !dialogs.isEmpty();
				if (dialogOpened) { dialogs.constFirst()->reject(); }
			});
			view.triggerDoubleClick();
			QVERIFY(dialogOpened);
			QVERIFY(colorChoosers(view).isEmpty());
		}
	}

	void aFloatModelEditorWhoseModelDiesPaintsNothing()
	{
		FloatModelEditorBase editor;
		auto* model = new FloatModel(1.f, 0.f, 2.f, 0.01f);
		editor.setModel(model);
		QVERIFY(editor.isEnabled());
		editor.grab();
		delete model;
		QVERIFY(editor.model() == nullptr);
		QVERIFY(!editor.isEnabled());
		editor.grab();  // must not read through the null
	}

	void anUnboundEditorIgnoresWheelAndPassesItOn()
	{
		// InstrumentTrackWindow clears a knob's model with setModel(nullptr) and leaves the widget enabled.
		// A wheel that reaches such a control must not read through the null: wheelEvent -> nudge read
		// model() unguarded. Like the keyboard path, the event passes on to the parent.
		FloatModelEditorBase editor;
		editor.setModel(nullptr);
		QVERIFY(editor.model() == nullptr);
		QVERIFY(editor.isEnabled());
		const QPointF at{20., 100.};
		QWheelEvent wheel{at, at, QPoint{}, QPoint{0, 120}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false};
		QCoreApplication::sendEvent(&editor, &wheel);
		QVERIFY(editor.model() == nullptr);
		QVERIFY(!wheel.isAccepted());
	}

	void aLiveEditorStillTakesWheelInput()
	{
		FloatModel model(1.f, 0.f, 2.f, 0.01f);
		FloatModelEditorBase editor;
		editor.setModel(&model);
		const QPointF at{20., 100.};
		QWheelEvent wheel{at, at, QPoint{}, QPoint{0, 120}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false};
		QCoreApplication::sendEvent(&editor, &wheel);
		QVERIFY(model.value() > 1.f);  // the guard must not swallow normal wheel input
		QVERIFY(wheel.isAccepted());
	}

	//! Cluster new-p14-111: watchModelLifetime disables a control whose bound model is destroyed, and the
	//! disable outlived the binding - setModel() with a live model left the control dead. The reported
	//! sequence: bind, destroy the model, bind again. The control must be usable with the new model.
	void aRebindingAModelReenablesTheEditor()
	{
		FloatModelEditorBase editor;
		auto* doomed = new FloatModel(1.f, 0.f, 2.f, 0.01f);
		editor.setModel(doomed);
		QVERIFY(editor.isEnabled());
		delete doomed;
		QVERIFY(editor.model() == nullptr);
		QVERIFY(!editor.isEnabled());

		FloatModel replacement(0.5f, 0.f, 2.f, 0.01f);
		editor.setModel(&replacement);
		QCOMPARE(editor.model(), &replacement);
		QVERIFY(editor.isEnabled());
		wheelNotch(&editor, QPointF{20., 100.});
		QVERIFY2(replacement.value() > 0.5f, "a rebound control must take the wheel again");
	}

	//! Failure path: binding no model at all is not a reason to re-enable a control that has nothing to
	//! drive - it stays disabled, exactly as after the model died.
	void rebindingToNoModelKeepsTheEditorDisabled()
	{
		FloatModelEditorBase editor;
		auto* doomed = new FloatModel(1.f, 0.f, 2.f, 0.01f);
		editor.setModel(doomed);
		delete doomed;
		QVERIFY(!editor.isEnabled());
		editor.setModel(nullptr);
		QVERIFY(editor.model() == nullptr);
		QVERIFY(!editor.isEnabled());
	}

	//! "Respecting any intended disabled state": a control its interface disabled stays disabled when a
	//! model is bound after an earlier one died. The only disable this fix undoes is its own.
	void anEditorItsOwnerDisabledStaysDisabledWhenAModelIsRebound()
	{
		FloatModelEditorBase editor;
		editor.setEnabled(false);
		auto* doomed = new FloatModel(1.f, 0.f, 2.f, 0.01f);
		editor.setModel(doomed);
		delete doomed;
		FloatModel replacement(0.5f, 0.f, 2.f, 0.01f);
		editor.setModel(&replacement);
		QCOMPARE(editor.model(), &replacement);
		QVERIFY(!editor.isEnabled());
	}

	//! Reconfiguration path: the model bound in place of the dead one is watched in its turn, so its own
	//! destruction disables the control again.
	void aReboundEditorWatchesItsNewModel()
	{
		FloatModelEditorBase editor;
		auto* first = new FloatModel(1.f, 0.f, 2.f, 0.01f);
		editor.setModel(first);
		delete first;
		auto* second = new FloatModel(0.5f, 0.f, 2.f, 0.01f);
		editor.setModel(second);
		QVERIFY(editor.isEnabled());
		delete second;
		QVERIFY(editor.model() == nullptr);
		QVERIFY(!editor.isEnabled());
	}

	//! The other path into setModel(): rebinding while the old model is still alive. ModelView::setModel()
	//! drops the old model's connections, so its later death must not touch a control that holds another.
	void rebindingToALiveModelKeepsTheEditorEnabled()
	{
		FloatModelEditorBase editor;
		auto* first = new FloatModel(1.f, 0.f, 2.f, 0.01f);
		FloatModel second(0.5f, 0.f, 2.f, 0.01f);
		editor.setModel(first);
		editor.setModel(&second);
		QVERIFY(editor.isEnabled());
		delete first;
		QCOMPARE(editor.model(), &second);
		QVERIFY(editor.isEnabled());
	}

	//! Round 2, the reviewer's case: the interface disables the control AFTER its model was destroyed,
	//! before a replacement is bound. That disable is the interface's own, and rebinding must keep it.
	void anOwnerDisableAfterModelLossIsKeptWhenAModelIsRebound()
	{
		FloatModelEditorBase editor;
		auto* doomed = new FloatModel(1.f, 0.f, 2.f, 0.01f);
		editor.setModel(doomed);
		delete doomed;             // the control takes itself out of use
		QVERIFY(!editor.isEnabled());
		editor.setEnabled(false);  // and now the interface disables it on its own account
		FloatModel replacement(0.5f, 0.f, 2.f, 0.01f);
		editor.setModel(&replacement);
		QCOMPARE(editor.model(), &replacement);
		QVERIFY(!editor.isEnabled());
	}

	//! The counterpart the mechanism needs: with no model there is nothing to drive, so an interface that
	//! enables the control while its model is still missing must not put it back in use. Binding a model
	//! afterwards still does.
	void anOwnerEnableAfterModelLossLeavesTheControlOutOfUseUntilAModelIsBound()
	{
		FloatModelEditorBase editor;
		auto* doomed = new FloatModel(1.f, 0.f, 2.f, 0.01f);
		editor.setModel(doomed);
		delete doomed;
		QVERIFY(!editor.isEnabled());
		editor.setEnabled(true);
		QVERIFY2(!editor.isEnabled(), "a control with no model must stay out of use");
		FloatModel replacement(0.5f, 0.f, 2.f, 0.01f);
		editor.setModel(&replacement);
		QCOMPARE(editor.model(), &replacement);
		QVERIFY(editor.isEnabled());
	}

	// cluster new-p21-167-port: the tooltip and the screen reader both read currentValueToText(); a control
	// whose model was cleared or destroyed must report no value instead of reading through the null.

	void anUnboundEditorReportsNoValueText()
	{
		ValueTextProbeEditor editor;
		QVERIFY(editor.model() != nullptr);  // the constructor binds a dummy model
		editor.setModel(nullptr);            // what InstrumentTrackWindow does to a knob it has no model for
		QVERIFY(editor.model() == nullptr);
		QVERIFY(editor.valueText().isEmpty());
		QVERIFY(editor.accessibleValueText().isEmpty());
	}

	void anEditorWhoseModelDiesReportsNoValueText()
	{
		ValueTextProbeEditor editor;
		auto* model = new FloatModel(1.f, 0.f, 2.f, 0.01f);
		editor.setModel(model);
		QVERIFY(!editor.valueText().isEmpty());
		delete model;  // ModelView's QPointer goes null; the widget is disabled but still asked for its text
		QVERIFY(editor.model() == nullptr);
		QVERIFY(editor.valueText().isEmpty());
		QVERIFY(editor.accessibleValueText().isEmpty());
	}

	void aLiveEditorReportsItsValueText()
	{
		FloatModel model(1.f, 0.f, 2.f, 0.01f);
		ValueTextProbeEditor editor;
		editor.setModel(&model);
		QCOMPARE(editor.valueText(), QString::number(model.getRoundedValue()));
		QCOMPARE(editor.accessibleValueText(), editor.valueText());
		// Re-binding after the model was cleared names the value again: the guard is not a one-way latch.
		editor.setModel(nullptr);
		QVERIFY(editor.valueText().isEmpty());
		editor.setModel(&model);
		QCOMPARE(editor.valueText(), QString::number(model.getRoundedValue()));
	}

	void anUnboundEditorHoversWithoutAValue()
	{
		// A hover reaches the tooltip through mouseMoveEvent -> showTextFloat -> currentValueToText.
		ValueTextProbeEditor editor;
		editor.resize(40, 40);
		editor.setModel(nullptr);
		moveThePointerOnto(editor);
		QVERIFY(editor.model() == nullptr);
		QVERIFY(editor.valueText().isEmpty());
	}

	void anUnboundVolumeKnobHoversWithoutAValue()
	{
		// VolumeKnob overrides currentValueToText(), so the base class guard does not cover it.
		ValueTextProbeVolumeKnob knob;
		knob.resize(40, 40);
		knob.setModel(nullptr);
		QVERIFY(knob.valueText().isEmpty());
		moveThePointerOnto(knob);
		QVERIFY(knob.model() == nullptr);
	}

	void aLiveVolumeKnobStillNamesItsValue()
	{
		FloatModel model(50.f, 0.f, 100.f, 0.01f);
		ValueTextProbeVolumeKnob knob;
		knob.setModel(&model);
		QVERIFY(!knob.valueText().isEmpty());  // the guard must not swallow a live knob's dBFS reading
	}

	//! Cluster new-p21-167-port's GUI capture: the hover on a real control whose model was cleared, the state it
	//! leaves on screen (no value in the tooltip, none to a screen reader), and the live control beside it.
	//! The PNGs show what the interface reports for each; the driver is the hover above, not a control command.
	void aHoverOnAClearedControlShowsNoValue()
	{
		MainWindow* window = getGUI()->mainWindow();
		QVERIFY(window != nullptr);
		window->show();
		QCoreApplication::processEvents();
		ValueTextCapturePanel panel(window);
		panel.show();
		QCoreApplication::processEvents();

		panel.pointAt(panel.live(), QStringLiteral("Cutoff"));
		qInfo() << "live:" << panel.summary();
		QCOMPARE(panel.live().tooltipText(), QStringLiteral("Cutoff 440 Hz"));
		QCOMPARE(panel.live().accessibleValueText(), QStringLiteral("440 Hz"));
		QVERIFY2(capture(QStringLiteral("float-editor-value-text-live")), "no capture of the live control");

		panel.pointAt(panel.cleared(), QStringLiteral("Pitch"));
		qInfo() << "cleared:" << panel.summary();
		QCOMPARE(panel.cleared().tooltipText(), QStringLiteral("Pitch  st"));
		QVERIFY(panel.cleared().accessibleValueText().isEmpty());
		QVERIFY2(capture(QStringLiteral("float-editor-value-text-cleared")), "no capture of the cleared control");
		const QFileInfo cleared{captureDir() + QStringLiteral("/float-editor-value-text-cleared.png")};
		QVERIFY2(cleared.size() > 0, qPrintable(cleared.filePath()));
	}

	//! The GUI capture for this cluster: the product's own Knob (the class the volume, pan and plugin
	//! controls use) driven through the reported sequence inside the real main window, so the product's
	//! `window.screenshot` command renders what the interaction left behind. A Knob paints the same
	//! enabled or not (Knob::paintEvent reads no enabled state), so the state is written beside it, read
	//! from the widget itself. Writes cluster-new-p14-111-rebound-knob.png to $QWEN_CAPTURE_DIR, or to
	//! the throwaway home when the run sets none.
	void theReboundControlIsCapturedByTheScreenshotCommand()
	{
		MainWindow* main = getGUI()->mainWindow();
		QVERIFY(main != nullptr);
		main->show();

		auto* panel = new QWidget(main);  // a child of the main window: window.screenshot renders it
		panel->setAutoFillBackground(true);
		panel->setGeometry(30, 64, 300, 120);
		auto* layout = new QVBoxLayout(panel);
		auto* knob = new Knob(KnobType::Small17, QStringLiteral("VOL"), panel);
		auto* state = new QLabel(panel);
		state->setWordWrap(true);
		knob->setHintText(QStringLiteral("Volume:"), QStringLiteral("%"));
		layout->addWidget(knob);
		layout->addWidget(state);

		auto* doomed = new FloatModel(1.f, 0.f, 2.f, 0.01f);
		knob->setModel(doomed);
		const bool enabledWithModel = knob->isEnabled();
		delete doomed;  // the model dies: watchModelLifetime disables the knob
		const bool enabledAfterLoss = knob->isEnabled();
		FloatModel replacement(0.5f, 0.f, 2.f, 0.01f);
		knob->setModel(&replacement);  // the rebind the finding reports
		const bool enabledAfterRebind = knob->isEnabled();
		wheelNotch(knob, QPointF{20., 20});
		state->setText(QStringLiteral("enabled with a model: ") + yesNo(enabledWithModel)
			+ QStringLiteral("\nafter its model died: ") + yesNo(enabledAfterLoss)
			+ QStringLiteral("\nafter rebinding a live model: ") + yesNo(enabledAfterRebind)
			+ QStringLiteral("\nwheel taken: ") + yesNo(replacement.value() > 0.5f)
			+ QStringLiteral(" - value ") + QString::number(replacement.value()));
		panel->show();
		panel->raise();
		QCoreApplication::processEvents();

		const QString path = captureDir() + QStringLiteral("/cluster-new-p14-111-rebound-knob.png");
		const ControlResult shot = ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("main")}});
		QVERIFY2(shot.ok, qPrintable(shot.errorMessage));
		QVERIFY(QFileInfo::exists(path));
		QVERIFY(QFileInfo(path).size() > 0);
		qInfo() << "captured" << path << "enabled with a model" << enabledWithModel
			<< "after model loss" << enabledAfterLoss << "after rebind" << enabledAfterRebind
			<< "value after the wheel" << replacement.value();

		QVERIFY(enabledWithModel);
		QVERIFY(!enabledAfterLoss);
		QVERIFY(enabledAfterRebind);
		QVERIFY(replacement.value() > 0.5f);
		delete panel;
	}

private:
	//! The product's own window.screenshot command, of the main window the capture panel stands in.
	bool capture(const QString& name)
	{
		const QString path = captureDir() + QLatin1Char('/') + name + QStringLiteral(".png");
		const ControlResult taken = ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("main")}});
		if (!taken.ok) { qWarning() << "window.screenshot refused:" << taken.errorMessage; }
		return taken.ok;
	}

	//! Where the capture case writes its PNGs: $QWEN_CAPTURE_DIR when the run sets one, else the
	//! throwaway home (tests/src/gui/InspectorAddInsertCaptureTest.cpp does the same).
	QString captureDir()
	{
		QString dir = qEnvironmentVariable("QWEN_CAPTURE_DIR");
		if (dir.isEmpty()) { dir = m_home.filePath(QStringLiteral("capture")); }
		QDir().mkpath(dir);
		return dir;
	}

	QTemporaryDir m_home;
};

QTEST_MAIN(VcaStripLifetimeTest)
#include "VcaStripLifetimeTest.moc"
