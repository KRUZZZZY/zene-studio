/*
 * AudioAlsaCaptureErrorTest.cpp - the ALSA capture thread does not log
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA
 * 02110-1301 USA.
 */

#include "AudioAlsa.h"
#include "AudioEngine.h"
#include "AudioInputPath.h"
#include "ConfigManager.h"
#include "Engine.h"

#include <QtTest>

#include <atomic>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <vector>

using namespace lmms;

namespace
{

//! One printed line, with the thread that printed it.
struct PrintedLine
{
	QString text;
	std::thread::id thread;
};

std::mutex& printMutex()
{
	static std::mutex mutex;
	return mutex;
}

std::vector<PrintedLine>& printedLines()
{
	static std::vector<PrintedLine> lines;
	return lines;
}

//! The thread the capture loop runs on: the fake read records it.
std::thread::id captureThread;

//! Posted by the fake read once the capture thread has run the recovery and
//! comes back for its next period.
QSemaphore* errorPathReached = nullptr;
//! The capture thread parks here until the test lets it go on (or until the
//! capture is closed, which drops the PCM).
QSemaphore* releaseCapture = nullptr;
//! How many reads the fake served.
std::atomic<int> readiCalls{0};
//! Set by the fake read that injects the overrun: the recovery's prepare
//! then fails, which is the failure the capture thread used to log.
std::atomic<bool> prepareShouldFail{false};

//! cluster new-p12-321: how many of the NEXT hardware-/software-parameter
//! allocations must fail with -ENOMEM. A test arms one of them immediately
//! before the call it wants to see fail, so the injection is deterministic -
//! no memory pressure and no clock involved.
std::atomic<int> hwParamsMallocFailures{0};
std::atomic<int> swParamsMallocFailures{0};

//! cluster 5489: the modes that make a capture failure permanent.
std::atomic<int> permanentReadError{0};  //!< non-zero: EVERY read of the capture PCM returns it
std::atomic<snd_pcm_t*> capturePcm{nullptr};  //!< lets the fake prepare fail on the capture PCM only
std::atomic<bool> capturePrepareFails{false};  //!< the recovery's prepare of the capture PCM fails
std::atomic<bool> captureDropped{false};  //!< the capture is closing: a read no longer parks
std::atomic<bool> spinDetected{false};  //!< a read served after kSpinBound others
std::atomic<bool> captureThreadExited{false};
std::atomic<bool> badfdAfterDrop{false};  //!< closing mode: park until the drop, then -EBADFD
QSemaphore* decided = nullptr;  //!< released when the capture thread exited or kept spinning
QSemaphore* inRead = nullptr;  //!< released by the closing mode's read on entry
constexpr int kSpinBound = 32;

//! Constructed on the capture thread by the fake read; its destructor runs when
//! that thread exits: the synchronisation point of the tests (no polling).
struct CaptureExitProbe
{
	~CaptureExitProbe() { captureThreadExited.store(true, std::memory_order_release); if (decided != nullptr) { decided->release(); } }
};

void touchCaptureExitProbe() { thread_local CaptureExitProbe probe; (void) probe; }

bool takeArmedFailure(std::atomic<int>& counter)
{
	if (counter.load(std::memory_order_acquire) <= 0) { return false; }
	counter.fetch_sub(1, std::memory_order_acq_rel);
	return true;
}

bool printedByCaptureThread(const QString& needle)
{
	std::lock_guard<std::mutex> guard(printMutex());
	for (const PrintedLine& line : printedLines())
	{
		if (line.thread == captureThread && line.text.contains(needle)) { return true; }
	}
	return false;
}

bool printedByAnotherThread(const QString& needle)
{
	std::lock_guard<std::mutex> guard(printMutex());
	for (const PrintedLine& line : printedLines())
	{
		if (line.thread != captureThread && line.text.contains(needle)) { return true; }
	}
	return false;
}

QString printedText(const QString& needle)
{
	QString found;
	std::lock_guard<std::mutex> guard(printMutex());
	for (const PrintedLine& line : printedLines())
	{
		if (line.text.contains(needle)) { found += line.text; }
	}
	return found;
}

} // namespace

