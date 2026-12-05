/*
 * PianoRollUndoKeyTest.cpp - Ctrl+Z with the piano roll active undoes a Note Tools transform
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

/*! The piano roll's Note Tools > Randomize velocities is one journal step, and Ctrl+Z pressed
 *  with the piano roll showing in the shell takes it back: the key is delivered to the shell's
 *  real window (QTest::keyClick on its QWindow, so it passes Qt's shortcut map like a typed key)
 *  and Edit > Undo's application-wide shortcut (MainWindow.cpp) restores the clip's velocities.
 *  The piano roll's own key handlers only repaint after Ctrl+Z (PianoRoll::keyReleaseEvent), by
 *  design. The value prompt is replaced by a fixed answer (setNoteTransformPrompt).
 *
 *  It also holds the key strip's names (cluster gui-1202-session-notes-d-pr1, D-PR1 "piano-roll keys
 *  unlabelled"): the strip names every C row and the other white rows only while ui/printnotelabels
 *  is on, so a range of rows that holds no C row carried no pitch name at all. The oracle is the
 *  rendered frame - QWidget::grab() paints synchronously - with the key faces pinned to black and
 *  the names to white by the window's own style sheet, so a name is the only ink in the column. */

#include <QtTest>

#include <QAction>
#include <QApplication>
#include <QHash>
#include <QImage>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QWindow>

#include <algorithm>
#include <memory>
#include <vector>

#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "InstrumentTrack.h"
#include "MainWindow.h"
#include "MidiClip.h"
#include "Note.h"
#include "NoteEditor.h"
#include "NoteTransformActions.h"
#include "Piano.h"
#include "Song.h"
#include "SubWindow.h"
#include "Track.h"

// The strip's geometry - keyAreaTop(), keyAreaBottom(), yCoordOfKey(), getKey() - is private, and
// the key-strip regression reads it to know which rows are on screen. PianoRollBenchmarkTest reaches
// the roll's internals the same way.
#define private public
#include "PianoRoll.h"
#undef private

using namespace lmms;
using namespace lmms::gui;

