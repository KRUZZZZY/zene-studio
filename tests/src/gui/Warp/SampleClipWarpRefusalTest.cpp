/*
 * SampleClipWarpRefusalTest.cpp - a warp gesture the engine refuses says why (cluster gui-1201)
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.
 */

// Everything here drives the REAL song editor. The clip's own SampleClipView takes the double-click, the
// registered warp.add is what refuses it, and what is asserted is the state the gesture leaves plus what the
// musician is told: the command's own words on the status bar and floating over the editor. Before this fix the
// waveform's handlers dropped the ControlResult, so a refusal left no marker and no reason. warp.set is only the
// setup that fills the map to the engine's capacity - the gesture under test is the double-click.

#include <QtTest>

#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include <QColor>
#include <QDir>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QTimer>

#include <cmath>
#include <memory>
#include <utility>
#include <vector>

#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "../GuiTestApplication.h"
#include "MainWindow.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleClipView.h"
#include "SampleFrame.h"
#include "SampleTrack.h"
#include "Song.h"
#include "SongEditor.h"
#include "TextFloat.h"
#include "TrackContainerView.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

constexpr int kRate = 44100;
constexpr int kSeconds = 4;

//! Silence: this test is about the markers, not about what they pin.
std::shared_ptr<const SampleBuffer> silentBuffer()
{
	std::vector<SampleFrame> data(static_cast<std::size_t>(kSeconds) * kRate, SampleFrame(0.0f, 0.0f));
	return std::make_shared<const SampleBuffer>(data.data(), data.size(), kRate);
}

//! Every floating message on screen, joined: a TextFloat is a top-level window of its own.
QString floated()
{
	QString text;
	for (QWidget* window : QApplication::topLevelWidgets())
	{
		if (dynamic_cast<TextFloat*>(window) == nullptr) { continue; }
		for (QLabel* label : window->findChildren<QLabel*>()) { text += label->text() + QLatin1Char(' '); }
	}
	return text;
}

