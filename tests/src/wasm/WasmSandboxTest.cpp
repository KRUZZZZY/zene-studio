/*
 * WasmSandboxTest.cpp - QtTest gates for the WASM DSP sandbox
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
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.
 */

#include "WasmEffect.h"
#include "WasmEffectControls.h"
#include "WasmSandbox.h"
#include "WasmSandboxHost.h"
#include "WasmSpscRingBuffer.h"
#include "WasmWorker.h"

#include "AudioBuffer.h"
#include "EffectChain.h"
#include "Engine.h"
#include "Plugin.h"
#include "PluginFactory.h"

#include <QCoreApplication>
// qInfo().noquote() << ... at line 660 needs the complete QDebug; <QtGlobal> only
// forward-declares the class (see docs/QDEBUG-CLASS-AND-MIME-RENAME.md).
#include <QDebug>
#include <QDir>
#include <QDomDocument>
#include <QFile>
#include <QFileInfo>
#include <QLibrary>
#include <QTemporaryDir>
#include <QTest>

// The gate tests assert on the runtime's own trap-code constants so the
// sandbox's int codes cannot silently drift from wasmtime's enum.
#include <wasmtime/trap.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// ---- global allocation detector -------------------------------------------
// The audio-thread claim is "no allocation". Prove it instead of asserting it:
// while g_countAllocations is set, every global operator new bumps a counter.
// Counting is only enabled around code paths under test, never around Qt.
namespace
{
std::atomic<bool> g_countAllocations{false};
std::atomic<std::uint64_t> g_allocationCount{0};

// Injected allocation failure: while g_failLargeAllocations is set, the first
// throwing allocation of at least g_failAllocationThreshold bytes fails. The
// loader must report that as an error, not let std::bad_alloc escape.
std::atomic<bool> g_failLargeAllocations{false};
std::atomic<std::size_t> g_failAllocationThreshold{0};
std::atomic<std::uint64_t> g_failedAllocations{0};

void noteAllocation() noexcept
{
	if (g_countAllocations.load(std::memory_order_relaxed))
	{
		g_allocationCount.fetch_add(1, std::memory_order_relaxed);
	}
}

bool shouldFailAllocation(std::size_t size)
{
	if (!g_failLargeAllocations.load(std::memory_order_relaxed) ||
		size < g_failAllocationThreshold.load(std::memory_order_relaxed))
	{
		return false;
	}
	g_failLargeAllocations.store(false, std::memory_order_relaxed);
	g_failedAllocations.fetch_add(1, std::memory_order_relaxed);
	return true;
}
} // namespace

void* operator new(std::size_t size)
{
	noteAllocation();
	if (shouldFailAllocation(size)) { throw std::bad_alloc(); }
	if (void* ptr = std::malloc(size)) { return ptr; }
	throw std::bad_alloc();
}

void* operator new[](std::size_t size)
{
	return ::operator new(size);
}

void* operator new(std::size_t size, const std::nothrow_t&) noexcept
{
	noteAllocation();
	return std::malloc(size);
}

void* operator new[](std::size_t size, const std::nothrow_t& tag) noexcept
{
	return ::operator new(size, tag);
}

void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete[](void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { std::free(ptr); }
void operator delete[](void* ptr, std::size_t) noexcept { std::free(ptr); }
void operator delete(void* ptr, const std::nothrow_t&) noexcept { std::free(ptr); }
void operator delete[](void* ptr, const std::nothrow_t&) noexcept { std::free(ptr); }

// ---------------------------------------------------------------------------

namespace lmms
{
// Defined in plugins/WasmEffect/WasmEffect.cpp, which is compiled into this
// test binary. The plugin loader resolves exactly this symbol name from
// libwasm_effect.so (PluginFactory strips the "lib" prefix from the file name).
extern "C" Plugin::Descriptor wasm_effect_plugin_descriptor;
} // namespace lmms

namespace lmms::wasm
{

namespace
{
const QString kModuleDir = QString(WASM_MODULES_DIR);
const QString kWatSourceDir = QString(WASM_WAT_SOURCE_DIR);

QString modulePath(const QString& name)
{
	return kModuleDir + "/" + name + ".wasm";
}

QString watPath(const QString& name)
{
	return kWatSourceDir + "/" + name + ".wat";
}

std::string readFile(const QString& path)
{
	std::ifstream in(path.toStdString(), std::ios::binary);
	return std::string(std::istreambuf_iterator<char>(in),
		std::istreambuf_iterator<char>());
}

/*! Holds a module load, so a test can look at the worker while it is Loading.
 *
 * The worker's lane stops in the test seam (WasmWorker::setModuleLoadTestHook)
 * right before it compiles the module, and stays there until the test
 * releases it. The Loading state is therefore observed, not raced for: no
 * sleeping, no polling for a state that may already have passed.
 */
class ModuleLoadGate
{
public:
	ModuleLoadGate()
	{
		WasmWorker::setModuleLoadTestHook(&ModuleLoadGate::onModuleLoad, this);
	}

	~ModuleLoadGate()
	{
		release();
		WasmWorker::setModuleLoadTestHook(nullptr, nullptr);
	}

	ModuleLoadGate(const ModuleLoadGate&) = delete;
	ModuleLoadGate& operator=(const ModuleLoadGate&) = delete;

	//! Waits until the lane reached the seam. Bounded, so a load that never
	//! gets there fails the test instead of hanging it.
	bool waitUntilHeld(int timeoutMs)
	{
		std::unique_lock<std::mutex> lock(m_mutex);
		return m_condition.wait_for(lock, std::chrono::milliseconds(timeoutMs),
			[this] { return m_held; });
	}

	//! Lets the held load continue.
	void release()
	{
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			m_released = true;
		}
		m_condition.notify_all();
	}

private:
	static void onModuleLoad(void* context)
	{
		auto* self = static_cast<ModuleLoadGate*>(context);
		std::unique_lock<std::mutex> lock(self->m_mutex);
		if (self->m_held)
		{
			// Only the first load is held; a later one (a re-instantiation)
			// runs straight through.
			return;
		}
		self->m_held = true;
		self->m_condition.notify_all();
		self->m_condition.wait(lock, [self] { return self->m_released; });
	}

	std::mutex m_mutex;
	std::condition_variable m_condition;
	bool m_held = false;
	bool m_released = false;
};

/*! Holds one queued block on the pool lane, so a test can imitate a module
 * that takes longer than one audio period without racing anything: the lane
 * stops in the worker's per-block seam
 * (WasmWorker::setProcessBlockTestHook) right before the held block runs, and
 * stays there until the test releases it. The block the effect submitted
 * before the hold therefore misses the call it was due in - observed, not
 * timed. Like ModuleLoadGate, the only timeout is the safety net that turns
 * a seam that never fires into a failed assertion instead of a hang.
 */
class BlockProcessGate
{
public:
	BlockProcessGate()
	{
		WasmWorker::setProcessBlockTestHook(&BlockProcessGate::onProcessBlock, this);
	}

	~BlockProcessGate()
	{
		release();
		WasmWorker::setProcessBlockTestHook(nullptr, nullptr);
	}

	BlockProcessGate(const BlockProcessGate&) = delete;
	BlockProcessGate& operator=(const BlockProcessGate&) = delete;

	//! Waits until the lane reached the seam with the held block.
	bool waitUntilHeld(int timeoutMs)
	{
		std::unique_lock<std::mutex> lock(m_mutex);
		return m_condition.wait_for(lock, std::chrono::milliseconds(timeoutMs),
			[this] { return m_held; });
	}

	//! Lets the held block run; every later block runs straight through.
	void release()
	{
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			m_released = true;
		}
		m_condition.notify_all();
	}

private:
	static void onProcessBlock(void* context)
	{
		auto* self = static_cast<BlockProcessGate*>(context);
		std::unique_lock<std::mutex> lock(self->m_mutex);
		if (self->m_released || self->m_held)
		{
			// Only the first block is held; every later one runs through.
			return;
		}
		self->m_held = true;
		self->m_condition.notify_all();
		self->m_condition.wait(lock, [self] { return self->m_released; });
	}

	std::mutex m_mutex;
	std::condition_variable m_condition;
	bool m_held = false;
	bool m_released = false;
};

/*! Records the worker's parameter values at the instant a module becomes ready.
 *
 * The pool lane stops in the worker's readiness seam
 * (WasmWorker::setModuleReadyTestHook) right before it publishes
 * State::Ready, which is the last instant before the first block of the newly
 * loaded module can be submitted. Nothing is raced: the loading thread only
 * returns from WasmWorker::start() after that state store, so it cannot have
 * written a parameter value yet - what the seam reads is exactly what the
 * module's first block is handed.
 */
class ModuleReadyParamRecorder
{
public:
	explicit ModuleReadyParamRecorder(WasmWorker& worker) :
		m_worker(worker)
	{
		WasmWorker::setModuleReadyTestHook(&ModuleReadyParamRecorder::onModuleReady, this);
	}

	~ModuleReadyParamRecorder()
	{
		WasmWorker::setModuleReadyTestHook(nullptr, nullptr);
	}

	ModuleReadyParamRecorder(const ModuleReadyParamRecorder&) = delete;
	ModuleReadyParamRecorder& operator=(const ModuleReadyParamRecorder&) = delete;

	//! Whether the lane published a ready module while the recorder was armed.
	bool reached() const { return m_reached.load(std::memory_order_acquire); }

	//! The worker's value for parameter \p index at that instant.
	float paramAtReady(std::uint32_t index) const
	{
		if (index >= m_params.size()) { return 0.0f; }
		return m_params[index].load(std::memory_order_acquire);
	}

private:
	static void onModuleReady(void* context)
	{
		auto* self = static_cast<ModuleReadyParamRecorder*>(context);
		// Only the first readiness is recorded; a later load belongs to another
		// test or to a re-instantiation, which changes no parameter.
		if (self->m_reached.load(std::memory_order_relaxed)) { return; }
		for (std::size_t i = 0; i < self->m_params.size(); ++i)
		{
			self->m_params[i].store(
				self->m_worker.param(static_cast<std::uint32_t>(i)),
				std::memory_order_relaxed);
		}
		self->m_reached.store(true, std::memory_order_release);
	}

	WasmWorker& m_worker;
	std::array<std::atomic<float>, abi::maxParams> m_params{};
	std::atomic<bool> m_reached{false};
};
} // namespace

class WasmSandboxTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase();
	void cleanupTestCase();

	// ---- G1: runtime embedded, hello module instantiated and called ----
	void g1_helloFromWatSource();
	void g1_helloFromBuildTimeModule();
	void g1_hostImportsAreWired();

	// ---- ABI / loader robustness ----
	void loaderRejectsGarbageWithoutCrashing();
	void loaderRejectsModuleFileOverSizeLimit();
	void loaderReportsAllocationFailure();
	void dspModuleMustExportLinearMemory();
	void loaderRunsStartFunctionWithinFuelBudget();

	// ---- G2: 48-frame block through the frozen audio ABI ----
	void g2_sandboxProcesses48FrameBlock();
	void g2_wasmEffectProcesses48FrameBlock();

	// ---- G3: fuel metering + crash isolation ----
	void g3_infiniteLoopTrapsOnFuel();
	void g3_abortModuleTrapsAndDoesNotCrashHost();
	void g3_outOfBoundsMemoryTraps();
	void g3_effectQuarantinesTrappingModule();

	// ---- G4: reference module compiled from C (zig cc), optional ----
	void g4_compiledCDemoModule();

	// ---- real-time thread discipline ----
	void rt_spscRingBufferIsAllocationFree();
	void rt_audioThreadCallsDoNotAllocate();

	// ---- task #591: WasmEffect as a first-class LMMS plugin ----
	void p1_pluginDescriptorIsWellFormed();
	void p2_effectSavesAndReloadsModuleAndParameters();
	void p3_moduleLatencyIsApplied();
	void p4_sampleRateChangeReinstantiatesModule();
	void p5_pluginFactoryDiscoversPlugin();

	// ---- mixer audit C1b: the PDC chain cache follows a module load ----
	void p6_moduleLoadRefreshesTheChainLatencyCache();

	// ---- cluster new-p8-250: a reload keeps the latency compensation ----
	void p7_reloadKeepsLatencyCompensationWhileLoading();

	// ---- cluster new-p14-379: a refused module load says why ----
	void p8_failedModuleLoadIsReportedInTheStatusText();

	// ---- cluster 5444: an unload is a completed operation, not a failure ----
	void p8_emptyPathUnloadReportsSuccess();

	// ---- cluster new-p8-249: a late worker result may not be displaced ----
	void p9_lateWorkerResultIsDroppedNotDisplaced();

	// ---- cluster 5439: a zero-latency module still adds one host period ----
	void p10_zeroLatencyModuleReportsTheHostPipelinePeriod();

	// ---- cluster new-p17-201: a new module starts with the model values ----
	void p11_moduleStartsReadyWithTheModelParameters();

private:
};

void WasmSandboxTest::initTestCase()
{
	Engine::init(true);
	QVERIFY2(QFileInfo::exists(modulePath("hello")),
		qPrintable("missing " + modulePath("hello")));
}

void WasmSandboxTest::cleanupTestCase()
{
	Engine::destroy();
}

// ---------------------------------------------------------------------------
// G1
// ---------------------------------------------------------------------------

void WasmSandboxTest::g1_helloFromWatSource()
{
	WasmSandbox sandbox;
	const std::string wat = readFile(watPath("hello"));
	QVERIFY2(!wat.empty(), qPrintable("could not read " + watPath("hello")));

	std::string error;
	std::vector<std::uint8_t> bytes;
	QVERIFY2(WasmSandbox::assembleWat(wat, bytes, error),
		qPrintable(QString::fromStdString("assembleWat: " + error)));
	QVERIFY2(sandbox.loadModuleBytes(bytes.data(), bytes.size(), error),
		qPrintable(QString::fromStdString("loadModuleBytes: " + error)));

	auto result = sandbox.callI32("hello");
	QVERIFY2(result.ok(),
		qPrintable(QString::fromStdString("hello() trapped: " + result.message)));
	QCOMPARE(result.returnValue, 42);
	QVERIFY(result.fuelConsumed > 0);
	qInfo("G1 hello.wat: hello() -> %d, fuelConsumed=%llu",
		result.returnValue,
		static_cast<unsigned long long>(result.fuelConsumed));
}

void WasmSandboxTest::g1_helloFromBuildTimeModule()
{
	WasmSandbox sandbox;
	std::string error;
	QVERIFY2(sandbox.loadModuleFile(modulePath("hello").toStdString(), error),
		qPrintable(QString::fromStdString("loadModuleFile: " + error)));
	QVERIFY(!sandbox.hasProcess());

	auto result = sandbox.callI32("hello");
	QVERIFY2(result.ok(),
		qPrintable(QString::fromStdString("hello() trapped: " + result.message)));
	QCOMPARE(result.returnValue, 42);
	qInfo("G1 hello.wasm (assembled at build time): hello() -> %d",
		result.returnValue);
}

void WasmSandboxTest::g1_hostImportsAreWired()
{
	WasmSandbox sandbox;
	std::string error;
	QVERIFY2(sandbox.loadModuleFile(modulePath("probe").toStdString(), error),
		qPrintable(QString::fromStdString("loadModuleFile: " + error)));

	auto logResult = sandbox.callVoid("log_it");
	QVERIFY2(logResult.ok(),
		qPrintable(QString::fromStdString("log_it trapped: " + logResult.message)));
	QCOMPARE(QString::fromStdString(sandbox.takeLog()), QStringLiteral("hello from wasm"));

	sandbox.setTransportState(1);
	auto transport = sandbox.callI32("transport");
	QVERIFY2(transport.ok(),
		qPrintable(QString::fromStdString("transport trapped: " + transport.message)));
	QCOMPARE(transport.returnValue, 1);
	qInfo("G1 host imports: host_log -> 'hello from wasm', "
		"host_get_transport_state -> %d", transport.returnValue);
}

// ---------------------------------------------------------------------------
// loader robustness
// ---------------------------------------------------------------------------

void WasmSandboxTest::loaderRejectsGarbageWithoutCrashing()
{
	WasmSandbox sandbox;
	std::string error;
	const char garbage[] = "this is not a wasm module";
	QVERIFY(!sandbox.loadModuleBytes(
		reinterpret_cast<const std::uint8_t*>(garbage), sizeof(garbage) - 1,
		error));
	QVERIFY(!error.empty());
	qInfo("loader rejected garbage: %s", error.c_str());

	// The host survives and a fresh sandbox still works.
	WasmSandbox second;
	QVERIFY2(second.loadModuleFile(modulePath("hello").toStdString(), error),
		qPrintable(QString::fromStdString(error)));
	QCOMPARE(second.callI32("hello").returnValue, 42);
}

void WasmSandboxTest::loaderRejectsModuleFileOverSizeLimit()
{
	QTemporaryDir directory;
	QVERIFY(directory.isValid());
	const QString path = directory.filePath(QStringLiteral("oversized.wasm"));

	// A sparse file just over the documented 64 MiB cap: creating it costs no
	// disk, and the loader must refuse it from its size, before reading bytes.
	constexpr qint64 kModuleSizeLimit = 64 * 1024 * 1024;
	QFile file(path);
	QVERIFY2(file.open(QIODevice::WriteOnly), qPrintable(file.errorString()));
	QVERIFY(file.resize(kModuleSizeLimit + 1));
	file.close();
	QCOMPARE(QFileInfo(path).size(), kModuleSizeLimit + 1);

	WasmSandbox sandbox;
	std::string error;
	QVERIFY(!sandbox.loadModuleFile(path.toStdString(), error));
	QVERIFY2(error.find("module size limit") != std::string::npos,
		error.c_str());
	QVERIFY2(error.find(std::to_string(kModuleSizeLimit)) != std::string::npos,
		error.c_str());
	QVERIFY(!sandbox.hasProcess());
	qInfo("loader refused an oversized module file: %s", error.c_str());

	// The control surface's load path is the sibling of loadModuleFile; it
	// must share the same cap instead of reading the file itself.
	const HostLoadOutcome outcome =
		WasmSandboxHost::instance().load(path.toStdString(), 0);
	QVERIFY(!outcome.ok);
	QVERIFY2(outcome.error.find("module size limit") != std::string::npos,
		outcome.error.c_str());
	qInfo("wasm.load refused the same file: %s", outcome.error.c_str());
}

void WasmSandboxTest::loaderReportsAllocationFailure()
{
	QTemporaryDir directory;
	QVERIFY(directory.isValid());
	const QString path = directory.filePath(QStringLiteral("large.wasm"));

	// Big enough that the read buffer allocation crosses the injected failure
	// threshold, and under the size cap so the loader reaches that allocation.
	constexpr qint64 kBytes = 2 * 1024 * 1024;
	QFile file(path);
	QVERIFY2(file.open(QIODevice::WriteOnly), qPrintable(file.errorString()));
	QVERIFY(file.resize(kBytes));
	file.close();

	WasmSandbox sandbox;
	std::string error;
	g_failedAllocations.store(0);
	g_failAllocationThreshold.store(1024 * 1024);
	g_failLargeAllocations.store(true);
	const bool loaded = sandbox.loadModuleFile(path.toStdString(), error);
	g_failLargeAllocations.store(false);

	QVERIFY(!loaded);
	QCOMPARE(g_failedAllocations.load(), std::uint64_t{1});
	QVERIFY2(error.find("not enough memory") != std::string::npos,
		error.c_str());
	QVERIFY(!sandbox.hasProcess());
	qInfo("loader reported an allocation failure instead of terminating: %s",
		error.c_str());
}

