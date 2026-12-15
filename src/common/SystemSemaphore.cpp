/*
 * SystemSemaphore.cpp
 *
 * Copyright (c) 2024 Dominic Clark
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
 */

#include "SystemSemaphore.h"

#include <chrono>  // IWYU pragma: keep
#include <limits>  // IWYU pragma: keep
#include <system_error>
#include <type_traits>
#include <utility>

#include "lmmsconfig.h"
#include "RaiiHelpers.h"

#ifdef LMMS_HAVE_UNISTD_H
#	include <unistd.h>
#endif

#if (_POSIX_SEMAPHORES > 0 && !defined(__MINGW32__)) || defined(LMMS_BUILD_APPLE)
#	include <ctime>
#	include <fcntl.h>
#	include <semaphore.h>
#	include <unistd.h>
#elif defined(LMMS_BUILD_WIN32)
#	include <windows.h>
#else
#	error "No system semaphore implementation available"
#endif

namespace lmms {

namespace detail {

#if (_POSIX_SEMAPHORES > 0 && !defined(__MINGW32__)) || defined(LMMS_BUILD_APPLE)

namespace {

[[noreturn]] void throwSystemError(const char* message)
{
	throw std::system_error{errno, std::generic_category(), message};
}

template<typename F>
auto retryWhileInterrupted(F&& function, std::invoke_result_t<F> error = -1)
	noexcept(std::is_nothrow_invocable_v<F>) -> auto
{
	while (true)
	{
		const auto result = function();
		if (result != error || errno != EINTR) { return result; }
	}
}

using UniqueSemaphore = UniqueNullableResource<const char*, nullptr, sem_unlink>;

} // namespace

class SystemSemaphoreImpl
{
public:
	SystemSemaphoreImpl(const std::string& key, unsigned int value) :
		m_key{"/" + key},
		m_sem{retryWhileInterrupted([&]() noexcept {
			return sem_open(m_key.c_str(), O_CREAT | O_EXCL, 0600, value);
		}, SEM_FAILED)}
	{
		if (m_sem == SEM_FAILED) { throwSystemError("SystemSemaphoreImpl: sem_open() failed"); }
		m_ownedSemaphore.reset(m_key.c_str());
	}

	explicit SystemSemaphoreImpl(const std::string& key) :
		m_key{"/" + key},
		m_sem{retryWhileInterrupted([&]() noexcept {
			return sem_open(m_key.c_str(), 0);
		}, SEM_FAILED)}
	{
		if (m_sem == SEM_FAILED) { throwSystemError("SystemSemaphoreImpl: sem_open() failed"); }
	}

	~SystemSemaphoreImpl()
	{
		// We can't use `UniqueNullableResource` for `m_sem`, as the null value
		// (`SEM_FAILED`) is not a constant expression on macOS (it's defined as
		// `(sem_t*) -1`), so can't be used as a template parameter.
		sem_close(m_sem);
	}

	auto acquire() noexcept -> bool
	{
		return retryWhileInterrupted([&]() noexcept {
			return sem_wait(m_sem);
		}) == 0;
	}

	auto release() noexcept -> bool { return sem_post(m_sem) == 0; }