namespace
{

constexpr int NoteCount = 2;
constexpr int StartVelocity = 100;

QAction* actionTitled(QWidget* window, const QString& text)
{
	for (QAction* action : window->findChildren<QAction*>())
	{
		if (action->text() == text) { return action; }
	}
	return nullptr;
}

std::vector<int> velocities(const MidiClip* clip)
{
	std::vector<int> out;
	for (const Note* note : clip->notes()) { out.push_back(static_cast<int>(note->getVolume())); }
	return out;
}

bool allAtStart(const MidiClip* clip)
{
	for (const int velocity : velocities(clip))
	{
		if (velocity != StartVelocity) { return false; }
	}
	return true;
}

void selectEveryNote(MidiClip* clip)
{
	for (Note* note : clip->notes()) { note->setSelected(true); }
}

// ---- the key strip's names (cluster gui-1202-session-notes-d-pr1, D-PR1) --------------------

//! The narrowest strip the roll draws (KEY_AREA_MIN_HEIGHT is ten rows of the default row height).
constexpr int TenRows = 10;
//! Eleven rows is the widest range that can still skip every C row; the narrowest strip is below it.
constexpr int WidestRangeWithoutC = 11;
//! A name's glyphs can reach a pixel or two below their own row, so rows this close to a named row
//! are not counted as "named too".
constexpr int RowsOfBleed = 2;

bool rangeHasC(const int lowKey, const int highKey)
{
	for (int key = lowKey; key <= highKey; ++key)
	{
		if (key % lmms::KeysPerOctave == 0) { return true; }
	}
	return false;
}

//! Pixels in @a band that differ from the colour filling most of it: a name's glyphs, and zero when
//! the rows painted none.
int inkPixels(const QImage& image, const QRect& band)
{
	if (band.isEmpty()) { return 0; }
	QHash<QRgb, int> counts;
	for (int y = band.top(); y <= band.bottom(); ++y)
	{
		for (int x = band.left(); x <= band.right(); ++x) { ++counts[image.pixel(x, y)]; }
	}
	QRgb dominant = 0;
	int most = 0;
	for (auto it = counts.cbegin(); it != counts.cend(); ++it)
	{
		if (it.value() > most) { most = it.value(); dominant = it.key(); }
	}
	int ink = 0;
	for (int y = band.top(); y <= band.bottom(); ++y)
	{
		for (int x = band.left(); x <= band.right(); ++x)
		{
			if (image.pixel(x, y) != dominant) { ++ink; }
		}
	}
	return ink;
}

// ---- the strip as paintEvent lays it out ------------------------------------------------
// The rows drawn are the keys [top - rows + 1, top], top being clamp(startKey + rows - 1, 0,
// NumKeys - 1), and row k's top is keyAreaTop() + (top - k) * row height. Reading the roll's own
// fields keeps the test independent of when the layout settles the strip's height.

int topKeyOf(const PianoRoll* roll)
{
	return std::clamp(roll->m_startKey + roll->m_pianoKeysVisible - 1, 0, lmms::NumKeys - 1);
}

int bottomKeyOf(const PianoRoll* roll) { return std::max(0, topKeyOf(roll) - roll->m_pianoKeysVisible + 1); }

int rowHeightOf(const PianoRoll* roll) { return roll->m_keyLineHeight; }

int rowTopOf(const PianoRoll* roll, const int key) { return roll->keyAreaTop() + (topKeyOf(roll) - key) * rowHeightOf(roll); }

int visibleRows(const PianoRoll* roll) { return roll->m_pianoKeysVisible; }

//! Where a name is painted across the strip: right of the black keys, inside the white key face,
//! which is where the roll right-aligns its names.
QRect nameColumn(const PianoRoll* roll)
{
	const int blackWidth = roll->property("blackKeyWidth").toInt();
	const int whiteWidth = roll->property("whiteKeyWidth").toInt();
	return QRect(blackWidth + 2, 0, whiteWidth - 4 - blackWidth - 2 + 1, roll->height());
}

//! One row of the strip, inside the row's own one-pixel outline: where @a key's name is painted.
QRect rowBand(const PianoRoll* roll, const int key)
{
	const QRect column = nameColumn(roll);
	return column.intersected(QRect(column.left(), rowTopOf(roll, key) + 1,
		column.width(), rowHeightOf(roll) - 2));
}

//! The strip below its first row. The widget draws its own corner mark - the ruler's first bar
//! number - over that row's right end, so a name is only ever measured from the second row down.
QRect stripBand(const PianoRoll* roll)
{
	const QRect column = nameColumn(roll);
	const int top = rowTopOf(roll, topKeyOf(roll) - 1) + 1;
	const int bottom = rowTopOf(roll, bottomKeyOf(roll)) + rowHeightOf(roll) - 2;
	return column.intersected(QRect(column.left(), top, column.width(), bottom - top + 1));
}

QScrollBar* verticalBar(const QWidget* roll)
{
	for (QScrollBar* bar : roll->findChildren<QScrollBar*>())
	{
		if (bar->orientation() == Qt::Vertical) { return bar; }
	}
	return nullptr;
}

//! The roll's frame: the first grab lets the paint settle the note area's height (paintEvent adjusts
//! it when the strip is not a whole number of rows), the second is measured.
QImage settledFrame(QWidget* roll)
{
	roll->grab();
	return roll->grab().toImage();
}

//! The highest white row on screen: the row the fix names when no row on screen names itself.
int referenceKeyOf(const PianoRoll* roll)
{
	const int top = topKeyOf(roll);
	return Piano::isWhiteKey(top) ? top : top - 1;
}

//! The first scroll position that shows a range without a C row whose highest white row is below the
//! first row, so the row the fix names is one the frame can be asked about.
bool scrollToRangeWithoutC(QScrollBar* bar, PianoRoll* roll, QImage& frame)
{
	for (int value = 0; value <= bar->maximum(); ++value)
	{
		bar->setValue(value);
		frame = settledFrame(roll);
		if (rangeHasC(bottomKeyOf(roll), topKeyOf(roll)) || Piano::isWhiteKey(topKeyOf(roll))) { continue; }
		return true;
	}
	return false;
}

//! The first scroll position that shows a C row below the first row: @a cKey is that row's key.
bool scrollToRangeWithC(QScrollBar* bar, PianoRoll* roll, QImage& frame, int& cKey)
{
	for (int value = 0; value <= bar->maximum(); ++value)
	{
		bar->setValue(value);
		frame = settledFrame(roll);
		cKey = topKeyOf(roll) - 1 - (topKeyOf(roll) - 1) % lmms::KeysPerOctave;
		if (cKey >= bottomKeyOf(roll) && cKey < topKeyOf(roll)) { return true; }
	}
	return false;
}

void setNoteLabels(const bool on)
{
	ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("printnotelabels"),
		QString::number(on ? 1 : 0));
}

