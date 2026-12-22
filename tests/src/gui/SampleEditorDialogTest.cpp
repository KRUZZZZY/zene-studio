/*
 * SampleEditorDialogTest.cpp - the sample editor's typed range, zoom and handles (0.5.0 theme 15)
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

/*! 0.5.0 theme 15: the sample editor's range as Start, End and Length fields - read and typed in time, bars|beats
 *  or samples, stepped by the arrow keys - the waveform's zoom and edge handles, and the operations acting on
 *  exactly the range the fields show, a refusal leaving it as it was. */

#include <QtTest>

#include <QDoubleSpinBox>
#include <QFile>
#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QApplication>
#include <QFileDialog>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimer>

#include <cmath>
#include <limits>
#include <vector>

#include "AccessibleCanvas.h"
#include "ControlRegistry.h"
#include "Editor.h"
#include "Clipboard.h"
#include "Engine.h"
#include "Graph.h"
#include "ProjectJournal.h"
#include "Sample.h"
#include "FileDialog.h"
#include "Graph.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleEditorDialog.h"
#include "SampleThumbnail.h"
#include "SampleTrack.h"
#include "Song.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

constexpr int Rate = 44100;

class TestEditor final : public Editor
{
public:
	TestEditor() : Editor() {}

protected:
	void play() override {}
};

//! A clip of one second of a quiet tone at 44.1 kHz.
SampleClip* toneClip(Track* track)
{
	std::vector<SampleFrame> frames;
	for (int i = 0; i < Rate; ++i)
	{
		const auto v = static_cast<float>(0.25 * std::sin(2.0 * M_PI * 220.0 * i / Rate));
		frames.emplace_back(v, v);
	}
	auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
	clip->setSampleBuffer(std::make_shared<SampleBuffer>(frames.data(), frames.size(), Rate));
	return clip;
}

SampleFrameField* field(QWidget* dialog, const QString& name)
{
	// SampleFrameField has no Q_OBJECT of its own, so it is found through its base class and the accessible name.
	// The base is a QDoubleSpinBox since frames became 64-bit (a QSpinBox's value cannot pass INT_MAX).
	for (auto* spinBox : dialog->findChildren<QDoubleSpinBox*>())
	{
		auto* candidate = dynamic_cast<SampleFrameField*>(spinBox);
		if (candidate != nullptr && candidate->accessibleName() == name) { return candidate; }
	}
	return nullptr;
}

QPushButton* button(QWidget* dialog, const QString& text)
{
	for (auto* candidate : dialog->findChildren<QPushButton*>())
	{
		if (candidate->text() == text) { return candidate; }
	}
	return nullptr;
}

void type(SampleFrameField* into, const QString& text)
{
	into->setFocus();
	into->selectAll();
	QTest::keyClicks(into, text);
	QTest::keyClick(into, Qt::Key_Enter);
}

class TestGraph final : public Graph
{
public:
	using Graph::Graph;

	void deliverDrop(QDropEvent* event) { dropEvent(event); }
	void deliverDragEnter(QDragEnterEvent* event) { dragEnterEvent(event); }
	void deliverMove(QMouseEvent* event) { mouseMoveEvent(event); }
};

//! Sends one mouse event straight to the widget, so the button state is exactly
//! what the test says and does not depend on QTest's internal button tracking.
void sendMouse(Graph& graph, QEvent::Type type, QPoint pos,
	Qt::MouseButton button, Qt::MouseButtons buttons)
{
	QMouseEvent event(type, QPointF(pos), QPointF(pos), button, buttons, Qt::NoModifier);
	QCoreApplication::sendEvent(&graph, &event);
}

std::vector<float> samplesOf(Graph& graph)
{
	return std::vector<float>(graph.model()->samples(), graph.model()->samples() + graph.model()->length());
}

//! The pixels the waveform paints at @a x, @a y, so a test reads the state a person would see.
QColor waveformPixelAt(SampleSelectionView* view, int x, int y)
{
	return view->grab().toImage().pixelColor(x, y);
}

//! Save the whole editor as this run's GUI evidence; ctest runs in the build tree, so it lands there.
bool saveEditorShot(QWidget* dialog, const QString& name)
{
	return dialog->grab().save(QDir::current().filePath(name));
}

//! A source longer than an int can count: what the waveform and the range fields have to show whole.
constexpr qint64 kWideFrames = static_cast<qint64>(std::numeric_limits<int>::max()) + 4096;

//! Optional: the run that produced a review's screenshot names the file (ZENE_SAMPLE_EDITOR_SHOT).
void saveShot(QWidget* dialog)
{
	const QString path = qEnvironmentVariable("ZENE_SAMPLE_EDITOR_SHOT");
	if (!path.isEmpty()) { dialog->grab().save(path); }
}

//! The whole source as the selection's end: ten percent of it, so the band is easy to see at a glance.
//! The clip's own (small) buffer stands in for the length: the stated count is what the zoom arithmetic
//! reads, and the thumbnail it paints is that buffer's, which is what an empty thumbnail cannot do.
void selectTheEndOfTheLargestSource(SampleSelectionView* view, SampleClip* clip)
{
	const qint64 frames = std::numeric_limits<int>::max();
	view->setClip(clip, frames);
	view->setRange(frames - frames / 10, frames);
}

//! How many columns of @a image carry waveform ink away from the centre line. Silence draws a
//! flat centre line in the text colour, so counting the middle row cannot tell silence from a
//! tone; a tone's peaks reach the rows above and below centre, where neither the flat tint, the
//! background nor the silence line appear. The waveform ink is the brightest colour in the image
//! that is not confined to the image's own edges: the selection handles sit on the border columns
//! in every row, so a colour seen only in the first/last few columns is handle ink, never tone.
//! Tone columns are those holding such a colour away from the centre. An empty paint (the
//! waveform clipped entirely away) leaves the off-centre rows in background/tint only.
int waveformInkColumns(const QImage& image)
{
	const int edge = std::min(6, image.width() / 20);
	QColor waveform;
	for (int y = 0; y < image.height(); ++y)
	{
		for (int x = edge; x < image.width() - edge; ++x)
		{
			const QColor ink = image.pixelColor(x, y);
			if (ink.lightness() > waveform.lightness()) { waveform = ink; }
		}
	}
	if (waveform.lightness() <= 140) { return 0; }
	const int centre = image.height() / 2;
	const int reach = std::max(2, image.height() / 8);
	int columns = 0;
	for (int x = edge; x < image.width() - edge; ++x)
	{
		bool inkedOffCentre = false;
		for (int y = 0; y < image.height() && !inkedOffCentre; ++y)
		{
			if (std::abs(y - centre) >= reach && image.pixelColor(x, y) == waveform) { inkedOffCentre = true; }
		}
		if (inkedOffCentre) { ++columns; }
	}
	return columns;
}

//! Zoom @a view over the last @a span frames ending at @a end: the close zoom a person reaches with
//! Ctrl+wheel / zoom-to-selection at the source's end. Zoom-to-selection pads the span by a twentieth
//! either side, so the shown window is a little wider than @a span (and clamped to the source).
void zoomToSourceEnd(SampleSelectionView* view, qint64 end, qint64 span)
{
	view->setRange(end - span, end);
	view->zoomToSelection();
	QVERIFY(view->viewFrames() > span);
	QVERIFY(view->viewFrom() + view->viewFrames() >= end);
}

//! A clip whose buffer marks position: silent for its first half, a loud tone for its second. A
//! close zoom at the source's end must paint the tone; at its start, only the centre silence line.
//! (The wide-source fixture states the length without the buffer; this buffer is the audio that
//! length stands for, scaled to what a test can hold, so position is honestly distinguishable.)
SampleClip* markedClip(Track* track)
{
	std::vector<SampleFrame> frames;
	frames.reserve(Rate);
	for (int i = 0; i < Rate; ++i)
	{
		const float v = i >= Rate / 2 ? static_cast<float>(0.9 * std::sin(2.0 * M_PI * 220.0 * i / Rate)) : 0.0f;
		frames.emplace_back(v, v);
	}
	auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
	clip->setSampleBuffer(std::make_shared<SampleBuffer>(frames.data(), frames.size(), Rate));
	return clip;
}

} // namespace

class SampleEditorDialogTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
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
		m_clip = toneClip(m_track);
		m_dialog = new SampleEditorDialog(m_clip);
		m_dialog->setAttribute(Qt::WA_DeleteOnClose, false);
		m_dialog->resize(800, 360);
		m_dialog->show();
		QVERIFY(QTest::qWaitForWindowExposed(m_dialog));
		m_dialog->setUnit(samplerange::Unit::Time);
	}

	void cleanup()
	{
		delete m_dialog;
		m_dialog = nullptr;
		delete m_clip;
		m_clip = nullptr;
	}

	void lastPlayedEditorClearsWhenDestroyed()
	{
		auto* editor = new TestEditor;
		editor->togglePlayStop();
		QCOMPARE(Editor::lastPlayedEditor(), static_cast<Editor*>(editor));

		delete editor;
		QVERIFY(Editor::lastPlayedEditor() == nullptr);
	}

	void editorOwnsOnlyItsTransportToolbar()
	{
		TestEditor editor;
		QCOMPARE(editor.findChildren<DropToolBar*>(QString(), Qt::FindDirectChildrenOnly).size(), 1);
	}

	void openForGivesEveryDialogAView()
	{
		// new-p21-61: window.sample_editor's applyZoom was reported to dereference a possibly null view. The view is a
		// member built in the constructor's initialiser list, so a dialog from openFor - new or reopened - always has one.
		SampleClip* clip = toneClip(m_track);
		SampleEditorDialog* dialog = SampleEditorDialog::openFor(clip, nullptr);
		QVERIFY(dialog != nullptr);
		QVERIFY(dialog->view() != nullptr);
		QCOMPARE(dialog->clip(), clip);
		QCOMPARE(SampleEditorDialog::openFor(clip, nullptr), dialog);
		QVERIFY(dialog->view() != nullptr);
		delete dialog;
		delete clip;
	}

	//! new-p9-61: the editor is opened with a raw clip pointer over the main window, so it can outlive
	//! that clip. Deleting the clip must close/clear the editor: a still-visible editor with the dead
	//! clip's stale frames and live edit buttons is the reported bug.
	void editorClosesAndClearsWhenItsClipIsDeleted()
	{
		SampleClip* clip = toneClip(m_track);
		SampleEditorDialog* dialog = SampleEditorDialog::openFor(clip, nullptr);
		QVERIFY(dialog != nullptr);
		// Keep the object after its close so the cleared state itself can be inspected.
		dialog->setAttribute(Qt::WA_DeleteOnClose, false);
		QPointer<SampleEditorDialog> guarded = dialog;
		QVERIFY(dialog->isVisible());
		dialog->setRange(1000, 5000);
		QVERIFY(button(dialog, QStringLiteral("Silence"))->isEnabled());

		delete clip;
		clip = nullptr;
		QCoreApplication::processEvents();

		QVERIFY(guarded != nullptr);
		QCOMPARE(guarded->clip(), static_cast<SampleClip*>(nullptr));
		QVERIFY2(!guarded->isVisible(), "the sample editor stayed open after its clip was deleted");
		QCOMPARE(guarded->view()->frames(), 0);
		QVERIFY2(!button(guarded, QStringLiteral("Silence"))->isEnabled(),
			"edit buttons stayed enabled for a deleted clip");
		delete dialog;
	}

	void undoOfADeleteRedrawsTheOpenEditorAtTheRestoredLength()
	{
		// gui-1202: Ctrl+Z restores the clip's audio, and the open editor must show it, not the edited source.
		m_dialog->setRange(1000, 5000);
		QTest::mouseClick(button(m_dialog, QStringLiteral("Delete")), Qt::LeftButton);
		QCOMPARE(m_dialog->view()->frames(), Rate - 4000);

		Engine::projectJournal()->undo();

		QCOMPARE(static_cast<int>(m_clip->sample().sampleSize()), Rate);
		QCOMPARE(m_dialog->view()->frames(), Rate);
	}

	void undoOfAFadeRedrawsTheOpenWaveform()
	{
		// The same length after the undo: only the drawn waveform tells a stale thumbnail from the restored one.
		// The open view, as the undo left it, must look the way an explicit redraw of the restored clip does.
		m_dialog->setRange(0, Rate);
		QTest::mouseClick(button(m_dialog, QStringLiteral("Fade In")), Qt::LeftButton);
		const QImage faded = m_dialog->view()->grab().toImage();

		Engine::projectJournal()->undo();

		const QImage afterUndo = m_dialog->view()->grab().toImage();
		m_dialog->view()->setClip(m_clip);
		QVERIFY(afterUndo != faded);
		QVERIFY(afterUndo == m_dialog->view()->grab().toImage());
	}

	void graphClickAtFivePixelHeightKeepsSamplesFinite()
	{
		Graph graph(nullptr, Graph::Style::Linear, 16, 5);
		graph.setFixedSize(16, 5);
		graph.show();
		QVERIFY(QTest::qWaitForWindowExposed(&graph));
		QCOMPARE(graph.height(), 5);

		QTest::mouseClick(&graph, Qt::LeftButton, Qt::NoModifier, QPoint(2, 2));

		QVERIFY(std::isfinite(graph.model()->samples()[0]));
	}

	void graphDrawAtFivePixelHeightKeepsSamplesFinite()
	{
		Graph graph(nullptr, Graph::Style::Linear, 16, 5);
		graph.setFixedSize(16, 5);
		graph.show();
		QVERIFY(QTest::qWaitForWindowExposed(&graph));
		QCOMPARE(graph.height(), 5);

		QTest::mousePress(&graph, Qt::LeftButton, Qt::NoModifier, QPoint(2, 3));
		std::vector<float> samples(static_cast<std::size_t>(graph.model()->length()), 0.25f);
		graph.model()->setSamples(samples.data());
		QTest::mouseMove(&graph, QPoint(3, 2));
		QTest::mouseRelease(&graph, Qt::LeftButton, Qt::NoModifier, QPoint(3, 2));

		QVERIFY(std::isfinite(graph.model()->samples()[0]));
	}

	void zoomingPastCachedThumbnailStillDrawsTheWaveform()
	{
		std::vector<SampleFrame> frames(100);
		std::fill(frames.begin() + 10, frames.end(), SampleFrame(0.5f, 0.5f));
		const Sample sample{std::make_shared<SampleBuffer>(frames.data(), frames.size(), Rate)};
		const SampleThumbnail thumbnail{sample};
		QImage image(21, 20, QImage::Format_ARGB32_Premultiplied);
		image.fill(Qt::transparent);
		QPainter painter(&image);
		painter.setPen(Qt::white);
		thumbnail.visualize({.sampleRect = image.rect()}, painter);
		painter.end();

		QCOMPARE(image.pixelColor(10, 4), QColor(Qt::white));

		// The invalid reverse-iterator read can appear to work in a release build; pin its bound to the selected source.
		QFile implementation(QStringLiteral("../../src/gui/SampleThumbnail.cpp"));
		QVERIFY(implementation.open(QIODevice::ReadOnly));
		const QByteArray source = implementation.readAll();
		const auto boundsStart = source.indexOf("const auto beginIndex");
		const auto aggregationStart = source.indexOf("auto minPeak", boundsStart);
		QVERIFY(boundsStart >= 0 && aggregationStart > boundsStart);
		const auto bounds = source.mid(boundsStart, aggregationStart - boundsStart);
		QVERIFY(bounds.contains("finerThumbnailWidth - 1"));
		QVERIFY(!bounds.contains("finerThumbnail->"));
	}

	void originalBufferFallbackAggregatesEveryInterleavedChannel()
	{
		std::vector<SampleFrame> frames(100);
		std::fill(frames.begin(), frames.begin() + 50, SampleFrame(0.5f, 0.5f));
		std::fill(frames.begin() + 50, frames.end(), SampleFrame(-0.5f, -0.5f));
		const Sample sample{std::make_shared<SampleBuffer>(frames.data(), frames.size(), Rate)};
		const SampleThumbnail thumbnail{sample};
		QImage image(21, 20, QImage::Format_ARGB32_Premultiplied);
		image.fill(Qt::transparent);
		QPainter painter(&image);
		painter.setPen(QPen(Qt::white, 3));
		thumbnail.visualize({.sampleRect = image.rect()}, painter);
		painter.end();

		// Past the finest cached thumbnail the original buffer is read as frames: column 10 spans frames 47..52,
		// which straddle the sign change, so both halves of the interleaved sample must reach the waveform.
		QCOMPARE(image.pixelColor(10, 6), QColor(Qt::white));
		QCOMPARE(image.pixelColor(10, 14), QColor(Qt::white));
	}

	void originalBufferFallbackKeepsFirstFrameLargerChannelPeak()
	{
		// At 25 pixels a 100-frame sample has exactly four frames per column, so column 10 is frames 40..43 and
		// its neighbours (frames 36..39 and 44..47) are silent. Frame 40 has unequal channels; its larger value is the
		// column's positive peak, and the later frames stay below it, so only the first frame can supply that peak.
		std::vector<SampleFrame> frames(100);
		frames[40] = SampleFrame(0.8f, 0.2f);
		std::fill(frames.begin() + 41, frames.begin() + 44, SampleFrame(-0.5f, -0.5f));
		const Sample sample{std::make_shared<SampleBuffer>(frames.data(), frames.size(), Rate)};
		const SampleThumbnail thumbnail{sample};
		QImage image(25, 40, QImage::Format_ARGB32_Premultiplied);
		image.fill(Qt::transparent);
		QPainter painter(&image);
		painter.setPen(QPen(Qt::white, 3));
		thumbnail.visualize({.sampleRect = image.rect()}, painter);
		painter.end();

		// Column 10 runs from +0.8 (row 3) down to -0.5 (row 29); both extremes must reach the waveform.
		QCOMPARE(image.pixelColor(10, 3), QColor(Qt::white));
		QCOMPARE(image.pixelColor(10, 29), QColor(Qt::white));
	}

	void originalBufferFallbackReachesTheSamplesFinalFrame()
	{
		// At 25 pixels a 100-frame sample has exactly four frames per column, so the last column is frames 96..99 and
		// only the sample's final frame carries a peak. Nothing else can supply that column's maximum.
		std::vector<SampleFrame> frames(100);
		frames.back() = SampleFrame(0.8f, 0.8f);
		const Sample sample{std::make_shared<SampleBuffer>(frames.data(), frames.size(), Rate)};
		const SampleThumbnail thumbnail{sample};
		QImage image(25, 40, QImage::Format_ARGB32_Premultiplied);
		image.fill(Qt::transparent);
		QPainter painter(&image);
		painter.setPen(QPen(Qt::white, 3));
		thumbnail.visualize({.sampleRect = image.rect()}, painter);
		painter.end();

		// The last column must reach +0.8 at row 3 instead of stopping at the zero line.
		QCOMPARE(image.pixelColor(24, 3), QColor(Qt::white));
	}

	void textReadsAndTypesInEachUnit()
	{
		const samplerange::Context ctx{Rate, 0};
		using samplerange::Unit;
		QCOMPARE(samplerange::frameText(66150, ctx, Unit::Time), QStringLiteral("0:01.500"));
		QCOMPARE(samplerange::frameText(100, ctx, Unit::Samples), QStringLiteral("100 smp"));
		qint64 frame = 0;
		QVERIFY(samplerange::frameFromText(QStringLiteral("1:02.5"), ctx, Unit::Time, &frame));
		QCOMPARE(frame, qint64{62500} * Rate / 1000);
		QVERIFY(samplerange::frameFromText(QStringLiteral("0.25 s"), ctx, Unit::Samples, &frame));  // a suffix names its unit
		QCOMPARE(frame, qint64{Rate / 4});
		// The clock format does not skip the suffix: a colon and a "s" word name the same unit together.
		QVERIFY(samplerange::frameFromText(QStringLiteral("1:02.500 s"), ctx, Unit::Time, &frame));
		QCOMPARE(frame, qint64{62500} * Rate / 1000);
		QVERIFY(samplerange::frameFromText(QStringLiteral("1:02 sec"), ctx, Unit::Time, &frame));
		QCOMPARE(frame, qint64{62} * Rate);
		QVERIFY(samplerange::frameFromText(QStringLiteral("0:30 s"), ctx, Unit::Time, &frame));
		QCOMPARE(frame, qint64{30} * Rate);
		QVERIFY(samplerange::frameFromText(QStringLiteral("2756 smp"), ctx, Unit::Time, &frame));
		QCOMPARE(frame, qint64{2756});
		QVERIFY(samplerange::frameFromText(QStringLiteral("300"), ctx, Unit::Samples, &frame));
		QCOMPARE(frame, qint64{300});
		QVERIFY(!samplerange::frameFromText(QStringLiteral("soon"), ctx, Unit::Time, &frame));
		QVERIFY(!samplerange::frameFromText(QStringLiteral("1:75"), ctx, Unit::Time, &frame));
		// Bars|beats at the song's tempo from the clip's start: bar 2 is one bar of the song's time in.
		QVERIFY(samplerange::frameFromText(QStringLiteral("2.1.1"), ctx, Unit::BarsBeats, &frame));
		QCOMPARE(frame, std::llround(Engine::getSong()->secondsAtTick(Engine::getSong()->ticksPerBar()) * Rate));
		QCOMPARE(samplerange::unitFor(musicaltime::Format::Ticks), Unit::Samples);
	}

	//! A typed time reaches frames through one conversion. Before the fix it was llround'ed
	//! unconditionally: a value whose frames overflow qint64 was accepted (on x86-64 as the most
	//! negative frame, which the field then clamped to its minimum, so the range jumped to 0), and a
	//! value past double's range failed toDouble and read as zero. Both are refused now, while the
	//! largest representable times and the bounded bars|beats path keep working.
	void hugeTypedTimesAreRejected()
	{
		using samplerange::Unit;
		const samplerange::Context ctx{Rate, 0};
		qint64 frame = -1;
		// Forty nines are finite as a double, but their frames are far past qint64.
		QVERIFY(!samplerange::frameFromText(QString(40, QLatin1Char('9')), ctx, Unit::Time, &frame));
		// Four hundred nines are past double's range: a failed parse must not read as zero frames.
		QVERIFY(!samplerange::frameFromText(QString(400, QLatin1Char('9')), ctx, Unit::Time, &frame));
		QVERIFY(!samplerange::frameFromText(QStringLiteral("999999999999999999999:00"), ctx, Unit::Time, &frame));
		QVERIFY(!samplerange::frameFromText(QStringLiteral("999999999999999999999:00:00"), ctx, Unit::Time, &frame));
		// The exact boundary at one frame a second: 2^63 rounded down to a double (2^63 - 2048
		// seconds) is a frame count, and the next double, 2^63 + 2048, is not.
		const samplerange::Context perSecond{1, 0};
		QVERIFY(samplerange::frameFromText(QStringLiteral("2562047788015215:00:00"), perSecond, Unit::Time, &frame));
		QCOMPARE(frame, Q_INT64_C(9223372036854773760));
		QVERIFY(!samplerange::frameFromText(QStringLiteral("2562047788015216:00:00"), perSecond, Unit::Time, &frame));
		// A large but representable time is still accepted: about 1.6e17 frames at 44.1 kHz.
		QVERIFY(samplerange::frameFromText(QStringLiteral("999999999:00:00"), ctx, Unit::Time, &frame));
		QVERIFY(frame > 0);
		// Bars|beats reach the conversion through the tick path, whose int32 tick grid tops out
		// near 2.1e9 ticks (about 1.2e13 frames at the slowest tempo): the largest bar stays accepted.
		QVERIFY(samplerange::frameFromText(QStringLiteral("11184810.1.1"), ctx, Unit::BarsBeats, &frame));
		QVERIFY(frame > 0);
		// A length in bars reads back through the same conversion.
		QVERIFY(samplerange::frameFromText(QStringLiteral("1.5 bars"), ctx, Unit::BarsBeats, &frame, true, 0));
		QCOMPARE(frame, std::llround(Engine::getSong()->secondsAtTick(288) * Rate));
		// Through the real dialog, a refused text leaves the range where it was.
		m_dialog->setRange(4410, 22050);
		type(field(m_dialog, QStringLiteral("Range start")), QString(40, QLatin1Char('9')));
		QCOMPARE(m_dialog->view()->from(), qint64{4410});
		type(field(m_dialog, QStringLiteral("Range start")), QStringLiteral("0:00.250"));
		QCOMPARE(m_dialog->view()->from(), Rate / 4);
	}

	//! A refused huge time must not write a partial or wrapped value into the caller's frame.
	//! The checked conversion refuses before llround, so the sentinel survives every overflow shape.
	void hugeTypedTimesAreRefusedWithoutChangingTheFrame()
	{
		using samplerange::Unit;
		const samplerange::Context ctx{Rate, 0};
		const qint64 sentinel = 1234567;
		qint64 frame = sentinel;
		QVERIFY(!samplerange::frameFromText(QStringLiteral("999999999999999999999:00:00"), ctx, Unit::Time, &frame));
		QCOMPARE(frame, sentinel);
		QVERIFY(!samplerange::frameFromText(QString(400, QLatin1Char('9')) + QStringLiteral(" sec"), ctx, Unit::Time, &frame));
		QCOMPARE(frame, sentinel);
		// At one frame a second, the next double past 2^63 is refused while the boundary below it is an exact frame.
		const samplerange::Context perSecond{1, 0};
		QVERIFY(!samplerange::frameFromText(QStringLiteral("2562047788015216:00:00"), perSecond, Unit::Time, &frame));
		QCOMPARE(frame, sentinel);
		QVERIFY(samplerange::frameFromText(QStringLiteral("2562047788015215:00:00"), perSecond, Unit::Time, &frame));
		QCOMPARE(frame, Q_INT64_C(9223372036854773760));
		// Zero is still a valid time and replaces the sentinel.
		QVERIFY(samplerange::frameFromText(QStringLiteral("0"), ctx, Unit::Time, &frame));
		QCOMPARE(frame, qint64{0});
	}

	//! The clock's three shapes: only a larger part leading a smaller one bounds it. A bare number
	//! is seconds of any size, "m:ss" bounds the seconds, and "h:mm:ss" bounds both the minutes and
	//! the seconds. The helpers that read each shape must keep exactly that.
	void clockShapesReadAsBefore()
	{
		using samplerange::Unit;
		const samplerange::Context ctx{Rate, 0};
		qint64 frame = 0;
		QVERIFY(samplerange::frameFromText(QStringLiteral("90"), ctx, Unit::Time, &frame));
		QCOMPARE(frame, qint64{90} * Rate);  // a bare number is seconds, not a clock
		QVERIFY(samplerange::frameFromText(QStringLiteral("61"), ctx, Unit::Time, &frame));
		QCOMPARE(frame, qint64{61} * Rate);
		QVERIFY(!samplerange::frameFromText(QStringLiteral("1:75"), ctx, Unit::Time, &frame));
		QVERIFY(!samplerange::frameFromText(QStringLiteral("1:75:00"), ctx, Unit::Time, &frame));
		QVERIFY(!samplerange::frameFromText(QStringLiteral("1:00:75"), ctx, Unit::Time, &frame));
		QVERIFY(samplerange::frameFromText(QStringLiteral("1:30"), ctx, Unit::Time, &frame));
		QCOMPARE(frame, qint64{90} * Rate);
		QVERIFY(samplerange::frameFromText(QStringLiteral("1:02:03"), ctx, Unit::Time, &frame));
		QCOMPARE(frame, qint64{3723} * Rate);
		QVERIFY(samplerange::frameFromText(QStringLiteral("0:00.250"), ctx, Unit::Time, &frame));
		QCOMPARE(frame, qint64{Rate / 4});
	}

	void firstShiftClickEditsOnlyTheClickedSample()
	{
		Graph graph(nullptr, Graph::Style::Bar, 104, 100);
		std::vector<float> initial(graph.model()->length(), 0.0f);
		graph.model()->setSamples(initial.data());

		QTest::mouseClick(&graph, Qt::LeftButton, Qt::ShiftModifier, QPoint(52, 50));

		const int clickedSample = static_cast<int>(50.0f * graph.model()->length() / (graph.width() - 4));
		QVERIFY(graph.model()->samples()[clickedSample] != 0.0f);
		for (int i = 0; i < graph.model()->length(); ++i)
		{
			if (i != clickedSample) { QCOMPARE(graph.model()->samples()[i], 0.0f); }
		}
	}

	//! Only a left-button stroke writes samples. A right-button drag over a graph
	//! that has no last position used to edit at the cursor.
	void rightButtonDragOnFreshGraphEditsNoSample()
	{
		Graph graph(nullptr, Graph::Style::Linear, 200, 100);
		graph.show();
		const auto before = samplesOf(graph);

		sendMouse(graph, QEvent::MouseButtonPress, QPoint(60, 20), Qt::RightButton, Qt::RightButton);
		sendMouse(graph, QEvent::MouseMove, QPoint(120, 80), Qt::NoButton, Qt::RightButton);
		sendMouse(graph, QEvent::MouseMove, QPoint(150, 30), Qt::NoButton, Qt::RightButton);
		sendMouse(graph, QEvent::MouseButtonRelease, QPoint(150, 30), Qt::RightButton, Qt::NoButton);

		QVERIFY2(before == samplesOf(graph), "a right-button drag on a fresh graph wrote samples");
	}

	//! After a left stroke has set the last cursor position, a right-button drag
	//! used to draw a line through the samples.
	void rightButtonDragAfterLeftStrokeEditsNoSample()
	{
		Graph graph(nullptr, Graph::Style::Linear, 200, 100);
		graph.show();
		const auto before = samplesOf(graph);

		sendMouse(graph, QEvent::MouseButtonPress, QPoint(60, 20), Qt::LeftButton, Qt::LeftButton);
		sendMouse(graph, QEvent::MouseButtonRelease, QPoint(60, 20), Qt::LeftButton, Qt::NoButton);
		const auto afterLeftStroke = samplesOf(graph);
		QVERIFY2(before != afterLeftStroke, "the left stroke did not edit: the case is not set up");

		sendMouse(graph, QEvent::MouseButtonPress, QPoint(60, 20), Qt::RightButton, Qt::RightButton);
		sendMouse(graph, QEvent::MouseMove, QPoint(120, 80), Qt::NoButton, Qt::RightButton);
		sendMouse(graph, QEvent::MouseButtonRelease, QPoint(120, 80), Qt::RightButton, Qt::NoButton);

		QVERIFY2(afterLeftStroke == samplesOf(graph), "a right-button drag after a left stroke wrote samples");
	}

	//! The move handler itself writes nothing for a move with no button held, on a
	//! fresh graph or after a left stroke. Qt drops such moves before they reach a
	//! widget without mouse tracking, so the handler is called directly here.
	void hoverEditsNoSample()
	{
		TestGraph fresh(nullptr, Graph::Style::Linear, 200, 100);
		fresh.show();
		const auto freshBefore = samplesOf(fresh);
		QMouseEvent hover(QEvent::MouseMove, QPointF(120, 80), QPointF(120, 80),
			Qt::NoButton, Qt::NoButton, Qt::NoModifier);
		fresh.deliverMove(&hover);
		QVERIFY2(freshBefore == samplesOf(fresh), "a hover over a fresh graph wrote samples");

		TestGraph stroked(nullptr, Graph::Style::Linear, 200, 100);
		stroked.show();
		sendMouse(stroked, QEvent::MouseButtonPress, QPoint(60, 20), Qt::LeftButton, Qt::LeftButton);
		sendMouse(stroked, QEvent::MouseButtonRelease, QPoint(60, 20), Qt::LeftButton, Qt::NoButton);
		const auto strokedBefore = samplesOf(stroked);
		stroked.deliverMove(&hover);
		QVERIFY2(strokedBefore == samplesOf(stroked), "a hover after a left stroke wrote samples");
	}

	//! Control: a left-button drag still draws through its press and moves.
	void leftButtonDragStillEditsSamples()
	{
		Graph graph(nullptr, Graph::Style::Linear, 200, 100);
		graph.show();
		const auto before = samplesOf(graph);

		sendMouse(graph, QEvent::MouseButtonPress, QPoint(60, 20), Qt::LeftButton, Qt::LeftButton);
		sendMouse(graph, QEvent::MouseMove, QPoint(120, 80), Qt::NoButton, Qt::LeftButton);
		sendMouse(graph, QEvent::MouseButtonRelease, QPoint(120, 80), Qt::LeftButton, Qt::NoButton);

		QVERIFY2(before != samplesOf(graph), "a left-button drag no longer edits samples");
	}

	void graphModelRejectsLengthsBelowTwoSamples()
	{
		graphModel model(-1.0f, 1.0f, 4, nullptr);
		QSignalSpy lengthChanges(&model, &graphModel::lengthChanged);
		QVERIFY(lengthChanges.isValid());

		for (const int invalidLength : {-1, 0, 1})
		{
			model.setLength(invalidLength);
			QCOMPARE(model.length(), 4);
		}
		QCOMPARE(lengthChanges.count(), 0);

		model.setLength(2);
		QCOMPARE(model.length(), 2);
		QCOMPARE(lengthChanges.count(), 1);
		model.smooth();
		model.normalize();

		graphModel oneSampleModel(-1.0f, 1.0f, 1, nullptr);
		QCOMPARE(oneSampleModel.length(), 2);
		oneSampleModel.smooth();
		oneSampleModel.normalize();
	}

	void playbackCursorChecksVisibleRangeBeforeUnsignedSubtraction()
	{
		// The product view is a separately built plugin, so enforce its range-check contract here.
		QFile file(QStringLiteral("../../plugins/AudioFileProcessor/AudioFileProcessorWaveView.cpp"));
		QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.errorString()));
		const QByteArray source = file.readAll();
		const auto paintEvent = source.indexOf("void AudioFileProcessorWaveView::paintEvent");
		QVERIFY(paintEvent >= 0);
		const auto rangeStartCheck = source.indexOf("m_framesPlayed >= static_cast<f_cnt_t>(m_from)", paintEvent);
		const auto rangeEndCheck = source.indexOf("m_framesPlayed <= static_cast<f_cnt_t>(m_to)", paintEvent);
		const auto frameOffset = source.indexOf("m_framesPlayed - static_cast<f_cnt_t>(m_from)", paintEvent);
		QVERIFY(rangeStartCheck >= paintEvent);
		QVERIFY(rangeEndCheck >= paintEvent);
		QVERIFY(frameOffset >= paintEvent);
		QVERIFY(rangeStartCheck < frameOffset);
		QVERIFY(rangeEndCheck < frameOffset);
	}

	void theFieldsShowTheSelection()
	{
		m_dialog->setRange(4410, 22050);
		QCOMPARE(field(m_dialog, QStringLiteral("Range start"))->text(), QStringLiteral("0:00.100"));
		QCOMPARE(field(m_dialog, QStringLiteral("Range end"))->text(), QStringLiteral("0:00.500"));
		QCOMPARE(field(m_dialog, QStringLiteral("Range length"))->text(), QStringLiteral("0:00.400"));
		QVERIFY(m_dialog->view()->accessibleDescription().contains(QStringLiteral("0:00.400 long")));
		m_dialog->setUnit(samplerange::Unit::Samples);
		QCOMPARE(field(m_dialog, QStringLiteral("Range start"))->text(), QStringLiteral("4410 smp"));
		const QJsonObject state = m_dialog->describe();
		QCOMPARE(state.value(QStringLiteral("from")).toInt(), 4410);
		QCOMPARE(state.value(QStringLiteral("length")).toInt(), 22050 - 4410);
		QCOMPARE(state.value(QStringLiteral("unit")).toString(), QStringLiteral("samples"));
	}

	void wideSourceFramesSurviveTheView()
	{
		SampleSelectionView* view = m_dialog->view();
		view->setClip(m_clip, kWideFrames);
		QCOMPARE(view->frames(), kWideFrames);
		view->setRange(kWideFrames - 1000, kWideFrames);
		QCOMPARE(view->from(), kWideFrames - 1000);
		QCOMPARE(view->to(), kWideFrames);
		const QJsonObject state = m_dialog->describe();
		QCOMPARE(state.value(QStringLiteral("frames")).toVariant().toLongLong(), kWideFrames);
		QCOMPARE(state.value(QStringLiteral("from")).toVariant().toLongLong(), kWideFrames - 1000);
		QCOMPARE(state.value(QStringLiteral("to")).toVariant().toLongLong(), kWideFrames);
		// The clamp is the wide source, not an int: a range past the end stops at the source's end.
		view->setRange(kWideFrames - 10, kWideFrames + 999999);
		QCOMPARE(view->to(), kWideFrames);
	}

	void intMaxFramesStillWork()
	{
		const qint64 maxFrames = std::numeric_limits<int>::max();
		m_dialog->view()->setClip(m_clip, maxFrames);
		m_dialog->setUnit(samplerange::Unit::Samples);
		m_dialog->view()->setRange(maxFrames - 1, maxFrames);
		QCOMPARE(m_dialog->view()->to(), maxFrames);
		SampleFrameField* end = field(m_dialog, QStringLiteral("Range end"));
		QVERIFY(end != nullptr);
		QCOMPARE(end->frame(), maxFrames);
	}

	void wideSourceFieldsHoldAndTypeWideFrames()
	{
		SampleSelectionView* view = m_dialog->view();
		view->setClip(m_clip, kWideFrames);
		m_dialog->setUnit(samplerange::Unit::Samples);
		view->setRange(kWideFrames - 4096, kWideFrames);
		SampleFrameField* start = field(m_dialog, QStringLiteral("Range start"));
		SampleFrameField* end = field(m_dialog, QStringLiteral("Range end"));
		QVERIFY(start != nullptr);
		QVERIFY(end != nullptr);
		QCOMPARE(start->frame(), kWideFrames - 4096);
		QCOMPARE(end->frame(), kWideFrames);
		QVERIFY(end->text().contains(QString::number(kWideFrames)));
		// The field itself is driven, not the view: typing a frame above INT_MAX moves that edge.
		type(end, QStringLiteral("%1 smp").arg(kWideFrames - 1));
		QCOMPARE(view->to(), kWideFrames - 1);
		QCOMPARE(view->from(), kWideFrames - 4096);
		saveShot(m_dialog);
	}

	void wideSourceWaveformPaintsItsSelection()
	{
		SampleSelectionView* view = m_dialog->view();
		view->setClip(m_clip, kWideFrames);
		view->setRange(kWideFrames / 2, kWideFrames);
		const QImage selected = view->grab().toImage();
		QVERIFY(!selected.isNull());
		view->setRange(kWideFrames, kWideFrames);  // no selection: the cursor alone
		const QImage bare = view->grab().toImage();
		QVERIFY(selected != bare);
	}

	void wideSourceZoomStaysInsideTheSource()
	{
		SampleSelectionView* view = m_dialog->view();
		view->setClip(m_clip, kWideFrames);
		view->setRange(kWideFrames - 20000, kWideFrames);
		view->zoomToSelection();
		QVERIFY(view->viewFrames() <= kWideFrames);
		QVERIFY(view->viewFrom() + view->viewFrames() >= kWideFrames);
		view->showAll();
		QCOMPARE(view->viewFrom(), qint64{0});
		QCOMPARE(view->viewFrames(), kWideFrames);
		QTest::keyClick(view, Qt::Key_A, Qt::ControlModifier);  // the keyboard selects the whole wide source
		QCOMPARE(view->from(), qint64{0});
		QCOMPARE(view->to(), kWideFrames);
	}

	//! cluster new-p8-214-port (round 5): close zoom near the end of a source longer than INT_MAX
	//! frames must still paint the waveform - the right part of it. The whole-source pixel
	//! rectangle is far wider than an int can hold; clamping its origin and width independently
	//! puts the visible window entirely off screen, and visualize() then intersects it away to
	//! nothing. The fixture buffer is position-marked (silent first half, loud second), so the
	//! end close zoom paints loud columns and the start close zoom paints (near-)none, and the
	//! two pictures differ: position is verified, not just presence.
	void wideSourceCloseZoomAtEndPaintsItsWaveform()
	{
		SampleClip* marked = markedClip(m_track);
		QVERIFY(marked != nullptr);
		SampleSelectionView* view = m_dialog->view();
		view->setClip(marked, kWideFrames);
		zoomToSourceEnd(view, kWideFrames, view->width());
		const QImage atEnd = view->grab().toImage();
		QVERIFY(!atEnd.isNull());
		QVERIFY2(waveformInkColumns(atEnd) > 10, "close zoom at the wide source's end painted no waveform");
		if (!qEnvironmentVariable("ZENE_CLOSE_ZOOM_END_SHOT").isEmpty())
		{
			QVERIFY(m_dialog->grab().save(qEnvironmentVariable("ZENE_CLOSE_ZOOM_END_SHOT")));
		}

		// The same close zoom at the source's start: the silent half paints (near-)no waveform
		// columns there, which is what proves the end picture came from the end of the source.
		zoomToSourceEnd(view, view->width(), view->width());
		const QImage atStart = view->grab().toImage();
		QVERIFY(waveformInkColumns(atStart) <= 10);
		QVERIFY(atEnd != atStart);
		if (!qEnvironmentVariable("ZENE_CLOSE_ZOOM_START_SHOT").isEmpty())
		{
			QVERIFY(m_dialog->grab().save(qEnvironmentVariable("ZENE_CLOSE_ZOOM_START_SHOT")));
		}
		delete marked;
	}

	void typedValuesSetTheRange()
	{
		m_dialog->setRange(4410, 22050);
		type(field(m_dialog, QStringLiteral("Range start")), QStringLiteral("0:00.250"));
		QCOMPARE(m_dialog->view()->from(), Rate / 4);
		QCOMPARE(m_dialog->view()->to(), 22050);
		type(field(m_dialog, QStringLiteral("Range length")), QStringLiteral("441 smp"));
		QCOMPARE(m_dialog->view()->to(), Rate / 4 + 441);
		type(field(m_dialog, QStringLiteral("Range end")), QStringLiteral("0.75"));
		QCOMPARE(m_dialog->view()->to(), Rate * 3 / 4);
		// The arrow keys step a field: a frame in samples.
		m_dialog->setUnit(samplerange::Unit::Samples);
		SampleFrameField* start = field(m_dialog, QStringLiteral("Range start"));
		start->setFocus();
		QTest::keyClick(start, Qt::Key_Up);
		QCOMPARE(m_dialog->view()->from(), Rate / 4 + 1);
	}

	//! new-p10-351: the Length field moves the end to from + length, and both are frame counts the source
	//! can hold, so on a source longer than INT_MAX / 2 frames their sum passes INT_MAX and an int addition
	//! wraps the end negative - setRange then selects [0, from) instead of clamping to the source.
	void aLengthThatWouldOverflowTheEndClampsToTheSource()
	{
		m_dialog->setUnit(samplerange::Unit::Samples);
		m_dialog->setRange(4410, 22050);
		SampleFrameField* length = field(m_dialog, QStringLiteral("Range length"));
		QVERIFY(length != nullptr);
		// A source past INT_MAX / 2 frames hands the field that maximum; the test widens it instead of
		// allocating billions of frames, so the same in-contract state is reached without the memory.
		length->setMaximum(static_cast<double>(std::numeric_limits<int>::max()));
		length->setValue(static_cast<double>(std::numeric_limits<int>::max()));
		// What the edit left on screen, for a human to see: <ZENE_EVIDENCE_DIR>/sample-editor-length-overflow.png
		// (the TouchLayoutTest convention). Taken BEFORE the assertions, so the product-reverted build renders the
		// wrapped range too - the pair of images is the bug itself. Reads state only; no effect on the assertions.
		const QString evidence = qEnvironmentVariable("ZENE_EVIDENCE_DIR");
		if (!evidence.isEmpty())
		{
			QCoreApplication::processEvents();
			const QString path = evidence + QStringLiteral("/sample-editor-length-overflow.png");
			QVERIFY2(m_dialog->grab().save(path, "PNG"), qPrintable(path));
		}
		QCOMPARE(m_dialog->view()->from(), 4410);  // 4410 + INT_MAX wrapped: the range started at 0
		QCOMPARE(m_dialog->view()->to(), Rate);    // clamped to the source's end, not wrapped negative
		// A length that fits still moves the end, exactly as before.
		length->setValue(1000.0);
		QCOMPARE(m_dialog->view()->from(), 4410);
		QCOMPARE(m_dialog->view()->to(), 4410 + 1000);
	}

	void theWaveformZoomsAndItsEdgesDrag()
	{
		SampleSelectionView* view = m_dialog->view();
		m_dialog->setRange(Rate / 4, Rate / 2);
		view->zoomToSelection();
		QVERIFY(view->viewFrames() < view->frames());
		QVERIFY(view->viewFrom() <= Rate / 4 && view->viewFrom() + view->viewFrames() >= Rate / 2);
		view->showAll();
		QCOMPARE(view->viewFrom(), 0);
		QCOMPARE(view->viewFrames(), view->frames());
		// Dragging the end's handle moves only the end.
		const int endX = static_cast<int>(static_cast<double>(Rate / 2) * view->width() / view->frames());
		QTest::mousePress(view, Qt::LeftButton, Qt::NoModifier, QPoint(endX, view->height() / 2));
		QTest::mouseMove(view, QPoint(endX + 80, view->height() / 2));
		QTest::mouseRelease(view, Qt::LeftButton, Qt::NoModifier, QPoint(endX + 80, view->height() / 2));
		QCOMPARE(view->from(), Rate / 4);
		QVERIFY(view->to() > Rate / 2);
	}

	//! cluster new-p14-280: a source near INT_MAX frames. A zoom that asks for more frames than an int can
	//! hold must show the whole source, not narrow to a negative span and jump to a frame a pixel.
	void zoomSpansOfTheLargestSourceStayInsideIt()
	{
		const qint64 frames = std::numeric_limits<int>::max();
		QCOMPARE(sampleeditor::detail::zoomedSpan(frames, 0.8, frames), frames);  // a notch out of all of it
		QCOMPARE(sampleeditor::detail::zoomedSpan(frames, 1e-9, frames), frames);  // far past all of it
		QCOMPARE(sampleeditor::detail::zoomedSpan(frames, 2.0, frames), qint64{1073741824});  // half, rounded up
		QCOMPARE(sampleeditor::detail::zoomedSpan(44100, 0.5, frames), qint64{88200});  // an ordinary zoom out: not clamped here
		QCOMPARE(sampleeditor::detail::zoomedSpan(0, 0.5, frames), qint64{0});
		QCOMPARE(sampleeditor::detail::zoomedSpan(44100, 0.0, frames), qint64{0});
	}

	//! The same through the waveform's own zoom entry point (Ctrl+wheel, Ctrl+Minus and Zoom Out all call
	//! zoomBy): a factor asking for one frame more than an int holds keeps the whole source, and an
	//! ordinary zoom in and out still halves and doubles the view.
	void zoomingOutPastTheSourceKeepsTheWholeView()
	{
		SampleSelectionView* view = m_dialog->view();
		const double pastIntMax = static_cast<double>(view->frames()) / (static_cast<double>(std::numeric_limits<int>::max()) + 1.0);
		view->zoomBy(pastIntMax, view->width() / 2);
		QCOMPARE(view->viewFrom(), 0);
		QCOMPARE(view->viewFrames(), view->frames());

		view->zoomBy(2.0, view->width() / 2);
		QVERIFY(view->viewFrames() < view->frames());
		view->zoomBy(0.5, view->width() / 2);
		QCOMPARE(view->viewFrames(), view->frames());
	}

	//! Ctrl+A then Zoom to Selection on the largest source: the padded span is wider than an int, so it is
	//! summed in a wider type; on an ordinary source the pad is still a twentieth either side.
	void zoomToSelectionPadsInAWiderType()
	{
		const qint64 frames = std::numeric_limits<int>::max();
		const qint64 pad = sampleeditor::detail::selectionPad(0, frames);
		QCOMPARE(pad, frames / 20);
		const qint64 span = sampleeditor::detail::selectionViewSpan(0, frames);
		QCOMPARE(span, frames + 2 * pad);
		QVERIFY(span > std::numeric_limits<int>::max());  // the int sum this replaced wrapped negative
		QCOMPARE(sampleeditor::detail::selectionViewSpan(100, 300), qint64{220});
		QCOMPARE(sampleeditor::detail::selectionPad(100, 300), qint64{10});
		QCOMPARE(sampleeditor::detail::selectionViewSpan(7, 7), qint64{0});  // nothing selected: the view stays
	}

	//! cluster new-p14-280 (GUI, keyboard): the fixture is the largest source the editor accepts - INT_MAX
	//! frames is 16 GB of stereo, so the count is stated through the view's fixture seam instead of
	//! allocated - and the zoom goes through the waveform's own Ctrl+Minus. Zooming out of the whole source
	//! keeps showing all of it, and the view is painted that way: the selection tints only its right tenth.
	void zoomingOutTheLargestSourceWithTheKeyboardKeepsAllOfItVisible()
	{
		SampleSelectionView* view = m_dialog->view();
		selectTheEndOfTheLargestSource(view, m_clip);
		view->setFocus();
		QVERIFY(view->hasFocus());
		QTest::keyClick(view, Qt::Key_Minus, Qt::ControlModifier);
		QVERIFY(saveEditorShot(m_dialog, QStringLiteral("sample-editor-boundary-keyboard.png")));
		QCOMPARE(view->viewFrom(), 0);
		QCOMPARE(view->viewFrames(), std::numeric_limits<int>::max());
		QVERIFY2(a11y::canvasValue(view).contains(QStringLiteral("showing 2147483647 frames from 0")),
			qPrintable(a11y::canvasValue(view)));
		QVERIFY(waveformPixelAt(view, view->width() / 4, 1) != waveformPixelAt(view, view->width() - 2, 1));
	}

	//! The same boundary through the editor's own Zoom Out button.
	void zoomingOutTheLargestSourceWithTheButtonKeepsAllOfItVisible()
	{
		SampleSelectionView* view = m_dialog->view();
		selectTheEndOfTheLargestSource(view, m_clip);
		QPushButton* zoomOut = button(m_dialog, QStringLiteral("Zoom &Out"));
		QVERIFY(zoomOut != nullptr);
		zoomOut->click();
		QVERIFY(saveEditorShot(m_dialog, QStringLiteral("sample-editor-boundary-button.png")));
		QCOMPARE(view->viewFrom(), 0);
		QCOMPARE(view->viewFrames(), std::numeric_limits<int>::max());
	}

	//! Ctrl+A then Zoom to Selection on the largest source: the padded span is wider than an int, and the
	//! view still fits the whole source rather than a frame-a-pixel sliver.
	void zoomingToTheWholeLargestSelectionKeepsAllOfItVisible()
	{
		SampleSelectionView* view = m_dialog->view();
		view->setClip(m_clip, std::numeric_limits<int>::max());
		view->setFocus();
		QTest::keyClick(view, Qt::Key_A, Qt::ControlModifier);
		QCOMPARE(view->to(), std::numeric_limits<int>::max());
		QPushButton* zoomToSelection = button(m_dialog, QStringLiteral("Zoom to Selectio&n"));
		QVERIFY(zoomToSelection != nullptr);
		zoomToSelection->click();
		QVERIFY(saveEditorShot(m_dialog, QStringLiteral("sample-editor-boundary-selection.png")));
		QCOMPARE(view->viewFrom(), 0);
		QCOMPARE(view->viewFrames(), std::numeric_limits<int>::max());
	}

	//! Q050-099: the waveform is a focusable canvas with a cursor, range selection and
	//! zoom from the keyboard, and an applied range edit is one undo step.
	void theWaveformTakesKeysForCursorRangeZoomAndEdit()
	{
		SampleSelectionView* view = m_dialog->view();
		QCOMPARE(a11y::canvasRole(view), QAccessible::Canvas);
		QVERIFY((view->focusPolicy() & Qt::TabFocus) != 0);
		QCOMPARE(view->accessibleName(), QStringLiteral("Waveform"));
		view->setFocus();
		QVERIFY(view->hasFocus());

		QTest::keyClick(view, Qt::Key_Right);
		const qint64 step = std::max<qint64>(1, view->viewFrames() / 100);
		QCOMPARE(view->from(), step);
		QCOMPARE(view->to(), step);
		QTest::keyClick(view, Qt::Key_Right, Qt::ShiftModifier);
		QCOMPARE(view->from(), step);
		QCOMPARE(view->to(), 2 * step);
		QTest::keyClick(view, Qt::Key_Home);
		QCOMPARE(view->from(), 0);
		QCOMPARE(view->to(), 0);
		QVERIFY(a11y::canvasValue(view).contains(QStringLiteral("Frames 0 to 0")));

		QTest::keyClick(view, Qt::Key_Plus, Qt::ControlModifier);
		QVERIFY(view->viewFrames() < view->frames());
		QTest::keyClick(view, Qt::Key_0, Qt::ControlModifier);
		QCOMPARE(view->viewFrames(), view->frames());
		QTest::keyClick(view, Qt::Key_A, Qt::ControlModifier);
		QCOMPARE(view->from(), 0);
		QCOMPARE(view->to(), view->frames());

		QPushButton* silence = button(m_dialog, QStringLiteral("Silence"));
		QVERIFY(silence != nullptr);
		silence->setFocus();
		QTest::keyClick(silence, Qt::Key_Space);
		QCOMPARE(m_clip->sample().data()[0][0], 0.f);
		QCOMPARE(m_clip->sample().data()[Rate / 2][0], 0.f);
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("control.undo")).ok);
		QVERIFY(m_clip->sample().data()[Rate / 4][0] != 0.f || m_clip->sample().data()[Rate / 4 + 1][0] != 0.f);
	}

	void anOperationActsOnTheFieldsRange()
	{
		m_dialog->setRange(4410, 8820);
		QPushButton* silence = button(m_dialog, QStringLiteral("Silence"));
		QVERIFY(silence != nullptr && silence->isEnabled());
		silence->click();
		QCOMPARE(m_clip->sample().data()[6000][0], 0.f);
		QVERIFY(m_clip->sample().data()[2000][0] != 0.f || m_clip->sample().data()[2001][0] != 0.f);
		QVERIFY2(m_dialog->status().contains(QStringLiteral("applied")), qPrintable(m_dialog->status()));
		QCOMPARE(m_dialog->view()->from(), 4410);  // the same length keeps the range for the next operation
		QCOMPARE(m_dialog->view()->to(), 8820);
		button(m_dialog, QStringLiteral("Crop"))->click();
		QCOMPARE(static_cast<int>(m_clip->sample().sampleSize()), 4410);
		QCOMPARE(m_dialog->view()->from(), 0);  // a crop leaves the range as the whole source
		QCOMPARE(m_dialog->view()->to(), 4410);
	}

	void aRefusalKeepsTheRange()
	{
		m_dialog->setRange(0, m_dialog->view()->frames());
		button(m_dialog, QStringLiteral("Delete"))->click();  // it would delete everything the clip plays
		QVERIFY2(m_dialog->status().contains(QStringLiteral("not applied")), qPrintable(m_dialog->status()));
		QCOMPARE(m_dialog->view()->from(), 0);
		QCOMPARE(m_dialog->view()->to(), Rate);
		QCOMPARE(static_cast<int>(m_clip->sample().sampleSize()), Rate);
	}

	//! Q050-106 AC2 through the Sample Editor: the button drives sample.edit_range
	//! op 'mono', the source reads mono, and one undo restores the exact stereo
	//! samples and layout.
	void theMonoButtonConvertsTheWholeSourceAndUndoRestoresIt()
	{
		std::vector<SampleFrame> stereo;
		for (int i = 0; i < Rate; ++i)
		{
			stereo.emplace_back(0.20f * std::sin(2.0 * M_PI * 220.0 * i / Rate),
				-0.10f * std::cos(2.0 * M_PI * 330.0 * i / Rate));
		}
		m_clip->setSampleBuffer(std::make_shared<SampleBuffer>(stereo.data(), stereo.size(), Rate));
		m_dialog->view()->setClip(m_clip);

		QPushButton* mono = button(m_dialog, QStringLiteral("To Mono"));
		QVERIFY(mono != nullptr);
		QVERIFY(mono->isEnabled());
		mono->click();

		QCOMPARE(m_dialog->describe().value(QStringLiteral("channels")).toInt(), 1);
		QCOMPARE(m_dialog->describe().value(QStringLiteral("layout")).toString(), QStringLiteral("mono"));
		QVERIFY2(m_dialog->status().contains(QStringLiteral("Mono")), qPrintable(m_dialog->status()));
		QCOMPARE(static_cast<int>(m_clip->sample().sampleSize()), Rate);
		for (int i = 0; i < Rate; ++i)
		{
			const float mean = (stereo[static_cast<std::size_t>(i)].left()
				+ stereo[static_cast<std::size_t>(i)].right()) / 2.0f;
			QCOMPARE(m_clip->sample().data()[i].left(), mean);
			QCOMPARE(m_clip->sample().data()[i].right(), mean);
		}

		const ControlResult undo = ControlRegistry::instance()->invoke(QStringLiteral("control.undo"));
		QVERIFY2(undo.ok, qPrintable(undo.errorMessage));
		QCOMPARE(m_dialog->describe().value(QStringLiteral("layout")).toString(), QStringLiteral("stereo"));
		for (int i = 0; i < Rate; ++i)
		{
			QCOMPARE(m_clip->sample().data()[i].left(), stereo[static_cast<std::size_t>(i)].left());
			QCOMPARE(m_clip->sample().data()[i].right(), stereo[static_cast<std::size_t>(i)].right());
		}
	}

	//! Q050-106 AC1/AC3 through the Sample Editor: the split button asks for two
	//! destinations and runs sample.split_stereo; both files appear and the clip
	//! is unchanged.
	void theSplitButtonWritesTwoMonoFilesFromTheMenuPath()
	{
		const auto before = std::vector<SampleFrame>(m_clip->sample().data(),
			m_clip->sample().data() + m_clip->sample().sampleSize());
		QTemporaryDir directory;
		QVERIFY(directory.isValid());
		const QString left = directory.filePath(QStringLiteral("left.wav"));
		const QString right = directory.filePath(QStringLiteral("right.wav"));

		QTimer probe;
		probe.setInterval(10);
		connect(&probe, &QTimer::timeout, this, [&]
		{
			auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
			if (dialog == nullptr || dialog->objectName() != QStringLiteral("stereoSplitDialog")) { return; }
			auto* leftField = dialog->findChild<QLineEdit*>(QStringLiteral("leftPath"));
			auto* rightField = dialog->findChild<QLineEdit*>(QStringLiteral("rightPath"));
			if (leftField == nullptr || rightField == nullptr) { dialog->reject(); return; }
			leftField->setText(left);
			rightField->setText(right);
			dialog->accept();
			probe.stop();
		});
		probe.start();

		QPushButton* split = button(m_dialog, QStringLiteral("Split Stereo..."));
		QVERIFY(split != nullptr);
		QVERIFY(split->isEnabled());
		split->click();
		probe.stop();

		QVERIFY2(QFileInfo::exists(left), qPrintable(left + QStringLiteral(" status=") + m_dialog->status()));
		QVERIFY2(QFileInfo::exists(right), qPrintable(right + QStringLiteral(" status=") + m_dialog->status()));
		QVERIFY(QFileInfo(left).size() > 0);
		QVERIFY(QFileInfo(right).size() > 0);
		QVERIFY2(m_dialog->status().contains(QStringLiteral("Wrote")), qPrintable(m_dialog->status()));
		QCOMPARE(m_clip->sample().sampleSize(), before.size());
		for (std::size_t i = 0; i < before.size(); ++i)
		{
			QCOMPARE(m_clip->sample().data()[i].left(), before[i].left());
			QCOMPARE(m_clip->sample().data()[i].right(), before[i].right());
		}
	}

	void audioOpenDialogUsesSingleFileSelection()
	{
		QTemporaryDir directory;
		QVERIFY(directory.isValid());

		bool dialogFound = false;
		auto fileMode = QFileDialog::AnyFile;
		QTimer dialogProbe;
		dialogProbe.setInterval(10);
		connect(&dialogProbe, &QTimer::timeout, this, [&]
		{
			auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
			if (dialog == nullptr) { return; }

			dialogFound = true;
			fileMode = dialog->fileMode();
			dialogProbe.stop();
			dialog->reject();
		});

		QTimer watchdog;
		watchdog.setSingleShot(true);
		connect(&watchdog, &QTimer::timeout, []
		{
			if (auto* modal = QApplication::activeModalWidget()) { modal->close(); }
		});
		dialogProbe.start();
		watchdog.start(5000);
		FileDialog::openAudioFile(directory.filePath(QStringLiteral("selected.wav")));
		QVERIFY(dialogFound);
		QCOMPARE(fileMode, QFileDialog::ExistingFile);
	}

	void graphRejectsSampleFileDropsUntilSupported()
	{
		TestGraph graph(nullptr);
		QMimeData mimeData;
		mimeData.setData(Clipboard::mimeType(Clipboard::MimeType::StringPair),
			QByteArrayLiteral("samplefile:/tmp/dropped.wav"));

		QDropEvent drop(QPointF(10, 10), Qt::CopyAction, &mimeData,
			Qt::LeftButton, Qt::NoModifier);
		graph.deliverDrop(&drop);
		QVERIFY2(!drop.isAccepted(), "Graph accepted a sample file it does not load");

		QDragEnterEvent enter(QPoint(10, 10), Qt::CopyAction, &mimeData,
			Qt::LeftButton, Qt::NoModifier);
		graph.deliverDragEnter(&enter);
		QVERIFY(!enter.isAccepted());
	}

private:
	SampleTrack* m_track = nullptr;
	SampleClip* m_clip = nullptr;
	SampleEditorDialog* m_dialog = nullptr;
};

QTEST_MAIN(SampleEditorDialogTest)
#include "SampleEditorDialogTest.moc"
