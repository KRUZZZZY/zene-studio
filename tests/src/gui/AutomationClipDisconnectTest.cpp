/*
 * AutomationClipDisconnectTest.cpp - disconnect waits for an in-flight automation render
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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 */

#include <QtTest>

#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileInfo>
#include <QMenu>
#include <QMimeData>
#include <QTemporaryDir>
#include <QTimer>
#include <QWindow>

#include <atomic>
#include <chrono>
#include <concepts>
#include <condition_variable>
#include <future>
#include <mutex>
#include <optional>
#include <thread>

#include "AudioEngine.h"
#include "AutomatableModel.h"
#include "AutomationClip.h"
#include "AutomationClipView.h"
#include "AutomationEditor.h"
#include "AutomationTrack.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "ProjectJournal.h"
#include "Song.h"
#include "SongEditor.h"
#include "StringPairDrag.h"
#include "Track.h"
#include "TrackContainerView.h"
#include "TrackView.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

AutomationClipView* viewOf(const AutomationClip* clip)
{
	for (TrackView* trackView : getGUI()->songEditor()->m_editor->trackViews())
	{
		for (AutomationClipView* view : trackView->findChildren<AutomationClipView*>())
		{
			if (view->getClip() == clip) { return view; }
		}
	}
	return nullptr;
}

template <typename ClipType>
bool removeObjectIfAvailable(ClipType& clip, AutomatableModel* model, std::atomic<bool>& available)
{
	if constexpr (requires { { clip.removeObject(model) } -> std::same_as<bool>; })
	{
		available.store(true, std::memory_order_release);
		return clip.removeObject(model);
	}
	else
	{
		available.store(false, std::memory_order_release);
		return false;
	}
}

//! The rendezvous of the target-change seam (AutomationClip's test seam).
//!
//! The seam is called twice per target-list change:
//! - Before: the thread is inside the change, before it takes the engine's
//!   change guard (the lock the render thread holds for a whole period). The
//!   probe PARKS the thread there until the test lets it go, so the test knows
//!   the thread is inside the change and not merely late.
//! - Holding: the thread is HOLDING ON - the acquisition of the engine's
//!   change guard was CONTENDED: the test thread held the same engine change
//!   lock that renderNextPeriod() holds when the acquisition was attempted.
//!   The change therefore waits for the test thread to release that lock.
//!   The report is made AT the acquisition, on the acquiring thread, so it is
//!   positive evidence that the thread really reached the guard.
//!
//! The test asserts on the OBSERVED report, not on a timeout: a thread that
//! never reached the guard reports nothing, and a change that took the guard
//! while the render held it reports nothing either - both fail the same way.
std::mutex s_probeMutex;
std::condition_variable s_probeCv;
bool s_atBefore = false;
bool s_contended = false;
bool s_allowProbe = false;

void targetChangeProbe(AutomationClip::TargetChangePoint point)
{
	std::unique_lock lock(s_probeMutex);
	if (point == AutomationClip::TargetChangePoint::Before)
	{
		s_atBefore = true;
		s_probeCv.notify_all();
		s_probeCv.wait(lock, [] { return s_allowProbe; });
		return;
	}
	s_contended = true;
	s_probeCv.notify_all();
}

void installProbe()
{
	{
		std::lock_guard lock(s_probeMutex);
		s_atBefore = false;
		s_contended = false;
		s_allowProbe = false;
	}
	AutomationClip::setTargetChangeProbeForTest(&targetChangeProbe);
}

void removeProbe()
{
	AutomationClip::setTargetChangeProbeForTest(nullptr);
	{
		std::lock_guard lock(s_probeMutex);
		s_allowProbe = true;
	}
	s_probeCv.notify_all();
}

//! Wait for the changing thread to reach the seam. The window is a DEADLOCK
//! GUARD, not the proof: the proof is the report the thread makes, and a
//! thread that never arrives simply fails the assertion below.
bool awaitBefore()
{
	std::unique_lock lock(s_probeMutex);
	return s_probeCv.wait_for(lock, std::chrono::seconds(30), [] { return s_atBefore; });
}

//! Wait for the report of a contended acquisition of the engine's change
//! guard. The test thread is holding it; the window is a deadlock guard, and
//! the report is the proof.
bool awaitContended()
{
	std::unique_lock lock(s_probeMutex);
	return s_probeCv.wait_for(lock, std::chrono::seconds(30), [] { return s_contended; });
}

//! Let the parked thread continue towards the guard.
void releaseProbe()
{
	{
		std::lock_guard lock(s_probeMutex);
		s_allowProbe = true;
	}
	s_probeCv.notify_all();
}

