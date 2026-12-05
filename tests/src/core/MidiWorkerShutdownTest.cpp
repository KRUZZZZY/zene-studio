/* Copyright (c) 2026 Zene Studio contributors; GPL-2.0-or-later. */

/*! Cluster new-p9-279: a MIDI worker's shutdown JOINS the worker, and never terminates it.
 *
 *  Each of the three raw-MIDI clients stopped its reader with a timed wait and then
 *  QThread::terminate() when that wait ran out. The stop now wakes the worker (a self-pipe
 *  for the OSS and sndio readers, a stop event for the JACK worker) and joins it.
 *
 *  Every case runs the client's REAL worker, unsubclassed. The wait the worker blocks in is
 *  held through the client's own weak seam (zeneOssDevicePoll, zeneSndioPoll,
 *  zeneJackStopWait), and the hook records what that wait was handed and how it ended:
 *    - the poll returned exactly once, and it returned because the LAST entry of its set
 *      (the stop pipe) became readable - not because the held timeout expired;
 *    - the JACK wait ended because its stop event got a permit, not because it timed out;
 *    - after the wake the hook keeps the worker busy for TailMs, and the worker's tail
 *      (the statement after the wait) must have run, and the thread's finished signal must
 *      have fired, by the time the destructor returns. A terminated worker never gets there.
 *  No assertion reads a clock. The only time constants are branch selectors: the held wait
 *  (10 s) outlasts every product bound, and TailMs (2.5 s) outlasts the 2 s warn bound
 *  after which the old path terminated the thread.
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

//! A wait that outlasts every product bound: only the shutdown wake ends it.
constexpr int HeldWaitMs = 10000;
//! How long the worker stays busy after its wake. Longer than the 2000 ms warn bound at
//! which the old path terminated the thread, so a terminate() lands inside this tail.
constexpr unsigned long TailMs = 2500;

//! A quiet descriptor pair. A device that polls on it never becomes ready on its own.
int gatePipe[2] = { -1, -1 };

//! What one held wait saw. The hooks run on the worker thread; the test reads after the
//! destructor joined, so the atomics only need to be visible, not ordered.
struct HeldWait
{
	QSemaphore entered;
	std::atomic<int> returns{0};
	//! The wait ended through its stop entry (poll) or its stop permit (JACK).
	std::atomic<bool> woken{false};
	//! The statement after the wait ran: the worker was not cut off after its wake.
	std::atomic<bool> tailDone{false};

	void reset()
	{
		entered.tryAcquire(entered.available());
		returns = 0;
		woken = false;
		tailDone = false;
	}

	//! Holds a poll for HeldWaitMs. It is woken only when the LAST entry of the set - the
	//! stop pipe, which is never the quiet device descriptor - reports an event.
	int holdPoll(struct pollfd* fds, nfds_t count)
	{
		entered.release();
		const int ret = ::poll(fds, count, HeldWaitMs);
		if (ret > 0 && count >= 2 && fds[count - 1].revents != 0 && fds[count - 1].fd != gatePipe[0])
		{
			woken = true;
		}
		finish();
		return ret;
	}

	//! The worker's work after the wait; slow only after a real wake.
	void finish()
	{
		if (woken) { QThread::msleep(TailMs); }
		tailDone = true;
		++returns;
	}
};

HeldWait g_held;

//! The destructor's outcome for a worker that was inside its held wait.
struct Teardown
{
	bool reachedWait = false;
	bool finishedBeforeReturn = false;
};

//! Deletes the client once its worker is inside the held wait, and says whether the
//! thread's finished signal had fired by the time the destructor returned (the signal is
//! emitted on the worker, before wait() can return).
template <class Client>
Teardown destroyHeldClient(Client* client)
{
	std::atomic<bool> finished{false};
	QObject::connect(client, &QThread::finished, client,
		[&finished] { finished.store(true); }, Qt::DirectConnection);
	Teardown out;
	out.reachedWait = g_held.entered.tryAcquire(1, HeldWaitMs);
	delete client;
	out.finishedBeforeReturn = finished.load();
	return out;
}

//! The shared assertions: one wait, ended by the stop, tail run, thread joined.
void verifyJoinedAfterStopWake(const Teardown& out)
{
	QVERIFY2(out.reachedWait, "the worker never reached its held wait");
	QCOMPARE(g_held.returns.load(), 1);
	QVERIFY2(g_held.woken.load(), "the wait ended without the stop entry (it timed out)");
	QVERIFY2(g_held.tailDone.load(), "the worker was terminated instead of joined");
	QVERIFY2(out.finishedBeforeReturn, "the destructor returned before the worker exited");
}

} // namespace

#ifdef LMMS_HAVE_OSS
#include "MidiOss.h"

//! The reader's poll, held for far longer than any product bound: the device (a quiet
//! FIFO) never reports POLLIN, so only the client's own stop wake can end this call.
extern "C" int zeneOssDevicePoll(struct pollfd* fds, nfds_t count, int)
{
	return g_held.holdPoll(fds, count);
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

mio_hdl* fakeSndioHandle()
{
	return reinterpret_cast<mio_hdl*>(&fakeSndioHandleStorage);
}

} // namespace

//! The reader's poll, held like the OSS one. mio_pollfd below hands the reader one quiet
//! device descriptor, so the stop pipe is the second and last entry.
extern "C" int zeneSndioPoll(struct pollfd* fds, nfds_t count, int)
{
	return g_held.holdPoll(fds, count);
}

extern "C" mio_hdl* mio_open(const char*, unsigned int, int) { return fakeSndioHandle(); }
extern "C" void mio_close(mio_hdl*) {}
extern "C" int mio_eof(mio_hdl*) { return 0; }
extern "C" size_t mio_write(mio_hdl*, const void*, size_t size) { return size; }
extern "C" size_t mio_read(mio_hdl*, void*, size_t) { return 0; }
extern "C" int mio_revents(mio_hdl*, struct pollfd*) { return 0; }
extern "C" int mio_pollfd(mio_hdl*, struct pollfd* pfd, int events)
{
	pfd->fd = gatePipe[0];
	pfd->events = static_cast<short>(events);
	pfd->revents = 0;
	return 1;
}
#endif // LMMS_HAVE_SNDIO

#ifdef LMMS_HAVE_JACK
#include "Engine.h"
#include "MidiJack.h"

//! The worker's stop wait, held. It is handed the stop event; the permit the destructor
//! releases is the only thing that can end it before HeldWaitMs.
extern "C" bool zeneJackStopWait(QSemaphore* stopEvent, int)
{
	g_held.entered.release();
	const bool acquired = stopEvent->tryAcquire(1, HeldWaitMs);
	if (acquired) { g_held.woken = true; }
	g_held.finish();
	return acquired;
}
#endif // LMMS_HAVE_JACK

class MidiWorkerShutdownTest : public QObject
{
	Q_OBJECT

private slots:
	void init()
	{
		QVERIFY(::pipe(gatePipe) == 0);
		g_held.reset();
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

		auto* client = new lmms::MidiOss();
		QVERIFY(client->isRunning());
		const Teardown out = destroyHeldClient(client);
		qunsetenv("MIDIDEV");
		verifyJoinedAfterStopWake(out);
	}
#endif // LMMS_HAVE_OSS

#ifdef LMMS_HAVE_SNDIO
	//! The real sndio reader (no subclass) polls its device entry and its stop pipe. The
	//! stop pipe, the last entry, must end that poll, and the destructor must join.
	void sndioStopPipeEndsTheHeldPollAndTheDestructorJoins()
	{
		auto* client = new lmms::MidiSndio();
		QVERIFY(client->isRunning());
		verifyJoinedAfterStopWake(destroyHeldClient(client));
	}
#endif // LMMS_HAVE_SNDIO

#ifdef LMMS_HAVE_JACK
	//! The real JACK worker waits on its stop event. The destructor's permit must end that
	//! wait (not the slice), and the destructor must join. No JACK server is needed:
	//! Engine::init(true) builds the dummy device, so the client opens no JACK connection
	//! and the case starts the worker itself.
	void jackStopPermitEndsTheHeldWaitAndTheDestructorJoins()
	{
		lmms::Engine::init(true);
		auto engineGuard = qScopeGuard([] { lmms::Engine::destroy(); });

		auto* client = new lmms::MidiJack();
		if (!client->isRunning())
		{
			client->start();
		}
		QVERIFY(client->isRunning());
		verifyJoinedAfterStopWake(destroyHeldClient(client));
	}
#endif // LMMS_HAVE_JACK
};

QTEST_GUILESS_MAIN(MidiWorkerShutdownTest)

#include "MidiWorkerShutdownTest.moc"
