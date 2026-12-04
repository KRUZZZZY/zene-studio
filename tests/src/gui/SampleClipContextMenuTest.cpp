/*
 * SampleClipContextMenuTest.cpp - the sample clip's own menu opens the Sample Editor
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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

/*! gui-1201: a sample clip's menu opens the Sample Editor. The manual documents the editor
 *  as "Sample Editor (a clip's menu, Sample Editor...)" and docs/KNOWN-LIMITATIONS.md as "A
 *  sample clip's menu opens **Sample Editor...**", and the Inspector's clip menu has offered
 *  it since ED-156 (`ShellCommandMenus::populateClip`). The menu a person right-clicks in
 *  the arrangement (`SampleClipView::constructContextMenu`) did not, so the documented entry
 *  was unreachable from the clip itself.
 *
 *  The first case opens that menu on the real view, finds the entry, triggers it and checks
 *  the editor opened on THAT clip. The second pins the two clip menus to one entry (the same
 *  text and the same `controlCommand` tag), so they cannot drift apart again.
 */

#include <QtTest>

#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include <QDataStream>
#include <QFile>
#include <QFontMetrics>
#include <QHash>
#include <QImage>
#include <QMenu>
#include <QPainter>
#include <QStringList>
#include <QTemporaryDir>
#include <QTimer>

#include <algorithm>
#include <memory>
#include <vector>

#include "ClipEdits.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleClipOverlays.h"
#include "SampleClipView.h"
#include "SampleEditorDialog.h"
#include "SampleFrame.h"
#include "SampleTrack.h"
#include "ShellCommandMenus.h"
#include "Song.h"
#include "SongEditor.h"
#include "TimePos.h"
#include "Track.h"
#include "WcagContrast.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

constexpr tick_t Bar = 192;

const QString kEntry = QStringLiteral("Sample Editor...");

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The arrangement view of @a clip, or null.
SampleClipView* viewOf(const Clip* clip)
{
	for (SampleClipView* view : getGUI()->songEditor()->m_editor->findChildren<SampleClipView*>())
	{
		if (view->getClip() == clip) { return view; }
	}
	return nullptr;
}

//! The context menu that is open now, or null.
QMenu* openMenu()
{
	if (auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget())) { return menu; }
	for (QWidget* top : QApplication::topLevelWidgets())
	{
		auto* candidate = qobject_cast<QMenu*>(top);
		if (candidate != nullptr && candidate->isVisible()) { return candidate; }
	}
	return nullptr;
}

//! The entry called @a text in @a menu, or null.
QAction* entryNamed(const QMenu* menu, const QString& text)
{
	for (QAction* action : menu->actions())
	{
		if (action->text() == text) { return action; }
	}
	return nullptr;
}

//! Every entry @a menu offers, for the failure messages.
QStringList menuTexts(const QMenu* menu)
{
	QStringList texts;
	for (const QAction* action : menu->actions()) { texts << action->text(); }
	return texts;
}

//! The open sample editor of @a clip, or null.
SampleEditorDialog* editorOf(const SampleClip* clip)
{
	for (QWidget* window : QApplication::topLevelWidgets())
	{
		auto* editor = qobject_cast<SampleEditorDialog*>(window);
		if (editor != nullptr && editor->clip() == clip) { return editor; }
	}
	return nullptr;
}

//! What the clip's context menu offered, and what its Sample Editor entry said and did.
struct MenuProbe
{
	bool opened = false;     //!< a menu was on screen while the view handled the event
	bool found = false;      //!< it offered the entry
	bool enabled = false;    //!< the entry could be chosen
	QStringList seen;        //!< every entry it offered
	QString text;            //!< the entry's own text
	QString command;         //!< its controlCommand tag
	QImage image;            //!< the menu as drawn
};

/*! Sends @a target a right-button context-menu event and, inside the menu's own event loop,
 *  reads the entry called @a text - triggering it when @a trigger - then closes the menu. The
 *  action belongs to the menu, which is destroyed when the event returns, so its text and tag
 *  are copied while it is alive. The probe is shared with the timer, so a menu that never
 *  opens cannot leave it dangling. */
