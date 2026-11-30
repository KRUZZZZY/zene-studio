/*
 * windows.h - the handful of Win32 entry points src/common/SystemSemaphore.cpp's Windows branch
 * calls, so that branch can be compiled and driven on every platform.
 *
 * Only the calls that file makes are declared. The implementations live in
 * tests/src/core/Win32SemaphoreCreateTest.cpp and model the documented contract where the
 * semaphore code depends on one:
 *
 *   - "If the named semaphore object existed before the function call, the function returns a
 *     handle to the existing object and GetLastError returns ERROR_ALREADY_EXISTS."
 *     (https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-createsemaphorea)
 *   - The value of the last error when the call creates a NEW object is not specified, so a
 *     successful call may leave whatever an earlier call on the thread stored. The stub leaves
 *     it exactly as it was, which is a legal implementation and the one the finding is about.
 *
 * This file is not a Win32 emulation: nothing else in the tree includes it.
 */

#ifndef ZENE_TESTS_WIN32STUB_WINDOWS_H
#define ZENE_TESTS_WIN32STUB_WINDOWS_H

#include <cstdint>

using HANDLE = void*;
using LONG = std::int32_t;
using DWORD = std::uint32_t;
using BOOL = int;
using LPCSTR = const char*;
using LPLONG = LONG*;
using LPSECURITY_ATTRIBUTES = void*;

inline constexpr DWORD ERROR_SUCCESS = 0;
inline constexpr DWORD ERROR_ALREADY_EXISTS = 183;
inline constexpr DWORD ERROR_ACCESS_DENIED = 5;
inline constexpr DWORD ERROR_FILE_NOT_FOUND = 2;
inline constexpr DWORD SEMAPHORE_MODIFY_STATE = 0x0002;
inline constexpr DWORD SYNCHRONIZE = 0x00100000;
inline constexpr DWORD INFINITE = 0xFFFFFFFF;
inline constexpr DWORD WAIT_OBJECT_0 = 0;
inline constexpr DWORD WAIT_TIMEOUT = 258;

extern "C" {

DWORD GetLastError();
BOOL SetLastError(DWORD error);
HANDLE CreateSemaphoreA(LPSECURITY_ATTRIBUTES attributes, LONG initialCount, LONG maximumCount, LPCSTR name);
HANDLE OpenSemaphoreA(DWORD desiredAccess, BOOL inheritHandle, LPCSTR name);
DWORD WaitForSingleObject(HANDLE handle, DWORD milliseconds);
BOOL ReleaseSemaphore(HANDLE handle, LONG releaseCount, LPLONG previousCount);
BOOL CloseHandle(HANDLE handle);

} // extern "C"

// Controls of the stub itself, for the test that drives it.
namespace win32stub {

//! Semaphore names the stub currently holds, i.e. how many objects CreateSemaphoreA has made and
//! CloseHandle has not yet released (a name lives until its last handle closes, as on Windows).
auto liveObjectCount() -> int;

//! Makes the next CreateSemaphoreA fail with \a error, as an access or resource failure would.
void failNextCreate(DWORD error);

} // namespace win32stub

#endif // ZENE_TESTS_WIN32STUB_WINDOWS_H
