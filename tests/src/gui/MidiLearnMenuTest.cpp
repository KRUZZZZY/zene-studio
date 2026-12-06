/*
 * MidiLearnMenuTest.cpp - Edit > MIDI Learn shows the armed state.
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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program (see COPYING); if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 */

/*! cluster gui-1129: the GUI sweep armed MIDI learn from Edit > MIDI Learn and
 *  saw no on-state at all ("The menu showed no visible on-state after the first
 *  selection"). The action IS a checkable toggle and MidiLearnGui keeps its
 *  check state honest, but the item was painted with a static setup_midi icon,
 *  and this theme (data/themes/zene/zene.qss) puts the QMenu::indicator where
 *  the icon goes: an icon-decorated checkable item paints the same in both
 *  states. Measured on the real menu, idle vs armed: 848 pixels differ in the
 *  whole rendered Edit menu, none of them in this item - the item rendering was
 *  identical (0 differing pixels). Its checkable siblings that carry no icon
 *  ("MPE Input", "MIDI Controller Reconnect", "Auto-Warp Dropped Loops") draw
 *  the indicator box, so a person can read their state.
 *
 *  These tests therefore assert the PIXELS the user sees, not QAction state:
 *  arming through the same registry command the menu item invokes must repaint
 *  the item, and disarming must put the idle picture back exactly.
 *
 *  ZENE_MIDI_LEARN_SHOT_DIR=<dir> (optional) writes midi-learn-idle.png and
 *  midi-learn-armed.png there - the evidence images the fix report links.
 */

#include <QtTest>

#include <QAction>
#include <QImage>
#include <QMenu>
#include <QMenuBar>
#include <QTemporaryDir>

#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "MidiLearnGui.h"
#include "MidiLearn.h"

using namespace lmms;
using namespace lmms::gui;

class MidiLearnMenuTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr && getGUI()->mainWindow() != nullptr);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void cleanup()
	{
		MidiLearnGui::instance()->setArmed(false);
		MidiLearn::instance()->setFocusTarget(nullptr);
	}

	/*! The item must paint differently once learn is armed. An unchecked to
	 *  checked QAction is the whole of the product's state here, so identical
	 *  pixels are the defect. */
	void armingRepaintsTheMenuItem()
	{
		QAction* learn = midiLearnAction();
		QVERIFY(learn != nullptr);
		QVERIFY(learn->isCheckable());
		QVERIFY(!learn->isChecked());
		// The label and the command id are how the sweep and an agent find this
		// control; the armed state goes beside them, never in place of them.
		QCOMPARE(learn->text(), QStringLiteral("MIDI Learn"));
		QCOMPARE(learn->data().toString(), QStringLiteral("midi.learn_toggle"));

		const QImage idle = renderItem(learn);
		QVERIFY(!idle.isNull());
		save(idle, QStringLiteral("midi-learn-idle"));

		QVERIFY(invokeLearn());
		QVERIFY(learn->isChecked());

		const QImage armed = renderItem(learn);
		save(armed, QStringLiteral("midi-learn-armed"));
		QCOMPARE(armed.size(), idle.size());
		QVERIFY2(differingPixels(idle, armed) > 20,
			qPrintable(QStringLiteral("the armed item paints like the idle one (%1 differing pixels)")
				.arg(differingPixels(idle, armed))));
	}

	/*! Toggling learn off again must leave no marker: the same pixels as before. */
	void disarmingPaintsTheIdleItemAgain()
	{
		QAction* learn = midiLearnAction();
		QVERIFY(learn != nullptr);
		const QImage idle = renderItem(learn);

		QVERIFY(invokeLearn());
		QVERIFY(learn->isChecked());
		QVERIFY(invokeLearn());
		QVERIFY(!learn->isChecked());
		QVERIFY(!MidiLearn::instance()->isEnabled());

		QCOMPARE(differingPixels(idle, renderItem(learn)), 0);
	}

private:
	//! The Edit menu's MIDI Learn action, found the way the product labels it.
	QAction* midiLearnAction() const
	{
		QMenuBar* bar = getGUI()->mainWindow()->menuBar();
		if (bar == nullptr) { return nullptr; }
		for (QAction* top : bar->actions())
		{
			QMenu* menu = top->menu();
			if (menu == nullptr) { continue; }
			for (QAction* action : menu->actions())
			{
				if (action->data().toString() == QLatin1String("midi.learn_toggle"))
				{
					return action;
				}
			}
		}
		return nullptr;
	}

	//! Exactly what the theme paints for this action, as the product's menus do.
	QImage renderItem(QAction* action) const
	{
		QMenu probe;
		probe.ensurePolished();
		probe.addAction(action);
		probe.adjustSize();
		return probe.grab().toImage();
	}

	//! Arm/disarm through the registry command the menu item itself invokes.
	bool invokeLearn() const
	{
		return ControlRegistry::instance()->invoke(QStringLiteral("midi.learn_toggle")).ok;
	}

	static int differingPixels(const QImage& a, const QImage& b)
	{
		if (a.size() != b.size()) { return -1; }
		int count = 0;
		for (int y = 0; y < a.height(); ++y)
		{
			for (int x = 0; x < a.width(); ++x)
			{
				if (a.pixel(x, y) != b.pixel(x, y)) { ++count; }
			}
		}
		return count;
	}

	//! Optional: keep the two renderings as the report's evidence images.
	static void save(const QImage& image, const QString& name)
	{
		const QString dir = qEnvironmentVariable("ZENE_MIDI_LEARN_SHOT_DIR");
		if (dir.isEmpty()) { return; }
		image.save(dir + QLatin1Char('/') + name + QStringLiteral(".png"));
	}

	QTemporaryDir m_home;
};

int main(int argc, char** argv)
{
	if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")
		&& qEnvironmentVariableIsEmpty("DISPLAY")
		&& qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY"))
	{
		qputenv("QT_QPA_PLATFORM", "offscreen");
	}

	QApplication app(argc, argv);
	MidiLearnMenuTest test;
	return QTest::qExec(&test, argc, argv);
}

#include "MidiLearnMenuTest.moc"