void closeFloats()
{
	for (QWidget* window : QApplication::topLevelWidgets())
	{
		if (dynamic_cast<TextFloat*>(window) != nullptr) { window->close(); delete window; }
	}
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

//! The action called @a text in @a menu, or null.
QAction* actionNamed(const QMenu* menu, const QString& text, bool submenu)
{
	for (QAction* action : menu->actions())
	{
		if (action->text() == text && (action->menu() != nullptr) == submenu) { return action; }
	}
	return nullptr;
}

//! Opens the clip's context menu and triggers [submenu] > action; false if either was not there.
bool triggerInSubmenu(QWidget* target, const QString& submenu, const QString& wanted)
{
	bool found = false;
	QTimer::singleShot(0, [&]() {
		QMenu* menu = openMenu();
		if (menu == nullptr) { return; }
		const QAction* entry = actionNamed(menu, submenu, true);
		QAction* action = entry != nullptr ? actionNamed(entry->menu(), wanted, false) : nullptr;
		if (action != nullptr) { found = true; action->trigger(); }
		menu->close();
	});
	QTimer::singleShot(1500, []() {
		if (QWidget* popup = QApplication::activePopupWidget()) { popup->close(); }
	});
	const QPoint at(target->width() / 2, target->height() / 2);
	QContextMenuEvent context(QContextMenuEvent::Mouse, at, target->mapToGlobal(at), Qt::NoModifier);
	QCoreApplication::sendEvent(target, &context);
	return found;
}

void movePointer(QWidget* target, const QPoint& to, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
{
	QMouseEvent move(QEvent::MouseMove, QPointF(to), QPointF(target->mapToGlobal(to)), Qt::NoButton, Qt::LeftButton, modifiers);
	QCoreApplication::sendEvent(target, &move);
}

//! warp.list as the agent reads it: [source_frame, offset_ticks] per marker, in order.
std::vector<std::pair<qint64, qint64>> agentMapOf(const Clip* clip)
{
	std::vector<std::pair<qint64, qint64>> map;
	const ControlResult list = ControlRegistry::instance()->invoke(QStringLiteral("warp.list"),
		{{QStringLiteral("clip"), control::clipIdOf(clip)}});
	for (const QJsonValue& value : list.result.value(QStringLiteral("markers")).toArray())
	{
		const QJsonObject marker = value.toObject();
		map.emplace_back(static_cast<qint64>(marker.value(QStringLiteral("source_frame")).toDouble()),
			static_cast<qint64>(marker.value(QStringLiteral("offset_ticks")).toDouble()));
	}
	return map;
}

//! How many rows of pixel column @a x of the clip carry the warp guide's amber.
int amberRowsAt(const QImage& image, int x)
{
	int rows = 0;
	if (x < 0 || x >= image.width()) { return 0; }
	for (int y = 0; y < image.height(); ++y)
	{
		const QColor c = image.pixelColor(x, y);
		if (c.red() > 0xe0 && c.green() > 0x90 && c.green() < 0xc8 && c.blue() < 0x40) { ++rows; }
	}
	return rows;
}

} // namespace

class SampleClipWarpRefusalTest : public QObject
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
		m_editor = getGUI()->songEditor()->m_editor;
		QCoreApplication::processEvents();
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init()
	{
		// The Knife regression below switches the arranger tool; never leak it into the next case.
		m_editor->setEditModeDraw();
		Engine::getSong()->clearProject();
		m_track = new SampleTrack(Engine::getSong());
		m_clip = dynamic_cast<SampleClip*>(m_track->createClip(TimePos(0)));
		QVERIFY(m_clip != nullptr);
		m_clip->setSampleBuffer(silentBuffer());
		m_clip->changeLength(TimePos(static_cast<int>(kSeconds * kRate / Engine::framesPerTick(kRate))));
		m_clip->setAutoResize(false);
		Engine::getSong()->updateLength();
		m_editor->realignTracks();
		QCoreApplication::processEvents();
		m_view = nullptr;
		for (SampleClipView* view : m_editor->findChildren<SampleClipView*>())
		{
			if (view->getClip() == m_clip) { m_view = view; }
		}
		QVERIFY2(m_view != nullptr, "the song editor built no view for the sample clip");
		QVERIFY2(m_view->warpOverlayFrame(0).pixelsPerTick > 0.3f, "the clip is too narrow to point at");
	}

	//! The reported gesture: with warp editing on, a double-click the engine refuses adds nothing and changes no
	//! undo step - and says why, in the command's own words, on the status bar and over the editor. A double-click
	//! that lands adds its marker and says nothing, so the message belongs to refusals only.
	void aRefusedDoubleClickExplainsItselfAndChangesNothing()
	{
		QVERIFY2(triggerInSubmenu(m_view, QStringLiteral("Warp markers"), QStringLiteral("Edit warp markers")),
			"the clip's context menu has no Warp markers > Edit warp markers");
		QVERIFY(m_view->warpEditing());
		closeFloats();
		QVERIFY2(floated().isEmpty(), qPrintable(QStringLiteral("a message was already on screen: %1").arg(floated())));

		// The map at the engine's own capacity, so the next add has nowhere to go.
		const ControlResult filled = setMarkers(maxMap());
		QVERIFY2(filled.ok, qPrintable(filled.errorMessage));
		const int depthBefore = undoDepth();
		const std::vector<std::pair<qint64, qint64>> mapBefore = agentMapOf(m_clip);
		capture(QStringLiteral("warp-refused-before"));

		// Two hundred ticks clear of the markers' own lines: this double-click is an ADD, and warp.add refuses it.
		doubleClickAt(pixelOfTick(300));
		QCoreApplication::processEvents();

		QCOMPARE(static_cast<int>(m_clip->warpMarkers().size()), WarpMarkers::MaxMarkers);
		QCOMPARE(agentMapOf(m_clip), mapBefore);
		QCOMPARE(undoDepth(), depthBefore);
		const QString said = floated();
		const QString status = getGUI()->mainWindow()->statusBar()->currentMessage();
		QVERIFY2(said.contains(QStringLiteral("maximum")) && status.contains(QStringLiteral("maximum")),
			qPrintable(QStringLiteral("a refused warp.add was silent: on screen '%1', on the status bar '%2'")
				.arg(said, status)));
		capture(QStringLiteral("warp-refused-after"));
		closeFloats();

		// The message is for refusals only: this double-click lands, and nothing is reported.
		QVERIFY2(setMarkers(QJsonArray()).ok, "the clip would not take an empty map");
		doubleClickAt(pixelOfTick(100));
		QCoreApplication::processEvents();
		QCOMPARE(m_clip->warpMarkers().size(), std::size_t{1});
		QVERIFY2(floated().isEmpty(), qPrintable(QStringLiteral("an add that landed still reported: '%1'").arg(floated())));
	}

	//! GUI SWEEP 050/m0-train-61: once edit mode has painted the clip (filling its cached image), a double-click that
	//! adds a marker must repaint it, so the amber line is on screen and not only in the marker map.
	void aMarkerAddedAfterTheClipPaintedInEditModeShowsAsALine()
	{
		QVERIFY(triggerInSubmenu(m_view, QStringLiteral("Warp markers"), QStringLiteral("Edit warp markers")));
		const int x = pixelOfTick(100);
		QCOMPARE(amberRowsAt(m_view->grab().toImage(), x), 0);  // painted once in edit mode, no marker yet

		doubleClickAt(x);
		QCoreApplication::processEvents();
		QCOMPARE(m_clip->warpMarkers().size(), std::size_t{1});

		const int markerX = pixelOfTick(static_cast<int>(m_clip->warpMarkers()[0].offsetTicks));
		QVERIFY2(amberRowsAt(m_view->grab().toImage(), markerX) > m_view->height() / 2,
			"the added marker is not drawn: the clip painted from a stale cached image");
	}

	//! gui-1211: Knife mode must not bypass ENABLED warp editing. With the clip selected, the arranger in
	//! Knife and Warp markers > Edit warp markers on, a double-click adds a marker (amber line), dragging it
	//! moves it (one warp.move, undone by one undo), a double-click on it removes it, and the clip itself is
	//! neither moved nor split. With editing turned back off, Knife's double-click guard applies again.
	void warpEditingSurvivesKnifeModeForAddDragUndoAndRemove()
	{
		m_view->setSelected(true);
		m_editor->setEditModeKnife();
		QVERIFY(static_cast<TrackContainerView*>(m_editor)->knifeMode());
		QVERIFY(triggerInSubmenu(m_view, QStringLiteral("Warp markers"), QStringLiteral("Edit warp markers")));
		QVERIFY(m_view->warpEditing());
		m_view->setWarpSnap(WarpSnap::Off);
		QCoreApplication::processEvents();

		const int tolerance = static_cast<int>(std::ceil(1.0f / m_view->warpOverlayFrame(0).pixelsPerTick));
		const int y = m_view->height() / 2;
		QTest::mouseDClick(m_view, Qt::LeftButton, Qt::NoModifier, QPoint(pixelOfTick(100), y));
		QCoreApplication::processEvents();

		QCOMPARE(m_clip->warpMarkers().size(), 1);
		QCOMPARE(m_track->numOfClips(), 1);
		QCOMPARE(m_clip->startPosition().getTicks(), 0);
		const auto beforeDrag = agentMapOf(m_clip);
		const int addedOffset = static_cast<int>(beforeDrag.at(0).second);
		QVERIFY2(std::abs(addedOffset - 100) <= tolerance, "the marker is not where the double-click was");
		QVERIFY2(amberRowsAt(m_view->grab().toImage(), pixelOfTick(addedOffset)) > m_view->height() / 2,
			"no amber line through the waveform at the added marker");
		saveShotIfAsked();

		QTest::mousePress(m_view, Qt::LeftButton, Qt::NoModifier, QPoint(pixelOfTick(addedOffset), y));
		QVERIFY(m_view->warpDragging());
		movePointer(m_view, QPoint(pixelOfTick(140), y));
		QTest::mouseRelease(m_view, Qt::LeftButton, Qt::NoModifier, QPoint(pixelOfTick(140), y));
		QCoreApplication::processEvents();
		QCOMPARE(static_cast<int>(agentMapOf(m_clip).size()), 1);
		QVERIFY2(std::abs(static_cast<int>(agentMapOf(m_clip).at(0).second) - 140) <= tolerance + 1,
			"the dragged marker did not land where it was dropped");
		QCOMPARE(m_track->numOfClips(), 1);
		QCOMPARE(m_clip->startPosition().getTicks(), 0);

		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("control.undo")).ok);
		QCoreApplication::processEvents();
		QCOMPARE(agentMapOf(m_clip), beforeDrag);

		const int markerX = pixelOfTick(static_cast<int>(m_clip->warpMarkers()[0].offsetTicks));
		QTest::mouseDClick(m_view, Qt::LeftButton, Qt::NoModifier, QPoint(markerX, y));
		QCoreApplication::processEvents();
		QVERIFY(m_clip->warpMarkers().empty());

		// Editing off restores the Knife guard: a double-click neither adds nor opens the sample picker path.
		m_view->setWarpEditing(false);
		QTest::mouseDClick(m_view, Qt::LeftButton, Qt::NoModifier, QPoint(pixelOfTick(100), y));
		QCoreApplication::processEvents();
		QVERIFY(m_clip->warpMarkers().empty());
		QCOMPARE(m_track->numOfClips(), 1);

		m_editor->setEditModeDraw();
		QVERIFY(!static_cast<TrackContainerView*>(m_editor)->knifeMode());
	}

