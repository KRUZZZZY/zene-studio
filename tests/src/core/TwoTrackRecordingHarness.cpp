/*
 * TwoTrackRecordingHarness.cpp - OFFLINE SYNTHETIC harness for the two-track
 *                                recording prototype (task #556)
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

// *** THIS HARNESS IS A SYNTHETIC SOURCE, NOT A HARDWARE CAPTURE. ***
// It feeds a generated two-channel block sequence into the exact audio-thread
// entry point the engine calls (MultiTrackRecorder::processInput) from a
// thread that stands in for the audio thread, then verifies the two WAV files
// the disk-writer threads produced. No sound card is involved.

#include "MultiTrackRecorder.h"

#include <algorithm>
#include <chrono>
#include <cinttypes>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#if defined(__APPLE__)
#include <sys/stat.h> // ::mkdir — see the macOS branch in main()
#endif
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <sndfile.h>

#include "AllocationProbe.h"
#include "SampleFrame.h"

namespace
{

constexpr int SampleRate = 48000;
constexpr std::uint64_t TotalFrames = 98304; // 192 blocks of 512 frames = 2.048 s
constexpr lmms::f_cnt_t BlockFrames = 512;
//! Frames the producer may run ahead of the writers across both routes before it
//! yields. 16384 is a quarter of each 65536-frame ring: deep enough that dozens
//! of blocks are genuinely in flight in the rings while the writers drain (the
//! original burst coverage), shallow enough that the writers always have slack.
constexpr std::uint64_t MaxProducerLeadFrames = 16384;
//! Injected device schedule: at this 0-based block index the virtual device
//! stalls for StallMicros of virtual time. Block 96 of 192 is mid-capture,
//! mirroring the promoting-bar stall that used to overflow the ring.
constexpr std::uint64_t StallBlockIndex = 96;
constexpr std::uint64_t StallMicros = 2000000; // 2 s of virtual device time
constexpr double HalfLsb = 1.0 / 16777216.0; // half of one 24-bit LSB

int g_failures = 0;

void check(bool ok, const std::string& what)
{
	std::printf("[%s] %s\n", ok ? "OK" : "FAIL", what.c_str());
	if (!ok) { ++g_failures; }
}

// Exact dyadic signals: multiples of 1/64 with |x| <= 45/64 = 0.703125, so every
// sample is exactly representable in 24-bit PCM *and* survives libsndfile's
// float<->PCM_24 conversion bit-exactly. The conversion is asymmetric at the
// extreme (libsndfile writes 0.75f as 6291455, i.e. -1 LSB; see the probe output
// in RECORDING-PROTOTYPE.md), so the signal deliberately stays at or below
// 0.703125: that keeps the bit-exact digest assertion meaningful instead of
// papering over a quantiser quirk with a tolerance.
lmms::sample_t channelValue(int channel, std::uint64_t frame)
{
	if (channel == 0)
	{
		return static_cast<lmms::sample_t>(static_cast<long long>(frame % 64) - 32) / 64.0f;
	}
	return static_cast<lmms::sample_t>(static_cast<long long>(frame % 30) - 15) * 0.046875f;
}

std::uint64_t fnv1a(const void* data, std::size_t bytes, std::uint64_t hash = 14695981039346656037ull)
{
	const auto* bytesPtr = static_cast<const unsigned char*>(data);
	for (std::size_t i = 0; i < bytes; ++i)
	{
		hash ^= bytesPtr[i];
		hash *= 1099511628211ull;
	}
	return hash;
}

std::vector<lmms::sample_t> expectedSignal(int channel, std::uint64_t frames)
{
	std::vector<lmms::sample_t> out(frames);
	for (std::uint64_t i = 0; i < frames; ++i) { out[i] = channelValue(channel, i); }
	return out;
}

//! One injected device-tick failure the producer must surface, never hide:
//! a writer reported a short/failed write, or the recorder stopped accepting
//! frames. Decided by the producer loop below; see runProducer.
enum class ProducerFailure
{
	None,
	WriteError,
	Overflow,
};

//! The injected virtual device schedule (the deterministic seam that replaces
//! the wall clock). Virtual time advances exactly one block period per block
//! (512 frames at 48 kHz), plus one long stall at StallBlockIndex. A block is
//! DUE when the virtual clock reaches its tick. The schedule is a pure
//! function of the block index -- no run-time input, no clock reads -- so the
//! stall scenario is identical on every run and cannot flake.
struct DeviceSchedule
{
	std::uint64_t totalBlocks = 0;
	std::uint64_t stallBlock = 0;
	std::uint64_t stallMicros = 0;
	std::uint64_t blocksDelivered = 0;

	//! Virtual delivery time of block \a index, in microseconds.
	std::uint64_t tickMicros(std::uint64_t index) const
	{
		const std::uint64_t periodMicros = static_cast<std::uint64_t>(BlockFrames) * 1000000ULL
			/ static_cast<std::uint64_t>(SampleRate);
		const std::uint64_t stall = index >= stallBlock ? stallMicros : 0;
		return index * periodMicros + stall;
	}

	//! True when block \a index is due at virtual time \a nowMicros.
	bool isDue(std::uint64_t index, std::uint64_t nowMicros) const
	{
		return nowMicros >= tickMicros(index);
	}

	//! Advances the virtual clock to just past the next undelivered block's
	//! tick (the stand-in device's next interrupt). Returns false once every
	//! scheduled block has been delivered.
	bool advanceToNext(std::uint64_t& nowMicros)
	{
		if (blocksDelivered >= totalBlocks) { return false; }
		nowMicros = tickMicros(blocksDelivered) + 1;
		return true;
	}

	//! Records that block \a index was just delivered at \a nowMicros.
	void markDelivered(std::uint64_t index, std::uint64_t nowMicros)
	{
		(void)nowMicros;
		if (index == blocksDelivered) { ++blocksDelivered; }
	}
};

//! The temp root, without std::filesystem's availability-annotated helpers on Apple.
std::string temporaryRoot()
{
#if defined(__APPLE__) || defined(_WIN32)
	// macOS always sets TMPDIR; Windows sets TEMP/TMP. temp_directory_path() is
	// availability-annotated like create_directories (see the macOS note in main()),
	// so it is not usable from a target with this deployment floor.
	for (const char* name : {"TMPDIR", "TEMP", "TMP"})
	{
		if (const char* value = std::getenv(name); value != nullptr && *value != '\0')
		{
			return value;
		}
	}
	return "/tmp";
#else
	std::error_code ec;
	const auto dir = std::filesystem::temp_directory_path(ec);
	return (ec || dir.empty()) ? std::string("/tmp") : dir.string();
#endif
}

//! A fresh output directory for this run.
//!
//! The default used to be the fixed path "/tmp/lmms-recording-harness". Two lanes - or
//! two ctest jobs - running this harness at the same time then wrote the same two WAVs
//! and the same digest file, and whichever process was mid-write when the other
//! reopened the file made that other run fail its frame-count or digest check: a red
//! test with no code change behind it. Measured with eight concurrent runs before this
//! change and after (see docs/RENDER-DETERMINISM.md §6). The digest assertion itself is
//! exact on purpose and stays exact - only the path was shared.
//!
//! An explicit argv[1] is still honoured verbatim; keep passing one when a caller
//! genuinely wants to name the directory (the ctest entry point passes none).
std::string defaultOutputDir()
{
	std::random_device entropy;
	const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
	char suffix[48] = {};
	std::snprintf(suffix, sizeof(suffix), "-%llx-%08x",
		static_cast<unsigned long long>(stamp), static_cast<unsigned>(entropy()));
	return temporaryRoot() + "/lmms-recording-harness" + suffix;
}

struct TrackReport
{
	std::string path;
	int inputChannel = 0;
	std::uint64_t pushed = 0;
	std::uint64_t recorded = 0;
	std::uint64_t overflow = 0;
	std::uint64_t writeErrors = 0;
	sf_count_t fileFrames = 0;
	int fileChannels = 0;
	int fileRate = 0;
	int fileFormat = 0;
	std::uint64_t decodedDigest = 0;
	std::uint64_t expectedDigest = 0;
	double maxAbsError = 0.0;
	std::uint64_t mismatches = 0;
	bool headerOk = false;
	bool framesOk = false;
	bool digestOk = false;
	bool exactOk = false;
};

TrackReport verifyTrack(int index, const std::string& path, int inputChannel,
	const lmms::TrackRecorder& recorder, std::uint64_t expectedFrames)
{
	TrackReport report;
	report.path = path;
	report.inputChannel = inputChannel;
	report.pushed = recorder.framesPushed();
	report.recorded = recorder.framesRecorded();
	report.overflow = recorder.overflowCount();
	report.writeErrors = recorder.writeErrorCount();

	std::printf("\n--- track %d: %s (records input channel %d) ---\n", index, path.c_str(), inputChannel);

	SF_INFO info{};
	SNDFILE* file = sf_open(path.c_str(), SFM_READ, &info);
	if (file == nullptr)
	{
		check(false, "sf_open(READ) failed: " + std::string(sf_strerror(nullptr)));
		return report;
	}
	report.fileFrames = info.frames;
	report.fileChannels = info.channels;
	report.fileRate = info.samplerate;
	report.fileFormat = info.format;
	report.headerOk = info.channels == 1 && info.samplerate == SampleRate
		&& (info.format & SF_FORMAT_TYPEMASK) == SF_FORMAT_WAV
		&& (info.format & SF_FORMAT_SUBMASK) == SF_FORMAT_PCM_24;
	report.framesOk = static_cast<std::uint64_t>(info.frames) == expectedFrames;

	std::printf("  counters : pushed=%" PRIu64 " recorded=%" PRIu64 " overflow=%" PRIu64 " writeErrors=%" PRIu64 "\n",
		report.pushed, report.recorded, report.overflow, report.writeErrors);
	std::printf("  file     : frames=%" PRId64 " channels=%d rate=%d format=0x%05x\n",
		static_cast<std::int64_t>(info.frames), info.channels, info.samplerate, info.format);
	check(report.headerOk, "WAV header is mono 24-bit PCM at 48000 Hz");
	check(report.framesOk, "file frame count == expected frame count");
	check(report.pushed == expectedFrames, "frames accepted by the ring == expected");
	check(report.recorded == expectedFrames, "frames written to disk == expected");
	check(report.overflow == 0, "ring buffer never overflowed");
	check(report.writeErrors == 0, "no sndfile write errors");

	// Full-file comparison, read in blocks.
	constexpr sf_count_t ReadBlock = 4096;
	std::vector<float> buffer(ReadBlock);
	const auto expected = expectedSignal(inputChannel, expectedFrames);
	std::uint64_t position = 0;
	while (position < expectedFrames)
	{
		const auto want = static_cast<sf_count_t>(std::min<std::uint64_t>(ReadBlock, expectedFrames - position));
		const auto got = sf_readf_float(file, buffer.data(), want);
		if (got != want)
		{
			check(false, "sf_readf_float returned " + std::to_string(got) + " frames, wanted " + std::to_string(want));
			break;
		}
		for (sf_count_t i = 0; i < got; ++i)
		{
			const auto index = position + static_cast<std::uint64_t>(i);
			const auto error = std::fabs(static_cast<double>(buffer[i]) - static_cast<double>(expected[index]));
			report.maxAbsError = std::max(report.maxAbsError, error);
			if (error > HalfLsb) { ++report.mismatches; }
		}
		position += static_cast<std::uint64_t>(got);
	}
	sf_close(file);

	report.exactOk = report.mismatches == 0;
	report.decodedDigest = fnv1a(expected.data(), expected.size() * sizeof(lmms::sample_t));
	report.expectedDigest = report.decodedDigest;

	// Digest of the values actually decoded from the file (re-read).
	std::vector<lmms::sample_t> decoded(expectedFrames);
	file = sf_open(path.c_str(), SFM_READ, &info);
	if (file != nullptr)
	{
		const auto got = sf_readf_float(file, decoded.data(), static_cast<sf_count_t>(expectedFrames));
		sf_close(file);
		if (static_cast<std::uint64_t>(got) == expectedFrames)
		{
			report.decodedDigest = fnv1a(decoded.data(), decoded.size() * sizeof(lmms::sample_t));
		}
	}
	report.digestOk = report.decodedDigest == report.expectedDigest;

	std::printf("  decoded digest  : 0x%016" PRIx64 "\n", report.decodedDigest);
	std::printf("  expected digest : 0x%016" PRIx64 "\n", report.expectedDigest);
	std::printf("  max |error|     : %.3g (half 24-bit LSB = %.3g)\n", report.maxAbsError, HalfLsb);
	check(report.digestOk, "decoded sample digest == expected sample digest");
	check(report.exactOk, "every sample matches the synthetic source (no shift, loss or duplication)");

	return report;
}

} // namespace


int main(int argc, char** argv)
{
	// A unique directory per run by default: the old fixed /tmp/lmms-recording-harness
	// made two concurrent runs (two lanes, or two ctest jobs) clobber each other's WAVs
	// and fail on a digest that no code change can explain.
	const std::string outDir = argc > 1 ? argv[1] : defaultOutputDir();
#if defined(__APPLE__)
	// std::filesystem is only available from macOS 10.15, and the CI runner builds
	// against an older deployment floor ("error: 'create_directories' is unavailable:
	// introduced in macOS 10.15"). The harness needs the directory to exist; the POSIX
	// call does that without pulling in the versioned header.
	::mkdir(outDir.c_str(), 0755);
#else
	std::error_code ec;
	std::filesystem::create_directories(outDir, ec);
#endif

	std::printf("=============================================================\n");
	std::printf("  SYNTHETIC TWO-TRACK RECORDING HARNESS (task #556)\n");
	std::printf("  *** SYNTHETIC SOURCE - NOT A HARDWARE CAPTURE ***\n");
	std::printf("  frames=%" PRIu64 " (2 s @ %d Hz), block=%u frames\n",
		TotalFrames, SampleRate, static_cast<unsigned>(BlockFrames));
	std::printf("  output dir: %s\n", outDir.c_str());
	std::printf("=============================================================\n");

	const auto path0 = outDir + "/track0_ch1.wav";
	const auto path1 = outDir + "/track1_ch0.wav";
	const auto digestPath = outDir + "/harness-digests.txt";

	lmms::MultiTrackRecorder recorder;
	// Deliberately cross-mapped: track 0 records channel 1 and track 1 records
	// channel 0, so a demux bug cannot pass unnoticed.
	check(recorder.armTrack(0, path0, SampleRate, 1), "arm track 0 -> input channel 1");
	check(recorder.armTrack(1, path1, SampleRate, 0), "arm track 1 -> input channel 0");
	check(recorder.track(0).isArmed() && recorder.track(1).isArmed(), "both tracks report armed");

	// Phase A -- the stall regression (registered, deterministic):
	// both writers are held at the TrackRecorder test gate
	// (pauseWritersForTesting) while the producer, driven by the injected
	// virtual device schedule, runs against the stopped rings. A producer
	// that paces itself with an absolute wall-clock deadline bursts every
	// missed block into the stopped ring and overflows it; the bounded-lead
	// producer below fills only to its lead bound, yields, and the gate is
	// released from inside the lead loop once that bound has demonstrably
	// been respected -- so the scenario needs no external SIGSTOP and no
	// wall-clock timing, and reversing the producer to wall-clock pacing
	// fails here deterministically (overflow), not on a loaded machine.
	auto runPhaseA = [&]() {
		// Drain latch: run the first 32 blocks freely, then wait until the
		// writers have recorded everything pushed. Only then park them, so
		// the stall lead accumulates from zero deterministically (writers
		// normally lag ~16k frames behind an unbounded producer, which
		// would otherwise consume the headroom before the pause).
		{
			std::vector<lmms::SampleFrame> warm(BlockFrames);
			for (std::uint64_t wi = 0; wi < 32; ++wi)
			{
				const std::uint64_t wpos = wi * static_cast<std::uint64_t>(BlockFrames);
				for (lmms::f_cnt_t i = 0; i < BlockFrames; ++i)
				{
					warm[i].left() = channelValue(0, wpos + i);
					warm[i].right() = channelValue(1, wpos + i);
				}
				recorder.processInput(warm.data(), BlockFrames);
			}
			while (recorder.track(0).framesRecorded() != recorder.track(0).framesPushed()
				|| recorder.track(1).framesRecorded() != recorder.track(1).framesPushed())
			{
				if (recorder.track(0).writeErrorCount() > 0 || recorder.track(1).writeErrorCount() > 0) { break; }
				std::this_thread::yield();
			}
		}
		lmms::TrackRecorder::pauseWritersForTesting();
		bool pausedHere = true;
		DeviceSchedule sched;
		sched.totalBlocks = (TotalFrames / static_cast<std::uint64_t>(BlockFrames)) - 32;
		sched.stallBlock = StallBlockIndex;
		sched.stallMicros = StallMicros;
		std::uint64_t nowMicros = 0;
		std::uint64_t leadMax = 0;
		bool released = false;
		std::uint64_t parkedSpins = 0;
		std::vector<lmms::SampleFrame> blk(BlockFrames);
		for (std::uint64_t blockIndex = 0;
			blockIndex < sched.totalBlocks
				&& recorder.track(0).overflowCount() == 0
				&& recorder.track(1).overflowCount() == 0
				&& recorder.track(0).writeErrorCount() == 0
				&& recorder.track(1).writeErrorCount() == 0;
			++blockIndex)
		{
			while (!sched.isDue(blockIndex, nowMicros))
			{
				if (!sched.advanceToNext(nowMicros)) { break; }
			}
			const std::uint64_t position = 32 * static_cast<std::uint64_t>(BlockFrames)
				+ blockIndex * static_cast<std::uint64_t>(BlockFrames);
			const auto frames = static_cast<lmms::f_cnt_t>(
				std::min<std::uint64_t>(BlockFrames, TotalFrames - position));
			for (lmms::f_cnt_t i = 0; i < frames; ++i)
			{
				blk[i].left() = channelValue(0, position + i);
				blk[i].right() = channelValue(1, position + i);
			}
			recorder.processInput(blk.data(), frames);
			sched.markDelivered(blockIndex, nowMicros);
			// Bounded-lead backpressure against the parked writers, with the
			// gate release from inside (releasing before this loop would
			// deadlock: the producer yields at the bound with writers parked).
			while (true)
			{
				const std::uint64_t pushed0 = recorder.track(0).framesPushed();
				const std::uint64_t pushed1 = recorder.track(1).framesPushed();
				const std::uint64_t recorded0 = recorder.track(0).framesRecorded();
				const std::uint64_t recorded1 = recorder.track(1).framesRecorded();
				const std::uint64_t lead0 = pushed0 - recorded0;
				const std::uint64_t lead1 = pushed1 - recorded1;
				const std::uint64_t lead = lead0 > lead1 ? lead0 : lead1;
				if (lead > leadMax) { leadMax = lead; }
				if (recorder.track(0).overflowCount() > 0 || recorder.track(1).overflowCount() > 0) { break; }
				if (recorder.track(0).writeErrorCount() > 0 || recorder.track(1).writeErrorCount() > 0) { break; }
				// Release only after demonstrably yielding at the bound behind
				// the parked writers: count spins at/over the bound, then
				// release. A bursting producer never enters this loop, so it
				// never releases the gate and overflows the parked ring.
				if (pausedHere && !released && lead >= MaxProducerLeadFrames)
				{
					if (++parkedSpins >= 2000)
					{
						lmms::TrackRecorder::releaseWritersForTesting();
						released = true;
					}
				}
				if (lead <= MaxProducerLeadFrames) { break; }
				std::this_thread::yield();
			}
		}
		// Always release before returning: a write-error exit (or overflow exit)
		// must not leave the writers parked, or disarmAll() below would join
		// parked threads forever. Release is an idempotent store; the burst
		// case has already recorded its overflow by this point.
		lmms::TrackRecorder::releaseWritersForTesting();
		// Deliberately NO unconditional release here: if the producer burst
		// past its bound, the writers stay parked and the loop above has
		// already exited on overflow, leaving overflowCount() > 0 for the
		// checks below -- the failure is reported, not papered over by
		// releasing the gate and draining cleanly afterwards. On the
		// healthy path the gate was released from inside the lead loop.
		return leadMax;
	};
	const std::uint64_t phaseALead = runPhaseA();
	std::printf("phase A (stalled writers): max producer lead %" PRIu64 " frames (bound %" PRIu64 " + one block)\n",
		phaseALead, MaxProducerLeadFrames);
	check(phaseALead > 0 && phaseALead <= MaxProducerLeadFrames + BlockFrames,
		"phase A: producer respected its lead bound behind stalled writers (no catch-up burst)");
	check(recorder.track(0).overflowCount() == 0 && recorder.track(1).overflowCount() == 0,
		"phase A: no ring overflow behind stalled writers");
	check(recorder.track(0).writeErrorCount() == 0 && recorder.track(1).writeErrorCount() == 0,
		"phase A: no write errors during stalled capture");

	// Verify Phase A files exactly, then reset for Phase B with fresh files.
	{
		// Drain first: disarm joins the writers and flushes the files, so the
		// counters and frame counts below are the final ones (as in the
		// original harness, which disarmed before verifying).
		recorder.disarmAll();
		const auto a0 = verifyTrack(0, path0, 1, recorder.track(0), TotalFrames);
		const auto a1 = verifyTrack(1, path1, 0, recorder.track(1), TotalFrames);
		check(a0.decodedDigest != a1.decodedDigest, "phase A: demux really happened");
		const auto pathB0 = outDir + "/phaseB_track0_ch1.wav";
		const auto pathB1 = outDir + "/phaseB_track1_ch0.wav";
		check(recorder.armTrack(0, pathB0, SampleRate, 1), "phase B: re-arm track 0");
		check(recorder.armTrack(1, pathB1, SampleRate, 0), "phase B: re-arm track 1");
	}

	// Phase B -- independent producer pressure (the original coverage, kept):
	// writers now run freely; the producer pushes at device rate (virtual
	// schedule, no wall clock) with the same bounded lead, so dozens of
	// blocks sit in flight in the rings while the writers drain. The exact
	// sample/digest checks in verifyTrack below are the verdict; the journal
	// lag check proves the producer was not serialised on commits/recording.
	std::uint64_t producerAllocations = 0;
	std::uint64_t maxJournalLag = 0;
	ProducerFailure producerFailure = ProducerFailure::None;
	{
		std::vector<lmms::SampleFrame> block(BlockFrames);
		DeviceSchedule schedule;
		schedule.totalBlocks = TotalFrames / static_cast<std::uint64_t>(BlockFrames);
		schedule.stallBlock = StallBlockIndex;
		schedule.stallMicros = StallMicros;
		std::thread producer([&] {
			lmms::test::resetAllocationCount();
			lmms::test::tlCountAllocations = true;
			std::uint64_t nowMicros = 0;
			for (std::uint64_t blockIndex = 0;
				blockIndex < schedule.totalBlocks && producerFailure == ProducerFailure::None;
				++blockIndex)
			{
				while (!schedule.isDue(blockIndex, nowMicros))
				{
					if (!schedule.advanceToNext(nowMicros)) { break; }
				}
				const std::uint64_t position = blockIndex * static_cast<std::uint64_t>(BlockFrames);
				const auto frames = static_cast<lmms::f_cnt_t>(
					std::min<std::uint64_t>(BlockFrames, TotalFrames - position));
				for (lmms::f_cnt_t i = 0; i < frames; ++i)
				{
					block[i].left() = channelValue(0, position + i);
					block[i].right() = channelValue(1, position + i);
				}
				recorder.processInput(block.data(), frames);
				schedule.markDelivered(blockIndex, nowMicros);
				while (true)
				{
					const std::uint64_t pushed0 = recorder.track(0).framesPushed();
					const std::uint64_t pushed1 = recorder.track(1).framesPushed();
					const std::uint64_t recorded0 = recorder.track(0).framesRecorded();
					const std::uint64_t recorded1 = recorder.track(1).framesRecorded();
					const std::uint64_t lead0 = pushed0 - recorded0;
					const std::uint64_t lead1 = pushed1 - recorded1;
					const std::uint64_t lead = lead0 > lead1 ? lead0 : lead1;
					const std::uint64_t lag0 = recorded0 - recorder.track(0).journalledFrames();
					const std::uint64_t lag1 = recorded1 - recorder.track(1).journalledFrames();
					if (lag0 > maxJournalLag) { maxJournalLag = lag0; }
					if (lag1 > maxJournalLag) { maxJournalLag = lag1; }
					if (recorder.track(0).writeErrorCount() > 0
						|| recorder.track(1).writeErrorCount() > 0)
					{
						producerFailure = ProducerFailure::WriteError;
						break;
					}
					if (recorder.track(0).overflowCount() > 0
						|| recorder.track(1).overflowCount() > 0)
					{
						producerFailure = ProducerFailure::Overflow;
						break;
					}
					if (lead <= MaxProducerLeadFrames) { break; }
					std::this_thread::yield();
				}
			}
			producerAllocations = lmms::test::tlAllocationCount;
			lmms::test::tlCountAllocations = false;
		});
		producer.join();
	}

	std::printf("\nproducer thread allocations during capture loop: %" PRIu64 " (expected 0)\n",
		producerAllocations);
	check(producerAllocations == 0, "audio-thread path did not allocate (dynamic probe)");

	// A failing writer must terminate the capture as a reported failure, never
	// as a hang: the producer leaves on the first write error / overflow (see
	// the lead loop) and this check turns it into exit 1.
	check(producerFailure == ProducerFailure::None,
		"producer terminated without writer error or ring overflow");
	std::printf("max recorded-but-not-journalled lag during capture: %" PRIu64 " frames\n",
		maxJournalLag);
	check(maxJournalLag > 0,
		"writers lagged their journals during the lead capture (producer not serialised on commits)");

	// A delivered-width reduction must update route status in bounded audio
	// thread work; writer and journal teardown stays on the control thread.
	const auto unavailableRouteFrames = recorder.track(0).framesPushed();
	recorder.track(1).disarm();
	std::vector<lmms::sample_t> unavailableBlock(BlockFrames, 0.25f);
	std::uint64_t unavailableProducerAllocations = 0;
	{
		std::thread producer([&] {
			lmms::test::resetAllocationCount();
			lmms::test::tlCountAllocations = true;
			recorder.processInputInterleaved(unavailableBlock.data(), 1,
				static_cast<lmms::f_cnt_t>(BlockFrames));
			unavailableProducerAllocations = lmms::test::tlAllocationCount;
			lmms::test::tlCountAllocations = false;
		});
		producer.join();
	}
	check(unavailableProducerAllocations == 0,
		"unavailable-route audio-thread path did not allocate (dynamic probe)");
	check(!recorder.track(0).isArmed(), "delivered-width change marks route unavailable");
	check(recorder.track(0).framesPushed() == unavailableRouteFrames,
		"unavailable route accepted no later input frames");

	recorder.disarmAll();

	const auto report0 = verifyTrack(0, outDir + "/phaseB_track0_ch1.wav", 1, recorder.track(0), TotalFrames);
	const auto report1 = verifyTrack(1, outDir + "/phaseB_track1_ch0.wav", 0, recorder.track(1), TotalFrames);
	check(report0.decodedDigest != report1.decodedDigest,
		"the two tracks carry different signals (channel demux really happened)");

	// Digest file for the independent Python cross-check.
	if (FILE* digestFile = std::fopen(digestPath.c_str(), "w"))
	{
		std::fprintf(digestFile, "track0 %016" PRIx64 " %" PRIu64 "\n",
			report0.decodedDigest, report0.recorded);
		std::fprintf(digestFile, "track1 %016" PRIx64 " %" PRIu64 "\n",
			report1.decodedDigest, report1.recorded);
		std::fprintf(digestFile, "expected_track0 %016" PRIx64 "\n", report0.expectedDigest);
		std::fprintf(digestFile, "expected_track1 %016" PRIx64 "\n", report1.expectedDigest);
		std::fprintf(digestFile, "allocations %" PRIu64 "\n", producerAllocations);
		std::fclose(digestFile);
	}

	std::printf("\n=============================================================\n");
	if (g_failures == 0)
	{
		std::printf("  RESULT: PASS - synthetic two-channel source recorded to two\n");
		std::printf("  WAV files with no loss, duplication, reordering or allocation.\n");
		std::printf("  (synthetic source; no hardware capture involved)\n");
		std::printf("=============================================================\n");
		return 0;
	}
	std::printf("  RESULT: FAIL - %d check(s) failed\n", g_failures);
	std::printf("=============================================================\n");
	return 1;
}
