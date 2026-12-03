/*
 * DeltaTapTest.cpp - DeltaTap::setEnabled keeps the engine's model-change guard balanced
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

// setEnabled() grows its scratch block while it holds the engine off the model
// (requestChangeInModel). When that growth throws, the hold has to be released
// all the same, or every later model change - and the render period - waits forever.
//
// The failure is deterministic and allocates nothing: 1<<60 frames need 1<<61
// floats, which is more than std::vector<float>::max_size() (PTRDIFF_MAX / 4), so
// assign() throws std::length_error before it asks the allocator for anything.
// A leaked hold is detected by a helper thread that asks for the model: it can
// only finish if the hold was released. The wait on it is bounded so that a leak
// fails the test (and the test then releases the hold itself so the helper joins).

#include <QtTest/QtTest>

#include <chrono>
#include <future>
#include <stdexcept>
#include <thread>

#include "AudioEngine.h"
#include "DeltaTap.h"
#include "Engine.h"

using namespace lmms;

namespace
{

constexpr f_cnt_t kImpossibleFrames = f_cnt_t{1} << 60;

//! True when the setEnabled(true, frames) call threw std::length_error.
bool setEnabledThrows(DeltaTap& tap, f_cnt_t frames)
{
	try
	{
		tap.setEnabled(true, frames);
	}
	catch (const std::length_error&)
	{
		return true;
	}
	return false;
}

//! Runs a model change on another thread; true if it completed within the bound.
//! On a timeout the calling thread (which owns the leaked hold) releases it so the helper can join.
bool otherThreadCanChangeTheModel(AudioEngine& engine)
{
	std::promise<void> done;
	std::future<void> finished = done.get_future();
	std::thread helper([&engine, &done] {
		engine.requestChangeInModel();
		engine.doneChangeInModel();
		done.set_value();
	});
	const bool completed = finished.wait_for(std::chrono::seconds(1)) == std::future_status::ready;
	if (!completed) { engine.doneChangeInModel(); }
	helper.join();
	return completed;
}

} // namespace

class DeltaTapTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		// Same as the other Engine-driven tests: no background render thread competes for the lock.
		Engine::audioEngine()->audioDev()->stopProcessing();
	}

	void aFailedScratchGrowthReleasesTheModelChangeGuard()
	{
		DeltaTap tap;
		QVERIFY(setEnabledThrows(tap, kImpossibleFrames));
		QVERIFY2(otherThreadCanChangeTheModel(*Engine::audioEngine()),
			"setEnabled() threw and left the model-change guard held: another thread cannot change the model");
	}

	void theTapStaysOffAfterTheFailureAndEnablesNormallyLater()
	{
		DeltaTap tap;
		QVERIFY(setEnabledThrows(tap, kImpossibleFrames));
		QVERIFY(!tap.enabled());
		QVERIFY(otherThreadCanChangeTheModel(*Engine::audioEngine()));
		tap.setEnabled(true, 64);
		QVERIFY(tap.enabled());
		tap.setEnabled(false, 64);
		QVERIFY(!tap.enabled());
	}

	void cleanupTestCase() { Engine::destroy(); }
};

QTEST_GUILESS_MAIN(DeltaTapTest)
#include "DeltaTapTest.moc"
