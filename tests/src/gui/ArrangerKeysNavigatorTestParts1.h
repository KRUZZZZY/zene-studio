/*
 * ArrangerKeysNavigatorTestParts1.h - the arranger's transient keys while a clip has the focus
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

// Cluster gui-1202: complete fixture method definitions, included once after the fixture declaration.

namespace
{

//! The view of @a clip in @a editor's arranger, or nullptr when it has none.
ClipView* clipViewOf(const SongEditor* editor, const Clip* clip)
{
	for (ClipView* view : editor->findChildren<ClipView*>())
	{
		if (view->getClip() == clip) { return view; }
	}
	return nullptr;
}

//! A click in @a view's lower half (the half the clip itself takes, not a smart-tool range), and whether the click
//! left @a view with the keyboard focus - which is what makes the arranger's keys reach the handler.
bool focusByClick(ClipView* view)
{
	getGUI()->mainWindow()->activateWindow();
	const QPoint lower(10, view->height() * 3 / 4);
	QTest::mousePress(view, Qt::LeftButton, Qt::NoModifier, lower);
	QTest::mouseRelease(view, Qt::LeftButton, Qt::NoModifier, lower);
	return QTest::qWaitFor([view] { return QApplication::focusWidget() == view; }, 5000);
}

} // namespace

//! A click in the arranger focuses the clip it lands on (ClipView is StrongFocus), and Tab must still move the play
//! position through the transients instead of traversing the window's focus.
void ArrangerKeysNavigatorTest::tabWithAClipFocusedReachesTheTransients()
{
	SampleClip* clip = test::sampleClipOf(test::burstAudio(200, {10, 58, 106, 154}));
	QCoreApplication::processEvents();
	ClipView* view = clipViewOf(m_editor, clip);
	QVERIFY2(view != nullptr, "the audio clip has no view in the arranger");
	restorePlayPos(30);
	QVERIFY2(focusByClick(view), "the click did not give the clip the keyboard focus");

	QTest::keyClick(view, Qt::Key_Tab);
	const int next = playPos();
	QVERIFY2(std::abs(next - 58) <= 6, qPrintable(QStringLiteral("Tab with a clip focused went to %1, burst at 58").arg(next)));
	QVERIFY2(QApplication::focusWidget() == view, "Tab moved the focus out of the arranger");

	QTest::keyClick(view, Qt::Key_Backtab, Qt::ShiftModifier);
	const int previous = playPos();
	QVERIFY2(std::abs(previous - 10) <= 6, qPrintable(QStringLiteral("Shift+Tab went to %1, burst at 10").arg(previous)));
	QVERIFY2(QApplication::focusWidget() == view, "Shift+Tab moved the focus out of the arranger");
}

//! The last transient has no successor: the position stays, the refusal is said, and the key is still the
//! arranger's - a Tab that moves the focus away is the bug this cluster is about.
void ArrangerKeysNavigatorTest::tabAtTheLastTransientKeepsThePositionAndTheFocus()
{
	SampleClip* clip = test::sampleClipOf(test::burstAudio(200, {10, 58, 106, 154}));
	QCoreApplication::processEvents();
	ClipView* view = clipViewOf(m_editor, clip);
	QVERIFY2(view != nullptr, "the audio clip has no view in the arranger");
	restorePlayPos(154);
	QVERIFY2(focusByClick(view), "the click did not give the clip the keyboard focus");
	QTest::keyClick(view, Qt::Key_Tab);
	QCOMPARE(playPos(), 154);
	QVERIFY2(!a11yText().isEmpty(), "the refusal was not announced");
	QVERIFY2(QApplication::focusWidget() == view, "Tab moved the focus out of the arranger");
}
