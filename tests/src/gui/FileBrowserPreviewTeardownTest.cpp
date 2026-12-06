/*
 * FileBrowserPreviewTeardownTest.cpp - a destroyed file browser stops the preview it is playing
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

#include <QtTest>

#include <QTemporaryDir>

#include <memory>

#include "ControlRegistry.h"
#include "Engine.h"
#include "FileBrowser.h"
#include "GuiTestApplication.h"
#include "PlayHandle.h"
#include "Song.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

/*! A stand-in for the handle a browser preview holds. It is never added to the engine: what this test
 *  observes is the WIDGET's removal request, and the engine's path for a handle it does not know - a
 *  sample preview's affinityMatters() is false, so the removal is deferred - only compares the pointer
 *  and drops it (AudioEngine::renderStageNoteSetup).
 */
class PreviewHandleSpy : public PlayHandle
{
public:
	PreviewHandleSpy() : PlayHandle(Type::PresetPreviewHandle) { setUsesBuffer(false); }
	void play(std::span<SampleFrame>) override {}
	bool isFinished() const override { return false; }
	bool isFromTrack(const Track*) const override { return false; }
};

} // namespace

/*! Cluster new-p21-165: FileBrowserTreeWidget keeps its preview in a raw PlayHandle whose only owner is
 *  the widget. Its cleanup depended on hideEvent and focusOutEvent; a tree destroyed with a preview
 *  playing - the browser tab or the window going away without either - left a handle nothing could ever
 *  remove, and crashed on a teardown that destroys the window after the engine.
 *
 *  The assertion is the widget's own removal request (the LMMS_TESTING seam in FileBrowser.h), not the
 *  engine's queues: a preview's removal is deferred to the render thread and the engine's staging list
 *  is private, so no queue the engine owns answers "did the widget ask?" deterministically.
 */
class FileBrowserPreviewTeardownTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		ControlRegistry::setReady(true);
		Engine::getSong()->setLoadOnLaunch(false);
	}

	//! The finding: a browser tree destroyed while its preview is still playing stops that preview.
	void destroyingTheTreeWhileAPreviewPlaysStopsThePreview()
	{
		m_spy = std::make_unique<PreviewHandleSpy>();
		auto* tree = new FileBrowserTreeWidget(nullptr);
		tree->setPreviewPlayHandleForTest(m_spy.get());
		FileBrowserTreeWidget::resetPreviewStopRequestsForTest();
		QCOMPARE(FileBrowserTreeWidget::previewStopRequestsForTest(), 0);

		delete tree;

		// Exactly one live handle was dropped, and it was dropped by asking the engine to remove it.
		QCOMPARE(FileBrowserTreeWidget::previewStopRequestsForTest(), 1);
		QCOMPARE(FileBrowserTreeWidget::previewStopRequestsWithoutEngineForTest(), 0);
	}

	/*! The engine goes before the window in a teardown that destroys the GUI last (Engine::destroy
	 *  deletes the audio engine, src/core/Engine.cpp:121). A tree destroyed after it holds a handle it
	 *  must drop without asking the deleted engine to remove it - stopPreview() has to survive a null
	 *  Engine::audioEngine(). This runs last because the engine cannot be initialised again here: the
	 *  config Engine::destroy() deleted carried the Dummy device this test opened.
	 */
	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
		QVERIFY(Engine::audioEngine() == nullptr);

		auto* tree = new FileBrowserTreeWidget(nullptr);
		// Never dereferenced: with no engine the only correct behaviour is to drop the pointer.
		static char notAPlayHandle = 0;
		tree->setPreviewPlayHandleForTest(reinterpret_cast<PlayHandle*>(&notAPlayHandle));
		FileBrowserTreeWidget::resetPreviewStopRequestsForTest();
		delete tree;

		QCOMPARE(FileBrowserTreeWidget::previewStopRequestsForTest(), 0);
		QCOMPARE(FileBrowserTreeWidget::previewStopRequestsWithoutEngineForTest(), 1);
	}

private:
	QTemporaryDir m_home;
	//! Outlives the engine's deferred-removal queue (destroyed with the engine in cleanupTestCase).
	std::unique_ptr<PreviewHandleSpy> m_spy;
};

QTEST_MAIN(FileBrowserPreviewTeardownTest)
#include "FileBrowserPreviewTeardownTest.moc"
