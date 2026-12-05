/* Copyright (c) 2026 Zene Studio contributors; GPL-2.0-or-later. */

/*! Cluster new-p9-279: a MIDI worker's shutdown JOINS the worker, and never terminates it.
 *
 *  Each of the three raw-MIDI clients stopped its reader with a timed wait and then
 *  QThread::terminate() when that wait ran out. The stop now wakes the worker (a self-pipe
 *  for the OSS and sndio readers, a stop event for the JACK worker) and joins it.
 *
 *  What the cases check is the worker's own exit. A worker that is still inside its wait
 *  when the destructor starts must come back from that wait and run its last statement -
 *  which a terminated thread never does - and the destructor must have waited for it,
 *  because the exit is already visible when the destructor returns.
 *
 *  Determinism: the waits are injected through the clients' own seams (the zeneOssDevice*
 *  hooks, the mio_* entry points) or through a QThread::run() override; every release point
 *  is a semaphore. The slow waits are 1500 ms, which is longer than the old destructor's
 *  1000 ms grace and shorter than the fix's 2000 ms warn bound: the outcome is a branch in
 *  the product (terminate versus join), chosen by constants, not by the machine's speed.
 */

#include <QtTest>

#include <atomic>
#include <cstddef>
#include <cstdlib>

#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>

#include <QSemaphore>
#include <QTemporaryDir>
#include <QThread>

#include "lmmsconfig.h"

namespace
{

//! Longer than the old destructor's 1000 ms grace, shorter than the fix's 2000 ms bound.
constexpr int SlowWaitMs = 1500;
//! A wait that outlasts every product bound: only the shutdown wake ends it.
constexpr int HeldWaitMs = 10000;

//! A quiet descriptor pair. A worker blocked on it never becomes ready on its own.
int gatePipe[2] = { -1, -1 };

//! State a slow worker shares with its test; global because the base constructor starts
//! the worker before any member of the subclass is initialised.
struct WorkerState
{
	QSemaphore entered;
	std::atomic<bool> exited{false};
};

WorkerState* g_worker = nullptr;

} // namespace

#ifdef LMMS_HAVE_OSS
#include "MidiOss.h"

namespace
{

std::atomic<int> ossPollReturns{0};
std::atomic<bool> ossWakeObserved{false};
QSemaphore ossPollEntered;

void resetOssDevice()
{
	ossPollReturns = 0;
	ossWakeObserved = false;
	ossPollEntered.tryAcquire(ossPollEntered.available());
}

} // namespace

//! The reader's poll, held for far longer than any product bound: the device (a quiet
//! FIFO) never reports POLLIN, so only the client's own stop wake can end this call.
extern "C" int zeneOssDevicePoll(struct pollfd* fds, nfds_t count, int)
{
	ossPollEntered.release();
	const int ret = ::poll(fds, count, HeldWaitMs);
	if (ret > 0 && count >= 2 && fds[count - 1].revents != 0)
	{
		ossWakeObserved = true;
	}
	++ossPollReturns;
	return ret;
}

extern "C" int zeneOssDeviceClose(int fd)
{
	return ::close(fd);
}

extern "C" ssize_t zeneOssDeviceWrite(int, const void*, std::size_t size)
{
	return static_cast<ssize_t>(size);
}
#endif // LMMS_HAVE_OSS

#ifdef LMMS_HAVE_SNDIO
#include <sndio.h>

#include "MidiSndio.h"

namespace
{

int fakeSndioHandleStorage = 0;
int sndioCloseCalls = 0;

mio_hdl* fakeSndioHandle()
{
	return reinterpret_cast<mio_hdl*>(&fakeSndioHandleStorage);
}

//! A reader that cannot leave its wait quickly: it is inside a cancellable wait when the
//! destructor starts, and it records its own exit only if it is woken or times out.
class SlowSndioReader final : public lmms::MidiSndio
{
public:
	void run() override
	{
		g_worker->entered.release();
		struct pollfd gate = { gatePipe[0], POLLIN, 0 };
		::poll(&gate, 1, SlowWaitMs);
		g_worker->exited.store(true);
	}
};

} // namespace