//! The popup menu that is open now (the active popup, else any visible
//! top-level menu), or null. The pattern SampleClipContextMenuTest drives.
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

//! Finds the Disconnect entry for @a model inside the open clip menu (via its
//! Connections submenu) and triggers it, then closes the menu. Runs inside the
//! menu's own event loop from a zero-timer, the way a right-click does. Returns
//! whether the entry was found and triggered.
bool triggerDisconnectViaMenu(QWidget* view, const AutomatableModel* model)
{
	bool triggered = false;
	QTimer::singleShot(0, view, [model, &triggered] {
		QMenu* menu = openMenu();
		if (menu == nullptr) { return; }
		const QString wanted = QStringLiteral("Disconnect \"%1\"").arg(model->fullDisplayName());
		for (QAction* top : menu->actions())
		{
			auto* sub = top->menu();
			if (sub == nullptr) { continue; }
			for (QAction* entry : sub->actions())
			{
				if (entry->text() == wanted) { entry->trigger(); triggered = true; break; }
			}
		}
		menu->close();
	});
	const QPoint at(view->width() / 2, view->height() / 2);
	QContextMenuEvent context(QContextMenuEvent::Mouse, at, view->mapToGlobal(at), Qt::NoModifier);
	QCoreApplication::sendEvent(view, &context);
	return triggered;
}

//! Delivers Ctrl+Z to @a target's window, as a typed key does (the pattern
//! PianoRollUndoKeyTest drives): activates the window and clicks Key_Z on its
//! QWindow, so Edit > Undo's application-wide shortcut fires.
bool pressCtrlZ(QWidget* target)
{
	QWidget* window = target->window();
	window->raise();
	window->activateWindow();
	if (!QTest::qWaitForWindowActive(window)) { return false; }
	QApplication::setActiveWindow(window);
	target->setFocus();
	QWindow* keyWindow = window->windowHandle();
	if (keyWindow == nullptr) { return false; }
	QTest::keyClick(keyWindow, Qt::Key_Z, Qt::ControlModifier);
	QCoreApplication::processEvents();
	return true;
}

//! Drops the StringPair payload of @a model on @a receiver through the real
//! drag-enter/drop event path (the pattern TrackRouteDropTest drives), with
//! the exact MIME a knob drag publishes. QCoreApplication::sendEvent routes a
//! drag event only when the receiver accepts drops, so enable it here the way
//! the product widgets do (AutomationEditorWindow sets it in its constructor).
//! Neither drop handler calls accept() on the event (they just act), so the
//! return value is whether the receiver's handler ran and connected the
//! model, read back from the clip's target list — the behavioural proof.
bool dropModelOn(QWidget* receiver, AutomatableModel* model, AutomationClip* clip)
{
	receiver->setAcceptDrops(true);
	std::unique_ptr<QMimeData> mime(StringPairDrag::createMimeData(
		QStringLiteral("automatable_model"), QString::number(model->id())));
	const QPoint at(receiver->width() / 2, receiver->height() / 2);
	QDragEnterEvent enter(at, Qt::CopyAction, mime.get(), Qt::LeftButton, Qt::NoModifier);
	enter.setAccepted(false);
	QCoreApplication::sendEvent(receiver, &enter);
	QDropEvent drop(QPointF(at), Qt::CopyAction, mime.get(), Qt::LeftButton, Qt::NoModifier);
	drop.setAccepted(false);
	QCoreApplication::sendEvent(receiver, &drop);
	QCoreApplication::processEvents();
	for (const auto& target : clip->objectsSnapshot())
	{
		if (target.data() == model) { return true; }
	}
	return false;
}

//! Writes @a widget's grab to $ZENE_DISCONNECT_SHOT/@a name when that variable
//! is set. Only the image write is conditional; every behavioural assertion in
//! the caller runs in ordinary runs. An embedded editor window grabs at its
//! docked size; the caller sizes it first for the capture.
void saveShot(QWidget* widget, const QString& name)
{
	const QByteArray dir = qgetenv("ZENE_DISCONNECT_SHOT");
	if (dir.isEmpty()) { return; }
	const QString path = QString::fromLocal8Bit(dir) + QLatin1Char('/') + name;
	if (widget->grab().save(path, "PNG")) { qInfo().noquote() << "captured with QWidget::grab() -> " << path; }
}

} // namespace

class AutomationClipDisconnectTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		getGUI()->mainWindow()->show();
	}

	void cleanupTestCase() { Engine::destroy(); }

	/*! A target that is connected while the render thread is walking this clip's
	 *  target list must WAIT for that walk: the list is read through a
	 *  reference (objects() releases the clip mutex before the reader uses it),
	 *  so a push_back() that reallocates it under the reader's feet is the
	 *  defect. The engine change guard is what makes the connection wait.
	 *
	 *  The proof is an OBSERVATION, not a timeout: the test thread holds the
	 *  engine change lock also held by renderNextPeriod(), so the acquisition is
	 *  CONTENDED; the seam reports that contention at the attempt.
	 *  A connection that did not take the guard at all reports nothing and
	 *  fails here.
	 */
	void addObjectWaitsForRenderPublication()
	{
		auto* track = dynamic_cast<AutomationTrack*>(Track::create(Track::Type::Automation, Engine::getSong()));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<AutomationClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		FloatModel target{0.5f, 0.0f, 1.0f, 0.01f};

		installProbe();
		std::atomic<bool> published = false;
		std::thread adder;
		bool reached = false;
		bool contended = false;
		{
			// The engine change lock used by renderNextPeriod(), taken here by
			// the test thread so the test can release it at the moment it chooses.
			auto renderLock = std::optional<AudioEngine::RequestChangesGuard>{};
			renderLock.emplace(Engine::audioEngine()->requestChangesGuard());
			adder = std::thread([&]
			{
				clip->addObject(&target, false);
				published.store(true, std::memory_order_release);
			});
			// The connecting thread is parked inside the change now.
			reached = awaitBefore();
			// Let it attempt the test-held engine change lock.
			releaseProbe();
			if (reached)
			{
				// It must find this test thread holding the lock: that contention
				// is reported at the acquisition.
				contended = awaitContended();
			}
			// The test thread releases the lock: the change may now finish.
			renderLock.reset();
		}
		adder.join();
		removeProbe();

		QVERIFY2(reached, "the connecting thread never reached the target change");
		QVERIFY2(contended,
			"connecting a target never reported a contended acquisition of the engine's change guard: "
			"it either went on while the render held the lock, or it never reached the guard");
		QVERIFY(published.load(std::memory_order_acquire));
		QCOMPARE(clip->objects().size(), std::size_t(1));
	}

	void removeObjectWaitsForRenderPublication()
	{
		auto* track = dynamic_cast<AutomationTrack*>(Track::create(Track::Type::Automation, Engine::getSong()));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<AutomationClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		FloatModel target{0.5f, 0.0f, 1.0f, 0.01f};
		clip->addObject(&target, false);

		std::atomic<bool> started = false;
		std::atomic<bool> apiAvailable = false;
		std::promise<bool> removalResult;
		auto result = removalResult.get_future();
		std::thread remover;
		bool remainedPendingWhileRenderHeld = false;
		{
			const auto renderGuard = Engine::audioEngine()->requestChangesGuard();
			remover = std::thread([&]
			{
				started.store(true, std::memory_order_release);
				removalResult.set_value(removeObjectIfAvailable(*clip, &target, apiAvailable));
			});
			while (!started.load(std::memory_order_acquire)) { std::this_thread::yield(); }
			remainedPendingWhileRenderHeld = result.wait_for(std::chrono::milliseconds(250)) == std::future_status::timeout;
		}
		remover.join();

		QVERIFY2(apiAvailable.load(std::memory_order_acquire),
			"AutomationClip must expose target removal through its synchronized API");
		QVERIFY2(remainedPendingWhileRenderHeld,
			"target removal returned while render publication still held the engine change guard");
		QVERIFY(result.get());
		QVERIFY(clip->objects().empty());
	}

	void disconnectActionRemovesTarget()
	{
		auto* track = dynamic_cast<AutomationTrack*>(Track::create(Track::Type::Automation, Engine::getSong()));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<AutomationClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		FloatModel target{0.5f, 0.0f, 1.0f, 0.01f};
		clip->addObject(&target, false);

		QTRY_VERIFY_WITH_TIMEOUT(viewOf(clip) != nullptr, 5000);
		QAction disconnect;
		disconnect.setData(target.id());
		QVERIFY(QMetaObject::invokeMethod(viewOf(clip), "disconnectObject", Qt::DirectConnection,
			Q_ARG(QAction*, &disconnect)));
		QVERIFY(clip->objects().empty());
	}

	//! GUI proof through the real entry points: right-click the clip view so
	//! its Connections submenu opens, trigger its Disconnect entry (the action
	//! the menu builds, through the menu's own triggered signal), then press
	//! Ctrl+Z as a typed key. Every assertion runs in ordinary runs; only the
	//! image write is conditional on $ZENE_DISCONNECT_SHOT (saveShot).
	void disconnectViaMenuAndCtrlZRestores()
	{
		auto* track = dynamic_cast<AutomationTrack*>(Track::create(Track::Type::Automation, Engine::getSong()));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<AutomationClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		FloatModel target{25.0f, 0.0f, 100.0f, 0.01f};
		target.setDisplayName(QStringLiteral("Disconnect proof knob"));
		clip->addObject(&target, false);
		clip->putValue(TimePos(0), 25.0f, false);
		clip->changeLength(TimePos(2, 0));

		QTRY_VERIFY_WITH_TIMEOUT(viewOf(clip) != nullptr, 5000);
		auto* view = viewOf(clip);
		view->show();
		view->activateWindow();
		QCoreApplication::processEvents();

		auto* journal = Engine::projectJournal();
		journal->clearJournal();

		// The real context menu, not a bare slot call.
		QVERIFY2(triggerDisconnectViaMenu(view, &target),
			"the clip's Connections menu offered no Disconnect entry for the target");
		QVERIFY(clip->objects().empty());
		QCOMPARE(journal->undoDepth(), 1);
		saveShot(getGUI()->mainWindow(), QStringLiteral("disconnect-after-menu.png"));

		// Ctrl+Z as a typed key restores the target through the journal.
		QVERIFY2(pressCtrlZ(view), "the window cannot be driven for Ctrl+Z");
		QCOMPARE(clip->objects().size(), std::size_t{1});
		QVERIFY(clip->objects().front().data() == &target);
		QCOMPARE(clip->valueAt(TimePos(0)), 25.0f);
		saveShot(getGUI()->mainWindow(), QStringLiteral("disconnect-undone-restored.png"));
	}

	//! The symmetric connect path on the clip view: dropping a model onto the
	//! clip connects it with one undo step, and undo takes it back off. A
	//! second drop of the same model adds no step (already connected).
	void dropOnClipViewConnectsWithOneUndoStep()
	{
		auto* track = dynamic_cast<AutomationTrack*>(Track::create(Track::Type::Automation, Engine::getSong()));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<AutomationClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		FloatModel target{0.5f, 0.0f, 1.0f, 0.01f};
		target.setDisplayName(QStringLiteral("Drop proof knob"));

		QTRY_VERIFY_WITH_TIMEOUT(viewOf(clip) != nullptr, 5000);
		auto* view = viewOf(clip);
		view->show();
		view->activateWindow();
		QCoreApplication::processEvents();

		auto* journal = Engine::projectJournal();
		journal->clearJournal();

		QVERIFY(dropModelOn(view, &target, clip));
		QCOMPARE(clip->objects().size(), std::size_t{1});
		QVERIFY(clip->objects().front().data() == &target);
		QCOMPARE(journal->undoDepth(), 1);

		QVERIFY(dropModelOn(view, &target, clip));
		QCOMPARE(journal->undoDepth(), 1);
		QCOMPARE(clip->objects().size(), std::size_t{1});

		journal->undo();
		QVERIFY(clip->objects().empty());
		journal->redo();
		QCOMPARE(clip->objects().size(), std::size_t{1});
		QVERIFY(clip->objects().front().data() == &target);

		// Repaint after the redo so the clip shows its connected name.
		QCoreApplication::processEvents();
		view->update();
		QCoreApplication::processEvents();
		saveShot(getGUI()->mainWindow(), QStringLiteral("drop-clipview-connected.png"));
	}

	//! The symmetric connect path in the automation editor window: dropping a
	//! model onto the editor connects it with one undo step, and undo takes
	//! it back off. A second drop of the same model adds no step.
	void dropOnEditorWindowConnectsWithOneUndoStep()
	{
		auto* track = dynamic_cast<AutomationTrack*>(Track::create(Track::Type::Automation, Engine::getSong()));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<AutomationClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		FloatModel target{0.5f, 0.0f, 1.0f, 0.01f};
		target.setDisplayName(QStringLiteral("Editor drop knob"));

		QTRY_VERIFY_WITH_TIMEOUT(viewOf(clip) != nullptr, 5000);
		auto* editorWindow = getGUI()->automationEditor();
		QVERIFY(editorWindow != nullptr);
		editorWindow->setCurrentClip(clip);
		editorWindow->show();
		QCoreApplication::processEvents();

		auto* journal = Engine::projectJournal();
		journal->clearJournal();

		QVERIFY(dropModelOn(editorWindow, &target, clip));
		QCOMPARE(clip->objects().size(), std::size_t{1});
		QVERIFY(clip->objects().front().data() == &target);
		QCOMPARE(journal->undoDepth(), 1);

		QVERIFY(dropModelOn(editorWindow, &target, clip));
		QCOMPARE(journal->undoDepth(), 1);
		QCOMPARE(clip->objects().size(), std::size_t{1});

		journal->undo();
		QVERIFY(clip->objects().empty());
		journal->redo();
		QCOMPARE(clip->objects().size(), std::size_t{1});
		QVERIFY(clip->objects().front().data() == &target);

		// Capture through the automation editor's own open(): it makes the
		// clip current and reveals the automation panel in the shell, so the
		// main-window grab shows the editor holding the connected clip. (The
		// docked editor window itself grabs at a collapsed size.)
		QCoreApplication::processEvents();
		editorWindow->open(clip);
		QCoreApplication::processEvents();
		saveShot(getGUI()->mainWindow(), QStringLiteral("drop-editor-connected.png"));
	}

	void disconnectActionIsOneUndoStep()
	{
		auto* track = dynamic_cast<AutomationTrack*>(Track::create(Track::Type::Automation, Engine::getSong()));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<AutomationClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		FloatModel target{25.0f, 0.0f, 100.0f, 0.01f};
		clip->addObject(&target, false);
		clip->putValue(TimePos(0), 25.0f, false);

		QTRY_VERIFY_WITH_TIMEOUT(viewOf(clip) != nullptr, 5000);
		auto* journal = Engine::projectJournal();
		journal->clearJournal();

		QAction disconnect;
		disconnect.setData(target.id());
		QVERIFY(QMetaObject::invokeMethod(viewOf(clip), "disconnectObject", Qt::DirectConnection,
			Q_ARG(QAction*, &disconnect)));
		QVERIFY(clip->objects().empty());
		QCOMPARE(journal->undoDepth(), 1);

		journal->undo();
		QCOMPARE(clip->objects().size(), std::size_t{1});
		QVERIFY(clip->objects().front().data() == &target);
		QCOMPARE(clip->valueAt(TimePos(0)), 25.0f);

		journal->redo();
		QVERIFY(clip->objects().empty());
	}

	//! Item 1 direct: a bare removeObject() call (no GUI) takes exactly one
	//! checkpoint and undo restores the target through resolveAllIDs (item 3:
	//! the bare <automationclip> root). Without the checkpoint inside
	//! removeObject this test sees undoDepth 0 and an unrestored target.
	void removeObjectIsOneUndoStep()
	{
		auto* track = dynamic_cast<AutomationTrack*>(Track::create(Track::Type::Automation, Engine::getSong()));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<AutomationClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		FloatModel target{25.0f, 0.0f, 100.0f, 0.01f};
		clip->addObject(&target, false);
		clip->putValue(TimePos(0), 25.0f, false);

		auto* journal = Engine::projectJournal();
		journal->clearJournal();

		QVERIFY(clip->removeObject(&target));
		QVERIFY(clip->objects().empty());
		QCOMPARE(journal->undoDepth(), 1);

		journal->undo();
		QCOMPARE(clip->objects().size(), std::size_t{1});
		QVERIFY(clip->objects().front().data() == &target);
		QCOMPARE(clip->valueAt(TimePos(0)), 25.0f);

		journal->redo();
		QVERIFY(clip->objects().empty());
	}

	//! Stale guard: disconnecting a model that is NOT a live target must
	//! not add a step, and removing an absent target must be a no-op.
	void disconnectStaleAddsNoStep()
	{
		auto* track = dynamic_cast<AutomationTrack*>(Track::create(Track::Type::Automation, Engine::getSong()));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<AutomationClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		FloatModel target{0.5f, 0.0f, 1.0f, 0.01f};
		FloatModel other{0.5f, 0.0f, 1.0f, 0.01f};
		clip->addObject(&target, false);

		QTRY_VERIFY_WITH_TIMEOUT(viewOf(clip) != nullptr, 5000);
		auto* journal = Engine::projectJournal();
		journal->clearJournal();

		QAction stale;
		stale.setData(other.id());
		QVERIFY(QMetaObject::invokeMethod(viewOf(clip), "disconnectObject", Qt::DirectConnection,
			Q_ARG(QAction*, &stale)));
		QCOMPARE(journal->undoDepth(), 0);
		QCOMPARE(clip->objects().size(), std::size_t{1});

		QVERIFY(!clip->removeObject(&other));
		QCOMPARE(journal->undoDepth(), 0);
		QCOMPARE(clip->objects().size(), std::size_t{1});
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(AutomationClipDisconnectTest)

#include "AutomationClipDisconnectTest.moc"
