/*
 * WasmSandbox.h - crash-isolated wasmtime host for a single DSP module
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

#ifndef LMMS_WASM_SANDBOX_H
#define LMMS_WASM_SANDBOX_H

#include "lmms_export.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace lmms::wasm
{

//! Outcome of a call into a module. A trap is an expected, contained outcome:
//! the sandbox and the host process both stay alive.
struct CallResult
{
	enum class Status
	{
		Ok,    //!< returned normally
		Trap,  //!< the module trapped (unreachable, out-of-bounds, out of fuel)
		Error  //!< the embedder rejected the call (no export, bad arguments)
	};

	Status status = Status::Error;
	std::int32_t returnValue = 0;
	int trapCode = -1;
	std::string message;
	std::uint64_t fuelConsumed = 0;

	bool ok() const { return status == Status::Ok; }
	bool trapped() const { return status == Status::Trap; }
};

//! Owns one wasmtime engine/store/instance and the host import surface.
//!
//! The sandbox's Wasmtime operations are deliberately single-threaded: they
//! must only be used by the thread that owns it (the WasmWorker thread). The
//! bounded takeLog() snapshot is the exception and may run concurrently with
//! host_log. The audio thread never touches the sandbox; it communicates
//! through WasmWorker's lock-free queues.
// Exported from the host: the WasmEffect plugin (a separate .so) resolves
// these symbols at load time, exactly like Effect/PluginFactory.
class LMMS_EXPORT WasmSandbox
{
public:
	WasmSandbox();
	~WasmSandbox();

	WasmSandbox(const WasmSandbox&) = delete;
	WasmSandbox& operator=(const WasmSandbox&) = delete;

	//! Assemble a .wat text module into .wasm bytes. Uses the runtime's own
	//! wat2wasm so the build needs no extra tooling.
	static bool assembleWat(const std::string& wat, std::vector<std::uint8_t>& out, std::string& error);

	//! Read a module file into \p out, enforcing abi::maxModuleBytes. The size
	//! is checked before the buffer is allocated, and a failed allocation is
	//! reported through \p error instead of escaping the loader.
	static bool readModuleFile(const std::string& path, std::vector<std::uint8_t>& out,
		std::string& error);

	//! Compile and instantiate a module. Returns false and sets \p error on
	//! malformed input or failed instantiation; never aborts the process.
	bool loadModuleFile(const std::string& path, std::string& error);
	bool loadModuleBytes(const std::uint8_t* bytes, std::size_t size, std::string& error);

	//! Call process(in_ptr, out_ptr, frames, sample_rate). Offsets are byte
	//! offsets into the module's linear memory - the host never passes a host
	//! pointer into the sandbox.
	CallResult callProcess(std::uint32_t inOffset, std::uint32_t outOffset,
		std::uint32_t frames, float sampleRate);

	//! Call a zero-argument export returning i32 (G1 hello probe, diagnostics).
	CallResult callI32(const std::string& exportName);

	//! Call a zero-argument export returning nothing (host import probe).
	CallResult callVoid(const std::string& exportName);

	std::uint8_t* memoryData();
	std::size_t memorySize() const;
	bool writeMemory(std::uint32_t offset, const void* src, std::size_t bytes);
	bool readMemory(std::uint32_t offset, void* dst, std::size_t bytes);

	void setParam(std::uint32_t index, float value);
	float param(std::uint32_t index) const;
	void setTransportState(std::int32_t state);

	//! Bounded snapshot of the host_log() text the most recent call passed (empty if that
	//! call logged nothing, or if the snapshot is contended). The buffer is cleared before
	//! every call, so text from an earlier call is never returned.
	//! Concurrent host_log() never waits; it drops a log while this snapshot is copied.
	std::string takeLog();

	int declaredChannels() const;
	int declaredLatency() const;
	//! Whether the loaded module exports the DSP entry point. G1-style probe
	//! modules need not; WasmWorker refuses to start without it.
	bool hasProcess() const;
	void setFuelBudget(std::uint64_t fuel);
	std::uint64_t fuelBudget() const;

#ifdef LMMS_TESTING
	//! Test seam: lets a test substitute the host view of linear memory for one
	//! query, so the stale-pointer path after process() can be driven
	//! deterministically instead of depending on wasmtime moving its mapping.
	//! The hook receives the real view for a data or a size query and may
	//! replace either; production builds never call it.
	using MemoryViewTestHook = void (*)(void* context, bool dataQuery,
		std::uint8_t*& data, std::size_t& size);
	static void setMemoryViewTestHook(MemoryViewTestHook hook, void* context);
#endif

private:
	struct Impl;
	std::unique_ptr<Impl> m_impl;
};

namespace detail
{

//! process() may grow linear memory, invalidating the pointer held by the host.
//! Reacquire both the pointer and its size before the next host-side access.
template<class Sandbox>
bool refreshLinearMemoryAfterProcess(Sandbox& sandbox, std::uint8_t*& memory,
	std::size_t needed)
{
	memory = sandbox.memoryData();
	return memory != nullptr && sandbox.memorySize() >= needed;
}

template<class Sandbox>
CallResult callProcessAndRefreshMemory(Sandbox& sandbox, std::uint32_t inOffset,
	std::uint32_t outOffset, std::uint32_t frames, float sampleRate,
	std::uint8_t*& memory, std::size_t needed)
{
	CallResult result = sandbox.callProcess(inOffset, outOffset, frames, sampleRate);
	if (!refreshLinearMemoryAfterProcess(sandbox, memory, needed) && result.ok())
	{
		result.status = CallResult::Status::Error;
		result.message = "the module's linear memory no longer holds the requested block after process()";
	}
	return result;
}

} // namespace detail

} // namespace lmms::wasm

#endif // LMMS_WASM_SANDBOX_H
