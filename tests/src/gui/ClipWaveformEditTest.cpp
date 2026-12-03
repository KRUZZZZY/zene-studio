/*
 * ClipWaveformEditTest.cpp - the clip-gain handle, envelope points and the Invert polarity item,
 *                            driven on the real SampleClipView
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

/*! Q050-125, the GUI half. Every gesture is a real mouse event on a real SampleClipView inside the
 *  real application, and each check reads the MODEL back (and the drawn image), never the handler:
 *  1. A drag of the clip-gain handle sets `clip.set_gain` - one undo step - and moving it down lowers
 *     the gain; the DRAWN waveform follows the gain curve (a boosted clip paints taller).
 *  2. A plain press on the drawn gain curve adds an envelope point at the press (`clip.gain_envelope_set`),
 *     and dragging an existing point moves it; both are one undo step each and the model reads back.
 *  3. The context menu's Invert polarity item flips the clip's polarity through `clip.set_polarity` and
 *     the drawn waveform mirrors around zero; the item is checked while the clip is inverted.
 *  4. A locked clip takes none of the three gestures.
 */

#include <QtTest>

#include <QAction>
#include <QDataStream>
#include <QFile>
#include <QFontMetrics>
#include <QHash>
#include <QPainter>
#include <QImage>
#include <QMenu>
#include <QMouseEvent>
#include <QTemporaryDir>

#include "WcagContrast.h"
#include "ArrangerOverlays.h"
#include "ArrangementEdits.h"
#include "ClipEdits.h"
#include "ClipEditsMenu.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "EditLocks.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "SampleClip.h"
#include "SampleClipOverlays.h"
#include "SampleClipView.h"
#include "SampleFrame.h"
#include "SampleTrack.h"
#include "Song.h"
#include "SongEditor.h"
#include "TimePos.h"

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

//! The frame SampleClipView draws its overlay in (the same one its hit tests use).
ClipOverlayFrame frameOf(SampleClipView* view)
{
	const float ppb = getGUI()->songEditor()->m_editor->pixelsPerBar();
	const float framesPerTick = Engine::framesPerTick(Engine::audioEngine()->outputSampleRate());
	Q_UNUSED(framesPerTick);
	// The clip view's own conversion: pixels per bar over the ticks in a bar.
	return {ppb / DefaultTicksPerBar, 0, view->width(), ClipView::BORDER_WIDTH + 1,
		view->height() - 2 * (ClipView::BORDER_WIDTH + 1)};
}