void WasmSandboxTest::dspModuleMustExportLinearMemory()
{
	// Exports process() but no memory: the DSP ABI requires linear memory.
	const std::string wat =
		"(module (func (export \"process\") (param i32 i32 i32 f32) (result i32) "
		"(i32.const 0)))";
	WasmSandbox sandbox;
	std::string error;
	std::vector<std::uint8_t> bytes;
	QVERIFY2(WasmSandbox::assembleWat(wat, bytes, error),
		qPrintable(QString::fromStdString("assembleWat: " + error)));
	QVERIFY(!sandbox.loadModuleBytes(bytes.data(), bytes.size(), error));
	QVERIFY(error.find("memory") != std::string::npos);
	qInfo("loader rejected process() without memory: %s", error.c_str());
}

void WasmSandboxTest::loaderRunsStartFunctionWithinFuelBudget()
{
	// Fuel consumption is enabled in the engine. If the store carries no fuel
	// budget at instantiation, the module's start function traps out of fuel
	// and a perfectly valid module is rejected during loading.
	const std::string wat =
		"(module"
		" (memory (export \"memory\") 1)"
		" (global (export \"channels\") i32 (i32.const 1))"
		" (global (export \"latency\") i32 (i32.const 0))"
		" (func $init"
		"   (local i32)"
		"   (local.set 0 (i32.const 0))"
		"   (block (loop"
		"     (br_if 1 (i32.ge_u (local.get 0) (i32.const 32)))"
		"     (local.set 0 (i32.add (local.get 0) (i32.const 1)))"
		"     (br 0))))"
		" (start $init)"
		" (func (export \"process\") (param i32 i32 i32 f32) (result i32)"
		"   (i32.const 0)))";
	WasmSandbox sandbox;
	std::string error;
	std::vector<std::uint8_t> bytes;
	QVERIFY2(WasmSandbox::assembleWat(wat, bytes, error),
		qPrintable(QString::fromStdString("assembleWat: " + error)));
	QVERIFY2(sandbox.loadModuleBytes(bytes.data(), bytes.size(), error),
		qPrintable(QString::fromStdString(
			"loadModuleBytes with start function: " + error)));
	QVERIFY(sandbox.hasProcess());

	auto result = sandbox.callProcess(0, 0, 48, 44100.0f);
	QVERIFY2(result.ok(),
		qPrintable(QString::fromStdString("process trapped: " + result.message)));
	qInfo("loader ran a module start function within the configured fuel budget");
}

// ---------------------------------------------------------------------------
// G2
// ---------------------------------------------------------------------------

void WasmSandboxTest::g2_sandboxProcesses48FrameBlock()
{
	constexpr std::uint32_t frames = 48;
	WasmSandbox sandbox;
	std::string error;
	QVERIFY2(sandbox.loadModuleFile(modulePath("gain").toStdString(), error),
		qPrintable(QString::fromStdString("loadModuleFile: " + error)));
	QVERIFY(sandbox.hasProcess());
	QCOMPARE(sandbox.declaredChannels(), 2);
	QVERIFY(sandbox.memorySize() >= 2 * frames * sizeof(float));

	sandbox.setParam(0, 0.5f);
	const std::uint32_t planeBytes = frames * sizeof(float);
	std::vector<float> input(frames);
	std::vector<float> output(frames, 0.0f);
	for (std::uint32_t i = 0; i < frames; ++i)
	{
		input[i] = 1.0f + static_cast<float>(i);
	}
	QVERIFY(sandbox.writeMemory(0, input.data(), planeBytes));
	QVERIFY(sandbox.writeMemory(planeBytes, output.data(), planeBytes));

	auto result = sandbox.callProcess(0, planeBytes, frames, 44100.0f);
	QVERIFY2(result.ok(),
		qPrintable(QString::fromStdString("process trapped: " + result.message)));
	QVERIFY(sandbox.readMemory(planeBytes, output.data(), planeBytes));

	for (std::uint32_t i = 0; i < frames; ++i)
	{
		const float expected = (1.0f + static_cast<float>(i)) * 0.5f;
		QCOMPARE(output[i], expected);
	}
	qInfo("G2 direct: 48-frame block through process(in=0, out=%u, frames=48, "
		"rate=44100) scaled by 0.5; out[0]=%.3f out[47]=%.3f",
		frames * static_cast<std::uint32_t>(sizeof(float)),
		static_cast<double>(output[0]), static_cast<double>(output[47]));
}

void WasmSandboxTest::g2_wasmEffectProcesses48FrameBlock()
{
	constexpr f_cnt_t frames = 48;
	WasmEffect effect(nullptr, nullptr);
	QString error;
	QVERIFY2(effect.loadModule(modulePath("gain"), &error), qPrintable(error));
	effect.setModuleParam(0, 0.5f);

	AudioBuffer buffer{frames, DEFAULT_CHANNELS};
	buffer.allocateInterleavedBuffer();
	for (f_cnt_t f = 0; f < frames; ++f)
	{
		buffer.interleavedBuffer()[f][0] = 1.0f;
		buffer.interleavedBuffer()[f][1] = 0.5f;
	}
	// Writing raw samples does not update AudioBuffer's silence bookkeeping;
	// without this the effect would treat the block as silent and stay asleep.
	buffer.assumeNonSilent(0);
	buffer.assumeNonSilent(1);

	// Block 1: submit only - the audio thread must not run the module, so the
	// buffer is passed through dry.
	QVERIFY(effect.processAudioBuffer(buffer));
	QCOMPARE(buffer.interleavedBuffer()[0][0], 1.0f);
	QVERIFY(effect.worker().waitForIdle(5000));
	QCOMPARE(effect.worker().processedBlocks(), std::uint64_t{1});

	// Block 2: the previous block's result is collected.
	QVERIFY(effect.processAudioBuffer(buffer));
	QCOMPARE(buffer.interleavedBuffer()[0][0], 0.5f);
	QCOMPARE(buffer.interleavedBuffer()[frames - 1][0], 0.5f);
	QCOMPARE(buffer.interleavedBuffer()[frames - 1][1], 0.25f);
	QCOMPARE(effect.worker().droppedBlocks(), std::uint64_t{0});
	qInfo("G2 WasmEffect: 48-frame block (l=1.0 r=0.5) -> out[0]=(%.3f, %.3f) "
		"out[47]=(%.3f, %.3f), submitted=%llu processed=%llu dropped=%llu",
		static_cast<double>(buffer.interleavedBuffer()[0][0]),
		static_cast<double>(buffer.interleavedBuffer()[0][1]),
		static_cast<double>(buffer.interleavedBuffer()[frames - 1][0]),
		static_cast<double>(buffer.interleavedBuffer()[frames - 1][1]),
		static_cast<unsigned long long>(effect.worker().submittedBlocks()),
		static_cast<unsigned long long>(effect.worker().processedBlocks()),
		static_cast<unsigned long long>(effect.worker().droppedBlocks()));
}

// ---------------------------------------------------------------------------
// G3
// ---------------------------------------------------------------------------

void WasmSandboxTest::g3_infiniteLoopTrapsOnFuel()
{
	WasmSandbox sandbox;
	std::string error;
	QVERIFY2(sandbox.loadModuleFile(modulePath("spin").toStdString(), error),
		qPrintable(QString::fromStdString("loadModuleFile: " + error)));

	constexpr std::uint64_t budget = 100000;
	sandbox.setFuelBudget(budget);
	auto result = sandbox.callProcess(0, 4096, 1024, 44100.0f);
	QVERIFY(result.trapped());
	QCOMPARE(static_cast<int>(result.trapCode),
		static_cast<int>(WASMTIME_TRAP_CODE_OUT_OF_FUEL));
	QCOMPARE(result.fuelConsumed, budget);
	QVERIFY(!result.message.empty());
	qInfo("G3 fuel: spin.wasm trapped after %llu/%llu fuel, code=%d (%s)",
		static_cast<unsigned long long>(result.fuelConsumed),
		static_cast<unsigned long long>(budget),
		static_cast<int>(result.trapCode), result.message.c_str());
}

void WasmSandboxTest::g3_abortModuleTrapsAndDoesNotCrashHost()
{
	WasmSandbox sandbox;
	std::string error;
	QVERIFY2(sandbox.loadModuleFile(modulePath("abort").toStdString(), error),
		qPrintable(QString::fromStdString("loadModuleFile: " + error)));
	auto result = sandbox.callProcess(0, 4096, 1024, 44100.0f);
	QVERIFY(result.trapped());
	QCOMPARE(static_cast<int>(result.trapCode),
		static_cast<int>(WASMTIME_TRAP_CODE_UNREACHABLE_CODE_REACHED));
	qInfo("G3 crash isolation: abort.wasm trapped, code=%d (%s); host still alive",
		static_cast<int>(result.trapCode), result.message.c_str());

	// The host process is demonstrably still functional.
	WasmSandbox second;
	QVERIFY2(second.loadModuleFile(modulePath("hello").toStdString(), error),
		qPrintable(QString::fromStdString(error)));
	QCOMPARE(second.callI32("hello").returnValue, 42);
}

void WasmSandboxTest::g3_outOfBoundsMemoryTraps()
{
	WasmSandbox sandbox;
	std::string error;
	QVERIFY2(sandbox.loadModuleFile(modulePath("oob").toStdString(), error),
		qPrintable(QString::fromStdString("loadModuleFile: " + error)));
	auto result = sandbox.callProcess(0, 4096, 1024, 44100.0f);
	QVERIFY(result.trapped());
	QCOMPARE(static_cast<int>(result.trapCode),
		static_cast<int>(WASMTIME_TRAP_CODE_MEMORY_OUT_OF_BOUNDS));
	qInfo("G3 memory isolation: oob.wasm trapped, code=%d (%s)",
		static_cast<int>(result.trapCode), result.message.c_str());
}

