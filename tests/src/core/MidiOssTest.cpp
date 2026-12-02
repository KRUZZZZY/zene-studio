/* Copyright (c) 2026 Zene Studio contributors; GPL-2.0-or-later. */

#include <QtTest>

#include <atomic>
#include <cstddef>
#include <memory>
#include <thread>
#include <type_traits>

#include <QSemaphore>
#include <QTemporaryDir>
#include <QThread>

#include <cerrno>
#include <poll.h>
#include <unistd.h>

#include "MidiClient.h"

#define private public
#include "MidiOss.h"
#undef private

namespace
{
int ossWriteCalls = 0;
QByteArray deviceBytes;
QSemaphore bytesWritten;
QThread* writerThread = nullptr;
int stallWrites = 0;
QSemaphore writeStarted;
QSemaphore writeGate;
int closeCalls = 0;
QByteArray closedBytes;
QSemaphore closed;

std::atomic<int> pollCalls{0};
short pollReventsToReport = 0;
int pollFailureErrno = 0;
constexpr int pollSafetyLimit = 100;

void resetDevice()
{
	pollCalls = 0;
	pollReventsToReport = 0;
	pollFailureErrno = 0;
	ossWriteCalls = 0;
	deviceBytes.clear();
	writerThread = nullptr;
	stallWrites = 0;
	closeCalls = 0;
	closedBytes.clear();
	bytesWritten.tryAcquire(bytesWritten.available());
	writeStarted.tryAcquire(writeStarted.available());
	writeGate.tryAcquire(writeGate.available());
	closed.tryAcquire(closed.available());
}
} // namespace

extern "C" ssize_t zeneOssDeviceWrite(int, const void* buf, size_t size)
{
	++ossWriteCalls;
	writerThread = QThread::currentThread();
	if (stallWrites > 0)
	{
		--stallWrites;
		writeStarted.release();
		writeGate.acquire();
	}
	deviceBytes.append(static_cast<const char*>(buf), static_cast<qsizetype>(size));
	bytesWritten.release(static_cast<int>(size));
	return static_cast<ssize_t>(size);
}

//! Stands in for the reader's poll(). Reports `pollReventsToReport` (no POLLIN) on every
//! call, as a vanished device does. A reader that keeps polling is ended by the safety
//! limit (a poll error that is not EINTR), so a spinning reader fails the test instead of
//! hanging it - no timing involved.
extern "C" int zeneOssDevicePoll(struct pollfd* fds, nfds_t count, int timeoutMs)
{
	if (pollFailureErrno != 0)
	{
		++pollCalls;
		errno = pollFailureErrno;
		return -1;
	}
	if (pollReventsToReport == 0)
	{
		return ::poll(fds, count, timeoutMs);
	}
	const int call = ++pollCalls;
	if (call >= pollSafetyLimit)
	{
		errno = EBADF;
		return -1;
	}
	fds[0].revents = pollReventsToReport;
	return 1;
}

extern "C" int zeneOssDeviceClose(int fd)
{
	++closeCalls;
	closedBytes = deviceBytes;
	const int result = ::close(fd);
	closed.release();
	return result;
}

class TestMidiOss final : public lmms::MidiOss
{
public:
	using lmms::MidiOss::sendByte;
};

class MidiOssTest : public QObject
{
	Q_OBJECT

private slots:
	void quitFlagIsAtomic()
	{
		QVERIFY((std::is_same_v<decltype(lmms::MidiOss::m_quit), std::atomic_bool>));
	}

	void failedOpenDoesNotWrite()
	{
		qputenv("MIDIDEV", "/definitely/not/a/device");
		resetDevice();
		TestMidiOss midi;
		midi.sendByte(0x90);
		QCOMPARE(ossWriteCalls, 0);
		qunsetenv("MIDIDEV");
	}

	void deviceWriteRunsOffTheCallerThread()
	{
		QTemporaryDir tempDir;
		QVERIFY(tempDir.isValid());
		const QString path = tempDir.filePath("oss-dev.bin");
		{ QFile f(path); QVERIFY(f.open(QIODevice::WriteOnly)); f.close(); }
		qputenv("MIDIDEV", QFile::encodeName(path));
		resetDevice();
		TestMidiOss midi;
		midi.sendByte(0x90);
		QVERIFY(bytesWritten.tryAcquire(1, 5000));
		QVERIFY(writerThread != nullptr);
		QVERIFY(writerThread != QThread::currentThread());
		QCOMPARE(deviceBytes, QByteArray::fromHex("90"));
		qunsetenv("MIDIDEV");
	}

