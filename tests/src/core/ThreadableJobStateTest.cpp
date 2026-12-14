/*
 * ThreadableJobStateTest.cpp - the job state machine's exceptional path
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

// Regression for cluster new-p12-261 (BUG 5): a job whose doProcessing() throws.
//
// process() claims a Queued job by moving it to InProgress and, before this fix,
// moved it to Done only on the straight-line path. A doProcessing() that threw
// unwound past that store, so the job stayed InProgress for good: state() - which
// Mixer::masterMix (src/core/Mixer.cpp:2536) and InstrumentPlayHandle::play
// (src/core/InstrumentPlayHandle.cpp:57) read as "still pending" - reported work
// that no later process() call could claim, and the claim was never released.
//
// The contract pinned here: the claim is a rollback-able step. If doProcessing()
// throws, the exception still reaches the caller (it is not swallowed) and the
// job goes back to Queued, so the work is still pending and a later process()
// runs it. The states are handled as ints because ProcessingState is an enum
// class with no QTest printer.

#include "ThreadableJob.h"

#include "AllocationProbe.h"

#include <QtTest>

#include <cstdint>
#include <stdexcept>

using namespace lmms;

namespace
{

//! A job whose doProcessing() can be armed to throw, counting how often it ran.
class ThrowingJob : public ThreadableJob
{
public:
	bool requiresProcessing() const override { return true; }

	int runs = 0;
	bool throwing = true;

protected:
	void doProcessing() override
	{
		++runs;
		if (throwing)
		{
			throw std::runtime_error("doProcessing failed");
		}
	}
};

int stateOf(const ThreadableJob& job)
{
	return static_cast<int>(job.state());
}

} // namespace

class ThreadableJobStateTest : public QObject
{
	Q_OBJECT

private slots:
	//! The straight-line path is unchanged: one claim, one run, Done.
	void completedJobIsDoneAndNotReclaimable()
	{
		ThrowingJob job;
		job.throwing = false;
		job.queue();

		job.process();
		QCOMPARE(job.runs, 1);
		QCOMPARE(stateOf(job), static_cast<int>(ThreadableJob::ProcessingState::Done));

		// Done is final for a claim: a second process() has no work to take.
		job.process();
		QCOMPARE(job.runs, 1);
	}

	//! The failure path: the exception is the caller's, and the claim is given back.
	void throwingJobGivesTheClaimBack()
	{
		ThrowingJob job;
		job.queue();

		bool threw = false;
		try
		{
			job.process();
		}
		catch (const std::runtime_error&)
		{
			threw = true;
		}

		QVERIFY2(threw, "process() swallowed the exception its job threw");
		QCOMPARE(job.runs, 1);
		QVERIFY2(stateOf(job) != static_cast<int>(ThreadableJob::ProcessingState::InProgress),
			"a throwing job stayed InProgress, so no later process() can claim it");

		// The work is still pending, so the next claim runs it.
		job.throwing = false;
		job.process();
		QCOMPARE(job.runs, 2);
		QCOMPARE(stateOf(job), static_cast<int>(ThreadableJob::ProcessingState::Done));
	}

	//! reset()/queue()/done() keep naming the states they always did.
	void stateTransitionsAreUnchanged()
	{
		ThrowingJob job;
		QCOMPARE(stateOf(job), static_cast<int>(ThreadableJob::ProcessingState::Unstarted));

		job.queue();
		QCOMPARE(stateOf(job), static_cast<int>(ThreadableJob::ProcessingState::Queued));

		job.done();
		QCOMPARE(stateOf(job), static_cast<int>(ThreadableJob::ProcessingState::Done));

		job.reset();
		QCOMPARE(stateOf(job), static_cast<int>(ThreadableJob::ProcessingState::Unstarted));
	}

	//! The claim guard must not make the audio path allocate.
	void completedRunOnTheNormalPathAllocatesNothing()
	{
		ThrowingJob job;
		job.throwing = false;
		job.queue();

		test::resetAllocationCount();
		test::tlCountAllocations = true;
		job.process();
		test::tlCountAllocations = false;

		QCOMPARE(job.runs, 1);
		QCOMPARE(test::tlAllocationCount, std::uint64_t{0});
	}
};

QTEST_GUILESS_MAIN(ThreadableJobStateTest)

#include "ThreadableJobStateTest.moc"