private:
	//! The engine's full marker set: strictly increasing in both coordinates, one marker per tick.
	static QJsonArray maxMap()
	{
		QJsonArray markers;
		for (int i = 0; i < WarpMarkers::MaxMarkers; ++i)
		{
			markers.append(QJsonObject{{QStringLiteral("source_frame"), 1000 + 1000 * i},
				{QStringLiteral("offset_ticks"), i}});
		}
		return markers;
	}

	//! warp.set through the registered command: the agent's own way to put a whole map on the clip.
	ControlResult setMarkers(const QJsonArray& markers)
	{
		const ControlResult result = ControlRegistry::instance()->invoke(QStringLiteral("warp.set"),
			{{QStringLiteral("clip"), control::clipIdOf(m_clip)}, {QStringLiteral("markers"), markers}});
		QCoreApplication::processEvents();
		return result;
	}

	int pixelOfTick(int tick) const
	{
		return static_cast<int>(std::lround(tick * m_view->warpOverlayFrame(0).pixelsPerTick));
	}

	void doubleClickAt(int x)
	{
		QTest::mouseDClick(m_view, Qt::LeftButton, Qt::NoModifier, QPoint(x, m_view->height() / 2));
	}

	int undoDepth() const
	{
		return ControlRegistry::instance()->invoke(QStringLiteral("control.undo_depth"))
			.result.value(QStringLiteral("depth")).toInt();
	}

	//! The report's GUI artifact: the state the gesture leaves, rendered by the product's own window.screenshot
	//! command into $QWEN_CAPTURE_DIR. Nothing is written when the harness is not asked for it.
	void capture(const QString& name)
	{
		const QString dir = qEnvironmentVariable("QWEN_CAPTURE_DIR");
		if (dir.isEmpty()) { return; }
		QVERIFY2(QDir().mkpath(dir), qPrintable(dir));
		getGUI()->mainWindow()->statusBar()->show();
		QCoreApplication::processEvents();
		const ControlResult shot = ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), QDir(dir).filePath(name + QStringLiteral(".png"))},
				{QStringLiteral("window"), QStringLiteral("main")}});
		QVERIFY2(shot.ok, qPrintable(shot.errorMessage));
	}

	//! Writes the clip view as drawn now to the absolute path in ZENE_WARP_KNIFE_SHOT, when that names one,
	//! and nothing otherwise. The clip view is not a top-level window, so window.screenshot(window=active)
	//! cannot target it; this grab() is the fallback capture() above cannot make for a child widget.
	void saveShotIfAsked()
	{
		const QString path = qEnvironmentVariable("ZENE_WARP_KNIFE_SHOT");
		if (path.isEmpty()) { return; }
		QVERIFY2(m_view->grab().save(path, "PNG"), qPrintable(path));
	}

	QTemporaryDir m_home;
	SongEditor* m_editor = nullptr;
	SampleTrack* m_track = nullptr;
	SampleClip* m_clip = nullptr;
	SampleClipView* m_view = nullptr;
};

QTEST_MAIN(SampleClipWarpRefusalTest)
#include "SampleClipWarpRefusalTest.moc"
