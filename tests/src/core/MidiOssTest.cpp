/* Copyright (c) 2026 Zene Studio contributors; GPL-2.0-or-later. */

#include <QtTest>

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <thread>
#include <type_traits>

#include <QSemaphore>
#include <QTemporaryDir>
#include <QThread>

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef F_SETPIPE_SZ
#define F_SETPIPE_SZ 1031
#endif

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
int pipeInterruptionsLeft = 0;
bool failDeviceWrites = false;
//! Device writes the write seam refuses with EAGAIN before accepting bytes.
int eagainWrites = 0;

std::atomic<int> pollCalls{0};
short pollReventsToReport = 0;
int pollFailureErrno = 0;
constexpr int pollSafetyLimit = 100;
//! When set, the poll seam always reports POLLIN on the device with no data behind it,
//! so the reader reaches its device read() on every round. On a blocking descriptor
//! that read never returns; on a non-blocking one it answers EAGAIN.
bool pollForcePolin = false;
QSemaphore pollEntered;

void resetDevice()
{
	pollCalls = 0;
	pollReventsToReport = 0;
	pollFailureErrno = 0;
	pollForcePolin = false;
	pollEntered.tryAcquire(pollEntered.available());
	eagainWrites = 0;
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
	pipeInterruptionsLeft = 0;
	failDeviceWrites = false;
}

//! Waits (bounded) until the client's refused-output counter reaches `expected`.
bool overflowReaches(const lmms::MidiOss& midi, std::uint64_t expected)
{
	const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	while (midi.outputQueueOverflowCount() != expected)
	{
		if (std::chrono::steady_clock::now() > limit) { return false; }
		std::this_thread::yield();
	}
	return true;
}

//! Releases the stalled writer's gate exactly once: on the explicit release, or on
//! destruction when an assertion has already failed - so a failing test leaves no
//! detached writer blocked in the stub for the next test to trip over.
struct WriteGateRelease
{
	bool released = false;
	void release()
	{
		if (!released)
		{
			released = true;
			writeGate.release();
		}
	}
	~WriteGateRelease() { release(); }
};
} // namespace

