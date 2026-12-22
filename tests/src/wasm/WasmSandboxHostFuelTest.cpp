/*
 * WasmSandboxHostFuelTest.cpp - the host's fuel budget must bound STARTUP too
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
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

/*! The regression for cluster new-p14-378.
 *
 * `wasm.load` takes a `fuel` argument ("'fuel' overrides the per-call fuel
 * budget"), and WasmSandboxHost::load() is the only place a caller can ask for
 * a budget other than the ABI default. The sandbox itself already treats the
 * CONFIGURED budget as the one in force while a module is instantiated:
 * `WasmSandbox::Impl::primeFuelBudget()` (src/wasm/WasmSandbox.cpp:271-279)
 * sets the store's fuel before instantiation, because "instantiation runs the
 * module's start function ... and needs the same headroom".
 *
 * The host set that budget AFTER the module was instantiated, so a module's
 * START function ran under the default budget (1 000 000) whatever the caller
 * asked for. A caller that asks for 100 fuel and gets a module whose start
 * function spends 1 000 000 is not confined at all: the budget it asked for
 * bounded nothing.
 *
 * The test is deterministic and needs no clock: the fixture is a module whose
 * start function spins a fixed number of times, so its fuel cost is a property
 * of the module, not of the machine it runs on. The small budget is chosen far
 * below the start function's cost and far below the default budget, so the
 * outcome cannot depend on the runtime's exact fuel accounting.
 *
 * The last two cases are cluster new-p9-520: a load() or unload() completing
 * while a process() block is in flight must neither destroy that block's
 * sandbox nor silently switch the block to another module. They hold the
 * block at the sandbox's LMMS_TESTING memory-view seam (see ProcessGate
 * below), so the interleaving is exact rather than timed.
 */

#include "WasmSandboxHost.h"

#include <QFile>
#include <QObject>
#include <QTemporaryDir>
#include <QTest>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace
{

/*! A module whose START function costs real fuel.
 *
 * 1000 loop iterations of a handful of wasm instructions each: far more than
 * the 100 fuel the test asks for, far less than the ABI's default budget of
 * 1 000 000. The counter is written to a global and to linear memory so the
 * loop cannot be optimised away.
 */
const char kStartFuelWat[] = R"(
(module
  (memory (export "memory") 1)
  (global $counter (mut i32) (i32.const 0))
  (func $start
    (local $i i32)
    (loop $spin
      (local.set $i (i32.add (local.get $i) (i32.const 1)))
      (global.set $counter (local.get $i))
      (br_if $spin (i32.lt_u (local.get $i) (i32.const 1000)))))
  (start $start))
)";

//! The budget the test asks for: less than the start function costs.
constexpr std::uint64_t kSmallBudget = 100;

//! Write the fixture module into \p dir and return its path.
QString writeModule(const QTemporaryDir& dir)
{
	const QString path = dir.path() + "/startup-fuel.wat";
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) { return {}; }
	file.write(kStartFuelWat);
	file.close();
	return path;
}

/*! A one-channel module whose process() copies the input plane scaled by
 *  \p gain, so WHICH module ran a block is visible in the output samples:
 *  the unity module returns the input unchanged, the loud one returns it
 *  multiplied by 100. That is what makes a load() that swaps the hosted
 *  module underneath a running process() observable without any timing:
 *  a block started on the unity module must come back with unity output
 *  even if a load completes while the block is in flight.
 */
std::string gainModuleWat(const char* gain)
{
	const std::string head = R"((module
  (memory (export "memory") 1)
  (global (export "channels") i32 (i32.const 1))
  (func (export "process") (param $in i32) (param $out i32) (param $frames i32) (param $sr f32) (result i32)
    (local $i i32)
    (block $done (loop $loop
      (br_if $done (i32.ge_s (local.get $i) (local.get $frames)))
      (f32.store (i32.add (local.get $out) (i32.mul (local.get $i) (i32.const 4)))
        (f32.mul (f32.load (i32.add (local.get $in) (i32.mul (local.get $i) (i32.const 4)))) (f32.const )";
	const std::string tail = R"()))
      (local.set $i (i32.add (local.get $i) (i32.const 1)))
      (br $loop)))
    (i32.const 0)))
)";
	return head + gain + tail;
}

//! Write a gain module named \p name into \p dir and return its path.
QString writeGainModule(const QTemporaryDir& dir, const char* name, const char* gain)
{
	const QString path = dir.path() + "/" + name;
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) { return {}; }
	file.write(gainModuleWat(gain).c_str());
	file.close();
	return path;
}