//! Fixed colours make the pixels an oracle: white names on black key faces, so the roll's own black
//! one-pixel outlines leave no trace in a row. The selector is the meta-object name Qt matches -
//! lmms::gui::PianoRoll - and blackKeyWidth/whiteKeyWidth stay the theme's, so the column is where
//! the roll really paints a name.
QString pinnedKeyColours()
{
	return QStringLiteral(
		"lmms--gui--PianoRoll { background-color: #000000;"
		" qproperty-whiteKeyInactiveTextColor: #ffffff;"
		" qproperty-whiteKeyInactiveTextShadow: #ffffff;"
		" qproperty-whiteKeyActiveTextColor: #ffffff;"
		" qproperty-whiteKeyActiveTextShadow: #ffffff;"
		" qproperty-whiteKeyInactiveBackground: #000000;"
		" qproperty-whiteKeyActiveBackground: #000000;"
		" qproperty-whiteKeyDisabledBackground: #000000;"
		" qproperty-blackKeyInactiveBackground: #000000;"
		" qproperty-blackKeyActiveBackground: #000000;"
		" qproperty-blackKeyDisabledBackground: #000000; }");
}

} // namespace

class PianoRollUndoKeyTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		setNoteTransformPrompt({});
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init()
	{
		Engine::getSong()->clearProject();
		m_track = Track::create(Track::Type::Instrument, Engine::getSong());
		QVERIFY(m_track != nullptr);
		m_clip = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(0)));
		QVERIFY(m_clip != nullptr);
		for (int i = 0; i < NoteCount; ++i) { m_clip->addNote(Note(TimePos(24), TimePos(i * 48), 60 + i, StartVelocity), false); }

		getGUI()->mainWindow()->show();
		QVERIFY(QTest::qWaitForWindowExposed(getGUI()->mainWindow()));
		m_window = getGUI()->pianoRoll();
		m_window->setCurrentMidiClip(m_clip);
		m_window->parentWidget()->show();
		m_window->show();
		QVERIFY(QTest::qWaitForWindowExposed(getGUI()->mainWindow()));
		m_frame = qobject_cast<SubWindow*>(m_window->parentWidget());
		setNoteLabels(false);
	}

	void cleanup()
	{
		setNoteTransformPrompt({});
		if (m_frame != nullptr && m_frame->isDetached()) { m_frame->setDetached(false); }
		m_frame = nullptr;
		if (m_window != nullptr) { m_window->setStyleSheet(QString()); }
		m_window->setCurrentMidiClip(nullptr);
		m_window = nullptr;
		Engine::getSong()->clearProject();
		m_track = nullptr;
		m_clip = nullptr;
	}

	void ctrlZWithThePianoRollActiveRestoresRandomizedVelocities()
	{
		QVERIFY(allAtStart(m_clip));
		setNoteTransformPrompt([](const QString&, const QString&, double, double, double, int) { return 0.5; });
		selectEveryNote(m_clip);
		QAction* randomize = actionTitled(m_window, QObject::tr("Randomize velocities..."));
		QVERIFY(randomize != nullptr);
		randomize->trigger();
		QVERIFY2(!allAtStart(m_clip), "Randomize velocities changed no velocity");

		QVERIFY(pressCtrlZIn(m_window));

		QTRY_VERIFY2(allAtStart(m_clip), "Ctrl+Z left the randomized velocities applied");
	}

	//! The sweep's setup: the classic roll popped out into its own top-level window, the Ctrl+Z typed there.
	void ctrlZInADetachedPianoRollWindowRestoresRandomizedVelocities()
	{
		auto* frame = qobject_cast<SubWindow*>(m_window->parentWidget());
		QVERIFY(frame != nullptr);
		getGUI()->noteEditor()->setClip(m_clip);  // the docked Note Editor shows the same clip, as in the sweep
		frame->setDetached(true);
		m_window->show();
		QVERIFY(QTest::qWaitForWindowExposed(m_window));
		QVERIFY(m_window->isWindow());
		setNoteTransformPrompt([](const QString&, const QString&, double, double, double, int) { return 0.5; });
		selectEveryNote(m_clip);
		QAction* randomize = actionTitled(m_window, QObject::tr("Randomize velocities..."));
		QVERIFY(randomize != nullptr);
		randomize->trigger();
		QVERIFY2(!allAtStart(m_clip), "Randomize velocities changed no velocity");

		QVERIFY(pressCtrlZIn(m_window));

		QTRY_VERIFY2(allAtStart(m_clip), "Ctrl+Z in the detached piano roll left the randomized velocities applied");
	}