MenuProbe probeClipMenu(QWidget* target, const QString& text, bool trigger)
{
	const auto probe = std::make_shared<MenuProbe>();
	QTimer::singleShot(0, target, [probe, text, trigger] {
		QMenu* menu = openMenu();
		if (menu == nullptr) { return; }
		probe->opened = true;
		probe->seen = menuTexts(menu);
		probe->image = menu->grab().toImage();
		if (QAction* entry = entryNamed(menu, text))
		{
			probe->found = true;
			probe->enabled = entry->isEnabled();
			probe->text = entry->text();
			probe->command = entry->property("controlCommand").toString();
			if (trigger) { entry->trigger(); }
		}
		menu->close();
	});
	const QPoint at(target->width() / 2, target->height() / 2);
	QContextMenuEvent context(QContextMenuEvent::Mouse, at, target->mapToGlobal(at), Qt::NoModifier);
	QCoreApplication::sendEvent(target, &context);
	return *probe;
}

//! "Sample Editor..." was not there: what was, and whether the menu opened at all.
QString missingEntry(const MenuProbe& probe)
{
	return QStringLiteral("the sample clip's menu offers no '%1' (menu opened: %2): %3")
		.arg(kEntry, probe.opened ? QStringLiteral("yes") : QStringLiteral("no"),
			probe.seen.join(QStringLiteral(" | ")));
}

/*! Writes the open menu and the editor it opened side by side to $ZENE_EVIDENCE_PNG when
 *  that is set - the screenshot a reviewer reads the driven interaction from. */
void saveEvidence(const QImage& menuImage, const QImage& editorImage)
{
	const QByteArray path = qgetenv("ZENE_EVIDENCE_PNG");
	if (path.isEmpty() || menuImage.isNull() || editorImage.isNull()) { return; }
	const int gap = 16;
	QImage combined(menuImage.width() + editorImage.width() + gap,
		std::max(menuImage.height(), editorImage.height()), QImage::Format_ARGB32_Premultiplied);
	combined.fill(Qt::transparent);
	QPainter painter(&combined);
	painter.drawImage(0, 0, menuImage);
	painter.drawImage(menuImage.width() + gap, 0, editorImage);
	painter.end();
	combined.save(QString::fromLocal8Bit(path), "PNG");
}

void renderView(SampleClipView* view, QImage* image)
{
	*image = QImage(view->size(), QImage::Format_ARGB32_Premultiplied);
	image->fill(Qt::transparent);
	QPainter painter(image);
	view->render(&painter);
	painter.end();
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

int colourDistance(const QColor& a, const QColor& b)
{
	return std::abs(a.red() - b.red()) + std::abs(a.green() - b.green()) + std::abs(a.blue() - b.blue());
}

//! How many pixels of @a area are nearer the ink than the plate: the letters' own strokes, antialiased or
//! not (at 11 px a glyph's core is often a blend, never exactly the ink).
int glyphPixels(const QImage& image, const QRect& area, const QColor& plate, const QColor& ink)
{
	int count = 0;
	const QRect inside = area.intersected(image.rect());
	for (int y = inside.top(); y <= inside.bottom(); ++y)
	{
		for (int x = inside.left(); x <= inside.right(); ++x)
		{
			const QColor pixel = image.pixelColor(x, y);
			if (pixel != plate && colourDistance(pixel, ink) < colourDistance(pixel, plate)) { ++count; }
		}
	}
	return count;
}

//! The columns of @a area holding a letter STROKE: @a minRows or more pixels nearer the ink than the
//! plate (a glyph's stem, antialiased or not). A single-row overlay dash is not a letter.
int glyphColumns(const QImage& image, const QRect& area, const QColor& plate, const QColor& ink, int minRows)
{
	int columns = 0;
	const QRect inside = area.intersected(image.rect());
	for (int x = inside.left(); x <= inside.right(); ++x)
	{
		int rows = 0;
		for (int y = inside.top(); y <= inside.bottom(); ++y)
		{
			const QColor pixel = image.pixelColor(x, y);
			if (pixel != plate && colourDistance(pixel, ink) < colourDistance(pixel, plate)) { ++rows; }
		}
		if (rows >= minRows) { ++columns; }
	}
	return columns;
}

//! The rows of column @a x that share the column's most common colour: the waveform's own band, which a
//! single dashed gain-line row does not break.
int bandRows(const QImage& image, int x)
{
	QHash<QRgb, int> counts;
	for (int y = 2; y < image.height() - 1; ++y) { ++counts[image.pixel(x, y)]; }
	int best = 0;
	for (auto it = counts.constBegin(); it != counts.constEnd(); ++it) { best = std::max(best, it.value()); }
	return best;
}

//! One interval of the clip's name band: the colour it shows most (the plate a name is drawn on) and how
//! many of its columns hold a letter STEM.
struct StripProbe
{
	QRect strip;
	QColor plate;
	int stems = 0;
};

//! Reads @a strip out of @a image: its most common colour is the plate, then the letters are counted
//! against that plate and @a ink. A stem is six ink rows in one column: a fade ramp or a gain dash is ONE
//! thin line and never fills that many, so a strip with no letter in it reports no stems.
StripProbe probeStrip(const QImage& image, const QRect& strip, const QColor& ink)
{
	StripProbe probe;
	probe.strip = strip;
	probe.plate = mostCommon(image, strip);
	probe.stems = glyphColumns(image, strip, probe.plate, ink, 6);
	return probe;
}

//! The first and last column of @a area whose own most common colour is @a plate: where the plate the
//! name is drawn on actually is. -1, -1 when no column shows it.
QPair<int, int> plateSpan(const QImage& image, const QRect& area, const QColor& plate)
{
	int first = -1;
	int last = -1;
	for (int x = area.left(); x <= area.right(); ++x)
	{
		if (mostCommon(image, QRect(x, area.top(), 1, area.height())) != plate) { continue; }
		if (first < 0) { first = x; }
		last = x;
	}
	return {first, last};
}

} // namespace