void WasmSandboxTest::g3_effectQuarantinesTrappingModule()
{
	constexpr f_cnt_t frames = 48;
	WasmEffect effect(nullptr, nullptr);
	QString error;
	QVERIFY2(effect.loadModule(modulePath("abort"), &error), qPrintable(error));

	AudioBuffer buffer{frames, DEFAULT_CHANNELS};
	buffer.allocateInterleavedBuffer();
	for (f_cnt_t f = 0; f < frames; ++f)
	{
		buffer.interleavedBuffer()[f][0] = 0.25f;
		buffer.interleavedBuffer()[f][1] = -0.25f;
	}
	buffer.assumeNonSilent(0);
	buffer.assumeNonSilent(1);

	// The module traps on the worker thread; the audio thread must survive.
	QVERIFY(effect.processAudioBuffer(buffer));
	QVERIFY(effect.worker().waitForIdle(5000));
	QVERIFY(effect.isModuleCorrupted());
	QVERIFY(!effect.worker().isReady());
	QCOMPARE(effect.worker().trappedBlocks(), std::uint64_t{1});
	QVERIFY(!effect.lastError().isEmpty());

	// Subsequent blocks are passed through dry and the host is fine.
	QVERIFY(effect.processAudioBuffer(buffer));
	QCOMPARE(buffer.interleavedBuffer()[0][0], 0.25f);
	QCOMPARE(buffer.interleavedBuffer()[frames - 1][1], -0.25f);
	qInfo("G3 quarantine: abort.wasm corrupted the worker (%s); effect passes "
		"audio through dry, process alive",
		effect.lastError().toStdString().c_str());
}

// ---------------------------------------------------------------------------
// G4
// ---------------------------------------------------------------------------

void WasmSandboxTest::g4_compiledCDemoModule()
{
	const QString path = modulePath("gain_clip");
	if (!QFileInfo::exists(path))
	{
		QSKIP("gain_clip.wasm not built (no zig toolchain); see WASM-SANDBOX.md");
	}

	WasmSandbox sandbox;
	std::string error;
	QVERIFY2(sandbox.loadModuleFile(path.toStdString(), error),
		qPrintable(QString::fromStdString("loadModuleFile: " + error)));
	QVERIFY(sandbox.hasProcess());
	QCOMPARE(sandbox.declaredChannels(), 1);

	// gain_clip.c: out = softclip(in * param(0)), softclip(x) = x / (1 + |x|).
	// gain 0.5, in 1.0 -> 0.5 / 1.5 = 0.333333; in 0.5 -> 0.25 / 1.25 = 0.2.
	sandbox.setParam(0, 0.5f);
	constexpr std::uint32_t frames = 48;
	const std::uint32_t planeBytes = frames * sizeof(float);
	std::vector<float> input(frames, 1.0f);
	std::vector<float> output(frames, 0.0f);
	input[47] = 0.5f;
	QVERIFY(sandbox.writeMemory(0, input.data(), planeBytes));
	QVERIFY(sandbox.writeMemory(planeBytes, output.data(), planeBytes));

	auto result = sandbox.callProcess(0, planeBytes, frames, 48000.0f);
	QVERIFY2(result.ok(),
		qPrintable(QString::fromStdString("gain_clip trapped: " + result.message)));
	QVERIFY(sandbox.readMemory(planeBytes, output.data(), planeBytes));
	QVERIFY2(std::fabs(output[0] - 0.333333f) < 1e-5f,
		qPrintable(QString("out[0]=%1").arg(output[0], 0, 'f', 6)));
	QVERIFY2(std::fabs(output[47] - 0.2f) < 1e-5f,
		qPrintable(QString("out[47]=%1").arg(output[47], 0, 'f', 6)));
	QCOMPARE(QString::fromStdString(sandbox.takeLog()),
		QStringLiteral("gain_clip: first block processed"));
	qInfo("G4 C demo: gain_clip.wasm 48 frames, in=1.0 -> %.6f, in=0.5 -> %.6f, "
		"fuelConsumed=%llu",
		static_cast<double>(output[0]), static_cast<double>(output[47]),
		static_cast<unsigned long long>(result.fuelConsumed));
}

// ---------------------------------------------------------------------------
// real-time thread discipline
// ---------------------------------------------------------------------------

void WasmSandboxTest::rt_spscRingBufferIsAllocationFree()
{
	SpscRingBuffer<std::uint32_t, 8> queue;
	static_assert(std::atomic<std::uint32_t>::is_always_lock_free,
		"the queue must not take locks");

	QCOMPARE(queue.capacity(), std::size_t{7});

	// Warm up (first-touch) before measuring.
	QVERIFY(queue.push(0));
	std::uint32_t value = 0;
	QVERIFY(queue.pop(value));

	g_allocationCount.store(0);
	g_countAllocations.store(true);
	std::uint32_t pushed = 0;
	std::uint32_t popped = 0;
	for (std::uint32_t i = 0; i < 100000; ++i)
	{
		if (queue.push(i)) { ++pushed; }
		if (queue.pop(value) && value == popped) { ++popped; }
	}
	g_countAllocations.store(false);

	QCOMPARE(pushed, std::uint32_t{100000});
	QCOMPARE(popped, std::uint32_t{100000});
	QCOMPARE(g_allocationCount.load(), std::uint64_t{0});
	qInfo("RT: 100000 SPSC push/pop pairs, allocations=%llu",
		static_cast<unsigned long long>(g_allocationCount.load()));
}

void WasmSandboxTest::rt_audioThreadCallsDoNotAllocate()
{
	constexpr std::uint32_t frames = 48;
	WasmWorker worker;
	std::string error;
	QVERIFY2(worker.start(modulePath("gain").toStdString(), error),
		qPrintable(QString::fromStdString("start: " + error)));
	worker.setParam(0, 0.5f);

	std::vector<SampleFrame> block(frames, SampleFrame{1.0f, 0.5f});

	// Warm up the queue/slot paths while the worker is idle, then measure the
	// audio-thread entry points with the worker drained.
	QVERIFY(worker.submit(block.data(), frames, 44100.0f));
	QVERIFY(worker.waitForIdle(5000));

	g_allocationCount.store(0);
	g_countAllocations.store(true);
	const bool collected = worker.collect(block.data(), frames);
	g_countAllocations.store(false);

	QVERIFY(collected);
	QCOMPARE(block[0][0], 0.5f);
	QCOMPARE(block[frames - 1][1], 0.25f);
	QCOMPARE(g_allocationCount.load(), std::uint64_t{0});

	// And the submit path with the worker idle: no allocation on the caller.
	QVERIFY(worker.waitForIdle(5000));
	g_allocationCount.store(0);
	g_countAllocations.store(true);
	const bool submitted = worker.submit(block.data(), frames, 44100.0f);
	g_countAllocations.store(false);
	QVERIFY(submitted);
	QCOMPARE(g_allocationCount.load(), std::uint64_t{0});
	QVERIFY(worker.waitForIdle(5000));

	qInfo("RT: submit()/collect() on the audio-thread path, allocations=%llu",
		static_cast<unsigned long long>(g_allocationCount.load()));
}

// ---------------------------------------------------------------------------
// Task #591: WasmEffect as a first-class LMMS plugin
// ---------------------------------------------------------------------------

void WasmSandboxTest::p1_pluginDescriptorIsWellFormed()
{
	// The plugin browser and the loader both go through this descriptor. The
	// name must equal the library base name (libwasm_effect.so -> "wasm_effect")
	// because PluginFactory looks up <baseName>_plugin_descriptor.
	QCOMPARE(QString(wasm_effect_plugin_descriptor.name), QString("wasm_effect"));
	QVERIFY(wasm_effect_plugin_descriptor.type == Plugin::Type::Effect);
	QVERIFY(wasm_effect_plugin_descriptor.displayName != nullptr);
	QVERIFY(wasm_effect_plugin_descriptor.description != nullptr);
	QVERIFY(wasm_effect_plugin_descriptor.author != nullptr);
	QVERIFY(wasm_effect_plugin_descriptor.logo != nullptr);

	WasmEffect effect(nullptr, nullptr);
	QCOMPARE(effect.nodeName(), QString("effect"));
	QVERIFY(effect.controls() != nullptr);
	QCOMPARE(effect.controls()->nodeName(), QString("wasmeffectcontrols"));
	QCOMPARE(effect.controls()->controlCount(), 8);
	QCOMPARE(effect.modulePath(), QString());
	QCOMPARE(effect.latencyFrames(), 0);
	QVERIFY(!effect.worker().isReady());
	QVERIFY(effect.worker().state() == WasmWorker::State::Idle);
	QVERIFY(!effect.isModuleCorrupted());

	qInfo("P1 registration: descriptor name=%s type=Effect, nodeName=%s, "
		"controls=%s (%d params)",
		wasm_effect_plugin_descriptor.name,
		qPrintable(effect.nodeName()),
		qPrintable(effect.controls()->nodeName()),
		effect.controls()->controlCount());
}