/*! Holds the first host memory-view query after arming until released.
 *
 *  The seam is the sandbox's existing LMMS_TESTING hook
 *  (WasmSandbox::setMemoryViewTestHook): host process() asks for the
 *  module's memory size before it writes the input plane or calls the
 *  module, so holding that first query puts a process() call at a known
 *  point - past its "is anything loaded" checks, before it touches the
 *  module - with no timing involved. The test thread then runs the
 *  competing load()/unload() to completion and only releases the held
 *  process(), so the interleaving is exact on every run.
 */
struct ProcessGate
{
	std::mutex mutex;
	std::condition_variable condition;
	bool armed = true;
	bool held = false;
	bool released = false;

	//! Bounded only as a deadlock guard; the synchronisation is the condition.
	bool waitUntilHeld()
	{
		std::unique_lock<std::mutex> lock(mutex);
		return condition.wait_for(lock, std::chrono::seconds(30),
			[this] { return held; });
	}

	void release()
	{
		{
			const std::lock_guard<std::mutex> lock(mutex);
			released = true;
		}
		condition.notify_all();
	}
};

void gateFirstMemoryView(void* context, bool, std::uint8_t*&, std::size_t&)
{
	auto* gate = static_cast<ProcessGate*>(context);
	std::unique_lock<std::mutex> lock(gate->mutex);
	if (!gate->armed) { return; }
	gate->armed = false;
	gate->held = true;
	gate->condition.notify_all();
	gate->condition.wait(lock, [gate] { return gate->released; });
}

/*! A host.process() call running on its own thread, held at the gate.
 *  Destruction always releases and joins, so a failed assertion in a test
 *  cannot leave a joinable thread blocked on the gate.
 */
struct HeldProcess
{
	lmms::wasm::WasmSandboxHost& host;
	ProcessGate gate;
	std::thread thread;
	lmms::wasm::HostProcessOutcome outcome;

	explicit HeldProcess(lmms::wasm::WasmSandboxHost& h) : host(h) {}
	HeldProcess(const HeldProcess&) = delete;
	HeldProcess& operator=(const HeldProcess&) = delete;
	~HeldProcess() { finish(); }

	bool start()
	{
		lmms::wasm::WasmSandbox::setMemoryViewTestHook(&gateFirstMemoryView, &gate);
		thread = std::thread([this] {
			outcome = host.process(2, 48000.0f, {2.0f, 3.0f});
		});
		return gate.waitUntilHeld();
	}

	void finish()
	{
		gate.release();
		if (thread.joinable()) { thread.join(); }
		lmms::wasm::WasmSandbox::setMemoryViewTestHook(nullptr, nullptr);
	}
};

} // namespace

class WasmSandboxHostFuelTest : public QObject
{
	Q_OBJECT

private slots:
	void requestedBudgetBoundsModuleStartup();
	void defaultBudgetStillHostsTheSameModule();
	void refusedLoadKeepsTheHostedModule();
	void loadDuringProcessKeepsTheProcessingModule();
	void unloadDuringProcessKeepsTheProcessingModule();
};

void WasmSandboxHostFuelTest::requestedBudgetBoundsModuleStartup()
{
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QString path = writeModule(dir);
	QVERIFY(!path.isEmpty());

	lmms::wasm::WasmSandboxHost& host = lmms::wasm::WasmSandboxHost::instance();
	host.unload();

	// The start function costs more than the requested budget, so hosting the
	// module under that budget must be refused - the budget the caller asked
	// for has to be in force while the module STARTS, not only while it runs.
	const lmms::wasm::HostLoadOutcome outcome = host.load(path.toStdString(), kSmallBudget);
	QVERIFY2(!outcome.ok,
		"a module whose start function spends more fuel than the requested budget "
		"must be refused, not hosted under the default budget");
	QVERIFY(!outcome.error.empty());
	QVERIFY(!host.isLoaded());
	qInfo("new-p14-378: a %llu fuel budget refused the module: %s",
		static_cast<unsigned long long>(kSmallBudget), outcome.error.c_str());
}

void WasmSandboxHostFuelTest::defaultBudgetStillHostsTheSameModule()
{
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QString path = writeModule(dir);
	QVERIFY(!path.isEmpty());

	lmms::wasm::WasmSandboxHost& host = lmms::wasm::WasmSandboxHost::instance();
	host.unload();

	// The same module, under the ABI's default budget: it fits, so it loads.
	// This is the control that pins the refusal above to the BUDGET and not to
	// a module the runtime cannot run.
	const lmms::wasm::HostLoadOutcome outcome = host.load(path.toStdString(), 0);
	QVERIFY2(outcome.ok,
		qPrintable(QString::fromStdString("the default budget must host the module: "
										  + outcome.error)));
	QVERIFY(host.isLoaded());
	QCOMPARE(outcome.fuelBudget, lmms::wasm::abi::defaultFuelBudget);
	QCOMPARE(host.fuelBudget(), lmms::wasm::abi::defaultFuelBudget);
}

