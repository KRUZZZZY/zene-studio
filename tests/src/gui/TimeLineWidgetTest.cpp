/*
 * TimeLineWidgetTest.cpp - paint regressions for the timeline ruler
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

#include <cstdio>

#include <QtTest>

#include <QApplication>
#include <QImage>
#include <QProcess>

#include "Engine.h"
#include "Song.h"
#include "TimeLineWidget.h"
#include "Timeline.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

void paintWithPixelsPerBar(float ppb)
{
	TimeLineWidget ruler(0, 0, ppb,
		Engine::getSong()->getTimeline(Song::PlayMode::Song), TimePos(0), nullptr);
	ruler.resize(320, 24);
	QImage image(ruler.size(), QImage::Format_ARGB32);
	ruler.render(&image);
}

void paintAfterValidPixelsPerBar(float ppb)
{
	TimeLineWidget ruler(0, 0, 16.f,
		Engine::getSong()->getTimeline(Song::PlayMode::Song), TimePos(0), nullptr);
	ruler.setPixelsPerBar(ppb);
	ruler.resize(320, 24);
	QImage image(ruler.size(), QImage::Format_ARGB32);
	ruler.render(&image);
}

int oneBarSpacing(const TimeLineWidget& ruler)
{
	return ruler.markerX(TimePos(TimePos::ticksPerBar())) - ruler.markerX(TimePos(0));
}

// Widget-level capture for the GUI proof: a valid 16 px/bar ruler is given a
// sub-1 scale through the widget's own setter, the one-bar markerX spacing is
// printed before/after (it must not change), and the ruler is rendered after
// the rejected call. The shipped zoom UI cannot reach < 1 px/bar (SongEditor
// clamps to >= 4), so this drives the widget entry point directly.
int captureSubPpbRejected(const char* path)
{
	TimeLineWidget ruler(0, 0, 16.f,
		Engine::getSong()->getTimeline(Song::PlayMode::Song), TimePos(0), nullptr);
	ruler.resize(640, 48);
	const int before = oneBarSpacing(ruler);
	ruler.setPixelsPerBar(0.5f);
	const int after = oneBarSpacing(ruler);
	std::printf("spacing before setPixelsPerBar(0.5f): %d px/bar\n", before);
	std::printf("spacing after setPixelsPerBar(0.5f): %d px/bar\n", after);
	if (before != 16 || after != before)
	{
		std::fprintf(stderr, "sub-1 scale was not rejected: before=%d after=%d\n", before, after);
		return 1;
	}
	QImage image(ruler.size(), QImage::Format_ARGB32);
	ruler.render(&image);
	if (!image.save(path, "PNG"))
	{
		std::fprintf(stderr, "could not save capture to %s\n", path);
		return 1;
	}
	std::printf("saved capture to %s\n", path);
	return 0;
}

void runChildAndExpectExit(const char* mode, const char* what)
{
	QProcess painter;
	painter.start(QCoreApplication::applicationFilePath(), {QString::fromLatin1(mode)});
	QVERIFY2(painter.waitForStarted(5000), qPrintable(painter.errorString()));

	// The child boots the full Engine before painting (several seconds on a
	// loaded box); the bound only has to turn a hang/crash into a failure,
	// so it is generous. The fixed paint itself is milliseconds.
	const bool finished = painter.waitForFinished(60000);
	if (!finished)
	{
		painter.kill();
		painter.waitForFinished();
	}
	QVERIFY2(finished, what);
	QCOMPARE(painter.exitStatus(), QProcess::NormalExit);
	QCOMPARE(painter.exitCode(), 0);
}

} // namespace

class TimeLineWidgetTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase() { Engine::init(true); }
	void cleanupTestCase() { Engine::destroy(); }

	void subOnePixelPerBarDoesNotCrashPainting()
	{
		runChildAndExpectExit("--paint-half-ppb",
			"painting with 0.5 pixels per bar did not finish");
	}

	void nonPositivePixelsPerBarDoesNotCrashOrHangPainting()
	{
		runChildAndExpectExit("--paint-zero-ppb-after-valid",
			"painting after setPixelsPerBar(0) did not finish");
	}

	void barLinesAlignWithMarkerX()
	{
		// markerX is the position markerX-driven features (loop brace, playhead)
		// sit at; the paint loop's first bar line is computed to land on the
		// same grid. Pin the shipped minimum zoom: one bar is 4 px in, the
		// same invariant ArrangerTimelineTestParts1.h:318 checks via the
		// arrangement.zoom command. The sub-1 guard must not change it.
		TimeLineWidget ruler(0, 0, 4.f,
			Engine::getSong()->getTimeline(Song::PlayMode::Song), TimePos(0), nullptr);
		QCOMPARE(ruler.markerX(TimePos(TimePos::ticksPerBar()))
			- ruler.markerX(TimePos(0)), 4);
		ruler.setPixelsPerBar(0.5f);
		QCOMPARE(ruler.markerX(TimePos(TimePos::ticksPerBar()))
			- ruler.markerX(TimePos(0)), 4);
	}
};

int main(int argc, char** argv)
{
	QApplication app(argc, argv);
	Engine::init(true);
	if (argc > 1)
	{
		if (qstrcmp(argv[1], "--capture-sub-ppb") == 0 && argc > 2)
		{
			const int code = captureSubPpbRejected(argv[2]);
			Engine::destroy();
			return code;
		}
		if (qstrcmp(argv[1], "--paint-half-ppb") == 0)
		{
			paintWithPixelsPerBar(0.5f);
			Engine::destroy();
			return 0;
		}
		if (qstrcmp(argv[1], "--paint-zero-ppb-after-valid") == 0)
		{
			paintAfterValidPixelsPerBar(0.f);
			Engine::destroy();
			return 0;
		}
	}
	Engine::destroy();

	TimeLineWidgetTest test;
	return QTest::qExec(&test, argc, argv);
}

#include "TimeLineWidgetTest.moc"
