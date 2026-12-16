/* Copyright (c) 2026 Zene Studio contributors; GPL-2.0-or-later. */

/*! Q050-488: the ALSA raw-MIDI worker stops cooperatively.
 *
 *  The worker polled the device with a 10 s timeout while the destructor waited 1 s
 *  and then called QThread::terminate(), so closing an idle device always took a
 *  second and always killed the thread. The fakes below replace libasound's rawmidi
 *  entry points (the executable's definitions win over the shared library, the same
 *  technique as MidiOutQueueTest and AudioAlsaPollDescriptorTest): the "device" is a
 *  pipe that only the test writes to, so with no input the worker blocks in poll()
 *  exactly as on an idle real device. Hermetic; no ALSA hardware or sequencer needed. */

#include <QtTest>

#include <array>
#include <atomic>
#include <chrono>
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/syscall.h>
#include <thread>
#include <type_traits>
#include <unistd.h>

#include <QSemaphore>

#include "AllocationProbe.h"
#include "AudioDummy.h"
#include "AudioEngine.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#define private public
#include "MidiAlsaRaw.h"
#undef private
#include "MidiEventProcessor.h"
#include "MidiPort.h"
#include "McuSurface.h"
#include "RetroMidiRing.h"
#include "Song.h"
#include "Track.h"

namespace
{

struct FakeRawmidi
{
	std::atomic<bool> open{false};
};

FakeRawmidi g_input;
FakeRawmidi g_output;
int g_devicePipe[2] = {-1, -1};

std::atomic<int> g_openResult{0};
std::atomic<int> g_descriptorCount{1};
std::atomic<int> g_descriptorResult{1};
std::atomic<int> g_closeCalls{0};
std::atomic<int> g_callsOnClosedHandle{0};
std::atomic<int> g_writeCalls{0};
std::atomic<int> g_lastWritten{-1};
//! The bytes the device accepted, in the order it accepted them, and how many. The writer is
//! whichever thread calls snd_rawmidi_write(); a test synchronises on g_writeSignal to read them.
std::array<unsigned char, 4096> g_writtenBytes{};
std::atomic<int> g_writtenCount{0};
//! Released by every accepted write, so a test waits for the writer instead of for a duration.
QSemaphore g_writeSignal;
//! The thread a test drives the output path from (its "audio thread"), so the device can report
//! whether the write came from there - which is what BUG 12 is about.
std::atomic<std::thread::id> g_audioPathThread{};
std::atomic<bool> g_writtenFromAudioPath{false};
//! Writes to refuse with -EAGAIN ("the device buffer is full"), and how many were refused.
std::atomic<int> g_refuseWrites{0};
std::atomic<int> g_refusedWrites{0};
//! write() system calls made on the audio-path thread. The render hand-off must make none at all - not
//! to the device and not to the worker's wake pipe ("non-blocking" I/O is still I/O on that thread).
std::atomic<int> g_ioOnAudioPath{0};
//! The result the device's input side gives next (-EIO = it fails), so a test can end the input worker.
std::atomic<int> g_readResult{0};
//! The client whose final output accounting a test wants, read when the device is closed (that is the
//! last moment the client is still alive: fail-open clients and the shutdown flush both end there).
const lmms::MidiClient* g_countedClient = nullptr;
std::atomic<std::uint64_t> g_countAtClose{0};
std::atomic<bool> g_workerRunningAtClose{false};
const QThread* g_client = nullptr;

FakeRawmidi* fake(snd_rawmidi_t* handle)
{
	return reinterpret_cast<FakeRawmidi*>(handle);
}

void noteUse(snd_rawmidi_t* handle)
{
	if (handle == nullptr || !fake(handle)->open.load()) { ++g_callsOnClosedHandle; }
}

void resetDevice()
{
	g_openResult = 0;
	g_descriptorCount = 1;
	g_descriptorResult = 1;
	g_closeCalls = 0;
	g_callsOnClosedHandle = 0;
	g_writeCalls = 0;
	g_lastWritten = -1;
	g_writtenCount = 0;
	g_writtenFromAudioPath = false;
	g_audioPathThread = std::thread::id{};
	g_refuseWrites = 0;
	g_refusedWrites = 0;
	g_ioOnAudioPath = 0;
	g_readResult = 0;
	g_countedClient = nullptr;
	g_countAtClose = 0;
	g_workerRunningAtClose = false;
	g_client = nullptr;
	while (g_writeSignal.tryAcquire()) {}
}

} // namespace

