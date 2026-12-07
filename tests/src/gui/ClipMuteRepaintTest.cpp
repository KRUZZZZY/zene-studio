/*
 * ClipMuteRepaintTest.cpp - muting a clip paints it muted, and undo paints it back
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

/*! gui-1129: a clip muted in the song editor stays turquoise.
 *
 *  Since Q050-040 the song editor's clip mute is the registered `clip.set_mute` command, and
 *  `ClipView::toggleMute` dispatches it instead of toggling the model itself. The command writes
 *  the clip's mute BoolModel, and `ClipView` repaints on the CLIP's `dataChanged`
 *  (`ModelView::doConnections`), which the old `Clip::toggleMute()` emitted by hand. The command
 *  did not, so nothing marked the view dirty: `MidiClipView::paintEvent` returned its cached
 *  pixmap and the clip kept its colour. A SELECTED clip with no colour of its own had no muted
 *  tone at all either - `ClipView::getColorForDisplay` answered `selectedColor()` whatever the
 *  mute said - and a right-clicked clip is the selected one.
 *
 *  These cases drive the person's own path - the clip's context menu and its
 *  "Mute/unmute (Ctrl + middle click)" item - and check what is PAINTED, plus the one case that
 *  paints the colour decision directly (a selected clip with no colour of its own).
 */

#include <QtTest>

#include <memory>

#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include <QHash>
#include <QImage>
#include <QJsonObject>
#include <QMenu>
#include <QPixmap>
#include <QTemporaryDir>
#include <QTimer>

#include "Clip.h"
#include "ClipView.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "ProjectJournal.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "MidiClip.h"
#include "Note.h"
#include "Song.h"
#include "SongEditor.h"
#include "TimePos.h"
#include "Track.h"
#include "TrackView.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

constexpr tick_t Bar = 192;

//! The colour the cases paint a clip in: the turquoise of the finding.
const QColor Turquoise(0, 180, 170);

QMenu* visibleMenu()
{
	for (QWidget* widget : QApplication::topLevelWidgets())
	{
		auto* menu = qobject_cast<QMenu*>(widget);
		if (menu != nullptr && menu->isVisible()) { return menu; }
	}
	return nullptr;
}

QAction* itemMentioning(QMenu* menu, const QString& text)
{
	for (QAction* action : menu->actions())
	{
		if (action->text().contains(text)) { return action; }
	}
	return nullptr;
}

/*! The colour most of the clip's body is painted. The body is a vertical gradient and the bar
 *  lines cross it, so no single pixel is "the clip's colour"; the mode of the body is what a
 *  person reads as one. */
QColor bodyColour(const QPixmap& pixmap)
{
	const QImage image = pixmap.toImage();
	QHash<QRgb, int> counts;
	QRgb commonest = 0;
	int best = 0;
	const int top = image.height() / 4;
	const int bottom = image.height() - top;
	for (int y = top; y < bottom; ++y)
	{
		for (int x = 2; x < image.width() - 2; ++x)
		{
			const QRgb pixel = image.pixel(x, y);
			const int count = ++counts[pixel];
			if (count > best)
			{
				best = count;
				commonest = pixel;
			}
		}
	}
	return QColor::fromRgba(commonest);
}

//! What the clip's context menu did.
struct MenuMute
{
	bool opened = false;          //!< the right-click opened the clip's menu
	bool found = false;           //!< the menu carries the Mute item
	bool repaintPending = false;  //!< the action marked the clip view for repaint (read before any paint)
};

/*! The person's path: the clip's own context menu, and its "Mute/unmute" item. The menu runs in
 *  its own event loop (`QMenu::exec`), so the timer that drives it fires inside that loop; the
 *  result is shared because the timer outlives this frame if the menu never opens. */
