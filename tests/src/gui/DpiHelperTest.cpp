/*
 * DpiHelperTest.cpp - widget geometry sizes stay in logical pixels at a scaled display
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

/*! Cluster 5054: widget geometry is already in device-independent pixels, so
 *  scaling a design size by the screen device-pixel ratio before handing it
 *  to a geometry API applies the display scale twice - at QT_SCALE_FACTOR=2
 *  a 20 px widget is laid out at 40 logical px and rendered at 80 physical px.
 *  This test is registered with QT_SCALE_FACTOR=2 (tests/CMakeLists.txt) so
 *  the primary screen reports a 2.0 device pixel ratio offscreen. */

#include <QtTest>

#include <QJsonObject>
#include <QTemporaryDir>
#include <QWidget>

#include "ComboBox.h"
#include "ControlRegistry.h"
#include "DpiHelper.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "MainWindow.h"
#include "Song.h"
#include "SongEditor.h"
#include "TimeLineWidget.h"
#include "Track.h"
#include "TrackContainerView.h"
#include "TrackView.h"
#include "GuiTestApplication.h"

using namespace lmms;
using namespace lmms::gui;

class DpiHelperTest : public QObject
{
	Q_OBJECT

private slots:
	// The real GuiApplication: TrackView/ComboBox need the engine journal, and
	// the ruler/track-row heights below are measured on the shipped widgets.
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		ControlRegistry::setReady(true);
		getGUI()->mainWindow()->show();
		QVERIFY(QTest::qWaitForWindowExposed(getGUI()->mainWindow()));
		QTest::qWait(50);  // the shell's singleShot pass
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void scaledScreenIsReallyScaled()
	{
		const auto* screen = QGuiApplication::primaryScreen();
		QVERIFY(screen != nullptr);
		QVERIFY2(screen->devicePixelRatio() >= 1.99,
			qPrintable(QStringLiteral("the test screen reports a device pixel ratio of %1")
				.arg(screen->devicePixelRatio())));
	}

	void scaledPixelsKeepsLogicalSize()
	{
		QCOMPARE(scaledPixels(20), 20);
		QCOMPARE(scaledPixels(lmms::DEFAULT_TRACK_HEIGHT), lmms::DEFAULT_TRACK_HEIGHT);
		QCOMPARE(scaledPixels(32), 32);
		QCOMPARE(scaledPixels(ComboBox::DEFAULT_HEIGHT), ComboBox::DEFAULT_HEIGHT);
	}

	void unscaledPixelsKeepsLogicalSize()
	{
		QCOMPARE(unscaledPixels(20), 20);
		QCOMPARE(unscaledPixels(scaledPixels(20)), 20);
	}

	void widgetGeometryStaysLogical()
	{
		QWidget probe;
		probe.setFixedHeight(scaledPixels(20));
		QCOMPARE(probe.height(), 20);

		ComboBox combo;
		QCOMPARE(combo.height(), ComboBox::DEFAULT_HEIGHT);
	}

	// The shipped widgets, at the 2x display this test runs under: the arranger
	// ruler's style-sheet minimum, a track row, its summed height and the
	// ComboBox must all stay at their logical (design) sizes.
	void shippedWidgetsStayLogicalAt2x()
	{
		SongEditor* editor = getGUI()->songEditor()->m_editor;
		QVERIFY(editor != nullptr);
		editor->parentWidget()->show();
		QCoreApplication::processEvents();

		TimeLineWidget* ruler = editor->timeLine();
		QVERIFY(ruler != nullptr);
		QVERIFY(ruler->isVisible());
		QCOMPARE(ruler->minimumHeight(), 32);
		QVERIFY2(ruler->height() >= 32,
			qPrintable(QStringLiteral("the ruler has %1 px of layout height").arg(ruler->height())));

		Track* track = Track::create(Track::Type::Instrument, Engine::getSong());
		QCoreApplication::processEvents();

		TrackView* view = nullptr;
		for (TrackView* candidate : editor->trackViews())
		{
			if (candidate->getTrack() == track) { view = candidate; }
		}
		QVERIFY(view != nullptr);

		const int lane = trackLaneHeight();
		QCOMPARE(view->height(), std::max(track->getHeight(), lane));
		QCOMPARE(editor->totalHeightOfTracks(),
			static_cast<unsigned int>(track->getHeight() + view->spacerPixels()));

		// The product's own screenshot of the shell now up (window=active);
		// offscreen keeps no active-window bookkeeping, so fall back to the
		// window's own grab() only when the command named another window.
		const QString dir = qEnvironmentVariable("ZENE_EVIDENCE_DIR");
		if (!dir.isEmpty())
		{
			const QString path = dir + QStringLiteral("/dpi-helper-shell.png");
			MainWindow* win = getGUI()->mainWindow();
			win->activateWindow();
			QCoreApplication::processEvents();
			const ControlResult taken = ControlRegistry::instance()->invoke(
				QStringLiteral("window.screenshot"),
				{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
			const QSize shot(taken.result.value(QStringLiteral("width")).toInt(),
				taken.result.value(QStringLiteral("height")).toInt());
			// At a scaled display the grab is in physical pixels (logical size
			// times the device pixel ratio), so compare against that.
			const qreal dpr = win->devicePixelRatioF();
			const QSize expected(qRound(win->width() * dpr), qRound(win->height() * dpr));
			if (taken.ok && shot == expected)
			{
				qInfo() << "captured the shell with window.screenshot window=active:" << path;
			}
			else
			{
				qInfo() << "captured the shell with its own grab() (no active window):" << path;
				QVERIFY(win->grab().save(path, "PNG"));
			}
		}
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(DpiHelperTest)
#include "DpiHelperTest.moc"
