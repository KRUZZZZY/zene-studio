/*
 * Sf2PlayerFixture.h - the fixture the SF2 player's regression tests share:
 *                     the product's own plugin module, an instrument of its
 *                     own, and the helpers that read the player back.
 *
 * ONE definition for the tests that use it, the same rule
 * tests/src/core/RackTestSupport.h follows for the rack tests: a second copy
 * of a fixture is the drift this split exists to prevent. The fixture drives
 * the SHIPPED module - it loads the plugin library and calls the player's own
 * public interface - so the assertions are about the product, not about a
 * copy of it.
 *
 * The fixture lives in its own header because the test file that uses it is
 * measured by the file-length ratchet (tests/file-length-gate.sh): a test file
 * that carries the fixture AND every case in it goes over the limit, and the
 * gate answers a new file over the limit with a failure.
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

#ifndef LMMS_SF2_PLAYER_FIXTURE_H
#define LMMS_SF2_PLAYER_FIXTURE_H

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <fluidsynth.h>
#include <QByteArray>
#include <QFile>
#include <QLibrary>
#include <QString>

#include "AudioEngine.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "Model.h"
#include "NotePlayHandle.h"
#include "Plugin.h"
#include "SampleFrame.h"
#include "Song.h"

namespace sf2test
{

//! The frequency of the strongest period of the signal, found with an
//! autocorrelation. Deterministic: no timing, no randomness.
inline auto fundamentalFrequency(const std::vector<float>& signal, double sampleRate) -> double
{
	if (signal.size() < 4096) { return 0.; }

	// The search starts above the shortest lags: a tone that is mixed with
	// noise correlates with itself at every short lag.
	double best = 0.;
	std::size_t bestLag = 0;
	const std::size_t maxLag = std::min<std::size_t>(4000, signal.size() / 2);
	for (std::size_t lag = 20; lag < maxLag; ++lag)
	{
		double sum = 0.;
		double energyA = 0.;
		double energyB = 0.;
		for (std::size_t i = 0; i + lag < signal.size(); ++i)
		{
			sum += static_cast<double>(signal[i]) * signal[i + lag];
			energyA += static_cast<double>(signal[i]) * signal[i];
			energyB += static_cast<double>(signal[i + lag]) * signal[i + lag];
		}
		if (energyA <= 0. || energyB <= 0.) { continue; }
		const double correlation = sum / std::sqrt(energyA * energyB);
		if (correlation > best) { best = correlation; bestLag = lag; }
	}
	if (bestLag == 0 || best < 0.5) { return 0.; }
	return sampleRate / static_cast<double>(bestLag);
}


//! Little-endian 16-bit value appended to `out`.
inline void putU16(QByteArray& out, std::uint16_t value)
{
	out.append(static_cast<char>(value & 0xff));
	out.append(static_cast<char>((value >> 8) & 0xff));
}


//! Little-endian 32-bit value appended to `out`.
inline void putU32(QByteArray& out, std::uint32_t value)
{
	for (int shift = 0; shift < 32; shift += 8) { out.append(static_cast<char>((value >> shift) & 0xff)); }
}


//! A RIFF chunk: four-character id, its size, its body and the pad an odd
//! body size needs.
inline auto riffChunk(const char* id, const QByteArray& body) -> QByteArray
{
	QByteArray chunk{id, 4};
	putU32(chunk, static_cast<std::uint32_t>(body.size()));
	chunk.append(body);
	if (body.size() % 2 != 0) { chunk.append('\0'); }
	return chunk;
}


//! The 20-byte, NUL-padded name a SoundFont record carries.
inline auto fixedName(const char* name) -> QByteArray
{
	QByteArray out{name};
	out.truncate(19);
	out.append(QByteArray(20 - out.size(), '\0'));
	return out;
}


//! One SoundFont generator record: operation number and amount.
inline auto sfGenerator(std::uint16_t operation, std::int16_t amount) -> QByteArray
{
	QByteArray out;
	putU16(out, operation);
	putU16(out, static_cast<std::uint16_t>(amount));
	return out;
}


//! One 440 Hz tone at the SoundFont's own rate, 30000 frames long so the voice
//! stays on far beyond the periods the test renders, plus the 46 silent frames
//! the format asks for after the sample data.
inline auto sampleData() -> QByteArray
{
	constexpr int Frames = 30000;
	constexpr double Pi = 3.14159265358979323846;
	QByteArray out;
	for (int i = 0; i < Frames; ++i)
	{
		const double value = 0.3 * std::sin(2.0 * Pi * 440.0 * i / 44100.0);
		putU16(out, static_cast<std::uint16_t>(static_cast<std::int16_t>(value * 32767.0)));
	}
	out.append(QByteArray(46 * 2, '\0'));
	return out;
}


//! The `pdta` chunk of a font whose one preset plays `layers` voices for every
//! key: each layer is an instrument zone that points at the same sample, so a
//! note-on creates exactly `layers` FluidSynth voices for one note.
inline auto layeredFontPresets(int layers) -> QByteArray
{
	const auto zone = static_cast<std::uint16_t>(layers);
	QByteArray phdr = fixedName("Layered");
	putU16(phdr, 0);                                    // preset
	putU16(phdr, 0);                                    // bank
	putU16(phdr, 0);                                    // preset bag
	putU32(phdr, 0); putU32(phdr, 0); putU32(phdr, 0);  // library, genre, morphology
	phdr += fixedName("EOP");
	putU16(phdr, 0); putU16(phdr, 0); putU16(phdr, 1);
	putU32(phdr, 0); putU32(phdr, 0); putU32(phdr, 0);

	QByteArray pbag;
	putU16(pbag, 0); putU16(pbag, 0);                   // the preset's one zone
	putU16(pbag, 1); putU16(pbag, 0);                   // terminal record

	QByteArray pgen = sfGenerator(41, 0);                // instrument: the one below
	pgen += sfGenerator(0, 0);                           // terminal record

	QByteArray inst = fixedName("Layer");
	putU16(inst, 0);                                     // first instrument bag
	inst += fixedName("EOI");
	putU16(inst, zone);

	QByteArray ibag;
	QByteArray igen;
	for (std::uint16_t bag = 0; bag < zone; ++bag)
	{
		putU16(ibag, bag); putU16(ibag, 0);
		igen += sfGenerator(53, 0);                      // sampleID: the one sample
	}
	putU16(ibag, zone); putU16(ibag, 0);                 // terminal record
	igen += sfGenerator(0, 0);                           // terminal record

	QByteArray shdr = fixedName("Sample");
	putU32(shdr, 0); putU32(shdr, 30000);                // start, end in frames
	putU32(shdr, 8); putU32(shdr, 29999);                // loop start, loop end
	putU32(shdr, 44100);                                 // sample rate
	putU16(shdr, 60);                                    // original key, correction 0
	putU16(shdr, 0); putU16(shdr, 1);                    // sample link, mono
	shdr += fixedName("EOS");
	shdr.append(QByteArray(20 + 6, '\0'));

	QByteArray pdta;
	pdta += riffChunk("phdr", phdr);
	pdta += riffChunk("pbag", pbag);
	pdta += riffChunk("pmod", QByteArray(10, '\0'));
	pdta += riffChunk("pgen", pgen);
	pdta += riffChunk("inst", inst);
	pdta += riffChunk("ibag", ibag);
	pdta += riffChunk("imod", QByteArray(10, '\0'));
	pdta += riffChunk("igen", igen);
	pdta += riffChunk("shdr", shdr);
	return riffChunk("LIST", QByteArray("pdta", 4) + pdta);
}


//! A SoundFont whose preset layers `layers` voices on every key. Written from
//! the format's own records, so the test needs no binary asset and every run
//! builds the same bytes.
inline auto layeredSoundFont(int layers) -> QByteArray
{
	QByteArray info;
	info += riffChunk("ifil", QByteArray("\x02\x00\x01\x00", 4));
	info += riffChunk("isng", QByteArray("EMU8000", 8));
	info += riffChunk("INAM", QByteArray("Zene layered note test", 22));

	QByteArray body("sfbk", 4);
	body += riffChunk("LIST", QByteArray("INFO", 4) + info);
	body += riffChunk("LIST", QByteArray("sdta", 4) + riffChunk("smpl", sampleData()));
	body += layeredFontPresets(layers);

	QByteArray font("RIFF", 4);
	putU32(font, static_cast<std::uint32_t>(body.size()));
	font += body;
	return font;
}


//! Writes the layered font to `path`.
//! @return false when the file cannot be written.
inline auto writeLayeredSoundFont(const QString& path, int layers) -> bool
{
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly)) { return false; }
	const QByteArray font = layeredSoundFont(layers);
	return file.write(font) == font.size();
}


//! The SF2 module and an instrument of its own.
struct Sf2Fixture
{
	QLibrary library{QString::fromUtf8(SF2PLAYER_MODULE)};
	std::unique_ptr<lmms::InstrumentTrack> track;
	std::unique_ptr<lmms::Instrument> instrument;

	//! Loads the module and creates the instrument.
	//! @return false when this build has no SF2 player module.
	bool create()
	{
		if (QString::fromUtf8(SF2PLAYER_MODULE).isEmpty()) { return false; }
		library.setLoadHints(QLibrary::PreventUnloadHint);
		if (!library.load()) { return false; }

		auto entry = reinterpret_cast<lmms::Plugin* (*)(lmms::Model*, void*)>(
			library.resolve("lmms_plugin_main"));
		if (entry == nullptr) { return false; }

		track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
		instrument.reset(static_cast<lmms::Instrument*>(entry(track.get(), nullptr)));
		return instrument != nullptr;
	}

	//! The FluidSynth synth the player uses.
	auto synth() const -> fluid_synth_t*
	{
		quintptr address = 0;
		if (!QMetaObject::invokeMethod(instrument.get(), "currentSynthAddress",
				Qt::DirectConnection, Q_RETURN_ARG(quintptr, address)))
		{
			return nullptr;
		}
		return reinterpret_cast<fluid_synth_t*>(address);
	}

	//! The SoundFont the synth plays, read through FluidSynth's own API.
	auto font() const -> fluid_sfont_t*
	{
		return synth() != nullptr ? fluid_synth_get_sfont( synth(), 0 ) : nullptr;
	}

	//! The plugin's own model with that display name.
	template<typename T> auto findModel(const char* name) const -> T*
	{
		const auto models = instrument->findChildren<T*>();
		for (auto* model : models)
		{
			if (model->displayName() == QString::fromUtf8(name)) { return model; }
		}
		return nullptr;
	}

	//! The number of notes the player counts as running.
	auto runningNotes() const -> int
	{
		int running = 0;
		if (!QMetaObject::invokeMethod(instrument.get(), "runningNotesForTest",
				Qt::DirectConnection, Q_RETURN_ARG(int, running)))
		{
			return -1;
		}
		return running;
	}

	//! Fills the player's bounded note event queue, so that the next event it
	//! publishes is refused.
	auto fillNoteEventQueue() const -> int
	{
		int queued = 0;
		if (!QMetaObject::invokeMethod(instrument.get(), "fillNoteEventQueueForTest",
				Qt::DirectConnection, Q_RETURN_ARG(int, queued)))
		{
			return -1;
		}
		return queued;
	}

	//! Plays a note and returns the frequency of the tone in the rendered audio.
	auto playedFrequency(std::span<lmms::SampleFrame> span, int key) const -> double
	{
		const auto frames = lmms::Engine::audioEngine()->framesPerPeriod();
		// The note lasts for the whole measurement, so the tone is there all
		// the time.
		const auto noteFrames = static_cast<lmms::f_cnt_t>(frames * 32);
		const lmms::Note note{lmms::TimePos{static_cast<lmms::tick_t>(noteFrames)},
			lmms::TimePos{0}, key};
		lmms::NotePlayHandle handle{track.get(), 0, noteFrames, note, nullptr, -1,
			lmms::NotePlayHandle::Origin::MidiClip};

		std::vector<float> mono;
		for (int period = 0; period < 32; ++period)
		{
			instrument->playNote(&handle, span);
			instrument->play(span);
			for (const auto& frame : span) { mono.push_back(frame[0]); }
		}
		return fundamentalFrequency(mono, lmms::Engine::audioEngine()->outputSampleRate());
	}
};

} // namespace sf2test

#endif // LMMS_SF2_PLAYER_FIXTURE_H
