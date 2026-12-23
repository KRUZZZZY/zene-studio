/*
 * StemJobManagerCancelTest.cpp - a cancel during a backend's output conversion wins over Success/Failure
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

#include <QtTest>

#include <atomic>
#include <memory>
#include <vector>

#include <QSignalSpy>
#include <QThread>

#include "SampleBuffer.h"
#include "SampleFrame.h"
#include "StemSeparation/StemJobManager.h"

using namespace lmms;

namespace
{

std::shared_ptr<const SampleBuffer> makeMix()
{
	std::vector<SampleFrame> data(256);
	for (std::size_t i = 0; i < data.size(); ++i) { data[i] = SampleFrame(0.5f, -0.5f); }
	return std::make_shared<const SampleBuffer>(std::move(data), StemModelSampleRate);
}

//! Reports its final progress, then stalls in output conversion until the test
//! releases it, before returning Success or Failed. A synchronisation hook, not
//! a timed stall: the cancel provably lands after the last progress callback.
class ConversionSeparator : public StemSeparator
{
public:
	enum class Outcome { Success, Failed };

	ConversionSeparator(Outcome outcome, std::atomic<bool>& entered, std::atomic<bool>& release) :
		m_outcome(outcome),
		m_entered(entered),
		m_release(release)
	{
	}

	Status separate(const SampleBuffer& mix, int sampleRate, int, StemQuality,
		const ProgressFn& progress, StemSet& out, QString& error) override
	{
		progress(0.5f);
		progress(1.0f);
		m_entered.store(true);
		while (!m_release.load()) { QThread::msleep(2); }
		if (m_outcome == Outcome::Failed)
		{
			error = QStringLiteral("fake failure after conversion");
			return Status::Failed;
		}
		for (int s = 0; s < NumStems; ++s)
		{
			const auto value = 0.25f * static_cast<float>(s + 1);
			std::vector<SampleFrame> frames(mix.size(), SampleFrame(value, -value));
			out[static_cast<std::size_t>(s)] = std::make_shared<const SampleBuffer>(std::move(frames), sampleRate);
		}
		return Status::Success;
	}

	QString backendName() const override { return QStringLiteral("conversion-fake"); }

private:
	Outcome m_outcome;
	std::atomic<bool>& m_entered;
	std::atomic<bool>& m_release;
};

//! Releases a blocked fake conversion on every exit path, so an early failed
//! check cannot leave the worker spinning inside separate().
struct ReleaseOnExit
{
	std::atomic<bool>& flag;
	~ReleaseOnExit() { flag.store(true); }
};

} // namespace

class StemJobManagerCancelTest : public QObject
{
	Q_OBJECT

private slots:
	//! Luna new-p12-254: a cancel after the final progress callback but during
	//! output conversion must not be promoted to Completed by a Success result.
	void testCancelDuringConversionPublishesCancelled()
	{
		std::atomic<bool> entered{false}, release{false};
		StemJobManager manager;
		const ReleaseOnExit releaseOnExit{release};
		manager.setSeparator(std::make_unique<ConversionSeparator>(ConversionSeparator::Outcome::Success, entered, release));
		QSignalSpy cancelledSpy(&manager, &StemJobManager::jobCancelled);
		QSignalSpy finishedSpy(&manager, &StemJobManager::jobFinished);

		const int id = manager.submit(makeMix(), StemModelSampleRate, 1024);
		QTRY_VERIFY_WITH_TIMEOUT(entered.load(), 10000);

		manager.cancel(id);
		release.store(true);

		QTRY_VERIFY_WITH_TIMEOUT(cancelledSpy.count() + finishedSpy.count() == 1, 10000);
		QCOMPARE(cancelledSpy.count(), 1);
		QCOMPARE(finishedSpy.count(), 0);
		QCOMPARE(static_cast<int>(manager.state(id)), static_cast<int>(StemJobManager::State::Cancelled));
	}

	//! Sibling: the same cancel landing during conversion must also win when
	//! the backend then returns Failed, not be overwritten by the failure branch.
	void testCancelDuringFailedConversionPublishesCancelled()
	{
		std::atomic<bool> entered{false}, release{false};
		StemJobManager manager;
		const ReleaseOnExit releaseOnExit{release};
		manager.setSeparator(std::make_unique<ConversionSeparator>(ConversionSeparator::Outcome::Failed, entered, release));
		QSignalSpy cancelledSpy(&manager, &StemJobManager::jobCancelled);
		QSignalSpy failedSpy(&manager, &StemJobManager::jobFailed);

		const int id = manager.submit(makeMix(), StemModelSampleRate, 1024);
		QTRY_VERIFY_WITH_TIMEOUT(entered.load(), 10000);

		manager.cancel(id);
		release.store(true);

		QTRY_VERIFY_WITH_TIMEOUT(cancelledSpy.count() + failedSpy.count() == 1, 10000);
		QCOMPARE(cancelledSpy.count(), 1);
		QCOMPARE(failedSpy.count(), 0);
		QCOMPARE(static_cast<int>(manager.state(id)), static_cast<int>(StemJobManager::State::Cancelled));
	}
};

QTEST_GUILESS_MAIN(StemJobManagerCancelTest)
#include "StemJobManagerCancelTest.moc"
