/*
 * AutomationEditorEditingTest.cpp - the automation editor edited from the keyboard and from its item list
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

/*! ED-194: the automation editor's arrow keys only scrolled, and the editable item list had no automation surface.
 *  Against the REAL application and a real instrument's parameter: Ctrl+Left/Right pick a point, Left/Right move it a
 *  grid step and Up/Down change its value - each key one automation.move_point, so one undo step; a move onto another
 *  point is refused and leaves it; Escape gives the arrows back to scrolling. A control the command surface cannot
 *  name (the track's volume) moves the same way, one journal step. window.item_list's "automation" surface lists the
 *  open clip's points and its cell edits move them. ED-180: a sample clip's fades are drawn behind the automation. */

#include <QtTest>

#include <QApplication>
#include <QDir>
#include <QDomDocument>
#include <QDomElement>
#include <QTemporaryDir>

#include <cmath>
#include <limits>

#include "../core/ReversibilityTestSupport.h"
#include "AudioEngine.h"
#include "AutomationClip.h"
#include "AutomationEditor.h"
#include "AutomationTrack.h"
#include "ClipEdits.h"
#include "ControlAutomationSupport.h"
#include "ControlDeviceSupport.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "InstrumentTrack.h"
#include "ItemList.h"
#include "MainWindow.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult invoke(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

QList<int> ticksOf(const AutomationClip* clip)
{
	QList<int> ticks;
	for (auto it = clip->getTimeMap().constBegin(); it != clip->getTimeMap().constEnd(); ++it) { ticks.append(it.key()); }
	return ticks;
}

} // namespace

class AutomationEditorEditingTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		ControlRegistry::setReady(true);
		getGUI()->mainWindow()->show();
		m_track = revtest::addInstrumentTrack();
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void arrowKeysMoveAPointThroughTheCommand()
	{
#ifdef Q_OS_WIN
		if (m_track.isEmpty()) { QSKIP("plugin modules cannot load in a Windows test host (ControlAutomationModesTest)"); }
#endif
		QVERIFY2(!m_track.isEmpty(), "no instrument to drive (LMMS_TEST_PLUGIN_DIR)");
		AutomatableModel* model = nullptr;
		QString parameter;
		QVERIFY(firstParameter(&model, &parameter));
		const float low = model->minValue<float>();
		const float high = model->maxValue<float>();
		const QJsonObject which{{QStringLiteral("track"), m_track}, {QStringLiteral("parameter"), parameter}};
		for (const auto& [tick, value] : {std::pair{0, low}, std::pair{96, high}})
		{
			QJsonObject add = which;
			add.insert(QStringLiteral("ticks"), tick);
			add.insert(QStringLiteral("value"), static_cast<double>(value));
			QVERIFY(invoke(QStringLiteral("automation.add_point"), add).ok);
		}
		AutomationClip* clip = control::existingAutomationClip(model);
		QVERIFY(clip != nullptr);
		AutomationEditor* editor = open(clip);
		const int q = AutomationClip::quantization();
		QVERIFY(q > 1 && q < 96);

		QTest::keyClick(editor, Qt::Key_Right, Qt::ControlModifier);  // the first point
		QTest::keyClick(editor, Qt::Key_Right);  // a grid step later
		QCOMPARE(ticksOf(clip), (QList<int>{q, 96}));
		QVERIFY2(!revtest::stateOf(QStringLiteral("automation.move_point")).isEmpty(), "the key did not run automation.move_point");
		QVERIFY(invoke(QStringLiteral("control.undo")).ok);  // one key, one step
		QCOMPARE(ticksOf(clip), (QList<int>{0, 96}));

		// The undo took the chosen point (at q) away: Ctrl+Right, from no point, chooses the first again.
		QTest::keyClick(editor, Qt::Key_Right, Qt::ControlModifier);
		QTest::keyClick(editor, Qt::Key_Up);
		const float raised = clip->getTimeMap().value(TimePos(0)).getInValue();
		QVERIFY2(raised > low, "Up did not raise the point's value");
		QTest::keyClick(editor, Qt::Key_Down);
		QVERIFY(std::abs(clip->getTimeMap().value(TimePos(0)).getInValue() - low) < (high - low) * 1e-4f);

		// The next point; a coarse move onto the first is refused and leaves both where they were.
		QTest::keyClick(editor, Qt::Key_Right, Qt::ControlModifier);
		QTest::keyClick(editor, Qt::Key_Left, Qt::ShiftModifier);
		QTest::keyClick(editor, Qt::Key_Left, Qt::ShiftModifier);
		QCOMPARE(ticksOf(clip), (QList<int>{0, 96}));
		QTest::keyClick(editor, Qt::Key_Left);
		QCOMPARE(ticksOf(clip), (QList<int>{0, 96 - q}));
		QVERIFY(invoke(QStringLiteral("control.undo")).ok);

		// Escape: the arrows scroll again and move nothing.
		QTest::keyClick(editor, Qt::Key_Escape);
		QTest::keyClick(editor, Qt::Key_Right);
		QCOMPARE(ticksOf(clip), (QList<int>{0, 96}));
	}

	void aControlTheSurfaceCannotNameMovesToo()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		auto* automation = dynamic_cast<AutomationTrack*>(Track::create(Track::Type::Automation, Engine::getSong()));
		QVERIFY(track != nullptr && automation != nullptr);
		auto* clip = dynamic_cast<AutomationClip*>(automation->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		clip->addObject(track->volumeModel(), false);  // seeds one point at 0
		clip->putValue(TimePos(48), 40.f, false);
		control::ParameterAddress address;
		QVERIFY(!control::addressableParameterForModel(track->volumeModel(), &address));
		AutomationEditor* editor = open(clip);
		const int q = AutomationClip::quantization();
		QTest::keyClick(editor, Qt::Key_Left, Qt::ControlModifier);  // from none, Ctrl+Left picks the last point
		QTest::keyClick(editor, Qt::Key_Right);
		QCOMPARE(ticksOf(clip), (QList<int>{0, 48 + q}));
		QVERIFY(invoke(QStringLiteral("control.undo")).ok);
		QCOMPARE(ticksOf(clip), (QList<int>{0, 48}));
		QTest::keyClick(editor, Qt::Key_Escape);
	}

	//! new-p9-578: an arrow key adds a grid step to the chosen point's tick. In int that overflows at
	//! the last tick (undefined behaviour) and the point at the end of a long project landed on tick 0,
	//! at its start. The step is clamped to the tick range instead: at the last tick a right move edits
	//! nothing, exactly as a left move at tick 0 already edited nothing, and a step back still works.
	void aPointAtTheLastTickDoesNotWrapWhenMovedRight()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		auto* automation = dynamic_cast<AutomationTrack*>(Track::create(Track::Type::Automation, Engine::getSong()));
		QVERIFY(track != nullptr && automation != nullptr);
		auto* clip = dynamic_cast<AutomationClip*>(automation->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		clip->addObject(track->volumeModel(), false);  // seeds one point at 0
		const int marker = 96;  // a second point, so the wrapped destination tick 0 is free
		const int last = std::numeric_limits<int>::max();  // the last tick the tick type holds
		clip->putValue(TimePos(marker), 20.f, false);
		clip->removeNode(TimePos(0));
		clip->putValue(TimePos(last), 40.f, false);
		QCOMPARE(ticksOf(clip), (QList<int>{marker, last}));
		const float lastValue = clip->getTimeMap().value(TimePos(last)).getInValue();
		auto* editor = getGUI()->automationEditor()->m_editor;
		AutomationClip* opened = editor->editedClip();  // the tests after this one drive the clip they had
		editor = open(clip);
		const int step = AutomationClip::quantization();
		QVERIFY2(step > 0, "no grid step to add, so the key could not overflow");
		QTest::keyClick(editor, Qt::Key_Left, Qt::ControlModifier);  // from none: Ctrl+Left picks the last
		QCOMPARE(editor->keyPoint(), last);
		QTest::keyClick(editor, Qt::Key_Right);  // a step right: there is no tick after the last
		QCOMPARE(ticksOf(clip), (QList<int>{marker, last}));
		QCOMPARE(clip->getTimeMap().value(TimePos(last)).getInValue(), lastValue);
		QTest::keyClick(editor, Qt::Key_Right, Qt::ShiftModifier);  // four steps: the same
		QCOMPARE(ticksOf(clip), (QList<int>{marker, last}));
		// The clamp stops only the step past the last tick: a step back still moves the point, one undo step.
		QTest::keyClick(editor, Qt::Key_Left);
		QCOMPARE(ticksOf(clip), (QList<int>{marker, last - step}));
		QVERIFY(invoke(QStringLiteral("control.undo")).ok);
		QCOMPARE(ticksOf(clip), (QList<int>{marker, last}));
		QTest::keyClick(editor, Qt::Key_Escape);
		editor->setCurrentClip(opened);
	}

	void theItemListEditsTheAutomationPoints()
	{
		AutomationEditor* editor = getGUI()->automationEditor()->m_editor;
		QVERIFY(editor->validClip());
		const ControlResult opened = invoke(QStringLiteral("window.item_list"), {{QStringLiteral("surface"), QStringLiteral("automation")}});
		QVERIFY2(opened.ok, qPrintable(opened.errorMessage));
		QCOMPARE(opened.result.value(QStringLiteral("count")).toInt(), 2);
		ItemListPanel* panel = ItemListPanel::find(editor, QStringLiteral("automation"));
		QVERIFY(panel != nullptr);
		ItemListSource* source = panel->source();
		const AutomationClip* clip = editor->currentClip();
		// The second point (48, in song ticks from the clip's start at 0) to 72, then to the top of its range.
		QVERIFY2(source->setValue(1, 0, 72), qPrintable(source->lastError()));
		QCOMPARE(ticksOf(clip), (QList<int>{0, 72}));
		QVERIFY2(source->setValue(1, 1, 100), qPrintable(source->lastError()));
		QCOMPARE(clip->getTimeMap().value(TimePos(72)).getInValue(), clip->firstObject()->maxValue<float>());
		QVERIFY(!source->setValue(1, 0, 0));  // onto the first point: refused
		QVERIFY(!source->lastError().isEmpty());
		QCOMPARE(ticksOf(clip), (QList<int>{0, 72}));
		QVERIFY(invoke(QStringLiteral("window.item_list"), {{QStringLiteral("surface"), QStringLiteral("automation")},
			{QStringLiteral("visible"), false}}).ok);
	}

	//! new-p23-125: keyPoint() and the time map are both clip-local, so on a clip starting at
	//! song tick 384 the point at local tick 48 shows as row 1 in the item list and picking
	//! row 0 chooses local tick 0 - the song-tick display column (origin + local) changes
	//! neither direction. Regression guard: converting keyPoint by the clip origin would
	//! break both directions on a clip that does not start at 0.
	void itemListSelectionFollowsTheKeyPointOnAClipThatStartsLater()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		auto* automation = dynamic_cast<AutomationTrack*>(Track::create(Track::Type::Automation, Engine::getSong()));
		QVERIFY(automation != nullptr);
		auto* clip = dynamic_cast<AutomationClip*>(automation->createClip(TimePos(384)));
		QVERIFY(clip != nullptr);
		clip->addObject(track->volumeModel(), false);  // seeds one point at local 0
		clip->putValue(TimePos(48), 40.f, false, true);  // local 48; song tick 432
		QCOMPARE(ticksOf(clip), (QList<int>{0, 48}));
		AutomationEditor* editor = getGUI()->automationEditor()->m_editor;
		AutomationClip* opened = editor->editedClip();
		editor = open(clip);
		QCOMPARE(editor->currentClip(), static_cast<const AutomationClip*>(clip));
		QCOMPARE(clip->startPosition().getTicks(), 384);
		const ControlResult openedPanel = invoke(QStringLiteral("window.item_list"), {{QStringLiteral("surface"), QStringLiteral("automation")}});
		QVERIFY2(openedPanel.ok, qPrintable(openedPanel.errorMessage));
		QCOMPARE(openedPanel.result.value(QStringLiteral("count")).toInt(), 2);
		ItemListPanel* panel = ItemListPanel::find(editor, QStringLiteral("automation"));
		QVERIFY(panel != nullptr);
		ItemListSource* source = panel->source();
		QVERIFY(source->tracksSelection());
		// The display column is song ticks; selection is by local tick.
		QCOMPARE(source->value(1, 0), 432);  // 384 + 48
		QCOMPARE(source->selectedRows(), QList<int>{});  // no point chosen yet
		source->select({1});
		QCOMPARE(editor->keyPoint(), 48);  // local, not 432
		QCOMPARE(source->selectedRows(), (QList<int>{1}));
		source->select({0});
		QCOMPARE(editor->keyPoint(), 0);
		QCOMPARE(source->selectedRows(), (QList<int>{0}));
		source->select({});
		QCOMPARE(editor->keyPoint(), -1);
		QCOMPARE(source->selectedRows(), QList<int>{});
		QVERIFY(invoke(QStringLiteral("window.item_list"), {{QStringLiteral("surface"), QStringLiteral("automation")},
			{QStringLiteral("visible"), false}}).ok);
		editor->setCurrentClip(opened);
	}

	//! ED-180: a sample clip's fades (clip.fade_curve's gain curve) are drawn in the automation editor, over the clip
	//! drawn behind the automation; nothing drew them before.
	void aSampleClipsFadesAreDrawnBehindTheCurve()
	{
		auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		// Two bars of a steady tone, the clip two bars long.
		const int ticks = 2 * DefaultTicksPerBar;
		std::vector<SampleFrame> tone(static_cast<std::size_t>(Engine::framesPerTick() * ticks), SampleFrame(0.5f));
		clip->setSampleBuffer(std::make_shared<SampleBuffer>(std::move(tone), static_cast<int>(Engine::audioEngine()->outputSampleRate())));
		clip->changeLength(TimePos(ticks));
		AutomationEditorWindow* window = getGUI()->automationEditor();
		QVERIFY(window->m_editor->validClip());
		window->setGhostSample(clip);
		AutomationEditor* editor = window->m_editor;
		editor->resize(std::max(editor->width(), 800), std::max(editor->height(), 400));
		const QImage plain = editor->grab().toImage();
		ClipEdits faded = clip->clipEdits();
		faded.fadeInTicks = DefaultTicksPerBar;
		faded.fadeOutTicks = DefaultTicksPerBar / 2;
		clip->setClipEdits(faded);
		const QImage withFades = editor->grab().toImage();
		QVERIFY2(withFades != plain, "the clip's fades changed nothing the automation editor draws");
		clip->setClipEdits(ClipEdits{});
		QCOMPARE(editor->grab().toImage(), plain);  // the fades, and nothing else, made the difference
	}

	//! new-p15-275: AutomationEditor::setCurrentClip() kept the deleted clip in its raw m_clip,
	//! so the next update/paint used freed memory. Deleting the open clip must leave the editor
	//! with no clip. The window's own destroyed() rescue is bypassed here on purpose: the
	//! editor's setter is the entry point the finding names, and it must be safe on its own.
	void deletingTheOpenClipClearsTheEditor()
	{
		auto* itrack = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(itrack != nullptr);
		auto* atrack = dynamic_cast<AutomationTrack*>(Track::create(Track::Type::Automation, Engine::getSong()));
		QVERIFY(atrack != nullptr);
		auto* clip = dynamic_cast<AutomationClip*>(atrack->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		clip->addObject(itrack->volumeModel(), false);
		AutomationEditorWindow* window = getGUI()->automationEditor();
		AutomationEditor* editor = window->m_editor;
		editor->setCurrentClip(clip);
		QCoreApplication::processEvents();
		QVERIFY(editor->validClip());
		QCOMPARE(editor->currentClip(), static_cast<const AutomationClip*>(clip));
		delete clip;
		// No processEvents yet: a queued paint on unfixed code would dereference freed memory.
		QVERIFY2(!editor->validClip(), "editor kept a dangling automation clip after deletion");
		QCOMPARE(editor->currentClip(), static_cast<const AutomationClip*>(nullptr));
		editor->update();
		QCoreApplication::processEvents();
		editor->repaint();
		QCoreApplication::processEvents();
		QVERIFY(!editor->validClip());
		editor->setCurrentClip(nullptr);
		QCoreApplication::processEvents();
		QVERIFY(!editor->validClip());
	}

	//! new-p9-582: ED-194 stores the chosen point as its tick (m_keyTick). Deleting that point made
	//! keyPoint() report no choice (the clip has no such tick) but kept the tick stored, so the next
	//! point created at it - here through the editor's own Draw click after an Erase click removed it -
	//! came back chosen: ringed, and the arrow keys edited it without a Ctrl+click. A clip data change
	//! that leaves the stored tick without a point now drops the choice.
	void aPointCreatedWhereAChosenOneWasDeletedIsNotChosen()
	{
		const int wasQuantized = AutomationClip::quantization();
		AutomationClip::setQuantization(1);  // a canvas click then lands exactly on the point it makes
		AutomationClip* clip = canvasClip();
		QVERIFY2(clip != nullptr, "no automation clip to edit");
		AutomationEditor* editor = canvasEditor(clip);
		const QPoint spot(300, 120);
		const int tick = drawPoint(editor, spot);
		QVERIFY2(tick > 0, "the draw click made no point away from tick 0");
		QTest::keyClick(editor, Qt::Key_Left, Qt::ControlModifier);  // from none: the last point
		QCOMPARE(editor->keyPoint(), tick);  // chosen: the editor rings it (captured below)
		captureShellIfAsked(QStringLiteral("new-p9-582-chosen.png"));
		erasePoint(editor, spot);
		QVERIFY2(!ticksOf(clip).contains(tick), "the erase click did not remove the chosen point");
		QCOMPARE(editor->keyPoint(), -1);  // no choice: keyPoint() already says so while the tick is gone
		captureShellIfAsked(QStringLiteral("new-p9-582-deleted.png"));
		QCOMPARE(drawPoint(editor, spot), tick);  // a point at exactly the tick the chosen one had
		QCOMPARE(editor->keyPoint(), -1);  // NOT chosen without an explicit Ctrl+Left/Right
		const QList<int> before = ticksOf(clip);
		QTest::keyClick(editor, Qt::Key_Right);  // no point chosen: the arrow scrolls, it edits nothing
		QCOMPARE(ticksOf(clip), before);
		captureShellIfAsked(QStringLiteral("new-p9-582-created.png"));
		AutomationClip::setQuantization(wasQuantized);
		QTest::keyClick(editor, Qt::Key_Escape);
	}

	//! The other side of the guard: a data change that leaves the chosen tick in the clip must keep the
	//! choice. Clearing on every change would drop the ring whenever any other point is edited.
	void aDataChangeThatKeepsTheChosenPointKeepsTheChoice()
	{
		const int wasQuantized = AutomationClip::quantization();
		AutomationClip::setQuantization(1);
		AutomationClip* clip = canvasClip();
		QVERIFY2(clip != nullptr, "no automation clip to edit");
		AutomationEditor* editor = canvasEditor(clip);
		const int chosen = drawPoint(editor, QPoint(200, 100));
		QTest::keyClick(editor, Qt::Key_Left, Qt::ControlModifier);
		QCOMPARE(editor->keyPoint(), chosen);
		const int other = drawPoint(editor, QPoint(400, 200));  // another point: dataChanged, chosen kept
		QVERIFY(other != chosen);
		QCOMPARE(editor->keyPoint(), chosen);
		erasePoint(editor, QPoint(400, 200));  // remove the other one: the chosen tick is untouched
		QCOMPARE(editor->keyPoint(), chosen);
		AutomationClip::setQuantization(wasQuantized);
		QTest::keyClick(editor, Qt::Key_Escape);
	}

	//! new-p9-582 (round 2): a Draw click on the chosen point takes it out of the clip and puts it
	//! back at the same tick (setDragValue -> removeNode, applyDragValue -> putValue), and a value
	//! nudge removes and reinserts it too. The ring must stay, because the point is there when the
	//! edit ends; clearing on the intermediate dataChanged dropped it.
	void aClickOnTheChosenPointKeepsTheChoice()
	{
		const int wasQuantized = AutomationClip::quantization();
		AutomationClip::setQuantization(1);  // a canvas click then lands exactly on the point it hits
		AutomationClip* clip = canvasClip();
		QVERIFY2(clip != nullptr, "no automation clip to edit");
		AutomationEditor* editor = canvasEditor(clip);
		const QPoint spot(300, 120);
		const int tick = drawPoint(editor, spot);
		QTest::keyClick(editor, Qt::Key_Left, Qt::ControlModifier);
		QCOMPARE(editor->keyPoint(), tick);
		captureShellIfAsked(QStringLiteral("new-p9-582-r2-chosen.png"));
		clickCanvas(editor, spot, AutomationEditor::EditMode::Draw);  // press and release on the point
		QCOMPARE(ticksOf(clip), (QList<int>{0, tick}));
		QCOMPARE(editor->keyPoint(), tick);  // the ring survived the temporary removal
		captureShellIfAsked(QStringLiteral("new-p9-582-r2-after-click.png"));
		QTest::keyClick(editor, Qt::Key_Up);  // a value nudge, same tick
		QCOMPARE(editor->keyPoint(), tick);
		AutomationClip::setQuantization(wasQuantized);
		QTest::keyClick(editor, Qt::Key_Escape);
	}

	//! new-p9-582 (round 2): a journal restore clears the clip's map before rebuilding it
	//! (AutomationClip.cpp:1281/1540). Clip::restoreState is the entry the journal's undo/redo
	//! calls (Clip.cpp:207); restoring a state that still has the chosen point at tick 0 must keep
	//! the ring. (control.undo cannot drive it here: its head is a plugin.load snapshot from the
	//! test host and is refused - see the report.)
	void aRestoreThatKeepsTheChosenPointKeepsTheChoice()
	{
		const int wasQuantized = AutomationClip::quantization();
		AutomationClip::setQuantization(1);
		AutomationClip* clip = canvasClip();
		QVERIFY2(clip != nullptr, "no automation clip to edit");
		AutomationEditor* editor = canvasEditor(clip);
		const int first = drawPoint(editor, QPoint(300, 120));
		QVERIFY(first != 0);
		QTest::keyClick(editor, Qt::Key_Left, Qt::ControlModifier);  // the last point: the one just drawn
		QCOMPARE(editor->keyPoint(), first);
		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("automation"));
		doc.appendChild(root);
		const QDomElement saved = clip->saveState(doc, root);
		QVERIFY(!saved.isNull());
		const int second = drawPoint(editor, QPoint(400, 200));
		QVERIFY(second != first);
		QCOMPARE(editor->keyPoint(), first);
		clip->restoreState(saved);  // clear, then rebuild the saved map - the chosen point survives
		QCOMPARE(ticksOf(clip), (QList<int>{0, first}));
		QCOMPARE(editor->keyPoint(), first);  // the restored map still has it: the ring stays
		captureShellIfAsked(QStringLiteral("new-p9-582-r2-after-restore.png"));
		AutomationClip::setQuantization(wasQuantized);
		QTest::keyClick(editor, Qt::Key_Escape);
	}