void WasmSandboxTest::p2_effectSavesAndReloadsModuleAndParameters()
{
	const QString module = modulePath("gain");
	WasmEffect saved(nullptr, nullptr);
	QString error;
	QVERIFY2(saved.loadModule(module, &error), qPrintable(error));
	QVERIFY(saved.worker().isReady());
	// Drive the parameters the way the UI does: through the model, which is
	// what saveSettings() serialises (setModuleParam() only pushes to the DSP).
	saved.controls()->paramModel(0)->setValue(0.125f);
	saved.controls()->paramModel(3)->setValue(0.75f);
	saved.controls()->paramModel(7)->setValue(0.25f);

	// Save exactly like EffectChain::saveSettings does: Effect::saveSettings
	// writes the effect's own attributes and appends
	// <wasmeffectcontrols module=...> with one <param index= value=/> per knob.
	QDomDocument doc;
	QDomElement element = doc.createElement("effect");
	element.setAttribute("name", "wasm_effect");
	doc.appendChild(element);
	saved.saveSettings(doc, element);
	const QString xml = doc.toString();
	qInfo().noquote() << "P2 save: project fragment written by saveSettings:\n" + xml;

	// Reopen: a fresh instance loads the element, as when a project is opened.
	WasmEffect reloaded(nullptr, nullptr);
	QDomElement savedElement = doc.documentElement();
	reloaded.loadSettings(savedElement);

	QCOMPARE(reloaded.modulePath(), module);
	QVERIFY(reloaded.worker().isReady());
	for (int i = 0; i < reloaded.controls()->controlCount(); ++i)
	{
		QCOMPARE(reloaded.controls()->paramModel(i)->value(),
			saved.controls()->paramModel(i)->value());
	}

	// The reloaded instance really runs the restored module with the restored
	// parameter: block 2 carries the previous block scaled by 0.125.
	AudioBuffer buffer(48, DEFAULT_CHANNELS);
	buffer.allocateInterleavedBuffer();
	for (f_cnt_t f = 0; f < 48; ++f)
	{
		buffer.interleavedBuffer()[f][0] = 1.0f;
		buffer.interleavedBuffer()[f][1] = 1.0f;
	}
	buffer.assumeNonSilent(0);
	buffer.assumeNonSilent(1);
	QVERIFY(reloaded.processAudioBuffer(buffer));
	QCOMPARE(buffer.interleavedBuffer()[0][0], 1.0f);
	QVERIFY(reloaded.worker().waitForIdle(5000));
	QVERIFY(reloaded.processAudioBuffer(buffer));
	QCOMPARE(buffer.interleavedBuffer()[0][0], 0.125f);
	qInfo("P2 round trip: module=%s param0=%.3f param3=%.3f param7=%.3f, "
		"rendered block2 out[0]=%.4f",
		qPrintable(reloaded.modulePath()),
		static_cast<double>(reloaded.controls()->paramModel(0)->value()),
		static_cast<double>(reloaded.controls()->paramModel(3)->value()),
		static_cast<double>(reloaded.controls()->paramModel(7)->value()),
		static_cast<double>(buffer.interleavedBuffer()[0][0]));

	// Backward compatible: a project saved before WasmEffect existed has no
	// <wasmeffectcontrols> child at all; defaults must survive untouched.
	QDomDocument legacyDoc;
	QDomElement legacyElement = legacyDoc.createElement("effect");
	legacyDoc.appendChild(legacyElement);
	WasmEffect legacy(nullptr, nullptr);
	legacy.loadSettings(legacyElement);
	QCOMPARE(legacy.modulePath(), QString());
	QVERIFY(!legacy.worker().isReady());
	QCOMPARE(legacy.controls()->paramModel(0)->value(), 0.5f);

	// Backward compatible: an older element with only a subset of parameters
	// keeps defaults for the missing ones.
	QDomDocument partialDoc;
	QDomElement partialElement = partialDoc.createElement("effect");
	partialDoc.appendChild(partialElement);
	QDomElement controlsElement = partialDoc.createElement("wasmeffectcontrols");
	controlsElement.setAttribute("module", module);
	QDomElement paramElement = partialDoc.createElement("param");
	paramElement.setAttribute("index", 0);
	paramElement.setAttribute("value", QString::number(0.75));
	controlsElement.appendChild(paramElement);
	partialElement.appendChild(controlsElement);
	WasmEffect partial(nullptr, nullptr);
	partial.loadSettings(partialElement);
	QCOMPARE(partial.modulePath(), module);
	QCOMPARE(partial.controls()->paramModel(0)->value(), 0.75f);
	QCOMPARE(partial.controls()->paramModel(1)->value(), 0.5f);
	QVERIFY(partial.worker().isReady());
	qInfo("P2 backward compatibility: empty element -> module \"%s\", "
		"partial element -> param0=%.3f param1=%.3f (default)",
		qPrintable(legacy.modulePath()),
		static_cast<double>(partial.controls()->paramModel(0)->value()),
		static_cast<double>(partial.controls()->paramModel(1)->value()));
}

void WasmSandboxTest::p3_moduleLatencyIsApplied()
{
	constexpr std::uint32_t kFrames = 48;
	constexpr int kModuleLatency = 64;
	constexpr int kTotalLatency = kModuleLatency + static_cast<int>(kFrames);
	constexpr int kBlocks = 8;

	// The effect's *reported* latency is expressed in host periods - the engine
	// hands effects exactly framesPerPeriod() frames - while this test drives
	// 48-frame blocks by hand so the impulse arithmetic stays exact. The two
	// figures therefore differ here; in the engine they are the same number.
	const int kReportedLatency =
		kModuleLatency + static_cast<int>(Engine::audioEngine()->framesPerPeriod());

	// Phase 1: the module keeps running. An impulse fed in block 0 must come
	// out exactly kModuleLatency + one pipeline block later.
	{
		WasmEffect effect(nullptr, nullptr);
		QString error;
		QVERIFY2(effect.loadModule(modulePath("latency"), &error), qPrintable(error));
		QVERIFY(effect.worker().isReady());
		QCOMPARE(effect.worker().declaredLatency(), kModuleLatency);

		std::vector<float> out;
		out.reserve(kBlocks * kFrames);
		AudioBuffer buffer(kFrames, DEFAULT_CHANNELS);
		buffer.allocateInterleavedBuffer();
		for (int b = 0; b < kBlocks; ++b)
		{
			for (std::uint32_t f = 0; f < kFrames; ++f)
			{
				const float in = (b == 0 && f == 0) ? 1.0f : 0.0f;
				buffer.interleavedBuffer()[f][0] = in;
				buffer.interleavedBuffer()[f][1] = in;
			}
			buffer.assumeNonSilent(0);
			buffer.assumeNonSilent(1);
			QVERIFY(effect.processAudioBuffer(buffer));
			// Lockstep: collect() runs before the next submit(), so the
			// pipeline delay is exactly one block (deterministic by design).
			QVERIFY(effect.worker().waitForIdle(5000));
			for (std::uint32_t f = 0; f < kFrames; ++f)
			{
				out.push_back(buffer.interleavedBuffer()[f][0]);
			}
		}
		int impulseAt = -1;
		for (std::size_t i = 0; i < out.size(); ++i)
		{
			if (std::fabs(out[i]) > 0.5f) { impulseAt = static_cast<int>(i); break; }
		}
		qInfo("P3 latency: module declares %d frames; impulse at input frame 0 "
			"appears at output frame %d (expected %d = latency + 1 block of %u); "
			"reported effect latency %d frames (%d + one host period of %d)",
			kModuleLatency, impulseAt, kTotalLatency, kFrames,
			effect.latencyFrames(), kModuleLatency,
			static_cast<int>(Engine::audioEngine()->framesPerPeriod()));
		QCOMPARE(impulseAt, kTotalLatency);
		for (int i = 0; i < impulseAt; ++i) { QCOMPARE(out[i], 0.0f); }
		QCOMPARE(effect.latencyFrames(), kReportedLatency);
		QVERIFY(!effect.isModuleCorrupted());
	}

	// Phase 2: the module traps on its fourth call. The dry path must keep the
	// same latency, so an impulse before and an impulse after the quarantine
	// land at the same offset.
	{
		WasmEffect effect(nullptr, nullptr);
		QString error;
		QVERIFY2(effect.loadModule(modulePath("latency_trap"), &error), qPrintable(error));
		QVERIFY(effect.worker().isReady());
		QCOMPARE(effect.worker().declaredLatency(), kModuleLatency);

		std::vector<float> out;
		out.reserve(kBlocks * kFrames);
		AudioBuffer buffer(kFrames, DEFAULT_CHANNELS);
		buffer.allocateInterleavedBuffer();
		for (int b = 0; b < kBlocks; ++b)
		{
			for (std::uint32_t f = 0; f < kFrames; ++f)
			{
				// impulse in block 0 (module path) and block 5 (dry path)
				const float in = ((b == 0 || b == 5) && f == 0) ? 1.0f : 0.0f;
				buffer.interleavedBuffer()[f][0] = in;
				buffer.interleavedBuffer()[f][1] = in;
			}
			buffer.assumeNonSilent(0);
			buffer.assumeNonSilent(1);
			QVERIFY(effect.processAudioBuffer(buffer));
			QVERIFY(effect.worker().waitForIdle(5000));
			for (std::uint32_t f = 0; f < kFrames; ++f)
			{
				out.push_back(buffer.interleavedBuffer()[f][0]);
			}
		}
		QVERIFY(effect.isModuleCorrupted());
		QVERIFY(effect.worker().trappedBlocks() >= std::uint64_t{1});

		int firstImpulse = -1;
		int secondImpulse = -1;
		for (std::size_t i = 0; i < out.size(); ++i)
		{
			if (std::fabs(out[i]) > 0.5f)
			{
				if (firstImpulse < 0) { firstImpulse = static_cast<int>(i); }
				else { secondImpulse = static_cast<int>(i); }
			}
		}
		qInfo("P3 latency after trap: module impulse at %d (expected %d), "
			"dry-path impulse at %d (expected %d), corrupted=%d trapped=%llu",
			firstImpulse, kTotalLatency, secondImpulse,
			static_cast<int>(5 * kFrames) + kTotalLatency,
			effect.isModuleCorrupted() ? 1 : 0,
			static_cast<unsigned long long>(effect.worker().trappedBlocks()));
		QCOMPARE(firstImpulse, kTotalLatency);
		QCOMPARE(secondImpulse, static_cast<int>(5 * kFrames) + kTotalLatency);
		QCOMPARE(effect.latencyFrames(), kReportedLatency);
	}
}

