/*
 * Win32SemaphoreCreateTest.cpp - the Windows backend of the system semaphore must not read a
 * thread's last error as if CreateSemaphoreA() always set it.
 *
 * The Windows branch of src/common/SystemSemaphore.cpp is compiled here against the stand-in in
 * tests/win32stub/windows.h, which implements the documented contract of the calls that file
 * makes. For a name that already exists the function returns a handle to the existing object and
 * GetLastError reports ERROR_ALREADY_EXISTS; for a name it creates, the documented contract says
 * nothing about the last error, so the stub leaves the earlier value in place - exactly the state
 * a preceding call on the same thread leaves behind.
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

#include <algorithm>
#include <memory>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <windows.h>

#include "SystemSemaphore.h"

namespace {

//! One named semaphore object of the stub; the name lives until its last handle is closed.
struct StubSemaphore
{
	StubSemaphore(std::string objectName, LONG initial) : name{std::move(objectName)}, count{initial} {}

	std::string name;
	LONG count;
	int handles = 0;
};

thread_local DWORD s_lastError = ERROR_SUCCESS;
std::vector<std::unique_ptr<StubSemaphore>> s_objects;
DWORD s_nextCreateFailure = ERROR_SUCCESS;

auto findObject(const char* name) -> StubSemaphore*
{
	for (const auto& object : s_objects)
	{
		if (object->name == name) { return object.get(); }
	}
	return nullptr;
}

auto addHandle(StubSemaphore& object) -> HANDLE
{
	++object.handles;
	return static_cast<HANDLE>(&object);
}

//! Creates a semaphore through the production constructor; an error code means it was refused.
auto createSemaphore(const std::string& key, lmms::SystemSemaphore& semaphore) -> std::error_code
{
	try
	{
		semaphore = lmms::SystemSemaphore{key, 0u};
		return {};
	}
	catch (const std::system_error& error)
	{
		return error.code();
	}
}

} // namespace

extern "C" {

DWORD GetLastError()
{
	return s_lastError;
}

BOOL SetLastError(DWORD error)
{
	s_lastError = error;
	return 1;
}

HANDLE CreateSemaphoreA(LPSECURITY_ATTRIBUTES, LONG initialCount, LONG, LPCSTR name)
{
	if (s_nextCreateFailure != ERROR_SUCCESS)
	{
		s_lastError = s_nextCreateFailure;
		s_nextCreateFailure = ERROR_SUCCESS;
		return nullptr;
	}
	// Documented: an existing name returns a handle to that object and ERROR_ALREADY_EXISTS.
	if (auto* existing = findObject(name))
	{
		s_lastError = ERROR_ALREADY_EXISTS;
		return addHandle(*existing);
	}
	// Not documented for a name this call creates: the earlier last error stays untouched, which
	// is what Windows is allowed to do and what a stale ERROR_ALREADY_EXISTS survives.
	s_objects.push_back(std::make_unique<StubSemaphore>(name, initialCount));
	return addHandle(*s_objects.back());
}

HANDLE OpenSemaphoreA(DWORD, BOOL, LPCSTR name)
{
	if (auto* existing = findObject(name)) { return addHandle(*existing); }
	s_lastError = ERROR_FILE_NOT_FOUND;
	return nullptr;
}

DWORD WaitForSingleObject(HANDLE handle, DWORD)
{
	// The stub never blocks: a count of zero is a timeout on every wait, INFINITE included.
	auto& object = *static_cast<StubSemaphore*>(handle);
	if (object.count > 0)
	{
		--object.count;
		return WAIT_OBJECT_0;
	}
	return WAIT_TIMEOUT;
}

BOOL ReleaseSemaphore(HANDLE handle, LONG releaseCount, LPLONG previousCount)
{
	auto& object = *static_cast<StubSemaphore*>(handle);
	if (previousCount != nullptr) { *previousCount = object.count; }
	object.count += releaseCount;
	return 1;
}

BOOL CloseHandle(HANDLE handle)
{
	auto* closing = static_cast<StubSemaphore*>(handle);
	if (--closing->handles > 0) { return 1; }
	const auto at = std::find_if(s_objects.begin(), s_objects.end(),
		[closing](const auto& object) { return object.get() == closing; });
	if (at != s_objects.end()) { s_objects.erase(at); }
	return 1;
}

} // extern "C"

namespace win32stub {

auto liveObjectCount() -> int
{
	return static_cast<int>(s_objects.size());
}

void failNextCreate(DWORD error)
{
	s_nextCreateFailure = error;
}

} // namespace win32stub

class Win32SemaphoreCreateTest : public QObject
{
	Q_OBJECT

private slots:
	//! Each case starts with the thread's last error cleared, so only what the case itself does
	//! to it can reach the code under test.
	void init()
	{
		SetLastError(ERROR_SUCCESS);
	}

	// The failing case of the finding, stated directly: a thread carrying ERROR_ALREADY_EXISTS
	// from an earlier call creates a semaphore whose name is free, and must get a working one.
	void staleAlreadyExistsDoesNotRefuseANewSemaphore()
	{
		SetLastError(ERROR_ALREADY_EXISTS);
		const auto before = win32stub::liveObjectCount();

		lmms::SystemSemaphore semaphore;
		const auto error = createSemaphore("zene-test-stale-last-error", semaphore);
		QVERIFY2(!error, qPrintable(QStringLiteral("refused with error %1").arg(error.value())));

		QCOMPARE(win32stub::liveObjectCount(), before + 1);
		QVERIFY(semaphore.release());
		QVERIFY(semaphore.tryAcquire(0));
		QVERIFY(!semaphore.tryAcquire(0));
	}

	// The same state, reached without touching the last error by hand: a create that finds the
	// name taken reports ERROR_ALREADY_EXISTS, and the next create of a free name sees it.
	void aRefusedCreateDoesNotPoisonTheNextOne()
	{
		lmms::SystemSemaphore owner{"zene-test-taken", 1u};
		lmms::SystemSemaphore duplicate;
		QVERIFY(createSemaphore("zene-test-taken", duplicate));
		QCOMPARE(GetLastError(), ERROR_ALREADY_EXISTS);

		const auto before = win32stub::liveObjectCount();
		lmms::SystemSemaphore fresh;
		const auto error = createSemaphore("zene-test-fresh-after-stale", fresh);
		QVERIFY2(!error, qPrintable(QStringLiteral("refused with error %1").arg(error.value())));
		QCOMPARE(win32stub::liveObjectCount(), before + 1);
	}

	// The check itself stays: a name that is in use is still refused, and the refused handle is
	// closed again so the owner keeps the name.
	void aNameThatIsInUseIsStillRefused()
	{
		const auto before = win32stub::liveObjectCount();
		lmms::SystemSemaphore owner{"zene-test-name-in-use", 1u};
		QCOMPARE(win32stub::liveObjectCount(), before + 1);

		lmms::SystemSemaphore second;
		const auto error = createSemaphore("zene-test-name-in-use", second);
		QVERIFY2(error, "a semaphore name that is in use was created a second time");
		QCOMPARE(error.value(), static_cast<int>(ERROR_ALREADY_EXISTS));
		QCOMPARE(win32stub::liveObjectCount(), before + 1);

		QVERIFY(owner.release());
		QVERIFY(owner.tryAcquire(0));
	}

	// A create that really fails still throws, and reports the error the call set.
	void aFailedCreateReportsTheCreateError()
	{
		const auto before = win32stub::liveObjectCount();
		win32stub::failNextCreate(ERROR_ACCESS_DENIED);

		lmms::SystemSemaphore semaphore;
		const auto error = createSemaphore("zene-test-create-fails", semaphore);
		QVERIFY2(error, "a CreateSemaphoreA failure did not throw");
		QCOMPARE(error.value(), static_cast<int>(ERROR_ACCESS_DENIED));
		QCOMPARE(win32stub::liveObjectCount(), before);
	}

	// The other way into the same class - opening by name - is unchanged.
	void theOpenPathIsUnchanged()
	{
		bool threw = false;
		try
		{
			const lmms::SystemSemaphore missing{"zene-test-never-created"};
		}
		catch (const std::system_error&)
		{
			threw = true;
		}
		QVERIFY2(threw, "opening a semaphore that does not exist did not throw");

		lmms::SystemSemaphore created{"zene-test-opened", 1u};
		QVERIFY(created.release());
		lmms::SystemSemaphore opened{"zene-test-opened"};
		QVERIFY(opened.tryAcquire(0));
	}
};

QTEST_APPLESS_MAIN(Win32SemaphoreCreateTest)

#include "Win32SemaphoreCreateTest.moc"