class SampleClipContextMenuTest : public QObject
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

	void init()
	{
		Engine::getSong()->clearProject();
		m_track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
		QVERIFY(m_track != nullptr);
		// A clip wide enough to right-click in: a whole bar at a readable zoom.
		QVERIFY(run(QStringLiteral("arrangement.zoom"), {{QStringLiteral("pixels_per_bar"), 160},
			{QStringLiteral("anchor"), QStringLiteral("start")}}).ok);
		QVERIFY(run(QStringLiteral("arrangement.scroll"), {{QStringLiteral("position"), 0}}).ok);
		m_clip = dynamic_cast<SampleClip*>(m_track->createClip(TimePos(0)));
		QVERIFY(m_clip != nullptr);
		m_clip->setAutoResize(false);
		m_clip->changeLength(TimePos(Bar));
		const int rate = static_cast<int>(Engine::audioEngine()->outputSampleRate());
		std::vector<SampleFrame> frames(static_cast<std::size_t>(Bar) * Engine::framesPerTick(rate), SampleFrame(0.6f, 0.6f));
		m_clip->setSampleBuffer(std::make_shared<SampleBuffer>(frames.data(), frames.size(), rate));
		QCoreApplication::processEvents();
		m_view = viewOf(m_clip);
		QVERIFY2(m_view != nullptr, "the clip has no view in the arrangement");
		QVERIFY2(m_view->width() > 4, qPrintable(QStringLiteral("the clip is %1 px wide").arg(m_view->width())));
	}

	void cleanup()
	{
		for (QWidget* window : QApplication::topLevelWidgets())
		{
			auto* editor = qobject_cast<SampleEditorDialog*>(window);
			if (editor != nullptr) { editor->close(); }  // WA_DeleteOnClose: closing deletes it
		}
		QCoreApplication::processEvents();
		m_clip = nullptr;
		m_track = nullptr;
		m_view = nullptr;
	}

	//! gui-1201: the menu a person right-clicks on a sample clip offers Sample Editor..., and
	//! the entry opens the editor on THAT clip - not on another one and not on nothing.
	void theArrangementClipMenuOpensTheSampleEditor()
	{
		const MenuProbe probe = probeClipMenu(m_view, kEntry, true);
		QVERIFY2(probe.found, qPrintable(missingEntry(probe)));
		QVERIFY2(probe.enabled, "the Sample Editor entry is shown but disabled");
		QCOMPARE(probe.command, QStringLiteral("sample.edit_range"));

		SampleEditorDialog* editor = editorOf(m_clip);
		QVERIFY2(editor != nullptr, "triggering the entry opened no Sample Editor on the clip");
		QCOMPARE(editor->clip(), m_clip);
		// Painted before it is grabbed, so the evidence shows the editor's own waveform.
		QCoreApplication::processEvents();
		editor->repaint();
		saveEvidence(probe.image, editor->grab().toImage());
	}

	//! The two clip menus offer the same entry - the arrangement's own and the Inspector's
	//! (ShellCommandMenus::populateClip) - so the one command tag cannot drift between them.
	void bothClipMenusOfferTheSameEntry()
	{
		QMenu inspector;
		ShellCommandMenus::populateClip(&inspector, m_clip);
		QAction* sibling = entryNamed(&inspector, kEntry);
		QVERIFY2(sibling != nullptr, "the Inspector's clip menu lost its Sample Editor entry");

		const MenuProbe probe = probeClipMenu(m_view, kEntry, true);
		QVERIFY2(probe.found, qPrintable(missingEntry(probe)));
		QCOMPARE(probe.text, sibling->text());
		QCOMPARE(probe.command, sibling->property("controlCommand").toString());
	}

	/*! gui-1202 (flip b-split-to-stems-quality-menu, check D-WAV "illegible name"): the name of a clip
	 *  whose audio fills the wave rect is drawn on its own plate - right of the fade-in handle and clear of
	 *  the fade-out one - and that plate reaches the AA ratio the theme's own text pairs are held to
	 *  (DesignTokens' "clip name on a sample clip", include/WcagContrast.h). The SELECTED state is the one
	 *  the sweep captured, and its darker body is where a dark name was hardest to read. */
	void aSelectedClipsNameStaysLegibleOverItsWaveform()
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
		// The content the name has to survive: the constant signal still paints its band beside the name.
		const QVector<int> fadeOut = handleColumns(m_view, m_clip, FadeHandle::Out);
		QVERIFY2(!fadeOut.isEmpty(), "the fade-out handle is not where its press is taken");
		const int bandHalf = bandRows(image, fadeOut.first() - 8);
		QVERIFY2(bandHalf >= 10,
			qPrintable(QStringLiteral("the test clip draws no loud band beside the name (%1 rows)").arg(bandHalf)));

		const QVector<int> fadeIn = handleColumns(m_view, m_clip, FadeHandle::In);
		QVERIFY2(fadeIn.size() >= 7, qPrintable(QStringLiteral("the fade-in handle measures %1 px").arg(fadeIn.size())));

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
			"%1 letters are drawn at or left of the fade-in handle (columns %2..%3)")
			.arg(besideHandle).arg(beforeHandle.left()).arg(beforeHandle.right())));

		// 2. That plate reaches AA against the name's ink - the bar the theme holds its own pairs to.
		const qreal ratio = a11y::contrastRatio(plate, ink);
		QVERIFY2(ratio >= 4.5, qPrintable(QStringLiteral(
			"the name's plate %1 reaches only %2:1 against the ink %3 (AA asks 4.5:1)")
			.arg(plate.name()).arg(ratio, 0, 'f', 2).arg(ink.name())));

		// 3. A name is actually drawn on that plate.
		const int glyphs = glyphPixels(image, plateArea, plate, ink);
		QVERIFY2(glyphs >= 6, qPrintable(QStringLiteral("only %1 letter pixels on the plate %2 (the ink is %3)")
			.arg(glyphs).arg(plate.name(), ink.name())));
	}

	/*! gui-1202 round 3 (the review's regression): a clip's two fade handles can be dragged until they
	 *  MEET - `clip.set_fade` refuses only a fade_in + fade_out pair whose sum EXCEEDS the clip's length
	 *  (ControlCommandsClipEdits.cpp:252-260), and a drag stops at the other handle. The name must stay on
	 *  such a clip, in the room to one side of the pair, instead of vanishing because the room BETWEEN the
	 *  handles is gone. */
	void aMetFadeHandlesNameIsStillDrawnClearOfThem()
	{
		const QString wav = m_home.filePath(QStringLiteral("met-fade-clip.wav"));
		QVERIFY2(writeConstantWave(wav, 44100, 44100, 19660), "the fixture WAV could not be written");
		m_clip->setSampleFile(wav);
		m_clip->setAutoResize(false);
		m_clip->changeLength(TimePos(Bar));
		const ControlResult faded = run(QStringLiteral("clip.set_fade"),
			{{QStringLiteral("clip"), control::clipIdOf(m_clip)},
				{QStringLiteral("fade_in"), Bar / 2}, {QStringLiteral("fade_out"), Bar / 2}});
		QVERIFY2(faded.ok, "clip.set_fade refused a fade pair that exactly fills the clip");
		QCoreApplication::processEvents();

		const ClipOverlayFrame frame = m_view->warpOverlayFrame(0);
		const int ticks = m_clip->length().getTicks();
		const ClipEdits& edits = m_clip->clipEdits();
		const int inX = frame.xOrigin + static_cast<int>((edits.fadeInOffsetTicks + edits.fadeInTicks) * frame.pixelsPerTick);
		const int outX = frame.xOrigin + static_cast<int>((ticks - edits.fadeOutOffsetTicks - edits.fadeOutTicks) * frame.pixelsPerTick);
		const QRect fadeIn(inX - 3, frame.top, 7, 7);
		const QRect fadeOut(outX - 3, frame.top, 7, 7);
		QVERIFY2(fadeOut.left() - fadeIn.right() <= 1, qPrintable(QStringLiteral(
			"the fades did not meet (fade-in ends at %1, fade-out starts at %2)")
			.arg(fadeIn.right()).arg(fadeOut.left())));

		QImage image;
		m_view->setNeedsUpdate(true);
		renderView(m_view, &image);
		QVERIFY2(image.width() > 80, qPrintable(QStringLiteral("no wide clip to name (%1 px)").arg(image.width())));

		const QColor ink = m_view->textColor();
		const QRect band = nameBand(m_view);
		const int handleLeft = std::min(fadeIn.left(), fadeOut.left());
		const int handleRight = std::max(fadeIn.right(), fadeOut.right());
		// The two intervals a name can be drawn in now: the clip's body left of the pair, and right of it.
		const StripProbe left = probeStrip(image, QRect(ClipView::BORDER_WIDTH, band.top(),
			handleLeft - ClipView::BORDER_WIDTH, band.height()), ink);
		const StripProbe right = probeStrip(image, QRect(handleRight + 1, band.top(),
			image.width() - ClipView::BORDER_WIDTH - 1 - handleRight, band.height()), ink);
		const StripProbe& shown = right.stems >= left.stems ? right : left;

		// 1. A name is drawn somewhere beside the handles - the regression: it used to be drawn nowhere.
		QVERIFY2(shown.stems >= 2, qPrintable(QStringLiteral(
			"the name is drawn nowhere on a wide clip whose fade handles meet (left strip %1..%2: %3 stems,"
			" right strip %4..%5: %6 stems)")
			.arg(left.strip.left()).arg(left.strip.right()).arg(left.stems)
			.arg(right.strip.left()).arg(right.strip.right()).arg(right.stems)));
		// 2. It is legible where it was drawn: the plate under the letters reaches the AA ratio.
		const qreal ratio = a11y::contrastRatio(shown.plate, ink);
		QVERIFY2(ratio >= 4.5, qPrintable(QStringLiteral(
			"the name's plate %1 reaches only %2:1 against the ink %3 (AA asks 4.5:1)")
			.arg(shown.plate.name()).arg(ratio, 0, 'f', 2).arg(ink.name())));
		// 3. And the plate it is drawn on stays clear of both handles: the handles are ink-coloured
		//    squares themselves, so what is checked is the PLATE's own columns, not the letters'.
		const QPair<int, int> plateAt = plateSpan(image, QRect(ClipView::BORDER_WIDTH, band.top(),
			image.width() - 2 * ClipView::BORDER_WIDTH, band.height()), shown.plate);
		QVERIFY2(plateAt.first >= 0, qPrintable(QStringLiteral(
			"no column of the name band shows the plate %1").arg(shown.plate.name())));
		QVERIFY2(plateAt.second < handleLeft || plateAt.first > handleRight, qPrintable(QStringLiteral(
			"the plate is drawn under the met fade handles (plate %1..%2, handles %3..%4)")
			.arg(plateAt.first).arg(plateAt.second).arg(handleLeft).arg(handleRight)));
	}

private:
	QTemporaryDir m_home;
	SampleTrack* m_track = nullptr;
	SampleClip* m_clip = nullptr;
	SampleClipView* m_view = nullptr;
};

QTEST_MAIN(SampleClipContextMenuTest)
#include "SampleClipContextMenuTest.moc"