extern "C" mio_hdl* mio_open(const char*, unsigned int, int) { return fakeSndioHandle(); }
extern "C" void mio_close(mio_hdl*) { ++sndioCloseCalls; }
extern "C" int mio_eof(mio_hdl*) { return 0; }
extern "C" size_t mio_write(mio_hdl*, const void*, size_t size) { return size; }
extern "C" size_t mio_read(mio_hdl*, void*, size_t) { return 0; }
extern "C" int mio_pollfd(mio_hdl*, struct pollfd*, int) { return 0; }
extern "C" int mio_revents(mio_hdl*, struct pollfd*) { return 0; }
#endif // LMMS_HAVE_SNDIO

#ifdef LMMS_HAVE_JACK
#include "Engine.h"
#include "MidiJack.h"

namespace
{

//! The JACK client's worker, in the same shape as the sndio one.
class SlowJackWorker final : public lmms::MidiJack
{
public:
	void run() override
	{
		g_worker->entered.release();
		struct pollfd gate = { gatePipe[0], POLLIN, 0 };
		::poll(&gate, 1, SlowWaitMs);
		g_worker->exited.store(true);
	}
};

} // namespace
#endif // LMMS_HAVE_JACK

class MidiWorkerShutdownTest : public QObject
{
	Q_OBJECT

private slots:
	void init()
	{
		QVERIFY(::pipe(gatePipe) == 0);
	}

	void cleanup()
	{
		for (int& fd : gatePipe)
		{
			if (fd >= 0) { ::close(fd); }
			fd = -1;
		}
	}

#ifdef LMMS_HAVE_OSS
	//! The reproduced defect: the reader is inside a device wait that does not time out.
	//! Shutdown must end that wait through the client's own stop pipe and join the reader;
	//! the old path waited 1000 ms and then terminated the thread inside poll().
	void ossShutdownWakesTheReaderOutOfItsDeviceWait()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QByteArray path = QFile::encodeName(dir.filePath(QStringLiteral("oss-midi")));
		QVERIFY(::mkfifo(path.constData(), 0600) == 0);
		qputenv("MIDIDEV", path);
		resetOssDevice();

		auto* client = new lmms::MidiOss();
		QVERIFY(client->isRunning());
		if (!ossPollEntered.tryAcquire(1, HeldWaitMs))
		{
			delete client;
			QFAIL("the reader never reached its device poll");
		}
		delete client;
		qunsetenv("MIDIDEV");

		QCOMPARE(ossPollReturns.load(), 1);
		QVERIFY2(ossWakeObserved.load(), "the reader left its wait without the stop pipe");
	}
#endif // LMMS_HAVE_OSS

#ifdef LMMS_HAVE_SNDIO
	//! A reader that is still finishing when the destructor starts is waited out: its last
	//! statement runs, so the destructor joined it. The old path terminated it after 1000 ms
	//! and that statement never ran.
	void sndioShutdownJoinsASlowReaderInsteadOfTerminatingIt()
	{
		WorkerState state;
		g_worker = &state;

		auto* client = new SlowSndioReader();
		QVERIFY(client->isRunning());
		if (!state.entered.tryAcquire(1, HeldWaitMs))
		{
			delete client;
			QFAIL("the reader never entered its wait");
		}
		delete client;
		g_worker = nullptr;

		QVERIFY2(state.exited.load(), "the reader was terminated instead of joined");
	}
#endif // LMMS_HAVE_SNDIO

#ifdef LMMS_HAVE_JACK
	//! The same contract for the JACK worker. No JACK server is needed: Engine::init(true)
	//! builds the dummy device, so the client opens no JACK connection and the case starts
	//! the worker itself.
	void jackShutdownJoinsASlowWorkerInsteadOfTerminatingIt()
	{
		lmms::Engine::init(true);
		auto engineGuard = qScopeGuard([] { lmms::Engine::destroy(); });

		WorkerState state;
		g_worker = &state;

		auto* client = new SlowJackWorker();
		if (!client->isRunning())
		{
			client->start();
		}
		QVERIFY(client->isRunning());
		if (!state.entered.tryAcquire(1, HeldWaitMs))
		{
			delete client;
			QFAIL("the worker never entered its wait");
		}
		delete client;
		g_worker = nullptr;

		QVERIFY2(state.exited.load(), "the worker was terminated instead of joined");
	}
#endif // LMMS_HAVE_JACK
};

QTEST_GUILESS_MAIN(MidiWorkerShutdownTest)

#include "MidiWorkerShutdownTest.moc"