//! Every printf() of the program is recorded (with the thread that printed
//! it) and passed on, so the test can tell WHERE a message came from: the
//! capture thread may not print one, another thread may.
extern "C" int printf(const char* format, ...)
{
	va_list args;
	va_start(args, format);
	char buffer[2048];
	const int written = vsnprintf(buffer, sizeof(buffer), format, args);
	va_end(args);
	const int length = written < 0 ? 0 : (written < int(sizeof(buffer)) ? written : int(sizeof(buffer)) - 1);
	{
		std::lock_guard<std::mutex> guard(printMutex());
		printedLines().push_back({QString::fromUtf8(buffer, length), std::this_thread::get_id()});
	}
	fwrite(buffer, 1, size_t(length), stdout);
	return length;
}

namespace
{

//! True (and the test told) when a failing read is served after kSpinBound others.
bool noteSpin(int call, int error)
{
	if (error == 0 || call != kSpinBound + 1) { return false; }
	spinDetected.store(true, std::memory_order_release);
	if (decided != nullptr) { decided->release(); }
	return true;
}

//! Parks the capture thread until the drop; once the capture is closing it no longer parks.
void parkUntilDropped()
{
	if (releaseCapture != nullptr && !captureDropped.load(std::memory_order_acquire))
	{
		releaseCapture->acquire();
	}
}

//! cluster 5489: a permanent error: EVERY read fails. A capture thread still reading
//! after kSpinBound calls is spinning, and is parked there so the test can tell.
//! Closing mode (error 0): the read parks until the drop, then fails like a read on a
//! dropped PCM.
snd_pcm_sframes_t failingRead(snd_pcm_t* pcm, int call, int error)
{
	touchCaptureExitProbe();
	if (call == 1)
	{
		captureThread = std::this_thread::get_id();
		capturePcm.store(pcm, std::memory_order_release);
		capturePrepareFails.store(error == -EPIPE, std::memory_order_release);
	}
	if (inRead != nullptr) { inRead->release(); }
	if (noteSpin(call, error) || error == 0)
	{
		parkUntilDropped();
	}
	return error != 0 ? error : -EBADFD;
}

//! cluster 4584: one overrun whose recovery cannot prepare the device, then a hand-over.
snd_pcm_sframes_t overrunRead(int call)
{
	// A capture opened by another test of this file arms neither of the two
	// hand-over points: its read is simply satisfied, so such a test can start
	// and stop a capture without the machinery below.
	if (errorPathReached == nullptr || releaseCapture == nullptr) { return 0; }
	if (call == 1)
	{
		captureThread = std::this_thread::get_id();
		// The overrun: the capture thread was too late. The recovery it
		// runs now cannot prepare the device, so the failure has to be
		// reported WITHOUT the capture thread logging it.
		prepareShouldFail.store(true, std::memory_order_release);
		return -EPIPE;
	}
	if (call == 2)
	{
		// The recovery has run by now (it runs between the two reads), so
		// this is the hand-over point the test waits for.
		errorPathReached->release();
	}
	releaseCapture->acquire();
	return 0;
}

} // namespace

extern "C" snd_pcm_sframes_t snd_pcm_readi(snd_pcm_t* pcm, void*, snd_pcm_uframes_t)
{
	const int call = ++readiCalls;
	const int error = permanentReadError.load(std::memory_order_acquire);
	if (error != 0 || badfdAfterDrop.load(std::memory_order_acquire))
	{
		return failingRead(pcm, call, error);
	}
	return overrunRead(call);
}

extern "C" int snd_pcm_prepare(snd_pcm_t* pcm)
{
	if (prepareShouldFail.exchange(false, std::memory_order_acq_rel))
	{
		return -EINVAL;
	}
	if (capturePrepareFails.load(std::memory_order_acquire) && pcm == capturePcm.load(std::memory_order_acquire)) { return -EIO; }
	return 0;
}

extern "C" int snd_pcm_drop(snd_pcm_t*)
{
	// closeCapture() drops the PCM before it joins the capture thread: that
	// is what unblocks the parked read. A capture opened by another test of
	// this file has no parked read, and nothing to release.
	captureDropped.store(true, std::memory_order_release);
	if (releaseCapture != nullptr) { releaseCapture->release(); }
	return 0;
}

