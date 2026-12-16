/*
 * WasmSandboxHost.cpp - the sandbox a CONTROL CLIENT drives directly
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

#include "WasmSandboxHost.h"

#include <algorithm>
#include <cctype>
#include <cstdint>

namespace lmms::wasm
{

namespace
{

//! Read the whole of \p path through the same bounded reader the effect path
//! uses. An unreadable, oversized or empty file is an error: all three are
//! module problems the caller reports as a typed refusal, never a silent pass.
bool readWholeFile(const std::string& path, std::vector<std::uint8_t>& out,
	std::string& error)
{
	return WasmSandbox::readModuleFile(path, out, error);
}

/*! The bytes `loadModuleBytes` wants, for the format `formatOf` named.
 *
 * A `.wat` is text and goes through the runtime's own assembler
 * (WasmSandbox::assembleWat), which is why the build needs no wabt, cargo or
 * emscripten. A `.wasm` is already the encoding and is passed through as read.
 */
bool decodeModule(const std::string& path, const std::string& format,
	std::vector<std::uint8_t>& bytes, std::string& error)
{
	if (!readWholeFile(path, bytes, error)) { return false; }
	if (format != "wat") { return true; }

	const std::string text(bytes.begin(), bytes.end());
	std::vector<std::uint8_t> assembled;
	if (!WasmSandbox::assembleWat(text, assembled, error))
	{
		error = "assembling '" + path + "' failed: " + error;
		return false;
	}
	if (assembled.empty())
	{
		error = "assembling '" + path + "' produced no bytes";
		return false;
	}
	bytes.swap(assembled);
	return true;
}

//! Plane 0's samples for a block of \p frames: a short or empty vector is
//! zero-filled, and anything past \p frames is ignored. Bounded by `frames`,
//! so a long `input` array cannot make the block bigger than it was asked for.
std::vector<float> inputPlane(const std::vector<float>& input, std::uint32_t frames)
{
	std::vector<float> plane(frames, 0.0f);
	const std::size_t count = std::min<std::size_t>(input.size(), frames);
	std::copy(input.begin(), input.begin() + static_cast<std::ptrdiff_t>(count),
		plane.begin());
	return plane;
}

//! Byte offset of a plane's first sample, given the layout in ABI doc section 5.
std::uint32_t planeOffset(std::size_t index, std::size_t planeBytes)
{
	return static_cast<std::uint32_t>(index * planeBytes);
}

} // namespace

WasmSandboxHost& WasmSandboxHost::instance()
{
	static WasmSandboxHost host;
	return host;
}