std::shared_ptr<MenuMute> muteFromTheContextMenu(ClipView* view)
{
	auto result = std::make_shared<MenuMute>();
	QTimer::singleShot(0, view, [view, result] {
		QMenu* menu = visibleMenu();
		if (menu == nullptr) { return; }
		result->opened = true;
		QAction* mute = itemMentioning(menu, QStringLiteral("Mute/unmute"));
		if (mute != nullptr)
		{
			result->found = true;
			mute->trigger();
			result->repaintPending = view->needsUpdate();
		}
		menu->close();
	});
	const QPoint at = view->rect().center();
	QContextMenuEvent event(QContextMenuEvent::Mouse, at, view->mapToGlobal(at));
	QCoreApplication::sendEvent(view, &event);
	return result;
}

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

} // namespace

class ClipMuteRepaintTest : public QObject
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
		Engine::getSong()->clearProject();
		QVERIFY(run(QStringLiteral("arrangement.zoom"), {{QStringLiteral("pixels_per_bar"), 40},
			{QStringLiteral("anchor"), QStringLiteral("start")}}).ok);
		m_track = Track::create(Track::Type::Instrument, Engine::getSong());
		QVERIFY(m_track != nullptr);
		m_clip = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(0)));
		QVERIFY(m_clip != nullptr);
		m_clip->setName(QString());
		m_clip->setAutoResize(false);
		m_clip->changeLength(TimePos(2 * Bar));
		// A piano-roll note makes it the arranger's melody clip - a new MIDI clip starts as a step
		// clip, which is painted with the pattern background and is not the colour the finding is
		// about (MidiClip::addNote re-derives the type from the notes).
		m_clip->addNote(Note(TimePos(Bar), TimePos(0), 60, 100));
		QVERIFY2(m_clip->type() == MidiClip::Type::MelodyClip, "the clip is not the melody clip the arranger draws");
		QCoreApplication::processEvents();
		m_view = viewOf(m_clip);
		QVERIFY(m_view != nullptr);
		QVERIFY2(m_view->width() > 10 && m_view->height() > 10, "the clip view was not laid out");
		m_editor->selectAllClips(false);
		QCoreApplication::processEvents();
	}

	/*! The finding's repro: right-click the clip, choose Mute, look at it. The clip is painted in
	 *  its own colour, so the muted tone exists either way - what the mute has to do is make the
	 *  view repaint, and the unmute has to paint the clip exactly as it was. */
	void theMenuMuteGreysTheClipAndUnmutePaintsItBack()
	{
		m_clip->setColor(Turquoise);
		m_view->setSelected(true);
		const QImage playing = m_view->grab().toImage();
		const QColor before = bodyColour(QPixmap::fromImage(playing));

		const std::shared_ptr<MenuMute> mute = muteFromTheContextMenu(m_view);
		QVERIFY2(mute->opened, "the clip's right-click opened no context menu");
		QVERIFY2(mute->found, "the clip's context menu has no Mute/unmute item");
		QVERIFY2(m_clip->isMuted(), "the menu's Mute/unmute item did not mute the clip");
		QVERIFY2(mute->repaintPending, "the muted clip was not marked for repaint");
		QCoreApplication::processEvents();

		const QColor muted = bodyColour(m_view->grab());
		QVERIFY2(muted != before, "the muted clip is painted the colour it had before");
		QVERIFY2(muted.value() < Turquoise.value(), "the muted clip is not dimmed");
		QVERIFY2(muted.hsvSaturation() < Turquoise.hsvSaturation(), "the muted clip is not greyed");

		QVERIFY(muteFromTheContextMenu(m_view)->found);
		QVERIFY2(!m_clip->isMuted(), "the second Mute/unmute did not unmute the clip");
		QCoreApplication::processEvents();
		QVERIFY2(m_view->grab().toImage() == playing, "the unmuted clip was not painted as it was before");
	}

	/*! Ctrl+Z after the mute: the journal restores the clip's mute BoolModel, so the announcement
	 *  has to come from the model itself - a command that announced its own write would leave the
	 *  undone clip painted muted. */
	void undoingTheMutePaintsTheClipBack()
	{
		m_view->setSelected(true);
		const QImage playing = m_view->grab().toImage();
		const int depthBefore = Engine::projectJournal()->undoDepth();

		QVERIFY(muteFromTheContextMenu(m_view)->found);
		QVERIFY(m_clip->isMuted());
		QCOMPARE(Engine::projectJournal()->undoDepth(), depthBefore + 1);
		QCoreApplication::processEvents();
		// The mute has to be PAINTED first: an undone repaint that never happened paints nothing and
		// would make the case below pass on a clip nobody ever repainted.
		QVERIFY2(m_view->grab().toImage() != playing, "the muted clip was not painted muted before the undo");

		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY2(!m_clip->isMuted(), "control.undo did not take the mute back");
		QCoreApplication::processEvents();
		QVERIFY2(m_view->grab().toImage() == playing, "the undone clip was not painted as it was before");
	}

	/*! A clip with no colour of its own, selected - the clip a right-click lands on. Its muted tone
	 *  is a theme question, so the case pins the two tokens it reads; the regression is that the
	 *  selected colour was answered whatever the mute said, so muting such a clip changed nothing. */
	void aSelectedClipWithNoColourOfItsOwnTakesAMutedTone()
	{
		const QColor selected(0, 107, 101);
		m_view->setSelectedColor(selected);
		m_view->setSelected(true);
		QCOMPARE(m_view->getColorForDisplay(Qt::black), selected);

		QVERIFY(run(QStringLiteral("clip.set_mute"), {{QStringLiteral("clip"), control::clipIdOf(m_clip)},
			{QStringLiteral("muted"), true}}).ok);
		const QColor muted = m_view->getColorForDisplay(Qt::black);
		QVERIFY2(muted != selected, "a selected muted clip is painted the selected colour");
		QVERIFY2(muted.value() < selected.value(), "a selected muted clip is not dimmed");
		QVERIFY2(muted.hsvSaturation() < selected.hsvSaturation(), "a selected muted clip is not greyed");

		QVERIFY(run(QStringLiteral("clip.set_mute"), {{QStringLiteral("clip"), control::clipIdOf(m_clip)},
			{QStringLiteral("muted"), false}}).ok);
		QCOMPARE(m_view->getColorForDisplay(Qt::black), selected);
	}

	/*! The refusals: a locked clip is not muted through the menu, and a write that does not move
	 *  the value announces nothing - no journal step and no repaint either. */
	void aRefusedMuteAndAnIdempotentWriteChangeNothing()
	{
		m_view->setSelected(true);
		QVERIFY(run(QStringLiteral("clip.set_locked"), {{QStringLiteral("clip"), control::clipIdOf(m_clip)}}).ok);
		m_view->grab();  // clears the pending-repaint flag the lock badge sync set

		const std::shared_ptr<MenuMute> refused = muteFromTheContextMenu(m_view);
		QVERIFY2(refused->found, "a locked clip's context menu has no Mute/unmute item");
		QVERIFY2(!m_clip->isMuted(), "a locked clip was muted through the menu");
		QVERIFY2(!refused->repaintPending, "a refused mute marked the clip for repaint");

		QVERIFY(run(QStringLiteral("clip.set_locked"), {{QStringLiteral("clip"), control::clipIdOf(m_clip)},
			{QStringLiteral("locked"), false}}).ok);
		m_view->grab();
		QVERIFY(run(QStringLiteral("clip.set_mute"), {{QStringLiteral("clip"), control::clipIdOf(m_clip)},
			{QStringLiteral("muted"), true}}).ok);
		QVERIFY2(m_view->needsUpdate(), "the muted clip was not marked for repaint");
		m_view->grab();
		QVERIFY(run(QStringLiteral("clip.set_mute"), {{QStringLiteral("clip"), control::clipIdOf(m_clip)},
			{QStringLiteral("muted"), true}}).ok);
		QVERIFY2(!m_view->needsUpdate(), "a write that did not move the value marked the clip for repaint");
	}

private:
	ClipView* viewOf(const Clip* clip) const
	{
		for (ClipView* view : m_editor->findChildren<ClipView*>())
		{
			if (view->getClip() == clip) { return view; }
		}
		return nullptr;
	}

	QTemporaryDir m_home;
	SongEditor* m_editor = nullptr;
	Track* m_track = nullptr;
	MidiClip* m_clip = nullptr;
	ClipView* m_view = nullptr;
};

QTEST_MAIN(ClipMuteRepaintTest)
#include "ClipMuteRepaintTest.moc"