//! cluster new-p12-321: the parameter allocations, with a fault the test can
//! arm. alsa-lib's own snd_pcm_hw_params_malloc() IS
//! `calloc(1, snd_pcm_hw_params_sizeof())`, so the success path stays
//! behaviour-identical and the failure path is exactly what a failed
//! allocation returns: -ENOMEM with the pointer untouched (NULL, since the
//! caller starts from NULL).
extern "C" int snd_pcm_hw_params_malloc(snd_pcm_hw_params_t** ptr)
{
	if (takeArmedFailure(hwParamsMallocFailures))
	{
		*ptr = nullptr;
		return -ENOMEM;
	}
	*ptr = static_cast<snd_pcm_hw_params_t*>(calloc(1, snd_pcm_hw_params_sizeof()));
	return *ptr == nullptr ? -ENOMEM : 0;
}

extern "C" int snd_pcm_sw_params_malloc(snd_pcm_sw_params_t** ptr)
{
	if (takeArmedFailure(swParamsMallocFailures))
	{
		*ptr = nullptr;
		return -ENOMEM;
	}
	*ptr = static_cast<snd_pcm_sw_params_t*>(calloc(1, snd_pcm_sw_params_sizeof()));
	return *ptr == nullptr ? -ENOMEM : 0;
}

class AudioAlsaCaptureErrorTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		ConfigManager::inst()->setValue(QStringLiteral("audioalsa"), QStringLiteral("device"), QStringLiteral("null"));
		Engine::init(true);
		QVERIFY(Engine::audioEngine() != nullptr);
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	void captureThreadDoesNotLogTheFailedRecovery()
	{
		QSemaphore reached;
		QSemaphore release;
		errorPathReached = &reached;
		releaseCapture = &release;
		readiCalls.store(0, std::memory_order_release);
		prepareShouldFail.store(false, std::memory_order_release);
		{
			std::lock_guard<std::mutex> guard(printMutex());
			printedLines().clear();
		}

		bool successful = false;
		AudioAlsa device(successful, Engine::audioEngine());
		QVERIFY(successful);
		device.startProcessing();
		const bool captureOpen = AudioInputPath::live().open;

		// The capture thread has run the recovery (and failed to recover)
		// by the time it asks for its next period.
		const bool reachedRecovery = reached.tryAcquire(1, 5000);
		const bool captureThreadLogged = printedByCaptureThread("Can't recover capture");

		// Let the capture thread go on, then close the capture: the parked
		// failure is reported by the thread that closes it, which is not an
		// audio thread.
		release.release();
		device.stopProcessing();
		const bool reportedElsewhere = printedByAnotherThread("Can't recover capture from overrun");

		errorPathReached = nullptr;
		releaseCapture = nullptr;

		QVERIFY2(captureOpen, "the ALSA capture device did not open on the null device");
		QVERIFY2(reachedRecovery, "the capture thread never reached the failed recovery");
		QVERIFY2(!captureThreadLogged,
			qPrintable("the capture thread logged the failed recovery: "
				+ printedText("Can't recover capture")));
		QVERIFY2(reportedElsewhere,
			qPrintable("the parked capture failure was never reported: "
				+ printedText("Can't recover capture")));
	}

	//! cluster new-p12-321: a capture HARDWARE-parameter allocation that fails
	//! must not hand the NULL pointer it leaves behind to the
	//! snd_pcm_hw_params_*() setup calls, which dereference it. The capture is
	//! published unavailable instead, and a later start still opens it.
	void captureHwParamsAllocationFailureIsPublished()
	{
		resetInjection();
		bool successful = false;
		AudioAlsa device(successful, Engine::audioEngine());
		QVERIFY(successful);

		// The constructor's own allocations are behind us: the next hardware
		// allocation is the capture one.
		hwParamsMallocFailures.store(1, std::memory_order_release);
		device.startProcessing();

		const AudioInputPath::Live failed = AudioInputPath::live();
		device.stopProcessing();

		QVERIFY2(hwParamsMallocFailures.load(std::memory_order_acquire) == 0,
			"the capture never allocated its hardware parameters");
		QVERIFY2(!failed.open,
			"the capture opened although its hardware parameters could not be allocated");
		QVERIFY2(failed.captureCapable,
			"the backend stopped reporting its capture path when the allocation failed");
		QVERIFY2(failed.reason.contains("capture hardware parameters"),
			qPrintable("the allocation failure was not published: " + failed.reason));

		// Exhaustion and reconfiguration: the failure left nothing behind, so a
		// fault-free start opens the capture on the same device.
		device.startProcessing();
		const AudioInputPath::Live recovered = AudioInputPath::live();
		device.stopProcessing();
		QVERIFY2(recovered.open,
			qPrintable("the capture did not open after a failed allocation: " + recovered.reason));
	}

	//! cluster new-p12-321: the capture SOFTWARE-parameter allocation, the
	//! second site the finding names. Same contract: check the result, publish
	//! the capture unavailable, never call snd_pcm_sw_params_current() with a
	//! NULL parameter block.
	void captureSwParamsAllocationFailureIsPublished()
	{
		resetInjection();
		bool successful = false;
		AudioAlsa device(successful, Engine::audioEngine());
		QVERIFY(successful);

		// Everything up to the software parameters must run for real, so the
		// failure is the software allocation and nothing earlier.
		swParamsMallocFailures.store(1, std::memory_order_release);
		device.startProcessing();

		const AudioInputPath::Live failed = AudioInputPath::live();
		device.stopProcessing();

		QVERIFY2(swParamsMallocFailures.load(std::memory_order_acquire) == 0,
			"the capture never allocated its software parameters");
		QVERIFY2(!failed.open,
			"the capture opened although its software parameters could not be allocated");
		QVERIFY2(failed.reason.contains("capture software parameters"),
			qPrintable("the allocation failure was not published: " + failed.reason));
	}

	//! cluster 5489: a read error that is not an overrun or a suspend cannot be recovered:
	//! the capture thread stops at once and the capture is published failed, not open.
	void permanentReadErrorStopsTheCapture()
	{
		const Outcome run = runUntilDecided(-ENODEV);
		QVERIFY2(run.reached, "the capture thread neither stopped nor kept reading");
		QVERIFY2(!run.spun && run.exited, qPrintable(QStringLiteral("the capture thread kept calling snd_pcm_readi() after an unrecoverable error: %1 calls").arg(run.reads)));
		QVERIFY2(run.reads == 1, qPrintable(QStringLiteral("the failed read was served %1 times").arg(run.reads)));
		QVERIFY2(!run.failed.open && run.failed.channels == 0, "the capture is still published open after an unrecoverable error");
		QVERIFY2(run.failed.reason.contains("fail", Qt::CaseInsensitive), qPrintable("the failure was not published: '" + run.failed.reason + "'"));
		QVERIFY2(!run.closed.open && run.closed.reason.contains("fail", Qt::CaseInsensitive),
			qPrintable("closing hid the failure: '" + run.closed.reason + "'"));
		QVERIFY2(run.reported && !run.loggedOnCapture, "the unrecoverable failure was not reported by exactly another thread");
		QVERIFY2(run.reopened, "the capture did not open on a start after the failure");
	}

	//! cluster 5489: a recovery whose prepare keeps failing is retried a few times
	//! (cluster 4584 needs one retry), then the capture thread stops.
	void failedRecoveriesStopTheCaptureAfterABudget()
	{
		const Outcome run = runUntilDecided(-EPIPE);
		QVERIFY2(run.reached, "the capture thread neither stopped nor kept reading");
		QVERIFY2(!run.spun && run.exited, qPrintable(QStringLiteral("the capture thread kept calling snd_pcm_readi() after an unrecoverable error: %1 calls").arg(run.reads)));
		QVERIFY2(run.reads >= 2 && run.reads <= kSpinBound, qPrintable(QStringLiteral("the retry budget is not a few: %1 reads").arg(run.reads)));
		QVERIFY2(run.failed.overruns >= run.overrunsBefore + 2, "the failed recoveries were not counted");
		QVERIFY2(!run.failed.open, "the capture is still published open after its recovery failed for good");
		QVERIFY2(run.failed.reason.contains("fail", Qt::CaseInsensitive), qPrintable("the failure was not published: '" + run.failed.reason + "'"));
		QVERIFY2(run.reported && run.recoveryReported && !run.loggedOnCapture,
			"the failure and the failed recovery were not both reported by a thread that is not the capture thread");
	}

	//! cluster 5489: guard. A read failing because the capture is being closed
	//! (-EBADFD on a dropped PCM) is not a failure: the capture is just closed.
	void closingIsNotReportedAsAFailure()
	{
		resetInjection();
		QSemaphore entered, gate;
		inRead = &entered;
		releaseCapture = &gate;
		badfdAfterDrop.store(true, std::memory_order_release);
		clearPrinted();
		bool successful = false;
		AudioAlsa device(successful, Engine::audioEngine());
		QVERIFY(successful);
		device.startProcessing();
		const bool inside = entered.tryAcquire(1, 5000);
		device.stopProcessing();  // the drop releases the parked read, which fails with the stop flag set
		const AudioInputPath::Live closed = AudioInputPath::live();
		const bool reported = printedByAnotherThread("unrecoverable") || printedByCaptureThread("unrecoverable");
		resetInjection();
		QVERIFY2(inside, "the capture thread never reached its read");
		QVERIFY2(!closed.open && closed.reason == "closed", qPrintable("closing was published as '" + closed.reason + "'"));
		QVERIFY2(!reported, "closing the capture was reported as an unrecoverable failure");
	}

