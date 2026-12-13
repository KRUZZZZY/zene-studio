/*
 * RealtimeMemoryTest.cpp - the memory-lock policy behind a render thread free of page faults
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

/*! gui-1203: a late period came from major page faults on the render thread once the process's pages had
 *  been swapped out. RealtimeMemory decides how much can be pinned from RLIMIT_MEMLOCK and VmSize, and the
 *  cases below hold it to that against a fake operating system that records every call: no real mlock, no
 *  wall clock. The one promise worth a case of its own: under a limit, mlockall() is never called, because
 *  MCL_FUTURE would make a later allocation fail. */

#include <QtTest>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

#ifdef __linux__
#include <sys/mman.h>
#endif

#include "RealtimeMemory.h"

namespace lmms
{

using namespace realtimememory;

namespace
{

constexpr std::uint64_t KiB = 1024;
constexpr std::uint64_t MiB = 1024 * KiB;
constexpr std::uint64_t GiB = 1024 * MiB;

//! A fake operating system: the limit and VmSize it reports, and every lock it was asked for.
struct Fake
{
	bool unlimited = false;
	std::uint64_t limit = 0;
	std::uint64_t vm = 0;
	bool lockAllSucceeds = true;
	const void* refuses = nullptr;  //!< lockRange fails for this address
	int lockAllCalls = 0;
	int lockAllFlags = 0;
	std::vector<std::pair<const void*, std::size_t>> ranges;

	System system()
	{
		System out;
		out.getLimit = [this](bool* isUnlimited) { *isUnlimited = unlimited; return limit; };
		out.vmSize = [this] { return vm; };
		out.lockAll = [this](int flags) { ++lockAllCalls; lockAllFlags = flags; return lockAllSucceeds; };
		out.lockRange = [this](const void* address, std::size_t size)
		{
			if (address == refuses) { return false; }
			ranges.emplace_back(address, size);
			return true;
		};
		return out;
	}
};

Fake limited(std::uint64_t limit, std::uint64_t vm)
{
	Fake fake;
	fake.limit = limit;
	fake.vm = vm;
	return fake;
}

// Addresses to register; the fake never touches them.
char s_buffers[8];
const void* buffer(int index) { return &s_buffers[index]; }

} // namespace

class RealtimeMemoryTest : public QObject
{
	Q_OBJECT

private slots:
	void init() { resetForTest(); }
	void cleanup() { resetForTest(); }

	void decideChoosesTheModeTheLimitAllows()
	{
		QCOMPARE(decide(true, 0, 2 * GiB), LockMode::All);
		QCOMPARE(decide(false, 2 * GiB + Margin, 2 * GiB), LockMode::All);
		QCOMPARE(decide(false, 2 * GiB + Margin - 1, 2 * GiB), LockMode::RenderBuffers);
		QCOMPARE(decide(false, 8 * MiB, 2 * GiB), LockMode::RenderBuffers);
		QCOMPARE(decide(false, 1, 2 * GiB), LockMode::RenderBuffers);
		QCOMPARE(decide(false, 0, 2 * GiB), LockMode::None);
		// An unreadable VmSize (the largest value) must not wrap into "everything fits".
		QCOMPARE(decide(false, 4 * GiB, std::numeric_limits<std::uint64_t>::max()), LockMode::RenderBuffers);
	}

	void allModeCallsLockAllOnceAndLocksNoRange()
	{
		Fake fake;
		fake.unlimited = true;
		fake.vm = 2 * GiB;
		addRegion(buffer(0), 4096);
		const Result result = apply(fake.system());

		QCOMPARE(result.mode, LockMode::All);
		QVERIFY(result.unlimited);
		QCOMPARE(fake.lockAllCalls, 1);
		QCOMPARE(fake.lockAllFlags, allLockFlags());
#ifdef __linux__
		QCOMPARE(fake.lockAllFlags & (MCL_CURRENT | MCL_FUTURE), MCL_CURRENT | MCL_FUTURE);
#endif
		QVERIFY((fake.lockAllFlags & 4) != 0);  // MCL_ONFAULT
		QVERIFY(fake.ranges.empty());
		QCOMPARE(result.lockedBytes, std::uint64_t{0});
		QCOMPARE(summaryText(result), QStringLiteral("all"));

		addRegion(buffer(1), 4096);  // in All mode nothing more is needed
		QVERIFY(fake.ranges.empty());
		QCOMPARE(current().mode, LockMode::All);
	}

	void aLimitThatCoversTheProcessIsAllMode()
	{
		Fake fake = limited(2 * GiB + Margin, 2 * GiB);
		QCOMPARE(apply(fake.system()).mode, LockMode::All);
		QCOMPARE(fake.lockAllCalls, 1);
	}