extern "C" int snd_rawmidi_open(snd_rawmidi_t** input, snd_rawmidi_t** output, const char*, int)
{
	if (g_openResult.load() < 0) { return g_openResult.load(); }
	g_input.open = true;
	g_output.open = true;
	*input = reinterpret_cast<snd_rawmidi_t*>(&g_input);
	*output = reinterpret_cast<snd_rawmidi_t*>(&g_output);
	return 0;
}

extern "C" int snd_rawmidi_close(snd_rawmidi_t* handle)
{
	noteUse(handle);
	++g_closeCalls;
	// The last moment the client is still alive, so a test can read what it accounted for output.
	if (g_countedClient != nullptr) { g_countAtClose = g_countedClient->outputQueueOverflowCount(); }
	if (g_client != nullptr && g_client->isRunning()) { g_workerRunningAtClose = true; }
	fake(handle)->open = false;
	return 0;
}

extern "C" int snd_rawmidi_nonblock(snd_rawmidi_t* handle, int)
{
	noteUse(handle);
	return 0;
}

extern "C" int snd_rawmidi_poll_descriptors_count(snd_rawmidi_t* handle)
{
	noteUse(handle);
	return g_descriptorCount.load();
}

extern "C" int snd_rawmidi_poll_descriptors(snd_rawmidi_t* handle, pollfd* descriptors, unsigned int space)
{
	noteUse(handle);
	if (space >= 1) { descriptors[0] = {g_devicePipe[0], POLLIN, 0}; }
	return g_descriptorResult.load();
}

extern "C" int snd_rawmidi_poll_descriptors_revents(snd_rawmidi_t* handle, pollfd* descriptors, unsigned int,
		unsigned short* revents)
{
	noteUse(handle);
	*revents = descriptors[0].revents;
	return 0;
}

/*! Every write() any part of this executable makes, forwarded to the real system call. The client is
 *  built into this executable, so its ::write() resolves here: a hand-off that writes the device, the
 *  worker's wake pipe or anything else on the render thread is counted in g_ioOnAudioPath. BUG 12 is
 *  exactly about that call, and "non-blocking" does not move the I/O off the calling thread. */
extern "C" ssize_t write(int fd, const void* buffer, size_t size)
{
	if (g_audioPathThread.load() == std::this_thread::get_id()) { ++g_ioOnAudioPath; }
	return static_cast<ssize_t>(::syscall(SYS_write, fd, buffer, size));
}

extern "C" ssize_t snd_rawmidi_read(snd_rawmidi_t* handle, void* buffer, size_t size)
{
	noteUse(handle);
	if (g_readResult.load() < 0) { return g_readResult.load(); }
	if (buffer == nullptr || size == 0) { return 0; }
	const ssize_t n = ::read(g_devicePipe[0], buffer, size);
	return n < 0 ? -errno : n;
}

extern "C" ssize_t snd_rawmidi_write(snd_rawmidi_t* handle, const void* buffer, size_t size)
{
	noteUse(handle);
	++g_writeCalls;
	g_lastWritten = *static_cast<const unsigned char*>(buffer);
	// A full device buffer: ALSA's non-blocking write refuses and the client must keep the message.
	// The test arms a bounded number of refusals, so this always terminates.
	if (g_refuseWrites.load() > 0)
	{
		g_refuseWrites.fetch_sub(1);
		++g_refusedWrites;
		return -EAGAIN;
	}
	// Who reached the device. The audio path must never be the writer (BUG 12, cluster new-p12-118).
	if (g_audioPathThread.load() == std::this_thread::get_id()) { g_writtenFromAudioPath = true; }
	const auto* bytes = static_cast<const unsigned char*>(buffer);
	int written = g_writtenCount.load();
	for (size_t i = 0; i < size && written < static_cast<int>(g_writtenBytes.size()); ++i)
	{
		g_writtenBytes[written++] = bytes[i];
	}
	g_writtenCount.store(written);
	g_writeSignal.release();
	return static_cast<ssize_t>(size);
}

