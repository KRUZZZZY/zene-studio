/*
 * InputChannelMetersTest.cpp - the Input Meters window's captions are painted inside the room the row leaves them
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

/*! gui-1203 session-c-mixer-input-meters, V01: the Input Meters window (Mixer View > Input Meters...) paints each
 *  bar's caption inside the room its column leaves it. The finding: the armed track's caption was elided to 66 px
 *  (BarWidth * 3) and then drawn into the 28 px column (BarWidth + Gap), so the window cut "Sample - In 3" to
 *  "ampl." while 170 px of the row sat empty. Needs the real application: the window is opened from the menu
 *  entry, and the armed route is the recorder's own. */

#include <QtTest>

#include <QApplication>
#include <QFontMetrics>
#include <QImage>
#include <QMenu>
#include <QTemporaryDir>

#include <cmath>

#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "DesignTokens.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "InputChannelMeters.h"
#include "MainWindow.h"
#include "MenuTestSupport.h"
#include "Mixer.h"
#include "MultiTrackRecorder.h"
#include "ShellCommandMenus.h"
#include "Song.h"
#include "Track.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

QString ch(int index) { return control::channelIdOf(Engine::mixer()->mixerChannel(index)); }

//! The band the armed row's captions are painted in. The paint gives that row's bar 4 px under the row's top
//! (height() / 2) and leaves 26 px under the bar, so a caption's 20 px are the window's last 21 rows.
QRect armedCaptionBand(const QWidget& window) { return QRect(0, window.height() - 21, window.width(), 20); }

//! The armed row itself: where its empty-state line is painted when no track is armed.
QRect armedRowBand(const QWidget& window)
{
	const int half = window.height() / 2;
	return QRect(0, half, window.width(), window.height() - half);
}

//! The bound of every pixel of @a band that is not the panel behind the captions; a null rect when the band is blank.
QRect captionInk(const QImage& image, const QRect& band)
{
	const QColor& background = tokens::palette().panel;
	QRect ink;
	for (int y = band.top(); y <= band.bottom(); ++y)
	{
		for (int x = band.left(); x <= band.right(); ++x)
		{
			const QColor pixel = image.pixelColor(x, y);
			const int difference = std::abs(pixel.red() - background.red()) + std::abs(pixel.green() - background.green())
				+ std::abs(pixel.blue() - background.blue());
			if (difference <= 24) { continue; }
			ink = ink.isNull() ? QRect(x, y, 1, 1) : ink.united(QRect(x, y, 1, 1));
		}
	}
	return ink;
}

//! The Input Meters window as a person sees it, for the proof of the finding: INPUT_METERS_PROOF_PNG names the file
//! and the product's own window.screenshot renders the window it has in front; nothing is written when it is unset.
bool saveInputMetersProof(QWidget* window)
{
	const QString path = qEnvironmentVariable("INPUT_METERS_PROOF_PNG");
	if (path.isEmpty()) { return true; }
	window->activateWindow();
	QApplication::processEvents();
	if (QApplication::activeWindow() == window)
	{
		const ControlResult taken = ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
		if (taken.ok)
		{
			qInfo() << "captured the Input Meters window with window.screenshot, window=active:" << path;
			return true;
		}
	}
	qInfo() << "captured the Input Meters window with its own grab() (no active window on this platform):" << path;
	return window->grab().save(path, "PNG");
}

} // namespace

class InputChannelMetersTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		ControlRegistry::setReady(true);
		getGUI()->mainWindow()->show();
		while (Engine::mixer()->numChannels() < 2) { Engine::mixer()->createChannel(); }
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void theCaptionsAreNotClipped()
	{
		QMenu menu;
		ShellCommandMenus::populateChannel(&menu, ch(1));
		QAction* open = test::menuAction(&menu, {QStringLiteral("Mixer View"), QStringLiteral("Input Meters...")});
		QVERIFY(open != nullptr);
		open->trigger();
		InputChannelMeters* window = openInputMeters();
		QVERIFY(window != nullptr && window->isVisible());
		window->resize(200, 260);  // the patrol's window: the dialog's own minimum
		QCOMPARE(window->size(), QSize(200, 260));
		MultiTrackRecorder& recorder = Engine::audioEngine()->recorder();
		recorder.setInputChannelCapacity(4);
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("sample")}}).ok);
		QVERIFY(!Engine::getSong()->tracks().empty());
		Track* track = Engine::getSong()->tracks().at(0);  // the route the recorder's track 0 reads below
		QVERIFY(track != nullptr);
		const QString original = track->name();
		track->setName(QStringLiteral("Sample"));  // the finding's armed track
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QVERIFY(recorder.track(0).arm(dir.filePath(QStringLiteral("input-meters.wav")).toStdString(),
			static_cast<int>(Engine::audioEngine()->outputSampleRate()), 2));
		window->poll();
		QCOMPARE(static_cast<int>(window->armed().size()), 1);
		const QString label = window->armed()[0].label;
		QVERIFY2(label.startsWith(QStringLiteral("Sample - In ")), qPrintable(label));
		const QFontMetrics metrics(tokens::font(tokens::TextRole::Caption));
		const int advance = metrics.horizontalAdvance(label);
		// A lone armed track has the whole width beside its column: the label fits, so it must be painted whole.
		QVERIFY2(advance <= window->width() - 8, qPrintable(QStringLiteral("\"%1\" is %2 px, wider than the row").arg(label).arg(advance)));
		const QRect ink = captionInk(window->grab().toImage(), armedCaptionBand(*window));
		QVERIFY2(!ink.isEmpty(), "the armed row painted no caption");
		QVERIFY2(ink.width() + 8 >= advance,
			qPrintable(QStringLiteral("\"%1\" is %2 px and the window paints %3 px of it").arg(label).arg(advance).arg(ink.width())));
		QVERIFY2(saveInputMetersProof(window), "the proof capture of the Input Meters window failed");
		// Wider: the caption keeps its place under its bar and is still painted whole.
		window->resize(420, 300);
		QCOMPARE(window->size(), QSize(420, 300));
		const QRect wide = captionInk(window->grab().toImage(), armedCaptionBand(*window));
		QVERIFY2(wide.width() + 8 >= advance,
			qPrintable(QStringLiteral("in 420 px \"%1\" is painted %2 px of its %3 px").arg(label).arg(wide.width()).arg(advance)));
		QVERIFY(wide.left() >= 0 && wide.right() < window->width());
		// Exhaustion: with nothing armed the row says so, inside the window.
		recorder.track(0).disarm();
		window->poll();
		QVERIFY(window->armed().empty());
		const QRect empty = captionInk(window->grab().toImage(), armedRowBand(*window));
		QVERIFY2(!empty.isEmpty(), "the armed row painted nothing when no track is armed");
		QVERIFY(empty.left() >= 0 && empty.right() < window->width());
		track->setName(original);
		window->close();
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(InputChannelMetersTest)
#include "InputChannelMetersTest.moc"