	void renderBuffersModeLocksTheRegionsInOrderAndNeverCallsLockAll()
	{
		Fake fake = limited(8 * MiB, 2 * GiB);
		addRegion(buffer(0), 1 * MiB);
		addRegion(buffer(1), 2 * MiB);
		addRegion(buffer(2), 512 * KiB);
		const Result result = apply(fake.system());

		QCOMPARE(fake.lockAllCalls, 0);  // so MCL_FUTURE is never passed under a limit
		QCOMPARE(result.mode, LockMode::RenderBuffers);
		QVERIFY(!result.unlimited);
		QCOMPARE(result.limitBytes, 8 * MiB);
		QCOMPARE(fake.ranges.size(), std::size_t{3});
		QCOMPARE(fake.ranges[0], std::make_pair(buffer(0), std::size_t{1 * MiB}));
		QCOMPARE(fake.ranges[1], std::make_pair(buffer(1), std::size_t{2 * MiB}));
		QCOMPARE(fake.ranges[2], std::make_pair(buffer(2), std::size_t{512 * KiB}));
		QCOMPARE(result.lockedBytes, 1 * MiB + 2 * MiB + 512 * KiB);
		QCOMPARE(result.regionsLocked, 3u);
		QCOMPARE(result.regionsSkipped, 0u);
		QCOMPARE(summaryText(result), QStringLiteral("render buffers only (limit 8 MB)"));
		QCOMPARE(current().lockedBytes, result.lockedBytes);
	}

	void aRegionOverTheRemainingBudgetIsSkippedAndLaterSmallOnesStillLock()
	{
		Fake fake = limited(8 * MiB, 2 * GiB);
		addRegion(buffer(0), 6 * MiB);
		addRegion(buffer(1), 4 * MiB);  // 6 + 4 > 8: skipped
		addRegion(buffer(2), 1 * MiB);  // 6 + 1 <= 8: locks
		const Result result = apply(fake.system());

		QCOMPARE(fake.ranges.size(), std::size_t{2});
		QCOMPARE(fake.ranges[0].first, buffer(0));
		QCOMPARE(fake.ranges[1].first, buffer(2));
		QCOMPARE(result.lockedBytes, 7 * MiB);
		QCOMPARE(result.regionsLocked, 2u);
		QCOMPARE(result.regionsSkipped, 1u);
	}

	void aRegionTheSystemRefusesIsSkippedAndCostsNoBudget()
	{
		Fake fake = limited(8 * MiB, 2 * GiB);
		fake.refuses = buffer(0);
		addRegion(buffer(0), 6 * MiB);
		addRegion(buffer(1), 6 * MiB);
		const Result result = apply(fake.system());

		QCOMPARE(fake.ranges.size(), std::size_t{1});
		QCOMPARE(fake.ranges[0].first, buffer(1));
		QCOMPARE(result.lockedBytes, 6 * MiB);
		QCOMPARE(result.regionsSkipped, 1u);
	}

	void registrationsBeyondTheFixedCapacityAreCountedAsSkipped()
	{
		Fake fake = limited(8 * MiB, 2 * GiB);
		for (int i = 0; i < 20; ++i) { addRegion(buffer(i % 8), 4096); }
		const Result result = apply(fake.system());

		QCOMPARE(result.regionsLocked, 16u);
		QCOMPARE(result.regionsSkipped, 4u);
	}

	void aFailedLockAllFallsBackToRenderBuffers()
	{
		Fake fake = limited(2 * GiB + Margin, 2 * GiB);
		fake.lockAllSucceeds = false;
		addRegion(buffer(0), 1 * MiB);
		const Result result = apply(fake.system());

		QCOMPARE(fake.lockAllCalls, 1);
		QCOMPARE(result.mode, LockMode::RenderBuffers);
		QCOMPARE(fake.ranges.size(), std::size_t{1});
		QCOMPARE(result.lockedBytes, 1 * MiB);
		QCOMPARE(summaryText(result), QStringLiteral("render buffers only (limit 2304 MB)"));
	}

	void aRegionAddedAfterApplyIsLockedAtOnce()
	{
		Fake fake = limited(8 * MiB, 2 * GiB);
		apply(fake.system());
		QVERIFY(fake.ranges.empty());

		addRegion(buffer(0), 1 * MiB);
		QCOMPARE(fake.ranges.size(), std::size_t{1});
		QCOMPARE(fake.ranges[0], std::make_pair(buffer(0), std::size_t{1 * MiB}));
		addRegion(buffer(1), 16 * MiB);  // over the budget: skipped, not locked
		QCOMPARE(fake.ranges.size(), std::size_t{1});
		const Result result = current();
		QCOMPARE(result.lockedBytes, 1 * MiB);
		QCOMPARE(result.regionsLocked, 1u);
		QCOMPARE(result.regionsSkipped, 1u);
		QCOMPARE(fake.lockAllCalls, 0);
	}