	//! Waits at most timeoutMs for the count to be positive. Never blocks longer than that.
	/*!
	 * The deadline is measured on steady_clock, so a step of the wall clock cannot stretch the wait. sem_trywait()
	 * is polled in short steps, which needs no absolute time (sem_timedwait() takes a wall-clock deadline).
	 */
	auto tryAcquire(int timeoutMs) noexcept -> bool
	{
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds{timeoutMs < 0 ? 0 : timeoutMs};
		for (;;)
		{
			if (sem_trywait(m_sem) == 0) { return true; }
			if (std::chrono::steady_clock::now() >= deadline) { return false; }
			usleep(50);
		}
	}

private:
	std::string m_key;
	sem_t* m_sem;
	UniqueSemaphore m_ownedSemaphore;
};

#elif defined(LMMS_BUILD_WIN32)

namespace {

[[noreturn]] void throwSystemError(const char* message)
{
	throw std::system_error{static_cast<int>(GetLastError()), std::system_category(), message};
}

using UniqueHandle = UniqueNullableResource<HANDLE, nullptr, CloseHandle>;

//! Creates a named semaphore, refusing a name another user already holds.
/*!
 * CreateSemaphoreA() reports the name collision through the thread's last error only in its
 * documented case of an existing object; a call that creates a new one says nothing about that
 * value, so a stale ERROR_ALREADY_EXISTS left by an earlier call would refuse a semaphore that
 * was created. The error is therefore cleared before the call and read back before anything else,
 * so only what this call reports is acted on - the same exclusivity the POSIX backend asks for
 * with O_EXCL.
 */
auto createSemaphoreExclusively(const char* name, unsigned int value) -> HANDLE
{
	SetLastError(ERROR_SUCCESS);
	const auto semaphore = CreateSemaphoreA(nullptr, value, std::numeric_limits<LONG>::max(), name);
	if (semaphore == nullptr) { throwSystemError("SystemSemaphoreImpl: CreateSemaphoreA failed"); }
	if (GetLastError() != ERROR_ALREADY_EXISTS) { return semaphore; }

	CloseHandle(semaphore);
	throw std::system_error{static_cast<int>(ERROR_ALREADY_EXISTS), std::system_category(),
		"SystemSemaphoreImpl: CreateSemaphoreA found the name in use"};
}

} // namespace

class SystemSemaphoreImpl
{
public:
	SystemSemaphoreImpl(const std::string& key, unsigned int value) :
		m_sem{createSemaphoreExclusively(key.c_str(), value)}
	{}

	explicit SystemSemaphoreImpl(const std::string& key) :
		m_sem{OpenSemaphoreA(SEMAPHORE_MODIFY_STATE | SYNCHRONIZE, false, key.c_str())}
	{
		if (!m_sem) { throwSystemError("SystemSemaphoreImpl: OpenSemaphoreA failed"); }
	}

	auto acquire() noexcept -> bool { return WaitForSingleObject(m_sem.get(), INFINITE) == WAIT_OBJECT_0; }
	auto release() noexcept -> bool { return ReleaseSemaphore(m_sem.get(), 1, nullptr); }

	//! Waits at most timeoutMs for the count to be positive.
	auto tryAcquire(int timeoutMs) noexcept -> bool
	{
		return WaitForSingleObject(m_sem.get(), static_cast<DWORD>(timeoutMs < 0 ? 0 : timeoutMs)) == WAIT_OBJECT_0;
	}

private:
	UniqueHandle m_sem;
};

#endif

} // namespace detail

SystemSemaphore::SystemSemaphore() noexcept = default;

SystemSemaphore::SystemSemaphore(std::string key, unsigned int value) :
	m_key{std::move(key)},
	m_impl{std::make_unique<detail::SystemSemaphoreImpl>(m_key, value)}
{}

SystemSemaphore::SystemSemaphore(std::string key) :
	m_key{std::move(key)},
	m_impl{std::make_unique<detail::SystemSemaphoreImpl>(m_key)}
{}

SystemSemaphore::~SystemSemaphore() = default;

SystemSemaphore::SystemSemaphore(SystemSemaphore&& other) noexcept = default;
auto SystemSemaphore::operator=(SystemSemaphore&& other) noexcept -> SystemSemaphore& = default;

auto SystemSemaphore::acquire() noexcept -> bool { return m_impl && m_impl->acquire(); }
auto SystemSemaphore::release() noexcept -> bool { return m_impl && m_impl->release(); }
auto SystemSemaphore::tryAcquire(int timeoutMs) noexcept -> bool { return m_impl && m_impl->tryAcquire(timeoutMs); }

} // namespace lmms