class TestMidiAlsaRaw final : public lmms::MidiAlsaRaw
{
public:
	using lmms::MidiAlsaRaw::processOutEvent;
	using lmms::MidiAlsaRaw::sendByte;
	using lmms::MidiAlsaRaw::stopWorker;
};

//! A port's event processor that holds the worker inside the dispatch until released.
class GatedProcessor final : public lmms::MidiEventProcessor
{
public:
	void processInEvent(const lmms::MidiEvent&, const lmms::TimePos&, lmms::f_cnt_t) override
	{
		++calls;
		entered.release();
		gate.acquire();
	}
	void processOutEvent(const lmms::MidiEvent&, const lmms::TimePos&, lmms::f_cnt_t) override {}

	std::atomic<int> calls{0};
	QSemaphore entered;
	QSemaphore gate;
};

class MidiAlsaRawShutdownTest : public QObject
{
	Q_OBJECT

private slots:
	void init()
	{
		resetDevice();
		QVERIFY(::pipe(g_devicePipe) == 0);
		QVERIFY(::fcntl(g_devicePipe[0], F_SETFL, ::fcntl(g_devicePipe[0], F_GETFL) | O_NONBLOCK) == 0);
	}

	void cleanup()
	{
		for (int& fd : g_devicePipe)
		{
			if (fd >= 0) { ::close(fd); }
			fd = -1;
		}
	}

	//! The worker reads m_quit while the destroying/stopping thread writes it, so the
	//! flag must be atomic: a plain bool is a data race, volatile or not (cluster
	//! new-p9-261). Deterministic: a type check, no timing or thread overlap needed.
	void quitFlagIsAtomic()
	{
		QVERIFY((std::is_same_v<decltype(lmms::MidiAlsaRaw::m_quit), std::atomic_bool>));
	}

	//! The reproduced hang. A worker blocked waiting for input must stop within the
	//! bound, repeatedly. The bound: after the stop request the worker finishes at most
	//! its 5 ms pacing sleep and returns from a poll the wake pipe has made readable, so
	//! well under 10 ms of work; 500 ms leaves room for a loaded machine and is half of
	//! the old 1000 ms wait, which every close of an idle device used to exhaust before
	//! QThread::terminate(). Before the change each close took >= 1000 ms.
	void closingAWorkerBlockedOnInputIsBounded()
	{
		constexpr auto bound = std::chrono::milliseconds(500);
		for (int round = 0; round < 5; ++round)
		{
			resetDevice();
			auto* client = new TestMidiAlsaRaw;
			g_client = client;
			QVERIFY(client->isRunning());
			QTest::qWait(50); // let the worker reach its blocking poll()
			const auto started = std::chrono::steady_clock::now();
			delete client;
			const auto took = std::chrono::steady_clock::now() - started;
			QVERIFY2(took < bound, qPrintable(QStringLiteral("round %1: close took %2 ms")
				.arg(round).arg(std::chrono::duration_cast<std::chrono::milliseconds>(took).count())));
			QCOMPARE(g_closeCalls.load(), 2);
			QVERIFY(!g_workerRunningAtClose.load());
			QCOMPARE(g_callsOnClosedHandle.load(), 0);
		}
	}

	//! Duplicate stop: stopWorker() twice and then the destructor (a third stop) join
	//! once, close each handle once and touch nothing that was closed.
	void duplicateStopIsHarmless()
	{
		{
			TestMidiAlsaRaw client;
			g_client = &client;
			QVERIFY(client.isRunning());
			QTest::qWait(50); // let the worker reach its blocking poll()
			const auto started = std::chrono::steady_clock::now();
			client.stopWorker();
			QVERIFY(!client.isRunning());
			QVERIFY(std::chrono::steady_clock::now() - started < std::chrono::milliseconds(500));
			client.stopWorker();
			QVERIFY(!client.isRunning());
			QCOMPARE(g_closeCalls.load(), 0); // stopping releases nothing; the destructor does
		}
		QCOMPARE(g_closeCalls.load(), 2);
		QVERIFY(!g_workerRunningAtClose.load());
		QCOMPARE(g_callsOnClosedHandle.load(), 0);
	}

