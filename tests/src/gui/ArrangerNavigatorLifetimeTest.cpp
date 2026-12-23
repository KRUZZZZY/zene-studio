/*
 * ArrangerNavigatorLifetimeTest.cpp - the navigator strip's timer and the engine's lifetime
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

/*! Cluster new-p15-250: the strip under the arranger keeps a 500 ms timer that re-reads the song, because
 *  clips come and go without a signal it could follow. The strip outlives the engine - main.cpp deletes the
 *  application before the engine, and every GUI test destroys the engine under a live window - and the tick
 *  after Engine::destroy() reached the null it leaves in Engine::getSong() through follow() -> spanTicks() ->
 *  Engine::getSong()->length(), a null dereference (SEGV at song offset m_length). A tick with a song behind it
 *  still re-reads it; a tick without one stops the timer instead of reaching for the song. Each tick is
 *  delivered as the product's own timer event, so nothing here waits on a clock. */

#include <QtTest>

#include <QAbstractSlider>
#include <QDir>
#include <QImage>
#include <QFont>
#include <QJsonObject>
#include <QPainter>
#include <QTemporaryDir>
#include <QTimer>
#include <QTimerEvent>
#include <QToolBar>

#include "ArrangerNavigator.h"
#include "Clip.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "DesignTokens.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "Song.h"
#include "SongEditor.h"
#include "Track.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

constexpr tick_t Bar = 192;

//! The strip under the arranger, once installArrangerNavigator() has put it there.
QAbstractSlider* strip()
{
	QToolBar* bar = getGUI()->songEditor()->findChild<QToolBar*>(QStringLiteral("arrangerNavigator"));
	return bar != nullptr ? bar->findChild<QAbstractSlider*>() : nullptr;
}

//! One turn of the strip's own timer, delivered where Qt's dispatcher delivers it: no clock, no sleep, no race.
void tick(QTimer* timer)
{
	QTimerEvent event(timer->timerId());
	QCoreApplication::sendEvent(timer, &event);
}

/*! What the strip drew on top of its own panel fill: everything it paints comes after `p.fillRect(rect(),
 *  tokens::palette().panel)`, so a strip with nothing to show is exactly that colour everywhere. */
int painted(const QImage& image)
{
	const QColor panel = tokens::palette().panel;
	int count = 0;
	for (int y = 0; y < image.height(); ++y)
	{
		for (int x = 0; x < image.width(); ++x) { if (image.pixelColor(x, y) != panel) { ++count; } }
	}
	return count;
}

//! Keep a picture of the strip where the harness was told to put one (ZENE_NAVIGATOR_CAPTURE_DIR), for the record.
void capture(const QImage& image, const QString& name)
{
	const QString dir = qEnvironmentVariable("ZENE_NAVIGATOR_CAPTURE_DIR");
	if (dir.isEmpty()) { return; }
	const QString path = QDir(dir).filePath(name + QStringLiteral(".png"));
	qInfo() << "strip capture:" << path << "saved:" << image.save(path) << "size:" << image.size();
}

//! One row of the lifecycle sheet: a picture of the strip and the state it was taken in.
struct SheetRow
{
	const QImage* image;
	QString label;
};

/*! The three pictures the test took, stacked under the state each was taken in, so that one file shows the whole
 *  lifecycle the finding is about: the strip following a song, the strip driven by a click, and the strip after
 *  Engine::destroy() with its timer stopped. @a timerStillRunning is read from the strip, not assumed. */
void lifecycleSheet(const QImage& withSong, const QImage& driven, const QImage& afterDestroy, bool timerStillRunning)
{
	const QString dir = qEnvironmentVariable("ZENE_NAVIGATOR_CAPTURE_DIR");
	if (dir.isEmpty()) { return; }
	const SheetRow rows[] = {
		{&withSong, QStringLiteral("1. the strip with a song: it draws the clips and the viewport box")},
		{&driven, QStringLiteral("2. after QTest::mouseClick() in the strip: the arranger scrolled, the box moved")},
		{&afterDestroy,
			QStringLiteral("3. after Engine::destroy() and one timer tick: nothing left to draw; timer running = %1")
				.arg(timerStillRunning ? QStringLiteral("true") : QStringLiteral("false"))},
	};
	constexpr int LabelHeight = 24;
	int height = 0;
	for (const SheetRow& row : rows) { height += LabelHeight + row.image->height(); }
	QImage sheet(withSong.width(), height, QImage::Format_ARGB32);
	sheet.fill(tokens::palette().base);
	QPainter painter(&sheet);
	QFont font = painter.font();
	font.setPixelSize(12);
	painter.setFont(font);
	int y = 0;
	for (const SheetRow& row : rows)
	{
		painter.fillRect(QRect(0, y, sheet.width(), LabelHeight), tokens::palette().raised);
		painter.setPen(tokens::palette().text);
		painter.drawText(QRect(6, y, sheet.width() - 12, LabelHeight), Qt::AlignLeft | Qt::AlignVCenter, row.label);
		y += LabelHeight;
		painter.drawImage(0, y, *row.image);
		y += row.image->height();
	}
	painter.end();
	const QString path = QDir(dir).filePath(QStringLiteral("strip-lifecycle.png"));
	qInfo() << "strip capture:" << path << "saved:" << sheet.save(path) << "size:" << sheet.size();
}

} // namespace

class ArrangerNavigatorLifetimeTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		ControlRegistry::setReady(true);
		getGUI()->mainWindow()->show();
		getGUI()->songEditor()->parentWidget()->show();
		installArrangerNavigator(getGUI()->songEditor());
		QCoreApplication::processEvents();
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		// The engine-lifetime case takes the engine down itself; a second destroy would dereference the
		// pointers the first one cleared.
		if (!m_engineGone) { Engine::destroy(); }
	}

	void init()
	{
		Engine::getSong()->clearProject();
		QCoreApplication::processEvents();
		addClip(0, 4 * Bar);
		QVERIFY(run(QStringLiteral("arrangement.navigator"), {{QStringLiteral("visible"), true}}).ok);
		QVERIFY(run(QStringLiteral("arrangement.scroll"), {{QStringLiteral("position"), 0}}).ok);
		QCoreApplication::processEvents();
		// The window's own layout pass does not run in this harness (the strip arrives 0 x 0), so the test gives
		// it the size the window would: a strip's width and the minimum height it sets for itself.
		QAbstractSlider* nav = strip();
		QVERIFY(nav != nullptr);
		nav->resize(600, nav->minimumHeight());
	}

	//! With a song behind it, a tick picks up what no signal reports: a clip arriving past the song's end.
	void eachTimerTickReadsTheSongAgain()
	{
		QAbstractSlider* nav = strip();
		QVERIFY(nav != nullptr);
		QTimer* timer = nav->findChild<QTimer*>();
		QVERIFY2(timer != nullptr, "the strip follows the song with no timer");
		QVERIFY2(timer->isActive(), "the strip's timer is not running while there is a song");

		addClip(60 * Bar, 4 * Bar);
		const QString shown = QStringLiteral(" of %1").arg(Engine::getSong()->length());
		QVERIFY2(!nav->accessibleDescription().contains(shown), "something other than the tick reached the strip");
		tick(timer);
		QVERIFY2(nav->accessibleDescription().contains(shown), qPrintable(nav->accessibleDescription()));
	}

	//! Engine::destroy() leaves Engine::getSong() null and the strip alive: the next tick must not read it.
	/*! Before the fix this tick called follow() -> spanTicks() -> Engine::getSong()->length() on the null the
	 *  destroy left behind and the process died with SIGSEGV. It also keeps three pictures of the strip where
	 *  ZENE_NAVIGATOR_CAPTURE_DIR points: with the song, after a click in it, and after the engine is gone - the
	 *  last one blank, because the strip has nothing left to draw. It leaves the process without an engine, so it
	 *  is the last slot. */
	void theStripGoesInertWhenTheEngineIsGone()
	{
		QAbstractSlider* nav = strip();
		QVERIFY(nav != nullptr);
		QTimer* timer = nav->findChild<QTimer*>();
		QVERIFY2(timer != nullptr, "the strip follows the song with no timer");
		QVERIFY2(timer->isActive(), "the strip's timer is not running while there is a song");

		// A song wider than the view, so a click in the strip really scrolls the arranger it mirrors.
		addClip(30 * Bar, 4 * Bar);
		QCoreApplication::processEvents();
		const QImage drawn = nav->grab().toImage();
		capture(drawn, QStringLiteral("strip-with-the-song"));
		QVERIFY2(painted(drawn) > 0, "the strip drew nothing over its panel while there was a song");

		// Driven: a click in the strip centres the arranger there, and the viewport it outlines moves.
		QTest::mouseClick(nav, Qt::LeftButton, Qt::NoModifier, QPoint(nav->width() * 3 / 4, nav->height() / 2));
		QCoreApplication::processEvents();
		const QImage scrolled = nav->grab().toImage();
		capture(scrolled, QStringLiteral("strip-after-a-click"));
		QVERIFY2(scrolled != drawn, "a click in the strip did not move the view it outlines");

		// Nothing paints once the song is gone: every viewport still up would read it.
		getGUI()->mainWindow()->hide();
		getGUI()->songEditor()->parentWidget()->hide();
		QCoreApplication::processEvents();

		Engine::destroy();
		m_engineGone = true;
		QVERIFY(Engine::getSong() == nullptr);

		tick(timer);  // one turn of the strip's own timer

		QVERIFY2(!timer->isActive(), "the strip kept following a song that is gone");

		// The same strip after the destroy: its own panel and nothing else, because there is no song to draw.
		const QImage blank = nav->grab().toImage();
		capture(blank, QStringLiteral("strip-after-the-engine-was-destroyed"));
		QCOMPARE(painted(blank), 0);
		QVERIFY2(blank != drawn, "the strip looks the same with and without a song behind it");

		lifecycleSheet(drawn, scrolled, blank, timer->isActive());
	}

private:
	//! One more track carrying one clip, so the song's length moves without any signal reaching the strip.
	void addClip(tick_t start, tick_t length)
	{
		Track* track = Track::create(Track::Type::Instrument, Engine::getSong());
		Clip* clip = track->createClip(TimePos(start));
		clip->changeLength(TimePos(length));
		clip->setAutoResize(false);
	}

	static ControlResult run(const QString& id, const QJsonObject& args = {})
	{
		return ControlRegistry::instance()->invoke(id, args);
	}

	QTemporaryDir m_home;
	bool m_engineGone = false;
};

QTEST_MAIN(ArrangerNavigatorLifetimeTest)
#include "ArrangerNavigatorLifetimeTest.moc"
