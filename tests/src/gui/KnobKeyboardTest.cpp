/*
 * KnobKeyboardTest.cpp - R8.5: a knob is reachable and operable from the keyboard, and named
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

/*! R8.5: every knob (FloatModelEditorBase) takes Tab focus and answers the keys a slider does -
 *  arrows step as one wheel notch does (with the wheel's modifiers), PageUp/PageDown step
 *  coarsely, Home/End go to the ends - and passes every other key on, so the transport's Space
 *  still plays with a knob focused. Its accessible name is its constructed name, else its
 *  model's display name, else its description, and a name set explicitly is kept.
 *
 *  0.5.0 UX decisions (themes 10 and 17): the other shared controls work without a mouse too - a fader,
 *  an LCD number and a combo box take Tab focus (not a click's) and answer the same keys, a model button
 *  takes Tab focus - and each tells a screen reader what it is (AccessibleWidgets.h): its role, its name
 *  and, for a value control, the value as shown plus a settable value interface. Nothing here installs the
 *  descriptions: the application object did, as it does in the application. */

#include <QtTest>

#include <QAccessible>
#include <QApplication>
#include <QColor>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QHelpEvent>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QPainter>
#include <QProcess>
#include <QScopeGuard>
#include <QStringList>
#include <QPixmap>
#include <QTemporaryDir>
#include <QToolTip>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QWheelEvent>
#include <QWidget>
#include <QWindow>

#include <cmath>
#include <limits>
#include <memory>

#include "AutomatableButton.h"
#include "AutomatableModel.h"
#include "BarModelEditor.h"
#include "ColorChooser.h"
#include "ComboBox.h"
#include "ComboBoxModel.h"
#include "ConfigManager.h"
#include "ControlCues.h"
#include "DesignTokens.h"
#include "Draggable.h"
#include "Engine.h"
#include "Fader.h"
#include "Knob.h"
#include "LcdFloatSpinBox.h"
#include "LcdSpinBox.h"
#include "LcdWidget.h"
#include "LedCheckBox.h"
#include "LfoController.h"
#include "ProjectJournal.h"
#include "TempoSyncBarModelEditor.h"
#include "TempoSyncKnob.h"
#include "TempoSyncKnobModel.h"
#include "SimpleTextFloat.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

QStringList qtWarnings;

void collectQtWarning(QtMsgType type, const QMessageLogContext&, const QString& message)
{
	if (type == QtWarningMsg || type == QtCriticalMsg)
	{
		qtWarnings.append(message);
	}
}

//! Records the keys that reach it, i.e. that the knob did not take.
class KeyCatcher : public QWidget
{
public:
	QList<int> keys;

protected:
	void keyPressEvent(QKeyEvent* ke) override
	{
		// QTest sends a modifier's own press before a chord; those pass on, rightly.
		const int key = ke->key();
		if (key != Qt::Key_Shift && key != Qt::Key_Control && key != Qt::Key_Alt && key != Qt::Key_Meta) { keys << key; }
	}
};

//! Exposes the knob's sizing reset so the accessible-mode regression can exercise the real path.
class ResizableKnob : public Knob
{
public:
	using Knob::Knob;
	using Knob::setFixedFontSizeLabelRendering;
};

class PaintCountingBarModelEditor final : public BarModelEditor
{
public:
	using BarModelEditor::BarModelEditor;

	int paintCount() const { return m_paintCount; }

protected:
	void paintEvent(QPaintEvent* event) override
	{
		++m_paintCount;
		BarModelEditor::paintEvent(event);
	}

private:
	int m_paintCount = 0;
};

//! A parent that draws the line a Draggable's model value maps to (pointA 20, pointB 80, value 50 -> y 50),
//! so a capture of the window shows whether the handle sits on it and at which size it is drawn.
class ValueLineBoard final : public QWidget
{
public:
	using QWidget::QWidget;

protected:
	void paintEvent(QPaintEvent*) override
	{
		QPainter painter(this);
		painter.fillRect(rect(), QColor(32, 34, 40));
		painter.setPen(QColor(120, 200, 150));
		painter.drawLine(8, 50, width() - 8, 50);
		painter.setPen(QColor(210, 210, 210));
		painter.drawText(8, 14, QStringLiteral("model value 50 -> y 50"));
		painter.drawText(8, 96, QStringLiteral("left: built 10x10   right: replaced 10x30"));
	}
};

//! The round-2 proof board (new-p14-388): an offset LcdSpinBox (model 60, range 0-99, offset 1) shown
//! as the user sees it, with the numbers the accessible value interface reported and set - driven through
//! that same interface by KnobKeyboardTest::resetLcdModel() and painted here from those calls, never typed
//! in - so a capture shows the displayed number and its accessible value side by side.
class LcdAccessibleBoard final : public QWidget
{
public:
	using QWidget::QWidget;

	QStringList lines;
	QString shown;
	QString painted;

protected:
	void paintEvent(QPaintEvent*) override
	{
		// Only the strip below the LCD child: fillRect over the whole rect would paint over the
		// "62" the child just drew, because a parent's paint runs after its children's.
		QPainter painter(this);
		painter.fillRect(QRect(0, 44, width(), height() - 44), QColor(24, 26, 34));
		// The LCD child itself: in this test binary its rounded field and digits do not rasterise
		// (no main window, no theme pixmaps), so draw its cell - the same geometry
		// LcdWidget::paintEvent uses - around the string it actually paints
		// (displayTextForTest()), in the digits' own colour.
		const QRect field(8, 8, 90, 32);
		painter.setBrush(QColor(18, 20, 26));
		painter.setPen(QColor(90, 95, 110));
		painter.drawRoundedRect(field, 6, 6);
		painter.setPen(QColor(235, 236, 240));
		painter.setFont(QFont(QStringLiteral("Sans"), 16, QFont::Medium));
		painter.drawText(field, Qt::AlignCenter, painted);
		painter.setPen(QColor(230, 232, 240));
		painter.setFont(QFont(QStringLiteral("Sans"), 11));
		int y = 56;
		for (const QString& line : lines) { painter.drawText(8, y, line); y += 22; }
		painter.setPen(QColor(120, 210, 170));
		painter.drawText(8, y + 8, shown);
	}
};

//! A box layout that counts how often it is asked to lay out, which is what a changed size hint must cause.
class CountingLayout final : public QVBoxLayout
{
public:
	int runs = 0;

protected:
	void setGeometry(const QRect& rect) override
	{
		++runs;
		QVBoxLayout::setGeometry(rect);
	}
};

//! A layout that reports a null item at index 0 below its count, which QLayout::itemAt allows ("must return nullptr").
class GapLayout final : public QLayout
{
public:
	using QLayout::QLayout;
	~GapLayout() override
	{
		qDeleteAll(m_items);
		m_items.clear();
	}

	void addItem(QLayoutItem* item) override { m_items.append(item); }
	QLayoutItem* itemAt(int index) const override { return index >= 0 && index < m_items.size() ? m_items.at(index) : nullptr; }
	QLayoutItem* takeAt(int index) override { return index >= 0 && index < m_items.size() ? m_items.takeAt(index) : nullptr; }
	int count() const override { return static_cast<int>(m_items.size()); }
	QSize sizeHint() const override { return {}; }

private:
	QList<QLayoutItem*> m_items;
};

//! A real LFO controller, with its six models reachable for the dialog's binding checks. They are
//! protected, so a subclass reaches them without an access-specifier #define.
class ProbeLfoController : public LfoController
{
public:
	using LfoController::LfoController;

	QList<Model*> models()
	{
		return {&m_baseModel, &m_speedModel, &m_amountModel, &m_phaseModel, &m_waveModel, &m_multiplierModel};
	}
};

//! The dialog's controls are protected for the same reason: the binding check reads them here.
class ProbeLfoControllerDialog : public LfoControllerDialog
{
public:
	using LfoControllerDialog::LfoControllerDialog;

	LfoController* lfoForTest() { return m_lfo; }
	LfoController* castForTest() { return castModel<LfoController>(); }

	//! The six controls modelChanged() binds, in its order.
	QList<Model*> boundModels() const
	{
		return {m_baseKnob->model(), m_speedKnob->model(), m_amountKnob->model(),
			m_phaseKnob->model(), m_waveBtnGrp->model(), m_multiplierBtnGrp->model()};
	}
};

//! One field of an LCD float, told apart by the digit count it was made with: the whole number
//! (4 digits in the cases below) and the fraction (3) are two LcdWidgets inside the control.
LcdWidget* lcdField(LcdFloatSpinBox& spinBox, int digits)
{
	for (LcdWidget* field : spinBox.findChildren<LcdWidget*>())
	{
		if (field->numDigits() == digits) { return field; }
	}
	return nullptr;
}

//! The no-number text a field shows for a value no int can hold.
QString noNumberText() { return QStringLiteral("---"); }

} // namespace

class KnobKeyboardTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		// The focused accessible-sizing ctest runs this executable in a fresh process. Configure
		// accessible mode before the design tokens capture the startup appearance.
		if (qEnvironmentVariableIsSet("ZENE_TEST_ACCESSIBLE"))
		{
			ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("density"), QStringLiteral("accessible"));
		}
		Engine::init(true);  // a model needs the engine
	}
	void cleanupTestCase() { Engine::destroy(); }

	//! Controls shown before the first event-loop turn still receive their interaction cues.
	void cuesPrepareControlsShownBeforeTheEventLoop()
	{
		FloatModel model(0.5f, 0.f, 1.f, 0.01f, nullptr, QStringLiteral("Level"));
		QWidget window;
		auto* knob = new Knob(KnobType::Bright26, &window);
		knob->setModel(&model);
		window.show();

		QVERIFY(knob->testAttribute(Qt::WA_Hover));
		QVERIFY(knob->whatsThis().contains(cues::interactionHelp(cues::Kind::Knob)));
	}

	void tabReachesAKnob()
	{
		Knob knob(KnobType::Bright26);
		QCOMPARE(knob.focusPolicy(), Qt::StrongFocus);
	}

	//! A TempoSyncKnob whose model is detached has no TempoSyncKnobModel to show, so
	//! modelChanged() warns and stops. It used to warn and then dereference the null
	//! model in updateDescAndIcon(), crashing on the detach.
	void aTempoSyncKnobStopsAfterWarningAboutADetachedModel()
	{
		TempoSyncKnobModel model(1.f, 0.f, 100.f, 1.f, 1.f, nullptr, QStringLiteral("Time"));
		TempoSyncKnob knob(KnobType::Bright26);
		knob.setModel(&model);
		QCOMPARE(knob.model(), &model);

		qtWarnings.clear();
		const auto oldHandler = qInstallMessageHandler(collectQtWarning);
		knob.setModel(nullptr);  // detach: modelChanged() runs with no TempoSyncKnobModel
		qInstallMessageHandler(oldHandler);

		QVERIFY(knob.model() == nullptr);
		QVERIFY2(qtWarnings.contains(QStringLiteral("no TempoSyncKnobModel has been set!")),
			qPrintable(qtWarnings.join(QLatin1Char('\n'))));
		QCOMPARE(knob.syncDescription(), QStringLiteral("Tempo Sync"));
	}

	//! The bar editor has the knob's contract: a detached model warns and stops. A context
	//! menu on the detached bar, or a later sync change on the model it left, must not reach
	//! the missing TempoSyncKnobModel (modelChanged() used to dereference it).
	void aTempoSyncBarModelEditorStopsAfterWarningAboutADetachedModel()
	{
		TempoSyncKnobModel model(1.f, 0.f, 100.f, 1.f, 1.f, nullptr, QStringLiteral("Time"));
		TempoSyncBarModelEditor editor(QStringLiteral("Time"), &model);
		QCOMPARE(editor.model(), &model);

		qtWarnings.clear();
		const auto oldHandler = qInstallMessageHandler(collectQtWarning);
		editor.setModel(nullptr);  // detach: modelChanged() runs with no TempoSyncKnobModel
		qInstallMessageHandler(oldHandler);

		QVERIFY(editor.model() == nullptr);
		QVERIFY2(qtWarnings.contains(QStringLiteral("no TempoSyncKnobModel has been set!")),
			qPrintable(qtWarnings.join(QLatin1Char('\n'))));
		QCOMPARE(editor.syncDescription(), QStringLiteral("Tempo Sync"));

		model.setTempoSync(TempoSyncKnobModel::SyncMode::QuarterNote);
		QCOMPARE(editor.syncDescription(), QStringLiteral("Tempo Sync"));

		QContextMenuEvent menuEvent(QContextMenuEvent::Mouse, QPoint(1, 1));
		QApplication::sendEvent(&editor, &menuEvent);
	}

	//! A visible bar editor schedules a repaint when its model is detached; painting it must
	//! not dereference the now-missing FloatModel.
	void aDetachedTempoSyncBarModelEditorCanPaint()
	{
		TempoSyncKnobModel model(1.f, 0.f, 100.f, 1.f, 1.f, nullptr, QStringLiteral("Time"));
		TempoSyncBarModelEditor editor(QStringLiteral("Time"), &model);
		editor.resize(120, 24);
		editor.show();
		QApplication::processEvents();

		editor.setModel(nullptr);
		QVERIFY(editor.model() == nullptr);
		editor.repaint();
	}

	//! A plain FloatModel is not a TempoSyncKnobModel, yet the constructor accepts it. The
	//! editor must warn and stay empty rather than dereference the failed cast.
	void aTempoSyncBarModelEditorRefusesAPlainFloatModel()
	{
		FloatModel plain(0.5f, 0.f, 1.f, 0.01f, nullptr, QStringLiteral("Level"));

		qtWarnings.clear();
		const auto oldHandler = qInstallMessageHandler(collectQtWarning);
		TempoSyncBarModelEditor editor(QStringLiteral("Level"), &plain);
		qInstallMessageHandler(oldHandler);

		QVERIFY(editor.model() == nullptr);
		QVERIFY2(qtWarnings.contains(QStringLiteral("no TempoSyncKnobModel has been set!")),
			qPrintable(qtWarnings.join(QLatin1Char('\n'))));
		QCOMPARE(editor.syncDescription(), QStringLiteral("Tempo Sync"));
	}

	//! The guard must not change the normal path: a valid model still drives the description.
	void aTempoSyncBarModelEditorStillFollowsItsModel()
	{
		TempoSyncKnobModel model(1.f, 0.f, 100.f, 1.f, 1.f, nullptr, QStringLiteral("Time"));
		TempoSyncBarModelEditor editor(QStringLiteral("Time"), &model);

		model.setTempoSync(TempoSyncKnobModel::SyncMode::QuarterNote);
		QCOMPARE(editor.syncDescription(), QStringLiteral("Synced to Quarter Note"));
	}

	//! cluster new-p15-220: rebinding the editor from one model to another must drop the
	//! sliderMoved -> disableSync() connection to the old model. Moving the slider (a real
	//! Right-arrow key step, which emits sliderMoved) disables sync on the bound model only;
	//! the old model, still alive, keeps its sync. Detaching must drop the connection too.
	void aReboundTempoSyncBarModelEditorDoesNotDisableSyncOnItsOldModel()
	{
		// Declared before the editor so it outlives it: the proof screenshot (below)
		// reparents the editor into this window, and the editor must destruct first.
		std::unique_ptr<QWidget> proofWindow;
		TempoSyncKnobModel first(1.f, 0.f, 100.f, 1.f, 1.f, nullptr, QStringLiteral("Time"));
		TempoSyncKnobModel second(1.f, 0.f, 100.f, 1.f, 1.f, nullptr, QStringLiteral("Time"));
		TempoSyncBarModelEditor editor(QStringLiteral("Time"), &first);
		editor.resize(240, 32);
		editor.show();

		first.setTempoSync(TempoSyncKnobModel::SyncMode::QuarterNote);
		QCOMPARE(first.syncMode(), TempoSyncKnobModel::SyncMode::QuarterNote);
		QTest::keyClick(&editor, Qt::Key_Right);  // normal path: sliderMoved disables sync
		QCOMPARE(first.syncMode(), TempoSyncKnobModel::SyncMode::None);

		first.setTempoSync(TempoSyncKnobModel::SyncMode::QuarterNote);
		editor.setModel(&second);  // rebind: first is no longer the editor's model
		second.setTempoSync(TempoSyncKnobModel::SyncMode::QuarterNote);
		QTest::keyClick(&editor, Qt::Key_Right);

		// Round-2 proof capture (before the assertions, so a failing build captures too):
		// a probe bar editor bound to the OLD model sits in a window with the rebound
		// editor; a label under each shows that editor's syncDescription(), kept live by
		// its syncDescriptionChanged signal. The old model's label therefore visibly reads
		// "Synced to Quarter Note" when its sync survived the key step, and "Tempo Sync"
		// when the bug (or a plain disconnect of the rebound model) took it away. The
		// rebound editor's label shows its bound model B losing sync from the same step.
		if (qEnvironmentVariableIsSet("ZENE_PROOF_SCREENSHOT"))
		{
			proofWindow = std::make_unique<QWidget>();
			auto* layout = new QVBoxLayout(proofWindow.get());
			layout->addWidget(new QLabel(QStringLiteral("Probe editor bound to old model A; rebound editor bound to model B"), proofWindow.get()));
			auto* probe = new TempoSyncBarModelEditor(QStringLiteral("Old model A"), &first, proofWindow.get());
			layout->addWidget(probe);
			auto* oldSyncLabel = new QLabel(proofWindow.get());
			oldSyncLabel->setText(QStringLiteral("Old model A sync: ") + probe->syncDescription());
			connect(probe, &TempoSyncBarModelEditor::syncDescriptionChanged, oldSyncLabel,
				[oldSyncLabel](const QString & text) { oldSyncLabel->setText(QStringLiteral("Old model A sync: ") + text); });
			layout->addWidget(oldSyncLabel);
			editor.resize(480, 32);
			layout->addWidget(&editor);
			auto* newSyncLabel = new QLabel(proofWindow.get());
			newSyncLabel->setText(QStringLiteral("Model B sync: ") + editor.syncDescription());
			connect(&editor, &TempoSyncBarModelEditor::syncDescriptionChanged, newSyncLabel,
				[newSyncLabel](const QString & text) { newSyncLabel->setText(QStringLiteral("Model B sync: ") + text); });
			layout->addWidget(newSyncLabel);
			proofWindow->resize(560, 240);
			proofWindow->show();
			QApplication::processEvents();
			QVERIFY(proofWindow->grab().save(qEnvironmentVariable("ZENE_PROOF_SCREENSHOT")));
		}

		QCOMPARE(second.syncMode(), TempoSyncKnobModel::SyncMode::None);
		QCOMPARE(first.syncMode(), TempoSyncKnobModel::SyncMode::QuarterNote);

		second.setTempoSync(TempoSyncKnobModel::SyncMode::QuarterNote);
		qtWarnings.clear();
		const auto oldHandler = qInstallMessageHandler(collectQtWarning);
		editor.setModel(nullptr);  // detach: no model may receive disableSync() any more
		qInstallMessageHandler(oldHandler);
		QVERIFY(QMetaObject::invokeMethod(&editor, "sliderMoved", Qt::DirectConnection, Q_ARG(float, 42.f)));
		QCOMPARE(second.syncMode(), TempoSyncKnobModel::SyncMode::QuarterNote);
	}

	//! The knob sibling of the bar editor binds the same two connections in modelChanged();
	//! the same rebind/detach rule must hold there.
	void aReboundTempoSyncKnobDoesNotDisableSyncOnItsOldModel()
	{
		TempoSyncKnobModel first(1.f, 0.f, 100.f, 1.f, 1.f, nullptr, QStringLiteral("Time"));
		TempoSyncKnobModel second(1.f, 0.f, 100.f, 1.f, 1.f, nullptr, QStringLiteral("Time"));
		TempoSyncKnob knob(KnobType::Bright26);
		knob.setModel(&first);
		knob.show();

		first.setTempoSync(TempoSyncKnobModel::SyncMode::QuarterNote);
		QTest::keyClick(&knob, Qt::Key_Right);  // normal path: sliderMoved disables sync
		QCOMPARE(first.syncMode(), TempoSyncKnobModel::SyncMode::None);

		first.setTempoSync(TempoSyncKnobModel::SyncMode::QuarterNote);
		knob.setModel(&second);  // rebind: first is no longer the knob's model
		second.setTempoSync(TempoSyncKnobModel::SyncMode::QuarterNote);
		QTest::keyClick(&knob, Qt::Key_Right);
		QCOMPARE(second.syncMode(), TempoSyncKnobModel::SyncMode::None);
		QCOMPARE(first.syncMode(), TempoSyncKnobModel::SyncMode::QuarterNote);

		second.setTempoSync(TempoSyncKnobModel::SyncMode::QuarterNote);
		qtWarnings.clear();
		const auto oldHandler = qInstallMessageHandler(collectQtWarning);
		knob.setModel(nullptr);  // detach: no model may receive disableSync() any more
		qInstallMessageHandler(oldHandler);
		QVERIFY(QMetaObject::invokeMethod(&knob, "sliderMoved", Qt::DirectConnection, Q_ARG(float, 42.f)));
		QCOMPARE(second.syncMode(), TempoSyncKnobModel::SyncMode::QuarterNote);
	}

	//! cluster new-p21-214: LfoControllerDialog::modelChanged() dereferenced the result of
	//! castModel<LfoController>() at once, for every knob and button group. ModelView::setModel()
	//! calls modelChanged() for whatever it is handed, so a detached model crashed the dialog.
	//! The shipped construction still binds all six controls to the controller's own models.
	void anLfoControllerDialogBindsEveryControlOfItsController()
	{
		ProbeLfoController lfo(nullptr);
		std::unique_ptr<ControllerDialog> shipped(lfo.createDialog(nullptr));
		QVERIFY2(shipped != nullptr, "the LFO controller created no dialog");
		QVERIFY2(qobject_cast<LfoControllerDialog*>(shipped.get()) != nullptr,
			"an LFO controller no longer creates an LFO dialog");
		QCOMPARE(shipped->model(), static_cast<Model*>(&lfo));

		ProbeLfoControllerDialog dialog(&lfo, nullptr);
		QCOMPARE(dialog.lfoForTest(), static_cast<LfoController*>(&lfo));
		QCOMPARE(dialog.castForTest(), static_cast<LfoController*>(&lfo));
		QCOMPARE(dialog.boundModels(), lfo.models());
	}

	//! Failure path: a detached model (ModelView::setModel(nullptr)) crashed in modelChanged().
	void anLfoControllerDialogSurvivesADetachedModel()
	{
		ProbeLfoController lfo(nullptr);
		ProbeLfoControllerDialog dialog(&lfo, nullptr);

		dialog.setModel(nullptr);

		QCOMPARE(dialog.model(), static_cast<Model*>(nullptr));
		QVERIFY(dialog.lfoForTest() == nullptr);
		QVERIFY(dialog.castForTest() == nullptr);
	}

	//! The base class's own detach installs a default-constructed Model, which is not an LFO
	//! controller either: castModel() returns null for it, and nothing may dereference it.
	void anLfoControllerDialogSurvivesUnsetModel()
	{
		ProbeLfoController lfo(nullptr);
		ProbeLfoControllerDialog dialog(&lfo, nullptr);

		dialog.unsetModel();

		QVERIFY(dialog.model() != nullptr);
		QVERIFY(dialog.castForTest() == nullptr);
		QVERIFY(dialog.lfoForTest() == nullptr);
	}

	//! Exhaustion of the accepted type: a foreign model is refused, not dereferenced as an LFO.
	void anLfoControllerDialogRefusesAForeignModel()
	{
		ProbeLfoController lfo(nullptr);
		ProbeLfoControllerDialog dialog(&lfo, nullptr);
		FloatModel foreign(0.0f, 0.0f, 1.0f, 0.01f, nullptr, QStringLiteral("foreign model"));

		dialog.setModel(&foreign);

		QCOMPARE(dialog.model(), static_cast<Model*>(&foreign));
		QVERIFY(dialog.castForTest() == nullptr);
		QVERIFY(dialog.lfoForTest() == nullptr);
	}

	//! Reconfiguration: re-attaching the controller after a detach binds every control again.
	void anLfoControllerDialogBindsAgainWhenTheControllerComesBack()
	{
		ProbeLfoController lfo(nullptr);
		ProbeLfoControllerDialog dialog(&lfo, nullptr);

		dialog.setModel(nullptr);
		dialog.setModel(&lfo);

		QCOMPARE(dialog.lfoForTest(), static_cast<LfoController*>(&lfo));
		QCOMPARE(dialog.boundModels(), lfo.models());
	}

	void barModelEditorStoresItsFixedVerticalPolicy()
	{
		FloatModel model(0.5f, 0.f, 1.f, 0.01f, nullptr, QStringLiteral("Level"));
		BarModelEditor editor(QStringLiteral("Level"), &model);

		auto const storedPolicy = static_cast<QWidget const &>(editor).sizePolicy();
		QVERIFY(storedPolicy.horizontalPolicy() == QSizePolicy::Preferred);
		QVERIFY(storedPolicy.verticalPolicy() == QSizePolicy::Fixed);
	}

	void changingBarModelEditorColorsSchedulesRepaints()
	{
		FloatModel model(0.5f, 0.f, 1.f, 0.01f);
		PaintCountingBarModelEditor editor(QStringLiteral("Gain"), &model);
		editor.resize(120, 24);
		editor.show();
		QTRY_VERIFY(editor.paintCount() > 0);

		int paintCount = editor.paintCount();
		editor.setBackgroundBrush(QBrush(Qt::red));
		QTRY_VERIFY(editor.paintCount() > paintCount);

		paintCount = editor.paintCount();
		editor.setBarBrush(QBrush(Qt::green));
		QTRY_VERIFY(editor.paintCount() > paintCount);

		paintCount = editor.paintCount();
		editor.setTextColor(Qt::blue);
		QTRY_VERIFY(editor.paintCount() > paintCount);
	}

	void aDraggableWithAConstantModelStaysPut()
	{
		FloatModel model(5.f, 0.f, 10.f, 0.1f);
		QWidget parent;
		Draggable draggable(FloatModelEditorBase::DirectionOfManipulation::Vertical,
			&model, QPixmap(8, 8), 20, 80, &parent);
		const QPoint expectedPosition(23, 29);

		model.setRange(5.f, 5.f, 0.1f);
		draggable.move(expectedPosition);
		QVERIFY(QMetaObject::invokeMethod(&draggable, "handleMovement", Qt::DirectConnection));
		QCOMPARE(draggable.pos(), expectedPosition);
	}

	void aDraggableWithCoincidentEndpointsDoesNotChangeTheModel()
	{
		FloatModel model(50.f, 0.f, 100.f, 1.f);
		QWidget parent;
		Draggable draggable(FloatModelEditorBase::DirectionOfManipulation::Vertical,
			&model, QPixmap(10, 10), 50, 50, &parent);
		parent.show();

		QTest::mousePress(&draggable, Qt::LeftButton, Qt::NoModifier, QPoint(4, 4));
		QTest::mouseMove(&draggable, QPoint(6, 6));
		QTest::mouseRelease(&draggable, Qt::LeftButton, Qt::NoModifier, QPoint(6, 6));
		QCOMPARE(model.value(), 50.f);
	}

	//! Cluster new-p12-74 (BUG 15): a replacement pixmap of a different size must leave the handle on the
	//! model value - the widget is the pixmap's size, re-centred on the value at once, and a later value
	//! change still centres on the new size. setPixmap() used to only paint the new pixmap.
	void changingADraggablesPixmapRecentersTheHandle()
	{
		FloatModel model(50.f, 0.f, 100.f, 1.f);
		QWidget parent;
		Draggable draggable(FloatModelEditorBase::DirectionOfManipulation::Vertical,
			&model, QPixmap(10, 10), 20, 80, &parent);
		draggable.resize(draggable.sizeHint());  // the owner gives it its size hint, as a layout would
		QCOMPARE(draggable.pos().y(), 45);  // 20 + (80 - 20) * 0.5 = 50, less half of the 10 px handle

		draggable.setPixmap(QPixmap(10, 30));
		QCOMPARE(draggable.sizeHint(), QSize(10, 30));
		QCOMPARE(draggable.size(), QSize(10, 30));  // it paints into rect(): the rect follows the pixmap
		QCOMPARE(draggable.pos().y(), 35);  // still centred on 50
		QCOMPARE(draggable.pos().y() + draggable.height() / 2, 50);

		model.setValue(100.f);
		QCOMPARE(draggable.pos().y(), 65);  // 80, less half of the taller handle
		QCOMPARE(draggable.pos().y() + draggable.height() / 2, 80);
	}

	//! The size hint is the pixmap's size, so the layout that owns the handle has to hear about a
	//! replacement: it lays out again and the handle takes the new size with no other event.
	void changingADraggablesPixmapRenotifiesItsLayout()
	{
		FloatModel model(50.f, 0.f, 100.f, 1.f);
		QWidget parent;
		auto* layout = new CountingLayout;
		parent.setLayout(layout);
		layout->setContentsMargins(0, 0, 0, 0);
		Draggable draggable(FloatModelEditorBase::DirectionOfManipulation::Vertical,
			&model, QPixmap(10, 10), 20, 80, &parent);
		layout->addWidget(&draggable, 0, Qt::AlignTop);  // a panel keeps the handle at its size hint
		parent.resize(120, 200);
		parent.show();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
		const int runsBefore = layout->runs;
		QVERIFY2(runsBefore > 0, "the layout never laid the handle out");

		draggable.setPixmap(QPixmap(10, 30));
		QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
		QVERIFY2(layout->runs > runsBefore, "the replacement pixmap did not notify the layout");
		QCOMPARE(draggable.sizeHint(), QSize(10, 30));
		QCOMPARE(draggable.height(), draggable.sizeHint().height());  // the row it was given follows
	}

	//! The other direction sits on the value line too: a wider replacement is centred by its width, and
	//! the handle's row is left alone.
	void changingAHorizontalDraggablesPixmapRecentersTheHandle()
	{
		FloatModel model(50.f, 0.f, 100.f, 1.f);
		QWidget parent;
		Draggable draggable(FloatModelEditorBase::DirectionOfManipulation::Horizontal,
			&model, QPixmap(10, 10), 20, 80, &parent);
		draggable.move(45, 7);
		draggable.resize(draggable.sizeHint());

		draggable.setPixmap(QPixmap(30, 10));
		QCOMPARE(draggable.size(), QSize(30, 10));
		QCOMPARE(draggable.pos(), QPoint(35, 7));  // centred on 50, the row untouched
	}

	//! The failure path: an empty pixmap is a legal replacement - there is no half-height to subtract, so
	//! the handle lands on the value and a real pixmap restores the offset. The default-value pixmap only
	//! changes the paint, so it must not move or resize the handle.
	void anEmptyPixmapLeavesTheHandleOnTheValue()
	{
		FloatModel model(50.f, 0.f, 100.f, 1.f);
		QWidget parent;
		Draggable draggable(FloatModelEditorBase::DirectionOfManipulation::Vertical,
			&model, QPixmap(10, 10), 20, 80, &parent);
		draggable.resize(draggable.sizeHint());

		draggable.setPixmap(QPixmap());
		QCOMPARE(draggable.sizeHint(), QSize(0, 0));
		QCOMPARE(draggable.size(), QSize(0, 0));
		QCOMPARE(draggable.pos().y(), 50);  // no half-height to subtract

		draggable.setPixmap(QPixmap(10, 30));
		QCOMPARE(draggable.pos(), QPoint(0, 35));

		draggable.setDefaultValPixmap(QPixmap(10, 10), 50.f);
		QCOMPARE(draggable.pos(), QPoint(0, 35));
		QCOMPARE(draggable.size(), QSize(10, 30));  // paint-only: the geometry stays the handle's
	}

	//! This suite's GUI artifact for the fix: two handles for the same model value in the window they sit
	//! in - the left one with the pixmap it was built with, the right one after a taller replacement - each
	//! drawn at its own pixmap's size and centred on the line the value maps to. Captured with
	//! QWidget::grab(): window.screenshot needs a main window, and this suite starts no GuiApplication.
	void aReplacedPixmapIsDrawnOnTheValueAtItsOwnSize()
	{
		FloatModel model(50.f, 0.f, 100.f, 1.f);
		ValueLineBoard board;
		board.resize(240, 100);
		QPixmap built(10, 10);
		built.fill(QColor(90, 160, 240));
		QPixmap taller(10, 30);
		taller.fill(QColor(120, 200, 150));
		Draggable unchanged(FloatModelEditorBase::DirectionOfManipulation::Vertical,
			&model, built, 20, 80, &board);
		unchanged.move(40, unchanged.y());
		Draggable replaced(FloatModelEditorBase::DirectionOfManipulation::Vertical,
			&model, built, 20, 80, &board);
		replaced.move(140, replaced.y());
		unchanged.resize(unchanged.sizeHint());  // the owner's sizing, as a layout would do it
		replaced.resize(replaced.sizeHint());

		replaced.setPixmap(taller);
		board.show();
		QCoreApplication::processEvents();

		QCOMPARE(unchanged.pos(), QPoint(40, 45));
		QCOMPARE(unchanged.pos().y() + unchanged.height() / 2, 50);
		QCOMPARE(replaced.pos(), QPoint(140, 35));
		QCOMPARE(replaced.size(), QSize(10, 30));
		QCOMPARE(replaced.pos().y() + replaced.height() / 2, 50);
		const QString path = capturePath(QStringLiteral("draggable-pixmap-swap.png"));
		QVERIFY2(!path.isEmpty() && board.grab().save(path, "PNG") && QFileInfo(path).size() > 0,
			qPrintable(path));
		qInfo().noquote() << "captured the replaced handle with QWidget::grab() ->" << path;
	}

	void theKeysStepAndJumpLikeASlider()
	{
		FloatModel model(50.f, 0.f, 100.f, 1.f, nullptr, QStringLiteral("Cutoff"));
		KeyCatcher parent;
		Knob knob(KnobType::Bright26, &parent);
		knob.setModel(&model);
		parent.show();
		knob.setFocus();

		QTest::keyClick(&knob, Qt::Key_Up);
		QCOMPARE(model.value(), 51.f);  // one notch: 100 / 100 = 1 step
		QTest::keyClick(&knob, Qt::Key_Left);
		QCOMPARE(model.value(), 50.f);
		QTest::keyClick(&knob, Qt::Key_PageUp);
		QCOMPARE(model.value(), 60.f);  // coarse: a tenth of the range
		QTest::keyClick(&knob, Qt::Key_Up, Qt::ShiftModifier);
		QCOMPARE(model.value(), 70.f);  // Shift is coarse, as on the wheel
		QTest::keyClick(&knob, Qt::Key_Home);
		QCOMPARE(model.value(), 0.f);
		QTest::keyClick(&knob, Qt::Key_End);
		QCOMPARE(model.value(), 100.f);
		QTest::keyClick(&knob, Qt::Key_Down, Qt::ControlModifier);
		QCOMPARE(model.value(), 99.f);  // Control is fine; never less than one step

		QVERIFY2(parent.keys.isEmpty(), qPrintable(QStringLiteral("a stepping key reached the parent: 0x") + QString::number(parent.keys.value(0), 16)));
		QTest::keyClick(&knob, Qt::Key_Space);
		QCOMPARE(parent.keys, QList<int>{Qt::Key_Space});  // not taken: the transport still has it
		QCOMPARE(model.value(), 99.f);
	}

	//! cluster 1405: a keyboard edit is one undo step. FloatModelEditorBase::keyPressEvent
	//! steps through AutomatableModel::setValue()/incValue(), which checkpoints before
	//! writing (the journal default), so each press - arrow, Page, Home, End - pushes
	//! exactly one journal step and Undo walks them back one at a time. A press that
	//! cannot change the value (already at the maximum) pushes none, and neither does
	//! a key the knob does not take (Space).
	void keyboardEditsAreUndoableOneStepEach()
	{
		FloatModel model(50.f, 0.f, 100.f, 1.f, nullptr, QStringLiteral("Cutoff"));
		KeyCatcher parent;
		Knob knob(KnobType::Bright26, &parent);
		knob.setModel(&model);
		parent.show();
		knob.setFocus();

		auto* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		const bool wasJournalling = journal->isJournalling();
		journal->setJournalling(true);
		const QScopeGuard restoreJournalling([journal, wasJournalling] { journal->setJournalling(wasJournalling); });
		const int depth = journal->undoDepth();

		QTest::keyClick(&knob, Qt::Key_Up);
		QCOMPARE(model.value(), 51.f);
		QCOMPARE(journal->undoDepth(), depth + 1);
		QTest::keyClick(&knob, Qt::Key_PageUp);
		QCOMPARE(model.value(), 61.f);
		QCOMPARE(journal->undoDepth(), depth + 2);
		QTest::keyClick(&knob, Qt::Key_Home);
		QCOMPARE(model.value(), 0.f);
		QCOMPARE(journal->undoDepth(), depth + 3);
		QTest::keyClick(&knob, Qt::Key_End);
		QCOMPARE(model.value(), 100.f);
		QCOMPARE(journal->undoDepth(), depth + 4);

		QTest::keyClick(&knob, Qt::Key_Up);  // at the maximum: no change, no step
		QCOMPARE(model.value(), 100.f);
		QCOMPARE(journal->undoDepth(), depth + 4);
		QTest::keyClick(&knob, Qt::Key_Space);  // not the knob's key: passes on
		QCOMPARE(journal->undoDepth(), depth + 4);

		journal->undo();  // End
		QCOMPARE(model.value(), 0.f);
		journal->undo();  // Home
		QCOMPARE(model.value(), 61.f);
		journal->undo();  // PageUp
		QCOMPARE(model.value(), 51.f);
		journal->undo();  // Up
		QCOMPARE(model.value(), 50.f);
		QCOMPARE(journal->undoDepth(), depth);

		journal->redo();  // Up again
		QCOMPARE(model.value(), 51.f);
		QCOMPARE(journal->undoDepth(), depth + 1);
		journal->undo();
		QCOMPARE(model.value(), 50.f);
		QCOMPARE(journal->undoDepth(), depth);
	}

	void lcdFloatWheelHonorsInvertedDirection()
	{
		FloatModel model(5.f, 0.f, 10.f, 1.f, nullptr, QStringLiteral("Frequency"));
		LcdFloatSpinBox spinBox(2, 2, QStringLiteral("Frequency"));
		spinBox.setModel(&model);
		spinBox.show();
		QApplication::processEvents();

		const QPointF localPosition(1, 1);
		const QPointF globalPosition(spinBox.mapToGlobal(localPosition.toPoint()));
		QWheelEvent regularWheel(localPosition, globalPosition, QPoint(), QPoint(0, 120), Qt::NoButton,
			Qt::NoModifier, Qt::NoScrollPhase, false);
		QApplication::sendEvent(&spinBox, &regularWheel);
		QCOMPARE(model.value(), 6.f);

		QWheelEvent invertedWheel(localPosition, globalPosition, QPoint(), QPoint(0, 120), Qt::NoButton,
			Qt::NoModifier, Qt::NoScrollPhase, true);
		QApplication::sendEvent(&spinBox, &invertedWheel);
		QCOMPARE(model.value(), 5.f);
	}

	void parentlessColorChooserHandlesKeyRelease()
	{
		ColorChooser chooser;
		qtWarnings.clear();
		const auto oldHandler = qInstallMessageHandler(collectQtWarning);
		QKeyEvent event(QEvent::KeyRelease, Qt::Key_A, Qt::NoModifier);
		QApplication::sendEvent(&chooser, &event);
		qInstallMessageHandler(oldHandler);

		QVERIFY2(qtWarnings.isEmpty(), qPrintable(qtWarnings.join(QLatin1Char('\n'))));
	}

	void theNameComesFromTheKnobItsModelOrItsDescription()
	{
		FloatModel model(0.f, 0.f, 1.f, 0.01f, nullptr, QStringLiteral("Resonance"));
		Knob named(KnobType::Bright26, nullptr, QStringLiteral("Filter resonance"));
		named.setModel(&model);
		QCOMPARE(named.accessibleName(), QStringLiteral("Filter resonance"));

		Knob fromModel(KnobType::Bright26);
		fromModel.setModel(&model);
		QCOMPARE(fromModel.accessibleName(), QStringLiteral("Resonance"));

		FloatModel anonymous(0.f, 0.f, 1.f, 0.01f);
		Knob fromHint(KnobType::Bright26);
		fromHint.setModel(&anonymous);
		fromHint.setHintText(QStringLiteral("Attack:"), QStringLiteral("ms"));
		fromHint.show();  // the hint usually comes after the model; the name settles on show
		QCOMPARE(fromHint.accessibleName(), QStringLiteral("Attack"));

		Knob explicitName(KnobType::Bright26);
		explicitName.setAccessibleName(QStringLiteral("Master pitch"));
		explicitName.setModel(&model);
		QCOMPARE(explicitName.accessibleName(), QStringLiteral("Master pitch"));
	}

	void aFaderAnswersTheSliderKeys()
	{
		FloatModel model(1.f, 0.f, 2.f, 0.01f, nullptr, QStringLiteral("Volume"));
		KeyCatcher parent;
		Fader fader(&model, QStringLiteral("Channel volume"), &parent);
		QCOMPARE(fader.focusPolicy(), Qt::TabFocus);
		parent.show();

		QTest::keyClick(&fader, Qt::Key_Up);
		QVERIFY(model.value() > 1.f);  // a step of the wheel's size, in dB
		QTest::keyClick(&fader, Qt::Key_Down);
		QTest::keyClick(&fader, Qt::Key_Down);
		QVERIFY(model.value() < 1.f);
		QTest::keyClick(&fader, Qt::Key_End);
		QCOMPARE(model.value(), 2.f);
		QTest::keyClick(&fader, Qt::Key_Home);
		QCOMPARE(model.value(), 0.f);
		QVERIFY(parent.keys.isEmpty());
		QTest::keyClick(&fader, Qt::Key_Space);
		QCOMPARE(parent.keys, QList<int>{Qt::Key_Space});
	}

	//! new-p10-130: a keyboard edit must be ONE undo step and undo must restore
	//! the pre-edit value - the claim "keyboard fader edits bypass undo
	//! checkpoints" is tested here rather than assumed. Each key below changes
	//! the value, so each must add exactly one step; a key that cannot change
	//! the value (End at the maximum) must add none.
	void keyboardEditsAreUndoableSteps()
	{
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		QVERIFY(journal->isJournalling());

		FloatModel model(1.f, 0.f, 2.f, 0.01f, nullptr, QStringLiteral("Volume"));
		QWidget parent;
		Fader fader(&model, QStringLiteral("Channel volume"), &parent);
		parent.show();

		journal->clearJournal();
		const float before = model.value();
		QTest::keyClick(&fader, Qt::Key_Up);
		QVERIFY(model.value() > before);
		QCOMPARE(journal->undoDepth(), 1);
		journal->undo();
		QCOMPARE(model.value(), before);

		journal->clearJournal();
		QTest::keyClick(&fader, Qt::Key_End);
		QCOMPARE(model.value(), 2.f);
		QCOMPARE(journal->undoDepth(), 1);
		journal->undo();
		QCOMPARE(model.value(), before);

		journal->clearJournal();
		QTest::keyClick(&fader, Qt::Key_Home);
		QCOMPARE(model.value(), 0.f);
		QCOMPARE(journal->undoDepth(), 1);
		journal->undo();
		QCOMPARE(model.value(), before);

		// Exhaustion: at the maximum, End changes nothing and records nothing.
		journal->clearJournal();
		model.setValue(2.f);
		journal->clearJournal();
		QTest::keyClick(&fader, Qt::Key_End);
		QCOMPARE(model.value(), 2.f);
		QCOMPARE(journal->undoDepth(), 0);
	}

	//! The same claim for a knob (FloatModelEditorBase): Up, PageUp and Home
	//! each record exactly one step whose undo restores the value.
	void knobKeyboardEditsAreUndoableSteps()
	{
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		QVERIFY(journal->isJournalling());

		FloatModel model(50.f, 0.f, 100.f, 1.f, nullptr, QStringLiteral("Cutoff"));
		QWidget window;
		auto* knob = new Knob(KnobType::Bright26, &window);
		knob->setModel(&model);
		window.show();
		knob->setFocus();

		journal->clearJournal();
		QTest::keyClick(knob, Qt::Key_Up);
		QCOMPARE(model.value(), 51.f);
		QCOMPARE(journal->undoDepth(), 1);
		journal->undo();
		QCOMPARE(model.value(), 50.f);

		journal->clearJournal();
		QTest::keyClick(knob, Qt::Key_PageUp);
		QCOMPARE(model.value(), 60.f);
		QCOMPARE(journal->undoDepth(), 1);
		journal->undo();
		QCOMPARE(model.value(), 50.f);

		journal->clearJournal();
		QTest::keyClick(knob, Qt::Key_Home);
		QCOMPARE(model.value(), 0.f);
		QCOMPARE(journal->undoDepth(), 1);
		journal->undo();
		QCOMPARE(model.value(), 50.f);
	}

	void anLcdNumberAnswersTheSliderKeys()
	{
		IntModel model(5, 0, 100, nullptr, QStringLiteral("Steps"));
		KeyCatcher parent;
		LcdSpinBox lcd(3, &parent);
		lcd.setModel(&model);
		QCOMPARE(lcd.focusPolicy(), Qt::TabFocus);
		parent.show();

		QTest::keyClick(&lcd, Qt::Key_Up);
		QCOMPARE(model.value(), 6);
		QTest::keyClick(&lcd, Qt::Key_PageUp);
		QCOMPARE(model.value(), 16);  // ten steps
		QTest::keyClick(&lcd, Qt::Key_End);
		QCOMPARE(model.value(), 100);
		QTest::keyClick(&lcd, Qt::Key_Home);
		QCOMPARE(model.value(), 0);
		QTest::keyClick(&lcd, Qt::Key_Space);
		QCOMPARE(parent.keys, QList<int>{Qt::Key_Space});
	}

	void horizontalWheelEventIsIgnoredByIntegerLcdSpinBox()
	{
		IntModel integerModel(50, 0, 100);
		LcdSpinBox integerLcd(3, nullptr);
		integerLcd.setModel(&integerModel);
		QWheelEvent integerWheel(QPointF(0, 0), QPointF(0, 0), QPoint(120, 0), QPoint(120, 0),
			Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
		QCoreApplication::sendEvent(&integerLcd, &integerWheel);
		QCOMPARE(integerModel.value(), 50);
		QVERIFY(!integerWheel.isAccepted());
	}

	//! A trackpad sends vertical pixel deltas with no angle delta: the integer LCD must
	//! step on them (cluster new-p17-75). One step per 10 accumulated pixels, and a
	//! reversal discards the partial carry instead of cancelling against it.
	void pixelWheelStepsIntegerLcdSpinBox()
	{
		IntModel model(50, 0, 100);
		LcdSpinBox lcd(3, nullptr);
		lcd.setModel(&model);
		const auto pixelWheel = [](int pixels, bool inverted) {
			return QWheelEvent(QPointF(1, 1), QPointF(1, 1), QPoint(0, pixels), QPoint(0, 0),
				Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, inverted);
		};
		QWheelEvent small = pixelWheel(4, false);
		QCoreApplication::sendEvent(&lcd, &small);
		QCOMPARE(model.value(), 50);
		QVERIFY(small.isAccepted());
		QWheelEvent remainder = pixelWheel(6, false);
		QCoreApplication::sendEvent(&lcd, &remainder);
		QCOMPARE(model.value(), 51);
		QWheelEvent negative = pixelWheel(-25, false);
		QCoreApplication::sendEvent(&lcd, &negative);
		QCOMPARE(model.value(), 49);
		QWheelEvent inverted = pixelWheel(10, true);
		QCoreApplication::sendEvent(&lcd, &inverted);
		QCOMPARE(model.value(), 48);
		QWheelEvent horizontal(QPointF(1, 1), QPointF(1, 1), QPoint(120, 0), QPoint(0, 0),
			Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
		QCoreApplication::sendEvent(&lcd, &horizontal);
		QCOMPARE(model.value(), 48);
		QVERIFY(!horizontal.isAccepted());
	}

	//! The float LCD answers pixel-only events the same way, in its fraction half (the
	//! event at x=1 lands in the fraction field while the unshown widget has zero width,
	//! so one 10px carry is one model step).
	void pixelWheelStepsFloatLcdSpinBox()
	{
		FloatModel model(50.f, 0.f, 100.f, 0.5f);
		LcdFloatSpinBox lcd(3, 2);
		lcd.setModel(&model);
		const auto pixelWheel = [](int pixels) {
			return QWheelEvent(QPointF(1, 1), QPointF(1, 1), QPoint(0, pixels), QPoint(0, 0),
				Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
		};
		QWheelEvent first = pixelWheel(10);
		QCoreApplication::sendEvent(&lcd, &first);
		QCOMPARE(model.value(), 50.5f);
		QVERIFY(first.isAccepted());
		QWheelEvent negative = pixelWheel(-10);
		QCoreApplication::sendEvent(&lcd, &negative);
		QCOMPARE(model.value(), 50.f);
		QWheelEvent horizontal(QPointF(1, 1), QPointF(1, 1), QPoint(120, 0), QPoint(0, 0),
			Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
		QCoreApplication::sendEvent(&lcd, &horizontal);
		QCOMPARE(model.value(), 50.f);
		QVERIFY(!horizontal.isAccepted());
	}

	//! Inverted pixel-only events accumulate in the direction the inversion gives them: the
	//! carry is compared against that adjusted direction, so two small events of the same
	//! raw sign still add up instead of discarding each other (cluster new-p17-75).
	void invertedPixelWheelAccumulatesInBothLcds()
	{
		IntModel integerModel(50, 0, 100);
		LcdSpinBox integerLcd(3, nullptr);
		integerLcd.setModel(&integerModel);
		FloatModel floatModel(50.f, 0.f, 100.f, 0.5f);
		LcdFloatSpinBox floatLcd(3, 2);
		floatLcd.setModel(&floatModel);
		const auto pixelWheel = [](QWidget* widget, int pixels) {
			QWheelEvent event(QPointF(1, 1), QPointF(1, 1), QPoint(0, pixels), QPoint(),
				Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, true);
			QCoreApplication::sendEvent(widget, &event);
		};
		pixelWheel(&integerLcd, 4);
		QCOMPARE(integerModel.value(), 50);  // 4px is below the 10px step
		pixelWheel(&integerLcd, 6);
		QCOMPARE(integerModel.value(), 49);  // 4px + 6px inverted is one step down
		pixelWheel(&integerLcd, 3);
		QCOMPARE(integerModel.value(), 49);
		pixelWheel(&integerLcd, 8);
		QCOMPARE(integerModel.value(), 48);  // 3px + 8px: one more step, 1px left over

		pixelWheel(&floatLcd, 4);
		QCOMPARE(floatModel.value(), 50.f);
		pixelWheel(&floatLcd, 6);
		QCOMPARE(floatModel.value(), 49.5f);
		pixelWheel(&floatLcd, 3);
		pixelWheel(&floatLcd, 8);
		QCOMPARE(floatModel.value(), 49.f);
	}

	void floatPixelWheelKeepsThePositionStepChoice()
	{
		FloatModel model(50.f, 0.f, 100.f, 0.5f);
		QWidget parent;
		LcdFloatSpinBox lcd(3, 2, QString(), &parent);
		lcd.setModel(&model);
		parent.show();
		QApplication::processEvents();
		const int wholeWidth = lcd.findChildren<LcdWidget*>().size() > 0 ? lcd.width() / 2 : 0;
		QWheelEvent wholeWheel(QPointF(1, 1), lcd.mapToGlobal(QPoint(1, 1)), QPoint(0, 10), QPoint(0, 0),
			Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
		QCoreApplication::sendEvent(&lcd, &wholeWheel);
		QCOMPARE(model.value(), wholeWidth > 1 ? 51.f : 50.5f);
	}

	void horizontalWheelEventIsIgnoredByFloatLcdSpinBox()
	{
		FloatModel floatModel(50.f, 0.f, 100.f, 1.f);
		LcdFloatSpinBox floatLcd(3, 2);
		floatLcd.setModel(&floatModel);
		QWheelEvent floatWheel(QPointF(0, 0), QPointF(0, 0), QPoint(120, 0), QPoint(120, 0),
			Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
		QCoreApplication::sendEvent(&floatLcd, &floatWheel);
		QCOMPARE(floatModel.value(), 50.f);
		QVERIFY(!floatWheel.isAccepted());
	}

	//! Cluster new-p23-100: FloatModelEditorBase::wheelEvent took its direction from deltaY alone
	//! (-1 when deltaY == 0) and only consulted deltaX under an exact Alt modifier, so a
	//! horizontal-only wheel/trackpad scroll stepped the wrong way (and inverted() flipped that
	//! wrong sign). A horizontal-only event steps by deltaX whatever the modifiers - with the
	//! Alt fine step kept - while a vertical delta still wins on a diagonal event, and a
	//! both-zero event keeps the old decrement.
	void aHorizontalWheelTurnStepsTheKnobByItsOwnDirection()
	{
		FloatModel model(50.f, 0.f, 100.f, 1.f);
		QWidget parent;
		Knob knob(KnobType::Bright26, &parent);
		knob.setModel(&model);
		parent.show();
		QApplication::processEvents();

		const auto sendWheel = [&knob](const QPoint& angleDelta, Qt::KeyboardModifiers modifiers, bool inverted) {
			const QPointF local = knob.rect().center();
			QWheelEvent wheel(local, knob.mapToGlobal(local.toPoint()), QPoint(), angleDelta,
				Qt::NoButton, modifiers, Qt::NoScrollPhase, inverted);
			QApplication::sendEvent(&knob, &wheel);
			return wheel.isAccepted();
		};

		model.setValue(50.f);
		QVERIFY(sendWheel(QPoint(120, 0), Qt::NoModifier, false));
		QCOMPARE(model.value(), 51.f);  // horizontal-only, positive: one notch up

		model.setValue(50.f);
		QVERIFY(sendWheel(QPoint(-120, 0), Qt::NoModifier, false));
		QCOMPARE(model.value(), 49.f);  // horizontal-only, negative: one notch down

		model.setValue(50.f);
		QVERIFY(sendWheel(QPoint(120, 0), Qt::NoModifier, true));
		QCOMPARE(model.value(), 49.f);  // natural scrolling flips the horizontal direction too

		model.setValue(50.f);
		QVERIFY(sendWheel(QPoint(120, 0), Qt::AltModifier, false));
		QCOMPARE(model.value(), 51.f);  // the Alt-on-some-systems quirk still reads deltaX, at the fine step

		model.setValue(50.f);
		QVERIFY(sendWheel(QPoint(-120, 120), Qt::NoModifier, false));
		QCOMPARE(model.value(), 51.f);  // diagonal trackpad: the vertical delta wins

		model.setValue(50.f);
		QVERIFY(sendWheel(QPoint(0, 0), Qt::NoModifier, false));
		QCOMPARE(model.value(), 49.f);  // both zero: the old default step, unchanged
	}

	//! The same turn drawn: a BarModelEditor (the same FloatModelEditorBase::wheelEvent the
	//! Knob inherits) turned by a positive horizontal-only wheel. Its bar is painted from the
	//! model itself, so the stepped value is visible - a Knob's flat drawing sizes itself from
	//! its embedded pixmap, which loads 1x1 in this headless suite. Rendered with
	//! QWidget::render() into a dark image; this suite starts no GuiApplication, so
	//! window.screenshot has no main window to render.
	void aHorizontalWheelTurnIsDrawnOnTheKnob()
	{
		FloatModel model(5.f, 0.f, 10.f, 1.f);
		ValueLineBoard board;
		board.resize(240, 120);
		auto* editor = new BarModelEditor(QStringLiteral("Volume"), &model, &board);
		editor->setGeometry(8, 30, 224, 16);
		board.show();
		QApplication::processEvents();

		const QPointF local = editor->rect().center();
		QWheelEvent wheel(local, editor->mapToGlobal(local.toPoint()), QPoint(), QPoint(120, 0),
			Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
		QApplication::sendEvent(editor, &wheel);
		QCOMPARE(model.value(), 6.f);  // 10 / 100 steps -> one step of 1
		QApplication::processEvents();

		QImage img(board.width() * 4, board.height() * 4, QImage::Format_ARGB32);
		img.fill(QColor(32, 34, 40));
		QPainter painter(&img);
		painter.scale(4, 4);
		painter.setPen(QColor(210, 210, 210));
		painter.drawText(8, 14, QStringLiteral("horizontal wheel +120: value ") + QString::number(model.value()));
		editor->render(&painter, editor->pos());
		painter.end();

		const QString path = capturePath(QStringLiteral("knob-horizontal-wheel.png"));
		QVERIFY2(!path.isEmpty() && img.save(path, "PNG") && QFileInfo(path).size() > 0,
			qPrintable(path));
		qInfo().noquote() << "captured the editor after a horizontal wheel turn ->" << path;
	}

	//! An LCD float shows the whole and the fractional part of a value it can name, a negative
	//! fraction included: -0.5 is the whole "-0" and the fraction "500", not "0" and "500".
	void lcdFloatShowsWholeAndFractionalParts()
	{
		FloatModel model(12.f, -1000.f, 1000.f, 0.f, nullptr, QStringLiteral("Frequency"));
		LcdFloatSpinBox spinBox(4, 3, QStringLiteral("Frequency"));
		spinBox.setModel(&model);
		LcdWidget* whole = lcdField(spinBox, 4);
		LcdWidget* fraction = lcdField(spinBox, 3);
		QVERIFY(whole != nullptr);
		QVERIFY(fraction != nullptr);

		model.setValue(12.375f);
		QCOMPARE(whole->displayTextForTest(), QStringLiteral("12"));
		QCOMPARE(fraction->displayTextForTest(), QStringLiteral("375"));

		model.setValue(-0.5f);
		QCOMPARE(whole->displayTextForTest(), QStringLiteral("-0"));
		QCOMPARE(fraction->displayTextForTest(), QStringLiteral("500"));
	}

	//! A value no int can hold - a NaN, an infinity, or a number past the int range - has no
	//! defined float-to-int conversion. update() used to cast it anyway (cluster new-p16-99), so
	//! the field painted whatever the undefined conversion left behind. It now shows the
	//! no-number text, and a later value shows as usual.
	void lcdFloatShowsNoNumberInsteadOfCastingUnrepresentableValues()
	{
		const float nan = std::numeric_limits<float>::quiet_NaN();
		const float inf = std::numeric_limits<float>::infinity();
		FloatModel model(1.f, -1e30f, 1e30f, 0.f, nullptr, QStringLiteral("Frequency"));
		LcdFloatSpinBox spinBox(4, 3, QStringLiteral("Frequency"));
		spinBox.setModel(&model);
		LcdWidget* whole = lcdField(spinBox, 4);
		LcdWidget* fraction = lcdField(spinBox, 3);
		QVERIFY(whole != nullptr);
		QVERIFY(fraction != nullptr);

		for (const float value : {nan, inf, -inf, 1e10f, -1e10f, 2147483648.f})
		{
			model.setValue(value);
			QVERIFY2(whole->displayTextForTest() == noNumberText(),
				qPrintable(QStringLiteral("the whole field shows '%1' for %2 Hz, not the no-number text")
					.arg(whole->displayTextForTest()).arg(value)));
			QVERIFY2(fraction->displayTextForTest() == noNumberText(),
				qPrintable(QStringLiteral("the fraction field shows '%1' for %2 Hz, not the no-number text")
					.arg(fraction->displayTextForTest()).arg(value)));
		}

		model.setValue(7.25f);  // the field is not stuck on the no-number text
		QCOMPARE(whole->displayTextForTest(), QStringLiteral("7"));
		QCOMPARE(fraction->displayTextForTest(), QStringLiteral("250"));
	}

	//! The same rule at the field's own float entry point, which update() calls: a value it cannot
	//! show is drawn as the no-number text; the int entry point and ordinary floats are unchanged.
	void lcdFieldRefusesToCastAFloatItCannotShow()
	{
		LcdWidget field(3, nullptr);

		field.setValue(2.5f);
		QCOMPARE(field.displayTextForTest(), QStringLiteral("2"));
		field.setValue(-3.5f);
		QCOMPARE(field.displayTextForTest(), QStringLiteral("-3"));

		for (const float value : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
				-std::numeric_limits<float>::infinity(), 1e12f, -1e12f})
		{
			field.setValue(value);
			QVERIFY2(field.displayTextForTest() == noNumberText(),
				qPrintable(QStringLiteral("the field shows '%1' for %2, not the no-number text")
					.arg(field.displayTextForTest()).arg(value)));
		}

		field.setValue(42);  // the int entry point is untouched
		QCOMPARE(field.displayTextForTest(), QStringLiteral("42"));
		field.setValue(7.5f);
		QCOMPARE(field.displayTextForTest(), QStringLiteral("7"));
	}

	//! A control whose model is replaced - one holding NaN, then one holding a number - shows the
	//! new model's value: the no-number state is not sticky.
	void lcdFloatFollowsAModelThatChanges()
	{
		const float nan = std::numeric_limits<float>::quiet_NaN();
		FloatModel nonFinite(nan, -1e30f, 1e30f, 0.f, nullptr, QStringLiteral("Frequency"));
		FloatModel finite(3.75f, -1e30f, 1e30f, 0.f, nullptr, QStringLiteral("Frequency"));
		LcdFloatSpinBox spinBox(4, 3, QStringLiteral("Frequency"));
		spinBox.setModel(&nonFinite);
		LcdWidget* whole = lcdField(spinBox, 4);
		LcdWidget* fraction = lcdField(spinBox, 3);
		QVERIFY(whole != nullptr);
		QVERIFY(fraction != nullptr);
		QCOMPARE(whole->displayTextForTest(), noNumberText());
		QCOMPARE(fraction->displayTextForTest(), noNumberText());

		spinBox.setModel(&finite);
		QCOMPARE(whole->displayTextForTest(), QStringLiteral("3"));
		QCOMPARE(fraction->displayTextForTest(), QStringLiteral("750"));
		QCOMPARE(finite.value(), 3.75f);  // the field never writes the model back
	}

	//! The lower end of the int range IS representable: -2^31 is INT_MIN, so the field shows that
	//! number. The next float below it and 2^31 have no int at all and show the no-number text.
	void lcdFloatShowsTheLowestRepresentableInteger()
	{
		const float lowest = -2147483648.f;  // exactly INT_MIN
		const float belowLowest = std::nextafter(lowest, -std::numeric_limits<float>::infinity());
		QVERIFY(belowLowest < lowest);
		FloatModel model(lowest, -1e30f, 1e30f, 0.f, nullptr, QStringLiteral("Frequency"));
		LcdFloatSpinBox spinBox(4, 3, QStringLiteral("Frequency"));
		spinBox.setModel(&model);
		LcdWidget* whole = lcdField(spinBox, 4);
		LcdWidget* fraction = lcdField(spinBox, 3);
		QVERIFY(whole != nullptr);
		QVERIFY(fraction != nullptr);

		QCOMPARE(whole->displayTextForTest(), QStringLiteral("-2147483648"));
		QCOMPARE(fraction->displayTextForTest(), QStringLiteral("000"));

		model.setValue(belowLowest);
		QCOMPARE(whole->displayTextForTest(), noNumberText());
		QCOMPARE(fraction->displayTextForTest(), noNumberText());

		model.setValue(2147483648.f);  // 2^31 is NOT representable
		QCOMPARE(whole->displayTextForTest(), noNumberText());

		model.setValue(lowest);  // and the number comes back
		QCOMPARE(whole->displayTextForTest(), QStringLiteral("-2147483648"));

		LcdWidget field(3, nullptr);  // the field's own float entry point agrees
		field.setValue(lowest);
		QCOMPARE(field.displayTextForTest(), QStringLiteral("-2147483648"));
		field.setValue(belowLowest);
		QCOMPARE(field.displayTextForTest(), noNumberText());
	}

	void aComboBoxStepsLikeAList()
	{
		ComboBoxModel model(nullptr, QStringLiteral("Shape"));
		for (const char* item : {"Sine", "Square", "Saw"}) { model.addItem(QString::fromLatin1(item)); }
		KeyCatcher parent;
		ComboBox combo(&parent);
		combo.setModel(&model);
		QCOMPARE(combo.focusPolicy(), Qt::TabFocus);
		parent.show();

		QTest::keyClick(&combo, Qt::Key_Down);
		QCOMPARE(model.value(), 1);  // down the list: the next item, as the wheel turned towards you
		QTest::keyClick(&combo, Qt::Key_End);
		QCOMPARE(model.value(), 2);
		QTest::keyClick(&combo, Qt::Key_Up);
		QCOMPARE(model.value(), 1);
		QTest::keyClick(&combo, Qt::Key_Home);
		QCOMPARE(model.value(), 0);
		QTest::keyClick(&combo, Qt::Key_A);
		QCOMPARE(parent.keys, QList<int>{Qt::Key_A});
	}

	void aModelButtonIsReachedByTab()
	{
		LedCheckBox led(QStringLiteral("Loop"), nullptr);
		QCOMPARE(led.focusPolicy(), Qt::TabFocus);
	}

	void aKnobIsADialWithItsValue()
	{
		FloatModel cutoff(440.f, 20.f, 20000.f, 1.f, nullptr, QStringLiteral("Cutoff"));
		Knob knob(KnobType::Bright26);
		knob.setModel(&cutoff);
		knob.setHintText(QStringLiteral("Cutoff:"), QStringLiteral(" Hz"));
		QAccessibleInterface* face = QAccessible::queryAccessibleInterface(&knob);
		QVERIFY(face != nullptr);
		QCOMPARE(face->role(), QAccessible::Dial);
		QCOMPARE(face->text(QAccessible::Name), QStringLiteral("Cutoff"));
		QCOMPARE(face->text(QAccessible::Value), QStringLiteral("440 Hz"));  // as shown, without the caption
		QAccessibleValueInterface* value = face->valueInterface();
		QVERIFY(value != nullptr);
		QCOMPARE(value->currentValue().toFloat(), 440.f);
		QCOMPARE(value->minimumValue().toFloat(), 20.f);
		QCOMPARE(value->maximumValue().toFloat(), 20000.f);
		QCOMPARE(value->minimumStepSize().toFloat(), 1.f);
		value->setCurrentValue(1000.f);  // a screen reader's edit is the parameter's
		QCOMPARE(cutoff.value(), 1000.f);
		face->actionInterface()->doAction(QAccessibleActionInterface::increaseAction());
		QCOMPARE(cutoff.value(), 1001.f);
	}

	void theOtherControlsSayWhatTheyAre()
	{
		FloatModel level(1.f, 0.f, 2.f, 0.01f, nullptr, QStringLiteral("Volume"));
		QWidget strip;  // a control's constructed name is its title only inside a window, never a window's own
		Fader fader(&level, QStringLiteral("Channel volume"), &strip);
		QAccessibleInterface* face = QAccessible::queryAccessibleInterface(&fader);
		QCOMPARE(face->role(), QAccessible::Slider);
		QCOMPARE(face->text(QAccessible::Name), QStringLiteral("Channel volume"));  // its constructed name
		QCOMPARE(face->text(QAccessible::Value), QStringLiteral("0.00 dB"));
		QVERIFY(face->valueInterface() != nullptr);

		IntModel steps(5, 0, 100, nullptr, QStringLiteral("Steps"));
		LcdSpinBox lcd(3, nullptr);
		lcd.setModel(&steps);
		lcd.setDisplayOffset(1);
		face = QAccessible::queryAccessibleInterface(&lcd);
		QCOMPARE(face->role(), QAccessible::SpinBox);
		QCOMPARE(face->text(QAccessible::Name), QStringLiteral("Steps"));
		QCOMPARE(face->text(QAccessible::Value), QStringLiteral("6"));  // as shown, offset included

		ComboBoxModel shapes(nullptr, QStringLiteral("Shape"));
		shapes.addItem(QStringLiteral("Sine"));
		shapes.addItem(QStringLiteral("Saw"));
		ComboBox combo(nullptr);
		combo.setModel(&shapes);
		face = QAccessible::queryAccessibleInterface(&combo);
		QCOMPARE(face->role(), QAccessible::ComboBox);
		QCOMPARE(face->text(QAccessible::Value), QStringLiteral("Sine"));
		face->actionInterface()->doAction(QAccessibleActionInterface::increaseAction());
		QCOMPARE(face->text(QAccessible::Value), QStringLiteral("Saw"));

		LedCheckBox led(QStringLiteral("Loop"), nullptr, QStringLiteral("Loop playback"));
		face = QAccessible::queryAccessibleInterface(&led);
		QCOMPARE(face->role(), QAccessible::CheckBox);
		QCOMPARE(face->text(QAccessible::Name), QStringLiteral("Loop playback"));
		QVERIFY(face->state().checkable);
		QVERIFY(!face->state().checked);
		face->actionInterface()->doAction(QAccessibleActionInterface::toggleAction());
		QVERIFY(led.model()->value());
		QVERIFY(face->state().checked);
	}

	//! new-p14-388: an LCD spin box's accessible value is the number it shows, display offset included, on
	//! read and on write; a box with no offset keeps reporting the model's own numbers.
	void lcdSpinBoxValueInterfaceMatchesTheDisplayedNumber()
	{
		IntModel steps(60, 0, 99, nullptr, QStringLiteral("Steps"));
		LcdSpinBox lcd(3, nullptr);
		lcd.setModel(&steps);
		lcd.setDisplayOffset(1);
		QAccessibleInterface* face = QAccessible::queryAccessibleInterface(&lcd);
		QVERIFY(face != nullptr);
		QCOMPARE(face->text(QAccessible::Value), QStringLiteral("61"));  // as shown, offset included
		QAccessibleValueInterface* value = face->valueInterface();
		QVERIFY(value != nullptr);
		QCOMPARE(value->currentValue().toFloat(), 61.f);
		QCOMPARE(value->minimumValue().toFloat(), 1.f);
		QCOMPARE(value->maximumValue().toFloat(), 100.f);
		QCOMPARE(value->minimumStepSize().toFloat(), 1.f);
		value->setCurrentValue(61.f);  // setting the shown 61 leaves the model at its 60
		QCOMPARE(steps.value(), 60);
		value->setCurrentValue(62.f);  // the shown 62 is the model's 61
		QCOMPARE(steps.value(), 61);
		QCOMPARE(face->text(QAccessible::Value), QStringLiteral("62"));
		value->setCurrentValue(QVariant(QStringLiteral("not numeric")));
		QCOMPARE(steps.value(), 61);
		value->setCurrentValue(200.f);  // clamps through the model, as before
		QCOMPARE(steps.value(), 99);
		QCOMPARE(value->currentValue().toFloat(), 100.f);

		IntModel plain(5, 0, 100, nullptr, QStringLiteral("Plain"));
		LcdSpinBox plainLcd(3, nullptr);
		plainLcd.setModel(&plain);
		QAccessibleValueInterface* plainValue = QAccessible::queryAccessibleInterface(&plainLcd)->valueInterface();
		QVERIFY(plainValue != nullptr);
		QCOMPARE(plainValue->currentValue().toFloat(), 5.f);
		QCOMPARE(plainValue->minimumValue().toFloat(), 0.f);
		QCOMPARE(plainValue->maximumValue().toFloat(), 100.f);
		plainValue->setCurrentValue(7.f);
		QCOMPARE(plain.value(), 7);

		// The review picture for this fix (round 2): the offset LCD as the user sees it, with the
		// numbers the accessible value interface actually reported and set, painted on the same
		// board from those same calls - not typed in. Model 60, offset 1: shows/reported 61,
		// min/range 1..100, set 61 -> model stays 60, set 62 -> shows/model 62/61.
		QVERIFY(resetLcdModel());
		QCOMPARE(m_lcd->displayTextForTest(), QStringLiteral("62"));  // the field paints the shown 62
		const QString path = capturePath(QStringLiteral("lcd-accessible-offset.png"));
		QVERIFY2(m_lcdBoard != nullptr && m_lcdBoard->grab().save(path, "PNG") && QFileInfo(path).size() > 0,
			qPrintable(path));
		qInfo().noquote() << "captured the offset LCD with its accessible values ->" << path;
	}

	//! Round 2's proof gate: when ZENE_GUI_PROOF_DIR names a folder, the same board and numbers as
	//! lcdSpinBoxValueInterfaceMatchesTheDisplayedNumber are written there for the review record;
	//! otherwise this slot does nothing and the assertions above still run in every build.
	void lcdSpinBoxAccessibleProofPicture()
	{
		if (qEnvironmentVariableIsEmpty("ZENE_GUI_PROOF_DIR")) { return; }
		QVERIFY(resetLcdModel());
		QCOMPARE(m_lcd->displayTextForTest(), QStringLiteral("62"));  // the field paints the shown 62
		const QString dir = qEnvironmentVariable("ZENE_GUI_PROOF_DIR");
		QVERIFY(QDir().mkpath(dir));
		const QString path = dir + QStringLiteral("/lcd-accessible-offset.png");
		QVERIFY2(m_lcdBoard != nullptr && m_lcdBoard->grab().save(path, "PNG") && QFileInfo(path).size() > 0,
			qPrintable(path));
		qInfo().noquote() << "captured the offset LCD accessible proof ->" << path;
	}

	//! The focus ring follows the keyboard onto a custom control that draws none itself (CSS's :focus-visible):
	//! Tab shows it over the control, a click does not, and a screen reader never sees it as a child.
	void keyboardFocusShowsTheRing()
	{
		FloatModel model(0.f, 0.f, 1.f, 0.01f, nullptr, QStringLiteral("Drive"));
		QWidget window;
		auto* knob = new Knob(KnobType::Bright26, &window);
		knob->setModel(&model);
		auto* field = new QLineEdit(&window);
		field->move(0, 60);
		window.show();
		window.activateWindow();
		if (!QTest::qWaitForWindowActive(&window)) { QSKIP("this platform does not activate windows"); }

		field->setFocus(Qt::OtherFocusReason);  // activation may have focused the knob already; Tab moves focus from elsewhere
		knob->setFocus(Qt::TabFocusReason);
		const auto ringOn = [knob] { return knob->findChild<QWidget*>(QStringLiteral("zeneFocusRing"), Qt::FindDirectChildrenOnly); };
		QWidget* ring = ringOn();
		QVERIFY(ring != nullptr && ring->isVisible());
		QCOMPARE(ring->geometry(), knob->rect());
		QCOMPARE(QAccessible::queryAccessibleInterface(knob)->childCount(), 0);
		field->setFocus(Qt::TabFocusReason);
		QVERIFY(ringOn() == nullptr);  // a stock field rings itself (the stylesheet)
		knob->setFocus(Qt::MouseFocusReason);
		QVERIFY(ringOn() == nullptr);  // a click shows no ring outside accessible mode
	}

	//! 0.5.0 theme 23: every shared control says how it works in its What's This (after a panel's own text, never instead
	//! of it) and asks for hover repaints; the kinds are told apart.
	void everySharedControlSaysHowItWorks()
	{
		cues::install();  // runs by itself at startup; again does nothing
		FloatModel level(0.5f, 0.f, 1.f, 0.01f, nullptr, QStringLiteral("Level"));
		IntModel number(4, 0, 99, nullptr, QStringLiteral("Steps"));
		ComboBoxModel choice(nullptr, QStringLiteral("Wave"));
		choice.addItem(QStringLiteral("Sine"));
		QWidget window;
		auto* knob = new Knob(KnobType::Bright26, &window);
		knob->setModel(&level);
		knob->setWhatsThis(QStringLiteral("The cutoff frequency."));
		auto* fader = new Fader(&level, QStringLiteral("Volume"), &window);
		auto* lcd = new LcdSpinBox(2, &window);
		lcd->setModel(&number);
		auto* combo = new ComboBox(&window);
		combo->setModel(&choice);
		auto* led = new LedCheckBox(QStringLiteral("Loop"), &window);
		window.show();  // the first show polishes them: the cues are added then

		const QList<std::pair<QWidget*, cues::Kind>> expected{{knob, cues::Kind::Knob}, {fader, cues::Kind::Fader},
			{lcd, cues::Kind::Number}, {combo, cues::Kind::Choice}, {led, cues::Kind::Toggle}};
		for (const auto& [widget, kind] : expected)
		{
			QCOMPARE(cues::kindOf(widget), kind);
			QVERIFY2(widget->whatsThis().contains(cues::interactionHelp(kind)), qPrintable(widget->metaObject()->className()));
			QVERIFY(widget->whatsThis().contains(QStringLiteral("Right-click")));
			QVERIFY(widget->testAttribute(Qt::WA_Hover));
		}
		QVERIFY(knob->whatsThis().startsWith(QStringLiteral("The cutoff frequency.")));
		QCOMPARE(cues::kindOf(&window), cues::Kind::None);
		QVERIFY(cues::interactionHelp(cues::Kind::Knob).contains(QStringLiteral("wheel")));
	}

	//! A control with a tooltip shows the one-line reminder under it; one without shows none.
	void aTooltipCarriesTheReminder()
	{
		cues::install();
		FloatModel level(1.f, 0.f, 2.f, 0.01f, nullptr, QStringLiteral("Volume"));
		QWidget window;
		auto* fader = new Fader(&level, QStringLiteral("Volume"), &window);
		fader->setToolTip(QStringLiteral("-6.0 dB"));
		window.show();
		QHelpEvent help(QEvent::ToolTip, QPoint(2, 2), fader->mapToGlobal(QPoint(2, 2)));
		QApplication::sendEvent(fader, &help);
		QVERIFY2(QToolTip::text().contains(cues::interactionHint(cues::Kind::Fader)), qPrintable(QToolTip::text()));
		QVERIFY(QToolTip::text().startsWith(QStringLiteral("-6.0 dB")));
		QToolTip::hideText();
	}

	//! The hover state is drawn only for an enabled control under the pointer; outside accessible mode a control keeps the
	//! size it was given (the one global zoom does every other sizing).
	void hoverIsForEnabledControlsAndSizesStay()
	{
		FloatModel level(0.5f, 0.f, 1.f, 0.01f, nullptr, QStringLiteral("Level"));
		QWidget window;
		auto* row = new QHBoxLayout(&window);
		auto* knob = new Knob(KnobType::Small17, &window);
		knob->setModel(&level);
		row->addWidget(knob);
		const QSize before = knob->size();
		window.show();
		QCOMPARE(knob->size(), before);
		knob->setAttribute(Qt::WA_UnderMouse, true);
		QVERIFY(cues::hovered(knob));
		knob->setEnabled(false);
		QVERIFY(!cues::hovered(knob));
		QVERIFY(!cues::hovered(nullptr));
	}

	//! A knob's own fixed-size reset must keep the larger hit target applied at polish time.
	void accessibleTargetSurvivesKnobSizingReset()
	{
		if (!qEnvironmentVariableIsSet("ZENE_TEST_ACCESSIBLE"))
		{
			// Accessible mode is fixed for the whole process at startup, and every other slot here assumes the
			// normal mode, so the whole-executable run cannot set it. Run this slot for real in a fresh process
			// that has it (the KnobAccessibleTargetSizingTest registration does the same directly).
			QProcess child;
			QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
			environment.insert(QStringLiteral("ZENE_TEST_ACCESSIBLE"), QStringLiteral("1"));
			child.setProcessEnvironment(environment);
			child.setProcessChannelMode(QProcess::MergedChannels);
			child.start(QCoreApplication::applicationFilePath(), {QStringLiteral("accessibleTargetSurvivesKnobSizingReset")});
			QVERIFY2(child.waitForStarted(), qPrintable(child.errorString()));
			QVERIFY2(child.waitForFinished(120000), "the accessible-mode child did not finish");
			QVERIFY2(child.exitStatus() == QProcess::NormalExit && child.exitCode() == 0,
				qPrintable(QString::fromLocal8Bit(child.readAll())));
			return;
		}
		QVERIFY(qEnvironmentVariableIsSet("ZENE_TEST_ACCESSIBLE"));
		QVERIFY(tokens::accessibleMode());
		const int target = tokens::targetSize();
		QVERIFY(target > 26);

		QWidget window;
		auto* layout = new QVBoxLayout{&window};
		auto* knob = new ResizableKnob(KnobType::Small17, &window);
		layout->addWidget(knob);
		window.show();
		QTRY_VERIFY(knob->minimumWidth() >= target);
		QTRY_VERIFY(knob->minimumHeight() >= target);

		knob->setFixedFontSizeLabelRendering();  // updateFixedSize() resets both fixed dimensions
		QVERIFY2(knob->minimumWidth() >= target, qPrintable(QStringLiteral("width reset to %1, target is %2")
			.arg(knob->minimumWidth()).arg(target)));
		QVERIFY2(knob->minimumHeight() >= target, qPrintable(QStringLiteral("height reset to %1, target is %2")
			.arg(knob->minimumHeight()).arg(target)));

		knob->setknobNum(KnobType::Bright26);  // the pixmap update previously bypassed the accessible target
		QVERIFY2(knob->minimumWidth() >= target, qPrintable(QStringLiteral("type change shrank width to %1, target is %2")
			.arg(knob->minimumWidth()).arg(target)));
		QVERIFY2(knob->minimumHeight() >= target, qPrintable(QStringLiteral("type change shrank height to %1, target is %2")
			.arg(knob->minimumHeight()).arg(target)));

		knob->setEnabled(false);  // EnabledChange uses the same direct pixmap sizing path.
		QVERIFY2(knob->minimumWidth() >= target, qPrintable(QStringLiteral("disable shrank width to %1, target is %2")
			.arg(knob->minimumWidth()).arg(target)));
		QVERIFY2(knob->minimumHeight() >= target, qPrintable(QStringLiteral("disable shrank height to %1, target is %2")
			.arg(knob->minimumHeight()).arg(target)));
	}

	//! Target sizing searches the parent's layout; a null item the layout reports below its count must be stepped over.
	void accessibleTargetSkipsNullLayoutItems()
	{
		if (!qEnvironmentVariableIsSet("ZENE_TEST_ACCESSIBLE"))
		{
			// Accessible mode is fixed at startup, so run this slot in a fresh process that has it (see the slot above).
			QProcess child;
			QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
			environment.insert(QStringLiteral("ZENE_TEST_ACCESSIBLE"), QStringLiteral("1"));
			child.setProcessEnvironment(environment);
			child.setProcessChannelMode(QProcess::MergedChannels);
			child.start(QCoreApplication::applicationFilePath(), {QStringLiteral("accessibleTargetSkipsNullLayoutItems")});
			QVERIFY2(child.waitForStarted(), qPrintable(child.errorString()));
			QVERIFY2(child.waitForFinished(120000), "the accessible-mode child did not finish");
			QVERIFY2(child.exitStatus() == QProcess::NormalExit && child.exitCode() == 0,
				qPrintable(QString::fromLocal8Bit(child.readAll())));
			return;
		}
		QVERIFY(tokens::accessibleMode());
		const int target = tokens::targetSize();

		QWidget parent;
		auto* layout = new GapLayout(&parent);
		layout->addItem(nullptr);  // index 0 reports no item; the knob sits at index 1
		auto* knob = new Knob(KnobType::Small17, &parent);
		layout->addWidget(knob);
		knob->ensurePolished();  // the Polish event runs the cue's target sizing, which searches the parent's layout
		QVERIFY2(knob->minimumWidth() >= target, qPrintable(QStringLiteral("width %1, target is %2")
			.arg(knob->minimumWidth()).arg(target)));
		QVERIFY2(knob->minimumHeight() >= target, qPrintable(QStringLiteral("height %1, target is %2")
			.arg(knob->minimumHeight()).arg(target)));
	}

	//! Ordinary identity/reset cases: set a live source, replace it, set null, call hide().
	void simpleTextFloatSourceIdentityResetCases()
	{
		SimpleTextFloat textFloat;
		QVERIFY(textFloat.source() == nullptr);

		QObject first;
		QObject second;
		textFloat.setSource(&first);
		QCOMPARE(textFloat.source(), &first);
		textFloat.setSource(&second);
		QCOMPARE(textFloat.source(), &second);
		textFloat.setSource(nullptr);
		QVERIFY(textFloat.source() == nullptr);

		textFloat.setSource(&first);
		QCOMPARE(textFloat.source(), &first);
		textFloat.hide();
		QVERIFY(textFloat.source() == nullptr);
	}

	//! Destroying the active QObject while SimpleTextFloat remains alive must clear source().
	void simpleTextFloatSourceClearsWhenSourceDestroyed()
	{
		SimpleTextFloat textFloat;
		auto* source = new QObject(&textFloat);
		textFloat.setSource(source);
		QCOMPARE(textFloat.source(), source);

		delete source;
		QVERIFY2(textFloat.source() == nullptr, "source() must be null after the source object is destroyed");
	}

	//! Destroying a parent-owned source, then setting a replacement, must not clear the replacement.
	void simpleTextFloatDestroyedSourceDoesNotClearReplacement()
	{
		SimpleTextFloat textFloat;
		QObject parent;
		auto* stale = new QObject(&parent);
		QObject replacement;
		textFloat.setSource(stale);
		QCOMPARE(textFloat.source(), stale);

		delete stale;  // parent still alive; stale destroyed
		QVERIFY(textFloat.source() == nullptr);

		textFloat.setSource(&replacement);
		QCOMPARE(textFloat.source(), &replacement);
	}

	//! A fader's value readout must sit above the window the fader is in: the float is one shared widget parented
	//! to the main window, so a fader in a popped-out Mixer window must retarget it or the readout hides behind it.
	void simpleTextFloatShowsAboveTheWindowOfItsSource()
	{
		QWidget mainWindow;
		mainWindow.show();
		QWidget popOut;  // a separate top-level window, as a popped-out Mixer is
		popOut.show();
		QVERIFY(mainWindow.windowHandle() != nullptr);
		QVERIFY(popOut.windowHandle() != nullptr);

		SimpleTextFloat textFloat;
		textFloat.setParent(&mainWindow, Qt::ToolTip);
		auto* sourceInPopOut = new QWidget(&popOut);
		textFloat.setSource(sourceInPopOut);
		textFloat.show();
		QVERIFY(textFloat.windowHandle() != nullptr);
		QCOMPARE(textFloat.windowHandle()->transientParent(), popOut.windowHandle());

		// Moving to a source in the other window follows it back.
		auto* sourceInMain = new QWidget(&mainWindow);
		textFloat.hide();
		textFloat.setSource(sourceInMain);
		textFloat.show();
		QCOMPARE(textFloat.windowHandle()->transientParent(), mainWindow.windowHandle());
	}

	//! Dragging a real fader in a popped-out window reads its value out, changing with the drag, in the float that
	//! stacks above that window.
	void aFaderDragReadsOutAboveItsOwnWindow()
	{
		FloatModel level(0.5f, 0.f, 1.f, 0.001f, nullptr, QStringLiteral("Level"));
		QWidget popOut;
		popOut.resize(260, 260);
		auto* fader = new Fader(&level, QStringLiteral("Volume"), &popOut);
		fader->move(40, 20);
		popOut.show();

		QTest::mousePress(fader, Qt::LeftButton, Qt::NoModifier, QPoint(10, 90));
		SimpleTextFloat* readout = visibleTextFloat();
		QVERIFY(readout != nullptr);
		QCOMPARE(readout->windowHandle()->transientParent(), popOut.windowHandle());
		const QString atFirst = readoutText(readout);

		QTest::mouseMove(fader, QPoint(10, 30));
		QVERIFY(readoutText(readout) != atFirst);

		QTest::mouseRelease(fader, Qt::LeftButton, Qt::NoModifier, QPoint(10, 30));
		QVERIFY(!readout->isVisible());
	}

	//! The QPixmap overload's knob is the handle: its height decides where a press grabs the knob instead of setting
	//! the level. A 100 px knob grabs at a y that the default 30 px knob and a short 8 px one leave below them, so a
	//! constructor that never takes the pixmap's size (m_knobSize kept at the default) grabs nowhere (new-p23-92).
	void aCustomKnobPixmapSizesTheFadersHandle()
	{
		const QPoint press(10, 95);  // near the bottom of the 116 px fader, inside a 100 px knob
		QPixmap tallKnob(12, 100);
		tallKnob.fill(Qt::white);
		QPixmap shortKnob(12, 8);
		shortKnob.fill(Qt::white);

		FloatModel tallLevel(1.f, 0.f, 1.f, 0.001f, nullptr, QStringLiteral("Tall"));
		FloatModel shortLevel(1.f, 0.f, 1.f, 0.001f, nullptr, QStringLiteral("Short"));
		FloatModel plainLevel(1.f, 0.f, 1.f, 0.001f, nullptr, QStringLiteral("Plain"));
		QWidget window;
		auto* tall = new Fader(&tallLevel, QStringLiteral("Tall"), &window, tallKnob);
		auto* shortFader = new Fader(&shortLevel, QStringLiteral("Short"), &window, shortKnob);
		auto* plain = new Fader(&plainLevel, QStringLiteral("Plain"), &window);
		int x = 0;
		for (Fader* fader : {tall, shortFader, plain})
		{
			fader->setGeometry(x, 0, 23, 116);
			x += 30;
		}
		window.resize(x, 116);
		window.show();
		QApplication::processEvents();

		QTest::mousePress(tall, Qt::LeftButton, Qt::NoModifier, press);
		QTest::mouseRelease(tall, Qt::LeftButton, Qt::NoModifier, press);
		QCOMPARE(tallLevel.value(), 1.f);  // on the knob: the press grabs it and only a drag moves the value

		for (Fader* fader : {shortFader, plain})
		{
			QTest::mousePress(fader, Qt::LeftButton, Qt::NoModifier, press);
			QTest::mouseRelease(fader, Qt::LeftButton, Qt::NoModifier, press);
		}
		QVERIFY2(shortLevel.value() < 1.f, "a press below the short knob sets the level");
		QVERIFY2(plainLevel.value() < 1.f, "the default knob still leaves this press below it");

		// The evidence picture for proof.json, enlarged 4x and taken only when the harness asks for it.
		if (const QByteArray shot = qgetenv("ZENE_TEST_FADER_SHOT"); !shot.isEmpty())
		{
			window.grab().scaled(window.width() * 4, window.height() * 4).save(QString::fromLocal8Bit(shot));
		}
	}

private:
	//! Where this suite writes its capture PNG: $QWEN_CAPTURE_DIR, the run's log folder as the other GUI
	//! tests use, or a throwaway directory when it is unset.
	QString capturePath(const QString& name)
	{
		QString dir = qEnvironmentVariable("QWEN_CAPTURE_DIR");
		if (dir.isEmpty()) { dir = m_captureDir.path(); }
		if (dir.isEmpty() || !QDir().mkpath(dir)) { return QString(); }
		return dir + QLatin1Char('/') + name;
	}

	static SimpleTextFloat* visibleTextFloat()
	{
		for (QWidget* widget : QApplication::topLevelWidgets())
		{
			auto* candidate = qobject_cast<SimpleTextFloat*>(widget);
			if (candidate != nullptr && candidate->isVisible()) { return candidate; }
		}
		return nullptr;
	}

	static QString readoutText(SimpleTextFloat* readout) { return readout->findChild<QLabel*>()->text(); }

	//! The round-2 proof strip: model 60 (range 0-99, offset 1) on a real LcdSpinBox in its own
	//! window, driven through QAccessibleValueInterface - read current/min/max, set 61 (model stays
	//! 60), set 62 (model 61) - with each result painted on m_lcdBoard. Built once per process by the
	//! first slot that needs it, then reset to model 60 for the next capture.
	bool resetLcdModel()
	{
		if (m_lcdSteps != nullptr)
		{
			m_lcdSteps->setValue(60);
			refreshLcdBoard();
			QCoreApplication::processEvents();
			return m_lcdBoard != nullptr;
		}
		m_lcdWindow = new QWidget;
		m_lcdBoard = new LcdAccessibleBoard(m_lcdWindow);
		m_lcdSteps = new IntModel(60, 0, 99, nullptr, QStringLiteral("Steps"));
		m_lcd = new LcdSpinBox(3, m_lcdBoard);
		m_lcd->setModel(m_lcdSteps);
		m_lcd->setDisplayOffset(1);
		m_lcd->move(8, 8);
		m_lcd->resize(90, 32);
		m_lcdBoard->resize(720, 210);
		m_lcdWindow->setWindowTitle(QStringLiteral("LCD accessible offset (new-p14-388)"));
		m_lcdWindow->resize(720, 210);
		m_lcdWindow->show();
		refreshLcdBoard();
		QCoreApplication::processEvents();
		return true;
	}

	//! Repaint m_lcdBoard with the numbers the accessible interface reports right now for m_lcd:
	//! current/min/max as read, then the two writes (set shown 61, set shown 62) and their results.
	void refreshLcdBoard()
	{
		QAccessibleInterface* face = QAccessible::queryAccessibleInterface(m_lcd);
		QAccessibleValueInterface* value = face != nullptr ? face->valueInterface() : nullptr;
		if (value == nullptr) { return; }
		const int modelBefore = m_lcdSteps->value();
		const int shownBefore = static_cast<int>(value->currentValue().toFloat());
		const int minimum = static_cast<int>(value->minimumValue().toFloat());
		const int maximum = static_cast<int>(value->maximumValue().toFloat());
		value->setCurrentValue(61.f);
		const int modelAfter61 = m_lcdSteps->value();
		value->setCurrentValue(62.f);
		const int modelAfter62 = m_lcdSteps->value();
		m_lcdBoard->lines = {
			QStringLiteral("LCD shows (model %1 + offset 1): %2    text(Value)=%3")
				.arg(modelBefore).arg(shownBefore).arg(face->text(QAccessible::Value)),
			QStringLiteral("accessible currentValue=%1  minimumValue=%2  maximumValue=%3  step=1")
				.arg(shownBefore).arg(minimum).arg(maximum),
			QStringLiteral("setCurrentValue(61) -> model=%1   setCurrentValue(62) -> model=%2 (shows %3)")
				.arg(modelAfter61).arg(modelAfter62).arg(face->text(QAccessible::Value)),
		};
		m_lcdBoard->painted = m_lcd->displayTextForTest();
		m_lcdBoard->shown = QStringLiteral("invariant: accessible value == shown number (61 shown, 61 reported; write 62 -> model 61, shows 62)");
		m_lcdBoard->update();
	}

	QTemporaryDir m_captureDir;
	QWidget* m_lcdWindow = nullptr;
	LcdAccessibleBoard* m_lcdBoard = nullptr;
	LcdSpinBox* m_lcd = nullptr;
	IntModel* m_lcdSteps = nullptr;
};

QTEST_MAIN(KnobKeyboardTest)
#include "KnobKeyboardTest.moc"