private:
	bool firstParameter(AutomatableModel** model, QString* id) const
	{
		ControlTarget target;
		ControlResult error;
		if (!resolveControlTarget(m_track, &target, &error)) { return false; }
		for (const control::AutomationParameter& parameter : control::automationParameters(target))
		{
			auto* knob = dynamic_cast<FloatModel*>(parameter.model);
			if (knob != nullptr && knob->maxValue() > knob->minValue() && !knob->isScaleLogarithmic())
			{
				*model = knob;
				*id = parameter.id();
				return true;
			}
		}
		return false;
	}

	AutomationEditor* open(AutomationClip* clip) const
	{
		getGUI()->automationEditor()->open(clip);
		AutomationEditor* editor = getGUI()->automationEditor()->m_editor;
		editor->setFocus();
		QCoreApplication::processEvents();
		return editor;
	}

	//! A fresh automation clip over an instrument's volume (no plugin load), with the one point
	//! addObject() seeds at tick 0.
	AutomationClip* canvasClip()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		auto* automation = dynamic_cast<AutomationTrack*>(Track::create(Track::Type::Automation, Engine::getSong()));
		if (track == nullptr || automation == nullptr) { return nullptr; }
		auto* clip = dynamic_cast<AutomationClip*>(automation->createClip(TimePos(0)));
		if (clip != nullptr) { clip->addObject(track->volumeModel(), false); }
		return clip;
	}

	//! The clip opened in the editor panel, made visible and big enough for a click at (300, 120).
	AutomationEditor* canvasEditor(AutomationClip* clip) const
	{
		AutomationEditor* editor = open(clip);
		getGUI()->mainWindow()->show();
		getGUI()->mainWindow()->revealPanel(QStringLiteral("automation"));
		QApplication::setActiveWindow(getGUI()->mainWindow());
		editor->resize(std::max(editor->width(), 800), std::max(editor->height(), 400));
		QCoreApplication::processEvents();
		return editor;
	}

	//! One left click on the automation canvas in @a mode - the editor's own Draw/Erase gesture.
	void clickCanvas(AutomationEditor* editor, const QPoint& spot, AutomationEditor::EditMode mode)
	{
		getGUI()->automationEditor()->setEditorMode(mode);
		QCoreApplication::processEvents();
		QTest::mouseClick(editor, Qt::LeftButton, Qt::NoModifier, spot);
		QCoreApplication::processEvents();
	}

	//! Draw a point by clicking the canvas; the last point of the clip is the one that click made.
	int drawPoint(AutomationEditor* editor, const QPoint& spot)
	{
		clickCanvas(editor, spot, AutomationEditor::EditMode::Draw);
		const QList<int> ticks = ticksOf(editor->currentClip());
		return ticks.isEmpty() ? -1 : ticks.last();
	}

	void erasePoint(AutomationEditor* editor, const QPoint& spot)
	{
		clickCanvas(editor, spot, AutomationEditor::EditMode::Erase);
	}

	//! The product's own window.screenshot of the shell - the command the control socket serves -
	//! when ZENE_AUTOMATION_SHOT_DIR names an absolute folder. Nothing is written otherwise.
	void captureShellIfAsked(const QString& name) const
	{
		const QString dir = QString::fromLocal8Bit(qgetenv("ZENE_AUTOMATION_SHOT_DIR"));
		if (dir.isEmpty()) { return; }
		const QString path = QDir(dir).absoluteFilePath(name);
		const ControlResult shot = invoke(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("main")}});
		qInfo() << "window.screenshot" << path << shot.ok << shot.errorMessage;
	}

	QTemporaryDir m_home;
	QString m_track;
};

QTEST_MAIN(AutomationEditorEditingTest)
#include "AutomationEditorEditingTest.moc"
