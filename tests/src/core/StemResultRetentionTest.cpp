/*
 * StemResultRetentionTest.cpp - the bound on the finished stem buffers a job manager keeps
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
 */

#include <QtTest>

#include <cstddef>
#include <memory>
#include <vector>

#include <QSignalSpy>

#include "SampleBuffer.h"
#include "SampleFrame.h"
#include "StemSeparation/StemJobManager.h"

using namespace lmms;

namespace
{

/*! Luna cluster 5399: the manager keeps at most this many finished results
 *  (StemJobManager::MaxRetainedResults), always including the newest. The bound is
 *  written here rather than read from the header so that the policy and this test
 *  stay pinned together: moving the bound has to update both, and the assertion
 *  below then names which one moved. The jobs are tiny on purpose, so the byte
 *  ceiling never decides - the count is what this test drives. */
constexpr int retainedResults = 16;
//! Two more than the bound: the two oldest results are the ones that must go.
constexpr int submittedJobs = retainedResults + 2;
//! What every job in this file submits, and so what each of its stems holds.
constexpr std::size_t mixFrames = 256;

std::shared_ptr<const SampleBuffer> makeMix()
{
	std::vector<SampleFrame> frames(mixFrames, SampleFrame(0.5f, -0.5f));
	return std::make_shared<const SampleBuffer>(std::move(frames), StemModelSampleRate);
}

//! The bytes a job's four stem buffers hold, as the manager accounts them
//! (StemResultRetention.h: frames times sizeof(SampleFrame), four times).
qint64 resultBytes(const StemSet& stems)
{
	qint64 bytes = 0;
	for (const auto& stem : stems)
	{
		if (stem != nullptr) { bytes += static_cast<qint64>(stem->size()) * static_cast<qint64>(sizeof(SampleFrame)); }
	}
	return bytes;
}

//! A backend with no ONNX and no child process: it hands back four buffers the
//! size of its mix, which is all the retention accounting looks at.
class StubSeparator : public StemSeparator
{
public:
	Status separate(const SampleBuffer& mix,
		int sampleRate,
		int,
		StemQuality,
		const ProgressFn& progress,
		StemSet& out,
		QString&) override
	{
		if (!progress(1.0f)) { return Status::Cancelled; }
		const std::vector<SampleFrame> frames(mix.size(), SampleFrame(0.25f, -0.25f));
		for (int s = 0; s < NumStems; ++s)
		{
			out[static_cast<std::size_t>(s)] =
				std::make_shared<const SampleBuffer>(frames, sampleRate);
		}
		return Status::Success;
	}

	QString backendName() const override { return QStringLiteral("stub"); }
};

//! One result as this file's jobs produce it.
qint64 oneResultBytes()
{
	return static_cast<qint64>(NumStems) * static_cast<qint64>(mixFrames)
		* static_cast<qint64>(sizeof(SampleFrame));
}

} // namespace

class StemResultRetentionTest : public QObject
{
	Q_OBJECT
private slots:
	/*! Luna cluster 5399: a finished job's four stem buffers used to stay in the
	 *  manager for its whole life, so a long-lived manager grew with every split
	 *  even after the caller had collected the result. The manager now keeps a
	 *  bounded set of finished results - the newest always - and a job whose
	 *  buffers it gave back still answers everything it answered before. Nothing
	 *  here waits on a clock or on a seam: the number of jobs alone decides. */
	void testOnlyTheNewestFinishedResultsAreRetained()
	{
		StemJobManager manager;
		manager.setSeparator(std::make_unique<StubSeparator>());
		QSignalSpy finishedSpy(&manager, &StemJobManager::jobFinished);

		int ids[submittedJobs] = {};
		for (int i = 0; i < submittedJobs; ++i)
		{
			ids[i] = manager.submit(makeMix(), StemModelSampleRate, 1024);
			QVERIFY(ids[i] > 0);
			QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() == i + 1, 60000);
		}

		for (int i = 0; i < submittedJobs; ++i)
		{
			const bool released = i < submittedJobs - retainedResults;
			QCOMPARE(resultBytes(manager.result(ids[i])), released ? qint64(0) : oneResultBytes());
			// A released result is not a forgotten job: the id still answers.
			QCOMPARE(static_cast<int>(manager.state(ids[i])),
				static_cast<int>(StemJobManager::State::Completed));
		}
		QCOMPARE(manager.progress(ids[0]), 1.0f);
		QCOMPARE(manager.error(ids[0]), QString());
		QVERIFY2(manager.result(ids[submittedJobs - 1])[0] != nullptr, "the newest result was released");
	}

	//! The policy is a bound, not a purge: results inside it are all kept, so a
	//! caller that splits several short clips can still collect every one of them.
	void testFinishedResultsInsideTheBoundsAreKept()
	{
		StemJobManager manager;
		manager.setSeparator(std::make_unique<StubSeparator>());
		QSignalSpy finishedSpy(&manager, &StemJobManager::jobFinished);
		int ids[4] = {};
		for (int i = 0; i < 4; ++i)
		{
			ids[i] = manager.submit(makeMix(), StemModelSampleRate, 1024);
			QVERIFY(ids[i] > 0);
			QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() == i + 1, 60000);
		}
		for (const int id : ids)
		{
			QCOMPARE(resultBytes(manager.result(id)), oneResultBytes());
		}
	}
};

QTEST_GUILESS_MAIN(StemResultRetentionTest)
#include "StemResultRetentionTest.moc"