	//! Partial startup failure: the device opens but has no poll descriptor, or the
	//! descriptors cannot be retrieved. No worker starts, both handles are closed once
	//! at once, the destructor closes nothing twice, and output is refused afterwards.
	void partialStartupFailureReleasesOnce_data()
	{
		QTest::addColumn<int>("count");
		QTest::addColumn<int>("retrieval");
		QTest::newRow("no descriptors") << 0 << 1;
		QTest::newRow("negative count") << -EIO << 1;
		QTest::newRow("retrieval fails") << 1 << -EIO;
	}

	void partialStartupFailureReleasesOnce()
	{
		QFETCH(int, count);
		QFETCH(int, retrieval);
		g_descriptorCount = count;
		g_descriptorResult = retrieval;
		{
			TestMidiAlsaRaw client;
			QVERIFY(!client.isRunning());
			QCOMPARE(g_closeCalls.load(), 2);
			// Through the production entry point, not the encoder: what a sender offers has to be
			// refused without touching ALSA, whether or not a writer thread exists.
			client.processOutEvent(lmms::MidiEvent(lmms::MidiNoteOn, 0, 60, 100), lmms::TimePos(), nullptr);
			QCOMPARE(g_writeCalls.load(), 0);
		}
		QCOMPARE(g_closeCalls.load(), 2);
		QCOMPARE(g_callsOnClosedHandle.load(), 0);
	}

	//! The device never opened: nothing is started, nothing is closed, and output offered to it is
	//! dropped instead of reaching ALSA with a null handle. Driven through the production entry point,
	//! so what is checked is the path a track's note takes.
	void failedOpenStartsNothingAndDropsOutput()
	{
		g_openResult = -ENOENT;
		{
			TestMidiAlsaRaw client;
			QVERIFY(!client.isRunning());
			client.processOutEvent(lmms::MidiEvent(lmms::MidiNoteOn, 0, 60, 100), lmms::TimePos(), nullptr);
			QCOMPARE(g_writeCalls.load(), 0);
			client.stopWorker();
		}
		QCOMPARE(g_writeCalls.load(), 0);
		QCOMPARE(g_closeCalls.load(), 0);
		QCOMPARE(g_callsOnClosedHandle.load(), 0);
	}

	//! An input failure must not stop output. The input worker ends on a read error (a real device can
	//! return one, and its handle stays open), and the output writer - a thread of its own - must still
	//! deliver what the tracks queue afterwards. Before the output writer existed the input worker was
	//! the only consumer, so output queued after this error was never written.
	void outputKeepsFlowingAfterAnInputFailure()
	{
		TestMidiAlsaRaw client;
		QVERIFY(client.isRunning());
		g_readResult = -EIO;
		const std::array<unsigned char, 3> incoming{0x90, 60, 100};
		QCOMPARE(::write(g_devicePipe[1], incoming.data(), incoming.size()), ssize_t{3});
		QVERIFY2(client.wait(5000), "the input worker did not end on the read error");
		QVERIFY(!client.isRunning());
		QCOMPARE(g_callsOnClosedHandle.load(), 0);   // only the input loop ended; the device is open

		g_audioPathThread = std::this_thread::get_id();
		client.processOutEvent(lmms::MidiEvent(lmms::MidiNoteOn, 0, 64, 100), lmms::TimePos(), nullptr);
		g_audioPathThread = std::thread::id{};
		QVERIFY2(g_writeSignal.tryAcquire(1, 5000),
			"output queued after the input worker ended was never delivered");
		QCOMPARE(g_writtenCount.load(), 3);
		QCOMPARE(int{g_writtenBytes[0]}, 0x90);
		QCOMPARE(int{g_writtenBytes[1]}, 64);
		QCOMPARE(int{g_writtenBytes[2]}, 100);
	}

	//! Transient backpressure: the device refuses the first attempts (its buffer was full), then takes
	//! the message. Nothing may be lost and nothing may be counted as lost - the retry keeps the whole
	//! message and writes it once the device is ready, before or during shutdown.
	void shutdownStillDeliversWhenTheDeviceAcceptsAgain()
	{
		{
			TestMidiAlsaRaw client;
			QVERIFY(client.isRunning());
			g_refuseWrites = 2;
			client.processOutEvent(lmms::MidiEvent(lmms::MidiNoteOn, 0, 67, 100), lmms::TimePos(), nullptr);
			QVERIFY2(g_writeSignal.tryAcquire(1, 5000), "the refused message was never written");
			QVERIFY2(g_refusedWrites.load() >= 1, "the test never made the device refuse a write");
			QCOMPARE(g_writtenCount.load(), 3);
			QCOMPARE(int{g_writtenBytes[1]}, 67);
			QCOMPARE(client.outputQueueOverflowCount(), std::uint64_t{0});  // retained, not lost
		}
		QCOMPARE(g_writtenCount.load(), 3);   // and still all of it after destruction
	}