extern "C" ssize_t zeneOssDeviceWrite(int, const void* buf, size_t size)
{
	++ossWriteCalls;
	writerThread = QThread::currentThread();
	if (failDeviceWrites)
	{
		errno = EIO;
		return -1;
	}
	if (eagainWrites > 0)
	{
		--eagainWrites;
		errno = EAGAIN;
		return -1;
	}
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

//! Stands in for sendByte()'s pipe write. Interruption is scripted here because a
//! non-blocking write cannot be interrupted deterministically from outside: the
//! scripted failures return -1/EINTR without writing, exactly as a signal
//! interrupting the real write would. Otherwise the real ::write runs.
extern "C" ssize_t zeneOssPipeWrite(int fd, const void* buf, size_t size)
{
	if (pipeInterruptionsLeft > 0)
	{
		--pipeInterruptionsLeft;
		errno = EINTR;
		return -1;
	}
	return ::write(fd, buf, size);
}

//! Stands in for the reader's poll(). Reports `pollReventsToReport` (no POLLIN) on every
//! call, as a vanished device does. A reader that keeps polling is ended by the safety
//! limit (a poll error that is not EINTR), so a spinning reader fails the test instead of
//! hanging it - no timing involved.
extern "C" int zeneOssDevicePoll(struct pollfd* fds, nfds_t count, int timeoutMs)
{
	if (pollForcePolin)
	{
		++pollCalls;
		pollEntered.release();
		fds[0].revents = POLLIN;
		if (count > 1) { fds[1].revents = 0; }
		return 1;
	}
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

//! Deletes the client on its own thread and reports whether the destructor finished.
//! If it did not finish, `unblockIfStuck` releases whatever the reader is stuck in (a
//! FIFO byte for a blocked device read) so the deleter can be joined and the test
//! process can exit; the caller then fails on the returned false.
bool deleteClient(TestMidiOss* midi, const std::function<void(TestMidiOss*)>& unblockIfStuck)
{
	QSemaphore destroyed;
	std::thread deleter([midi, &destroyed] {
		delete midi;
		destroyed.release();
	});
	bool finished = destroyed.tryAcquire(1, 5000);
	if (!finished)
	{
		unblockIfStuck(midi);
	}
	deleter.join();
	return finished;
}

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

	//! A pipe write interrupted by a signal wrote nothing, so the same byte must be
	//! retried - not lost, and not counted as refused.
	void interruptedPipeWriteIsRetried()
	{
		QTemporaryDir tempDir;
		QVERIFY(tempDir.isValid());
		const QString path = tempDir.filePath("oss-dev.bin");
		{ QFile f(path); QVERIFY(f.open(QIODevice::WriteOnly)); f.close(); }
		qputenv("MIDIDEV", QFile::encodeName(path));
		resetDevice();
		pipeInterruptionsLeft = 2;
		{
			TestMidiOss midi;
			midi.sendByte(0x90);
			QVERIFY(bytesWritten.tryAcquire(1, 5000));
			QCOMPARE(deviceBytes, QByteArray::fromHex("90"));
			QCOMPARE(midi.outputQueueOverflowCount(), std::uint64_t{0});
		}
		qunsetenv("MIDIDEV");
	}

	//! The output pipe's write end is non-blocking, so when the pipe is full ::write
	//! fails with EAGAIN. sendByte() must not wait for space (its caller may be the
	//! audio thread) and must not lose the byte silently: the refused bytes are
	//! counted in outputQueueOverflowCount(), and the bytes that did queue are
	//! still delivered in order once the stalled writer resumes. The writer is
	//! held in its first device write, so nothing drains the pipe while it fills;
	//! the queued byte count is read back with FIONREAD, so the expectation needs
	//! no assumption about the kernel's pipe capacity.
	void fullOutputPipeCountsDroppedBytes()
	{
		QTemporaryDir tempDir;
		QVERIFY(tempDir.isValid());
		const QString path = tempDir.filePath("oss-dev.bin");
		{ QFile f(path); QVERIFY(f.open(QIODevice::WriteOnly)); f.close(); }
		qputenv("MIDIDEV", QFile::encodeName(path));
		resetDevice();
		stallWrites = 1;
		{
			TestMidiOss midi;
			WriteGateRelease gate;
			midi.sendByte(0x90);
			QVERIFY(writeStarted.tryAcquire(1, 5000));
			const int pipeCapacity = ::fcntl(midi.m_outPipe[1], F_SETPIPE_SZ, 4096);
			QVERIFY(pipeCapacity >= 4096);
			const int toSend = pipeCapacity + 2048;
			for (int i = 0; i < toSend; ++i) { midi.sendByte(0x7F); }
			int queuedBytes = 0;
			QCOMPARE(::ioctl(midi.m_outPipe[0], FIONREAD, &queuedBytes), 0);
			QVERIFY(queuedBytes > 0);
			QVERIFY(queuedBytes < toSend);
			const std::uint64_t dropped = midi.outputQueueOverflowCount();
			QCOMPARE(dropped, static_cast<std::uint64_t>(toSend - queuedBytes));
			QVERIFY(dropped > 0);
			gate.release();
			QVERIFY(bytesWritten.tryAcquire(1 + queuedBytes, 5000));
			QByteArray expected;
			expected.append(static_cast<char>(0x90));
			expected.append(queuedBytes, static_cast<char>(0x7F));
			QCOMPARE(deviceBytes, expected);
			QCOMPARE(midi.outputQueueOverflowCount(), dropped);
		}
		qunsetenv("MIDIDEV");
	}

	//! Bytes the writer read from the pipe but the device never took (its write
	//! failed for good) are undelivered, not silently discarded: they are counted
	//! in the same refused-output counter.
	void deviceWriteFailureCountsUndeliveredBytes()
	{
		QTemporaryDir tempDir;
		QVERIFY(tempDir.isValid());
		const QString path = tempDir.filePath("oss-dev.bin");
		{ QFile f(path); QVERIFY(f.open(QIODevice::WriteOnly)); f.close(); }
		qputenv("MIDIDEV", QFile::encodeName(path));
		resetDevice();
		failDeviceWrites = true;
		{
			TestMidiOss midi;
			midi.sendByte(0x90);
			midi.sendByte(0x3C);
			midi.sendByte(0x7F);
			QVERIFY(overflowReaches(midi, std::uint64_t{3}));
			QVERIFY(deviceBytes.isEmpty());
			QCOMPARE(midi.outputQueueOverflowCount(), std::uint64_t{3});
		}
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

	//! A write the device refuses with EAGAIN (a full buffer on the non-blocking
	//! descriptor the reader shares) must be retried, not dropped.
	void deviceWriteRetriesAfterEagain()
	{
		QTemporaryDir tempDir;
		QVERIFY(tempDir.isValid());
		const QString path = tempDir.filePath("oss-dev.bin");
		{ QFile f(path); QVERIFY(f.open(QIODevice::WriteOnly)); f.close(); }
		qputenv("MIDIDEV", QFile::encodeName(path));
		resetDevice();
		eagainWrites = 3;
		bool delivered = false;
		QByteArray seen;
		int calls = 0;
		{
			TestMidiOss midi;
			midi.sendByte(0x90);
			delivered = bytesWritten.tryAcquire(1, 5000);
			seen = deviceBytes;
			calls = ossWriteCalls;
		}
		QVERIFY2(delivered, "a byte refused with EAGAIN was never delivered");
		QCOMPARE(seen, QByteArray::fromHex("90"));
		QCOMPARE(calls, 4); // three refusals, then the accepting write
		qunsetenv("MIDIDEV");
	}

	//! Shutdown must join a reader that is in its device-read path, not only one
	//! blocked in poll(). The poll seam always reports POLLIN with no data behind
	//! it, so every round reaches the real read() on the FIFO: a blocking
	//! descriptor stays there forever, a non-blocking one answers EAGAIN and the
	//! reader cycles to its next poll, where the quit flag stops it. Two poll
	//! entries prove the reader completed its first read and came round again
	//! before the delete starts.
	void shutdownJoinsAReaderInTheDeviceReadPath()
	{
		QTemporaryDir tempDir;
		QVERIFY(tempDir.isValid());
		const QString path = tempDir.filePath("oss-fifo-read");
		const QByteArray encoded = QFile::encodeName(path);
		QCOMPARE(::mkfifo(encoded.constData(), 0600), 0);
		qputenv("MIDIDEV", encoded);
		resetDevice();
		pollForcePolin = true;
		auto* midi = new TestMidiOss;
		const bool enteredTwice = pollEntered.tryAcquire(2, 5000);
		const auto unblockByFeedingFifo = [path](TestMidiOss*) {
			const int fd = ::open(QFile::encodeName(path).constData(), O_RDWR);
			if (fd >= 0)
			{
				const unsigned char byte = 0x90;
				[[maybe_unused]] const ssize_t fed = ::write(fd, &byte, 1);
				::close(fd);
			}
		};
		const bool finished = deleteClient(midi, unblockByFeedingFifo);
		QVERIFY2(enteredTwice, "reader never completed a device read and polled again");
		QVERIFY2(finished, "the destructor did not finish while the reader was in the device read path");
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