void WasmSandboxHostFuelTest::refusedLoadKeepsTheHostedModule()
{
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QString path = writeModule(dir);
	QVERIFY(!path.isEmpty());

	lmms::wasm::WasmSandboxHost& host = lmms::wasm::WasmSandboxHost::instance();
	host.unload();

	// A module hosted under the default budget is running...
	const lmms::wasm::HostLoadOutcome loaded = host.load(path.toStdString(), 0);
	QVERIFY2(loaded.ok, qPrintable(QString::fromStdString(loaded.error)));
	QVERIFY(host.isLoaded());

	// ...and a later load that the requested budget refuses leaves it alone:
	// `wasm.load` is all-or-nothing (src/core/ControlCommandsWasmEdit.cpp:143).
	const lmms::wasm::HostLoadOutcome refused = host.load(path.toStdString(), kSmallBudget);
	QVERIFY(!refused.ok);
	QVERIFY(host.isLoaded());
	QCOMPARE(host.modulePath(), path.toStdString());
}

/*! Cluster new-p9-520: a load() that completes while a process() block is
 *  in flight must not change which module that block runs on, nor destroy
 *  the sandbox it is using. The block is held at its first memory-size
 *  query, the loud module is loaded to completion, and only then is the
 *  block released: its output must still be the unity module's.
 */
void WasmSandboxHostFuelTest::loadDuringProcessKeepsTheProcessingModule()
{
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QString unityPath = writeGainModule(dir, "unity.wat", "1.0");
	const QString loudPath = writeGainModule(dir, "loud.wat", "100.0");
	QVERIFY(!unityPath.isEmpty() && !loudPath.isEmpty());

	lmms::wasm::WasmSandboxHost& host = lmms::wasm::WasmSandboxHost::instance();
	host.unload();
	const lmms::wasm::HostLoadOutcome loaded = host.load(unityPath.toStdString(), 0);
	QVERIFY2(loaded.ok, qPrintable(QString::fromStdString(loaded.error)));

	HeldProcess held(host);
	QVERIFY2(held.start(), "process() never reached its memory-size query");

	const lmms::wasm::HostLoadOutcome replaced = host.load(loudPath.toStdString(), 0);
	QVERIFY2(replaced.ok, qPrintable(QString::fromStdString(replaced.error)));
	QCOMPARE(host.modulePath(), loudPath.toStdString());

	held.finish();
	QCOMPARE(static_cast<int>(held.outcome.status),
		static_cast<int>(lmms::wasm::CallResult::Status::Ok));
	QVERIFY(held.outcome.output.size() == 2);
	QCOMPARE(held.outcome.output[0], 2.0f);
	QCOMPARE(held.outcome.output[1], 3.0f);

	// The load really did take effect for the NEXT block.
	const lmms::wasm::HostProcessOutcome after = host.process(1, 48000.0f, {2.0f});
	QVERIFY(after.output.size() == 1);
	QCOMPARE(after.output[0], 200.0f);
}

/*! Cluster new-p9-520, the unload sibling: an unload() that completes
 *  while a block is in flight drops the host's reference, but the block
 *  must still finish on the module it started with.
 */
void WasmSandboxHostFuelTest::unloadDuringProcessKeepsTheProcessingModule()
{
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QString unityPath = writeGainModule(dir, "unity.wat", "1.0");
	QVERIFY(!unityPath.isEmpty());

	lmms::wasm::WasmSandboxHost& host = lmms::wasm::WasmSandboxHost::instance();
	host.unload();
	const lmms::wasm::HostLoadOutcome loaded = host.load(unityPath.toStdString(), 0);
	QVERIFY2(loaded.ok, qPrintable(QString::fromStdString(loaded.error)));

	HeldProcess held(host);
	QVERIFY2(held.start(), "process() never reached its memory-size query");

	QVERIFY(host.unload());
	QVERIFY(!host.isLoaded());

	held.finish();
	QCOMPARE(static_cast<int>(held.outcome.status),
		static_cast<int>(lmms::wasm::CallResult::Status::Ok));
	QVERIFY(held.outcome.output.size() == 2);
	QCOMPARE(held.outcome.output[0], 2.0f);
	QCOMPARE(held.outcome.output[1], 3.0f);
	QVERIFY(!host.isLoaded());
}

QTEST_MAIN(WasmSandboxHostFuelTest)
#include "WasmSandboxHostFuelTest.moc"
