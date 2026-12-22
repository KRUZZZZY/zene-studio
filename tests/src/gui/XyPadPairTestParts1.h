/*
 * XyPadPairTestParts1.h - the XY pad's keyboard focus (cluster new-p12-293)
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
 * License along with this program (see COPYING);
 * if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 */

// Cluster new-p12-293: complete fixture method definition, included once after the
// fixture declaration. Split out so XyPadPairTest.cpp stays under the file-length
// ratchet (tests/file-length-gate.sh), as ArrangerKeysNavigatorTestParts1.h does.

#include <QLineEdit>

//! The pad's key handlers (arrows, Home/End, Ctrl+Shift+L) are unreachable while the
//! widget cannot take focus. Clicking the pad must focus it, Tab must reach it, and a
//! key then moves the dot; a disabled pad takes no focus.
void XyPadPairTest::thePadCanReceiveKeyboardFocus()
{
	QWidget window;
	auto* edit = new QLineEdit(&window);
	edit->setGeometry(10, 10, 200, 30);
	XyPadArea area(&window);
	area.resize(201, 201);
	area.move(10, 50);
	area.setPoint(QPointF(0.5, 0.5));
	window.resize(300, 330);
	window.show();
	QCoreApplication::processEvents();

	QVERIFY2((area.focusPolicy() & Qt::TabFocus) != 0,
		"the pad's focus policy does not accept Tab focus");
	QVERIFY2((area.focusPolicy() & Qt::ClickFocus) != 0,
		"the pad's focus policy does not accept click focus");

	edit->setFocus();
	QVERIFY(edit->hasFocus());
	QTest::mousePress(&area, Qt::LeftButton, Qt::NoModifier, QPoint(100, 100));
	QVERIFY2(area.hasFocus(), "clicking the pad did not give it keyboard focus");
	QTest::mouseRelease(&area, Qt::LeftButton, Qt::NoModifier, QPoint(100, 100));

	edit->setFocus();
	QVERIFY(edit->hasFocus());
	QTest::keyClick(edit, Qt::Key_Tab);
	QCoreApplication::processEvents();
	QVERIFY2(area.hasFocus(), "Tab through the dialog did not reach the pad");

	area.setPoint(QPointF(0.5, 0.5));
	QTest::keyClick(&area, Qt::Key_Right);
	QVERIFY(std::abs(area.point().x() - 0.51) < 1e-6);

	area.setEnabled(false);
	QTest::mousePress(&area, Qt::LeftButton, Qt::NoModifier, QPoint(100, 100));
	QVERIFY2(!area.hasFocus(), "a disabled pad took focus on click");
	QTest::mouseRelease(&area, Qt::LeftButton, Qt::NoModifier, QPoint(100, 100));
}
