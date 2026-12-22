/*
 * SampleDecoder.cpp - Decodes audio files in various formats
 *
 * Copyright (c) 2023 saker <sakertooth@gmail.com>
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

#include "SampleDecoder.h"

#include <QFile>
#include <QString>
#include <algorithm>
#include <cmath>
#include <memory>
#include <new>
#include <sndfile.h>
#ifdef LMMS_TESTING
#include <atomic>
#endif

#ifdef LMMS_HAVE_OGGVORBIS
#include <vorbis/vorbisfile.h>
#endif

#include "AudioEngine.h"
#include "DrumSynth.h"
#include "Engine.h"
#include "LmmsTypes.h"
#include "SampleDecoderFrameLoop.h"

namespace lmms {

namespace {

#ifdef LMMS_TESTING
std::atomic<std::uint64_t> s_fullDecodeCallsForTesting{0};
std::atomic<std::uint64_t> s_limitedDecodeCallsForTesting{0};
std::atomic<bool> s_failNextOggReadForTesting{false};
std::atomic<int> s_oggCloseCallsForTesting{0};
std::atomic<std::int64_t> s_oggLargestReadRequestForTesting{0};
#endif

using Decoder = std::optional<SampleDecoder::Result> (*)(const QString&);

struct DecodeWindow
{
	double seconds;
	std::uint32_t lookaheadFrames = 0;
	bool measureLength = true;
};

auto decodeSampleSF(const QString& audioFile) -> std::optional<SampleDecoder::Result>;
auto decodeSampleDS(const QString& audioFile) -> std::optional<SampleDecoder::Result>;
auto boundedFrameCount(const DecodeWindow& window, double sampleRate) -> std::optional<std::int64_t>;
auto renderDrumSynth(const QString& audioFile, const DecodeWindow& window, std::int64_t& totalFrames)
	-> std::optional<SampleDecoder::Result>;
#ifdef LMMS_HAVE_OGGVORBIS
auto decodeSampleOggVorbis(const QString& audioFile) -> std::optional<SampleDecoder::Result>;
#endif

static constexpr std::array<Decoder, 3> decoders = {&decodeSampleSF,
#ifdef LMMS_HAVE_OGGVORBIS
	&decodeSampleOggVorbis,
#endif
	&decodeSampleDS};

#ifdef LMMS_HAVE_OGGVORBIS
//! The libvorbisfile file-close callback: it closes the QFile and counts the decoder states that
//! were released (libvorbisfile calls this callback exactly once per released state, ov_clear).
auto oggCloseCallback(void* stream) -> int
{
#ifdef LMMS_TESTING
	s_oggCloseCallsForTesting.fetch_add(1, std::memory_order_relaxed);
#endif
	auto file = static_cast<QFile*>(stream);
	file->close();
	return 0;
}

//! The libvorbisfile callbacks both Ogg decoders use: the decoder reads, seeks, tells and closes
//! the QFile through them.
auto oggVorbisCallbacks() -> const ov_callbacks&
{
	static const auto s_callbacks = ov_callbacks{
		[](void* buffer, size_t size, size_t count, void* stream) -> size_t {
			return static_cast<QFile*>(stream)->read(static_cast<char*>(buffer), size * count);
		},
		[](void* stream, ogg_int64_t offset, int whence) -> int {
			auto file = static_cast<QFile*>(stream);
			if (whence == SEEK_SET) { file->seek(offset); }
			else if (whence == SEEK_CUR) { file->seek(file->pos() + offset); }
			else if (whence == SEEK_END) { file->seek(file->size() + offset); }
			else { return -1; }
			return 0;
		},
		&oggCloseCallback,
		[](void* stream) -> long { return static_cast<QFile*>(stream)->pos(); }
	};
	return s_callbacks;
}

//! The most frames one ov_read_float call is asked for. ov_read_float takes an int, so asking for the
//! whole length of a long file (more than INT_MAX frames) narrowed to a wrong or negative request.
//! libvorbisfile hands back at most one decoded block per call anyway.
constexpr std::int64_t MaxOggReadFrames = 4096;

//! Reads from an Ogg Vorbis file. ov_read_float hands back PLANAR data: output[c][i] is channel
//! c's i-th frame. The test seam makes the next read report an error, the way a corrupt file does.
auto oggReadFloat(OggVorbis_File* file, float*** output, std::int64_t length) -> long
{
	length = std::min(length, MaxOggReadFrames);
#ifdef LMMS_TESTING
	if (s_failNextOggReadForTesting.exchange(false)) { return -1; }
	if (length > s_oggLargestReadRequestForTesting.load(std::memory_order_relaxed))
	{
		s_oggLargestReadRequestForTesting.store(length, std::memory_order_relaxed);
	}
#endif
	return ov_read_float(file, output, static_cast<int>(length), nullptr);
}

//! Releases libvorbisfile's decoder state when the decoder returns - the error paths too. The
//! state belongs to ov_open_callbacks(), so every exit after a successful open must release it.
class OggVorbisFileGuard
{
public:
	explicit OggVorbisFileGuard(OggVorbis_File& file) : m_file(file) {}
	~OggVorbisFileGuard() { ov_clear(&m_file); }
	OggVorbisFileGuard(const OggVorbisFileGuard&) = delete;
	OggVorbisFileGuard& operator=(const OggVorbisFileGuard&) = delete;

private:
	OggVorbis_File& m_file;
};
#endif // LMMS_HAVE_OGGVORBIS

auto decodeSampleSF(const QString& audioFile) -> std::optional<SampleDecoder::Result>
{
	SNDFILE* sndFile = nullptr;
	auto sfInfo = SF_INFO{};

	// TODO: Remove use of QFile
	auto file = QFile{audioFile};
	if (!file.open(QIODevice::ReadOnly)) { return std::nullopt; }

	sndFile = sf_open_fd(file.handle(), SFM_READ, &sfInfo, false);
	if (sf_error(sndFile) != 0) { return std::nullopt; }

	auto buf = std::vector<sample_t>(sfInfo.channels * sfInfo.frames);
	const sf_count_t framesRead = sf_readf_float(sndFile, buf.data(), sfInfo.frames);
	if (framesRead != sfInfo.frames)
	{
		sf_close(sndFile);
		file.close();
		return std::nullopt;
	}

	sf_close(sndFile);
	file.close();

	auto result = std::vector<SampleFrame>(sfInfo.frames);
	sample_decoder_detail::forEachSampleFrame(result.size(), [&](std::size_t i) {
		if (sfInfo.channels == 1)
		{
			// Upmix from mono to stereo
			result[i] = {buf[i], buf[i]};
		}
		else if (sfInfo.channels > 1)
		{
			// TODO: Add support for higher number of channels (i.e., 5.1 channel systems)
			// The current behavior assumes stereo in all cases excluding mono.
			// This may not be the expected behavior, given some audio files with a higher number of channels.
			const auto channelOffset = i * static_cast<std::size_t>(sfInfo.channels);
			result[i] = {buf[channelOffset], buf[channelOffset + std::size_t{1}]};
		}
		return true;
	});

	return SampleDecoder::Result{std::move(result), static_cast<int>(sfInfo.samplerate)};
}

auto decodeSampleDS(const QString& audioFile) -> std::optional<SampleDecoder::Result>
{
	auto totalFrames = std::int64_t{0};
	return renderDrumSynth(audioFile, {0.0}, totalFrames);
}

//! Renders a DrumSynth file. With window.seconds > 0 only that leading window is rendered and allocated (the
//! synthesiser stops after the covering blocks); totalFrames receives the file's full length either way.
auto renderDrumSynth(const QString& audioFile, const DecodeWindow& window, std::int64_t& totalFrames)
	-> std::optional<SampleDecoder::Result>
{
	// Populated by DrumSynth::GetDSFileSamples
	int_sample_t* dataPtr = nullptr;

	// A DS file is SYNTHESISED, and it is synthesised at the audio engine's own
	// rate, so with no engine there is nothing to synthesise at: refuse rather
	// than dereference a null engine. This is reachable in a process that never
	// brought the audio subsystem up (a headless test, a tool) for ANY file the
	// decoders before this one cannot read, and it was a SIGSEGV until the import
	// detector's refusal path found it (ImportDetectionTest, 2026-09-15).
	AudioEngine* engine = Engine::audioEngine();
	if (engine == nullptr) { return std::nullopt; }

	auto ds = DrumSynth{};
	const auto engineRate = engine->outputSampleRate();
	auto maxFrames = std::int64_t{0}; // 0: the whole file
	if (window.seconds > 0.0)
	{
		const auto frames = boundedFrameCount(window, static_cast<double>(engineRate));
		if (!frames) { return std::nullopt; }
		maxFrames = *frames;
	}
	const auto frames = ds.GetDSFileSamples(audioFile, dataPtr, DEFAULT_CHANNELS, engineRate, maxFrames);
	const auto data = std::unique_ptr<int_sample_t[]>{dataPtr}; // NOLINT, we have to use a C-style array here

	if (frames <= 0 || !data) { return std::nullopt; }
	totalFrames = frames;

	// The buffer holds whole synthesiser blocks; keep exactly the window (or everything when unbounded).
	const auto stored = static_cast<std::int64_t>(DrumSynth::renderedFrameCount(frames, maxFrames));
	const auto kept = static_cast<std::size_t>(maxFrames > 0 ? std::min(stored, maxFrames) : stored);
	auto result = std::vector<SampleFrame>(kept);
	src_short_to_float_array(data.get(), &result[0][0], kept * DEFAULT_CHANNELS);

	return SampleDecoder::Result{std::move(result), static_cast<int>(engineRate)};
}

#ifdef LMMS_HAVE_OGGVORBIS
auto decodeSampleOggVorbis(const QString& audioFile) -> std::optional<SampleDecoder::Result>
{
	const auto& s_callbacks = oggVorbisCallbacks();

	// TODO: Remove use of QFile
	auto file = QFile{audioFile};
	if (!file.open(QIODevice::ReadOnly)) { return std::nullopt; }

	auto vorbisFile = OggVorbis_File{};
	if (ov_open_callbacks(&file, &vorbisFile, nullptr, 0, s_callbacks) < 0) { return std::nullopt; }
	// The decoder state belongs to ov_open_callbacks(): the guard releases it on every exit below.
	const auto stateGuard = OggVorbisFileGuard{vorbisFile};

	const auto vorbisInfo = ov_info(&vorbisFile, -1);
	if (vorbisInfo == nullptr) { return std::nullopt; }

	const auto numChannels = vorbisInfo->channels;
	const auto sampleRate = vorbisInfo->rate;
	const auto numSamples = ov_pcm_total(&vorbisFile, -1);
	if (numSamples < 0) { return std::nullopt; }

	auto output = static_cast<float**>(nullptr);

	// ov_read_float hands back PLANAR data: output[c][i] is channel c's i-th frame. The frames
	// are built from the channels themselves - copying one channel and indexing it as if it were
	// interleaved lost half of a stereo file and took the right channel from the next left frame.
	auto result = std::vector<SampleFrame>();
	result.reserve(static_cast<std::size_t>(numSamples));

	while (true)
	{
		auto samplesRead = oggReadFloat(&vorbisFile, &output, numSamples);

		if (samplesRead < 0) { return std::nullopt; }
		else if (samplesRead == 0) { break; }

		for (long i = 0; i < samplesRead; ++i)
		{
			const auto left = output[0][i];
			result.push_back(SampleFrame{left, numChannels > 1 ? output[1][i] : left});
		}
	}

	return SampleDecoder::Result{std::move(result), static_cast<int>(sampleRate)};
}
#endif // LMMS_HAVE_OGGVORBIS

// ---- Bounded decoding (Q050-048): memory and decode time follow the window, not the file. ----

constexpr sf_count_t SkipChunkFrames = 1 << 16;

//! The largest number of frames the bounded decoder decodes for one window (2^32 frames is about
//! 27 hours at 44.1 kHz). A window beyond it is refused rather than converted into a frame count
//! that does not fit.
constexpr std::int64_t MaxBoundedFrames = std::int64_t{1} << 32;

//! Converts a decode window into a frame count. A limit that is not finite, and a window whose
//! frame count is out of the supported range, are refused: converting a floating-point value to an
//! integer is only defined for a value in range, and the window is allocated from that number.
auto boundedFrameCount(const DecodeWindow& window, double sampleRate) -> std::optional<std::int64_t>
{
	if (!(window.seconds > 0.0) || !std::isfinite(window.seconds)) { return std::nullopt; }
	if (!std::isfinite(sampleRate) || sampleRate < 0.0) { return std::nullopt; }
	const auto frames = std::ceil(window.seconds * sampleRate) + window.lookaheadFrames;
	if (!std::isfinite(frames) || frames > static_cast<double>(MaxBoundedFrames)) { return std::nullopt; }
	return static_cast<std::int64_t>(frames);
}

auto sndFileTotalFrames(SNDFILE* file, const SF_INFO& info, sf_count_t got, sf_count_t wanted, bool measureLength)
	-> std::optional<std::int64_t>
{
	if (info.frames > 0)
	{
		// A prefix has to contain the frames the header promised within the requested window.
		if (!measureLength && got != wanted) { return std::nullopt; }
		return info.frames;
	}
	if (!measureLength || got != wanted || info.channels < 1) { return got; }

	// No length in the header (streamed/raw): count the rest through a small scratch chunk.
	auto scratch = std::vector<sample_t>(static_cast<std::size_t>(info.channels) * SkipChunkFrames);
	std::int64_t total = got;
	for (sf_count_t n = 0; (n = sf_readf_float(file, scratch.data(), SkipChunkFrames)) > 0;) { total += n; }
	return total;
}

auto boundedSF(const QString& audioFile, const DecodeWindow& window) -> std::optional<SampleDecoder::BoundedResult>
{
	auto sfInfo = SF_INFO{};
	auto file = QFile{audioFile};
	if (!file.open(QIODevice::ReadOnly)) { return std::nullopt; }

	const auto sndFile = std::unique_ptr<SNDFILE, decltype(&sf_close)>{
		sf_open_fd(file.handle(), SFM_READ, &sfInfo, false), &sf_close};
	if (!sndFile || sf_error(sndFile.get()) != 0) { return std::nullopt; }

	const int channels = sfInfo.channels;
	const auto maxFrames = boundedFrameCount(window, static_cast<double>(sfInfo.samplerate));
	if (!maxFrames) { return std::nullopt; }
	const std::int64_t wanted = sfInfo.frames > 0 ? std::min<std::int64_t>(sfInfo.frames, *maxFrames) : *maxFrames;
	const auto stride = static_cast<std::size_t>(std::max(channels, 1));
	auto buf = std::vector<sample_t>(stride * static_cast<std::size_t>(wanted));
	const sf_count_t got = channels > 0 ? sf_readf_float(sndFile.get(), buf.data(), wanted) : 0;
	const auto total = sndFileTotalFrames(sndFile.get(), sfInfo, got, wanted, window.measureLength);
	if (!total) { return std::nullopt; }

	const std::size_t rightChannel = channels > 1 ? 1 : 0;
	auto result = std::vector<SampleFrame>(static_cast<std::size_t>(got));
	for (std::size_t i = 0; i < result.size(); ++i)
	{
		const auto offset = i * stride;
		result[i] = {buf[offset], buf[offset + rightChannel]};
	}
	return SampleDecoder::BoundedResult{{std::move(result), static_cast<int>(sfInfo.samplerate)}, *total};
}

#ifdef LMMS_HAVE_OGGVORBIS
auto boundedOggVorbis(const QString& audioFile, const DecodeWindow& window)
	-> std::optional<SampleDecoder::BoundedResult>
{
	const auto& s_callbacks = oggVorbisCallbacks();

	auto file = QFile{audioFile};
	if (!file.open(QIODevice::ReadOnly)) { return std::nullopt; }

	auto vorbisFile = OggVorbis_File{};
	if (ov_open_callbacks(&file, &vorbisFile, nullptr, 0, s_callbacks) < 0) { return std::nullopt; }
	// The decoder state belongs to ov_open_callbacks(): the guard releases it on every exit below.
	const auto stateGuard = OggVorbisFileGuard{vorbisFile};

	const auto vorbisInfo = ov_info(&vorbisFile, -1);
	if (vorbisInfo == nullptr) { return std::nullopt; }
	const int channels = vorbisInfo->channels;
	const int rate = static_cast<int>(vorbisInfo->rate);
	// The Ogg container carries the length (the last page's granule position); ov_pcm_total reads it.
	const ogg_int64_t total = ov_pcm_total(&vorbisFile, -1);
	if (total < 0 || channels < 1) { return std::nullopt; }

	const auto maxFrames = boundedFrameCount(window, static_cast<double>(rate));
	if (!maxFrames) { return std::nullopt; }
	const std::int64_t wanted = std::min<std::int64_t>(total, *maxFrames);
	auto result = std::vector<SampleFrame>();
	result.reserve(static_cast<std::size_t>(wanted));
	while (static_cast<std::int64_t>(result.size()) < wanted)
	{
		float** output = nullptr;
		const long want = static_cast<long>(std::min<std::int64_t>(wanted - static_cast<std::int64_t>(result.size()), 4096));
		const long read = oggReadFloat(&vorbisFile, &output, static_cast<std::size_t>(want));
		if (read < 0) { return std::nullopt; }
		if (read == 0) { break; }
		for (long i = 0; i < read; ++i)
		{
			const float left = output[0][i];
			result.push_back(SampleFrame{left, channels > 1 ? output[1][i] : left});
		}
	}
	return SampleDecoder::BoundedResult{{std::move(result), rate}, static_cast<std::int64_t>(total)};
}
#endif // LMMS_HAVE_OGGVORBIS
} // namespace

auto SampleDecoder::supportedAudioTypes() -> const std::vector<AudioType>&
{
	static const auto s_audioTypes = [] {
		auto types = std::vector<AudioType>();

		// Add DrumSynth by default since that support comes from us
		types.push_back(AudioType{"DrumSynth", "ds"});

		auto sfFormatInfo = SF_FORMAT_INFO{};
		auto simpleTypeCount = 0;
		sf_command(nullptr, SFC_GET_SIMPLE_FORMAT_COUNT, &simpleTypeCount, sizeof(int));

		// TODO: Ideally, this code should be iterating over the major formats, but some important extensions such as
		// *.ogg are not included. This is planned for future versions of sndfile.
		for (int simple = 0; simple < simpleTypeCount; ++simple)
		{
			sfFormatInfo.format = simple;
			sf_command(nullptr, SFC_GET_SIMPLE_FORMAT, &sfFormatInfo, sizeof(sfFormatInfo));

			auto it = std::find_if(types.begin(), types.end(),
				[&](const AudioType& type) { return sfFormatInfo.extension == type.extension; });
			if (it != types.end()) { continue; }

			auto name = std::string{sfFormatInfo.extension};
			std::transform(name.begin(), name.end(), name.begin(), [](unsigned char ch) { return std::toupper(ch); });

			types.push_back(AudioType{std::move(name), sfFormatInfo.extension});
		}

		std::sort(types.begin(), types.end(), [&](const AudioType& a, const AudioType& b) { return a.name < b.name; });
		return types;
	}();
	return s_audioTypes;
}

auto SampleDecoder::decode(const QString& audioFile) -> std::optional<Result>
{
#ifdef LMMS_TESTING
	s_fullDecodeCallsForTesting.fetch_add(1, std::memory_order_relaxed);
#endif
	auto result = std::optional<Result>{};
	for (const auto& decoder : decoders)
	{
		result = decoder(audioFile);
		if (result) { break; }
	}

	return result;
}

namespace {

auto decodeWindow(const QString& audioFile, const DecodeWindow& window) -> std::optional<SampleDecoder::BoundedResult>
{
#ifdef LMMS_TESTING
	s_limitedDecodeCallsForTesting.fetch_add(1, std::memory_order_relaxed);
#endif
	if (!(window.seconds > 0.0) || !std::isfinite(window.seconds)) { return std::nullopt; }
	if (auto result = boundedSF(audioFile, window)) { return result; }
#ifdef LMMS_HAVE_OGGVORBIS
	if (auto result = boundedOggVorbis(audioFile, window)) { return result; }
#endif
	auto total = std::int64_t{0};
	auto result = renderDrumSynth(audioFile, window, total);
	if (!result) { return std::nullopt; }
	return SampleDecoder::BoundedResult{std::move(*result), total};
}

} // namespace

auto SampleDecoder::decodeLimited(const QString& audioFile, double maxSeconds) -> std::optional<BoundedResult>
{
	return decodeWindow(audioFile, {maxSeconds});
}

auto SampleDecoder::decodePrefix(const QString& audioFile, double maxSeconds, std::uint32_t lookaheadFrames)
	-> std::optional<Result>
try
{
	auto decoded = decodeWindow(audioFile, {maxSeconds, lookaheadFrames, false});
	if (!decoded) { return std::nullopt; }
	return std::move(decoded->window);
}
catch (const std::bad_alloc&)
{
	return std::nullopt;
}

#ifdef LMMS_TESTING
void SampleDecoder::resetDecodeCallCountsForTesting()
{
	s_fullDecodeCallsForTesting.store(0, std::memory_order_relaxed);
	s_limitedDecodeCallsForTesting.store(0, std::memory_order_relaxed);
}

auto SampleDecoder::decodeCallCountsForTesting() -> DecodeCallCountsForTesting
{
	return {s_fullDecodeCallsForTesting.load(std::memory_order_relaxed), s_limitedDecodeCallsForTesting.load(std::memory_order_relaxed)};
}

auto SampleDecoder::decodeOggVorbisOnlyForTesting(const QString& audioFile) -> std::optional<Result>
{
#ifdef LMMS_HAVE_OGGVORBIS
	return decodeSampleOggVorbis(audioFile);
#else
	return std::nullopt;
#endif
}

void SampleDecoder::failNextOggReadForTesting()
{
	s_failNextOggReadForTesting.store(true, std::memory_order_relaxed);
}

void SampleDecoder::resetOggCloseCountForTesting()
{
	s_oggCloseCallsForTesting.store(0, std::memory_order_relaxed);
}

auto SampleDecoder::oggCloseCountForTesting() -> int
{
	return s_oggCloseCallsForTesting.load(std::memory_order_relaxed);
}

void SampleDecoder::resetOggLargestReadRequestForTesting()
{
	s_oggLargestReadRequestForTesting.store(0, std::memory_order_relaxed);
}

auto SampleDecoder::oggLargestReadRequestForTesting() -> std::int64_t
{
	return s_oggLargestReadRequestForTesting.load(std::memory_order_relaxed);
}
#endif // LMMS_TESTING

} // namespace lmms