void WasmSandboxTest::p4_sampleRateChangeReinstantiatesModule()
{
	constexpr std::uint32_t kFrames = 48;
	WasmWorker worker;
	std::string error;
	QVERIFY2(worker.start(modulePath("latency").toStdString(), error),
		qPrintable(QString::fromStdString("start: " + error)));
	QVERIFY(worker.isReady());
	QCOMPARE(worker.declaredLatency(), 64);
	QCOMPARE(worker.reinstantiatedModules(), std::uint64_t{0});

	std::vector<SampleFrame> block(kFrames, SampleFrame{0.0f, 0.0f});
	std::vector<SampleFrame> out(kFrames, SampleFrame{0.0f, 0.0f});

	// Block 1 at 44100: impulse goes into the module's 64-slot ring buffer.
	block[0] = SampleFrame{1.0f, 1.0f};
	QVERIFY(worker.submit(block.data(), kFrames, 44100.0f));
	QVERIFY(worker.waitForIdle(5000));
	QVERIFY(worker.collect(out.data(), kFrames));
	QCOMPARE(out[0][0], 0.0f);
	QCOMPARE(worker.reinstantiatedModules(), std::uint64_t{0});

	// Block 2 at the same rate: the impulse is still in the ring and must
	// emerge 64 frames after it was written (64 - 48 = frame 16).
	QVERIFY(worker.submit(block.data(), kFrames, 44100.0f));
	QVERIFY(worker.waitForIdle(5000));
	QVERIFY(worker.collect(out.data(), kFrames));
	QCOMPARE(out[16][0], 1.0f);
	QCOMPARE(worker.reinstantiatedModules(), std::uint64_t{0});

	// Now the host switches to 48000 Hz. The module must be re-instantiated:
	// the stale ring content (the impulse would otherwise surface again) must
	// be gone, and the counter must record exactly one reload.
	QVERIFY(worker.submit(block.data(), kFrames, 48000.0f));
	QVERIFY(worker.waitForIdle(5000));
	QVERIFY(worker.collect(out.data(), kFrames));
	QCOMPARE(worker.reinstantiatedModules(), std::uint64_t{1});
	QCOMPARE(worker.declaredLatency(), 64);
	QCOMPARE(worker.declaredChannels(), 1);
	for (std::uint32_t f = 0; f < kFrames; ++f)
	{
		QCOMPARE(out[f][0], 0.0f);
	}

	// A stable rate must not re-instantiate on every block.
	QVERIFY(worker.submit(block.data(), kFrames, 48000.0f));
	QVERIFY(worker.waitForIdle(5000));
	QVERIFY(worker.collect(out.data(), kFrames));
	QCOMPARE(worker.reinstantiatedModules(), std::uint64_t{1});
	QCOMPARE(worker.processedBlocks(), std::uint64_t{4});
	qInfo("P4 sample rate: 44100 -> 44100 (0 reloads) -> 48000 (1 reload, "
		"ring cleared) -> 48000 (still 1 reload); processed=%llu",
		static_cast<unsigned long long>(worker.processedBlocks()));
}

// ---------------------------------------------------------------------------
// Task #591: headless plugin discovery - the plugin must be found and loaded
// through PluginFactory/Plugin::instantiate, exactly as a user's LMMS does at
// startup, not merely by directly constructing the C++ class.
// ---------------------------------------------------------------------------

void WasmSandboxTest::p5_pluginFactoryDiscoversPlugin()
{
	// libwasm_effect.so is the real plugin module the build produces. This test
	// binary does not link it (the plugin sources are compiled in directly), so
	// discovery here exercises the loader path a shipped LMMS would take.
	const QDir pluginDir(QCoreApplication::applicationDirPath() + "/../plugins");
	const QString moduleFile = pluginDir.absoluteFilePath("libwasm_effect.so");
	QVERIFY2(QFileInfo::exists(moduleFile), qPrintable(moduleFile));

	// Search a directory that holds only our module: the build tree contains
	// every other LMMS plugin too, which discovery would otherwise dlopen.
	QTemporaryDir isolatedDir;
	QVERIFY(isolatedDir.isValid());
	QVERIFY(QFile::link(moduleFile, isolatedDir.filePath("libwasm_effect.so")));

	PluginFactory* factory = getPluginFactory();
	QDir::setSearchPaths("plugins", QStringList{isolatedDir.path()});
	factory->discoverPlugins();

	const PluginFactory::PluginInfo info = factory->pluginInfo("wasm_effect");
	QVERIFY2(!info.isNull(), qPrintable(factory->errorString("wasm_effect")));
	QVERIFY(info.library->isLoaded());
	QVERIFY(info.descriptor != nullptr);
	QCOMPARE(QString::fromUtf8(info.descriptor->name), QStringLiteral("wasm_effect"));
	QVERIFY(info.descriptor->type == Plugin::Type::Effect);

	// Plugin::instantiate() is what the engine calls when a project references
	// the plugin: it resolves lmms_plugin_main from the loaded .so.
	Plugin* plugin = Plugin::instantiate("wasm_effect", nullptr, nullptr);
	auto* effect = dynamic_cast<WasmEffect*>(plugin);
	QVERIFY2(effect != nullptr,
		"Plugin::instantiate() did not return a WasmEffect - no plugin was loaded");
	QCOMPARE(effect->controls()->nodeName(), QStringLiteral("wasmeffectcontrols"));
	QCOMPARE(effect->controls()->controlCount(), 8);
	qInfo("P5 discovery: PluginFactory found \"%s\" in %s (library loaded=%d), "
		"descriptor \"%s\" type=Effect; Plugin::instantiate -> %s with %d params",
		qPrintable(info.name()), qPrintable(info.file.absoluteFilePath()),
		info.library->isLoaded() ? 1 : 0, info.descriptor->name,
		qPrintable(effect->nodeName()), effect->controls()->controlCount());
	delete plugin;
}

// ---------------------------------------------------------------------------
// Mixer audit C1b (#605): the PDC graph reads EffectChain::latencyFrames(),
// the cache refreshed by EffectChain::refreshLatency(). WasmEffect reported
// its pipeline delay as "module latency + the last block processImpl() saw",
// which is 0 until the audio thread has run a block, and nothing refreshed
// the cache when a module was loaded. A graph aligned against a Wasm effect
// was therefore off by exactly one host period until some unrelated change
// refreshed the cache - a comb whose first notch sits near fs / (2 * fpp).
// ---------------------------------------------------------------------------

void WasmSandboxTest::p6_moduleLoadRefreshesTheChainLatencyCache()
{
	constexpr int kModuleLatency = 64;
	const int periodFrames = static_cast<int>(Engine::audioEngine()->framesPerPeriod());
	const int kTrueLatency = kModuleLatency + periodFrames;

	EffectChain chain{nullptr};
	auto* effect = new WasmEffect(&chain, nullptr);
	chain.appendEffect(effect);
	QCOMPARE(chain.latencyFrames(), 0); // no module loaded yet

	QString error;
	QVERIFY2(effect->loadModule(modulePath("latency"), &error), qPrintable(error));
	QVERIFY(effect->worker().isReady());
	QCOMPARE(effect->worker().declaredLatency(), kModuleLatency);

	// The PDC graph reads the cache before any audio has run; the load must
	// have refreshed it already, and the effect's own report must not depend
	// on whether processImpl() has seen a block yet.
	const int reportedAfterLoad = effect->latencyFrames();
	const int cachedAfterLoad = chain.latencyFrames();

	// One processed block: a host period is a property of the engine, not of
	// how many blocks the audio thread has rendered, so neither figure may
	// move.
	AudioBuffer buffer(periodFrames, DEFAULT_CHANNELS);
	buffer.allocateInterleavedBuffer();
	for (f_cnt_t f = 0; f < static_cast<f_cnt_t>(periodFrames); ++f)
	{
		buffer.interleavedBuffer()[f][0] = 1.0f;
		buffer.interleavedBuffer()[f][1] = 1.0f;
	}
	buffer.assumeNonSilent(0);
	buffer.assumeNonSilent(1);
	QVERIFY(effect->processAudioBuffer(buffer));

	const int reportedAfterBlock = effect->latencyFrames();
	const int cachedAfterBlock = chain.latencyFrames();

	qInfo("C1b latency: module=%d host_period=%d true=%d | after load: effect=%d chain=%d | "
		"after one processed block: effect=%d chain=%d",
		kModuleLatency, periodFrames, kTrueLatency,
		reportedAfterLoad, cachedAfterLoad, reportedAfterBlock, cachedAfterBlock);

	QCOMPARE(reportedAfterLoad, kTrueLatency);
	QCOMPARE(cachedAfterLoad, kTrueLatency);
	QCOMPARE(reportedAfterBlock, kTrueLatency);
	QCOMPARE(cachedAfterBlock, kTrueLatency);
}

// ---------------------------------------------------------------------------
// Cluster new-p8-250: replacing a loaded module must not take the old
// module's latency compensation away while the replacement loads.
//
// startWorker() stops the worker before the replacement is hosted, and
// WasmWorker::stop() clears the declared latency with it. While the new
// module compiled, the effect therefore reported no latency at all and
// passed the audio through, while the owning chain's PDC cache still held
// the old figure - so this effect's audio sat 64 frames plus one host
// period ahead of everything else in the project, exactly as long as the
// load took.
//
// The load is held in the worker's test seam, so the Loading state is
// observed rather than raced for: no sleeping, no polling for a state that
// may already have passed.
// ---------------------------------------------------------------------------

