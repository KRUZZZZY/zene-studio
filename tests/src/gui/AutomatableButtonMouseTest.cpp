/*
 * AutomatableButtonMouseTest.cpp - a mouse click toggles a standalone checkable button on release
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
 */

#include <QApplication>
#include <QSignalSpy>
#include <QtTest>

#include "AutomatableButton.h"
#include "Engine.h"
#include "LedCheckBox.h"
#include "PixmapButton.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

void showButton(QWidget& parent, AutomatableButton& button)
{
	button.resize(140, 36);
	button.show();
	parent.show();
	QCoreApplication::processEvents();
}

QPoint centreOf(const QWidget& widget)
{
	return widget.rect().center();
}

bool checkedProperty(const AutomatableButton& button)
{
	return button.property("checked").toBool();
}

void saveScreenshotIfRequested(QWidget& widget)
{
	const QByteArray path = qgetenv("ZENE_BUTTON_SCREENSHOT_PATH");
	if (!path.isEmpty())
	{
		widget.grab().save(QString::fromUtf8(path));
	}
}

} // namespace

//! cluster new-p16-292: a standalone checkable AutomatableButton toggles its model through the
//! standard button click path - on mouse release (QAbstractButton::mouseReleaseEvent ->
//! nextCheckState()), with clicked(bool) carrying the new state - exactly as a programmatic
//! click() (Space, accessibility) already does. A release with no preceding press, or outside
//! the button, is not a click. A non-checkable button stays momentary (true on press, false on
//! release), and a grouped button still activates through its group on release.
class AutomatableButtonMouseTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		// An AutomatableModel sizes its value buffer from, and registers with, the
		// audio engine (AutomatableModel.cpp ctor), so the engine must exist before
		// any button - which builds its BoolModel in its ctor - is constructed.
		Engine::init(true);
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	void standaloneCheckableTogglesOnMouseReleaseNotOnPress()
	{
		QWidget parent;
		AutomatableButton button(&parent, QStringLiteral("Standalone"));
		button.setCheckable(true);
		// Text and a checked style so the captured screenshot shows the state the
		// click leaves (the bare offscreen style paints checked and unchecked alike,
		// and this ctor sets the window title, not the button text).
		button.setText(QStringLiteral("Standalone"));
		button.setStyleSheet(QStringLiteral("QPushButton:checked { background-color: rgb(0, 150, 0); color: white; }"));
		showButton(parent, button);
		QVERIFY(button.isVisible());
		// The ctor's policy: Tab/Space reach the button, a click does not take focus
		// by policy (QTest's synthetic press focuses the target regardless, so the
		// policy itself is what can be pinned here).
		QCOMPARE(button.focusPolicy(), Qt::TabFocus);
		QCOMPARE(button.model()->value(), false);

		QSignalSpy clickedSpy(&button, &QPushButton::clicked);
		QTest::mousePress(&button, Qt::LeftButton, Qt::NoModifier, centreOf(button));
		QCOMPARE(button.model()->value(), false);
		QCOMPARE(clickedSpy.count(), 0);

		QTest::mouseRelease(&button, Qt::LeftButton, Qt::NoModifier, centreOf(button));
		QCOMPARE(button.model()->value(), true);
		QVERIFY(checkedProperty(button));
		QCOMPARE(clickedSpy.count(), 1);
		QCOMPARE(clickedSpy.at(0).at(0).toBool(), true);
		saveScreenshotIfRequested(parent);

		QTest::mouseClick(&button, Qt::LeftButton, Qt::NoModifier, centreOf(button));
		QCOMPARE(button.model()->value(), false);
		QCOMPARE(clickedSpy.count(), 2);
		QCOMPARE(clickedSpy.at(1).at(0).toBool(), false);
	}

	void releaseWithoutPressAndReleaseOutsideDoNotClick()
	{
		QWidget parent;
		AutomatableButton button(&parent, QStringLiteral("Standalone"));
		button.setCheckable(true);
		showButton(parent, button);

		QSignalSpy clickedSpy(&button, &QPushButton::clicked);
		QTest::mouseRelease(&button, Qt::LeftButton, Qt::NoModifier, centreOf(button));
		QCOMPARE(button.model()->value(), false);
		QCOMPARE(clickedSpy.count(), 0);

		QTest::mousePress(&button, Qt::LeftButton, Qt::NoModifier, centreOf(button));
		QTest::mouseRelease(&button, Qt::LeftButton, Qt::NoModifier,
			QPoint(button.width() + 24, button.height() / 2));
		QCOMPARE(button.model()->value(), false);
		QCOMPARE(clickedSpy.count(), 0);
	}

	void nonCheckableStaysMomentary()
	{
		QWidget parent;
		AutomatableButton button(&parent, QStringLiteral("Momentary"));
		button.setCheckable(false);
		showButton(parent, button);

		QSignalSpy clickedSpy(&button, &QPushButton::clicked);
		QTest::mousePress(&button, Qt::LeftButton, Qt::NoModifier, centreOf(button));
		QCOMPARE(button.model()->value(), true);
		QTest::mouseRelease(&button, Qt::LeftButton, Qt::NoModifier, centreOf(button));
		QCOMPARE(button.model()->value(), false);
		QCOMPARE(clickedSpy.count(), 1);
		QCOMPARE(clickedSpy.at(0).at(0).toBool(), false);
	}

	void groupedButtonActivatesOnRelease()
	{
		IntModel groupModel(0, 0, 1, nullptr, QStringLiteral("Selection"), false);
		QWidget parent;
		AutomatableButtonGroup group(&parent, QStringLiteral("Group"));
		AutomatableButton first(&parent, QStringLiteral("First"));
		AutomatableButton second(&parent, QStringLiteral("Second"));
		group.addButton(&first);
		group.addButton(&second);
		// Like the real callers (EnvelopeAndLfoView, LfoControllerDialog): the
		// group model is bound after the buttons are added, which is what connects
		// the group's dataChanged to updateButtons().
		group.setModel(&groupModel);
		showButton(parent, first);
		second.resize(140, 36);
		second.show();
		QCoreApplication::processEvents();

		QCOMPARE(first.model()->value(), true);
		QCOMPARE(second.model()->value(), false);

		QTest::mousePress(&second, Qt::LeftButton, Qt::NoModifier, centreOf(second));
		QCOMPARE(second.model()->value(), false);
		QCOMPARE(group.model()->value(), 0);

		QTest::mouseRelease(&second, Qt::LeftButton, Qt::NoModifier, centreOf(second));
		QCOMPARE(group.model()->value(), 1);
		QCOMPARE(second.model()->value(), true);
		QCOMPARE(first.model()->value(), false);
	}

	void externalModelTogglesOnMouseClick()
	{
		BoolModel external(false, nullptr, QStringLiteral("External"), false);
		QWidget parent;
		AutomatableButton button(&parent, QStringLiteral("Mute"));
		button.setCheckable(true);
		button.setModel(&external);
		showButton(parent, button);

		QTest::mouseClick(&button, Qt::LeftButton, Qt::NoModifier, centreOf(button));
		QCOMPARE(external.value(), true);
		QVERIFY(checkedProperty(button));
		QTest::mouseClick(&button, Qt::LeftButton, Qt::NoModifier, centreOf(button));
		QCOMPARE(external.value(), false);
	}

	void programmaticClickStillToggles()
	{
		QWidget parent;
		AutomatableButton button(&parent, QStringLiteral("Standalone"));
		button.setCheckable(true);
		showButton(parent, button);

		QSignalSpy clickedSpy(&button, &QPushButton::clicked);
		button.click();
		QCOMPARE(button.model()->value(), true);
		QCOMPARE(clickedSpy.count(), 1);
		QCOMPARE(clickedSpy.at(0).at(0).toBool(), true);
		button.click();
		QCOMPARE(button.model()->value(), false);
	}

	void groupedPixmapButtonDoubleClickLeavesOneDoubleClick()
	{
		IntModel groupModel(0, 0, 1, nullptr, QStringLiteral("Selection"), false);
		QWidget parent;
		AutomatableButtonGroup group(&parent, QStringLiteral("Group"));
		PixmapButton first(&parent, QStringLiteral("First"));
		PixmapButton second(&parent, QStringLiteral("Second"));
		group.addButton(&first);
		group.addButton(&second);
		group.setModel(&groupModel);
		showButton(parent, first);
		second.resize(140, 36);
		second.show();
		QCoreApplication::processEvents();

		QCOMPARE(first.model()->value(), true);
		QCOMPARE(second.model()->value(), false);

		QSignalSpy doubleClickedSpy(&second, &PixmapButton::doubleClicked);
		QSignalSpy clickedSpy(&second, &QPushButton::clicked);
		QTest::mousePress(&second, Qt::LeftButton, Qt::NoModifier, centreOf(second));
		QCOMPARE(second.model()->value(), false);
		QCOMPARE(group.model()->value(), 0);
		QTest::mouseRelease(&second, Qt::LeftButton, Qt::NoModifier, centreOf(second));
		QCOMPARE(doubleClickedSpy.count(), 0);
		QCOMPARE(group.model()->value(), 1);
		QCOMPARE(second.model()->value(), true);
		QCOMPARE(first.model()->value(), false);
		QCOMPARE(clickedSpy.count(), 1);

		QTest::mouseDClick(&second, Qt::LeftButton, Qt::NoModifier, centreOf(second));
		QCOMPARE(doubleClickedSpy.count(), 1);
		QTest::mousePress(&second, Qt::LeftButton, Qt::NoModifier, centreOf(second));
		QCOMPARE(doubleClickedSpy.count(), 1);
		QTest::mouseRelease(&second, Qt::LeftButton, Qt::NoModifier, centreOf(second));
		QCOMPARE(doubleClickedSpy.count(), 1);
		QCOMPARE(clickedSpy.count(), 2);
		QCOMPARE(group.model()->value(), 1);
		QCOMPARE(second.model()->value(), true);
		QCOMPARE(first.model()->value(), false);
	}

	void standaloneLedCheckBoxTogglesOnMouseRelease()
	{
		QWidget parent;
		LedCheckBox box(QStringLiteral("Solo"), &parent, QStringLiteral("Solo"));
		showButton(parent, box);
		QVERIFY(box.isVisible());

		QCOMPARE(box.model()->value(), false);
		QTest::mousePress(&box, Qt::LeftButton, Qt::NoModifier, centreOf(box));
		QCOMPARE(box.model()->value(), false);
		QTest::mouseRelease(&box, Qt::LeftButton, Qt::NoModifier, centreOf(box));
		QCOMPARE(box.model()->value(), true);
		QVERIFY(checkedProperty(box));

		QTest::mouseClick(&box, Qt::LeftButton, Qt::NoModifier, centreOf(box));
		QCOMPARE(box.model()->value(), false);
	}
};

// The platform plugin has to be chosen before the QApplication exists; default to
// offscreen when nothing else is configured and no display is attached (the same
// guard AccessibilityHelperTest uses).
int main(int argc, char** argv)
{
	if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")
		&& qEnvironmentVariableIsEmpty("DISPLAY")
		&& qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY"))
	{
		qputenv("QT_QPA_PLATFORM", "offscreen");
	}
	QApplication app(argc, argv);
	AutomatableButtonMouseTest test;
	return QTest::qExec(&test, argc, argv);
}

#include "AutomatableButtonMouseTest.moc"