private slots:
	//! The regression: a range whose rows hold no C row carries a pitch name, and only one.
	void aRangeWithoutACRowStillNamesAKey()
	{
		PianoRoll* roll = shortRollWindow();
		QVERIFY2(roll != nullptr, "could not put the classic piano roll in a short, detached window");
		QScrollBar* bar = verticalBar(roll);
		QVERIFY(bar != nullptr);
		requireShortStrip(roll, bar);

		QImage frame;
		QVERIFY2(scrollToRangeWithoutC(bar, roll, frame), "no scroll position shows a C-free range of rows");
		const int top = topKeyOf(roll);
		const int bottom = bottomKeyOf(roll);
		QVERIFY2(inkPixels(frame, stripBand(roll)) > 0,
			qPrintable(QStringLiteral("no pitch name for keys %1..%2, which hold no C").arg(bottom).arg(top)));

		const int reference = referenceKeyOf(roll);
		QVERIFY2(inkPixels(frame, rowBand(roll, reference)) > 0,
			qPrintable(QStringLiteral("the highest white row (key %1) carries no name").arg(reference)));
		for (int key = reference - RowsOfBleed; key > bottom; --key)
		{
			if (!Piano::isWhiteKey(key)) { continue; }
			QVERIFY2(inkPixels(frame, rowBand(roll, key)) == 0,
				qPrintable(QStringLiteral("row key %1 is named too: one reference name, not a wall of text").arg(key)));
		}
	}

	//! Every scroll position whose reference row the frame can be asked about, not just the first.
	void everyScrollPositionNamesAKey()
	{
		PianoRoll* roll = shortRollWindow();
		QVERIFY2(roll != nullptr, "could not put the classic piano roll in a short, detached window");
		QScrollBar* bar = verticalBar(roll);
		QVERIFY(bar != nullptr);
		requireShortStrip(roll, bar);
		int nameless = 0;
		for (int value = 0; value <= bar->maximum(); ++value)
		{
			bar->setValue(value);
			const QImage frame = settledFrame(roll);
			const int top = topKeyOf(roll);
			const int bottom = bottomKeyOf(roll);
			if (rangeHasC(bottom, top) || Piano::isWhiteKey(top)) { continue; }
			++nameless;
			QVERIFY2(inkPixels(frame, stripBand(roll)) > 0,
				qPrintable(QStringLiteral("scroll %1 (keys %2..%3) names no key").arg(value).arg(bottom).arg(top)));
		}
		QVERIFY2(nameless > 0, "no scroll position shows a C-free range: the case under test never ran");
	}

	//! The control: a C row below the first row is named by the roll's own rule, so the detector reads
	//! a drawn name.
	void aCRowIsNamedWithoutTheSetting()
	{
		PianoRoll* roll = shortRollWindow();
		QVERIFY2(roll != nullptr, "could not put the classic piano roll in a short, detached window");
		QScrollBar* bar = verticalBar(roll);
		QVERIFY(bar != nullptr);
		requireShortStrip(roll, bar);
		QImage frame;
		int cKey = -1;
		QVERIFY2(scrollToRangeWithC(bar, roll, frame, cKey), "no scroll position shows a C row below the first row");
		QVERIFY2(inkPixels(frame, rowBand(roll, cKey)) > 0,
			qPrintable(QStringLiteral("the C row of key %1 carries no name").arg(cKey)));
	}

	//! With the setting on, every white row is named: the fix neither replaces nor hides that.
	void noteLabelsOnNameEveryWhiteRow()
	{
		PianoRoll* roll = shortRollWindow();
		QVERIFY2(roll != nullptr, "could not put the classic piano roll in a short, detached window");
		QScrollBar* bar = verticalBar(roll);
		QVERIFY(bar != nullptr);
		requireShortStrip(roll, bar);
		setNoteLabels(true);
		QImage frame;
		QVERIFY2(scrollToRangeWithoutC(bar, roll, frame), "no scroll position shows a C-free range of rows");
		int named = 0;
		for (int key = bottomKeyOf(roll); key <= topKeyOf(roll); ++key)
		{
			if (Piano::isWhiteKey(key) && inkPixels(frame, rowBand(roll, key)) > 0) { ++named; }
		}
		QVERIFY2(named > 1, qPrintable(QStringLiteral("only %1 row(s) named with the setting on").arg(named)));
	}