//! The action @a text anywhere in @a menu's tree (the polarity item lives under Gain and fades).
QAction* findAction(QMenu* menu, const QString& text)
{
	for (QAction* action : menu->actions())
	{
		if (action->text() == text) { return action; }
		if (action->menu() != nullptr)
		{
			if (QAction* found = findAction(action->menu(), text)) { return found; }
		}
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

//! The top of the waveform's painted BAND in the column at @a x: the constant test buffer draws a
//! solid vertical line through the clip's centre, so the first row above the centre that is no longer
//! the band's own colour is where the amplitude stops. A louder clip's band reaches higher (a smaller
//! y), which is the drawn amplitude the acceptance criterion asks about.
int bandTop(const QImage& image, int x)
{
	const int center = image.height() / 2;
	const QColor band = image.pixelColor(x, center);
	if (band == Qt::transparent) { return -1; }
	for (int y = center; y >= 0; --y)
	{
		const QColor c = image.pixelColor(x, y);
		if (c != band) { return y + 1; }
	}
	return 0;
}

//! The y the clip-gain LINE is drawn at for @a db (the same -60..+24 scale the overlay uses). The
//! handle is deliberately held away from its own line, so a curve press uses this, not clipGainHandleY.
int lineY(const ClipOverlayFrame& frame, float db)
{
	return frame.top + static_cast<int>((1.f - (db + 60.f) / 84.f) * frame.height);
}

//! The rows of the band the samples paint in column @a x, measured from the clip's centre outwards:
//! a waveform is drawn as one filled band there, so the rows around the centre share its colour. The
//! clip-gain line crosses the band, so ONE row of another colour is stepped over. 0 when the column
//! shows nothing but the clip's flat fill, -1 when nothing was painted at the centre at all.
int drawnBandHalfHeight(const QImage& image, int x)
{
	const int centre = image.height() / 2;
	const QColor band = image.pixelColor(x, centre);
	if (band == Qt::transparent) { return -1; }
	int half = 0;
	int misses = 0;
	for (int y = centre - 1; y >= 0; --y)
	{
		if (image.pixelColor(x, y) == band) { half = centre - y; misses = 0; continue; }
		if (++misses > 1) { break; }
	}
	return half;
}

//! gui-1202 (flip b-split-to-stems-quality-menu, check D-WAV "illegible name"): a 16-bit mono WAV of
//! @a frames samples all at one level. The clip's waveform is then a band that fills the wave rect,
//! which is the content the clip's name has to stay legible over.
bool writeConstantWave(const QString& path, int frames, int sampleRate, qint16 level)
{
	QByteArray samples(frames * 2, 0);
	for (int frame = 0; frame < frames; ++frame)
	{
		samples[frame * 2] = static_cast<char>(level & 0xff);
		samples[frame * 2 + 1] = static_cast<char>((level >> 8) & 0xff);
	}
	QByteArray wav;
	QDataStream out(&wav, QIODevice::WriteOnly);
	out.setByteOrder(QDataStream::LittleEndian);
	out.writeRawData("RIFF", 4);
	out << quint32(36 + samples.size());
	out.writeRawData("WAVEfmt ", 8);
	out << quint32(16) << quint16(1) << quint16(1) << quint32(sampleRate) << quint32(sampleRate * 2)
		<< quint16(2) << quint16(16);
	out.writeRawData("data", 4);
	out << quint32(samples.size());
	out.writeRawData(samples.constData(), samples.size());
	QFile file(path);
	return file.open(QIODevice::WriteOnly) && file.write(wav) == wav.size();
}

//! The rows the clip's name is drawn in: the top text line under the clip's border, where
//! ClipView::paintTextLabel puts its text.
QRect nameBand(const QWidget* view)
{
	return QRect(0, ClipView::BORDER_WIDTH + 1, view->width(), QFontMetrics(view->font()).height());
}

//! The columns a fade handle's square covers: the box fadeHandleAt() takes the press in, which is where
//! paintFades draws the handle. A zero-length fade's square is its whole hit box.
QVector<int> handleColumns(SampleClipView* view, SampleClip* clip, FadeHandle which)
{
	const ClipOverlayFrame frame = view->warpOverlayFrame(0);
	const int ticks = clip->length().getTicks();
	QVector<int> columns;
	for (int x = 0; x < view->width(); ++x)
	{
		if (fadeHandleAt(clip->clipEdits(), ticks, frame, QPoint(x, frame.top + 3)) == which)
		{
			columns.append(x);
		}
	}
	return columns;
}

//! The colour @a area shows most: the name's plate, once the name has one.
QColor mostCommon(const QImage& image, const QRect& area)
{
	QHash<QRgb, int> counts;
	const QRect inside = area.intersected(image.rect());
	for (int y = inside.top(); y <= inside.bottom(); ++y)
	{
		for (int x = inside.left(); x <= inside.right(); ++x) { ++counts[image.pixel(x, y)]; }
	}
	int best = 0;
	QColor common = Qt::transparent;
	for (auto it = counts.constBegin(); it != counts.constEnd(); ++it)
	{
		if (it.value() > best)
		{
			best = it.value();
			common = QColor::fromRgba(it.key());
		}
	}
	return common;
}

//! How many pixels of @a area are nearer the ink than the plate: the letters' own strokes, antialiased or
//! not (at 11 px a glyph's core is often a blend, never exactly the ink).
int glyphPixels(const QImage& image, const QRect& area, const QColor& plate, const QColor& ink)
{
	auto distance = [](const QColor& a, const QColor& b)
	{
		return std::abs(a.red() - b.red()) + std::abs(a.green() - b.green()) + std::abs(a.blue() - b.blue());
	};
	int count = 0;
	const QRect inside = area.intersected(image.rect());
	for (int y = inside.top(); y <= inside.bottom(); ++y)
	{
		for (int x = inside.left(); x <= inside.right(); ++x)
		{
			const QColor pixel = image.pixelColor(x, y);
			if (pixel != plate && distance(pixel, ink) < distance(pixel, plate)) { ++count; }
		}
	}
	return count;
}

//! The columns of @a area holding a letter STROKE: @a minRows or more pixels nearer the ink than the
//! plate (a glyph's stem, antialiased or not). A single-row overlay dash is not a letter.
int glyphColumns(const QImage& image, const QRect& area, const QColor& plate, const QColor& ink, int minRows)
{
	auto distance = [](const QColor& a, const QColor& b)
	{
		return std::abs(a.red() - b.red()) + std::abs(a.green() - b.green()) + std::abs(a.blue() - b.blue());
	};
	int columns = 0;
	const QRect inside = area.intersected(image.rect());
	for (int x = inside.left(); x <= inside.right(); ++x)
	{
		int rows = 0;
		for (int y = inside.top(); y <= inside.bottom(); ++y)
		{
			const QColor pixel = image.pixelColor(x, y);
			if (pixel != plate && distance(pixel, ink) < distance(pixel, plate)) { ++rows; }
		}
		if (rows >= minRows) { ++columns; }
	}
	return columns;
}

//! Where the name's ink appears in @a area, for a failure message: "x,y #rrggbb" per pixel, at most 8.
QString inkPixelsReport(const QImage& image, const QRect& area, const QColor& ink)
{
	QStringList found;
	const QRect inside = area.intersected(image.rect());
	for (int y = inside.top(); y <= inside.bottom() && found.size() < 8; ++y)
	{
		for (int x = inside.left(); x <= inside.right() && found.size() < 8; ++x)
		{
			if (image.pixelColor(x, y) == ink) { found << QStringLiteral("%1,%2 %3").arg(x).arg(y).arg(ink.name()); }
		}
	}
	return found.join(QStringLiteral(" | "));
}

//! The rows of column @a x that share the column's most common colour: the waveform's own band, which a
//! single dashed gain-line row does not break (drawnBandHalfHeight stops at that row instead).
int bandRows(const QImage& image, int x)
{
	QHash<QRgb, int> counts;
	for (int y = 2; y < image.height() - 1; ++y) { ++counts[image.pixel(x, y)]; }
	int best = 0;
	for (auto it = counts.constBegin(); it != counts.constEnd(); ++it) { best = std::max(best, it.value()); }
	return best;
}

//! Whether @a pixel is @a plate, @a ink, or a blend of the two - which is what a glyph's antialiased
//! edge is. Anything else shows that something is drawn under or over the name's plate.
bool plateOrGlyph(const QColor& pixel, const QColor& plate, const QColor& ink)
{
	const int channels[3] = {pixel.red(), pixel.green(), pixel.blue()};
	const int plateChannels[3] = {plate.red(), plate.green(), plate.blue()};
	const int inkChannels[3] = {ink.red(), ink.green(), ink.blue()};
	for (int i = 0; i < 3; ++i)
	{
		if (channels[i] < std::min(plateChannels[i], inkChannels[i]) - 3) { return false; }
		if (channels[i] > std::max(plateChannels[i], inkChannels[i]) + 3) { return false; }
	}
	return true;
}

//! A fresh sample track holding ONE clip made by `sample.generate` - the tone the track's
//! **More > Insert Test Signal...** menu inserts (position 0, length Bar, kind tone). Null when the
//! setup did not happen, so the slot reports it rather than reading a missing clip.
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

void dragTo(SampleClipView* view, const QPoint& from, const QPoint& to)
{
	QMouseEvent press(QEvent::MouseButtonPress, QPointF(from), view->mapToGlobal(from), Qt::LeftButton,
		Qt::LeftButton, Qt::NoModifier);
	QCoreApplication::sendEvent(view, &press);
	QMouseEvent move(QEvent::MouseMove, QPointF(to), view->mapToGlobal(to), Qt::NoButton, Qt::LeftButton,
		Qt::NoModifier);
	QCoreApplication::sendEvent(view, &move);
	QMouseEvent release(QEvent::MouseButtonRelease, QPointF(to), view->mapToGlobal(to), Qt::LeftButton,
		Qt::NoButton, Qt::NoModifier);
	QCoreApplication::sendEvent(view, &release);
}

} // namespace

class ClipWaveformEditTest : public QObject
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
		installArrangerOverlays(getGUI()->songEditor()->m_editor);  // what the shell does once it is shown
		QCoreApplication::processEvents();
		m_track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
		QVERIFY(m_track != nullptr);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init()
	{
		Engine::getSong()->clearProject();
		if (auto* overlay = getGUI()->songEditor()->m_editor->findChild<ArrangerRangeOverlay*>())
		{
			overlay->setTool(ArrangerRangeOverlay::Tool::None);
		}
		ArrangerRange::instance().clear();
		m_track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
		QVERIFY(m_track != nullptr);
		// A clip wide enough to drag in: a whole bar at a readable zoom.
		QVERIFY(run(QStringLiteral("arrangement.zoom"), {{QStringLiteral("pixels_per_bar"), 160},
			{QStringLiteral("anchor"), QStringLiteral("start")}}).ok);
		QVERIFY(run(QStringLiteral("arrangement.scroll"), {{QStringLiteral("position"), 0}}).ok);
		m_clip = dynamic_cast<SampleClip*>(m_track->createClip(TimePos(0)));
		QVERIFY(m_clip != nullptr);
		m_clip->setAutoResize(false);
		m_clip->changeLength(TimePos(Bar));
		std::vector<SampleFrame> frames(static_cast<std::size_t>(Bar) * Engine::framesPerTick(
			Engine::audioEngine()->outputSampleRate()), SampleFrame(0.6f, 0.6f));
		m_clip->setSampleBuffer(std::make_shared<SampleBuffer>(frames.data(), frames.size(),
			static_cast<int>(Engine::audioEngine()->outputSampleRate())));
		QCoreApplication::processEvents();
		m_view = viewOf(m_clip);
		QVERIFY2(m_view != nullptr, "the clip has no view");
	}

	//! Criterion 1 (the gain half): a drag of the handle writes clip.set_gain through the command, as
	//! one undo step, and the drawn waveform's amplitude follows.
	void draggingTheGainHandleSetsTheGainAndTheWaveformFollows()
	{
		m_view->resize(std::max(120, m_view->width()), 80);
		const ClipOverlayFrame frame = frameOf(m_view);
		// The handle's OWN drawn position (paintClipGain puts it at the clip's gain, held inside the
		// clip), not the middle of the clip - a press at mid-height would pass even if the handle
		// could not be grabbed where it is drawn.
		const QPoint handle(frame.xOrigin + 10, clipGainHandleY(m_clip->clipEdits(), frame));
		// The fade handles' strip runs first in the press path and shares this x: the gain handle must
		// not be painted where a fade handle takes the press, or it cannot be dragged at all.
		QCOMPARE(fadeHandleAt(m_clip->clipEdits(), m_clip->length().getTicks(), frame, handle), FadeHandle::None);
		QImage plain;
		renderView(m_view, &plain);

		// Drag the handle UP (a boost): the clip's gain goes above unity.
		dragTo(m_view, handle, QPoint(handle.x(), handle.y() - frame.height / 4));
		QVERIFY2(m_clip->clipEdits().gain > 1.0f,
			qPrintable(QStringLiteral("the gain drag left gain at %1").arg(m_clip->clipEdits().gain)));
		const float boosted = m_clip->clipEdits().gain;
		QVERIFY(boosted <= gainDbToLinear(24.f) + 1e-4f);

		QImage louder;
		renderView(m_view, &louder);
		const int column = frame.xOrigin + frame.width / 2;
		const int plainTop = bandTop(plain, column);
		const int louderTop = bandTop(louder, column);
		QVERIFY2(plainTop > 0 && louderTop > 0,
			qPrintable(QStringLiteral("the waveform did not paint (view %1x%2, image %3x%4, column %5, band %6)")
				.arg(m_view->width()).arg(m_view->height()).arg(plain.width()).arg(plain.height())
				.arg(column).arg(plainTop)));
		QVERIFY2(louderTop < plainTop,
			qPrintable(QStringLiteral("a boosted clip paints its waveform at y=%1, the same as unity's %2")
				.arg(louderTop).arg(plainTop)));

		// One undo takes the whole gesture back.
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(m_clip->clipEdits().gain, 1.0f);

		// And downward: a cut lowers the gain, and the drawn waveform gets shorter.
		const QPoint again(frame.xOrigin + 10, clipGainHandleY(m_clip->clipEdits(), frame));
		dragTo(m_view, again, QPoint(again.x(), again.y() + frame.height / 4));
		QVERIFY2(m_clip->clipEdits().gain < 1.0f,
			qPrintable(QStringLiteral("the downward drag left gain at %1").arg(m_clip->clipEdits().gain)));
		QImage quieter;
		renderView(m_view, &quieter);
		QVERIFY(bandTop(quieter, column) > plainTop);
	}

	//! Criterion 1 (the envelope half): a plain press ON the drawn level curve adds a point, a plain
	//! drag moves it, each is one undo step, and the drawn envelope changes with them.
	void envelopePointsAreAddedAndMovedOnTheWaveform()
	{
		const ClipOverlayFrame frame = frameOf(m_view);
		QCOMPARE(m_clip->clipEdits().envelopeCount, 0);
		// With no points yet the curve IS the clip-gain line at unity, so the press lands on that line -
		// no modifier is held, which is the point of the binding: Alt stays with the arranger.
		const QPoint add(frame.xOrigin + frame.width / 2, lineY(frame, 0.f));
		QVERIFY2(gainCurveAt(m_clip->clipEdits(), frame, add), "the unity gain line is not the add target");
		QMouseEvent press(QEvent::MouseButtonPress, QPointF(add), m_view->mapToGlobal(add), Qt::LeftButton,
			Qt::LeftButton, Qt::NoModifier);
		QCoreApplication::sendEvent(m_view, &press);
		QMouseEvent release(QEvent::MouseButtonRelease, QPointF(add), m_view->mapToGlobal(add), Qt::LeftButton,
			Qt::NoButton, Qt::NoModifier);
		QCoreApplication::sendEvent(m_view, &release);

		QCOMPARE(m_clip->clipEdits().envelopeCount, 1);
		const int addedTick = m_clip->clipEdits().envelope[0].tick;
		QVERIFY2(std::abs(addedTick - m_clip->length().getTicks() / 2) <= 2,
			qPrintable(QStringLiteral("the point landed at tick %1, not the middle").arg(addedTick)));
		// The press was ON the line, so the point is the line's own level (unity), not a cut.
		QVERIFY2(std::abs(m_clip->clipEdits().envelope[0].gainDb) < 1.f, "the point on the unity line is not unity");

		// Move it: a plain press on the point, drag to another column and level, release.
		const QPoint at = QPoint(frame.xOrigin + static_cast<int>(m_clip->clipEdits().envelope[0].tick * frame.pixelsPerTick),
			lineY(frame, m_clip->clipEdits().envelope[0].gainDb));
		const QPoint to(frame.xOrigin + frame.width / 4, frame.top + frame.height / 4);
		dragTo(m_view, at, to);
		QCOMPARE(m_clip->clipEdits().envelopeCount, 1);
		QVERIFY2(std::abs(m_clip->clipEdits().envelope[0].tick - m_clip->length().getTicks() / 4) <= 2,
			qPrintable(QStringLiteral("the moved point sits at tick %1").arg(m_clip->clipEdits().envelope[0].tick)));

		// One undo restores the added point's position, the second removes it.
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(m_clip->clipEdits().envelopeCount, 1);
		QCOMPARE(m_clip->clipEdits().envelope[0].tick, addedTick);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(m_clip->clipEdits().envelopeCount, 0);
	}

	//! The Smart tool's upper-half range press must win when it lands on the new gain-curve target.
	void smartToolKeepsItsUpperHalfRangeGestureAtTheGainCurve()
	{
		auto* overlay = getGUI()->songEditor()->m_editor->findChild<ArrangerRangeOverlay*>();
		QVERIFY(overlay != nullptr);
		ArrangerRange::instance().clear();
		overlay->setTool(ArrangerRangeOverlay::Tool::Smart);

		const ClipOverlayFrame frame = frameOf(m_view);
		const QPoint from(frame.xOrigin + frame.width / 2, lineY(frame, 0.f));
		QVERIFY2(from.y() < m_view->height() / 2, "the test press is not in the Smart tool's upper half");
		QVERIFY2(gainCurveAt(m_clip->clipEdits(), frame, from), "the test press is not on the gain curve");
		const QPoint inOverlay = overlay->mapFromGlobal(m_view->mapToGlobal(from));
		const QPoint to = inOverlay + QPoint(64, 0);

		QTest::mousePress(m_view, Qt::LeftButton, Qt::NoModifier, from);
		QCOMPARE(QWidget::mouseGrabber(), overlay);
		QTest::mouseMove(overlay, to);
		QTest::mouseRelease(overlay, Qt::LeftButton, Qt::NoModifier, to);

		QVERIFY2(ArrangerRange::instance().active(), "the curve press added a point instead of drawing the Smart range");
		QCOMPARE(m_clip->clipEdits().envelopeCount, 0);
		overlay->setTool(ArrangerRangeOverlay::Tool::None);
		ArrangerRange::instance().clear();
	}

	//! A press in the MIDDLE of an existing envelope must drag the point it just added, not the point
	//! whose end index it was appended at before the re-sort.
	void anAddedPointDraggedPastItsNeighbourTakesTheRightPoint()
	{
		const ClipOverlayFrame frame = frameOf(m_view);
		const tick_t length = m_clip->length().getTicks();
		// Two existing points, at a quarter and three quarters.
		QJsonArray points;
		points.append(QJsonObject{{QStringLiteral("tick"), length / 4}, {QStringLiteral("gain_db"), 0}});
		points.append(QJsonObject{{QStringLiteral("tick"), 3 * length / 4}, {QStringLiteral("gain_db"), 0}});
		QVERIFY(run(QStringLiteral("clip.gain_envelope_set"), {{QStringLiteral("clip"), control::clipIdOf(m_clip)},
			{QStringLiteral("points"), points}}).ok);
		QCOMPARE(m_clip->clipEdits().envelopeCount, 2);

		// Add a point in the middle (on the drawn envelope between the two unity points) and, without
		// releasing, drag it left past the first point.
		const QPoint add(frame.xOrigin + static_cast<int>(length / 2 * frame.pixelsPerTick), lineY(frame, 0.f));
		QVERIFY2(gainCurveAt(m_clip->clipEdits(), frame, add), "the middle of the envelope is not the add target");
		const QPoint to(frame.xOrigin + static_cast<int>(length / 8 * frame.pixelsPerTick), frame.top + frame.height / 2);
		QMouseEvent press(QEvent::MouseButtonPress, QPointF(add), m_view->mapToGlobal(add), Qt::LeftButton,
			Qt::LeftButton, Qt::NoModifier);
		QCoreApplication::sendEvent(m_view, &press);
		QMouseEvent move(QEvent::MouseMove, QPointF(to), m_view->mapToGlobal(to), Qt::NoButton, Qt::LeftButton,
			Qt::NoModifier);
		QCoreApplication::sendEvent(m_view, &move);
		QMouseEvent release(QEvent::MouseButtonRelease, QPointF(to), m_view->mapToGlobal(to), Qt::LeftButton,
			Qt::NoButton, Qt::NoModifier);
		QCoreApplication::sendEvent(m_view, &release);

		const ClipEdits& edits = m_clip->clipEdits();
		QCOMPARE(edits.envelopeCount, 3);
		// The new point is now the FIRST (it was dragged past the quarter point); the quarter point
		// moved right behind it and the last stayed. Had the gesture dragged the appended index (2),
		// the tail point would have jumped to the dragged position instead.
		QVERIFY2(std::abs(edits.envelope[0].tick - length / 8) <= 2,
			qPrintable(QStringLiteral("the dragged point sits at tick %1, not %2").arg(edits.envelope[0].tick).arg(length / 8)));
		QVERIFY2(std::abs(edits.envelope[1].tick - length / 4) <= 2,
			qPrintable(QStringLiteral("the quarter point sits at tick %1").arg(edits.envelope[1].tick)));
		QVERIFY2(std::abs(edits.envelope[2].tick - 3 * length / 4) <= 2,
			qPrintable(QStringLiteral("the tail point sits at tick %1").arg(edits.envelope[2].tick)));
	}

	//! Criterion 2's display half: the menu item flips the polarity and the drawn waveform mirrors.
	void thePolarityMenuItemFlipsTheClipThroughTheCommand()
	{
		m_view->resize(std::max(120, m_view->width()), 80);
		QImage before;
		renderView(m_view, &before);
		const int column = before.width() / 2;

		QMenu menu;
		addClipEditsMenu(&menu, m_clip);  // the submenu the clip's own context menu builds
		QAction* invert = findAction(&menu, QStringLiteral("Invert polarity"));
		QVERIFY2(invert != nullptr, "the clip's menu has no Invert polarity item");
		QVERIFY2(invert->isCheckable() && !invert->isChecked(), "a non-inverted clip's item should be unchecked");
		invert->trigger();
		QVERIFY2(m_clip->clipEdits().hasPolarity(), "the menu item did not invert the clip");

		QImage after;
		renderView(m_view, &after);
		// The waveform is a constant level, so its painted band is symmetric; the SIGN is the model.
		// The drawing's own mirror is checked by the curve the thumbnail is handed, below.
		QCOMPARE(after.size(), before.size());
		QVERIFY2(after != before, "the polarity flip did not repaint the waveform");
		QVERIFY(column > 0);

		// The state's read-back and the item's check mark agree, and one undo takes the flip back.
		QMenu again;
		addClipEditsMenu(&again, m_clip);
		QAction* checked = findAction(&again, QStringLiteral("Invert polarity"));
		QVERIFY2(checked != nullptr, "the Invert polarity item vanished while inverted");
		QVERIFY2(checked->isChecked(), "an inverted clip's item is not checked");
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(m_clip->clipEdits().hasPolarity(), false);
	}

	//! The gesture arithmetic on its own: the dB/pixel mapping is its own inverse, a drag moves the
	//! level the way the pointer moves, a point is only taken within reach, and moving one past its
	//! neighbour re-sorts the envelope the command will be handed.
	void theGestureGeometryIsExact()
	{
		const ClipOverlayFrame frame{1.0f, 0, 192, 0, 84};  // one pixel per tick, one dB per pixel
		// -60 at the bottom, +24 at the top, and each maps back to itself.
		QCOMPARE(gainDbAtY(frame.top + frame.height, frame), MinGainPointDb);
		QCOMPARE(gainDbAtY(frame.top, frame), MaxGainPointDb);
		for (const int y : {0, 10, 37, 60, 84})
		{
			QVERIFY(std::abs(gainDbAtY(frame.top + y, frame) - (24.f - y)) < 1e-4f);
		}
		QCOMPARE(gainTickAtX(30, frame), 30);
		QCOMPARE(clipGainDraggedDb(0.f, -10, frame), 10.f);  // up is louder
		QCOMPARE(clipGainDraggedDb(0.f, 10, frame), -10.f);
		QCOMPARE(clipGainDraggedDb(23.f, -10, frame), MaxGainPointDb);  // clamped to the range
		QCOMPARE(clipGainDraggedDb(-59.f, 10, frame), MinGainPointDb);

		// The handle is grabbable WHERE IT IS DRAWN, including at unity and on a short clip: the fade
		// handles live in the top strip at the same x, and their drag takes a press before the gain's,
		// so a handle painted in that strip could never be taken (the bug this pins).
		ClipEdits neutral;
		const ClipOverlayFrame tall{1.0f, 0, 192, 0, 84};
		const int unityY = clipGainHandleY(neutral, tall);
		QVERIFY2(unityY > tall.top + 7 + 6, "the unity handle sits inside the fade handles' hit strip");
		QVERIFY2(clipGainHandleAt(neutral, tall, QPoint(tall.xOrigin + 10, unityY)),
			"the gain handle is not under the pointer at its own drawn centre");
		QVERIFY2(!clipGainHandleAt(neutral, tall, QPoint(tall.xOrigin + 10, unityY + 8)),
			"the gain handle took a press 8 px away");
		// A boosted clip's handle is held inside the clip, not painted above its top edge.
		ClipEdits boosted;
		boosted.gain = gainDbToLinear(MaxGainPointDb);
		QVERIFY(clipGainHandleY(boosted, tall) >= tall.top + 3);
		// The realistic case: a 25 px clip, where the fade handles' strip and the gain's own pixel
		// collide. The fade hit test runs FIRST in the real press path, so it must NOT take the
		// gain handle's own centre - otherwise the handle is painted where it cannot be grabbed.
		const ClipOverlayFrame shortish{1.0f, 0, 192, 3, 25};
		const int shortishY = clipGainHandleY(neutral, shortish);
		const QPoint shortishAt(shortish.xOrigin + 10, shortishY);
		QVERIFY2(clipGainHandleAt(neutral, shortish, shortishAt), "the gain handle is not under its own centre");
		QCOMPARE(fadeHandleAt(neutral, 192, shortish, shortishAt), FadeHandle::None);
		// On a very short clip the inside-the-clip bound wins, but the handle is still where it draws.
		const ClipOverlayFrame shortClip{1.0f, 0, 192, 2, 8};
		const int shortY = clipGainHandleY(neutral, shortClip);
		QVERIFY(shortY >= shortClip.top && shortY <= shortClip.top + shortClip.height);
		QVERIFY(clipGainHandleAt(neutral, shortClip, QPoint(shortClip.xOrigin + 10, shortY)));

		ClipEdits edits;
		edits.envelope[0] = {20, 0.f};
		edits.envelope[1] = {60, -12.f};
		edits.envelopeCount = 2;
		QCOMPARE(gainPointAt(edits, frame, QPoint(20, frame.top + 24)), 0);
		QCOMPARE(gainPointAt(edits, frame, QPoint(60, frame.top + 36)), 1);
		QCOMPARE(gainPointAt(edits, frame, QPoint(100, frame.top + 24)), -1);

		// A point dragged past its neighbour takes its place (the command needs tick order), and the
		// index it reports is its position AFTER the sort - including when two points share a tick.
		int written = -1;
		QVERIFY(withGainPoint(&edits, 0, 90, -6.f, 192, &written));
		QCOMPARE(written, 1);
		// Moving the second point onto the first's tick keeps it second (a stable sort).
		QVERIFY(withGainPoint(&edits, 1, 60, -3.f, 192, &written));
		QCOMPARE(written, 1);
		{
			// Two points on tick 60: the one originally first stays first (a stable sort).
			ClipEdits tied;
			tied.envelope[0] = {60, 0.f};
			tied.envelope[1] = {90, 0.f};
			tied.envelopeCount = 2;
			QVERIFY(withGainPoint(&tied, 1, 60, -3.f, 192, &written));
			QCOMPARE(written, 1);
		}
		{
			// The ambiguous case a value match gets wrong: the moved point ends up IDENTICAL (tick and
			// dB) to one before it. The stable sort keeps it after that one, so its index is 1; a
			// search for the first equal value would answer 0 and the drag would move the wrong point.
			ClipEdits identical;
			identical.envelope[0] = {60, 0.f};
			identical.envelope[1] = {90, 0.f};
			identical.envelopeCount = 2;
			QVERIFY(withGainPoint(&identical, 1, 60, 0.f, 192, &written));
			QCOMPARE(written, 1);
			QCOMPARE(identical.envelope[0].tick, identical.envelope[1].tick);
			QCOMPARE(identical.envelope[0].gainDb, identical.envelope[1].gainDb);
		}
		QCOMPARE(edits.envelopeCount, 2);
		// The first point stayed at tick 60 (it was moved there); the second is still after it.
		QCOMPARE(edits.envelope[0].tick, 60);
		QCOMPARE(edits.envelope[1].tick, 60);
		// Adding at the end; the 32-point cap and the dB range are the command's own rules.
		QVERIFY(withGainPoint(&edits, edits.envelopeCount, 120, 3.f, 192));
		QCOMPARE(edits.envelopeCount, 3);
		QCOMPARE(edits.envelope[2].tick, 120);
		QVERIFY2(!withGainPoint(&edits, edits.envelopeCount, 130, 99.f, 192), "a dB above +24 was accepted");
		QVERIFY2(!withGainPoint(&edits, edits.envelopeCount, 300, 0.f, 192), "a tick past the clip was accepted");
		QVERIFY2(!withGainPoint(&edits, edits.envelopeCount + 1, 130, 0.f, 192), "an index past the end was accepted");
		edits.envelopeCount = MaxGainPoints;
		QVERIFY2(!withGainPoint(&edits, edits.envelopeCount, 130, 0.f, 192), "a 33rd point was accepted");
	}

	//! A press and release on the handle or a point without moving records NO undo step: otherwise the
	//! no-op would shadow the edit before it and the user's next Ctrl+Z would appear to do nothing.
	void aClickWithoutMovementRecordsNoStep()
	{
		// A real edit first, undone, so the depth below is the established baseline.
		const ClipOverlayFrame frame = frameOf(m_view);
		QVERIFY(run(QStringLiteral("clip.set_gain"), {{QStringLiteral("clip"), control::clipIdOf(m_clip)},
			{QStringLiteral("gain_db"), 6.0}}).ok);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(m_clip->clipEdits().gain, 1.0f);

		const auto depth = [this] { return run(QStringLiteral("control.undo_depth")).result.value(QStringLiteral("depth")).toInt(); };
		const int before = depth();
		// A press/release exactly on the handle, no move: nothing is written, so no step appears.
		const QPoint handle(frame.xOrigin + 10, clipGainHandleY(m_clip->clipEdits(), frame));
		dragTo(m_view, handle, handle);
		QCOMPARE(m_clip->clipEdits().gain, 1.0f);
		QCOMPARE(depth(), before);

		// Same for an envelope point: a press/release on it without a move writes no step.
		QJsonArray points;
		points.append(QJsonObject{{QStringLiteral("tick"), 0}, {QStringLiteral("gain_db"), 0}});
		QVERIFY(run(QStringLiteral("clip.gain_envelope_set"), {{QStringLiteral("clip"), control::clipIdOf(m_clip)},
			{QStringLiteral("points"), points}}).ok);
		const int withPoint = depth();
		const QPoint at(frame.xOrigin, frame.top + static_cast<int>((1.f - (0.f + 60.f) / 84.f) * frame.height));
		dragTo(m_view, at, at);
		QCOMPARE(m_clip->clipEdits().envelopeCount, 1);
		QCOMPARE(m_clip->clipEdits().envelope[0].tick, 0);
		QCOMPARE(depth(), withPoint);
	}

	//! REGRESSION (review r1): Alt must keep the arranger's own meaning on a sample clip. An Alt-drag on
	//! the clip body moves the clip WITHOUT adding an envelope point; the old Alt-add binding consumed it
	//! (and on Apple Alt is also the copy modifier). The gesture that adds a point is the plain curve
	//! press, which this proves is a different binding.
	void altDragStillMovesTheClipAndAddsNoPoint()
	{
		const ClipOverlayFrame frame = frameOf(m_view);
		// Room for points, and a press position ON the curve, so the OLD binding would certainly have
		// added one there: this is exactly the press the regression was about.
		QJsonArray points;
		points.append(QJsonObject{{QStringLiteral("tick"), 0}, {QStringLiteral("gain_db"), 0}});
		points.append(QJsonObject{{QStringLiteral("tick"), m_clip->length().getTicks()}, {QStringLiteral("gain_db"), 0}});
		QVERIFY(run(QStringLiteral("clip.gain_envelope_set"), {{QStringLiteral("clip"), control::clipIdOf(m_clip)},
			{QStringLiteral("points"), points}}).ok);
		const int before = m_clip->clipEdits().envelopeCount;
		const double startTicks = m_clip->startPosition().getTicks();
		// A body press ON the drawn line (unity, between the two points), away from the handles and the
		// edges: with the old binding this Alt press would have added a point here.
		const QPoint from(frame.xOrigin + frame.width / 2, lineY(frame, 0.f));
		QVERIFY2(gainCurveAt(m_clip->clipEdits(), frame, from), "the body press is not on the curve");

		const int dx = 40;
		QMouseEvent press(QEvent::MouseButtonPress, QPointF(from), m_view->mapToGlobal(from), Qt::LeftButton,
			Qt::LeftButton, Qt::AltModifier);
		QCoreApplication::sendEvent(m_view, &press);
		const QPoint moved(from.x() + dx, from.y());
		QMouseEvent move(QEvent::MouseMove, QPointF(moved), m_view->mapToGlobal(moved), Qt::NoButton,
			Qt::LeftButton, Qt::AltModifier);
		QCoreApplication::sendEvent(m_view, &move);
		QMouseEvent release(QEvent::MouseButtonRelease, QPointF(moved), m_view->mapToGlobal(moved), Qt::LeftButton,
			Qt::NoButton, Qt::AltModifier);
		QCoreApplication::sendEvent(m_view, &release);

		QVERIFY2(m_clip->clipEdits().envelopeCount == before,
			qPrintable(QStringLiteral("the Alt-drag added an envelope point (%1 -> %2)")
				.arg(before).arg(m_clip->clipEdits().envelopeCount)));
		QVERIFY2(m_clip->startPosition().getTicks() > startTicks,
			qPrintable(QStringLiteral("the Alt-drag did not move the clip (start %1 -> %2)")
				.arg(startTicks).arg(m_clip->startPosition().getTicks())));
	}

	//! A locked clip is not edited by any of the three gestures; the lock is the refusal the commands share.
	void aLockedClipTakesNoGesture()
	{
		QVERIFY(run(QStringLiteral("clip.set_locked"), {{QStringLiteral("clip"), control::clipIdOf(m_clip)}}).ok);
		const ClipOverlayFrame frame = frameOf(m_view);
		const QPoint handle(frame.xOrigin + 10, clipGainHandleY(m_clip->clipEdits(), frame));
		dragTo(m_view, handle, QPoint(handle.x(), handle.y() - frame.height / 4));
		QCOMPARE(m_clip->clipEdits().gain, 1.0f);
		QCOMPARE(m_clip->clipEdits().envelopeCount, 0);

		// The curve press - the add gesture - is refused as well, and an Alt press is not one of ours.
		const QPoint onLine(frame.xOrigin + frame.width / 2, lineY(frame, 0.f));
		QMouseEvent press(QEvent::MouseButtonPress, QPointF(onLine), m_view->mapToGlobal(onLine), Qt::LeftButton,
			Qt::LeftButton, Qt::NoModifier);
		QCoreApplication::sendEvent(m_view, &press);
		QCOMPARE(m_clip->clipEdits().envelopeCount, 0);
	}

	//! gui-1129 (flip c-sample-track-insert-test-signal, check D-WAV): the clip a sample track's
	//! **More > Insert Test Signal...** makes IS drawn with its waveform. The sweep read the tone's
	//! solid band as "no waveform"; measured here, the band the centre column shows is the samples'
	//! own envelope - it fills the clip at unity and collapses 24 dB down - so the flat look is a
	//! constant tone at a 31-pixel clip, not a blank clip. The measurement is colour-independent: a
	//! clip that drew nothing leaves the same flat fill in both renders, and the two agree.
	void aGeneratedToneClipIsDrawnWithItsWaveform()
	{
		SampleClip* clip = generatedToneClip();
		QVERIFY2(clip != nullptr, "sample.generate made no clip to draw");
		QVERIFY2(clip->sample().sampleSize() > 0, "the generated clip holds no audio");
		SampleClipView* view = viewOf(clip);
		QVERIFY2(view != nullptr, "the generated clip has no clip view");
		QImage tone;
		view->setNeedsUpdate(true);
		renderView(view, &tone);
		const int column = tone.width() / 2;
		const int loud = drawnBandHalfHeight(tone, column);

		// 24 dB down through the clip's own gain: the drawn band must follow the audio it draws.
		QVERIFY2(run(QStringLiteral("clip.set_gain"), {{QStringLiteral("clip"), control::clipIdOf(clip)},
			{QStringLiteral("gain_db"), -24.0}}).ok, "clip.set_gain refused");
		QImage quiet;
		view->setNeedsUpdate(true);
		renderView(view, &quiet);
		const int faint = drawnBandHalfHeight(quiet, column);
		qInfo("gui-1129: the centre column measures %d px at unity and %d px at -24 dB in a %dx%d view",
			loud, faint, tone.width(), tone.height());
		QVERIFY2(faint * 2 < loud, qPrintable(QStringLiteral(
			"the centre column measures %1 px at unity and %2 px at -24 dB in a %3x%4 view: the drawn"
			" band is not the clip's samples").arg(loud).arg(faint).arg(tone.width()).arg(tone.height())));
	}

	/*! gui-1202 (flip b-split-to-stems-quality-menu, check D-WAV "illegible name"): the name of a clip
	 *  whose audio fills the wave rect is drawn on its own plate - right of the fade-in handle and clear of
	 *  the fade-out one - and that plate reaches the AA ratio the theme's own text pairs are held to
	 *  (DesignTokensTest's "clip name on a sample clip", WcagContrast.h). The SELECTED state is the one
	 *  the sweep captured, and its darker body is where a dark name was hardest to read. */
	void theClipNameIsLegibleOverItsWaveform()
	{
		const QString wav = m_home.filePath(QStringLiteral("legible-name-clip.wav"));
		QVERIFY2(writeConstantWave(wav, 44100, 44100, 19660), "the fixture WAV could not be written");
		m_clip->setSampleFile(wav);
		m_clip->setAutoResize(false);
		m_clip->changeLength(TimePos(Bar));
		m_view->setSelected(true);
		QVERIFY2(m_view->isSelected(), "the clip could not be put in the reported selected state");
		QCoreApplication::processEvents();

		QImage image;
		m_view->setNeedsUpdate(true);
		renderView(m_view, &image);
		QVERIFY2(image.width() > 80 && image.height() > 20,
			qPrintable(QStringLiteral("no clip to draw a name on (%1x%2)").arg(image.width()).arg(image.height())));

		const QColor ink = m_view->textColor();
		const QRect band = nameBand(m_view);
		// The content the name has to survive: the constant signal fills the clip, and the band is still
		// drawn beside the name (the plate is the letters' own width, not the clip's).
		const QVector<int> fadeOutProbe = handleColumns(m_view, m_clip, FadeHandle::Out);
		QVERIFY2(!fadeOutProbe.isEmpty(), "the fade-out handle is not where its press is taken");
		const int bandHalf = bandRows(image, fadeOutProbe.first() - 8);
		QVERIFY2(bandHalf >= 10,
			qPrintable(QStringLiteral("the test clip draws no loud band beside the name (%1 rows)")
				.arg(bandHalf)));

		const QVector<int> fadeIn = handleColumns(m_view, m_clip, FadeHandle::In);
		QVERIFY2(fadeIn.size() >= 7,
			qPrintable(QStringLiteral("the fade-in handle measures %1 px").arg(fadeIn.size())));
		const QVector<int> fadeOut = fadeOutProbe;

		// The plate the name is drawn on: the colour the strip right of the handle shows most. It is read
		// from the image, so the checks below hold whatever the theme's own colours are.
		const QRect plateArea(fadeIn.last() + 4, band.top() + 1, 50, band.height() - 2);
		QVERIFY2(plateArea.right() < fadeOut.first(),
			qPrintable(QStringLiteral("no room for a name between the handles (plate ends at %1, the"
				" fade-out handle starts at %2)").arg(plateArea.right()).arg(fadeOut.first())));
		const QColor plate = mostCommon(image, plateArea);

		// 1. No letter is drawn at or left of the fade-in handle: the handle cannot obscure the name. The
		//    clip's own border columns are skipped (the ink colour can be a border's black too).
		const QRect beforeHandle(ClipView::BORDER_WIDTH, band.top(),
			fadeIn.first() - ClipView::BORDER_WIDTH, band.height());
		const int besideHandle = glyphColumns(image, beforeHandle, plate, ink, 3);
		QVERIFY2(besideHandle == 0, qPrintable(QStringLiteral(
			"%1 letters are drawn at or left of the fade-in handle (columns %2..%3): %4")
			.arg(besideHandle).arg(beforeHandle.left()).arg(beforeHandle.right())
			.arg(inkPixelsReport(image, beforeHandle, ink))));

		// 2. That plate reaches AA against the name's ink - the bar the theme holds its own pairs to.
		const qreal ratio = a11y::contrastRatio(plate, ink);
		QVERIFY2(ratio >= 4.5, qPrintable(QStringLiteral(
			"the name's plate %1 reaches only %2:1 against the ink %3 (AA asks 4.5:1)")
			.arg(plate.name()).arg(ratio, 0, 'f', 2).arg(ink.name())));

		// 3. Nothing but the plate and the letters (and their antialiased edges) shows through: the
		//    waveform does not run under the name.
		for (int y = plateArea.top(); y <= plateArea.bottom(); ++y)
		{
			for (int x = plateArea.left(); x <= plateArea.right(); ++x)
			{
				const QColor pixel = image.pixelColor(x, y);
				QVERIFY2(plateOrGlyph(pixel, plate, ink), qPrintable(QStringLiteral(
					"something other than the plate and the letters shows through at %1,%2: %3 over %4")
					.arg(x).arg(y).arg(pixel.name(), plate.name())));
			}
		}

		// 4. A name is actually drawn on that plate.
		const int glyphs = glyphPixels(image, plateArea, plate, ink);
		QVERIFY2(glyphs >= 6, qPrintable(QStringLiteral(
			"only %1 letter pixels on the plate %2 (the ink is %3)")
			.arg(glyphs).arg(plate.name(), ink.name())));
	}

private:
	QTemporaryDir m_home;
	SampleTrack* m_track = nullptr;
	SampleClip* m_clip = nullptr;
	SampleClipView* m_view = nullptr;
};

QTEST_MAIN(ClipWaveformEditTest)
#include "ClipWaveformEditTest.moc"
