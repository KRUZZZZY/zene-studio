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
#include <QImage>
#include <QMenu>
#include <QPainter>
#include <QStringList>
#include <QTemporaryDir>
#include <QTimer>

#include <algorithm>
#include <memory>
#include <vector>

#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleClipView.h"
#include "SampleEditorDialog.h"
#include "SampleFrame.h"
#include "SampleTrack.h"
#include "ShellCommandMenus.h"
#include "Song.h"
#include "SongEditor.h"
#include "TimePos.h"
#include "Track.h"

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

private:
	QTemporaryDir m_home;
	SampleTrack* m_track = nullptr;
	SampleClip* m_clip = nullptr;
	SampleClipView* m_view = nullptr;
};

QTEST_MAIN(SampleClipContextMenuTest)
#include "SampleClipContextMenuTest.moc"