private:
	//! The roll in its own short window: below about 230 px the strip keeps its ten-row minimum, so
	//! a scroll position can show a range that skips every C row.
	PianoRoll* shortRollWindow()
	{
		if (m_frame == nullptr) { return nullptr; }
		m_frame->setDetached(true);
		m_window->setStyleSheet(pinnedKeyColours());
		m_window->resize(720, 260);
		m_window->show();
		if (!QTest::qWaitForWindowExposed(m_window)) { return nullptr; }
		PianoRoll* roll = m_window->findChild<PianoRoll*>();
		if (roll == nullptr) { return nullptr; }
		// Ten whole rows - the narrowest strip the roll draws - at the note area's own height, so the
		// first paint has nothing to correct and the scrollbar's range matches the rows it draws.
		const int notesArea = roll->height() - roll->keyAreaBottom();  // bottom margin + note area
		const int wanted = roll->keyAreaTop() + TenRows * rowHeightOf(roll) + notesArea;
		m_window->resize(m_window->width(), m_window->height() + wanted - roll->height());
		settledFrame(roll);
		// Shrink until the strip is the ten rows the roll draws smallest; three steps are plenty.
		for (int attempt = 0; attempt < 3 && visibleRows(roll) > TenRows; ++attempt)
		{
			m_window->resize(m_window->width(),
				m_window->height() - (visibleRows(roll) - TenRows) * rowHeightOf(roll));
			settledFrame(roll);
		}
		return roll;
	}

	//! The state under test: the ten whole rows the roll draws smallest, all of them inside the strip
	//! (a strip shorter than its rows would clip the lowest ones away).
	void requireShortStrip(PianoRoll* roll, QScrollBar* bar)
	{
		QCOMPARE(visibleRows(roll), TenRows);
		QVERIFY(bar->maximum() > 0);
		QVERIFY2(roll->keyAreaBottom() - roll->keyAreaTop() >= visibleRows(roll) * rowHeightOf(roll),
			qPrintable(QStringLiteral("the strip is %1 px for %2 rows of %3 px")
				.arg(roll->keyAreaBottom() - roll->keyAreaTop()).arg(visibleRows(roll)).arg(rowHeightOf(roll))));
	}

	//! Delivers Ctrl+Z to @a target's own window, as a typed key does. False if the window cannot be driven.
	bool pressCtrlZIn(QWidget* target)
	{
		QWidget* window = target->window();
		window->raise();
		window->activateWindow();
		if (!QTest::qWaitForWindowActive(window)) { return false; }
		QApplication::setActiveWindow(window);
		target->setFocus();
		QWindow* keyWindow = window->windowHandle();
		if (keyWindow == nullptr) { return false; }
		QTest::keyClick(keyWindow, Qt::Key_Z, Qt::ControlModifier);
		return true;
	}

	QTemporaryDir m_home;
	Track* m_track = nullptr;
	MidiClip* m_clip = nullptr;
	PianoRollWindow* m_window = nullptr;
	SubWindow* m_frame = nullptr;
};

QTEST_MAIN(PianoRollUndoKeyTest)
#include "PianoRollUndoKeyTest.moc"