	//! A device that keeps refusing: the shutdown flush retries for its bounded budget and then counts
	//! what it could not deliver, instead of closing the handle over a message in flight. The count is
	//! read while the client is still alive, at the moment the device is closed.
	void shutdownCountsWhatTheDeviceNeverTook()
	{
		{
			TestMidiAlsaRaw client;
			QVERIFY(client.isRunning());
			g_countedClient = &client;
			g_refuseWrites = 1 << 20;   // the device never takes anything again
			client.processOutEvent(lmms::MidiEvent(lmms::MidiNoteOn, 0, 60, 100), lmms::TimePos(), nullptr);
		}   // bounded flush here: it must return, and it must account for the message
		QCOMPARE(g_writtenCount.load(), 0);
		QVERIFY2(g_refusedWrites.load() >= 1, "the shutdown flush made no retry at all");
		QVERIFY2(g_countAtClose.load() >= 1,
			"the undeliverable message was dropped when the device was closed without being counted");
	}

	//! Delivery is unchanged: a note-on written to the device reaches the parser (seen
	//! through the client's retrospective capture), and the worker still stops quickly.
	void inputStillReachesTheParser()
	{
		TestMidiAlsaRaw client;
		g_client = &client;
		client.retroCapture().arm(true);
		const std::array<unsigned char, 3> noteOn{0x90, 60, 100};
		QCOMPARE(::write(g_devicePipe[1], noteOn.data(), noteOn.size()), ssize_t{3});
		std::array<lmms::RetroMidiEvent, 4> seen{};
		std::size_t n = 0;
		QTRY_VERIFY_WITH_TIMEOUT((n = client.retroCapture().ring().copyOut(seen.data(), seen.size())) == 1, 5000);
		QCOMPARE(int{seen[0].param1}, 60);
		QCOMPARE(int{seen[0].param2}, 100);
		client.retroCapture().arm(false);
	}

	//! The byte sink of the audio-thread entry point (processOutEvent -> MidiClientRaw's encoder ->
	//! sendByte) allocates and frees nothing - and, since cluster new-p12-118, hands nothing to ALSA
	//! either: it collects the message the sender thread is assembling, and the worker writes it
	//! (audioPathQueuesOutputInsteadOfWritingIt). Before that change sendByte() called
	//! snd_rawmidi_write() on this thread, which is the block the finding reports.
	void sendByteStaysAllocationFree()
	{
		TestMidiAlsaRaw client;
		g_audioPathThread = std::this_thread::get_id();
		g_ioOnAudioPath = 0;
		lmms::test::resetAllocationCount();
		lmms::test::tlCountAllocations = true;
		client.sendByte(0x90);   // the encoder's byte sink
		client.sendByte(0x3c);
		client.processOutEvent(lmms::MidiEvent(lmms::MidiNoteOn, 0, 60, 100), lmms::TimePos(), nullptr);
		lmms::test::tlCountAllocations = false;
		const int ioOnAudioPath = g_ioOnAudioPath.load();
		g_audioPathThread = std::thread::id{};
		QCOMPARE(lmms::test::tlAllocationCount, std::uint64_t{0});
		QCOMPARE(lmms::test::tlFreeCount, std::uint64_t{0});
		QCOMPARE(ioOnAudioPath, 0);
		QVERIFY2(!g_writtenFromAudioPath.load(), "the audio path wrote the MIDI device itself");
	}