void WasmSandboxTest::p7_reloadKeepsLatencyCompensationWhileLoading()
{
	constexpr int kModuleLatency = 64;
	const int periodFrames = static_cast<int>(Engine::audioEngine()->framesPerPeriod());
	const int kTrueLatency = kModuleLatency + periodFrames;

	EffectChain chain{nullptr};
	auto* effect = new WasmEffect(&chain, nullptr);
	chain.appendEffect(effect);
	QString error;
	QVERIFY2(effect->loadModule(modulePath("latency"), &error), qPrintable(error));
	QCOMPARE(effect->latencyFrames(), kTrueLatency);
	QCOMPARE(chain.latencyFrames(), kTrueLatency);

	// The replacement declares no latency of its own, so once it is loaded the
	// effect reports just the host pipeline period.
	const QString replacement = modulePath("gain");

	ModuleLoadGate gate;
	bool loaded = false;
	QString loadError;
	std::thread loader([&]
	{
		loaded = effect->loadModule(replacement, &loadError);
	});

	// The lane is now holding the load: the worker is Loading and the
	// replacement has not been compiled yet.
	const bool held = gate.waitUntilHeld(10000);
	const auto stateWhileLoading = effect->worker().state();
	const int reportedWhileLoading = effect->latencyFrames();
	const int cachedWhileLoading = chain.latencyFrames();

	// The dry path has to stay aligned with the reported latency: the
	// impulse may not come out while the module is not running.
	AudioBuffer buffer(periodFrames, DEFAULT_CHANNELS);
	buffer.allocateInterleavedBuffer();
	for (int f = 0; f < periodFrames; ++f)
	{
		buffer.interleavedBuffer()[f][0] = 1.0f;
		buffer.interleavedBuffer()[f][1] = 1.0f;
	}
	buffer.assumeNonSilent(0);
	buffer.assumeNonSilent(1);
	const bool processed = effect->processAudioBuffer(buffer);
	const float firstOutput = buffer.interleavedBuffer()[0][0];

	gate.release();
	loader.join();

	QVERIFY2(held, "the replacement never reached the worker's load seam");
	QVERIFY(stateWhileLoading == WasmWorker::State::Loading);
	QVERIFY2(loaded, qPrintable(loadError));
	// The compensation the running module declared is still in force, and the
	// chain's PDC cache still agrees with it.
	QCOMPARE(reportedWhileLoading, kTrueLatency);
	QCOMPARE(cachedWhileLoading, kTrueLatency);
	QVERIFY(processed);
	QCOMPARE(firstOutput, 0.0f);

	// The replacement resolved: it declares no latency of its own, but a ready
	// module still goes through the host pipeline, so the figure is the period -
	// and the chain's cache follows it.
	QCOMPARE(effect->worker().declaredLatency(), 0);
	QCOMPARE(effect->latencyFrames(), periodFrames);
	QCOMPARE(chain.latencyFrames(), periodFrames);

	qInfo("P7 reload: while the replacement loaded the effect reported %d "
		"frames and the chain %d (expected %d = %d module + %d host period); "
		"after it resolved: effect=%d chain=%d",
		reportedWhileLoading, cachedWhileLoading, kTrueLatency, kModuleLatency,
		periodFrames, effect->latencyFrames(), chain.latencyFrames());
}

// ---------------------------------------------------------------------------
// cluster new-p14-379: a refused module load says why
//
// The controls model keeps the reason of a failed load in m_error, but the
// status line the dialog shows was built from the worker's state alone: after
// a refused load the user saw "no module loaded" (or "ready", for the module
// that kept running) and never learned why the module they picked was
// refused. The reason must appear in the status text, and a later successful
// load must clear it again.
//
// The failure is produced by a file that is not a wasm module at all, so the
// load is refused by the host's own checks: no timing, no thread and no race
// is involved.
// ---------------------------------------------------------------------------

void WasmSandboxTest::p8_failedModuleLoadIsReportedInTheStatusText()
{
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QString broken = dir.filePath("not-a-module.wasm");
	QFile brokenFile(broken);
	QVERIFY(brokenFile.open(QIODevice::WriteOnly));
	brokenFile.write("this is not a wasm module");
	brokenFile.close();

	// Nothing loaded yet: the status line has to carry the reason.
	WasmEffect empty(nullptr, nullptr);
	auto* emptyControls = empty.controls();
	QVERIFY(!emptyControls->loadModule(broken));
	const QString emptyError = emptyControls->lastError();
	QVERIFY2(!emptyError.isEmpty(), "a refused load must record why it was refused");
	const QString emptyStatus = emptyControls->statusText();
	QVERIFY2(emptyStatus.contains(emptyError),
		qPrintable("the status line hides the load failure: \"" + emptyStatus
			+ "\" does not contain \"" + emptyError + "\""));

	// A module is running: the refused load leaves it running (all or
	// nothing), and the status line has to say both - the module still runs
	// AND the new one was refused.
	WasmEffect running(nullptr, nullptr);
	auto* runningControls = running.controls();
	QVERIFY2(runningControls->loadModule(modulePath("gain")), "the gain module must load");
	QVERIFY(runningControls->lastError().isEmpty());
	QCOMPARE(runningControls->statusText().contains("ready"), true);
	QVERIFY(!runningControls->loadModule(broken));
	QCOMPARE(running.modulePath(), modulePath("gain"));
	const QString runningError = runningControls->lastError();
	QVERIFY(!runningError.isEmpty());
	const QString runningStatus = runningControls->statusText();
	QVERIFY2(runningStatus.contains(runningError),
		qPrintable("the status line hides the load failure: \"" + runningStatus
			+ "\" does not contain \"" + runningError + "\""));
	QVERIFY2(runningStatus.contains("ready"),
		qPrintable("the status line must still report the module that runs: \""
			+ runningStatus + "\""));

	// A load that succeeds clears the reason again.
	QVERIFY2(runningControls->loadModule(modulePath("gain")), "the gain module must load");
	QVERIFY(runningControls->lastError().isEmpty());
	QVERIFY2(!runningControls->statusText().contains(runningError),
		qPrintable("the status line still shows the old failure: \""
			+ runningControls->statusText() + "\""));

	qInfo("P8 refused load: empty -> \"%s\"; with a module running -> \"%s\"; "
		"after a successful load -> \"%s\"",
		qPrintable(emptyStatus), qPrintable(runningStatus),
		qPrintable(runningControls->statusText()));
}

// ---------------------------------------------------------------------------
// Cluster 5444: WasmEffect::loadModule("") unloads the module - a completed
// operation - but returned false, so WasmEffectControls::loadModule() took the
// failure branch and set "Failed to load " after the unload had happened.
//
// The regression drives the caller the finding names, and then the effect
// directly with a stale error string: an unload must report success, clear the
// error and leave the effect in its unloaded state.
// ---------------------------------------------------------------------------

void WasmSandboxTest::p8_emptyPathUnloadReportsSuccess()
{
	WasmEffect effect(nullptr, nullptr);
	QString error;
	QVERIFY2(effect.loadModule(modulePath("latency"), &error), qPrintable(error));
	QCOMPARE(effect.worker().declaredLatency(), 64);
	QVERIFY(effect.isModuleLoaded());
	QVERIFY(effect.worker().isReady());

	// The caller from the finding: the controls layer treats a false return as
	// a failed load and records a bogus error.
	QVERIFY2(effect.controls()->loadModule(QString()),
		qPrintable(effect.controls()->lastError()));
	QCOMPARE(effect.controls()->lastError(), QString());
	QCOMPARE(effect.modulePath(), QString());
	QCOMPARE(effect.controls()->modulePath(), QString());
	QVERIFY(!effect.isModuleLoaded());
	QVERIFY(!effect.worker().isReady());
	QCOMPARE(effect.latencyFrames(), 0);

	// The effect's own contract: a completed unload returns true and clears
	// the caller's error string, exactly as a completed load does.
	error = QStringLiteral("stale error");
	QVERIFY(effect.loadModule(QString(), &error));
	QCOMPARE(error, QString());

	// Unloading an already unloaded effect is still a successful operation.
	QVERIFY(effect.controls()->loadModule(QString()));
	QCOMPARE(effect.controls()->lastError(), QString());

	qInfo("P8 unload: controls unload returned success, module path empty, "
		"worker idle, latency 0");
}

// ---------------------------------------------------------------------------
// Cluster new-p8-249: a worker backlog made the effect's actual latency vary.
//
// WasmEffect::processImpl() collected the oldest completed block every call
// and submitted a new one unconditionally, while latencyFrames() reports a
// FIXED one-block pipeline delay. When a module took longer than one call to
// process, the effect first delivered the delayed dry signal, then played an
// older queued module block - audio the dry path had already delivered, at a
// call it did not belong to - so the output timing shifted and could repeat.
//
// The regression holds one block in the worker's per-block test seam, so the
// held block deterministically misses the call it was due in (a module slower
// than one audio period, without racing the lane), then lets it go. What the
// effect owes every call is fixed by the contract: either the module's result
// for the block submitted in the PREVIOUS call, or the dry signal of that
// position - never an older block's result.
// ---------------------------------------------------------------------------