	void queuedBytesReachTheDeviceInSendOrder()
	{
		QTemporaryDir tempDir;
		QVERIFY(tempDir.isValid());
		const QString path = tempDir.filePath("oss-dev.bin");
		{ QFile f(path); QVERIFY(f.open(QIODevice::WriteOnly)); f.close(); }
		qputenv("MIDIDEV", QFile::encodeName(path));
		resetDevice();
		TestMidiOss midi;
		midi.sendByte(0x90);
		midi.sendByte(0x3C);
		midi.sendByte(0x7F);
		QVERIFY(bytesWritten.tryAcquire(3, 5000));
		QCOMPARE(deviceBytes, QByteArray::fromHex("903C7F"));
		qunsetenv("MIDIDEV");
	}

	//! A device write that never returns must not hold teardown up, and the descriptor
	//! must NOT be closed while the writer is still inside that write: the writer owns
	//! the descriptor for as long as it may write to it, and closes it when it has
	//! written everything it was given. A teardown that closed the descriptor under the
	//! stalled writer would let the bytes queued behind it land on a closed - or, worse,
	//! a reused - descriptor.
	void stalledWriteTeardownKeepsTheDescriptorUntilTheWriterFinishes()
	{
		QTemporaryDir tempDir;
		QVERIFY(tempDir.isValid());
		const QString path = tempDir.filePath("oss-dev.bin");
		{ QFile f(path); QVERIFY(f.open(QIODevice::WriteOnly)); f.close(); }
		qputenv("MIDIDEV", QFile::encodeName(path));
		resetDevice();
		stallWrites = 1;
		{
			// The writer is held inside its first device write while two more bytes
			// queue behind it. The destructor gives up on the stalled writer after the
			// teardown grace period and returns; the writer is still inside the write.
			TestMidiOss midi;
			midi.sendByte(0x90);
			QVERIFY(writeStarted.tryAcquire(1, 5000));
			midi.sendByte(0x3C);
			midi.sendByte(0x7F);
		}

		// The descriptor is still the writer's: it was not closed under the stalled write.
		QCOMPARE(closeCalls, 0);

		// The write returns: the writer delivers the queued bytes and closes the
		// descriptor itself, exactly once.
		writeGate.release();
		QVERIFY(closed.tryAcquire(1, 5000));
		QCOMPARE(closeCalls, 1);
		QCOMPARE(closedBytes, QByteArray::fromHex("903C7F"));
		qunsetenv("MIDIDEV");
	}

	//! A device that reports POLLHUP / POLLERR / POLLNVAL without POLLIN has gone away. The
	//! reader must stop after the first such report instead of polling again at once.
	void readerStopsWhenPollReportsAVanishedDevice_data()
	{
		QTest::addColumn<int>("revents");
		QTest::newRow("POLLHUP") << int(POLLHUP);
		QTest::newRow("POLLERR") << int(POLLERR);
		QTest::newRow("POLLNVAL") << int(POLLNVAL);
	}

	void readerStopsWhenPollReportsAVanishedDevice()
	{
		QFETCH(int, revents);
		QTemporaryDir tempDir;
		QVERIFY(tempDir.isValid());
		const QString path = tempDir.filePath("oss-dev.bin");
		{ QFile f(path); QVERIFY(f.open(QIODevice::WriteOnly)); f.close(); }
		qputenv("MIDIDEV", QFile::encodeName(path));
		resetDevice();
		pollReventsToReport = static_cast<short>(revents);
		{
			TestMidiOss midi;
			QVERIFY(midi.wait(5000));
			QCOMPARE(pollCalls.load(), 1);
		}
		qunsetenv("MIDIDEV");
	}

	void readerReportsPermanentPollError()
	{
		QTemporaryDir tempDir;
		QVERIFY(tempDir.isValid());
		const QString path = tempDir.filePath("oss-dev.bin");
		{ QFile f(path); QVERIFY(f.open(QIODevice::WriteOnly)); f.close(); }
		qputenv("MIDIDEV", QFile::encodeName(path));
		resetDevice();
		pollFailureErrno = EIO;
		const QByteArray warning = "MidiOss: polling the MIDI input device failed (errno "
			+ QByteArray::number(EIO) + "); input is stopped";
		QTest::ignoreMessage(QtWarningMsg, warning.constData());
		{
			TestMidiOss midi;
			QVERIFY(midi.wait(5000));
			QCOMPARE(pollCalls.load(), 1);
		}
		qunsetenv("MIDIDEV");
	}

	void readerReportsPermanentReadError()
	{
		QTemporaryDir tempDir;
		QVERIFY(tempDir.isValid());
		qputenv("MIDIDEV", QFile::encodeName(tempDir.path()));
		resetDevice();
		pollReventsToReport = POLLIN;
		const QByteArray warning = "MidiOss: MIDI input read failed (errno "
			+ QByteArray::number(EISDIR) + "); input is stopped";
		QTest::ignoreMessage(QtWarningMsg, warning.constData());
		{
			TestMidiOss midi;
			QVERIFY(midi.wait(5000));
			QCOMPARE(pollCalls.load(), 1);
		}
		qunsetenv("MIDIDEV");
	}
};

QTEST_APPLESS_MAIN(MidiOssTest)
#include "MidiOssTest.moc"
