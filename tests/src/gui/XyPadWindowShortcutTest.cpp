/*
 * XyPadWindowShortcutTest.cpp - the XY pad's keys are the pad's, not a window shortcut's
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

/*! BUG 1 (cluster new-p9-544): the pad accepted a ShortcutOverride only for a key that would change its point, so at an
 *  axis end - where clamping means its arrows and Home / End change nothing - the pad left those keys to the window, and
 *  a shortcut bound to the key ran instead of the pad consuming it. Its axis-list key (Ctrl+Shift+L) never moves the dot
 *  either, so it was always the window's. The pad's own key combinations are claimed at an end as anywhere else, a chord
 *  it does not own (Ctrl+Left) stays the window's, and the claim is the one the arranger's clip keys and the panel
 *  shortcut router make through the same event (src/gui/PanelShortcuts.cpp:264-291, include/PanelShortcuts.h:48).
 *
 *  Key delivery is real and synchronous: QTest::keyClick goes through QApplication::notify, which asks the focus widget
 *  first (ShortcutOverride) and matches the window's shortcuts only when the widget does not claim the key - the path a
 *  typed key takes. Nothing here waits on a clock, and the evidence images are written only when ZENE_GUI_PROOF_DIR
 *  names a folder (the idiom of tests/src/gui/MainWindowTest.cpp). */

#include <QtTest>

#include <QComboBox>
#include <QDir>
#include <QJsonArray>
#include <QJsonObject>
#include <QShortcut>

#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "DeprecationHelper.h"
#include "Engine.h"
#include "ItemList.h"
#include "Mixer.h"
#include "XyPad.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

double macroValue(const QString& channel, const QString& macro)
{
	for (const QJsonValue& entry : run(QStringLiteral("rack.get_state"), {{QStringLiteral("channel"), channel}})
		.result.value(QStringLiteral("macros")).toArray())
	{
		if (entry.toObject().value(QStringLiteral("macro")).toString() == macro) { return entry.toObject().value(QStringLiteral("value")).toDouble(); }
	}
	return -1.0;
}

//! Whether @a widget claims @a key as its own when Qt asks it first - the ShortcutOverride a real key press sends before
//! the window's shortcuts are matched (accepted: the key is the widget's, so the shortcut does not run).
bool claimedBy(QWidget* widget, Qt::Key key, Qt::KeyboardModifiers mods)
{
	QKeyEvent event(QEvent::ShortcutOverride, key, mods);
	event.ignore();
	QApplication::sendEvent(widget, &event);
	return event.isAccepted();
}

//! An application-wide shortcut on @a keys in @a window, counting how often it runs. The context is the one Edit > Undo
//! and Redo use (src/gui/MainWindow.cpp:426-427), which follows the keyboard focus into a panel's own window.
void bindShortcut(QWidget* window, const QKeySequence& keys, int* runs)
{
	auto* shortcut = new QShortcut(keys, window);
	shortcut->setContext(Qt::ApplicationShortcut);
	QObject::connect(shortcut, &QShortcut::activated, window, [runs] { ++*runs; });
}

//! A shown pad's window as drawn, for the review record: only when ZENE_GUI_PROOF_DIR names a folder, as
//! MainWindowTest.cpp's captureProof(); otherwise a no-op, so a normal test run writes nothing.
void captureProof(const QString& stage, QWidget* window)
{
	const QString dir = QString::fromLocal8Bit(qgetenv("ZENE_GUI_PROOF_DIR"));
	if (dir.isEmpty()) { return; }
	QDir().mkpath(dir);
	QVERIFY2(window->grab().save(QDir(dir).filePath(stage + QStringLiteral(".png"))), "the proof image was not written");
}

//! Give channel @a index two rack macros, both at 0, so a pad opened on it sits with both axes at their low end - the
//! boundary a key can no longer move the dot from. False when the rack refused a macro.
bool channelWithBothMacrosAtZero(int index, QString* channel)
{
	while (Engine::mixer()->numChannels() <= index) { Engine::mixer()->createChannel(); }
	*channel = control::channelIdOf(Engine::mixer()->mixerChannel(index));
	for (const char* name : {"Cutoff", "Drive"})
	{
		if (!run(QStringLiteral("rack.macro_add"), {{QStringLiteral("channel"), *channel}, {QStringLiteral("name"), QLatin1String(name)}}).ok)
		{
			return false;
		}
	}
	for (const char* macro : {"macro-0", "macro-1"})
	{
		if (!run(QStringLiteral("rack.macro_set"), {{QStringLiteral("channel"), *channel}, {QStringLiteral("macro"), QLatin1String(macro)},
			{QStringLiteral("value"), 0.0}}).ok)
		{
			return false;
		}
	}
	return true;
}

} // namespace

class XyPadWindowShortcutTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		while (Engine::mixer()->numChannels() <= 14) { Engine::mixer()->createChannel(); }
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! BUG 1 (cluster new-p9-544): ownership is the key, not the move it can still make. At an axis end every key the
	//! pad owns is still claimed - so a window shortcut bound to it cannot run - and a key it does not own is not.
	void theXyPadClaimsItsOwnKeysAtAnAxisEnd()
	{
		XyPadArea pad;
		pad.setPoint(QPointF(0.0, 0.0));  // both axes at their low end: the keys that would move them further down move nothing
		QVERIFY2(claimedBy(&pad, Qt::Key_Left, Qt::NoModifier), "Left at X = 0 was left to the window's shortcut handler");
		QVERIFY2(claimedBy(&pad, Qt::Key_Home, Qt::NoModifier), "Home at X = 0 was left to the window's shortcut handler");
		QVERIFY2(claimedBy(&pad, Qt::Key_Down, Qt::NoModifier), "Down at Y = 0 was left to the window's shortcut handler");
		QVERIFY2(claimedBy(&pad, Qt::Key_PageDown, Qt::NoModifier), "Page Down at Y = 0 was left to the window's shortcut handler");
		QVERIFY2(claimedBy(&pad, Qt::Key_Left, Qt::ShiftModifier), "Shift+Left at X = 0 was left to the window's shortcut handler");
		QVERIFY2(claimedBy(&pad, Qt::Key_L, Qt::ControlModifier | Qt::ShiftModifier), "the pad's axis-list key was left to the window");
		pad.setPoint(QPointF(1.0, 1.0));  // and the other end
		QVERIFY2(claimedBy(&pad, Qt::Key_Right, Qt::NoModifier), "Right at X = 1 was left to the window's shortcut handler");
		QVERIFY2(claimedBy(&pad, Qt::Key_End, Qt::NoModifier), "End at X = 1 was left to the window's shortcut handler");
		QVERIFY2(claimedBy(&pad, Qt::Key_Up, Qt::NoModifier), "Up at Y = 1 was left to the window's shortcut handler");
		QVERIFY2(claimedBy(&pad, Qt::Key_PageUp, Qt::NoModifier), "Page Up at Y = 1 was left to the window's shortcut handler");
		// A key the pad does not own is not claimed, so the window's shortcut for it still runs.
		QVERIFY(!claimedBy(&pad, Qt::Key_Left, Qt::ControlModifier));
		QVERIFY(!claimedBy(&pad, Qt::Key_Home, Qt::AltModifier));
		QVERIFY(!claimedBy(&pad, Qt::Key_L, Qt::ControlModifier));
		QVERIFY(!claimedBy(&pad, Qt::Key_Tab, Qt::NoModifier));
		QVERIFY(!claimedBy(&pad, Qt::Key_Escape, Qt::NoModifier));
	}

	//! BUG 1 (cluster new-p9-544), end to end: with X at 0 a shortcut bound to Left really ran instead of the pad keeping
	//! the key. The pad consumes its keys at an end - the dot stays where it is and no command runs - while a chord it
	//! does not own stays the window's.
	void aWindowShortcutCannotTakeThePadsKeyAtAnAxisEnd()
	{
		QString channel;
		QVERIFY(channelWithBothMacrosAtZero(13, &channel));
		XyPadDialog dialog(channel);
		dialog.show();
		QVERIFY(QTest::qWaitForWindowExposed(&dialog));
		XyPadArea* area = dialog.area();
		QVERIFY(area != nullptr);
		QCOMPARE(area->point(), QPointF(0.0, 0.0));  // opened in the corner the finding describes

		int leftRuns = 0;
		int homeRuns = 0;
		int ctrlLeftRuns = 0;
		bindShortcut(&dialog, keySequence(Qt::Key_Left), &leftRuns);
		bindShortcut(&dialog, keySequence(Qt::Key_Home), &homeRuns);
		bindShortcut(&dialog, keySequence(Qt::CTRL, Qt::Key_Left), &ctrlLeftRuns);

		area->setFocus();
		QVERIFY(area->hasFocus());
		QTest::keyClick(area, Qt::Key_Left);  // X is at 0: the key can move nothing
		QTest::keyClick(area, Qt::Key_Home);  // Home would put X at 0 - it is already there
		QCOMPARE(leftRuns, 0);
		QCOMPARE(homeRuns, 0);
		QCOMPARE(area->point(), QPointF(0.0, 0.0));  // consumed, not acted on: the dot did not move
		QCOMPARE(macroValue(channel, QStringLiteral("macro-0")), 0.0);  // and no command ran
		captureProof(QStringLiteral("new-p9-544-1-pad-at-x-zero"), &dialog);

		// A chord the pad does not own is still the window's: the fix must not swallow the world.
		QTest::keyClick(area, Qt::Key_Left, Qt::ControlModifier);
		QCOMPARE(ctrlLeftRuns, 1);
	}

	//! BUG 1 (cluster new-p9-544): the axis-list key never moves the dot, so the old claim left Ctrl+Shift+L to the
	//! window always, and a shortcut bound to it ran instead of the list opening. The pad keeps it, and the list it
	//! opens lists both axes.
	void thePadsAxisListKeyOpensTheListOverAWindowShortcut()
	{
		QString channel;
		QVERIFY(channelWithBothMacrosAtZero(14, &channel));
		XyPadDialog dialog(channel);
		dialog.show();
		QVERIFY(QTest::qWaitForWindowExposed(&dialog));
		XyPadArea* area = dialog.area();
		QVERIFY(area != nullptr);
		int axisListRuns = 0;
		bindShortcut(&dialog, keySequence(Qt::CTRL, Qt::SHIFT, Qt::Key_L), &axisListRuns);

		area->setFocus();
		QVERIFY(area->hasFocus());
		QTest::keyClick(area, Qt::Key_L, Qt::ControlModifier | Qt::ShiftModifier);
		QCOMPARE(axisListRuns, 0);  // the window's shortcut did not run
		ItemListPanel* list = ItemListPanel::find(&dialog, QStringLiteral("xy"));
		QVERIFY2(list != nullptr, "Ctrl+Shift+L on the pad did not open the axis list");
		QVERIFY2(list->isVisible(), "the axis list was made but is not shown");
		QCOMPARE(list->source()->rowCount(), 2);  // the pad's two axes
		captureProof(QStringLiteral("new-p9-544-2-axis-list"), list);
	}
};

QTEST_MAIN(XyPadWindowShortcutTest)
#include "XyPadWindowShortcutTest.moc"