	void applyRunsOnceAndALaterCallReturnsTheFirstResult()
	{
		Fake first = limited(8 * MiB, 2 * GiB);
		Fake second = limited(0, 2 * GiB);
		const Result a = apply(first.system());
		const Result b = apply(second.system());
		QCOMPARE(a.mode, LockMode::RenderBuffers);
		QCOMPARE(b.mode, LockMode::RenderBuffers);
	}

	void theStackWindowIsLockedAsOnePageAlignedRangeInRenderBuffersMode()
	{
		Fake fake = limited(8 * MiB, 2 * GiB);
		apply(fake.system());
		lockCurrentThreadStack();

		QCOMPARE(fake.ranges.size(), std::size_t{1});
		const auto address = reinterpret_cast<std::uintptr_t>(fake.ranges[0].first);
		const std::size_t size = fake.ranges[0].second;
		QCOMPARE(address % 4096, std::uintptr_t{0});
		QCOMPARE(size % 4096, std::size_t{0});
		QVERIFY2(size >= StackWindowBytes && size <= StackWindowBytes + 4096, qPrintable(QString::number(size)));
		QCOMPARE(current().lockedBytes, static_cast<std::uint64_t>(size));
		QCOMPARE(fake.lockAllCalls, 0);
	}

	void theStackWindowObeysTheBudget()
	{
		Fake fake = limited(128 * KiB, 2 * GiB);
		apply(fake.system());
		lockCurrentThreadStack();

		QVERIFY(fake.ranges.empty());
		QCOMPARE(current().regionsSkipped, 1u);
		QCOMPARE(current().lockedBytes, std::uint64_t{0});
	}

	void theStackWindowIsOnlyPrefaultedInAllMode()
	{
		Fake fake;
		fake.unlimited = true;
		apply(fake.system());
		lockCurrentThreadStack();
		QVERIFY(fake.ranges.empty());
		QCOMPARE(current().lockedBytes, std::uint64_t{0});
	}

	void theStackWindowIsNotLockedInNoneModeOrBeforeApply()
	{
		lockCurrentThreadStack();  // apply() has not run
		Fake none = limited(0, 2 * GiB);
		const Result result = apply(none.system());
		lockCurrentThreadStack();

		QCOMPARE(result.mode, LockMode::None);
		QVERIFY(none.ranges.empty());
		QCOMPARE(none.lockAllCalls, 0);
		QCOMPARE(current().lockedBytes, std::uint64_t{0});
		QCOMPARE(current().regionsSkipped, 0u);
	}

	void noneModeLocksNothingAndSaysSo()
	{
		Fake fake = limited(0, 2 * GiB);
		addRegion(buffer(0), 1 * MiB);
		const Result result = apply(fake.system());
		addRegion(buffer(1), 1 * MiB);

		QCOMPARE(result.mode, LockMode::None);
		QCOMPARE(fake.lockAllCalls, 0);
		QVERIFY(fake.ranges.empty());
		QCOMPARE(current().lockedBytes, std::uint64_t{0});
		QCOMPARE(summaryText(current()), QStringLiteral("none"));
	}

	/*! gui-1211: the render thread asks for the middle of the host's realtime range and the worker pool one
	 *  above it, never outside the range, and never above a finite RLIMIT_RTPRIO. Pure arithmetic: no kernel. */
	void theRealtimePriorityIsTheMiddleOfTheRangeBoundedByTheLimit()
	{
		QCOMPARE(realtimePriorityFor(1, 99, 0, true, 0), 50);
		QCOMPARE(realtimePriorityFor(1, 99, 0, true, 1), 51);    // a worker sits one above the render thread
		QCOMPARE(realtimePriorityFor(1, 99, 0, true, 100), 99);  // never past the top of the range
		QCOMPARE(realtimePriorityFor(1, 99, 0, true, -100), 1);  // nor below its bottom
		QCOMPARE(realtimePriorityFor(1, 99, 20, false, 1), 20);  // a finite limit caps it
		QCOMPARE(realtimePriorityFor(1, 99, 80, false, 0), 50);  // a limit above the choice changes nothing
		QCOMPARE(realtimePriorityFor(1, 99, 0, false, 1), 51);   // limit 0: ask anyway, a privileged process may
	}

	void theDefaultSystemNeverLocksOffLinuxAndReadsALimitOnLinux()
	{
		const System system = defaultSystem();
		QVERIFY(system.getLimit && system.vmSize && system.lockAll && system.lockRange);
#ifdef __linux__
		bool unlimited = false;
		system.getLimit(&unlimited);
		QVERIFY(system.vmSize() > 0);
#else
		bool unlimited = true;
		QCOMPARE(system.getLimit(&unlimited), std::uint64_t{0});
		QVERIFY(!unlimited);
		QVERIFY(!system.lockAll(allLockFlags()));
#endif
	}
};

} // namespace lmms

QTEST_GUILESS_MAIN(lmms::RealtimeMemoryTest)
#include "RealtimeMemoryTest.moc"
