/*
 * ControlRegistryCommandCountTest.cpp - the registry's command-count ratchet,
 *                                        measured in the configuration every
 *                                        lane builds.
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
 * License along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston,
 * MA 02110-1301 USA.
 */

#include <QtTest>

#include "lmmsconfig.h"
#include "ControlRegistry.h"
#include "ControlRegistryCommandCount.h"
#include "Engine.h"
using namespace lmms;

class ControlRegistryCommandCountTest : public QObject
{
	Q_OBJECT
private slots:

	void initTestCase()
	{
		Engine::init(true);
		// The registry only dispatches handlers once the application says the
		// model is fully up; the unit test sets that flag itself.
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

#if defined(LMMS_HAVE_STEM_SPLIT) && !defined(LMMS_HAVE_WASM)
	//! The command count is a ratchet, so it has to run where commands are added.
	//! ControlRegistryTest's telemetry-OFF slot asserts the same constant, but
	//! only a kill-switch-off build compiles it, and no gate builds one - so the
	//! 0.5.0 command groups left that measurement stale with nothing failing
	//! (cluster 4999, reported four times). This slot asserts it in the
	//! configuration this project builds and CI runs: telemetry ON, stem
	//! separation ON (the default, owner decision 14), no WASM sandbox. A build
	//! that configured either compile-time group the other way does not assert
	//! here rather than being failed for the option it chose; the OFF slot still
	//! covers the kill-switch-off side unconditionally.
	void commandCountIsTheMeasuredSurface()
	{
#ifdef ZENE_TELEMETRY_ENABLED
		constexpr int expected = kTelemetryOffCommandCount + kTelemetryCommandCount;
#else
		constexpr int expected = kTelemetryOffCommandCount;
#endif
		QCOMPARE(ControlRegistry::instance()->commandCount(), expected);
	}
#endif
};

QTEST_GUILESS_MAIN(ControlRegistryCommandCountTest)
#include "ControlRegistryCommandCountTest.moc"