private:
	static void clearPrinted()
	{
		std::lock_guard<std::mutex> guard(printMutex());
		printedLines().clear();
	}

	//! What a permanent-error slot measures: every read fails with `error`; wait (on a
	//! semaphore, no polling) until the capture thread exited or kept spinning; snapshot; close; restart.
	struct Outcome
	{
		bool reached = false, spun = false, exited = false, reported = false, recoveryReported = false, loggedOnCapture = false, reopened = false;
		int reads = 0;
		std::uint64_t overrunsBefore = 0;
		AudioInputPath::Live failed, closed;
	};

	static Outcome runUntilDecided(int error)
	{
		Outcome out;
		resetInjection();
		QSemaphore decidedSem, gate;
		decided = &decidedSem;
		releaseCapture = &gate;
		clearPrinted();
		permanentReadError.store(error, std::memory_order_release);
		bool successful = false;
		AudioAlsa device(successful, Engine::audioEngine());
		if (!successful) { resetInjection(); return out; }
		out.overrunsBefore = AudioInputPath::live().overruns;
		device.startProcessing();
		// A safety bound only: the outcome is never judged by a duration.
		out.reached = decidedSem.tryAcquire(1, 5000);
		out.spun = spinDetected.load(std::memory_order_acquire);
		out.exited = captureThreadExited.load(std::memory_order_acquire);
		out.reads = readiCalls.load(std::memory_order_acquire);
		out.failed = AudioInputPath::live();
		device.stopProcessing();
		out.closed = AudioInputPath::live();
		out.reported = printedByAnotherThread("unrecoverable");
		out.recoveryReported = printedByAnotherThread("Can't recover capture from overrun");
		out.loggedOnCapture = printedByCaptureThread("unrecoverable");
		// Reconfiguration: the failure left nothing behind, so a later start opens.
		resetInjection();
		device.startProcessing();
		out.reopened = AudioInputPath::live().open;
		device.stopProcessing();
		resetInjection();
		return out;
	}

	//! Each of the tests below starts from the same, unarmed state: no fault
	//! armed, no parked read and no counter carried over from an earlier slot.
	static void resetInjection()
	{
		hwParamsMallocFailures.store(0, std::memory_order_release);
		swParamsMallocFailures.store(0, std::memory_order_release);
		readiCalls.store(0, std::memory_order_release);
		prepareShouldFail.store(false, std::memory_order_release);
		errorPathReached = nullptr;
		releaseCapture = nullptr;
		permanentReadError.store(0, std::memory_order_release);
		capturePcm.store(nullptr, std::memory_order_release);
		for (auto* flag : {&capturePrepareFails, &captureDropped, &spinDetected, &captureThreadExited, &badfdAfterDrop}) { flag->store(false, std::memory_order_release); }
		decided = nullptr;
		inRead = nullptr;
	}
};

QTEST_GUILESS_MAIN(AudioAlsaCaptureErrorTest)

#include "AudioAlsaCaptureErrorTest.moc"
