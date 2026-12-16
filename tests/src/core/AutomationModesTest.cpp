/*
 * AutomationModesTest.cpp - Read / Touch / Latch / Write automation modes,
 *                           the no-destruction guarantee, the touch timeout
 *                           and the trim offset (post-alpha/automation-modes)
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

//! Acceptance tests for the automation-mode work.
//!
//! The property this file exists for is the **no-destruction guarantee**: riding
//! a control in Read mode must not alter previously written automation. Every
//! assertion that says "the clip is unchanged" compares the *bits* of the clip's
//! time map - the keys, the in/out values, the tangents - not a rounded float
//! sum. Each such assertion is paired, in the same test, with an inversion
//! (the same harness driven in Touch/Write) that must observe a change, so a
//! read-only assertion cannot pass by being blind.
//!
//! The write path under test is the product's own: `Song::processNextBuffer()`
//! is called repeatedly, exactly as `AudioEngine::renderStageNoteSetup()` calls
//! it on the render thread, and `Song::processAutomations()` decides per tick
//! whether the control is written into its clip or read out of it.

#include <QtTest>

#include <QFile>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <utility>
#include <vector>

#include "AutomatableModel.h"
#include "AutomationClip.h"
#include "AutomationSwitches.h"
#include "AutomationTrack.h"
#include "Controller.h"
#include "ControllerConnection.h"
#include "Engine.h"
#include "ProjectJournal.h"
#include "RealtimeScope.h"
#include "Song.h"
#include "TimePos.h"

using namespace lmms;

namespace
{

using AutomationMode = AutomatableModel::AutomationMode;

//! Bit-exact fingerprint of a clip's time map. `QCOMPARE` on this string is a
//! comparison of raw float bit patterns, so "the recorded automation did not
//! change" cannot be satisfied by a value that merely rounds the same.
QString timeMapBits(const AutomationClip& clip)
{
	const auto hex = [](float value)
	{
		return QString::number(std::bit_cast<std::uint32_t>(value), 16);
	};

	const auto& map = clip.getTimeMap();
	QString out = QStringLiteral("nodes=%1").arg(map.size());
	for (auto it = map.begin(); it != map.end(); ++it)
	{
		out += QLatin1Char(';');
		out += QString::number(it.key());
		out += QLatin1Char(':');
		out += hex(INVAL(it));
		out += QLatin1Char('/');
		out += hex(OUTVAL(it));
		out += QLatin1Char(':');
		out += hex(INTAN(it));
		out += QLatin1Char('/');
		out += hex(OUTTAN(it));
	}
	return out;
}

//! Bit-exact fingerprint of a single node (its in/out value bits), so a claim
//! about one node is not satisfied by "the map still has the same size".
QString nodeBitsAt(const AutomationClip& clip, int pos)
{
	const auto it = clip.getTimeMap().constFind(pos);
	if (it == clip.getTimeMap().end())
	{
		return QStringLiteral("<absent>");
	}
	const auto hex = [](float value)
	{
		return QString::number(std::bit_cast<std::uint32_t>(value), 16);
	};
	return hex(INVAL(it)) + QLatin1Char('/') + hex(OUTVAL(it));
}

//! One automatable control plus the automation clip that drives it, wired the
//! way a mixer channel is wired: a model whose range is [0, 2] (the shape of
//! `MixerChannel::m_volumeModel`) and a clip on an automation track that is part
//! of the song, so `Song::processAutomations()` finds both.
struct Rig
{
	FloatModel volume{1.0f, 0.0f, 2.0f, 0.001f};
	AutomationTrack track;
	AutomationClip clip;

	explicit Rig(Song* song) : track(song), clip(&track) {}

	//! A three-node linear curve: the "previously written automation".
	void writeCurve()
	{
		clip.setProgressionType(AutomationClip::ProgressionType::Linear);
		clip.putValue(0, 0.5f, false);
		clip.putValue(96, 0.25f, false);
		clip.putValue(192, 1.0f, false);
		clip.changeLength(192);
		clip.addObject(&volume);
	}

	//! A single discrete node at 0: the curve applies a constant 0.5 wherever
	//! the playhead is, so expectations are exact.
	void writeConstantCurve()
	{
		clip.setProgressionType(AutomationClip::ProgressionType::Discrete);
		clip.putValue(0, 0.5f, false);
		clip.changeLength(192);
		clip.addObject(&volume);
	}
};

//! Renders @p periods periods from the start of the song. This is what makes
//! `Song::processNextBuffer()` advance the play position over the clip and call
//! `Song::processAutomations()` once per tick.
void playFromZero(Song* song, int periods)
{
	song->playSong();
	song->getTimeline().setTicks(0);
	for (int i = 0; i < periods; ++i)
	{
		song->processNextBuffer();
	}
}

bool drainAutomationWrites(Song* song)
{
	auto* timer = song->findChild<QTimer*>(QStringLiteral("automationWriteDrainTimer"));
	return timer != nullptr && QMetaObject::invokeMethod(timer, "timeout", Qt::DirectConnection);
}

//! Attaches a dummy controller to @p model and puts the model on the
//! controller, returning the controller. `setUseControllerValue(false)` is a
//! no-op without a connection, so the controller-detach bug (cluster 5387) is
//! only observable with one attached.
Controller* attachDummyController(FloatModel& model)
{
	auto* controller = new Controller(Controller::ControllerType::Dummy, nullptr,
		QStringLiteral("automation controller-value test"));
	model.setControllerConnection(new ControllerConnection(controller));
	model.setUseControllerValue(true);
	return controller;
}

void detachDummyController(FloatModel& model, Controller* controller)
{
	model.setControllerConnection(nullptr);
	delete controller;
}

struct ControllerProbe
{
	bool usesController;
	float manualValue;
};

//! Captures controller-use state, then detaches the controller so the model's
//! own value can be read through `value<float>()` (with a connection and
//! controller use on, `value()` reads the controller instead).
ControllerProbe probeAndDetachController(FloatModel& model, Controller* controller)
{
	const bool usesController = model.useControllerValue();
	detachDummyController(model, controller);
	return {usesController, model.value()};
}

//! A scenario in the mode decision table: a touch made in run @p touchRun
//! @p elapsed ns before the decision, optionally released, and the run the
//! decision is asked about. A negative @p elapsed means "never touched".
struct Scenario
{
	const char* name;
	quint64 touchRun;
	qint64 elapsed;
	bool released;
	quint64 decisionRun;
};

} // namespace

class AutomationModesTest : public QObject
{
	Q_OBJECT

private slots:

	void initTestCase()
	{
		Engine::init(true);
		// Engine::init() starts the render-only dummy device thread, and that thread
		// renders Song::processNextBuffer() continuously (AudioDummy::run ->
		// AudioEngine::renderNextPeriod -> renderStageNoteSetup). This harness drives
		// the same function itself, so without this line two threads walk the song's
		// automation at once: the device thread's Touch write lands in
		// AutomationClip::recordValue() - which inserts into the clip's time map -
		// while timeMapBits() iterates that map through the UNLOCKED getTimeMap().
		// That is a QMap traversed while another thread restructures it: SIGSEGV with
		// no usable stack, which is exactly what CI reported on every runner
		// ("Received signal 11" with an empty trace) and never on a many-core dev box.
		// The render thread is not needed here - this file's header says the harness
		// calls processNextBuffer "exactly as AudioEngine::renderStageNoteSetup()
		// calls it on the render thread", i.e. it IS the render thread - and every
		// sibling harness that drives the engine synchronously (RoutingGraphLiveTest,
		// SessionSchedulerRenderTest, the plugin-port harnesses) stops it the same way.
		Engine::audioEngine()->audioDev()->stopProcessing();
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	//! Each test builds its own rig; the transport is stopped between tests so
	//! one test's play position cannot leak into the next.
	void init()
	{
		Engine::getSong()->stop();
		// The gesture timeout is generous here so a slow test machine cannot
		// expire a touch mid-test; the timeout itself is exercised with
		// explicit timestamps in testTouchTimeoutEndsTheGesture().
		AutomatableModel::setAutomationTouchTimeoutNs(30LL * 1000 * 1000 * 1000);
	}

	//! Read is the status quo: every existing project's controls are in Read
	//! and nothing in the product switches them, so the default is the mode the
	//! alpha already behaves as.
	void testReadIsTheDefault()
	{
		FloatModel volume(1.0f, 0.0f, 2.0f, 0.001f);
		QCOMPARE(static_cast<int>(volume.automationMode()),
			static_cast<int>(AutomationMode::Read));
		QCOMPARE(volume.trimOffset(), 0.0f);
	}

	//! THE no-destruction property. Ride the control while the transport plays
	//! over a written curve, in Read: the recorded automation must be
	//! bit-identical afterwards. The inversion at the end runs the identical
	//! harness in Touch and requires the clip to change - without it, the first
	//! assertion could be passing because the harness never writes anything at
	//! all.
	void testReadNeverWrites()
	{
		auto* song = Engine::getSong();
		Rig rig(song);
		rig.writeCurve();

		const auto before = timeMapBits(rig.clip);
		QVERIFY(rig.clip.hasAutomation());
		QVERIFY(rig.volume.isAutomated());
		QCOMPARE(static_cast<int>(rig.volume.automationMode()),
			static_cast<int>(AutomationMode::Read));

		// Ride the fader across the whole clip. Each setValue() is a manual
		// move, exactly what a fader drag does.
		song->playSong();
		song->getTimeline().setTicks(0);
		for (int i = 0; i < 12; ++i)
		{
			rig.volume.setValue(0.1f + 0.05f * i);
			song->processNextBuffer();
		}
		QVERIFY2(song->getPlayPos().getTicks() > 0, "the harness never moved the play position");

		// No node was added, removed, moved or retangented: bit-identical.
		QCOMPARE(timeMapBits(rig.clip), before);

		// --- inversion: the same harness in Touch must change the clip -------
		rig.volume.setAutomationMode(AutomationMode::Touch);
		const auto beforeTouch = timeMapBits(rig.clip);
		song->playSong();
		song->getTimeline().setTicks(0);
		// One period first, so the transport's run is published, then touch.
		song->processNextBuffer();
		rig.volume.noteAutomationTouchStart();
		for (int i = 0; i < 12; ++i)
		{
			rig.volume.setValue(0.9f - 0.05f * i);
			song->processNextBuffer();
		}
		rig.volume.noteAutomationTouchEnd();
		QVERIFY(drainAutomationWrites(song));
		QVERIFY2(timeMapBits(rig.clip) != beforeTouch,
			"Touch wrote nothing - the Read-mode assertion above proves nothing");
	}

	//! In Touch (the mode meant for "ride it, then let go"), a manual move is
	//! written while the control is held and the control reads the automation
	//! again once it is released.
	void testTouchWritesWhileHeldAndReturnsToReading()
	{
		auto* song = Engine::getSong();
		Rig rig(song);
		rig.writeCurve();
		rig.volume.setAutomationMode(AutomationMode::Touch);

		song->playSong();
		song->getTimeline().setTicks(0);
		song->processNextBuffer(); // publish the transport run

		// Not touched: no write authority.
		QVERIFY(!rig.volume.automationWantsWrite(
			AutomatableModel::automationTransportRun(), AutomatableModel::automationClockNs()));

		rig.volume.noteAutomationTouchStart();
		QVERIFY(rig.volume.automationWantsWrite(
			AutomatableModel::automationTransportRun(), AutomatableModel::automationClockNs()));

		const auto before = timeMapBits(rig.clip);
		for (int i = 0; i < 8; ++i)
		{
			rig.volume.setValue(0.9f - 0.02f * i);
			song->processNextBuffer();
		}
		QVERIFY(drainAutomationWrites(song));
		QVERIFY2(timeMapBits(rig.clip) != before, "a held Touch pass wrote nothing");

		// Release: Touch returns to reading - unlike Latch (see below).
		rig.volume.noteAutomationTouchEnd();
		QVERIFY(!rig.volume.automationWantsWrite(
			AutomatableModel::automationTransportRun(), AutomatableModel::automationClockNs()));
	}

	//! A control that dies while the song still holds it for automation must not
	//! be dereferenced afterwards. The song caches the models it automated on the
	//! last frame as raw pointers (`Song::m_oldAutomatedValues`) and walks that
	//! map in two places - the next `Song::processAutomations()` and
	//! `Song::stop()`, which every `init()` in this file performs. A model
	//! destroyed in between (an instrument or an automation track deleted
	//! mid-playback, and this file's own `Rig`, which dies when its test returns)
	//! used to be `am->setUseControllerValue(true)` on freed memory - signal 11
	//! inside Qt's signal activation, in `Song::stop()` at Song.cpp:778, reached
	//! from `AutomationModesTest::init()`, which is what CI reported for this
	//! file on all seven platforms.
	//!
	//! The control below is destroyed by hand and its storage poisoned, so a
	//! stale reference to it is a deterministic fault rather than an accident of
	//! what the freed memory happens to hold. That is the whole difference
	//! between this test and the crash it pins: the same programme passed on a
	//! many-core dev box and failed on every runner, and reproduced here only
	//! under `MALLOC_PERTURB_=17`.
	void testDestroyedControlIsNotDereferenced()
	{
		auto* song = Engine::getSong();
		AutomationTrack track(song);
		AutomationClip clip(&track);
		clip.setProgressionType(AutomationClip::ProgressionType::Linear);
		clip.putValue(0, 0.5f, false);
		clip.putValue(96, 0.25f, false);
		clip.putValue(192, 1.0f, false);
		clip.changeLength(192);

		// The control lives in a buffer rather than as a named local so that this
		// test can end its life and poison what it leaves behind, on purpose.
		alignas(FloatModel) unsigned char storage[sizeof(FloatModel)];
		auto* volume = new (storage) FloatModel(1.0f, 0.0f, 2.0f, 0.001f);
		clip.addObject(volume);
		volume->setAutomationMode(AutomationMode::Touch);

		playFromZero(song, 8);
		QVERIFY(clip.hasAutomation());
		QVERIFY(volume->isAutomated());

		// The transport is still running when the control goes away: the song has
		// to have dropped it from its cache by the time either walk below (the
		// render path's, which reaches the cache on the first frame of a tick,
		// and the stop's) runs.
		volume->~FloatModel();
		std::memset(storage, 0xFF, sizeof(storage));

		// Several periods, so the render path's walk is certainly reached...
		for (int i = 0; i < 8; ++i)
		{
			song->processNextBuffer();
		}
		// ...and the stop that every init() in this file performs.
		song->stop();
	}

	//! The last-frame automation cache is read on the render thread. Its removal
	//! path must take the same AudioEngine guard before erasing from the vector.
	//! This structural assertion makes that synchronization contract deterministic
	//! to test, without introducing a timing race into the regression.
	void automatedCacheRemovalUsesTheRenderGuard()
	{
		QFile source(QString::fromUtf8(AUTOMATION_CACHE_SOURCE_FILE));
		QVERIFY2(source.open(QIODevice::ReadOnly), qPrintable(source.errorString()));
		const QString text = QString::fromUtf8(source.readAll());
		const int begin = text.indexOf(QStringLiteral("void Song::forgetAutomatedModel"));
		QVERIFY(begin >= 0);
		const int end = text.indexOf(QStringLiteral("void Song::masterVolumeChanged"), begin);
		QVERIFY(end > begin);
		const QString body = text.mid(begin, end - begin);
		const int guard = body.indexOf(QStringLiteral("requestChangesGuard"));
		const int cache = body.indexOf(QStringLiteral("m_oldAutomatedValues"));
		QVERIFY2(guard >= 0 && cache > guard,
			"cache removal must acquire the render guard before accessing m_oldAutomatedValues");
	}

	//! Write modes must hand points to the control thread. The render pass itself
	//! leaves the clip untouched; draining the queued points applies them later.
	void testAutomationWritesAreQueuedOffTheRenderPath()
	{
		auto* song = Engine::getSong();
		Rig rig(song);
		rig.writeCurve();
		QCOMPARE(Engine::projectJournal()->journallingObject(
			static_cast<JournallingObject*>(&rig.clip)->id()),
			static_cast<JournallingObject*>(&rig.clip));
		rig.volume.setAutomationMode(AutomationMode::Write);
		const auto before = timeMapBits(rig.clip);

		song->playSong();
		song->getTimeline().setTicks(0);
		song->processNextBuffer();
		for (int i = 0; i < 8; ++i)
		{
			rig.volume.setValue(0.2f + 0.05f * i);
			song->processNextBuffer();
		}
		QCOMPARE(timeMapBits(rig.clip), before);
		QVERIFY(drainAutomationWrites(song));
		QVERIFY2(timeMapBits(rig.clip) != before, "the control-thread drain applied no queued writes");
	}

	//! The touch timeout bounds the write window, so a lost mouse-up cannot
	//! leave a control writing into its automation forever.
	void testTouchTimeoutEndsTheGesture()
	{
		FloatModel volume(1.0f, 0.0f, 2.0f, 0.001f);
		volume.setAutomationMode(AutomationMode::Touch);

		const qint64 timeout = AutomatableModel::automationTouchTimeoutNs();
		QVERIFY(timeout > 0);

		const qint64 t0 = 1000000;
		const quint64 run = 7;
		volume.noteAutomationTouchStart(t0, run);

		QVERIFY(volume.automationWantsWrite(run, t0));
		QVERIFY(volume.automationWantsWrite(run, t0 + timeout - 1));
		QVERIFY2(!volume.automationWantsWrite(run, t0 + timeout + 1),
			"a touch older than the timeout still writes");

		// A new move refreshes the window.
		volume.noteAutomationTouchStart(t0 + timeout + 1, run);
		QVERIFY(volume.automationWantsWrite(run, t0 + 2 * timeout));

		// An explicit release ends it immediately, whatever the timeout says.
		volume.noteAutomationTouchEnd();
		QVERIFY(!volume.automationWantsWrite(run, t0 + timeout + 1));
	}

	//! Latch keeps writing after the control is released and stops only when the
	//! transport run ends - the difference a mixing engineer relies on.
	void testLatchHoldsUntilTheTransportRunEnds()
	{
		FloatModel volume(1.0f, 0.0f, 2.0f, 0.001f);
		volume.setAutomationMode(AutomationMode::Latch);

		const qint64 t0 = 1000000;
		const qint64 timeout = AutomatableModel::automationTouchTimeoutNs();
		const quint64 run = 7;

		volume.noteAutomationTouchStart(t0, run);
		volume.noteAutomationTouchEnd();

		// Released, and long past the timeout: still writing, because a latch
		// holds until the transport stops.
		QVERIFY2(volume.automationWantsWrite(run, t0 + 100 * timeout),
			"Latch stopped writing when the control was released");

		// A later transport run is not latched: the engagement belonged to
		// run 7, which is what makes a latch self-clearing across a stop.
		QVERIFY2(!volume.automationWantsWrite(run + 1, t0),
			"a Latch from a previous run leaked into the next one");

		// A stopped transport never writes (run token 0).
		QVERIFY(!volume.automationWantsWrite(0, t0));

		// --- integration: the run token follows the real transport -----------
		auto* song = Engine::getSong();
		Rig rig(song);
		rig.writeCurve();
		rig.volume.setAutomationMode(AutomationMode::Latch);

		song->playSong();
		song->getTimeline().setTicks(0);
		song->processNextBuffer();
		QVERIFY(AutomatableModel::automationTransportRun() != 0);

		rig.volume.noteAutomationTouchStart();
		rig.volume.noteAutomationTouchEnd();
		const auto before = timeMapBits(rig.clip);
		for (int i = 0; i < 8; ++i)
		{
			rig.volume.setValue(0.8f - 0.02f * i);
			song->processNextBuffer();
		}
		QVERIFY(drainAutomationWrites(song));
		QVERIFY2(timeMapBits(rig.clip) != before, "a Latch pass wrote nothing");

		// The transport stops: the token drops to zero and the latch is over.
		song->stop();
		song->processNextBuffer();
		QCOMPARE(AutomatableModel::automationTransportRun(), static_cast<quint64>(0));
		QVERIFY(!rig.volume.automationWantsWrite(
			AutomatableModel::automationTransportRun(), AutomatableModel::automationClockNs()));
	}

	//! A mode change ends a Latch engagement: switching away and back inside the
	//! same transport run must not resume the old engagement without a new touch.
	void testLeavingLatchClearsTheEngagement()
	{
		FloatModel volume(1.0f, 0.0f, 2.0f, 0.001f);
		volume.setAutomationMode(AutomationMode::Latch);

		const qint64 t0 = 1000000;
		const quint64 run = 7;
		volume.noteAutomationTouchStart(t0, run);
		volume.noteAutomationTouchEnd();
		QVERIFY(volume.automationWantsWrite(run, t0));

		// Away to Read, then back to Latch - the SAME run, so the run token never
		// changed. The engagement must not have survived the detour.
		volume.setAutomationMode(AutomationMode::Read);
		volume.setAutomationMode(AutomationMode::Latch);
		QVERIFY2(!volume.automationWantsWrite(run, t0),
			"a Latch engagement from before the mode change is still active");

		// A fresh touch re-arms it, so the mode is not simply dead.
		volume.noteAutomationTouchStart(t0, run);
		volume.noteAutomationTouchEnd();
		QVERIFY(volume.automationWantsWrite(run, t0));
	}

	//! Entering Latch must require a fresh touch too: a touch made in Read or
	//! Touch arms the generic touch state, but converting it into a Latch
	//! engagement by switching mode in the same run would write automation
	//! with no touch made in Latch at all.
	void testEnteringLatchRequiresAFreshTouch()
	{
		const qint64 t0 = 1000000;
		const quint64 run = 7;
		for (const auto initialMode : {AutomationMode::Read, AutomationMode::Touch})
		{
			FloatModel volume(1.0f, 0.0f, 2.0f, 0.001f);
			volume.setAutomationMode(initialMode);
			volume.noteAutomationTouchStart(t0, run);
			volume.noteAutomationTouchEnd();
			volume.setAutomationMode(AutomationMode::Latch);
			QVERIFY2(!volume.automationWantsWrite(run, t0),
				"entering Latch resumed a touch made in another mode");
			volume.noteAutomationTouchStart(t0, run);
			volume.noteAutomationTouchEnd();
			QVERIFY(volume.automationWantsWrite(run, t0));
		}
	}

	//! Write overwrites the pass without needing a touch at all.
	void testWriteWritesWithoutATouch()
	{
		FloatModel volume(1.0f, 0.0f, 2.0f, 0.001f);
		volume.setAutomationMode(AutomationMode::Write);
		QVERIFY2(volume.automationWantsWrite(7, 0), "Write still waits for a touch");
		QVERIFY(!volume.automationWantsWrite(0, 0));

		auto* song = Engine::getSong();
		Rig rig(song);
		rig.writeCurve();
		rig.volume.setAutomationMode(AutomationMode::Write);
		const auto before = timeMapBits(rig.clip);

		song->playSong();
		song->getTimeline().setTicks(0);
		song->processNextBuffer();
		for (int i = 0; i < 8; ++i)
		{
			rig.volume.setValue(0.2f + 0.05f * i);
			song->processNextBuffer();
		}
		QVERIFY(drainAutomationWrites(song));
		QVERIFY2(timeMapBits(rig.clip) != before,
			"a Write pass with the transport running wrote nothing");
	}

	//! Off is a mode of its own and NOT a second spelling of Read. In Read the
	//! control FOLLOWS its written automation; in Off it ignores it and the
	//! manual value stands. The same harness shows both, and every leg must
	//! leave the clip bit-identical - neither mode writes one.
	//!
	//! The Read leg is this test's sensitivity control: without it, "Off did not
	//! follow the curve" could pass by the apply pass never running at all (a
	//! harness that silently stopped driving the song), which is exactly the
	//! failure a comparison-shaped assertion has to rule out. The Read leg
	//! proves the same harness DOES move the control from the curve.
	void testOffIgnoresTheAutomationAndWritesNothing()
	{
		auto* song = Engine::getSong();
		Rig rig(song);
		// A single discrete node at 0 with the clip length set: the value the
		// curve applies is a constant 0.5 wherever the playhead is, so the
		// expectation is exact rather than a rounded interpolation.
		rig.clip.setProgressionType(AutomationClip::ProgressionType::Discrete);
		rig.clip.putValue(0, 0.5f, false);
		rig.clip.changeLength(192);
		rig.clip.addObject(&rig.volume);
		const auto before = timeMapBits(rig.clip);

		// --- Read: the curve drives the control -----------------------------
		rig.volume.setAutomationMode(AutomationMode::Read);
		rig.volume.setValue(0.25f); // a manual move the curve has to override
		playFromZero(song, 4);
		QCOMPARE(rig.volume.value(), 0.5f);
		QCOMPARE(timeMapBits(rig.clip), before);

		// --- Off: the identical harness, and the manual value STANDS --------
		song->stop();
		rig.volume.setAutomationMode(AutomationMode::Off);
		rig.volume.setValue(0.25f);
		playFromZero(song, 4);
		QVERIFY2(rig.volume.value() == 0.25f,
			qPrintable(QStringLiteral("Off followed the curve: the control is %1, the manual "
				"value is 0.25").arg(rig.volume.value())));
		QCOMPARE(timeMapBits(rig.clip), before);

		// --- Back to Read: nothing latched, the curve takes over again ------
		song->stop();
		rig.volume.setAutomationMode(AutomationMode::Read);
		playFromZero(song, 4);
		QCOMPARE(rig.volume.value(), 0.5f);
		QCOMPARE(timeMapBits(rig.clip), before);

		// --- And Off neither writes one: the write half of the mode ---------
		song->stop();
		rig.volume.setAutomationMode(AutomationMode::Off);
		QVERIFY2(!rig.volume.automationWantsWrite(
				AutomatableModel::automationTransportRun(), AutomatableModel::automationClockNs()),
			"Off declared a write");
	}

	//! Cluster 5387: an Off control with a connected controller must keep
	//! following that controller while its clip plays. Automation that will
	//! not be applied (Off mode) must not change controller-use state: the
	//! Read leg is the sensitivity control (it does detach and apply), and
	//! the recording leg guards the other branch that legitimately sets
	//! controller use. Results are captured before cleanup, because
	//! `Song::stop()` itself hands models back to their controllers.
	void testOffModeKeepsControllerValue()
	{
		auto* song = Engine::getSong();
		Rig rig(song);
		rig.writeConstantCurve();
		Controller* controller = attachDummyController(rig.volume);

		// --- Read: automation owns the control (detaches, applies) ----------
		rig.volume.setAutomationMode(AutomationMode::Read);
		rig.volume.setValue(0.25f);
		playFromZero(song, 4);
		const ControllerProbe read = probeAndDetachController(rig.volume, controller);
		controller = attachDummyController(rig.volume);

		// --- Off: the controller must stay attached --------------------------
		song->stop();
		rig.volume.setAutomationMode(AutomationMode::Off);
		rig.volume.setValue(0.25f);
		playFromZero(song, 4);
		const ControllerProbe off = probeAndDetachController(rig.volume, controller);
		controller = attachDummyController(rig.volume);

		// --- Off but recording this clip: still on the controller ------------
		song->stop();
		rig.clip.setRecording(true);
		rig.volume.setValue(0.3f);
		playFromZero(song, 4);
		const ControllerProbe recording = probeAndDetachController(rig.volume, controller);

		song->stop();

		QVERIFY2(!read.usesController, "Read leg never detached the controller - the Off leg proves nothing");
		QCOMPARE(read.manualValue, 0.5f);
		QVERIFY2(off.usesController,
			"Off mode detached a controller-linked control although no automation was applied");
		QCOMPARE(off.manualValue, 0.25f);
		QVERIFY2(recording.usesController, "a recording clip detached the controller it records from");
		QCOMPARE(recording.manualValue, 0.3f);
	}

	//! Cluster 5387, global half: with the song-wide automation reads off, a
	//! Read control is not reading its clip either, so it must keep following
	//! its controller. The reads-on leg is the sensitivity control.
	void testGlobalReadOffKeepsControllerValue()
	{
		auto* song = Engine::getSong();
		Rig rig(song);
		rig.writeConstantCurve();
		Controller* controller = attachDummyController(rig.volume);

		// --- Reads on: automation owns the control (detaches, applies) -------
		rig.volume.setAutomationMode(AutomationMode::Read);
		rig.volume.setValue(0.25f);
		playFromZero(song, 4);
		const ControllerProbe readsOn = probeAndDetachController(rig.volume, controller);
		controller = attachDummyController(rig.volume);

		// --- Reads off: the controller must stay attached ---------------------
		song->stop();
		rig.volume.setValue(0.25f);
		AutomationSwitches::instance().set(false, true, false);
		playFromZero(song, 4);
		AutomationSwitches::instance().set(true, true, false);
		const ControllerProbe readsOff = probeAndDetachController(rig.volume, controller);

		song->stop();

		QVERIFY2(!readsOn.usesController, "reads-on leg never detached the controller - the reads-off leg proves nothing");
		QCOMPARE(readsOn.manualValue, 0.5f);
		QVERIFY2(readsOff.usesController,
			"global reads-off detached a controller-linked control although no automation was applied");
		QCOMPARE(readsOff.manualValue, 0.25f);
	}

	//! Cluster 5387, transition half: switching a control that automation
	//! currently owns (Read, detached) to Off hands it back to its controller
	//! immediately, not only when the clip ends. The frozen published value
	//! is the automation value from the last Read tick.
	void testSwitchingToOffHandsControlBackToController()
	{
		auto* song = Engine::getSong();
		Rig rig(song);
		rig.writeConstantCurve();
		Controller* controller = attachDummyController(rig.volume);

		rig.volume.setAutomationMode(AutomationMode::Read);
		rig.volume.setValue(0.25f);
		playFromZero(song, 2); // leaves the transport playing, automation owning
		const bool wasDetached = !rig.volume.useControllerValue();

		rig.volume.setAutomationMode(AutomationMode::Off);
		for (int i = 0; i < 3; ++i) { song->processNextBuffer(); }
		const ControllerProbe off = probeAndDetachController(rig.volume, controller);

		song->stop();

		QVERIFY2(wasDetached, "the Read leg never detached the controller - the Off leg proves nothing");
		QVERIFY2(off.usesController,
			"switching to Off left a controller-linked control detached from its controller");
		QCOMPARE(off.manualValue, 0.5f);
	}

	//! The decision table, and the proof that no two modes are the same mode:
	//! each mode's decisions over the scenario set are a distinct vector, so a
	//! mode implemented as another would fail here (Touch-as-Latch, Read-as-
	//! Write, and so on).
	//!
	//! Off is deliberately NOT a row: it makes the same write decision as Read
	//! over every scenario (neither writes), so it would collide with Read in the
	//! distinctness check below - which is correct, because the two differ on the
	//! READ path and not here. testOffIgnoresTheAutomationAndWritesNothing pins
	//! that difference where it actually exists.
	void testEachModeDiffersFromTheOthers()
	{
		const qint64 t0 = 1000000;
		const qint64 timeout = AutomatableModel::automationTouchTimeoutNs();
		const quint64 run = 7;
		const qint64 timedOut = timeout + 1;

		const std::vector<Scenario> scenarios{
			{"stopped, untouched",       0,     -1,       false, 0},
			{"playing, untouched",       run,   -1,       false, run},
			{"playing, held",            run,   0,        false, run},
			{"playing, held then released", run, timedOut, true,  run},
			{"playing, touch timed out", run,   timedOut, false, run},
			{"next run, held then released", run, timedOut, true, run + 1},
		};

		// Read never writes; the status quo is untouched by this work.
		const std::vector<bool> expectedRead{false, false, false, false, false, false};
		// Touch writes only while the gesture is live.
		const std::vector<bool> expectedTouch{false, false, true, false, false, false};
		// Latch writes from the touch until the run it was made in ends.
		const std::vector<bool> expectedLatch{false, false, true, true, true, false};
		// Write writes whenever the transport runs, touch or not.
		const std::vector<bool> expectedWrite{false, true, true, true, true, true};

		const std::vector<std::pair<AutomationMode, std::vector<bool>>> table{
			{AutomationMode::Read, expectedRead},
			{AutomationMode::Touch, expectedTouch},
			{AutomationMode::Latch, expectedLatch},
			{AutomationMode::Write, expectedWrite},
		};

		std::vector<std::vector<bool>> observed;
		for (const auto& entry : table)
		{
			const AutomationMode mode = entry.first;
			const auto& expected = entry.second;

			FloatModel volume(1.0f, 0.0f, 2.0f, 0.001f);
			volume.setAutomationMode(mode);

			std::vector<bool> decisions;
			for (const auto& s : scenarios)
			{
				if (s.elapsed >= 0)
				{
					volume.noteAutomationTouchStart(t0, s.touchRun);
					if (s.released) { volume.noteAutomationTouchEnd(); }
				}
				const qint64 now = t0 + std::max<qint64>(0, s.elapsed);
				decisions.push_back(volume.automationWantsWrite(s.decisionRun, now));
			}

			for (std::size_t i = 0; i < scenarios.size(); ++i)
			{
				const QByteArray msg = QStringLiteral("mode %1, scenario '%2': expected %3, got %4")
					.arg(static_cast<int>(mode))
					.arg(QString::fromLatin1(scenarios[i].name))
					.arg(expected[i] ? QStringLiteral("write") : QStringLiteral("read"))
					.arg(decisions[i] ? QStringLiteral("write") : QStringLiteral("read"))
					.toUtf8();
				QVERIFY2(decisions[i] == expected[i], msg.constData());
			}
			observed.push_back(decisions);
		}

		for (std::size_t a = 0; a < observed.size(); ++a)
		{
			for (std::size_t b = a + 1; b < observed.size(); ++b)
			{
				QVERIFY2(observed[a] != observed[b],
					"two automation modes behave identically over every scenario");
			}
		}
	}

	//! A mode change - in any direction, in any order, while the transport runs
	//! or not - must never silently drop recorded data. Changing the mode of a
	//! control is not an edit to its automation. (A *writing pass* in Touch,
	//! Latch or Write is an edit - that is what those modes are for - and the
	//! pass is asserted separately below and in
	//! testSwitchingOutOfAWriteModeKeepsTheRecordedData.)
	void testAModeChangeNeverDropsRecordedData()
	{
		auto* song = Engine::getSong();
		Rig rig(song);
		rig.writeCurve();
		const auto before = timeMapBits(rig.clip);

		const AutomationMode modes[] = {
			AutomationMode::Read, AutomationMode::Touch,
			AutomationMode::Latch, AutomationMode::Write,
		};

		// 1. Stopped: cycling every mode, twice, cannot touch the clip.
		for (int round = 0; round < 2; ++round)
		{
			for (const auto mode : modes)
			{
				rig.volume.setAutomationMode(mode);
				QCOMPARE(static_cast<int>(rig.volume.automationMode()), static_cast<int>(mode));
				QCOMPARE(timeMapBits(rig.clip), before);
			}
		}

		// 2. Playing, through the modes that have no gesture to write with
		//    (Touch and Latch un-gestured, Read always): still bit-identical.
		//    This is the leg that fails if a mode change drops data.
		song->playSong();
		song->getTimeline().setTicks(0);
		for (int i = 0; i < 4; ++i)
		{
			rig.volume.noteAutomationTouchEnd();
			for (const auto mode : modes)
			{
				if (mode == AutomationMode::Write) { continue; }
				rig.volume.setAutomationMode(mode);
				song->processNextBuffer();
			}
		}
		rig.volume.setAutomationMode(AutomationMode::Read);
		for (int i = 0; i < 4; ++i) { song->processNextBuffer(); }
		QCOMPARE(timeMapBits(rig.clip), before);

		// 3. A Write pass overwrites only where the playhead reaches: the far
		//    end of the clip is untouched, so a pass that is stopped early
		//    cannot silently erase the automation it never passed over.
		const QString tailBefore = nodeBitsAt(rig.clip, 192);
		rig.volume.setAutomationMode(AutomationMode::Write);
		rig.volume.setValue(0.7f);
		song->getTimeline().setTicks(0);
		for (int i = 0; i < 3; ++i) { song->processNextBuffer(); }
		QVERIFY(drainAutomationWrites(song));
		QVERIFY2(rig.clip.getTimeMap().contains(192),
			"the Write pass erased a node it never reached");
		QCOMPARE(nodeBitsAt(rig.clip, 192), tailBefore);
		QVERIFY2(timeMapBits(rig.clip) != before, "the Write pass wrote nothing at all");
	}

	//! Switching *out* of a writing mode keeps what that pass recorded: leaving
	//! Touch for Read is not an undo, and it is not a delete either.
	void testSwitchingOutOfAWriteModeKeepsTheRecordedData()
	{
		auto* song = Engine::getSong();
		Rig rig(song);
		rig.writeCurve();
		rig.volume.setAutomationMode(AutomationMode::Touch);

		song->playSong();
		song->getTimeline().setTicks(0);
		song->processNextBuffer();
		rig.volume.noteAutomationTouchStart();
		for (int i = 0; i < 6; ++i)
		{
			rig.volume.setValue(0.9f - 0.03f * i);
			song->processNextBuffer();
		}
		rig.volume.noteAutomationTouchEnd();
		QVERIFY(drainAutomationWrites(song));
		const auto afterTouch = timeMapBits(rig.clip);

		rig.volume.setAutomationMode(AutomationMode::Read);
		song->getTimeline().setTicks(0);
		for (int i = 0; i < 6; ++i) { song->processNextBuffer(); }

		QCOMPARE(timeMapBits(rig.clip), afterTouch);
	}

	//! A saturated pending store must not lose the newest write (cluster 5388).
	//!
	//! The render thread may not edit a clip's node map - that edit allocates -
	//! so it queues the write in the clip and the control thread applies it. The
	//! queue can fill up: the control thread was late, or a great many writes
	//! arrived. A full store must NOT drop the write that arrives: it takes the
	//! place of the clip's newest pending write, so the value the control is at
	//! when the store fills is the one that survives, and the write it replaced
	//! is counted rather than dropped silently.
	//!
	//! The writes go in through the product's own path - AutomationClip::
	//! recordValue() inside a realtime scope queues instead of editing - and
	//! come out through the control thread's drain, so the test exercises the
	//! real queue and not a stand-in for it. The count is larger than any fixed
	//! queue the product has ever had, so the store is saturated in every
	//! build: the assertion is about the newest write, not about a capacity.
	void testSaturatedPendingWritesKeepTheNewestValue()
	{
		auto* song = Engine::getSong();
		Rig rig(song);
		const auto pendingBefore = AutomationClip::pendingWriteTotal();

		const int writes = 300000;
		float newest = 0.f;
		{
			RealtimeScope scope;
			for (int i = 0; i < writes; ++i)
			{
				newest = static_cast<float>(i) / static_cast<float>(writes);
				rig.clip.recordValue(TimePos(0), newest);
			}
		}

		QVERIFY(drainAutomationWrites(song));
		QCOMPARE(AutomationClip::pendingWriteTotal(), pendingBefore);

		// The newest write is on the clip. Every write went to the same tick,
		// so the clip holds one node - and its value is the newest write's.
		QCOMPARE(static_cast<int>(rig.clip.getTimeMap().size()), 1);
		QVERIFY(rig.clip.getTimeMap().contains(0));
		QCOMPARE(rig.clip.getTimeMap()[0].getInValue(), newest);
	}

	//! The trim offset is an offset on top of the written automation, applied
	//! where the automation is read out - and it never writes anything.
	void testTrimOffsetIsNonDestructive()
	{
		auto* song = Engine::getSong();
		Rig rig(song);
		rig.writeCurve();
		const auto before = timeMapBits(rig.clip);

		QCOMPARE(rig.volume.trimOffset(), 0.0f);
		QCOMPARE(rig.volume.effectiveAutomationValue(0.25f), 0.25f);

		rig.volume.setTrimOffset(0.1f);
		QCOMPARE(rig.volume.trimOffset(), 0.1f);
		QCOMPARE(rig.volume.effectiveAutomationValue(0.25f), 0.35f);
		QCOMPARE(rig.volume.effectiveAutomationValue(1.0f), 1.1f);
		// Setting, changing and clearing the trim never touches the clip.
		QCOMPARE(timeMapBits(rig.clip), before);
		rig.volume.setTrimOffset(-0.25f);
		QCOMPARE(rig.volume.effectiveAutomationValue(0.5f), 0.25f);
		QCOMPARE(timeMapBits(rig.clip), before);
		rig.volume.setTrimOffset(0.0f);
		QCOMPARE(timeMapBits(rig.clip), before);
	}

	//! A zero trim is a bit-exact no-op, which is what keeps the Read render
	//! byte-identical: zero (both signs), subnormal values and the range ends
	//! must come through untouched.
	void testZeroTrimIsABitExactNoOp()
	{
		FloatModel volume(1.0f, -2.0f, 2.0f, 0.0f);
		const float values[] = {
			0.0f, -0.0f, 1.0f, -1.0f, 2.0f, -2.0f,
			std::numeric_limits<float>::min(),        // smallest normal
			std::numeric_limits<float>::denorm_min(), // smallest subnormal
		};
		for (const float v : values)
		{
			QCOMPARE(std::bit_cast<std::uint32_t>(volume.effectiveAutomationValue(v)),
				std::bit_cast<std::uint32_t>(v));
		}
	}

	//! The trim reaches the value the engine actually reads, through the real
	//! path: the automation is read out of the clip, the trim is added, and the
	//! control is set to the result.
	void testTrimReachesTheValueTheEngineReads()
	{
		auto* song = Engine::getSong();
		Rig rig(song);
		// A single discrete node at 0 with the clip length set: the value is a
		// constant 0.5 everywhere the clip applies, so the expectation is exact.
		rig.clip.setProgressionType(AutomationClip::ProgressionType::Discrete);
		rig.clip.putValue(0, 0.5f, false);
		rig.clip.changeLength(192);
		rig.clip.addObject(&rig.volume);
		const auto before = timeMapBits(rig.clip);

		rig.volume.setTrimOffset(0.1f);
		playFromZero(song, 3);

		QCOMPARE(rig.volume.value(), 0.6f);
		// ... and the trim did not get written into the automation.
		QCOMPARE(timeMapBits(rig.clip), before);
		QCOMPARE(static_cast<int>(rig.clip.getTimeMap().size()), 1);

		// Clearing the trim returns the control to the written value.
		rig.volume.setTrimOffset(0.0f);
		playFromZero(song, 3);
		QCOMPARE(rig.volume.value(), 0.5f);
		QCOMPARE(timeMapBits(rig.clip), before);
	}

	//! A recording automation clip whose target was removed has nothing to record
	//! from. `AutomationClip::firstObject()` hands back a fallback model for such a
	//! clip, and the render pass must not queue a write taken from it: the drain
	//! would plant that fallback's value as nodes in a clip with no control.
	//! Attaching a target again resumes recording, so the same harness is its own
	//! inversion: it must queue writes once the target is back.
	void testRecordingClipWithoutTargetWritesNothing()
	{
		auto* song = Engine::getSong();
		Rig rig(song);
		rig.writeCurve();
		rig.clip.setRecording(true);
		rig.clip.removeObject(&rig.volume);
		QVERIFY(!rig.clip.hasObjects());

		const auto before = timeMapBits(rig.clip);
		const auto pendingBefore = rig.clip.pendingWriteCount();
		playFromZero(song, 8);
		QCOMPARE(rig.clip.pendingWriteCount(), pendingBefore);
		QVERIFY(drainAutomationWrites(song));
		QCOMPARE(timeMapBits(rig.clip), before);

		// --- inversion: the same harness with a target must queue writes -------
		rig.clip.addObject(&rig.volume);
		playFromZero(song, 8);
		QVERIFY2(rig.clip.pendingWriteCount() > pendingBefore,
			"a recording clip with a target queued no write - the no-target assertion proves nothing");
	}

	//! The same contract when the target is destroyed rather than removed: a
	//! deleted control leaves the clip through `objectDestroyed`, and the render
	//! pass must not write for it. Its inversion attaches a live control again.
	void testRecordingClipWhoseTargetIsDestroyedWritesNothing()
	{
		auto* song = Engine::getSong();
		AutomationTrack track(song);
		AutomationClip clip(&track);
		clip.setProgressionType(AutomationClip::ProgressionType::Linear);
		clip.putValue(0, 0.5f, false);
		clip.putValue(96, 0.25f, false);
		clip.putValue(192, 1.0f, false);
		clip.changeLength(192);
		clip.setRecording(true);

		auto* doomed = new FloatModel(1.0f, 0.0f, 2.0f, 0.001f);
		clip.addObject(doomed);
		delete doomed;
		QVERIFY(!clip.hasObjects());

		const auto before = timeMapBits(clip);
		const auto pendingBefore = clip.pendingWriteCount();
		playFromZero(song, 8);
		QCOMPARE(clip.pendingWriteCount(), pendingBefore);
		QVERIFY(drainAutomationWrites(song));
		QCOMPARE(timeMapBits(clip), before);

		// --- inversion: a live target attached afterwards is recorded from ------
		FloatModel replacement(1.0f, 0.0f, 2.0f, 0.001f);
		clip.addObject(&replacement);
		playFromZero(song, 8);
		QVERIFY2(clip.pendingWriteCount() > pendingBefore,
			"a recording clip with a live target queued no write - the no-target assertion proves nothing");
		QVERIFY(drainAutomationWrites(song));
		clip.removeObject(&replacement);
	}

	//! The realtime contract, stated as a test: the mode state the audio thread
	//! reads must be lock-free, so `automationWantsWrite()` can never block on a
	//! mutex. (The stored values are read with relaxed atomics on the render
	//! thread and written by the GUI thread; nothing on either side of the
	//! decision allocates.)
	void testModeStateIsLockFree()
	{
		QVERIFY(std::atomic<AutomationMode>::is_always_lock_free);
		QVERIFY(std::atomic<float>::is_always_lock_free);
		QVERIFY(std::atomic<qint64>::is_always_lock_free);
	}
};

QTEST_GUILESS_MAIN(AutomationModesTest)
#include "AutomationModesTest.moc"