std::string WasmSandboxHost::formatOf(const std::string& path)
{
	const std::string::size_type dot = path.find_last_of('.');
	if (dot == std::string::npos) { return {}; }

	std::string extension = path.substr(dot + 1);
	std::transform(extension.begin(), extension.end(), extension.begin(),
		[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	if (extension == "wat") { return std::string("wat"); }
	if (extension == "wasm") { return std::string("wasm"); }
	return {};
}

HostLoadOutcome WasmSandboxHost::load(const std::string& path,
	std::uint64_t fuelBudget)
{
	HostLoadOutcome outcome;
	outcome.format = formatOf(path);
	if (outcome.format.empty())
	{
		outcome.error = "'" + path + "' is neither a .wat nor a .wasm module";
		return outcome;
	}

	std::vector<std::uint8_t> bytes;
	if (!decodeModule(path, outcome.format, bytes, outcome.error)) { return outcome; }

	const std::uint64_t budget =
		fuelBudget == 0 ? abi::defaultFuelBudget : fuelBudget;

	// Compile and instantiate into a FRESH sandbox FIRST: a module that fails to
	// load must leave the running one alone. `wasm.load` is therefore atomic,
	// and the inverse a failed call never consumed stays the truth.
	auto candidate = std::make_shared<WasmSandbox>();
	// The requested budget must be in force BEFORE the module is instantiated:
	// instantiation runs the module's start function, and the sandbox primes
	// the store with the CONFIGURED budget for exactly that reason
	// (WasmSandbox::Impl::primeFuelBudget, src/wasm/WasmSandbox.cpp:271-279).
	// Setting it afterwards left the start function running under the default
	// budget, so a caller that asked for a small one was not confined at all.
	candidate->setFuelBudget(budget);
	if (!candidate->loadModuleBytes(bytes.data(), bytes.size(), outcome.error))
	{
		return outcome;
	}

	// Read the new module's quantities from the candidate while it is still
	// purely local: nothing here may read the hosted members, which a
	// concurrent operation could be replacing.
	outcome.ok = true;
	outcome.bytes = bytes.size();
	outcome.channels = candidate->declaredChannels();
	outcome.latency = candidate->declaredLatency();
	outcome.hasProcess = candidate->hasProcess();
	outcome.memoryBytes = candidate->memorySize();
	outcome.fuelBudget = budget;

	// Commit under m_mutex, but destroy the replaced sandbox outside it: a
	// process() in flight may still hold a snapshot of it (keeping it alive),
	// and destroying a store under the lock would stall every other caller.
	std::shared_ptr<WasmSandbox> replaced;
	{
		const std::lock_guard<std::mutex> lock(m_mutex);
		replaced = m_sandbox;
		m_sandbox = candidate;
		m_path = path;
		m_format = outcome.format;
		m_fuel = budget;
	}
	replaced.reset();
	return outcome;
}

bool WasmSandboxHost::unload()
{
	// As in load(): swap the hosted members under m_mutex, then drop the
	// last host reference outside it. A process() block in flight holds its
	// own snapshot, so the sandbox outlives this call until the block ends.
	std::shared_ptr<WasmSandbox> dropped;
	bool had = false;
	{
		const std::lock_guard<std::mutex> lock(m_mutex);
		dropped = m_sandbox;
		had = dropped != nullptr;
		m_sandbox.reset();
		m_path.clear();
		m_format.clear();
		m_fuel = abi::defaultFuelBudget;
	}
	dropped.reset();
	return had;
}

std::shared_ptr<WasmSandbox> WasmSandboxHost::snapshot() const
{
	const std::lock_guard<std::mutex> lock(m_mutex);
	return m_sandbox;
}

bool WasmSandboxHost::isLoaded() const
{
	return snapshot() != nullptr;
}

std::string WasmSandboxHost::modulePath() const
{
	const std::lock_guard<std::mutex> lock(m_mutex);
	return m_path;
}

std::string WasmSandboxHost::moduleFormat() const
{
	const std::lock_guard<std::mutex> lock(m_mutex);
	return m_format;
}

std::uint64_t WasmSandboxHost::fuelBudget() const
{
	const std::lock_guard<std::mutex> lock(m_mutex);
	return m_fuel;
}

int WasmSandboxHost::declaredChannels() const
{
	const std::shared_ptr<WasmSandbox> sandbox = snapshot();
	if (sandbox == nullptr) { return 1; }
	const std::lock_guard<std::mutex> lock(m_operationMutex);
	return sandbox->declaredChannels();
}

int WasmSandboxHost::declaredLatency() const
{
	const std::shared_ptr<WasmSandbox> sandbox = snapshot();
	if (sandbox == nullptr) { return 0; }
	const std::lock_guard<std::mutex> lock(m_operationMutex);
	return sandbox->declaredLatency();
}

bool WasmSandboxHost::hasProcess() const
{
	const std::shared_ptr<WasmSandbox> sandbox = snapshot();
	if (sandbox == nullptr) { return false; }
	const std::lock_guard<std::mutex> lock(m_operationMutex);
	return sandbox->hasProcess();
}

std::size_t WasmSandboxHost::memoryBytes() const
{
	const std::shared_ptr<WasmSandbox> sandbox = snapshot();
	if (sandbox == nullptr) { return 0; }
	const std::lock_guard<std::mutex> lock(m_operationMutex);
	return sandbox->memorySize();
}

bool WasmSandboxHost::setParam(std::uint32_t index, float value)
{
	const std::shared_ptr<WasmSandbox> sandbox = snapshot();
	if (sandbox == nullptr || index >= abi::maxParams) { return false; }
	const std::lock_guard<std::mutex> lock(m_operationMutex);
	sandbox->setParam(index, value);
	return true;
}

float WasmSandboxHost::param(std::uint32_t index) const
{
	const std::shared_ptr<WasmSandbox> sandbox = snapshot();
	if (sandbox == nullptr || index >= abi::maxParams) { return 0.0f; }
	const std::lock_guard<std::mutex> lock(m_operationMutex);
	return sandbox->param(index);
}

HostProcessOutcome WasmSandboxHost::process(std::uint32_t frames, float sampleRate,
	const std::vector<float>& input)
{
	HostProcessOutcome outcome;
	// The whole block runs on the sandbox this call started with. snapshot()
	// keeps it alive against a concurrent load()/unload(), the local is used
	// for every access below (never the hosted member, which may already
	// name a different module), and m_operationMutex keeps two operations
	// off the one single-threaded sandbox at once.
	const std::shared_ptr<WasmSandbox> sandbox = snapshot();
	if (sandbox == nullptr)
	{
		outcome.message = "no module is loaded";
		return outcome;
	}
	const std::lock_guard<std::mutex> operationLock(m_operationMutex);
	outcome.channels = sandbox->declaredChannels();
	if (!sandbox->hasProcess())
	{
		outcome.message = "the loaded module exports no process()";
		return outcome;
	}

	// ABI doc section 5: the block needs 2 * channels * planeBytes of linear
	// memory. The host refuses a block that does not fit rather than writing
	// past the module's memory, and says which quantity was short.
	const std::size_t planeBytes = static_cast<std::size_t>(frames) * sizeof(float);
	const std::size_t needed = 2u * static_cast<std::size_t>(outcome.channels) * planeBytes;
	if (sandbox->memorySize() < needed)
	{
		outcome.message = "the module's linear memory is too small for the block: '"
			+ std::to_string(needed) + "' bytes are needed and it exports '"
			+ std::to_string(sandbox->memorySize()) + "'";
		return outcome;
	}

	const std::vector<float> plane = inputPlane(input, frames);
	for (int channel = 0; channel < outcome.channels; ++channel)
	{
		const std::uint32_t in = planeOffset(static_cast<std::size_t>(channel), planeBytes);
		const std::uint32_t out = planeOffset(
			static_cast<std::size_t>(outcome.channels + channel), planeBytes);
		if (!sandbox->writeMemory(in, plane.data(), planeBytes))
		{
			outcome.message = "the module's linear memory refused a "
				+ std::to_string(frames) + "-frame input plane";
			return outcome;
		}

		const CallResult call = sandbox->callProcess(in, out, frames, sampleRate);
		outcome.status = call.status;
		outcome.returnValue = call.returnValue;
		outcome.trapCode = call.trapCode;
		outcome.message = call.message;
		outcome.fuelConsumed += call.fuelConsumed;
		++outcome.planesRun;
		if (!call.ok())
		{
			// A trap or an embedder rejection stops the block: the loop in
			// WasmWorker does the same and quarantines the module for it.
			outcome.log = sandbox->takeLog();
			return outcome;
		}
	}

	outcome.output.resize(frames);
	const std::uint32_t outBase = planeOffset(
		static_cast<std::size_t>(outcome.channels), planeBytes);
	if (!sandbox->readMemory(outBase, outcome.output.data(), planeBytes))
	{
		outcome.output.clear();
	}
	outcome.log = sandbox->takeLog();
	return outcome;
}

std::string WasmSandboxHost::takeLog()
{
	const std::shared_ptr<WasmSandbox> sandbox = snapshot();
	if (sandbox == nullptr) { return {}; }
	const std::lock_guard<std::mutex> lock(m_operationMutex);
	return sandbox->takeLog();
}

} // namespace lmms::wasm