void WasmSandboxTest::p9_lateWorkerResultIsDroppedNotDisplaced()
{
	constexpr f_cnt_t frames = 48;
	// Odd multiples of 0.25, so a module result (0.5 * marker) can never be
	// mistaken for another call's dry marker.
	const auto marker = [](int block) { return (2 * block + 1) * 0.25f; };

	WasmEffect effect(nullptr, nullptr);
	QString error;
	QVERIFY2(effect.loadModule(modulePath("gain"), &error), qPrintable(error));
	QVERIFY(effect.worker().isReady());
	QCOMPARE(effect.worker().declaredLatency(), 0);
	// The gain module: out = param(0) * in, so a delivered result is exactly
	// half its block's marker.
	effect.setModuleParam(0, 0.5f);

	AudioBuffer buffer{frames, DEFAULT_CHANNELS};
	buffer.allocateInterleavedBuffer();
	const auto drive = [&](int block)
	{
		for (f_cnt_t f = 0; f < frames; ++f)
		{
			buffer.interleavedBuffer()[f][0] = marker(block);
			buffer.interleavedBuffer()[f][1] = marker(block);
		}
		buffer.assumeNonSilent(0);
		buffer.assumeNonSilent(1);
		QVERIFY(effect.processAudioBuffer(buffer));
	};

	// Call 0 submits block 0; the lane reaches the per-block seam and is held
	// there, so block 0 cannot be finished for the calls that follow.
	BlockProcessGate gate;
	drive(0);
	QVERIFY2(gate.waitUntilHeld(10000), "the lane never reached the held block");

	// Calls 1 and 2 fall due while the module is behind: nothing is ready, so
	// the dry signal holds each call's own position.
	drive(1);
	QCOMPARE(buffer.interleavedBuffer()[0][0], marker(1));
	QCOMPARE(buffer.interleavedBuffer()[frames - 1][1], marker(1));
	drive(2);
	QCOMPARE(buffer.interleavedBuffer()[0][0], marker(2));

	// The held block finishes only now - after the call it was due in. Its
	// result belongs to call 1's position, which call 1 already delivered dry.
	gate.release();
	QVERIFY(effect.worker().waitForIdle(5000));

	// Call 3: the late result must NOT be inserted here. It is dropped, and
	// the dry signal holds call 3's own position.
	drive(3);
	QCOMPARE(buffer.interleavedBuffer()[0][0], marker(3));
	QCOMPARE(buffer.interleavedBuffer()[frames - 1][1], marker(3));
	// The pipeline has room again, so call 3's block is submitted and the
	// effect is back to its one-block pipeline.
	QVERIFY(effect.worker().waitForIdle(5000));

	// Call 4: block 3's result is due exactly now - delivered on time.
	drive(4);
	QCOMPARE(buffer.interleavedBuffer()[0][0], 0.5f * marker(3));
	QCOMPARE(buffer.interleavedBuffer()[frames - 1][1], 0.5f * marker(3));
	QVERIFY(effect.worker().waitForIdle(5000));

	// Call 5: steady state - the previous call's result, on time again.
	drive(5);
	QCOMPARE(buffer.interleavedBuffer()[0][0], 0.5f * marker(4));
	QCOMPARE(buffer.interleavedBuffer()[0][1], 0.5f * marker(4));

	// The fix works by ordering, not by refusing blocks: nothing was dropped
	// at submit, and the module kept running throughout.
	QCOMPARE(effect.worker().droppedBlocks(), std::uint64_t{0});
	QVERIFY(effect.worker().isReady());
	QVERIFY(!effect.isModuleCorrupted());
	QVERIFY(effect.worker().waitForIdle(5000));

	qInfo("P9 late result: calls 1-3 held their positions dry "
		"(%.3f, %.3f, %.3f); the late block was dropped, not played at call 3; "
		"call 4 delivered block 3 on time (%.3f) and call 5 block 4 (%.3f); "
		"submitted=%llu collected=%llu dropped=%llu",
		static_cast<double>(marker(1)), static_cast<double>(marker(2)),
		static_cast<double>(marker(3)),
		static_cast<double>(0.5f * marker(3)),
		static_cast<double>(0.5f * marker(4)),
		static_cast<unsigned long long>(effect.worker().submittedBlocks()),
		static_cast<unsigned long long>(effect.worker().collectedBlocks()),
		static_cast<unsigned long long>(effect.worker().droppedBlocks()));
}

// ---------------------------------------------------------------------------
// Cluster 5439: a ready module that declares no latency still goes through the
// collect-after-submit pipeline, so the effect delays the signal by one host
// period. latencyFrames() returned early when the module declared 0 latency,
// before the host period was added, so PDC aligned the rest of the project
// against a path that was one block late.
// ---------------------------------------------------------------------------

void WasmSandboxTest::p10_zeroLatencyModuleReportsTheHostPipelinePeriod()
{
	const int periodFrames = static_cast<int>(Engine::audioEngine()->framesPerPeriod());
	const auto frames = static_cast<f_cnt_t>(periodFrames);
	QVERIFY(frames > 0);

	EffectChain chain{nullptr};
	auto* effect = new WasmEffect(&chain, nullptr);
	chain.appendEffect(effect);
	// Nothing loaded passes the dry signal through undelayed: nothing is
	// reported, and the host period may not appear here.
	QCOMPARE(effect->latencyFrames(), 0);
	QCOMPARE(chain.latencyFrames(), 0);

	QString error;
	QVERIFY2(effect->loadModule(modulePath("gain"), &error), qPrintable(error));
	QVERIFY(effect->worker().isReady());
	QCOMPARE(effect->worker().declaredLatency(), 0);
	// The gain module computes out = param(0) * in, so a module result is
	// unmistakable next to a dry marker.
	effect->setModuleParam(0, 0.5f);

	const int reported = effect->latencyFrames();
	const int cached = chain.latencyFrames();
	qInfo("P10 zero latency: module declares 0, host period %d -> effect reports %d, chain %d",
		periodFrames, reported, cached);
	QCOMPARE(reported, periodFrames);
	QCOMPARE(cached, periodFrames);

	// The figure must describe the signal that actually comes out: one period
	// per call, one distinct marker per block, in lockstep with the worker.
	const auto marker = [](int block) { return (2 * block + 1) * 0.25f; };
	AudioBuffer buffer{frames, DEFAULT_CHANNELS};
	buffer.allocateInterleavedBuffer();
	std::vector<float> out;
	out.reserve(static_cast<std::size_t>(3) * static_cast<std::size_t>(periodFrames));
	for (int b = 0; b < 3; ++b)
	{
		for (f_cnt_t f = 0; f < frames; ++f)
		{
			buffer.interleavedBuffer()[f][0] = marker(b);
			buffer.interleavedBuffer()[f][1] = marker(b);
		}
		buffer.assumeNonSilent(0);
		buffer.assumeNonSilent(1);
		QVERIFY(effect->processAudioBuffer(buffer));
		QVERIFY(effect->worker().waitForIdle(5000));
		for (f_cnt_t f = 0; f < frames; ++f)
		{
			out.push_back(buffer.interleavedBuffer()[f][0]);
		}
	}
	// Call 0 has nothing to collect yet, so it carries its own dry block; every
	// later call carries the previous block through the module - the one-call
	// delay the report now names.
	QCOMPARE(out[0], marker(0));
	for (int b = 1; b < 3; ++b)
	{
		const auto first = static_cast<std::size_t>(b) * static_cast<std::size_t>(periodFrames);
		const auto last = first + static_cast<std::size_t>(periodFrames) - 1;
		QCOMPARE(out[first], 0.5f * marker(b - 1));
		QCOMPARE(out[last], 0.5f * marker(b - 1));
	}

	// The report is the engine's period, not a count of processed blocks, so
	// steady state may not move it.
	QCOMPARE(effect->latencyFrames(), periodFrames);
	QCOMPARE(chain.latencyFrames(), periodFrames);
}

// ---------------------------------------------------------------------------
// Cluster new-p17-201: a freshly loaded module starts with the model values.
//
// The worker's parameter atomics are value-initialised to zero, while the
// controls models default to 0.5. The controls copied their values into the
// worker only after WasmEffect::loadModule() had returned - and that returns
// as soon as the worker publishes State::Ready (WasmWorker::start waits for
// nothing else). A block the audio thread submitted in between was therefore
// processed by the module with every parameter at zero: the reference gain
// module (out = in * param(0)) silenced it.
//
// The check is taken in the worker's readiness seam, on the pool lane,
// immediately before it publishes State::Ready - the window the finding
// describes. It is deterministic: the loading thread waits for exactly that
// state store, so it cannot have pushed a parameter value yet, and no block
// can be submitted before it.
// ---------------------------------------------------------------------------

void WasmSandboxTest::p11_moduleStartsReadyWithTheModelParameters()
{
	WasmEffect effect(nullptr, nullptr);
	// Two values the models do not default to, so a worker left at its zero
	// initialisation cannot pass for a seeded one.
	effect.controls()->paramModel(0)->setValue(0.125f);
	effect.controls()->paramModel(3)->setValue(0.75f);

	ModuleReadyParamRecorder recorder(effect.worker());
	QVERIFY2(effect.controls()->loadModule(modulePath("gain")),
		qPrintable(effect.controls()->lastError()));
	QVERIFY2(recorder.reached(), "the lane never published a ready module");

	for (int i = 0; i < WasmEffectControls::paramCount; ++i)
	{
		QCOMPARE(recorder.paramAtReady(static_cast<std::uint32_t>(i)),
			effect.controls()->paramValue(i));
	}
	// The neutral module parameter the gain fixture documents (0.5) has to be
	// there too: the worker's zero must not stand in for a model default.
	QCOMPARE(recorder.paramAtReady(1), 0.5f);
	QVERIFY(effect.worker().isReady());

	qInfo("P11 seed: at readiness param0=%.3f param1=%.3f param3=%.3f "
		"(models: %.3f, %.3f, %.3f)",
		static_cast<double>(recorder.paramAtReady(0)),
		static_cast<double>(recorder.paramAtReady(1)),
		static_cast<double>(recorder.paramAtReady(3)),
		static_cast<double>(effect.controls()->paramValue(0)),
		static_cast<double>(effect.controls()->paramValue(1)),
		static_cast<double>(effect.controls()->paramValue(3)));
}

} // namespace lmms::wasm

QTEST_GUILESS_MAIN(lmms::wasm::WasmSandboxTest)

#include "WasmSandboxTest.moc"
