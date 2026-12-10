/*
 * ClipWaveformOutlineTest.cpp - a steady test tone is drawn as a waveform, not a flat slab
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

/*! gui-1201 (sweep session-insert-test-signal). The clip a sample track's **More > Insert Test Signal...**
 *  makes (sample.generate: position 0, length one bar, kind tone) holds a 440 Hz tone. At the default
 *  zoom that is several cycles per pixel column, so every column spans the clip's full amplitude, and
 *  one flat ink made the clip a blank-looking slab. The clip view now draws each column's body softly and
 *  its top and bottom rows in full ink. The check renders the REAL SampleClipView and compares the ink at
 *  the band's edge with the ink inside it; it does not depend on the theme's colours.
 */

#include <QtTest>

#include <QImage>
#include <QPainter>
#include <QTemporaryDir>

#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "SampleClip.h"
#include "SampleClipView.h"
#include "SampleTrack.h"
#include "Song.h"
#include "SongEditor.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

constexpr tick_t Bar = 192;

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

SampleClipView* viewOf(const Clip* clip)
{
	for (SampleClipView* view : getGUI()->songEditor()->m_editor->findChildren<SampleClipView*>())
	{
		if (view->getClip() == clip) { return view; }
	}
	return nullptr;
}

void renderView(SampleClipView* view, QImage* image)
{
	*image = QImage(view->size(), QImage::Format_ARGB32_Premultiplied);
	image->fill(Qt::transparent);
	QPainter painter(image);
	view->render(&painter);
	painter.end();
}

//! How far @a c is from @a flat, summed over the colour channels (0 = the same colour).
int colourDelta(const QColor& c, const QColor& flat)
{
	return std::abs(c.red() - flat.red()) + std::abs(c.green() - flat.green()) + std::abs(c.blue() - flat.blue());
}

//! The strongest ink in column @a x over the rows @a from..@a to below the clip's centre (the gain line
//! sits above the centre, so these rows hold waveform and nothing else), against the flat fill @a flat.
int strongestInk(const QImage& image, int x, int from, int to, const QColor& flat)
{
	int strongest = 0;
	for (int y = image.height() / 2 + from; y <= image.height() / 2 + to; ++y)
	{
		strongest = std::max(strongest, colourDelta(image.pixelColor(x, y), flat));
	}
	return strongest;
}

//! A fresh sample track holding ONE clip made by `sample.generate` with the menu's defaults, at a
//! readable zoom. Null when the setup did not happen, so the slot reports it.
SampleClip* generatedToneClip()
{
	Engine::getSong()->clearProject();
	auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
	if (track == nullptr) { return nullptr; }
	run(QStringLiteral("arrangement.zoom"), {{QStringLiteral("pixels_per_bar"), 160},
		{QStringLiteral("anchor"), QStringLiteral("start")}});
	run(QStringLiteral("arrangement.scroll"), {{QStringLiteral("position"), 0}});
	const ControlResult generated = run(QStringLiteral("sample.generate"),
		QJsonObject{{QStringLiteral("track"), control::trackIdOf(track)}, {QStringLiteral("position"), 0},
			{QStringLiteral("length"), Bar}, {QStringLiteral("kind"), QStringLiteral("tone")},
			{QStringLiteral("frequency"), 440.0}, {QStringLiteral("amplitude"), 0.8}});
	if (!generated.ok || track->numOfClips() != 1) { return nullptr; }
	QCoreApplication::processEvents();  // TrackView builds the clip's view on the next event-loop turn
	return dynamic_cast<SampleClip*>(track->getClips().front());
}

} // namespace

class ClipWaveformOutlineTest : public QObject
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
		QCoreApplication::processEvents();
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! At the default zoom a steady tone fills every column from its minimum to its maximum; drawn in ONE
	//! flat ink that is a blank slab. The rows at the band's edge must carry clearly stronger ink than
	//! the rows inside it, so the clip reads as a waveform with a peak envelope.
	void theDefaultToneShowsItsPeakEnvelopeNotAFlatSlab()
	{
		SampleClip* clip = generatedToneClip();
		QVERIFY2(clip != nullptr, "sample.generate made no clip to draw");
		SampleClipView* view = viewOf(clip);
		QVERIFY2(view != nullptr, "the generated clip has no clip view");
		QImage loud;
		view->setNeedsUpdate(true);
		renderView(view, &loud);
		// The clip's flat fill: the same column of the same clip 24 dB down, above its (tiny) band.
		QVERIFY(run(QStringLiteral("clip.set_gain"), {{QStringLiteral("clip"), control::clipIdOf(clip)},
			{QStringLiteral("gain_db"), -24.0}}).ok);
		QImage quiet;
		view->setNeedsUpdate(true);
		renderView(view, &quiet);
		const int x = loud.width() / 2;
		const QColor flat = quiet.pixelColor(x, quiet.height() / 2 - 3);
		const int body = strongestInk(loud, x, 3, 3, flat);
		const int edge = strongestInk(loud, x, 8, 13, flat);
		qInfo("gui-1201: body ink %d, edge ink %d in a %dx%d view", body, edge, loud.width(), loud.height());
		QVERIFY2(body > 0, "the tone's body is not drawn at all");
		QVERIFY2(edge * 10 >= body * 16, qPrintable(QStringLiteral(
			"the band's edge ink (%1) is not clearly stronger than its body (%2): the default tone is a flat slab")
			.arg(edge).arg(body)));
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(ClipWaveformOutlineTest)
#include "ClipWaveformOutlineTest.moc"