	//! BUG 12 / cluster new-p12-118: the audio path must perform no I/O at all. snd_rawmidi_write() on a
	//! full or stalled device blocks for as long as the device takes, and a "non-blocking" wake write to
	//! the worker's pipe is still a system call on the render thread, so the message is only queued here
	//! and a thread of its own writes it. Nothing on this path allocates, frees, locks, waits or logs.
	//! Before this change the three bytes reached ALSA on this very thread (g_writtenFromAudioPath), and
	//! before the first public fix the pipe write was here too (g_ioOnAudioPath).
	void audioPathQueuesOutputInsteadOfWritingIt()
	{
		TestMidiAlsaRaw client;
		QVERIFY(client.isRunning());
		g_audioPathThread = std::this_thread::get_id();

		const lmms::MidiEvent noteOn(lmms::MidiNoteOn, 0, 60, 100);
		g_ioOnAudioPath = 0;
		lmms::test::resetAllocationCount();
		lmms::test::tlCountAllocations = true;
		client.processOutEvent(noteOn, lmms::TimePos(), nullptr);
		lmms::test::tlCountAllocations = false;
		const int ioOnAudioPath = g_ioOnAudioPath.load();
		g_audioPathThread = std::thread::id{};

		QCOMPARE(lmms::test::tlAllocationCount, std::uint64_t{0});
		QCOMPARE(lmms::test::tlFreeCount, std::uint64_t{0});
		QCOMPARE(ioOnAudioPath, 0);   // no write() of any kind ran on the render thread
		QVERIFY2(!g_writtenFromAudioPath.load(),
			"the audio path wrote the MIDI device itself: a full or stalled device blocks it there");
		QVERIFY2(g_writeSignal.tryAcquire(1, 5000), "the worker never wrote the queued message");
		QCOMPARE(g_writtenCount.load(), 3);
		QCOMPARE(int{g_writtenBytes[0]}, 0x90);
		QCOMPARE(int{g_writtenBytes[1]}, 60);
		QCOMPARE(int{g_writtenBytes[2]}, 100);
		QCOMPARE(client.outputQueueOverflowCount(), std::uint64_t{0});
	}

	//! The failure path: the device's buffer is full (-EAGAIN) when the worker first offers the
	//! message. No byte may be lost and no message may be split, so the rest is kept and written
	//! once the device takes it. The old code ignored snd_rawmidi_write()'s result and dropped it.
	void fullDeviceBufferKeepsTheMessageForTheWorker()
	{
		TestMidiAlsaRaw client;
		QVERIFY(client.isRunning());
		g_audioPathThread = std::this_thread::get_id();
		g_refuseWrites = 1;

		client.processOutEvent(lmms::MidiEvent(lmms::MidiNoteOn, 0, 60, 100), lmms::TimePos(), nullptr);

		QVERIFY2(!g_writtenFromAudioPath.load(), "the audio path wrote the MIDI device itself");
		QVERIFY2(g_writeSignal.tryAcquire(1, 5000), "the worker never retried the refused message");
		QVERIFY2(g_refusedWrites.load() >= 1, "the test never made the device refuse a write");
		QCOMPARE(g_writtenCount.load(), 3);
		QCOMPARE(int{g_writtenBytes[0]}, 0x90);
		QCOMPARE(int{g_writtenBytes[1]}, 60);
		QCOMPARE(int{g_writtenBytes[2]}, 100);
	}

	//! The exhaustion path: a device that never takes anything leaves the hand-off full. The queue is
	//! bounded, so pushes past its capacity are refused and counted instead of blocking the caller or
	//! growing - a hand-off that lost the bound would allocate on the audio thread.
	void queueOverflowIsCountedAndTheAudioPathNeverBlocks()
	{
		TestMidiAlsaRaw client;
		QVERIFY(client.isRunning());
		g_refuseWrites = 1 << 20;   // the writer can never get past the first message
		const lmms::MidiEvent noteOn(lmms::MidiNoteOn, 0, 60, 100);
		for (int i = 0; i < 4096; ++i)
		{
			client.processOutEvent(noteOn, lmms::TimePos(), nullptr);
		}
		QVERIFY2(client.outputQueueOverflowCount() > 0,
			"the output hand-off neither refused nor counted the events past its capacity");
	}

	//! Callback ownership: stopInput() is the point after which a port may be destroyed.
	//! The worker is held INSIDE a port's dispatch; stopInput() must not return until that
	//! dispatch has finished, and no event written afterwards reaches the port. Without it,
	//! the port (and the client's port list) could be torn down under a running dispatch.
	void stopInputWaitsForAnInFlightDispatch()
	{
		lmms::Engine::init(true); // a MidiPort's models need the project journal
		auto engineGuard = qScopeGuard([] { lmms::Engine::destroy(); });
		TestMidiAlsaRaw client;
		g_client = &client;
		GatedProcessor processor;
		{
			lmms::MidiPort port(QStringLiteral("q050-488"), &client, &processor, nullptr, lmms::MidiPort::Mode::Input);
			const std::array<unsigned char, 3> noteOn{0x90, 60, 100};
			QCOMPARE(::write(g_devicePipe[1], noteOn.data(), noteOn.size()), ssize_t{3});
			QVERIFY(processor.entered.tryAcquire(1, 5000)); // the worker is inside the port's dispatch

			std::atomic<bool> stopped{false};
			std::thread stopper([&] { client.stopInput(); stopped = true; });
			// The dispatch is held by the gate, so a correct stopInput() cannot have returned;
			// the wait only gives one that does not wait for it the time to show it.
			std::this_thread::sleep_for(std::chrono::milliseconds(100));
			const bool returnedDuringDispatch = stopped.load();
			processor.gate.release();
			stopper.join();
			QVERIFY2(!returnedDuringDispatch, "stopInput() returned while a dispatch to the port was in flight");
			QVERIFY(stopped.load());
			QVERIFY(!client.isRunning());

			// Input after the stop is never dispatched.
			processor.gate.release(8);
			QCOMPARE(::write(g_devicePipe[1], noteOn.data(), noteOn.size()), ssize_t{3});
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
			QCOMPARE(processor.calls.load(), 1);
		} // the port is destroyed here, after stopInput(): nothing can be dispatching to it
		QCOMPARE(g_callsOnClosedHandle.load(), 0);
	}

	//! The shutdown order the review found wrong: Engine::destroy() cleared the project -
	//! destroying every track's MidiPort - while the raw worker was still running, and
	//! stopped it only later, in ~AudioEngine. A real engine with the raw client is built
	//! over the fake device; the moment the track's port is destroyed, the worker must
	//! already be stopped. Deterministic: it checks the order, not a lucky interleaving.
	void engineShutdownStopsRawInputBeforePortsAreDestroyed()
	{
		using namespace lmms;
		ConfigManager::inst()->setValue(QStringLiteral("audioengine"), QStringLiteral("audiodev"), AudioDummy::name());
		ConfigManager::inst()->setValue(QStringLiteral("audioengine"), QStringLiteral("mididev"), MidiAlsaRaw::name());
		Engine::init(false);
		auto* raw = dynamic_cast<MidiAlsaRaw*>(Engine::audioEngine()->midiClient());
		QVERIFY(raw != nullptr);
		QVERIFY(raw->isRunning());
		auto* surface = McuSurface::connect(QString(), QString());
		QVERIFY(surface != nullptr);
		std::atomic<bool> surfaceDestroyed{false};
		std::atomic<bool> workerRunningAtSurfaceTeardown{false};
		QObject::connect(surface, &QObject::destroyed, [&] {
			surfaceDestroyed = true;
			if (raw->isRunning()) { workerRunningAtSurfaceTeardown = true; }
		});

		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		std::atomic<int> portsDestroyed{0};
		std::atomic<bool> workerRunningAtPortTeardown{false};
		QObject::connect(track->midiPort(), &QObject::destroyed, [&] {
			++portsDestroyed;
			if (raw->isRunning()) { workerRunningAtPortTeardown = true; }
		});

		Engine::destroy();
		ConfigManager::inst()->setValue(QStringLiteral("audioengine"), QStringLiteral("mididev"), QString());
		ConfigManager::inst()->setValue(QStringLiteral("audioengine"), QStringLiteral("audiodev"), QString());

		QVERIFY(surfaceDestroyed.load());
		QVERIFY2(!workerRunningAtSurfaceTeardown.load(), "the raw-MIDI worker was still running while the MCU surface's MidiPort was destroyed");
		QCOMPARE(portsDestroyed.load(), 1);
		QVERIFY2(!workerRunningAtPortTeardown.load(), "the raw-MIDI worker was still running while a track's MidiPort was destroyed");
		QCOMPARE(g_callsOnClosedHandle.load(), 0);
	}
};

QTEST_GUILESS_MAIN(MidiAlsaRawShutdownTest)
#include "MidiAlsaRawShutdownTest.moc"
